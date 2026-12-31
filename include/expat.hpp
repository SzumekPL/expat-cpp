#pragma once
// C++17/C++23 RAII wrapper for Expat 2.11.0, the streaming XML parser: one-shot parse() and a Parser fed
// in chunks, both with C++ callables as handlers. Errors carry the library's XML_Error as std::error_code
// (expat::errc) and the place in the document.

#include <expat.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace expat {

// Everything up to shared::text is shared by the C++17 and C++23 variants below: one category object,
// so error codes compare equal in a program that mixes both standards.

// The XML_Error codes of expat.h, as std::error_code: e.code == expat::errc::tag_mismatch.
enum class errc {
    no_memory = XML_ERROR_NO_MEMORY,
    syntax = XML_ERROR_SYNTAX,
    no_elements = XML_ERROR_NO_ELEMENTS,
    invalid_token = XML_ERROR_INVALID_TOKEN,
    unclosed_token = XML_ERROR_UNCLOSED_TOKEN,
    partial_char = XML_ERROR_PARTIAL_CHAR,
    tag_mismatch = XML_ERROR_TAG_MISMATCH,
    duplicate_attribute = XML_ERROR_DUPLICATE_ATTRIBUTE,
    junk_after_doc_element = XML_ERROR_JUNK_AFTER_DOC_ELEMENT,
    param_entity_ref = XML_ERROR_PARAM_ENTITY_REF,
    undefined_entity = XML_ERROR_UNDEFINED_ENTITY,
    recursive_entity_ref = XML_ERROR_RECURSIVE_ENTITY_REF,
    async_entity = XML_ERROR_ASYNC_ENTITY,
    bad_char_ref = XML_ERROR_BAD_CHAR_REF,
    binary_entity_ref = XML_ERROR_BINARY_ENTITY_REF,
    attribute_external_entity_ref = XML_ERROR_ATTRIBUTE_EXTERNAL_ENTITY_REF,
    misplaced_xml_pi = XML_ERROR_MISPLACED_XML_PI,
    unknown_encoding = XML_ERROR_UNKNOWN_ENCODING,
    incorrect_encoding = XML_ERROR_INCORRECT_ENCODING,
    unclosed_cdata_section = XML_ERROR_UNCLOSED_CDATA_SECTION,
    external_entity_handling = XML_ERROR_EXTERNAL_ENTITY_HANDLING,
    not_standalone = XML_ERROR_NOT_STANDALONE,
    unexpected_state = XML_ERROR_UNEXPECTED_STATE,
    entity_declared_in_pe = XML_ERROR_ENTITY_DECLARED_IN_PE,
    feature_requires_xml_dtd = XML_ERROR_FEATURE_REQUIRES_XML_DTD,
    cant_change_feature_once_parsing = XML_ERROR_CANT_CHANGE_FEATURE_ONCE_PARSING,
    unbound_prefix = XML_ERROR_UNBOUND_PREFIX,
    undeclaring_prefix = XML_ERROR_UNDECLARING_PREFIX,
    incomplete_pe = XML_ERROR_INCOMPLETE_PE,
    xml_decl = XML_ERROR_XML_DECL,
    text_decl = XML_ERROR_TEXT_DECL,
    publicid = XML_ERROR_PUBLICID,
    suspended = XML_ERROR_SUSPENDED,
    not_suspended = XML_ERROR_NOT_SUSPENDED,
    aborted = XML_ERROR_ABORTED,
    finished = XML_ERROR_FINISHED,
    suspend_pe = XML_ERROR_SUSPEND_PE,
    reserved_prefix_xml = XML_ERROR_RESERVED_PREFIX_XML,
    reserved_prefix_xmlns = XML_ERROR_RESERVED_PREFIX_XMLNS,
    reserved_namespace_uri = XML_ERROR_RESERVED_NAMESPACE_URI,
    invalid_argument = XML_ERROR_INVALID_ARGUMENT,
    no_buffer = XML_ERROR_NO_BUFFER,
    amplification_limit_breach = XML_ERROR_AMPLIFICATION_LIMIT_BREACH,
    not_started = XML_ERROR_NOT_STARTED,
};

} // namespace expat

template <>
struct std::is_error_code_enum<expat::errc> : std::true_type {};

namespace expat {

// name() "expat"; message() is XML_ErrorString()'s text.
inline const std::error_category& category() noexcept
{
    struct Category : std::error_category {
        const char* name() const noexcept override { return "expat"; }
        std::string message(int c) const override
        {
            const char* s = XML_ErrorString(static_cast<XML_Error>(c)); // NULL for 0 and unknown codes
            return s ? s : "unknown error";
        }
    };
    static const Category c;
    return c;
}

inline std::error_code make_error_code(errc e) noexcept { return {static_cast<int>(e), category()}; }

// A place in the document, numbered as in C: lines from 1, columns from 0 and in characters, not bytes.
struct Position {
    std::uint64_t line = 0; // 0: the error has no place in the document
    std::uint64_t column = 0;
};

struct Error {
    std::error_code code; // compare: e.code == expat::errc::tag_mismatch
    std::string message;  // "line 3, column 12: mismatched tag"; without a position just the text
    Position position;
};

struct Attribute {
    std::string_view name, value;
};

// What a handler gets to act on the running parse. Use it only during the call.
class Control {
public:
    Control(const Control&) = delete;
    Control& operator=(const Control&) = delete;

    // Ends the parse: no handler is called any more, and the running feed(), finish() or parse() returns
    // errc::aborted.
    void stop() noexcept
    {
        stopped_ = true;
        XML_StopParser(parser_, XML_FALSE);
    }

    // Where the event being handled starts.
    Position position() const noexcept
    {
        return {XML_GetCurrentLineNumber64(parser_), XML_GetCurrentColumnNumber64(parser_)};
    }

protected:
    explicit Control(XML_Parser parser) noexcept : parser_(parser) {}
    ~Control() { XML_ParserFree(parser_); }

    XML_Parser parser_;
    bool stopped_ = false;
};

// Any of them may stay empty. All text is UTF-8, whatever the document's encoding, and every string_view
// and the attribute list are valid only during the call: copy what you keep.
// A handler may throw: the parse stops, and feed(), finish() or parse() throws the same exception.
struct Handlers {
    // Attributes in document order, then those the document's DTD declares a default for (unless a %name;
    // comes before the declaration, see Parser).
    std::function<void(Control&, std::string_view name, const std::vector<Attribute>& attributes)> startElement;
    std::function<void(Control&, std::string_view name)> endElement; // also for <a/>
    // One run of text can come in many calls: at least one per line, entity and chunk of input.
    std::function<void(Control&, std::string_view text)> characterData;
    std::function<void(Control&, std::string_view text)> comment;
    std::function<void(Control&, std::string_view target, std::string_view data)> processingInstruction;
};

struct Options {
    // Not '\0': turns on namespace processing. Names in a namespace become URI + separator + local name.
    // Use a character that no URI contains, such as '|' or '\n': Expat then rejects a document that puts
    // it into a namespace URI. With ':' or '/' a document can forge names.
    char namespaceSeparator = '\0';
    // Protection against entity expansion ("billion laughs"): a parse fails with
    // errc::amplification_limit_breach once the document and what its entities expand to exceed
    // `amplificationThreshold` bytes and `maxAmplification` times the document's own size.
    // Not set: Expat's defaults, 8 MiB and 100.
    std::optional<double> maxAmplification; // 1 or more
    std::optional<std::uint64_t> amplificationThreshold;
};

namespace shared {

// The object C holds as user data. On the heap, so it stays put when the Parser moves.
struct State : Control {
    // parser_ is NULL when there is no memory for it; the setters accept that.
    State(Handlers h, char separator) noexcept
        : Control(separator ? XML_ParserCreateNS(nullptr, separator) : XML_ParserCreate(nullptr)), handlers(std::move(h))
    {
        XML_SetUserData(parser_, this);
        if (handlers.startElement)
            XML_SetStartElementHandler(parser_, onStartElement);
        if (handlers.endElement)
            XML_SetEndElementHandler(parser_, onEndElement);
        if (handlers.characterData)
            XML_SetCharacterDataHandler(parser_, onCharacterData);
        if (handlers.comment)
            XML_SetCommentHandler(parser_, onComment);
        if (handlers.processingInstruction)
            XML_SetProcessingInstructionHandler(parser_, onProcessingInstruction);
    }

    // No exception may cross the C frames: it is kept here and rethrown when C has returned.
    template <class F>
    static void call(void* self, F f) noexcept
    {
        State& s = *static_cast<State*>(self);
        if (s.stopped_) // C still reports some events after a stop, such as the end of <a/>
            return;
        try {
            f(s);
        } catch (...) {
            s.exception = std::current_exception();
            s.stop();
        }
    }

    static void XMLCALL onStartElement(void* self, const XML_Char* name, const XML_Char** atts)
    {
        call(self, [&](State& s) {
            s.attributes.clear();
            for (; *atts; atts += 2)
                s.attributes.push_back({atts[0], atts[1]});
            s.handlers.startElement(s, name, s.attributes);
        });
    }
    static void XMLCALL onEndElement(void* self, const XML_Char* name)
    {
        call(self, [&](State& s) { s.handlers.endElement(s, name); });
    }
    static void XMLCALL onCharacterData(void* self, const XML_Char* text, int length)
    {
        call(self, [&](State& s) { s.handlers.characterData(s, {text, static_cast<std::size_t>(length)}); });
    }
    static void XMLCALL onComment(void* self, const XML_Char* text)
    {
        call(self, [&](State& s) { s.handlers.comment(s, text); });
    }
    static void XMLCALL onProcessingInstruction(void* self, const XML_Char* target, const XML_Char* data)
    {
        call(self, [&](State& s) { s.handlers.processingInstruction(s, target, data); });
    }

    using Control::parser_;
    using Control::stopped_;
    Handlers handlers;
    std::vector<Attribute> attributes; // kept between calls to reuse its memory
    std::exception_ptr exception;
    bool running = false;   // C is on the stack
    bool abandoned = false; // the Parser was destroyed by a handler: run() deletes this
    bool failed = false;    // the document is broken: C is not called again
};

// XML_ParserFree does nothing inside a handler (the parser would leak), so then run() frees it.
struct Close {
    void operator()(State* s) const noexcept
    {
        if (s->running) {
            s->abandoned = true;
            s->stop();
        } else {
            delete s;
        }
    }
};

inline std::string text(Position p)
{
    return "line " + std::to_string(p.line) + ", column " + std::to_string(p.column);
}

} // namespace shared
} // namespace expat

// C++23: std::expected and std::span. Older: the header-only tl::expected and span-lite (which
// itself uses std::span in C++20), fetched by CMake and installed next to this header.
// Each variant opens its own inline namespace, so a program mixing C++17 and C++23 targets gets
// distinct symbols instead of one inline function name with two different return types.
#if __has_include(<version>)
#include <version>
#endif
#if defined(__cpp_lib_expected) && __cpp_lib_expected >= 202202L
#include <expected>
#include <span>
namespace expat { inline namespace cxx23 {
using std::expected;
using std::span;
using std::unexpected;
#else
#include <nonstd/span.hpp>
#include <tl/expected.hpp>
namespace expat { inline namespace cxx17 {
using nonstd::span;
using tl::expected;
using tl::unexpected;
#endif

template <class T>
using Result = expected<T, Error>;

// The exception API for every function: throws std::system_error, whose what() is Error::message.
template <class T>
T orThrow(Result<T> r)
{
    if (!r) {
        const Error& e = r.error();
        if (e.position.line == 0)
            throw std::system_error(e.code);
        throw std::system_error(e.code, shared::text(e.position)); // what() appends the code's text
    }
    if constexpr (!std::is_void_v<T>)
        return std::move(*r);
}

namespace detail {

inline unexpected<Error> fail(XML_Error e, Position p = {})
{
    const std::error_code code(e, category());
    return unexpected<Error>(Error{code, p.line ? shared::text(p) + ": " + code.message() : code.message(), p});
}

// One XML_Parse64 call. Uses nothing of the Parser after it: a handler may have moved or destroyed it.
inline Result<void> run(shared::State* s, std::string_view xml, bool last)
{
    if (!s || s->running) // moved-from object (C's own answer for NULL), or a call from inside a handler
        return fail(XML_ERROR_INVALID_ARGUMENT);
    if (!s->failed) {
        s->running = true;
        const XML_Status status = XML_Parse64(s->parser_, xml.data(), xml.size(), last);
        s->running = false;
        const std::unique_ptr<shared::State> abandoned(s->abandoned ? s : nullptr);
        const bool stopped = std::exchange(s->stopped_, false);
        if (s->exception)
            std::rethrow_exception(std::exchange(s->exception, nullptr));
        if (stopped) // whatever C says: it can miss a stop at the very end of the input
            return fail(XML_ERROR_ABORTED, s->position());
        if (status != XML_STATUS_ERROR)
            return {};
        s->failed = true; // Expat can forget the error and accept the rest of the document
    }
    return fail(XML_GetErrorCode(s->parser_), s->position());
}

} // namespace detail

// Streaming parser of one document. Owns an XML_Parser; move-only.
// External entities, the external DTD included, are never loaded, and parameter entities (%name;) are never
// expanded. As in C, what is lost with them is lost without an error:
// - a reference to an external entity is skipped (in an attribute value: errc::attribute_external_entity_ref);
// - after a %name; the rest of the DTD is ignored: its entities and attribute defaults do not exist;
// - with an external DTD or a %name;, references to entities that do not exist are skipped, also in
//   attribute values.
// A document that says standalone='yes' keeps the rest of its DTD, and gets errc::undefined_entity instead.
// feed() and finish() give errc::invalid_argument on a moved-from object and when called from inside a
// handler of the same Parser. A handler may move or destroy its Parser; destroying it stops the parse.
class Parser {
public:
    // Errors: no_memory, invalid_argument (maxAmplification below 1 or NaN).
    static Result<Parser> create(Handlers handlers, const Options& options = {})
    {
        Parser p(std::move(handlers), options.namespaceSeparator);
        const XML_Parser c = p.state_->parser_;
        if (!c)
            return detail::fail(XML_ERROR_NO_MEMORY);
        if ((options.maxAmplification
             && XML_SetPropertyDouble(c, XML_PROP_BILLION_LAUGHS_MAXIMUM_AMPLIFICATION, *options.maxAmplification)
                    != XML_PROP_ERROR_NONE)
            || (options.amplificationThreshold
                && XML_SetPropertyUInt64(c, XML_PROP_BILLION_LAUGHS_ACTIVATION_THRESHOLD,
                                         *options.amplificationThreshold)
                       != XML_PROP_ERROR_NONE))
            return detail::fail(XML_ERROR_INVALID_ARGUMENT);
        return p;
    }

    // Parses the next piece of the document, cut anywhere. Expat may hold back a token that is not complete
    // and report it during a later call. Errors: any errc that describes a broken document, aborted
    // (Control::stop), no_memory, finished (after finish(), a stop or an exception).
    // After a broken document every call gives the same error again.
    Result<void> feed(std::string_view xml) { return detail::run(state_.get(), xml, false); }

    // Parses the last piece, if any, and checks that the document is complete. Errors: as feed().
    Result<void> finish(std::string_view xml = {}) { return detail::run(state_.get(), xml, true); }

private:
    Parser(Handlers handlers, char separator) : state_(new shared::State(std::move(handlers), separator)) {}
    std::unique_ptr<shared::State, shared::Close> state_;
};

// Parses a whole document. Errors: as Parser::create and Parser::feed.
inline Result<void> parse(std::string_view xml, Handlers handlers, const Options& options = {})
{
    Result<Parser> p = Parser::create(std::move(handlers), options);
    if (!p)
        return unexpected<Error>(std::move(p.error()));
    return p->finish(xml);
}

}} // namespace expat::cxx23 or expat::cxx17
