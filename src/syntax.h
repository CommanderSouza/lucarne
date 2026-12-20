#pragma once

#include "session.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lucarne {

// Syntax coloring of one document. The whole text is matched, but after an edit only the part
// around the change is matched again, and markup is made only for the rows on screen.
class SyntaxColors {
public:
  // Comment, string/code, keyword/heading, number/value and link/section colors, as "#rrggbb".
  using Palette = std::array<std::string, 5>;

  // Pango markup for text[from, to). Empty when the language has no colors, or when the text
  // holds control characters that markup cannot carry.
  std::string markup(Language language, std::string_view text, std::size_t from, std::size_t to,
                     const Palette& palette);

private:
  struct Run {
    std::size_t start = 0;
    std::size_t end = 0;
    std::uint8_t color = 0;
  };

  void update(Language language, std::string_view text);

  Language m_language = Language::Auto;
  bool m_matched = false;
  std::string m_text;
  std::vector<Run> m_runs;
  std::size_t m_controls = 0;
};

} // namespace lucarne
