#pragma once

// Minimal, strict, zero-dependency RFC 8259 JSON codec for Unison IPC.

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace unison::json {

struct Value;
using Array  = std::vector<Value>;

// Members in insertion order. Protocol objects have at most a few dozen, so
// scanning a flat list is faster than building and searching a tree.
class Object {
public:
    using Entry = std::pair<std::string, Value>;

    Object() = default;
    Object(std::initializer_list<Entry> init);

    Value& operator[](std::string_view key);
    Value* find(std::string_view key);
    const Value* find(std::string_view key) const;
    void insert_or_assign(std::string key, Value value);

    size_t size() const { return entries_.size(); }
    auto begin() const { return entries_.begin(); }
    auto end() const { return entries_.end(); }
    bool operator==(const Object& o) const; // ignores order

private:
    std::vector<Entry> entries_;
};

struct ParseError : public std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Value {
    using Storage = std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object>;
    Storage data;

    Value() : data(nullptr) {}
    Value(std::nullptr_t) : data(nullptr) {}
    Value(bool b) : data(b) {}
    Value(int n) : data(static_cast<int64_t>(n)) {}
    Value(int64_t n) : data(n) {}
    Value(double d) : data(d) {}
    Value(const char* s) : data(std::string(s)) {}
    Value(std::string s) : data(std::move(s)) {}
    Value(std::string_view s) : data(std::string(s)) {}
    Value(Array a) : data(std::move(a)) {}
    Value(Object o) : data(std::move(o)) {}

    bool isNull() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool isBool() const { return std::holds_alternative<bool>(data); }
    bool isInt() const { return std::holds_alternative<int64_t>(data); }
    bool isDouble() const { return std::holds_alternative<double>(data); }
    bool isNumber() const { return isInt() || isDouble(); }
    bool isString() const { return std::holds_alternative<std::string>(data); }
    bool isArray() const { return std::holds_alternative<Array>(data); }
    bool isObject() const { return std::holds_alternative<Object>(data); }

    bool asBool(bool def = false) const { return isBool() ? std::get<bool>(data) : def; }
    int64_t asInt64(int64_t def = 0) const {
        if (isInt()) return std::get<int64_t>(data);
        if (isDouble()) return static_cast<int64_t>(std::get<double>(data));
        return def;
    }
    int asInt(int def = 0) const { return static_cast<int>(asInt64(def)); }
    double asDouble(double def = 0.0) const {
        if (isDouble()) return std::get<double>(data);
        if (isInt()) return static_cast<double>(std::get<int64_t>(data));
        return def;
    }
    const std::string& asString() const {
        static const std::string kEmpty;
        return isString() ? std::get<std::string>(data) : kEmpty;
    }
    std::string asString(std::string def) const { return isString() ? std::get<std::string>(data) : std::move(def); }
    const Array& asArray() const {
        static const Array kEmpty;
        return isArray() ? std::get<Array>(data) : kEmpty;
    }
    const Object& asObject() const {
        static const Object kEmpty;
        return isObject() ? std::get<Object>(data) : kEmpty;
    }

    // Move the string out, leaving an empty one. Empty for other types.
    std::string takeString() { return isString() ? std::move(std::get<std::string>(data)) : std::string(); }

    const Value* get(std::string_view key) const {
        const auto* obj = std::get_if<Object>(&data);
        return obj ? obj->find(key) : nullptr;
    }

    Value* get(std::string_view key) {
        auto* obj = std::get_if<Object>(&data);
        return obj ? obj->find(key) : nullptr;
    }

    bool operator==(const Value& o) const { return data == o.data; }
    bool operator!=(const Value& o) const { return !(*this == o); }
};

inline Object::Object(std::initializer_list<Entry> init) {
    for (const auto& [key, value] : init) insert_or_assign(key, value);
}

inline const Value* Object::find(std::string_view key) const {
    for (const auto& entry : entries_)
        if (entry.first == key) return &entry.second;
    return nullptr;
}

inline Value* Object::find(std::string_view key) {
    return const_cast<Value*>(static_cast<const Object*>(this)->find(key));
}

inline Value& Object::operator[](std::string_view key) {
    if (auto* value = find(key)) return *value;
    return entries_.emplace_back(std::string(key), Value()).second;
}

inline void Object::insert_or_assign(std::string key, Value value) {
    if (auto* old = find(key)) {
        *old = std::move(value);
        return;
    }
    if (entries_.empty()) entries_.reserve(8);
    entries_.emplace_back(std::move(key), std::move(value));
}

inline bool Object::operator==(const Object& o) const {
    return size() == o.size() && std::all_of(begin(), end(), [&](const Entry& entry) {
        const auto* other = o.find(entry.first);
        return other && *other == entry.second;
    });
}

namespace detail {

inline void appendEscaped(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

inline void stringifyValue(std::string& out, const Value& v) {
    if (v.isNull()) {
        out += "null";
    } else if (v.isBool()) {
        out += std::get<bool>(v.data) ? "true" : "false";
    } else if (v.isInt()) {
        out += std::to_string(std::get<int64_t>(v.data));
    } else if (v.isDouble()) {
        double d = std::get<double>(v.data);
        if (!std::isfinite(d)) {
            out += "null";
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.17g", d);
            std::string s(buf);
            if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
                s.find('E') == std::string::npos) {
                s += ".0";
            }
            out += s;
        }
    } else if (v.isString()) {
        appendEscaped(out, std::get<std::string>(v.data));
    } else if (v.isArray()) {
        out.push_back('[');
        const auto& arr = std::get<Array>(v.data);
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) out.push_back(',');
            stringifyValue(out, arr[i]);
        }
        out.push_back(']');
    } else if (v.isObject()) {
        out.push_back('{');
        const auto& obj = std::get<Object>(v.data);
        bool first      = true;
        for (const auto& [k, val] : obj) {
            if (!first) out.push_back(',');
            first = false;
            appendEscaped(out, k);
            out.push_back(':');
            stringifyValue(out, val);
        }
        out.push_back('}');
    }
}

class Parser {
public:
    explicit Parser(std::string_view src, const std::atomic<bool>* stop) : src_(src), stop_(stop) {}

    Value parse() {
        Value v = parseValue(0);
        skipWs();
        if (pos_ != src_.size()) fail("trailing garbage after JSON value");
        return v;
    }

private:
    static constexpr int kMaxDepth = 128;

    [[noreturn]] void fail(const char* msg) const {
        throw ParseError("JSON parse error at offset " + std::to_string(pos_) + ": " + msg);
    }

    void skipWs() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    char next() {
        if (pos_ >= src_.size()) fail("unexpected end of input");
        return src_[pos_++];
    }

    void expect(std::string_view lit) {
        if (pos_ + lit.size() > src_.size() || src_.substr(pos_, lit.size()) != lit) {
            fail("unexpected literal");
        }
        pos_ += lit.size();
    }

    uint32_t parseHex4() {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c     = next();
            uint32_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(10 + c - 'A');
            else fail("invalid hex digit in \\u escape");
            v = (v << 4) | d;
        }
        return v;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    std::string parseString() {
        if (next() != '"') fail("expected '\"'");
        std::string out;
        while (true) {
            // Copy everything up to the next character that needs attention.
            const size_t start = pos_;
            while (pos_ < src_.size() && static_cast<unsigned char>(src_[pos_]) >= 0x20 &&
                   src_[pos_] != '"' && src_[pos_] != '\\')
                ++pos_;
            out.append(src_.data() + start, pos_ - start);
            unsigned char c = static_cast<unsigned char>(next());
            if (c == '"') return out;
            if (c < 0x20) fail("unescaped control character in string");
            if (c == '\\') {
                char esc = next();
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t u1 = parseHex4();
                    if (u1 >= 0xD800 && u1 <= 0xDBFF) {
                        if (pos_ + 2 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') {
                            fail("unpaired high UTF-16 surrogate");
                        }
                        pos_ += 2;
                        uint32_t u2 = parseHex4();
                        if (u2 < 0xDC00 || u2 > 0xDFFF) fail("invalid low UTF-16 surrogate");
                        uint32_t cp = 0x10000 + (((u1 - 0xD800) << 10) | (u2 - 0xDC00));
                        appendUtf8(out, cp);
                    } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
                        fail("unexpected low UTF-16 surrogate");
                    } else {
                        appendUtf8(out, u1);
                    }
                    break;
                }
                default: fail("invalid escape sequence");
                }
            }
        }
    }

    Value parseNumber() {
        size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) fail("invalid number");
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            ++pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            fail("invalid number");
        }
        bool isFloat = false;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') fail("expected digit after '.'");
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') fail("expected digit in exponent");
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        // Whole numbers up to 2^53, including file times such as 1700000000.0,
        // convert exactly without the slow general parser.
        std::string_view digits = src_.substr(start, pos_ - start);
        const bool whole        = isFloat && digits.size() > 2 && digits.substr(digits.size() - 2) == ".0";
        if (whole) digits.remove_suffix(2);
        if (!isFloat || whole) {
            int64_t v = 0;
            auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), v);
            if (error == std::errc() && end == digits.data() + digits.size()) {
                if (!whole) return Value(v);
                if (v != 0 && v <= (int64_t{1} << 53) && v >= -(int64_t{1} << 53)) return Value(static_cast<double>(v));
            }
        }
        std::string raw(src_.substr(start, pos_ - start));
        char* end = nullptr;
        errno     = 0;
        double d  = std::strtod(raw.c_str(), &end);
        if (errno != 0 || end != raw.c_str() + raw.size()) fail("number out of range");
        return Value(d);
    }

    Value parseValue(int depth) {
        if (stop_ && stop_->load(std::memory_order_relaxed)) fail("cancelled");
        if (depth > kMaxDepth) fail("maximum nesting depth exceeded");
        skipWs();
        if (pos_ >= src_.size()) fail("unexpected end of input");
        char c = src_[pos_];
        if (c == 'n') {
            expect("null");
            return Value(nullptr);
        }
        if (c == 't') {
            expect("true");
            return Value(true);
        }
        if (c == 'f') {
            expect("false");
            return Value(false);
        }
        if (c == '"') return Value(parseString());
        if (c == '[') return parseArray(depth + 1);
        if (c == '{') return parseObject(depth + 1);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("unexpected character");
    }

    Value parseArray(int depth) {
        ++pos_; // '['
        Array arr;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return Value(std::move(arr));
        }
        while (true) {
            arr.push_back(parseValue(depth));
            skipWs();
            char c = next();
            if (c == ']') return Value(std::move(arr));
            if (c != ',') fail("expected ',' or ']' in array");
        }
    }

    Value parseObject(int depth) {
        ++pos_; // '{'
        Object obj;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return Value(std::move(obj));
        }
        while (true) {
            skipWs();
            std::string key = parseString();
            skipWs();
            if (next() != ':') fail("expected ':' after object key");
            Value val = parseValue(depth);
            obj.insert_or_assign(std::move(key), std::move(val));
            skipWs();
            char c = next();
            if (c == '}') return Value(std::move(obj));
            if (c != ',') fail("expected ',' or '}' in object");
        }
    }

    std::string_view src_;
    const std::atomic<bool>* stop_;
    size_t pos_ = 0;
};

} // namespace detail

inline std::string stringify(const Value& v) {
    std::string out;
    out.reserve(128);
    detail::stringifyValue(out, v);
    return out;
}

inline Value parse(std::string_view s, const std::atomic<bool>* stop = nullptr) {
    return detail::Parser(s, stop).parse();
}

} // namespace unison::json
