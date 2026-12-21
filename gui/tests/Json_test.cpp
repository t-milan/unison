#include "Json.h"

#include <cstdio>
#include <string>

namespace {

int gPassed = 0;
int gFailed = 0;

void check(const char* name, bool cond) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "FAIL: %s\n", name);
    }
}

void expectParseErr(const char* name, const std::string& input) {
    bool threw = false;
    try {
        (void)unison::json::parse(input);
    } catch (const unison::json::ParseError&) {
        threw = true;
    }
    check(name, threw);
}

} // namespace

int main() {
    using namespace unison::json;

    // Round-trip primitives and nested structures
    {
        Object root;
        root["id"]      = int64_t{9007199254740993LL};
        root["neg"]     = -42;
        root["flag"]    = true;
        root["nil"]     = nullptr;
        root["escaped"] = std::string("line1\nline2\t\"quoted\"\\slash\x01");
        Array items;
        items.emplace_back(1);
        items.emplace_back("hello");
        items.emplace_back(false);
        root["items"] = std::move(items);

        Value orig(std::move(root));
        std::string encoded = stringify(orig);
        Value decoded       = parse(encoded);
        check("roundtrip complex object", decoded == orig);
        check("int64 precision preserved", decoded.get("id")->asInt64() == 9007199254740993LL);
    }

    // UTF-16 surrogate pair decoding
    {
        Value emoji = parse("\"\\uD83D\\uDE00\"");
        check("surrogate pair decoded to UTF-8", emoji.asString() == "\xF0\x9F\x98\x80");
        Value accented = parse("\"\\u00e9\"");
        check("BMP \\uXXXX decoded to UTF-8", accented.asString() == "\xC3\xA9");
    }

    // Float formatting & parsing
    {
        Value f = parse("1.5e2");
        check("exponent float parsed", f.isDouble() && f.asDouble() == 150.0);
        check("NaN encoded as null", stringify(Value(std::nan(""))) == "null");
    }

    std::atomic<bool> stopped{true};
    bool cancelled = false;
    try {
        (void)parse("[1,2,3]", &stopped);
    } catch (const ParseError&) {
        cancelled = true;
    }
    check("shutdown can interrupt parsing a response", cancelled);

    // Malformed inputs rejected strictly
    expectParseErr("reject empty", "");
    expectParseErr("reject trailing garbage", "123 456");
    expectParseErr("reject trailing comma", "[1,2,]");
    expectParseErr("reject unquoted key", "{a:1}");
    expectParseErr("reject unescaped newline", "\"a\nb\"");
    expectParseErr("reject unpaired high surrogate", "\"\\uD83D\"");
    expectParseErr("reject unpaired low surrogate", "\"\\uDE00\"");
    expectParseErr("reject leading zero", "01");
    expectParseErr("reject excessive nesting", std::string(200, '[') + std::string(200, ']'));

    std::printf("C++ JSON tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
