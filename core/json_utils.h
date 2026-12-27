#pragma once

#include <exception>
#include <string>

#include <nlohmann/json.hpp>

// dump() throws on invalid UTF-8 (a truncated nickname, an odd media title...).
// Substituting U+FFFD keeps one bad string from taking the whole app down.
inline std::string DumpJson(const nlohmann::json& j, int indent = -1) {
    return j.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace);
}

// dump() and copying call themselves once per level: a few thousand brackets end the program.
inline bool NestedTooDeep(const std::string& text, int most = 16) {
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\') ++i;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if ((c == '[' || c == '{') && ++depth > most) return true;
        else if (c == ']' || c == '}') --depth;
    }
    return false;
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
