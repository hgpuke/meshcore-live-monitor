#pragma once

#include <nlohmann/json.hpp>
#include <cstdlib>
#include <limits>
#include <string>

namespace meshmon {
using Json = nlohmann::json;

inline const Json& field(const Json& value, const char* key) {
    auto it = value.find(key);
    static const Json missing;
    return it == value.end() ? missing : *it;
}

inline std::string string_field(const Json& value, const char* key) {
    const auto& item = field(value, key);
    return item.is_string() ? item.get<std::string>() : std::string{};
}

inline double number_field(const Json& value, const char* key) {
    const auto& item = field(value, key);
    if (item.is_number()) return item.get<double>();
    if (item.is_string()) {
        const auto text = item.get<std::string>();
        char* end = nullptr;
        const double number = std::strtod(text.c_str(), &end);
        if (end != text.c_str() && *end == '\0') return number;
    }
    return std::numeric_limits<double>::quiet_NaN();
}
} // namespace meshmon
