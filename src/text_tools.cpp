#include "text_tools.h"

#include "ui/palette.h"

#include <algorithm>
#include <array>
#include <format>
#include <glib.h>
#include <memory>

namespace lucarne {
namespace {
constexpr std::array<std::string_view, 8> languageNames{
    "Automatic", "Plain Text", "Markdown", "Configuration", "JSON", "Shell", "Python", "C / C++"};

using Regex = std::unique_ptr<GRegex, decltype(&g_regex_unref)>;

Regex regex(const char* pattern, GRegexCompileFlags flags) {
  return Regex(g_regex_new(pattern, flags, GRegexMatchFlags{}, nullptr), g_regex_unref);
}

} // namespace

std::string paletteHex(ColorRole role) {
  const auto color = resolveColorSpec(colorSpecFromRole(role));
  const auto byte = [](float channel) { return static_cast<int>(std::clamp(channel, 0.0F, 1.0F) * 255 + 0.5F); };
  return std::format("#{:02x}{:02x}{:02x}", byte(color.r), byte(color.g), byte(color.b));
}

Language languageFor(const std::filesystem::path& path, std::string_view text) {
  auto extension = path.extension().string();
  std::ranges::transform(extension, extension.begin(), [](char c) { return g_ascii_tolower(c); });
  const auto name = path.filename().string();
  if (extension == ".md" || extension == ".markdown" || extension == ".mdown") return Language::Markdown;
  if (extension == ".json" || extension == ".jsonc") return Language::Json;
  if (extension == ".toml" || extension == ".yaml" || extension == ".yml" || extension == ".ini"
      || extension == ".conf" || extension == ".cfg" || extension == ".desktop" || extension == ".service"
      || extension == ".timer" || extension == ".socket" || extension == ".mount" || extension == ".path"
      || name == ".gitconfig" || name == ".gitmodules" || name == ".editorconfig") return Language::Configuration;
  if (extension == ".fish" || extension == ".sh" || extension == ".bash" || extension == ".zsh"
      || name == "PKGBUILD" || name == ".bashrc" || name == ".bash_profile" || name == ".profile"
      || name == ".zshrc" || name == ".zprofile") return Language::Shell;
  if (extension == ".py" || extension == ".pyw") return Language::Python;
  if (extension == ".c" || extension == ".h" || extension == ".cpp" || extension == ".hpp"
      || extension == ".cc" || extension == ".cxx") return Language::Cpp;
  if (extension.empty() && text.starts_with("#!")) {
    // "#!/bin/sh", "#!/usr/bin/env fish", "#!/usr/bin/python3 -u": the interpreter's name.
    auto line = text.substr(2, text.find_first_of("\r\n") - 2);
    const auto words = [&line] {
      std::vector<std::string_view> out;
      for (std::size_t at = 0; at < line.size();) {
        const auto start = line.find_first_not_of(" \t", at);
        if (start == std::string_view::npos) break;
        const auto end = std::min(line.find_first_of(" \t", start), line.size());
        out.push_back(line.substr(start, end - start));
        at = end;
      }
      return out;
    }();
    std::string_view interpreter;
    for (const auto word : words) {
      const auto base = word.substr(word.rfind('/') + 1);
      if (base != "env" && !base.starts_with('-')) {
        interpreter = base;
        break;
      }
    }
    if (interpreter.starts_with("python")) return Language::Python;
    for (const auto shell : {"sh", "bash", "zsh", "fish", "dash", "ksh"}) {
      if (interpreter == shell) return Language::Shell;
    }
  }
  return Language::Plain;
}

std::string_view languageName(Language language) {
  return languageNames.at(static_cast<std::size_t>(language));
}

SyntaxColors::Palette syntaxPalette() {
  return {paletteHex(ColorRole::OnSurfaceVariant), paletteHex(ColorRole::Tertiary), paletteHex(ColorRole::Primary),
          paletteHex(ColorRole::Secondary), paletteHex(ColorRole::Primary)};
}

std::vector<Match> findMatches(std::string_view text, std::string_view phrase, bool matchCase) {
  std::vector<Match> matches;
  if (phrase.empty() || text.empty()) {
    return matches;
  }
  // Kept from call to call: a table or a reading view asks for each cell and paragraph, and compiling
  // the pattern costs far more than matching one of them.
  static Regex pattern = regex("", GRegexCompileFlags{});
  static std::string compiled;
  static bool compiledCase = false;
  if (compiled != phrase || compiledCase != matchCase) {
    const std::unique_ptr<char, decltype(&g_free)> escaped(g_regex_escape_string(phrase.data(), phrase.size()), g_free);
    // Optimized (JIT) patterns step from match to match quickly; a plain one slows down with thousands of matches.
    pattern = regex(escaped.get(), matchCase ? G_REGEX_OPTIMIZE : static_cast<GRegexCompileFlags>(G_REGEX_OPTIMIZE | G_REGEX_CASELESS));
    compiled = phrase;
    compiledCase = matchCase;
  }
  GMatchInfo* match = nullptr;
  if (pattern && g_regex_match_full(pattern.get(), text.data(), text.size(), 0, GRegexMatchFlags{}, &match, nullptr)) {
    do {
      int start = 0, end = 0;
      g_match_info_fetch_pos(match, 0, &start, &end);
      matches.emplace_back(start, end);
    } while (g_match_info_next(match, nullptr));
  }
  if (match) g_match_info_free(match);
  return matches;
}

std::string changeEndings(std::string_view text, std::string_view ending) {
  std::string result;
  result.reserve(text.size());
  for (std::size_t offset = 0; offset < text.size();) {
    const auto next = text.find_first_of("\r\n", offset);
    if (next == std::string_view::npos) {
      result.append(text.substr(offset));
      break;
    }
    result.append(text.substr(offset, next - offset));
    result.append(ending);
    offset = next + 1;
    if (text[next] == '\r' && offset < text.size() && text[offset] == '\n') {
      ++offset;
    }
  }
  return result;
}

std::size_t lineStart(std::string_view text, std::size_t offset) {
  if (offset > 0 && offset < text.size() && text[offset] == '\n' && text[offset - 1] == '\r') {
    --offset;
  }
  const auto start = text.substr(0, offset).find_last_of("\r\n");
  return start == std::string_view::npos ? 0 : start + 1;
}

std::pair<std::size_t, std::size_t> lineColumn(std::string_view text, std::size_t offset, int tabWidth) {
  std::size_t lines = 1, column = 0;
  const auto beforeCaret = text.substr(0, offset);
  for (std::size_t i = 0; i < beforeCaret.size(); ++i) {
    const auto c = static_cast<unsigned char>(beforeCaret[i]);
    if (c == '\r' || c == '\n') {
      if (c == '\r' || i == 0 || beforeCaret[i - 1] != '\r') {
        ++lines;
      }
      column = 0;
    } else if (c == '\t') {
      column += tabWidth - column % tabWidth;
    } else if ((c & 0xC0U) != 0x80U) {
      ++column;
    }
  }
  return {lines, column + 1};
}

} // namespace lucarne
