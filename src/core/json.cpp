#include "vultra/core/json.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <system_error>

namespace vultra::json {
namespace {

const Value::Array& EmptyArray() {
    static const Value::Array empty;
    return empty;
}
const Value::Object& EmptyObject() {
    static const Value::Object empty;
    return empty;
}

void AppendUtf8(std::string& out, uint32_t cp) {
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

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    std::optional<Value> ParseDocument(std::string* error) {
        SkipWhitespace();
        auto value = ParseValue(0);
        if (!value) {
            if (error) *error = error_;
            return std::nullopt;
        }
        SkipWhitespace();
        if (pos_ != text_.size()) {
            Fail("unexpected trailing content");
            if (error) *error = error_;
            return std::nullopt;
        }
        return value;
    }

private:
    std::optional<Value> ParseValue(int depth) {
        if (depth > 64) {
            Fail("maximum nesting depth exceeded");
            return std::nullopt;
        }
        SkipWhitespace();
        if (pos_ >= text_.size()) {
            Fail("unexpected end of input");
            return std::nullopt;
        }
        const char c = text_[pos_];
        switch (c) {
        case 'n': return ParseLiteral("null", Value());
        case 't': return ParseLiteral("true", Value(true));
        case 'f': return ParseLiteral("false", Value(false));
        case '"': {
            std::string s;
            if (!ParseString(&s)) return std::nullopt;
            return Value(std::move(s));
        }
        case '[': return ParseArray(depth);
        case '{': return ParseObject(depth);
        default:
            if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber();
            Fail("unexpected character");
            return std::nullopt;
        }
    }

    std::optional<Value> ParseLiteral(std::string_view literal, Value value) {
        if (text_.substr(pos_, literal.size()) != literal) {
            Fail("invalid literal");
            return std::nullopt;
        }
        pos_ += literal.size();
        return value;
    }

    std::optional<Value> ParseArray(int depth) {
        ++pos_; // '['
        Value::Array array;
        SkipWhitespace();
        if (PosIs(']')) {
            ++pos_;
            return Value(std::move(array));
        }
        while (true) {
            auto item = ParseValue(depth + 1);
            if (!item) return std::nullopt;
            array.push_back(std::move(*item));
            SkipWhitespace();
            if (PosIs(']')) {
                ++pos_;
                return Value(std::move(array));
            }
            if (!PosIs(',')) {
                Fail("expected ',' or ']'");
                return std::nullopt;
            }
            ++pos_;
        }
    }

    std::optional<Value> ParseObject(int depth) {
        ++pos_; // '{'
        Value::Object object;
        SkipWhitespace();
        if (PosIs('}')) {
            ++pos_;
            return Value(std::move(object));
        }
        while (true) {
            SkipWhitespace();
            if (!PosIs('"')) {
                Fail("expected object key string");
                return std::nullopt;
            }
            std::string key;
            if (!ParseString(&key)) return std::nullopt;
            SkipWhitespace();
            if (!PosIs(':')) {
                Fail("expected ':'");
                return std::nullopt;
            }
            ++pos_;
            auto value = ParseValue(depth + 1);
            if (!value) return std::nullopt;
            object.insert_or_assign(std::move(key), std::move(*value));
            SkipWhitespace();
            if (PosIs('}')) {
                ++pos_;
                return Value(std::move(object));
            }
            if (!PosIs(',')) {
                Fail("expected ',' or '}'");
                return std::nullopt;
            }
            ++pos_;
        }
    }

    std::optional<Value> ParseNumber() {
        const size_t start = pos_;
        if (PosIs('-')) ++pos_;
        if (PosIs('0')) {
            ++pos_;
        } else if (pos_ < text_.size() && text_[pos_] >= '1' && text_[pos_] <= '9') {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        } else {
            Fail("invalid number");
            return std::nullopt;
        }
        if (PosIs('.')) {
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                Fail("invalid fraction");
                return std::nullopt;
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        if (PosIs('e') || PosIs('E')) {
            ++pos_;
            if (PosIs('+') || PosIs('-')) ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                Fail("invalid exponent");
                return std::nullopt;
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        double value = 0.0;
        const auto result = std::from_chars(text_.data() + start, text_.data() + pos_, value);
        if (result.ec != std::errc{} || result.ptr != text_.data() + pos_) {
            Fail("number out of range");
            return std::nullopt;
        }
        return Value(value);
    }

    bool ParseString(std::string* out) {
        ++pos_; // opening quote
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= text_.size()) {
                    Fail("unterminated escape");
                    return false;
                }
                const char esc = text_[pos_++];
                switch (esc) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!ReadHex4(&cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 1 >= text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                            Fail("missing low surrogate");
                            return false;
                        }
                        pos_ += 2;
                        uint32_t low = 0;
                        if (!ReadHex4(&low)) return false;
                        if (low < 0xDC00 || low > 0xDFFF) {
                            Fail("invalid low surrogate");
                            return false;
                        }
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                    AppendUtf8(*out, cp);
                    break;
                }
                default:
                    Fail("invalid escape sequence");
                    return false;
                }
            } else if (static_cast<unsigned char>(c) < 0x20) {
                Fail("control character in string");
                return false;
            } else {
                out->push_back(c);
            }
        }
        Fail("unterminated string");
        return false;
    }

    bool ReadHex4(uint32_t* out) {
        if (pos_ + 4 > text_.size()) {
            Fail("truncated unicode escape");
            return false;
        }
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<uint32_t>(c - 'A' + 10);
            else {
                Fail("invalid unicode escape");
                return false;
            }
        }
        *out = value;
        return true;
    }

    void SkipWhitespace() {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool PosIs(char c) const { return pos_ < text_.size() && text_[pos_] == c; }

    void Fail(std::string message) {
        if (error_.empty()) {
            error_ = std::move(message) + " at offset " + std::to_string(pos_);
        }
    }

    std::string_view text_;
    size_t pos_ = 0;
    std::string error_;
};

void EscapeString(std::string& out, std::string_view s) {
    out.push_back('"');
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(static_cast<unsigned char>(c)));
                out += buf;
            } else {
                out.push_back(c);
            }
        }
    }
    out.push_back('"');
}

void SerializeImpl(const Value& value, std::string& out, bool pretty, int depth) {
    const auto indent = [&](int d) {
        if (pretty) {
            out.push_back('\n');
            out.append(static_cast<size_t>(d) * 2, ' ');
        }
    };
    switch (value.type()) {
    case Value::Type::Null: out += "null"; break;
    case Value::Type::Bool: out += value.AsBool() ? "true" : "false"; break;
    case Value::Type::Number: {
        const double d = value.AsDouble();
        if (!std::isfinite(d)) {
            out += "null";
        } else if (std::floor(d) == d && std::fabs(d) < 9.0e15) {
            const auto i = static_cast<int64_t>(d);
            char buf[32];
            const auto r = std::to_chars(buf, buf + sizeof(buf), i);
            out.append(buf, r.ptr);
        } else {
            char buf[64];
            const auto r = std::to_chars(buf, buf + sizeof(buf), d);
            out.append(buf, r.ptr);
        }
        break;
    }
    case Value::Type::String: EscapeString(out, value.AsString()); break;
    case Value::Type::Array: {
        const auto& array = value.AsArray();
        out.push_back('[');
        for (size_t i = 0; i < array.size(); ++i) {
            if (i > 0) out.push_back(',');
            indent(depth + 1);
            SerializeImpl(array[i], out, pretty, depth + 1);
        }
        if (!array.empty()) indent(depth);
        out.push_back(']');
        break;
    }
    case Value::Type::Object: {
        const auto& object = value.AsObject();
        out.push_back('{');
        bool first = true;
        for (const auto& [key, child] : object) {
            if (!first) out.push_back(',');
            first = false;
            indent(depth + 1);
            EscapeString(out, key);
            out.push_back(':');
            if (pretty) out.push_back(' ');
            SerializeImpl(child, out, pretty, depth + 1);
        }
        if (!first) indent(depth);
        out.push_back('}');
        break;
    }
    }
}

} // namespace

Value::Value() noexcept : data_(nullptr) {}
Value::Value(std::nullptr_t) noexcept : data_(nullptr) {}
Value::Value(bool value) noexcept : data_(value) {}
Value::Value(int value) noexcept : data_(static_cast<double>(value)) {}
Value::Value(int64_t value) noexcept : data_(static_cast<double>(value)) {}
Value::Value(uint32_t value) noexcept : data_(static_cast<double>(value)) {}
Value::Value(uint64_t value) noexcept : data_(static_cast<double>(value)) {}
Value::Value(double value) noexcept : data_(value) {}
Value::Value(const char* value) : data_(std::string(value ? value : "")) {}
Value::Value(std::string value) : data_(std::move(value)) {}
Value::Value(Array value) : data_(std::move(value)) {}
Value::Value(Object value) : data_(std::move(value)) {}

bool Value::AsBool(bool fallback) const noexcept {
    const auto* p = std::get_if<bool>(&data_);
    return p ? *p : fallback;
}

double Value::AsDouble(double fallback) const noexcept {
    const auto* p = std::get_if<double>(&data_);
    return p ? *p : fallback;
}

int Value::AsInt(int fallback) const noexcept {
    const auto* p = std::get_if<double>(&data_);
    if (!p || !std::isfinite(*p)) return fallback;
    if (*p < static_cast<double>(std::numeric_limits<int>::min()) ||
        *p > static_cast<double>(std::numeric_limits<int>::max())) {
        return fallback;
    }
    return static_cast<int>(*p);
}

int64_t Value::AsInt64(int64_t fallback) const noexcept {
    const auto* p = std::get_if<double>(&data_);
    if (!p || !std::isfinite(*p)) return fallback;
    // double cannot represent INT64_MAX exactly; 2^63 itself must be rejected.
    if (*p < -9223372036854775808.0 || *p >= 9223372036854775808.0) return fallback;
    return static_cast<int64_t>(*p);
}

uint32_t Value::AsUInt32(uint32_t fallback) const noexcept {
    const auto* p = std::get_if<double>(&data_);
    if (!p || !std::isfinite(*p) || *p < 0.0 || *p > 4294967295.0) return fallback;
    return static_cast<uint32_t>(*p);
}

uint64_t Value::AsUInt64(uint64_t fallback) const noexcept {
    const auto* p = std::get_if<double>(&data_);
    if (!p || !std::isfinite(*p) || *p < 0.0 || *p >= 18446744073709551616.0) return fallback;
    return static_cast<uint64_t>(*p);
}

std::string Value::AsString(std::string fallback) const {
    const auto* p = std::get_if<std::string>(&data_);
    return p ? *p : std::move(fallback);
}

const Value::Array& Value::AsArray() const noexcept {
    const auto* p = std::get_if<Array>(&data_);
    return p ? *p : EmptyArray();
}

const Value::Object& Value::AsObject() const noexcept {
    const auto* p = std::get_if<Object>(&data_);
    return p ? *p : EmptyObject();
}

const Value* Value::Find(std::string_view key) const noexcept {
    const auto* object = std::get_if<Object>(&data_);
    if (!object) return nullptr;
    const auto it = object->find(key);
    return it == object->end() ? nullptr : &it->second;
}

const Value* Value::At(size_t index) const noexcept {
    const auto* array = std::get_if<Array>(&data_);
    if (!array || index >= array->size()) return nullptr;
    return &(*array)[index];
}

Value& Value::Set(std::string key, Value value) {
    if (!std::holds_alternative<Object>(data_)) data_ = Object{};
    auto& object = std::get<Object>(data_);
    auto [it, inserted] = object.insert_or_assign(std::move(key), std::move(value));
    return it->second;
}

Value& Value::Push(Value value) {
    if (!std::holds_alternative<Array>(data_)) data_ = Array{};
    auto& array = std::get<Array>(data_);
    array.push_back(std::move(value));
    return array.back();
}

Value& Value::MakeObject() {
    if (!std::holds_alternative<Object>(data_)) data_ = Object{};
    return *this;
}

Value& Value::MakeArray() {
    if (!std::holds_alternative<Array>(data_)) data_ = Array{};
    return *this;
}

bool Value::operator==(const Value& other) const {
    if (data_.index() != other.data_.index()) return false;
    if (IsNumber()) return AsDouble() == other.AsDouble();
    return data_ == other.data_;
}

std::optional<Value> Parse(std::string_view text, std::string* error) {
    Parser parser(text);
    return parser.ParseDocument(error);
}

std::string Serialize(const Value& value, bool pretty) {
    std::string out;
    out.reserve(256);
    SerializeImpl(value, out, pretty, 0);
    if (pretty) out.push_back('\n');
    return out;
}

std::string HexU64(uint64_t value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%016llx", static_cast<unsigned long long>(value));
    return buf;
}

bool ParseHexU64(std::string_view text, uint64_t* out) {
    if (text.size() < 3 || text[0] != '0' || (text[1] != 'x' && text[1] != 'X')) return false;
    uint64_t value = 0;
    const auto result = std::from_chars(text.data() + 2, text.data() + text.size(), value, 16);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return false;
    *out = value;
    return true;
}

} // namespace vultra::json
