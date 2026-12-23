#pragma once

#include <filesystem>
#include <string>

std::string Utf8FromWide(const std::wstring& value);
std::wstring WideFromUtf8(const std::string& value);

// std::filesystem::path built from (or converted to) a plain std::string uses the
// ANSI code page: UTF-8 names get mangled and unmappable ones throw. All of the
// app's strings are UTF-8, so always convert through these.
std::filesystem::path PathFromUtf8(const std::string& value);
std::string Utf8FromPath(const std::filesystem::path& path);
