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

  const auto toggled = toggleTask(text, 9);
  check(toggled.find("- [x] open task") != std::string::npos, "toggle on");
  check(toggleTask(toggled, 9).find("- [ ] open task") != std::string::npos, "toggle off");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
