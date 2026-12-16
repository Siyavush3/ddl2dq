// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace d2d {

std::string toLower(std::string_view s);
std::string toUpper(std::string_view s);
std::string trim(std::string_view s);
bool iequals(std::string_view a, std::string_view b);
bool startsWith(std::string_view s, std::string_view prefix);
bool endsWith(std::string_view s, std::string_view suffix);
bool icontains(std::string_view haystack, std::string_view needle);
std::string replaceAll(std::string s, std::string_view from, std::string_view to);
std::vector<std::string> split(std::string_view s, char sep);
std::string join(const std::vector<std::string>& parts, std::string_view sep);

// Escapes text for an XML attribute value. Drops characters that XML 1.0 forbids.
std::string xmlEscape(std::string_view s);
// Escapes text that is shown as HTML inside a draw.io label.
std::string htmlEscape(std::string_view s);
// Escapes text for a JSON string literal (without the quotes).
std::string jsonEscape(std::string_view s);

// Number of code points in a UTF-8 string.
size_t utf8Length(std::string_view s);
// Cuts a UTF-8 string to at most `maxChars` code points and adds an ellipsis.
std::string utf8Truncate(std::string_view s, size_t maxChars);

// Paths are kept as UTF-8 strings inside the program.
std::filesystem::path pathFromUtf8(const std::string& s);
std::string pathToUtf8(const std::filesystem::path& p);
// Path with forward slashes, for display.
std::string displayPath(const std::filesystem::path& p);

bool readTextFile(const std::filesystem::path& p, std::string& out);
bool writeTextFile(const std::filesystem::path& p, const std::string& data);

}  // namespace d2d
