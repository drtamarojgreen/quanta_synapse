#pragma once
// Small self-contained JSON value used by the knowledge base C++ interface.
// Supports the full JSON grammar including \uXXXX escapes (UTF-8 output).

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace quanta::kb {

class JsonParseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json() : value_(nullptr) {}
    Json(std::nullptr_t) : value_(nullptr) {}
    Json(bool b) : value_(b) {}
    Json(int n) : value_(static_cast<double>(n)) {}
    Json(long n) : value_(static_cast<double>(n)) {}
    Json(long long n) : value_(static_cast<double>(n)) {}
    Json(double n) : value_(n) {}
    Json(const char* s) : value_(std::string(s)) {}
    Json(std::string s) : value_(std::move(s)) {}
    Json(Array a) : value_(std::move(a)) {}
    Json(Object o) : value_(std::move(o)) {}
    Json(const std::vector<std::string>& strings);

    Type type() const { return static_cast<Type>(value_.index()); }
    bool isNull() const { return type() == Type::Null; }
    bool isBool() const { return type() == Type::Bool; }
    bool isNumber() const { return type() == Type::Number; }
    bool isString() const { return type() == Type::String; }
    bool isArray() const { return type() == Type::Array; }
    bool isObject() const { return type() == Type::Object; }

    bool asBool() const;
    double asNumber() const;
    const std::string& asString() const;
    const Array& asArray() const;
    Array& asArray();
    const Object& asObject() const;
    Object& asObject();

    // Object helpers. The const operator[] returns a null Json for missing keys;
    // the non-const one turns a null value into an object and inserts the key.
    bool contains(const std::string& key) const;
    const Json& operator[](const std::string& key) const;
    Json& operator[](const std::string& key);
    void erase(const std::string& key);

    // Lenient typed getters for object members (return the default on mismatch).
    std::string getString(const std::string& key, const std::string& def = "") const;
    double getNumber(const std::string& key, double def = 0) const;
    std::vector<std::string> getStringArray(const std::string& key) const;

    std::string dump() const;
    static Json parse(const std::string& text);

    bool operator==(const Json& other) const { return value_ == other.value_; }
    bool operator!=(const Json& other) const { return !(*this == other); }

private:
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> value_;
    void dumpTo(std::string& out) const;
};

// Escape a string as a JSON string literal (including the surrounding quotes).
std::string jsonQuote(const std::string& s);

}  // namespace quanta::kb
