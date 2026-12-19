#include "markdown.h"

#include <cstdlib>
#include <print>

using namespace lucarne::md;

namespace {
int failures = 0;

void check(bool condition, const char* what) {
  if (!condition) {
    std::println(stderr, "FAIL: {}", what);
    ++failures;
  }
}
} // namespace

int main() {
  const Colors colors{"#ffffff", "#888888", "#aaaaff", "#ffaa66", "#66ffaa", "#444400"};
  const auto text = "---\ntags:\n  - home\n  - list\nstatus: draft\n---\n# Title\n\nSome **bold** and [a link](https://example.org).\n"
                    "- [ ] open task\n- [x] done task\n  - nested\n1. first\n\n> quoted\n\n"
                    "```fish\necho hi\n```\n| a | b |\n|---|---|\n| 1 | 2 |\n---\n";
  const auto blocks = parse(text, colors);
  check(blocks.size() == 11, "block count");
  check(blocks[0].kind == Block::Kind::Properties && blocks[0].properties.size() == 2, "frontmatter keys");
  check(blocks[1].kind == Block::Kind::Heading && blocks[1].level == 1, "heading");
  const auto& paragraph = blocks[2];
  check(paragraph.kind == Block::Kind::Paragraph, "paragraph");
  check(paragraph.runs[0].markup.find("<b>bold</b>") != std::string::npos, "bold markup");
  check(paragraph.runs.size() >= 2 && paragraph.runs[1].kind == Run::Kind::Url
            && paragraph.runs[1].target == "https://example.org", "link");
  check(blocks[3].task == 0 && blocks[4].task == 1 && blocks[5].level == 1, "tasks and nesting");
  check(blocks[6].marker == "1.", "ordered list");
  check(blocks[7].kind == Block::Kind::Quote, "quote");
  check(blocks[8].kind == Block::Kind::Code && blocks[8].title == "fish" && blocks[8].code == "echo hi", "code");
  check(blocks[9].kind == Block::Kind::Table && blocks[9].rows.size() == 2, "table");
  check(blocks[10].kind == Block::Kind::Rule, "rule");
  check(parseInline("a < b & c", colors)[0].markup == "a &lt; b &amp; c", "escaping");

  const auto inlineList = parse("---\ntags: [home, list]\n---\nbody\n", colors);
  check(inlineList[0].properties[0].second == "home, list", "one-line YAML list in frontmatter");

  // Emphasis: spaced stars and underscores inside words stay text.
  const auto plain = [&](std::string_view source) {
    std::string out;
    for (const auto& run : parseInline(source, colors)) {
      out += run.markup;
    }
    return out;
  };
  check(plain("2 * 3 * 4") == "2 * 3 * 4", "spaced stars are not emphasis");
  check(plain("my_file_name.txt") == "my_file_name.txt", "underscores inside a word are not emphasis");
  check(plain("an _italic_ word") == "an <i>italic</i> word", "underscore emphasis");
  check(plain("a *b* and **c**") == "a <i>b</i> and <b>c</b>", "star emphasis");
  const auto url = parseInline("See https://example.org/a.", colors);
  check(url.size() == 3 && url[1].target == "https://example.org/a" && url[2].markup == ".",
        "sentence punctuation after a bare link");
  check(parse("```\r\nline\r\n```\r\n", colors)[0].code == "line", "CR LF inside code blocks");

  // Only the box after the marker flips, not brackets later in the item.
  check(toggleTask("- [ ] fix [ ] in text\n", 0) == "- [x] fix [ ] in text\n", "box before text brackets");
  check(toggleTask("  - [x] fix [ ] later", 0) == "  - [ ] fix [ ] later", "done box with brackets later");
  check(toggleTask("1. [ ] first\r\n", 0) == "1. [x] first\r\n", "ordered task with CR LF");
  check(toggleTask("text [ ] here", 0) == "text [ ] here", "not a list item");
  check(toggleTask("- [-] cancelled", 0) == "- [ ] cancelled", "any mark counts as done");

  const auto toggled = toggleTask(text, 9);
  check(toggled.find("- [x] open task") != std::string::npos, "toggle on");
  check(toggleTask(toggled, 9).find("- [ ] open task") != std::string::npos, "toggle off");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
