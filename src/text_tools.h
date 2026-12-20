#pragma once

#include "session.h"
#include "syntax.h"
#include "ui/palette.h"

#include <utility>

namespace lucarne {

using Match = std::pair<std::size_t, std::size_t>;

// From the file name, then from a "#!" first line in `text` for scripts without an extension.
Language languageFor(const std::filesystem::path& path, std::string_view text = {});
std::string_view languageName(Language language);
// The palette role's current colour as "#rrggbb", for Pango markup.
std::string paletteHex(ColorRole role);
// The syntax colors from the current palette.
SyntaxColors::Palette syntaxPalette();
std::vector<Match> findMatches(std::string_view text, std::string_view phrase, bool matchCase);
std::string changeEndings(std::string_view text, std::string_view ending);
std::size_t lineStart(std::string_view text, std::size_t offset);
std::pair<std::size_t, std::size_t> lineColumn(std::string_view text, std::size_t offset, int tabWidth);

} // namespace lucarne
