#include "syntax.h"

#include <cstdlib>
#include <print>
#include <random>
#include <string>

using namespace lucarne;

namespace {
int failures = 0;

void check(bool condition, const char* what) {
  if (!condition) {
    std::println(stderr, "FAIL: {}", what);
    ++failures;
  }
}

const SyntaxColors::Palette palette{"#000001", "#000002", "#000003", "#000004", "#000005"};

// The plain text of markup, and whether its spans are balanced.
std::pair<std::string, bool> plainText(std::string_view markup) {
  std::string text;
  int depth = 0;
  bool balanced = true;
  for (std::size_t i = 0; i < markup.size();) {
    if (markup[i] == '<') {
      const auto close = markup.find('>', i);
      depth += markup[i + 1] == '/' ? -1 : 1;
      balanced = balanced && depth >= 0 && depth <= 1;
      i = close + 1;
    } else if (markup[i] == '&') {
      const auto end = markup.find(';', i);
      const auto entity = markup.substr(i, end + 1 - i);
      text += entity == "&lt;" ? "<" : entity == "&gt;" ? ">" : entity == "&amp;" ? "&" : entity == "&quot;" ? "\"" : "'";
      i = end + 1;
    } else {
      text += markup[i++];
    }
  }
  return {text, balanced && depth == 0};
}
} // namespace

int main() {
  SyntaxColors colors;
  const std::string heading = "# Title\nSome **bold** & <text>\n";
  check(colors.markup(Language::Markdown, heading, 0, heading.size(), palette)
            == "<span foreground=\"#000003\"># Title</span>\nSome <span foreground=\"#000004\">**bold**</span> &amp; "
               "&lt;text&gt;\n",
        "markdown heading and bold");
  check(colors.markup(Language::Markdown, heading, 15, 23, palette)
            == "<span foreground=\"#000004\">bold**</span> &amp;",
        "a slice cuts a colored run");
  check(colors.markup(Language::Plain, heading, 0, heading.size(), palette).empty(), "plain text has no markup");
  const std::string control = "# Title\n\x01\n";
  check(colors.markup(Language::Markdown, control, 0, control.size(), palette).empty(), "control characters");
  check(!colors.markup(Language::Markdown, heading, 0, heading.size(), palette).empty(), "colors come back");

  // Random edits match the text again only around the change, with the same result as from scratch.
  std::string text;
  for (int i = 0; i < 300; ++i) {
    text += "## Part " + std::to_string(i) + "\nSome **bold** text, `code` and [a link](https://example.org).\n";
    if (i % 40 == 0) {
      text += "```\nfenced \"code\" here\n```\n<!-- a comment\nover lines -->\n";
    }
  }
  const std::string pieces[] = {"`", "```\n", "**", "<!--", "-->", "\n", "# ", "x", "[a](b)", "\r\n", "\xC3\xA9"};
  std::mt19937 random(3);
  bool matches = true;
  for (int round = 0; round < 400 && matches; ++round) {
    const std::size_t at = random() % (text.size() + 1);
    const std::size_t length = std::min<std::size_t>(random() % 6, text.size() - at);
    std::string insert;
    for (std::size_t n = random() % 3; n > 0; --n) {
      insert += pieces[random() % std::size(pieces)];
    }
    // Keep edits on character boundaries.
    if ((at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0U) == 0x80U)
        || (at + length < text.size() && (static_cast<unsigned char>(text[at + length]) & 0xC0U) == 0x80U)) {
      continue;
    }
    text.replace(at, length, insert);
    SyntaxColors fresh;
    const auto incremental = colors.markup(Language::Markdown, text, 0, text.size(), palette);
    matches = incremental == fresh.markup(Language::Markdown, text, 0, text.size(), palette);
    const std::size_t from = random() % text.size();
    const std::size_t to = std::min(text.size(), from + random() % 2000);
    if ((static_cast<unsigned char>(text[from]) & 0xC0U) != 0x80U
        && (to == text.size() || (static_cast<unsigned char>(text[to]) & 0xC0U) != 0x80U)) {
      const auto [plain, balanced] = plainText(colors.markup(Language::Markdown, text, from, to, palette));
      matches = matches && balanced && plain == text.substr(from, to - from);
    }
  }
  check(matches, "random edits and slices match a fresh match");

  if (failures != 0) {
    return EXIT_FAILURE;
  }
  std::println("syntax colors: all checks passed");
}
