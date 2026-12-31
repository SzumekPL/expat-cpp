#ifdef _WIN32
#include <windows.h> // without NOMINMAX on purpose: its min/max macros must not break expat.hpp
#endif
#include <expat.hpp>

int main()
{
    std::string text;
    expat::Handlers handlers;
    handlers.characterData = [&](expat::Control&, std::string_view s) { text += s; };
    const auto good = expat::parse("<a>hi</a>", handlers);
    const auto bad = expat::parse("<a></b>", handlers);
    return good && text == "hi" && !bad && bad.error().code == expat::errc::tag_mismatch ? 0 : 1;
}
