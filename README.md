<p align="center">
  <img width="490" src="docs/logo.svg" alt="expat-cpp: xml parsing for modern C++">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-17%20%7C%2023-db2777?style=flat-square" alt="C++17 and C++23">
  <img src="https://img.shields.io/badge/Expat-2.11.0-f97316?style=flat-square" alt="Expat 2.11.0">
  <img src="https://img.shields.io/badge/wrapper-one%20header-0ea5e9?style=flat-square" alt="the wrapper is one header">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3fb950?style=flat-square" alt="MIT license"></a>
</p>

<p align="center">
  <a href="#-quick-start">Quick start</a> ·
  <a href="#-api">API</a> ·
  <a href="#-errors">Errors</a> ·
  <a href="#-differences-from-the-c-api">Differences from C</a>
</p>

<h1></h1>

<img align="right" width="50%" src="docs/typed.svg" alt="The same job: 27 lines in C, 8 with expat-cpp">

**The Expat you know, without the pain of C.**

A small C++17/C++23 wrapper for [Expat](https://libexpat.github.io/) 2.11.0, the XML parser in C that reads a document part by part.

- **Easy:** events go to normal lambdas, text comes as `std::string_view`.
- **Safe:** the parser frees itself, and a lambda can throw.
- **Clear:** errors are values (`std::expected`) with the line and column, or exceptions with `expat::orThrow`.
- **Small:** one header, C++17 or C++23.
- **Tested:** 9271 documents compared with the C library, event by event.

<br clear="right">

## 🚀 Quick start

### Step 1. Add it to your project

<details>
<summary><b>As a subfolder</b></summary>
<br>

```cmake
add_subdirectory(expat-cpp)
target_link_libraries(my_app PRIVATE expat_cpp::expat_cpp)
```

</details>

<details>
<summary><b>As an installed package</b></summary>
<br>

First `cmake --install build --prefix <folder>`, then:

```cmake
find_package(expat_cpp CONFIG REQUIRED) # with -DCMAKE_PREFIX_PATH=<folder>
target_link_libraries(my_app PRIVATE expat_cpp::expat_cpp)
```

The install puts `expat.h`, the Expat library and the two C++17 headers in `expat_cpp` subfolders, so it does not overwrite the files of a system Expat. The target also sets `XML_STATIC` and `XML_GE=1`. Without them `expat.h` looks for a DLL on Windows and does not declare the limits for entities.

</details>

### Step 2. Use it

```cpp
#include <expat.hpp>
#include <cstdio>
#include <string>

int main()
{
    std::string title;
    bool inTitle = false;

    expat::Handlers h;
    h.startElement = [&](expat::Control&, std::string_view name, const std::vector<expat::Attribute>& attributes) {
        inTitle = name == "title";
        for (const expat::Attribute& a : attributes)
            std::printf("%s = %s\n", std::string(a.name).c_str(), std::string(a.value).c_str());
    };
    h.endElement = [&](expat::Control&, std::string_view) { inTitle = false; };
    h.characterData = [&](expat::Control&, std::string_view text) {
        if (inTitle)
            title += text; // one text can come in several parts
    };

    const auto r = expat::parse("<book id='7'><title>Emma</title></book>", h);
    if (!r) {
        std::fprintf(stderr, "%s\n", r.error().message.c_str()); // e.g. "line 1, column 26: mismatched tag"
        return 1;
    }
    std::printf("%s\n", title.c_str());
}
```

In parts, when the document comes from a file or a network, here with exceptions (`expat::orThrow` throws `std::system_error`):

```cpp
auto parser = expat::orThrow(expat::Parser::create(h));
std::ifstream file("book.xml", std::ios::binary);
std::vector<char> buf(64 * 1024);
while (file.read(buf.data(), buf.size()) || file.gcount() > 0)
    expat::orThrow(parser.feed({buf.data(), static_cast<std::size_t>(file.gcount())}));
expat::orThrow(parser.finish()); // only now you know that the document is complete
```

Stopping in a handler, here at the first element that the program does not know:

```cpp
h.startElement = [&](expat::Control& control, std::string_view name, const std::vector<expat::Attribute>&) {
    if (name != "book") {
        std::printf("unknown element in line %llu\n", static_cast<unsigned long long>(control.position().line));
        control.stop(); // parse() will return expat::errc::aborted
    }
};
```

## 📖 API

| Call | What it does |
|---|---|
| `expat::parse(xml, handlers, options = {})` | Parses a whole document, without copying it. |
| `expat::Parser::create(handlers, options = {})` | Creates a parser for one document (`XML_ParserCreate`, `XML_ParserCreateNS`). |
| `Parser::feed(xml)` | Parses the next part, cut in any place (`XML_Parse64`). |
| `Parser::finish(xml = {})` | Parses the last part and checks that the document is complete. |
| `expat::Handlers` | Functions called while parsing: `startElement`, `endElement`, `characterData`, `comment`, `processingInstruction`. Each one can stay empty. |
| `expat::Control` | The first argument of every handler: `stop()` ends the parsing, `position()` gives the place of the event. |
| `expat::Attribute` | `name` and `value`. |
| `expat::Options` | `namespaceSeparator`, `maxAmplification`, `amplificationThreshold` (see below). |
| `expat::Position` | `line` from 1 and `column` from 0, counted in characters, not in bytes: the same numbers as in C. |
| `expat::Result<T>` | `expat::expected<T, expat::Error>` |
| `expat::expected`, `expat::span` | `std::expected` and `std::span` when the standard library has them (C++23, C++20); in C++17 `tl::expected` and `nonstd::span` (span-lite) with almost the same interface. |
| `expat::orThrow(result)` | Returns the value or throws `std::system_error` with the same code; `what()` is `Error::message`. |

<details>
<summary><b>Good to know</b></summary>
<br>

- Texts in handlers are always UTF-8, whatever encoding the document has. `std::string_view` and the list of attributes are valid **only during the call**: copy what you want to keep.
- `characterData` gets one text in several parts: line ends, entities and the borders of the parts from `feed` split it.
- Attributes come in the order of the document, and after them those with a default value from the DTD in the document (if there is no `%name;` before their declaration, see [Security](#-security)).
- `feed` can keep an incomplete token and report it in a later call, at the latest in `finish`. With this Expat protects itself from quadratic time on long tokens.
- A document can have any length, also over `INT_MAX` bytes in one part. `parse` does not copy it, and `feed` copies a part to the buffer of the parser from the second part on.
- Expat knows the encodings UTF-8, UTF-16, ISO-8859-1 and US-ASCII; others are the error `unknown_encoding`.

</details>

## 🏷️ Namespaces

`options.namespaceSeparator = '|'` turns on namespaces: the element `<p:x>` with `xmlns:p='urn:a'` has the name `urn:a|x`. Choose a character that is not in a URI, e.g. `'|'` or `'\n'`: Expat then rejects a document that puts it in the address of a namespace (`syntax`). With `':'` or `'/'` a document can fake a name. By default (`'\0'`) names are the same as in the document, with the prefix.

## 🧵 Handlers, exceptions, threads

- A handler can throw an exception. It does not go through the C code: the wrapper stops the parser, and after C returns it throws the same exception from `feed`, `finish` or `parse`.
- After `stop()` and after an exception no handler is called, and later calls return `finished`.
- A handler can move its own `Parser` (parsing goes on) or destroy it (parsing ends, `feed` returns `aborted`). `feed` and `finish` of the same parser from inside a handler return `invalid_argument` and break nothing; another parser works there as usual.
- You can move a `Parser`, but you cannot copy it. An object after a move returns `invalid_argument`.
- Separate parsers can work in separate threads; do not use one parser from two threads at the same time.

## 🔒 Security

- **External entities are never loaded**, an external DTD is not loaded either, and parameter entities (`%name;`) are never expanded. What is lost because of this is lost **without an error**, as in C:
  - A reference to an external entity in the content disappears (in the value of an attribute it gives the error `attribute_external_entity_ref`).
  - After `%name;` Expat ignores the rest of the DTD: entities and default attributes declared later do not exist.
  - When a document has an external DTD or `%name;`, references to entities that do not exist disappear from the content and from attributes.

  A document with `standalone='yes'` keeps the rest of its DTD, and an entity that does not exist is the error `undefined_entity` there.
- **The protection from "billion laughs" is always on.** The default limits of Expat 2.11.0: parsing ends with the error `amplification_limit_breach` when the document together with its expanded entities is over 8 MiB and also over 100 times its own size. You can change them with `options.amplificationThreshold` (bytes) and `options.maxAmplification` (at least 1).
- Expat also has a separate memory limit (100 × the size of the document, from 64 MiB). The wrapper does not change it; going over it is `no_memory`.
- This does not limit normal big documents: check the size of the input yourself.

## 🚨 Errors

`result.error()` is `expat::Error { std::error_code code; std::string message; Position position; }`. `code` has the value of `XML_ERROR_*` from C and the category `expat::category()` with the name `"expat"`. Compare it with `expat::errc`: `e.code == expat::errc::tag_mismatch`. The names are the names from C without `XML_ERROR_`, in small letters. `message` is the place and the text from `XML_ErrorString`, e.g. `line 3, column 12: mismatched tag`. An error without a place in the document has `position.line == 0` and only the text.

| `expat::errc` | When |
|---|---|
| `invalid_token`, `tag_mismatch`, `duplicate_attribute`, `undefined_entity`, `syntax`, ... | the document is damaged |
| `no_elements`, `unclosed_token`, `partial_char`, `unclosed_cdata_section` | the document is empty or ends too early (`finish`, `parse`) |
| `unbound_prefix`, `reserved_prefix_xml`, ... | wrong namespaces, when they are turned on |
| `amplification_limit_breach` | entities expand over the limit |
| `aborted` | a handler called `stop()` or destroyed its parser |
| `finished` | a call after `finish`, after `stop()` or after an exception from a handler |
| `invalid_argument` | `maxAmplification` below 1; a parser after a move; a call from inside a handler |
| `no_memory` | Expat did not get memory |

After an error in the document every later call returns the same error: create a new parser.

## 🔍 Differences from the C API

The wrapper does exactly the same as the C API. The test checks this mostly on bad data: 9271 times (5879 times with an error) it gives both of them the same document in the same parts, and compares every call of a handler with its data and position, the error code, the line, the column and the text. It uses documents cut and split in every place, given byte by byte, with every byte damaged, bad UTF-8 and UTF-16, NUL bytes, wrong nesting, repeated attributes, entity bombs, `stop()` and an exception in every event. The differences below are there on purpose. They are fixes:

<details>
<summary><b>Show all 6 differences</b></summary>
<br>

1. **An error stays.** Expat 2.11.0 can forget an error: after `XML_ERROR_TAG_MISMATCH` the next small part, and even the last call, returns `XML_STATUS_OK`, so a damaged document looks good. The wrapper remembers the first error.
2. **After `stop()` nothing more comes.** After `XML_StopParser` C still calls some handlers, e.g. the end of `<a/>`.
3. **`stop()` is always `aborted`.** After a stop in the last event C can return another error, e.g. `XML_ERROR_NO_ELEMENTS`.
4. **A call from inside a handler** is `invalid_argument`. C returns `XML_STATUS_ERROR`, but does not set an error code, so `XML_GetErrorCode` gives the previous one, usually `XML_ERROR_NONE`.
5. **Destroying the parser in a handler.** `XML_ParserFree` then does nothing, and the memory leaks. The wrapper stops the parser and frees it just after C returns.
6. **The separator `'\0'`** turns off namespaces. In C it joins the address and the name without a separator, so you cannot split them.

</details>

## 🔧 For developers

<details>
<summary><b>Build and test</b></summary>
<br>

You need CMake 3.24 or newer and a compiler with C++17 or newer. CMake downloads Expat with FetchContent (git, the release tag from the first `GIT_TAG` in `CMakeLists.txt`) and builds it with its own CMake files as a static library, without `xmlwf`, examples, tests and documentation. It also downloads two headers that replace missing types in C++17: [tl::expected](https://github.com/TartanLlama/expected) v1.3.1 and [span-lite](https://github.com/martinmoene/span-lite) v0.11.0. C++23 does not use them.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

```powershell
cmake --build build --config Release
```

```powershell
ctest --test-dir build -C Release --output-on-failure
```

</details>

<details>
<summary><b>CI</b></summary>
<br>

- **CI** (`.github/workflows/ci.yml`) builds the project and runs the tests on every push to `main` and every PR: GCC and Clang on Ubuntu, MSVC on Windows, in Debug and Release (C++23), GCC in C++17, and GCC with ASan and UBSan (leaks, double free, access outside a buffer, undefined behavior). After the tests it installs the package and builds `test/consumer` with `find_package`, like another project would.
- **Upstream** (`.github/workflows/upstream.yml`) checks every Monday if there is a newer Expat release tag. If yes, it updates the first `GIT_TAG`, builds, runs the tests and opens an issue `Upstream <tag>: tests passed/failed` with the result and a ready change for `CMakeLists.txt` (one issue for each release). You can also start it by hand (Actions → Upstream → Run workflow).

</details>

## 🚧 Limits

- Not supported: loading external entities, handlers for the DTD, CDATA sections and namespace declarations, your own encodings and allocators, pause and resume (`XML_ResumeParser`), using a parser again (`XML_ParserReset`), a document tree (DOM) and writing XML.
- Expat checks that the syntax is correct, not that the document follows a DTD or a schema.
- Handlers and the list of attributes are normal `std::function` and `std::vector`: when there is no memory for them, you get `std::bad_alloc`.
- In MSVC, Expat is built with the dynamic CRT (`/MD`). A project with `/MT` must set `EXPAT_MSVC_STATIC_CRT=ON`.

## 📄 License

Expat uses the MIT license (file `COPYING` in its source) and is linked statically here. The wrapper itself uses the MIT license (file `LICENSE`). The two C++17 headers installed with the package have their own licenses: tl::expected CC0, span-lite Boost Software License 1.0.

---

🤖 AI model used: Claude Opus 5.6 eXtra
