#include "knowledge_base/Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace quanta::kb {

Json::Json(const std::vector<std::string>& strings) : value_(Array{}) {
    auto& arr = std::get<Array>(value_);
    for (const auto& s : strings) arr.emplace_back(s);
}

namespace {
[[noreturn]] void typeError(const char* wanted) {
    throw std::runtime_error(std::string("Json value is not ") + wanted);
}
const Json& nullJson() {
    static const Json null;
    return null;
}
}  // namespace

bool Json::asBool() const {
    if (!isBool()) typeError("a bool");
    return std::get<bool>(value_);
}
double Json::asNumber() const {
    if (!isNumber()) typeError("a number");
    return std::get<double>(value_);
}
const std::string& Json::asString() const {
    if (!isString()) typeError("a string");
    return std::get<std::string>(value_);
}
const Json::Array& Json::asArray() const {
    if (!isArray()) typeError("an array");
    return std::get<Array>(value_);
}
Json::Array& Json::asArray() {
    if (!isArray()) typeError("an array");
    return std::get<Array>(value_);
}
const Json::Object& Json::asObject() const {
    if (!isObject()) typeError("an object");
    return std::get<Object>(value_);
}
Json::Object& Json::asObject() {
    if (!isObject()) typeError("an object");
    return std::get<Object>(value_);
}

bool Json::contains(const std::string& key) const {
    return isObject() && std::get<Object>(value_).count(key) > 0;
}

const Json& Json::operator[](const std::string& key) const {
    if (!isObject()) return nullJson();
    const auto& obj = std::get<Object>(value_);
    auto it = obj.find(key);
    return it == obj.end() ? nullJson() : it->second;
}

Json& Json::operator[](const std::string& key) {
    if (isNull()) value_ = Object{};
    return asObject()[key];
}

void Json::erase(const std::string& key) {
    if (isObject()) std::get<Object>(value_).erase(key);
}

std::string Json::getString(const std::string& key, const std::string& def) const {
    const Json& v = (*this)[key];
    return v.isString() ? v.asString() : def;
}

double Json::getNumber(const std::string& key, double def) const {
    const Json& v = (*this)[key];
    return v.isNumber() ? v.asNumber() : def;
}

std::vector<std::string> Json::getStringArray(const std::string& key) const {
    std::vector<std::string> out;
    const Json& v = (*this)[key];
    if (v.isArray()) {
        for (const auto& item : v.asArray()) {
            if (item.isString()) out.push_back(item.asString());
        }
    }
    return out;
}

// ------------------------------------------------------------------ serialize
namespace {

constexpr unsigned char kAsciiControlLimit = 0x20;
constexpr size_t kEscapeBufferSize = 8;
constexpr size_t kNumberBufferSize = 32;
constexpr double kMaxExactIntDouble = 1e15;
constexpr int kHexEscapeDigits = 4;
constexpr unsigned kHexShiftBits = 4;
constexpr uint32_t kUtf8OneByteMax = 0x80;
constexpr uint32_t kUtf8TwoByteMax = 0x800;
constexpr uint32_t kUtf8ThreeByteMax = 0x10000;
constexpr uint32_t kUtf8TwoBytePrefix = 0xC0;
constexpr uint32_t kUtf8ThreeBytePrefix = 0xE0;
constexpr uint32_t kUtf8FourBytePrefix = 0xF0;
constexpr uint32_t kUtf8ContPrefix = 0x80;
constexpr uint32_t kUtf8ContMask = 0x3F;
constexpr unsigned kUtf8Shift6 = 6;
constexpr unsigned kUtf8Shift12 = 12;
constexpr unsigned kUtf8Shift18 = 18;
constexpr uint32_t kHighSurrogateMin = 0xD800;
constexpr uint32_t kHighSurrogateMax = 0xDBFF;
constexpr uint32_t kLowSurrogateMin = 0xDC00;
constexpr uint32_t kLowSurrogateMax = 0xDFFF;
constexpr unsigned kSurrogateShift = 10;

}  // namespace

std::string jsonQuote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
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
                if (c < kAsciiControlLimit) {
                    char buf[kEscapeBufferSize];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);  // UTF-8 bytes pass through
                }
        }
    }
    out += '"';
    return out;
}

void Json::dumpTo(std::string& out) const {
    switch (type()) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += std::get<bool>(value_) ? "true" : "false"; break;
        case Type::Number: {
            double d = std::get<double>(value_);
            if (!std::isfinite(d)) throw std::runtime_error("Cannot serialize NaN/Infinity to JSON");
            char buf[kNumberBufferSize];
            if (d == std::floor(d) && std::fabs(d) < kMaxExactIntDouble) {
                std::snprintf(buf, sizeof(buf), "%.0f", d);
            } else {
                std::snprintf(buf, sizeof(buf), "%.17g", d);
            }
            out += buf;
            break;
        }
        case Type::String: out += jsonQuote(std::get<std::string>(value_)); break;
        case Type::Array: {
            out += '[';
            bool first = true;
            for (const auto& v : std::get<Array>(value_)) {
                if (!first) out += ',';
                first = false;
                v.dumpTo(out);
            }
            out += ']';
            break;
        }
        case Type::Object: {
            out += '{';
            bool first = true;
            for (const auto& [k, v] : std::get<Object>(value_)) {
                if (!first) out += ',';
                first = false;
                out += jsonQuote(k);
                out += ':';
                v.dumpTo(out);
            }
            out += '}';
            break;
        }
    }
}

std::string Json::dump() const {
    std::string out;
    dumpTo(out);
    return out;
}

// ---------------------------------------------------------------------- parse
namespace {

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text) {}

    Json parseDocument() {
        Json v = parseValue(0);
        skipWs();
        if (pos_ != s_.size()) fail("unexpected trailing characters");
        return v;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;
    static constexpr int kMaxDepth = 256;

    [[noreturn]] void fail(const std::string& msg) const {
        throw JsonParseError("JSON parse error at offset " + std::to_string(pos_) + ": " + msg);
    }

    void skipWs() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
            ++pos_;
        }
    }

    bool consume(const char* literal) {
        size_t n = std::char_traits<char>::length(literal);
        if (s_.compare(pos_, n, literal) == 0) {
            pos_ += n;
            return true;
        }
        return false;
    }

    Json parseValue(int depth) {
        if (depth > kMaxDepth) fail("nesting too deep");
        skipWs();
        if (pos_ >= s_.size()) fail("unexpected end of input");
        char c = s_[pos_];
        if (c == '{') return parseObject(depth);
        if (c == '[') return parseArray(depth);
        if (c == '"') return Json(parseString());
        if (consume("true")) return Json(true);
        if (consume("false")) return Json(false);
        if (consume("null")) return Json(nullptr);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail(std::string("unexpected character '") + c + "'");
    }

    Json parseObject(int depth) {
        ++pos_;  // '{'
        Json::Object obj;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return Json(std::move(obj));
        }
        while (true) {
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != '"') fail("expected object key");
            std::string key = parseString();
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') fail("expected ':'");
            ++pos_;
            obj[key] = parseValue(depth + 1);
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                break;
            }
            fail("expected ',' or '}'");
        }
        return Json(std::move(obj));
    }

    Json parseArray(int depth) {
        ++pos_;  // '['
        Json::Array arr;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return Json(std::move(arr));
        }
        while (true) {
            arr.push_back(parseValue(depth + 1));
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                break;
            }
            fail("expected ',' or ']'");
        }
        return Json(std::move(arr));
    }

    Json parseNumber() {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        auto digits = [&] {
            size_t d = pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            return pos_ > d;
        };
        if (!digits()) fail("invalid number");
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (!digits()) fail("invalid number");
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (!digits()) fail("invalid number");
        }
        return Json(std::strtod(s_.substr(start, pos_ - start).c_str(), nullptr));
    }

    unsigned parseHex4() {
        if (pos_ + kHexEscapeDigits > s_.size()) fail("truncated \\u escape");
        unsigned v = 0;
        for (int i = 0; i < kHexEscapeDigits; ++i) {
            char c = s_[pos_++];
            v <<= kHexShiftBits;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else fail("invalid \\u escape");
        }
        return v;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp < kUtf8OneByteMax) {
            out += static_cast<char>(cp);
        } else if (cp < kUtf8TwoByteMax) {
            out += static_cast<char>(kUtf8TwoBytePrefix | (cp >> kUtf8Shift6));
            out += static_cast<char>(kUtf8ContPrefix | (cp & kUtf8ContMask));
        } else if (cp < kUtf8ThreeByteMax) {
            out += static_cast<char>(kUtf8ThreeBytePrefix | (cp >> kUtf8Shift12));
            out += static_cast<char>(kUtf8ContPrefix | ((cp >> kUtf8Shift6) & kUtf8ContMask));
            out += static_cast<char>(kUtf8ContPrefix | (cp & kUtf8ContMask));
        } else {
            out += static_cast<char>(kUtf8FourBytePrefix | (cp >> kUtf8Shift18));
            out += static_cast<char>(kUtf8ContPrefix | ((cp >> kUtf8Shift12) & kUtf8ContMask));
            out += static_cast<char>(kUtf8ContPrefix | ((cp >> kUtf8Shift6) & kUtf8ContMask));
            out += static_cast<char>(kUtf8ContPrefix | (cp & kUtf8ContMask));
        }
    }

    std::string parseString() {
        ++pos_;  // opening quote
        std::string out;
        while (true) {
            if (pos_ >= s_.size()) fail("unterminated string");
            char c = s_[pos_++];
            if (c == '"') break;
            if (static_cast<unsigned char>(c) < kAsciiControlLimit) fail("control character in string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size()) fail("unterminated escape");
            char e = s_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp = parseHex4();
                    if (cp >= kHighSurrogateMin && cp <= kHighSurrogateMax) {
                        if (!consume("\\u")) fail("unpaired surrogate");
                        uint32_t lo = parseHex4();
                        if (lo < kLowSurrogateMin || lo > kLowSurrogateMax) fail("invalid low surrogate");
                        cp = kUtf8ThreeByteMax + ((cp - kHighSurrogateMin) << kSurrogateShift) +
                             (lo - kLowSurrogateMin);
                    } else if (cp >= kLowSurrogateMin && cp <= kLowSurrogateMax) {
                        fail("unpaired surrogate");
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: fail(std::string("invalid escape '\\") + e + "'");
            }
        }
        return out;
    }
};

}  // namespace

Json Json::parse(const std::string& text) {
    return Parser(text).parseDocument();
}

}  // namespace quanta::kb
