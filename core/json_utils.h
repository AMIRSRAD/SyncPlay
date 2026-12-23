#pragma once

#include <exception>
#include <string>

#include <nlohmann/json.hpp>

// dump() throws on invalid UTF-8 (a truncated nickname, an odd media title...).
// Substituting U+FFFD keeps one bad string from taking the whole app down.
inline std::string DumpJson(const nlohmann::json& j, int indent = -1) {
    return j.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace);
}

// json::value() only falls back when the key is missing; it throws when the key
// holds the wrong type. This falls back in both cases.
template <typename T>
T JsonValue(const nlohmann::json& j, const char* key, T fallback) {
    try {
        return j.is_object() ? j.value(key, fallback) : fallback;
    } catch (const std::exception&) {
        return fallback;
    }
}
