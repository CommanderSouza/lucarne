#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Markdown for the reading view, ported from Carnet (Obsidian-flavoured: callouts, wikilinks,
// tags and frontmatter are understood too). Toolkit-free so it can be tested; colours come in
// as "#rrggbb" strings.
namespace lucarne::md {

struct Colors {
  std::string text;      // body text
  std::string muted;     // markers, frontmatter, quotes
  std::string accent;    // headings, links
  std::string code;      // inline and fenced code
  std::string tag;       // #tags
  std::string highlight; // ==highlight== background
};

// A piece of a rendered line: Pango markup, or a link the reader can click.
struct Run {
  enum class Kind { Text, WikiLink, Url, Tag };
  Kind kind = Kind::Text;
  std::string markup; // Pango markup for Text; the shown label for links
  std::string target; // note target, URL or tag
};

struct Block {
  enum class Kind { Heading, Paragraph, ListItem, Quote, Callout, Code, Rule, Table, Properties, Embed };
  Kind kind = Kind::Paragraph;
  int level = 0;           // heading level, list nesting, quote depth
  int line = 0;            // first source line (0-based), to toggle tasks
  int task = -1;           // -1 not a task, 0 open, 1 done
  std::string marker;      // "•", "1.", ... for list items; callout type for callouts
  std::string title;       // callout title, code language
  std::string code;        // raw code for Code blocks; raw text for list items
  std::vector<Run> runs;   // inline content
  std::vector<std::vector<std::vector<Run>>> rows; // table cells (first row is the header)
  std::vector<std::pair<std::string, std::string>> properties; // frontmatter key/value
};

// Splits "---\nkey: value\n---\n" frontmatter off; returns the byte offset where the body starts.
std::size_t frontmatterEnd(std::string_view text);
std::vector<Block> parse(std::string_view text, const Colors& colors);
std::vector<Run> parseInline(std::string_view text, const Colors& colors);
// Flips "- [ ]" and "- [x]" on a 0-based line; returns the text unchanged otherwise.
std::string toggleTask(std::string_view text, int line);
std::string escape(std::string_view text);

} // namespace lucarne::md
