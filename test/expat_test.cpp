#undef NDEBUG // keep asserts in Release builds
#include <expat.hpp>

#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>
#ifdef _MSC_VER
#include <crtdbg.h>
#include <cstdlib>
#endif

// The wrapper must behave exactly like the C API, above all on bad input. Every document goes through
// both, in the same chunks; every handler call (its data and its position) and every return value (code,
// line, column, message) must be the same.
// Deliberate differences (fixes):
//  1. After a broken document Expat 2.11.0 can forget the error: the next small chunk and even the final
//     call return XML_STATUS_OK. The wrapper keeps giving the first error.
//  2. After a stop, C still calls some handlers (the end of <a/>); the wrapper calls none.
//  3. After a stop in the last event of the input, C can return another error (XML_ERROR_NO_ELEMENTS)
//     instead of XML_ERROR_ABORTED; the wrapper always returns errc::aborted.
//  4. From inside a handler C returns XML_STATUS_ERROR and leaves the error code as it was, often
//     XML_ERROR_NONE; the wrapper returns errc::invalid_argument.
//  5. From inside a handler C's XML_ParserFree does nothing and the parser leaks; the wrapper stops the
//     parse and frees the parser when C has returned.
//  6. The namespace separator '\0', which in C glues URI and name together, turns namespaces off.

namespace {

using expat::errc;

int compared = 0, errors = 0;

// What one parse did: every handler call as text, and the outcome of the call that ended it.
struct Log {
    std::string events;
    int count = 0;
    int stopAt = 0; // stop in this event; 0: never
    bool stopped = false;
    int lateCalls = 0; // C only: handler calls after the stop

    void add(expat::Position p, std::string_view kind, std::string_view a, std::string_view b = {})
    {
        ++count;
        events.append(std::to_string(p.line)).append(":").append(std::to_string(p.column)).append(kind);
        events.append(a).append("\1").append(b).append("\n");
    }
};

struct Outcome {
    int code = XML_ERROR_NONE;
    expat::Position position;
};

// --- Raw C ------------------------------------------------------------------------------------------
struct Raw {
    XML_Parser parser;
    Log* log;
};

template <class F>
void record(void* user, F f)
{
    Raw& r = *static_cast<Raw*>(user);
    if (r.log->stopped) {
        ++r.log->lateCalls;
        return;
    }
    f(*r.log, expat::Position{XML_GetCurrentLineNumber64(r.parser), XML_GetCurrentColumnNumber64(r.parser)});
    if (r.log->count == r.log->stopAt) {
        r.log->stopped = true;
        assert(XML_StopParser(r.parser, XML_FALSE) == XML_STATUS_OK);
    }
}

void XMLCALL cStart(void* u, const XML_Char* name, const XML_Char** atts)
{
    std::string all;
    for (; *atts; ++atts)
        all.append(*atts).append("\2");
    record(u, [&](Log& l, expat::Position p) { l.add(p, "<", name, all); });
}
void XMLCALL cEnd(void* u, const XML_Char* name)
{
    record(u, [&](Log& l, expat::Position p) { l.add(p, ">", name); });
}
void XMLCALL cText(void* u, const XML_Char* s, int n)
{
    record(u, [&](Log& l, expat::Position p) { l.add(p, "T", std::string(s, static_cast<std::size_t>(n))); });
}
void XMLCALL cComment(void* u, const XML_Char* s)
{
    record(u, [&](Log& l, expat::Position p) { l.add(p, "!", s); });
}
void XMLCALL cPi(void* u, const XML_Char* target, const XML_Char* data)
{
    record(u, [&](Log& l, expat::Position p) { l.add(p, "?", target, data); });
}

XML_Parser cParser(const expat::Options& o)
{
    const XML_Parser p = o.namespaceSeparator ? XML_ParserCreateNS(nullptr, o.namespaceSeparator)
                                              : XML_ParserCreate(nullptr);
    assert(p);
    if (o.maxAmplification)
        assert(XML_SetBillionLaughsAttackProtectionMaximumAmplification(p, static_cast<float>(*o.maxAmplification)));
    if (o.amplificationThreshold)
        assert(XML_SetBillionLaughsAttackProtectionActivationThreshold(p, *o.amplificationThreshold));
    return p;
}

void cHandlers(Raw& raw)
{
    XML_SetUserData(raw.parser, &raw);
    XML_SetElementHandler(raw.parser, cStart, cEnd);
    XML_SetCharacterDataHandler(raw.parser, cText);
    XML_SetCommentHandler(raw.parser, cComment);
    XML_SetProcessingInstructionHandler(raw.parser, cPi);
}

using Chunks = std::vector<std::string_view>;

// Every chunk but the last with isFinal 0, the last one with 1. Ends at the first error.
Outcome cParse(const Chunks& chunks, const expat::Options& o, Log& log)
{
    Raw raw{cParser(o), &log};
    cHandlers(raw);
    Outcome out;
    for (std::size_t i = 0; i < chunks.size() && out.code == XML_ERROR_NONE; ++i)
        if (XML_Parse(raw.parser, chunks[i].data(), static_cast<int>(chunks[i].size()), i + 1 == chunks.size())
            != XML_STATUS_OK)
            out = {XML_GetErrorCode(raw.parser),
                   {XML_GetCurrentLineNumber64(raw.parser), XML_GetCurrentColumnNumber64(raw.parser)}};
    XML_ParserFree(raw.parser);
    return out;
}

// --- The wrapper ------------------------------------------------------------------------------------
expat::Handlers handlersFor(Log& log)
{
    const auto done = [&log](expat::Control& c) {
        if (log.count == log.stopAt)
            c.stop();
    };
    expat::Handlers h;
    h.startElement = [&log, done](expat::Control& c, std::string_view name, const std::vector<expat::Attribute>& atts) {
        std::string all;
        for (const expat::Attribute& a : atts)
            all.append(a.name).append("\2").append(a.value).append("\2");
        log.add(c.position(), "<", name, all);
        done(c);
    };
    h.endElement = [&log, done](expat::Control& c, std::string_view name) {
        log.add(c.position(), ">", name);
        done(c);
    };
    h.characterData = [&log, done](expat::Control& c, std::string_view s) {
        log.add(c.position(), "T", s);
        done(c);
    };
    h.comment = [&log, done](expat::Control& c, std::string_view s) {
        log.add(c.position(), "!", s);
        done(c);
    };
    h.processingInstruction = [&log, done](expat::Control& c, std::string_view target, std::string_view data) {
        log.add(c.position(), "?", target, data);
        done(c);
    };
    return h;
}

// The error is exactly the C code and position, with C's text in the message; orThrow() says the same.
bool is(const expat::Result<void>& r, int code, expat::Position p)
{
    const expat::Error& e = r.error();
    const std::string text = XML_ErrorString(static_cast<XML_Error>(code));
    const std::string message = p.line == 0 ? text
                                            : "line " + std::to_string(p.line) + ", column " + std::to_string(p.column)
                                                  + ": " + text;
    if (e.code != std::error_code(code, expat::category()) || e.message != message || e.position.line != p.line
        || e.position.column != p.column)
        return false;
    try {
        expat::orThrow(r);
    } catch (const std::system_error& thrown) {
        return thrown.code() == e.code && thrown.what() == message;
    }
    return false;
}

bool is(const expat::Result<void>& r, errc code)
{
    return !r && is(r, static_cast<int>(code), r.error().position);
}

void same(const Chunks& chunks, const expat::Options& o = {})
{
    ++compared;
    Log theirs, ours;
    const Outcome raw = cParse(chunks, o, theirs);

    auto p = expat::orThrow(expat::Parser::create(handlersFor(ours), o));
    expat::Result<void> r;
    for (std::size_t i = 0; i < chunks.size() && r; ++i)
        r = i + 1 == chunks.size() ? p.finish(chunks[i]) : p.feed(chunks[i]);
    assert(ours.events == theirs.events);
    if (raw.code == XML_ERROR_NONE) {
        assert(r);
        assert(is(p.finish(), errc::finished) && is(p.feed("<a/>"), errc::finished)); // as C, checked below
    } else {
        ++errors;
        assert(!r && is(r, raw.code, raw.position));
        assert(is(p.feed(" "), raw.code, raw.position)); // fix 1: the error stays
        assert(is(p.finish(), raw.code, raw.position));
    }
    assert(ours.events == theirs.events); // and nothing more was reported
    if (chunks.size() == 1) {
        Log once;
        const auto whole = expat::parse(chunks[0], handlersFor(once), o);
        assert(once.events == theirs.events && whole.has_value() == r.has_value());
        assert(whole || is(whole, raw.code, raw.position));
    }
}

// Whole, in chunks of 1 byte, and cut in two at every byte.
void sameInPieces(std::string_view doc, const expat::Options& o = {})
{
    same({doc}, o);
    same({doc, {}}, o); // the end comes on its own
    Chunks bytes;
    for (std::size_t i = 0; i < doc.size(); ++i)
        bytes.push_back(doc.substr(i, 1));
    bytes.push_back({});
    same(bytes, o);
    for (std::size_t i = 0; i <= doc.size(); ++i)
        same({doc.substr(0, i), doc.substr(i)}, o);
}

std::string utf16(std::string_view ascii, bool bigEndian)
{
    std::string out = bigEndian ? "\xFE\xFF" : "\xFF\xFE";
    for (const char c : ascii) {
        out += bigEndian ? '\0' : c;
        out += bigEndian ? c : '\0';
    }
    return out;
}

// Each entity is `fan` references to the one before: fan^depth times "lol".
std::string bomb(int depth, int fan)
{
    std::string s = "<!DOCTYPE a [<!ENTITY e0 \"lol\">";
    for (int i = 1; i <= depth; ++i) {
        s += "<!ENTITY e" + std::to_string(i) + " \"";
        for (int k = 0; k < fan; ++k)
            s += "&e" + std::to_string(i - 1) + ";";
        s += "\">";
    }
    return s + "]><a>&e" + std::to_string(depth) + ";</a>";
}

struct Thrown {
    int event;
};

} // namespace

int main()
{
#ifdef _MSC_VER // a failed assert prints and exits instead of opening a dialog
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif

    // --- Error codes ---------------------------------------------------------------------------------
    for (int code = -2; code <= 100; ++code) {
        const char* text = XML_ErrorString(static_cast<XML_Error>(code));
        assert(expat::category().message(code) == (text ? text : "unknown error"));
        assert((text != nullptr) == (code >= XML_ERROR_NO_MEMORY && code <= XML_ERROR_NOT_STARTED));
    }
    assert(std::error_code(errc::not_started) == std::error_code(XML_ERROR_NOT_STARTED, expat::category()));

    // --- Documents, good and bad ---------------------------------------------------------------------
    using namespace std::string_literals;
    const std::string rich =
        "<?xml version='1.0' encoding='UTF-8'?>\n"
        "<!DOCTYPE r [\n<!ENTITY hi 'h&#105;<i/>'><!ATTLIST r def CDATA 'd'>\n<!-- in the DTD --><?dtd pi?>]>\n"
        "<r a=\"1\" b='&lt;&#65;&amp;'>text \xC4\x85\xE2\x82\xAC\xF0\x9F\x98\x80\r\nline&hi;<e/><!-- c -->"
        "<?pi some data?><![CDATA[<raw>]]]]></r>\n<!-- end -->";
    const std::string docs[] = {
        rich,
        "<a/>",
        "<a></a>",
        "",
        " ",
        "x",
        "<",
        "<a",
        "<a>",
        "<a></b>",
        "<a><b></a></b>",
        "</a>",
        "<a/><b/>",
        "<a/>x",
        "<a x='1' x='2'/>",
        "<a x=1/>",
        "<a x='<'/>",
        "<a>]]></a>",
        "<a>]",                       // ends in the trailing ']' branch of doContent
        "<a>&none;</a>",
        "<a>&#0;</a>",
        "<a>&#xD800;</a>",
        "<a><![CDATA[x",
        "<a><!-- -- --></a>",
        "<a><?xml version='1.0'?></a>",
        " <?xml version='1.0'?><a/>",
        "<?xml version='1.0' encoding='nonsense'?><a/>",
        "<?xml version='1.0' encoding='UTF-16'?><a/>",
        "<?xml version='1.0' encoding='ISO-8859-1'?><a>\xB1</a>",
        "<a>\xB1</a>",                // bad UTF-8: a lone continuation byte
        "<a>\xC4</a>",                // cut sequence
        "<a>\xC0\x80</a>",            // overlong NUL
        "<a>\xED\xA0\x80</a>",        // surrogate
        "<a>\xF5\x80\x80\x80</a>",    // above U+10FFFF
        "<a>\xEF\xBF\xBF</a>",        // U+FFFF
        "\xEF\xBB\xBF<a>BOM</a>",
        "<a>\0</a>"s,
        "<a b='\0'/>"s,
        "<a\0/>"s,
        "\0<a/>"s,
        "<a>\x01</a>",
        utf16("<a b='c'>text</a>", false),
        utf16("<a b='c'>text</a>", true),
        utf16("<a>", true) + "\xD8\x3D</a>", // a lone high surrogate
        "<!DOCTYPE a [<!ENTITY e '&e;'>]><a>&e;</a>",
        "<!DOCTYPE a [<!ENTITY e '<b>'>]><a>&e;</a>",
        "<!DOCTYPE a [<!NOTATION n SYSTEM 'n'><!ENTITY e SYSTEM 'f' NDATA n>]><a>&e;</a>",
        "<!DOCTYPE a SYSTEM 'http://127.0.0.1/a.dtd' [<!ENTITY e SYSTEM 'file:///etc/passwd'>]><a>[&e;&none;]</a>",
        "<!DOCTYPE a [<!ENTITY e SYSTEM 'file:///etc/passwd'>]><a b='&e;'/>",
        "<!DOCTYPE a [<!ENTITY % p SYSTEM 'file:///etc/passwd'>%p;]><a/>",
        "<!DOCTYPE a [<!ENTITY % p ''>%p;<!ENTITY e 'lost'><!ATTLIST a d CDATA 'lost'>]><a>&e;</a>",
    };
    for (const std::string& doc : docs)
        sameInPieces(doc);
    // Every prefix as a whole document, and every byte replaced.
    for (std::size_t i = 0; i < rich.size(); ++i) {
        same({std::string_view(rich).substr(0, i)});
        for (const char c : {'\0', '<', '>', '&', '\'', ']', ' ', 'x', '\x80', '\xFF'}) {
            std::string broken = rich;
            broken[i] = c;
            same({broken});
            same({std::string_view(broken).substr(0, i), std::string_view(broken).substr(i)});
        }
    }

    // --- One handler at a time: its events arrive, and no others -------------------------------------
    for (int only = 0; only < 5; ++only) {
        Log theirs, ours;
        Raw raw{cParser({}), &theirs};
        XML_SetUserData(raw.parser, &raw);
        const expat::Handlers all = handlersFor(ours);
        expat::Handlers h;
        switch (only) {
        case 0: XML_SetStartElementHandler(raw.parser, cStart), h.startElement = all.startElement; break;
        case 1: XML_SetEndElementHandler(raw.parser, cEnd), h.endElement = all.endElement; break;
        case 2: XML_SetCharacterDataHandler(raw.parser, cText), h.characterData = all.characterData; break;
        case 3: XML_SetCommentHandler(raw.parser, cComment), h.comment = all.comment; break;
        case 4: XML_SetProcessingInstructionHandler(raw.parser, cPi), h.processingInstruction = all.processingInstruction;
        }
        assert(XML_Parse(raw.parser, rich.data(), static_cast<int>(rich.size()), 1) == XML_STATUS_OK);
        XML_ParserFree(raw.parser);
        assert(expat::parse(rich, h) && ours.count > 0 && ours.events == theirs.events);
    }

    // --- External entities are never loaded -----------------------------------------------------------
    {
        std::string text;
        expat::Handlers h;
        h.characterData = [&](expat::Control&, std::string_view s) { text += s; };
        const std::string dtd = "<!DOCTYPE a SYSTEM 'a.dtd' [<!ENTITY e SYSTEM 'expat_test.cpp'>]>";
        assert(expat::parse(dtd + "<a>[&e;&none;]</a>", h) && text == "[]"); // skipped without an error, as in C
        assert(is(expat::parse(dtd + "<a b='&e;'/>", h), errc::attribute_external_entity_ref));
        std::string value;
        h.startElement = [&](expat::Control&, std::string_view, const std::vector<expat::Attribute>& atts) {
            value = atts.at(0).value;
        };
        const std::string undeclared = "<a b='[&none;]'/>", param = "<!DOCTYPE a [<!ENTITY % p SYSTEM 'p'>%p;]>";
        assert(expat::parse(dtd + undeclared, h) && value == "[]");
        assert(expat::parse(param + undeclared, h) && value == "[]");
        assert(is(expat::parse("<!DOCTYPE a []>" + undeclared, h), errc::undefined_entity));
        const std::string alone = "<?xml version='1.0' standalone='yes'?>";
        assert(is(expat::parse(alone + dtd + undeclared, h), errc::undefined_entity));

        // A %name; is not expanded, and what the DTD declares after it is lost as well.
        std::size_t attributes = 0;
        h.startElement = [&](expat::Control&, std::string_view, const std::vector<expat::Attribute>& atts) {
            attributes = atts.size();
        };
        const std::string rest = "<!ENTITY e 'text'><!ATTLIST a d CDATA 'default'>";
        const std::string inner = "<!DOCTYPE a [<!ENTITY % p '<!ENTITY f \"text\">'>%p;" + rest + "]>";
        text.clear();
        assert(expat::parse(inner + "<a>[&e;&f;]</a>", h) && text == "[]" && attributes == 0);
        text.clear();
        assert(expat::parse("<!DOCTYPE a [" + rest + "]><a>[&e;]</a>", h) && text == "[text]" && attributes == 1);
        text.clear();
        assert(expat::parse(alone + inner + "<a>[&e;]</a>", h) && text == "[text]" && attributes == 1);
        assert(is(expat::parse(alone + inner + "<a>&f;</a>", h), errc::undefined_entity));
    }

    // --- Namespaces ----------------------------------------------------------------------------------
    const std::string nsDocs[] = {
        "<a xmlns='u' xmlns:p='v' b='0' p:b='1'><p:c/><d xmlns=''/></a>",
        "<p:a/>",
        "<a p:b='1'/>",
        "<a xmlns:p='u' xmlns:q='u' p:b='1' q:b='2'/>",
        "<a xmlns:p=''/>",
        "<a xmlns:xml='u'/>",
        "<a xmlns:xmlns='u'/>",
        "<a xmlns:p='http://www.w3.org/XML/1998/namespace'/>",
        "<a xmlns='u|forged'/>",
        "<a xmlns='u:forged'/>",
        "<a:b:c/>",
        rich,
    };
    for (const std::string& doc : nsDocs)
        for (const char separator : {'\0', '|', '\n', ':'}) {
            expat::Options o;
            o.namespaceSeparator = separator;
            sameInPieces(doc, o);
        }
    {
        expat::Options o;
        o.namespaceSeparator = '|';
        assert(is(expat::parse("<a xmlns='u|forged'/>", {}, o), errc::syntax));
        std::string name;
        expat::Handlers h;
        h.startElement = [&](expat::Control&, std::string_view n, const std::vector<expat::Attribute>&) { name = n; };
        assert(expat::parse("<a xmlns='u'/>", h, o) && name == "u|a");
        assert(expat::parse("<a xmlns='u'/>", h) && name == "a"); // fix 6
    }

    // --- Entity expansion ----------------------------------------------------------------------------
    {
        const std::string laughs = bomb(9, 10); // 3 GB
        assert(is(expat::parse(laughs, {}), errc::amplification_limit_breach));
        same({laughs});
        const std::string small = bomb(3, 10); // 3000 bytes out of about 400
        same({small});
        using limits = std::numeric_limits<double>;
        for (const double factor : {1.0, 1.5, 10.0, 100.0, 1e6, limits::infinity()})
            for (const std::uint64_t threshold :
                 {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{4000}, std::uint64_t{1} << 32, UINT64_MAX}) {
                expat::Options o;
                o.maxAmplification = factor;
                o.amplificationThreshold = threshold;
                same({small}, o);
                same({"<a/>"}, o);
            }
        expat::Options tight;
        tight.maxAmplification = 2;
        tight.amplificationThreshold = 1000;
        assert(is(expat::parse(small, {}, tight), errc::amplification_limit_breach) && expat::parse(small, {}));

        const XML_Parser c = XML_ParserCreate(nullptr);
        for (const double bad : {0.99, 0.0, -1.0, -limits::infinity(), limits::quiet_NaN()}) {
            assert(XML_SetPropertyDouble(c, XML_PROP_BILLION_LAUGHS_MAXIMUM_AMPLIFICATION, bad)
                   == XML_PROP_ERROR_INVALID_VALUE);
            expat::Options o;
            o.maxAmplification = bad;
            const auto p = expat::Parser::create({}, o);
            assert(!p && p.error().code == errc::invalid_argument && p.error().message == "invalid argument"
                   && p.error().position.line == 0);
            assert(is(expat::parse("<a/>", {}, o), errc::invalid_argument));
        }
        // The defaults the header documents.
        double factor = 0;
        std::uint64_t threshold = 0;
        assert(XML_GetPropertyDouble(c, XML_PROP_BILLION_LAUGHS_MAXIMUM_AMPLIFICATION, &factor) == XML_PROP_ERROR_NONE);
        assert(XML_GetPropertyUInt64(c, XML_PROP_BILLION_LAUGHS_ACTIVATION_THRESHOLD, &threshold) == XML_PROP_ERROR_NONE);
        assert(factor == 100 && threshold == 8 * 1024 * 1024);
        XML_ParserFree(c);
    }

    // --- stop() and exceptions in every event --------------------------------------------------------
    int late = 0, missedStops = 0;
    for (const std::string& doc : {rich, "<a><b/></a>"s, "<a>x]"s, "<!-- only a comment -->"s}) {
        Log all;
        cParse({doc}, {}, all);
        assert(all.count > 0);
        for (const std::size_t cut : {std::size_t{0}, doc.size() / 2, doc.size()})
            for (int n = 1; n <= all.count; ++n) {
                const Chunks chunks{std::string_view(doc).substr(0, cut), std::string_view(doc).substr(cut)};
                Log theirs, ours;
                theirs.stopAt = ours.stopAt = n;
                Outcome raw = cParse(chunks, {}, theirs);
                late += theirs.lateCalls; // fix 2: `ours` holds no event after the stop
                assert(raw.code != XML_ERROR_NONE);
                if (raw.code != XML_ERROR_ABORTED) { // fix 3
                    ++missedStops;
                    raw.code = XML_ERROR_ABORTED;
                }
                auto p = expat::orThrow(expat::Parser::create(handlersFor(ours)));
                auto r = p.feed(chunks[0]);
                if (r)
                    r = p.finish(chunks[1]);
                assert(!r && is(r, raw.code, raw.position) && ours.events == theirs.events && ours.count == n);
                assert(is(p.feed("x"), errc::finished) && is(p.finish(), errc::finished) && ours.count == n);

                Log thrown;
                auto h = handlersFor(thrown);
                const auto boom = [&] {
                    if (thrown.count == n)
                        throw Thrown{n};
                };
                h.startElement = [&, f = h.startElement](auto& c, auto name, auto& atts) { f(c, name, atts), boom(); };
                h.endElement = [&, f = h.endElement](auto& c, auto name) { f(c, name), boom(); };
                h.characterData = [&, f = h.characterData](auto& c, auto s) { f(c, s), boom(); };
                h.comment = [&, f = h.comment](auto& c, auto s) { f(c, s), boom(); };
                h.processingInstruction = [&, f = h.processingInstruction](auto& c, auto t, auto d) { f(c, t, d), boom(); };
                auto q = expat::orThrow(expat::Parser::create(h));
                bool caught = false;
                try {
                    if (q.feed(chunks[0]))
                        (void)q.finish(chunks[1]);
                } catch (const Thrown& t) {
                    caught = t.event == n;
                }
                assert(caught && thrown.events == ours.events);
                assert(is(q.feed("x"), errc::finished) && is(q.finish(), errc::finished) && thrown.count == n);
            }
    }
    assert(late > 0 && missedStops > 0); // both C behaviours were met, so fixes 2 and 3 were tested

    // --- Fix 1: C forgets an error -------------------------------------------------------------------
    {
        const std::string open = "<a b='" + std::string(994, 'x'), wrong = "'></b>xxxxxxx";
        const XML_Parser c = XML_ParserCreate(nullptr);
        assert(XML_Parse(c, open.data(), static_cast<int>(open.size()), 0) == XML_STATUS_OK);
        assert(XML_Parse(c, wrong.data(), static_cast<int>(wrong.size()), 0) == XML_STATUS_ERROR);
        assert(XML_GetErrorCode(c) == XML_ERROR_TAG_MISMATCH);
        assert(XML_Parse(c, " ", 1, 0) == XML_STATUS_OK); // if this fails, Expat fixed it: drop fix 1
        assert(XML_Parse(c, "", 0, 1) == XML_STATUS_OK);
        XML_ParserFree(c);

        auto p = expat::orThrow(expat::Parser::create({}));
        assert(p.feed(open) && is(p.feed(wrong), errc::tag_mismatch));
        assert(is(p.feed(" "), errc::tag_mismatch) && is(p.finish(), errc::tag_mismatch));
        same({open, wrong, " ", ""});
    }

    // --- Misuse --------------------------------------------------------------------------------------
    {
        // After finish: as C.
        const XML_Parser c = XML_ParserCreate(nullptr);
        assert(XML_Parse(c, "<a/>", 4, 1) == XML_STATUS_OK && XML_Parse(c, "", 0, 1) == XML_STATUS_ERROR);
        assert(XML_GetErrorCode(c) == XML_ERROR_FINISHED);
        XML_ParserFree(c);

        // Moved from: C's answer for a NULL parser.
        assert(XML_Parse(nullptr, "<a/>", 4, 1) == XML_STATUS_ERROR);
        auto p = expat::orThrow(expat::Parser::create({}));
        assert(p.feed("<a>"));
        expat::Parser q = std::move(p);
        assert(is(p.feed("x"), XML_GetErrorCode(nullptr), {}) && is(p.finish(), errc::invalid_argument));
        assert(q.finish("</a>")); // the handlers' object survived the move
        p = std::move(q);
        assert(is(p.finish(), errc::finished) && is(q.finish(), errc::invalid_argument));
        static_assert(!std::is_copy_constructible_v<expat::Parser> && std::is_nothrow_move_constructible_v<expat::Parser>);
    }
    {
        // Fix 4: feed() and finish() of the running parser. The outer parse goes on.
        int calls = 0;
        std::optional<expat::Parser> p;
        expat::Handlers h;
        h.startElement = [&](expat::Control&, std::string_view, const std::vector<expat::Attribute>& atts) {
            ++calls;
            assert(is(p->feed("<x/>"), errc::invalid_argument) && is(p->finish(), errc::invalid_argument));
            assert(expat::parse("<other/>", {})); // another parser is fine
            assert(atts.size() == 1 && atts[0].name == "k" && atts[0].value == "v");
        };
        p = expat::orThrow(expat::Parser::create(h));
        assert(p->feed("<a k='v'>") && p->finish("<b k='v'/></a>") && calls == 2);
    }
    for (const int how : {0, 1, 2}) {
        // Fix 5: a handler destroys its parser (0), assigns over it (1), or destroys it and throws (2).
        // `alive` is held by a handler, so it expires only when everything was really freed.
        auto token = std::make_shared<int>(0);
        const std::weak_ptr<int> alive = token;
        std::optional<expat::Parser> p;
        int calls = 0;
        expat::Handlers h;
        h.startElement = [&, token](expat::Control& c, std::string_view, const std::vector<expat::Attribute>& atts) {
            ++calls;
            if (how == 1)
                *p = expat::orThrow(expat::Parser::create({}));
            else
                p.reset();
            assert(!alive.expired() && atts.at(0).value == "v" && c.position().column == 3); // still usable
            if (how == 2)
                throw std::runtime_error("boom");
        };
        h.endElement = [&](expat::Control&, std::string_view) { ++calls; };
        p = expat::orThrow(expat::Parser::create(std::move(h)));
        h = {};
        token.reset();
        bool threw = false;
        try {
            assert(is(p->finish("   <a k='v'/>"), errc::aborted));
        } catch (const std::runtime_error&) {
            threw = true;
        }
        assert(calls == 1 && threw == (how == 2) && alive.expired());
        assert(how != 1 || p->finish("<a/>"));
    }
    {
        // A handler moves its parser: the parse goes on, and the new object carries on with it.
        std::optional<expat::Parser> from, to;
        int calls = 0;
        expat::Handlers h;
        h.startElement = [&](expat::Control&, std::string_view, const std::vector<expat::Attribute>&) {
            if (++calls == 1)
                to = std::move(from);
        };
        from = expat::orThrow(expat::Parser::create(h));
        assert(from->feed("<a><b/>") && calls == 2 && is(from->finish(), errc::invalid_argument));
        assert(to->finish("<c/></a>") && calls == 3);
    }
    // No handlers at all.
    assert(expat::parse("<a>x<!-- --><?p?></a>", {}) && is(expat::parse("<a>", {}), errc::no_elements));

    std::printf("ok: %d documents compared with C (%d of them broken)\n", compared, errors);
}
