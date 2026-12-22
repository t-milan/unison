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

    // Objects keep insertion order, compare without it and keep the last duplicate
    {
        Object o{{"b", 1}, {"a", 2}};
        check("object order kept", stringify(Value(o)) == "{\"b\":1,\"a\":2}");
        check("object equality ignores order", parse("{\"a\":2,\"b\":1}") == Value(o));
        check("object equality checks members", parse("{\"a\":2,\"c\":1}") != Value(o));
        Value dup = parse("{\"a\":1,\"b\":2,\"a\":3}");
        check("last duplicate member wins", dup.asObject().size() == 2 && dup.get("a")->asInt() == 3);
        check("missing member", dup.get("c") == nullptr);
        Value moved = parse("[\"plain text\",\"esc\\taped \\\\ end\"]");
        auto& items = std::get<Array>(moved.data);
        check("strings with and without escapes", items[1].asString() == "esc\taped \\ end");
        check("take string", items[0].takeString() == "plain text" && items[0].asString().empty());
        check("unterminated string offset", [] {
            try { (void)parse("\"abc"); } catch (const ParseError&) { return true; }
            return false;
        }());
    }

    // Whole numbers take a faster path with the same results
    {
        Value t = parse("1700000000.0");
        check("whole float stays a double", t.isDouble() && t.asDouble() == 1700000000.0);
        check("negative whole float", parse("-3.0").asDouble() == -3.0);
        check("negative zero keeps its sign", std::signbit(parse("-0.0").asDouble()));
        check("large whole float", parse("123456789012345678901234567890.0").asDouble() == 123456789012345678901234567890.0);
        check("above 2^53", parse("9007199254740993.0").asDouble() == std::strtod("9007199254740993.0", nullptr));
        check("smallest int64", parse("-9223372036854775808").asInt64() == INT64_MIN);
        check("int64 overflow becomes double", parse("9223372036854775808").isDouble());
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
