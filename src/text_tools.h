#pragma once

#include "session.h"

#include <utility>

namespace lucarne {

using Match = std::pair<std::size_t, std::size_t>;

Language languageFor(const std::filesystem::path& path);
std::string_view languageName(Language language);
std::string syntaxMarkup(Language language, std::string_view text);
std::vector<Match> findMatches(std::string_view text, std::string_view phrase, bool matchCase);
std::string changeEndings(std::string_view text, std::string_view ending);
std::size_t lineStart(std::string_view text, std::size_t offset);
std::pair<std::size_t, std::size_t> lineColumn(std::string_view text, std::size_t offset, int tabWidth);

} // namespace lucarne
