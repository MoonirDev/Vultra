#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace vultra::json {

// Minimal ordered JSON DOM used for benchmark reports and configuration.
// Numbers are stored as double; 64-bit checksums are serialized as hex strings
// to avoid precision loss.
class Value {
public:
    using Array = std::vector<Value>;
    using Object = std::map<std::string, Value, std::less<>>;
    enum class Type { Null, Bool, Number, String, Array, Object };

    Value() noexcept;
    Value(std::nullptr_t) noexcept;
    Value(bool value) noexcept;
    Value(int value) noexcept;
    Value(int64_t value) noexcept;
    Value(uint32_t value) noexcept;
    Value(uint64_t value) noexcept;
    Value(double value) noexcept;
    Value(const char* value);
    Value(std::string value);
    Value(Array value);
    Value(Object value);

    Type type() const noexcept { return static_cast<Type>(data_.index()); }
    bool IsNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data_); }
    bool IsBool() const noexcept { return std::holds_alternative<bool>(data_); }
    bool IsNumber() const noexcept { return std::holds_alternative<double>(data_); }
    bool IsString() const noexcept { return std::holds_alternative<std::string>(data_); }
    bool IsArray() const noexcept { return std::holds_alternative<Array>(data_); }
    bool IsObject() const noexcept { return std::holds_alternative<Object>(data_); }

    bool AsBool(bool fallback = false) const noexcept;
    double AsDouble(double fallback = 0.0) const noexcept;
    int AsInt(int fallback = 0) const noexcept;
    int64_t AsInt64(int64_t fallback = 0) const noexcept;
    uint32_t AsUInt32(uint32_t fallback = 0) const noexcept;
    uint64_t AsUInt64(uint64_t fallback = 0) const noexcept;
    std::string AsString(std::string fallback = {}) const;

    const Array& AsArray() const noexcept;
    const Object& AsObject() const noexcept;

    const Value* Find(std::string_view key) const noexcept;
    const Value* At(size_t index) const noexcept;

    // Mutating helpers.
    Value& Set(std::string key, Value value);
    Value& Push(Value value);
    Value& MakeObject();
    Value& MakeArray();

    bool operator==(const Value& other) const;

private:
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data_;
};

std::optional<Value> Parse(std::string_view text, std::string* error = nullptr);
std::string Serialize(const Value& value, bool pretty = true);

// Helpers used by reports and the UI.
std::string HexU64(uint64_t value);
bool ParseHexU64(std::string_view text, uint64_t* out);

} // namespace vultra::json
