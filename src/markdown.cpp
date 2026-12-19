#include "markdown.h"

#include <glib.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <sstream>

namespace lucarne::md {
namespace {

std::vector<std::string_view> splitLines(std::string_view text) {
  std::vector<std::string_view> lines;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto end = text.find('\n', start);
    if (end == std::string_view::npos) {
      lines.push_back(text.substr(start));
      break;
    }
    lines.push_back(text.substr(start, end - start));
    start = end + 1;
  }
  return lines;
}

std::string_view trim(std::string_view text) {
  const auto first = text.find_first_not_of(" \t\r");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = text.find_last_not_of(" \t\r");
  return text.substr(first, last - first + 1);
}

int indentOf(std::string_view line) {
  int columns = 0;
  for (const char c : line) {
    if (c == ' ') {
      ++columns;
    } else if (c == '\t') {
      columns += 4;
    } else {
      break;
    }
  }
  return columns;
}

bool isSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

bool isWordChar(unsigned char c) {
  return std::isalnum(c) || c >= 0x80;
}

bool isTagChar(unsigned char c) {
  return std::isalnum(c) || c == '_' || c == '-' || c == '/' || c >= 0x80;
}

// Inline styles: open delimiters only when a closing one follows on the same text.
struct InlineParser {
  std::string_view text;
  const Colors& colors;
  std::vector<Run> runs;
  std::string pending; // markup of the current text run

  void flush() {
    if (!pending.empty()) {
      runs.push_back({Run::Kind::Text, std::move(pending), {}});
      pending.clear();
    }
  }

  void parse() {
    std::size_t i = 0;
    while (i < text.size()) {
      const auto rest = text.substr(i);
      const auto wrapped = [&](std::string_view open, std::string_view close, auto&& emit) {
        if (!rest.starts_with(open)) {
          return false;
        }
        const auto end = rest.find(close, open.size());
        if (end == std::string_view::npos || end == open.size()) {
          return false;
        }
        emit(rest.substr(open.size(), end - open.size()));
        i += end + close.size();
        return true;
      };
      // Emphasis as people write it: "2 * 3 * 4" and snake_case_names stay plain text. The text
      // inside must not start or end with a space, and underscores do not work inside a word.
      const auto emphasis = [&](std::string_view mark, auto&& emit) {
        if (!rest.starts_with(mark) || rest.size() <= mark.size() || isSpace(rest[mark.size()])) {
          return false;
        }
        const bool underscore = mark.front() == '_';
        if (underscore && i > 0 && isWordChar(static_cast<unsigned char>(text[i - 1]))) {
          return false;
        }
        for (auto end = rest.find(mark, mark.size() + 1); end != std::string_view::npos;
             end = rest.find(mark, end + 1)) {
          const auto after = end + mark.size();
          if (isSpace(rest[end - 1]) || (after < rest.size() && rest[after] == mark.front())
              || (underscore && after < rest.size() && isWordChar(static_cast<unsigned char>(rest[after])))) {
            continue;
          }
          emit(rest.substr(mark.size(), end - mark.size()));
          i += after;
          return true;
        }
        return false;
      };
      const auto styled = [&](const char* tag) {
        return [this, tag](std::string_view inner) {
          InlineParser nested{inner, colors, {}, {}};
          nested.parse();
          for (auto& run : nested.runs) {
            if (run.kind == Run::Kind::Text) {
              pending += std::format("<{}>{}</{}>", tag, run.markup, tag);
            } else {
              flush();
              run.markup = std::format("<{}>{}</{}>", tag, run.markup, tag);
              runs.push_back(std::move(run));
            }
          }
        };
      };
      if (wrapped("`", "`", [this](std::string_view inner) {
            pending += std::format("<span font_family=\"monospace\" foreground=\"{}\">{}</span>", colors.code,
                                   escape(inner));
          })) {
        continue;
      }
      if (rest.starts_with("![[") || rest.starts_with("[[")) {
        const bool embed = rest.front() == '!';
        const auto open = embed ? 3U : 2U;
        const auto end = rest.find("]]", open);
        if (end != std::string_view::npos && rest.substr(open, end - open).find('\n') == std::string_view::npos) {
          const auto inside = rest.substr(open, end - open);
          const auto bar = inside.find('|');
          auto target = std::string(inside.substr(0, std::min(bar, inside.find('#'))));
          auto label = bar == std::string_view::npos ? std::string(inside) : std::string(inside.substr(bar + 1));
          if (bar == std::string_view::npos) {
            // [[Note#Heading]] shows as "Note > Heading", like Obsidian.
            if (const auto hash = label.find('#'); hash != std::string::npos) {
              label = label.substr(0, hash) + (hash ? " › " : "") + label.substr(hash + 1);
            }
          }
          flush();
          runs.push_back({Run::Kind::WikiLink, escape(label), target});
          i += end + 2;
          continue;
        }
      }
      if (rest.starts_with("[")) {
        const auto close = rest.find("](");
        const auto end = close == std::string_view::npos ? close : rest.find(')', close + 2);
        if (end != std::string_view::npos && rest.substr(0, close).find('\n') == std::string_view::npos) {
          flush();
          runs.push_back({Run::Kind::Url, escape(rest.substr(1, close - 1)),
                          std::string(rest.substr(close + 2, end - close - 2))});
          i += end + 1;
          continue;
        }
      }
      if (rest.starts_with("http://") || rest.starts_with("https://")) {
        auto end = rest.find_first_of(" \t\n)>");
        if (end == std::string_view::npos) {
          end = rest.size();
        }
        // Punctuation that ends the sentence is not part of the address.
        while (end > 8 && std::string_view(".,;:!?'\"").find(rest[end - 1]) != std::string_view::npos) {
          --end;
        }
        flush();
        runs.push_back({Run::Kind::Url, escape(rest.substr(0, end)), std::string(rest.substr(0, end))});
        i += end;
        continue;
      }
      if (rest.front() == '#' && rest.size() > 1 && isTagChar(static_cast<unsigned char>(rest[1]))
          && !std::isdigit(static_cast<unsigned char>(rest[1]))
          && (i == 0 || text[i - 1] == ' ' || text[i - 1] == '\t' || text[i - 1] == '(')) {
        std::size_t end = 1;
        while (end < rest.size() && isTagChar(static_cast<unsigned char>(rest[end]))) {
          ++end;
        }
        flush();
        runs.push_back({Run::Kind::Tag, escape(rest.substr(0, end)), std::string(rest.substr(1, end - 1))});
        i += end;
        continue;
      }
      if (emphasis("**", styled("b")) || emphasis("__", styled("b")) || wrapped("~~", "~~", styled("s"))
          || emphasis("*", styled("i")) || emphasis("_", styled("i"))) {
        continue;
      }
      if (wrapped("==", "==", [this](std::string_view inner) {
            pending += std::format("<span background=\"{}\">{}</span>", colors.highlight, escape(inner));
          })) {
        continue;
      }
      // Plain text up to the next character that may start markup.
      auto next = rest.find_first_of("`[!*_~=h#", 1);
      if (next == std::string_view::npos) {
        next = rest.size();
      }
      pending += escape(rest.substr(0, next));
      i += next;
    }
    flush();
  }
};

bool fence(std::string_view line, std::string& language) {
  const auto t = trim(line);
  if (t.starts_with("```") || t.starts_with("~~~")) {
    language = std::string(trim(t.substr(3)));
    return true;
  }
  return false;
}

bool tableRow(std::string_view line) {
  const auto t = trim(line);
  return t.size() > 1 && t.front() == '|';
}

std::vector<std::string_view> cells(std::string_view line) {
  auto t = trim(line);
  if (t.starts_with('|')) {
    t.remove_prefix(1);
  }
  if (t.ends_with('|')) {
    t.remove_suffix(1);
  }
  std::vector<std::string_view> out;
  std::size_t start = 0;
  while (true) {
    const auto bar = t.find('|', start);
    out.push_back(trim(t.substr(start, bar == std::string_view::npos ? std::string_view::npos : bar - start)));
    if (bar == std::string_view::npos) {
      break;
    }
    start = bar + 1;
  }
  return out;
}

bool separatorRow(std::string_view line) {
  const auto t = trim(line);
  return !t.empty() && t.find_first_not_of("|:- \t") == std::string_view::npos && t.find('-') != std::string_view::npos;
}

} // namespace

std::string escape(std::string_view text) {
  gchar* escaped = g_markup_escape_text(text.data(), static_cast<gssize>(text.size()));
  std::string out = escaped ? escaped : "";
  g_free(escaped);
  return out;
}

std::size_t frontmatterEnd(std::string_view text) {
  if (!text.starts_with("---\n") && !text.starts_with("---\r\n")) {
    return 0;
  }
  std::size_t at = text.find('\n') + 1;
  while (at < text.size()) {
    const auto end = text.find('\n', at);
    const auto line = trim(text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
    if (line == "---") {
      return end == std::string_view::npos ? text.size() : end + 1;
    }
    if (end == std::string_view::npos) {
      break;
    }
    at = end + 1;
  }
  return 0;
}

std::vector<Run> parseInline(std::string_view text, const Colors& colors) {
  InlineParser parser{text, colors, {}, {}};
  parser.parse();
  return parser.runs;
}

std::vector<Block> parse(std::string_view text, const Colors& colors) {
  std::vector<Block> blocks;
  const auto bodyStart = frontmatterEnd(text);
  const auto lines = splitLines(text);
  std::size_t index = 0;
  if (bodyStart > 0) {
    Block properties{.kind = Block::Kind::Properties};
    for (index = 1; index < lines.size() && trim(lines[index]) != "---"; ++index) {
      const auto line = lines[index];
      const auto colon = line.find(':');
      if (colon != std::string_view::npos && indentOf(line) == 0) {
        auto value = trim(line.substr(colon + 1));
        // "tags: [home, list]": a YAML list written on one line shows as "home, list".
        if (value.size() >= 2 && value.front() == '[' && value.back() == ']') {
          value = trim(value.substr(1, value.size() - 2));
        }
        properties.properties.emplace_back(std::string(trim(line.substr(0, colon))), std::string(value));
      } else if (!properties.properties.empty() && !trim(line).empty()) {
        // "  - item" under a key: a YAML list value.
        auto item = trim(line);
        if (item.starts_with("- ")) {
          item.remove_prefix(2);
        }
        auto& value = properties.properties.back().second;
        value += value.empty() ? std::string(item) : ", " + std::string(item);
      }
    }
    ++index;
    if (!properties.properties.empty()) {
      blocks.push_back(std::move(properties));
    }
  }

  std::string paragraph;
  int paragraphLine = 0;
  const auto endParagraph = [&] {
    if (!paragraph.empty()) {
      blocks.push_back({.kind = Block::Kind::Paragraph, .line = paragraphLine, .runs = parseInline(paragraph, colors)});
      paragraph.clear();
    }
  };

  while (index < lines.size()) {
    const auto line = lines[index];
    const auto t = trim(line);
    const int lineNumber = static_cast<int>(index);
    std::string language;
    if (fence(line, language)) {
      endParagraph();
      Block code{.kind = Block::Kind::Code, .line = lineNumber, .title = language};
      std::string fenceLanguage;
      for (++index; index < lines.size() && !fence(lines[index], fenceLanguage); ++index) {
        auto codeLine = lines[index];
        if (codeLine.ends_with('\r')) {
          codeLine.remove_suffix(1);
        }
        code.code += std::string(codeLine) + "\n";
      }
      if (!code.code.empty()) {
        code.code.pop_back();
      }
      blocks.push_back(std::move(code));
      ++index;
      continue;
    }
    if (t.empty()) {
      endParagraph();
      ++index;
      continue;
    }
    if (t.starts_with('#')) {
      std::size_t level = 0;
      while (level < t.size() && t[level] == '#') {
        ++level;
      }
      if (level <= 6 && (level == t.size() || t[level] == ' ')) {
        endParagraph();
        blocks.push_back({.kind = Block::Kind::Heading, .level = static_cast<int>(level), .line = lineNumber,
                          .runs = parseInline(trim(t.substr(level)), colors)});
        ++index;
        continue;
      }
    }
    if ((t == "---" || t == "***" || t == "___") && paragraph.empty()) {
      blocks.push_back({.kind = Block::Kind::Rule, .line = lineNumber});
      ++index;
      continue;
    }
    if (t.starts_with("![[") && t.ends_with("]]")) {
      endParagraph();
      blocks.push_back({.kind = Block::Kind::Embed, .line = lineNumber, .runs = parseInline(t, colors)});
      ++index;
      continue;
    }
    if (t.starts_with('>')) {
      endParagraph();
      // > [!note] Title  → a callout; other quotes keep their lines.
      auto first = trim(t.substr(1));
      if (first.starts_with("[!")) {
        const auto close = first.find(']');
        Block callout{.kind = Block::Kind::Callout, .line = lineNumber};
        if (close != std::string_view::npos) {
          auto type = std::string(first.substr(2, close - 2));
          if (!type.empty() && (type.back() == '+' || type.back() == '-')) {
            type.pop_back();
          }
          std::ranges::transform(type, type.begin(), [](unsigned char c) { return std::tolower(c); });
          callout.marker = type;
          auto title = std::string(trim(first.substr(close + 1)));
          if (title.empty() && !type.empty()) {
            title = type;
            title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));
          }
          callout.title = title;
        }
        std::string body;
        for (++index; index < lines.size() && trim(lines[index]).starts_with('>'); ++index) {
          const auto inner = trim(trim(lines[index]).substr(1));
          body += (body.empty() ? "" : "\n") + std::string(inner);
        }
        callout.runs = parseInline(body, colors);
        blocks.push_back(std::move(callout));
        continue;
      }
      std::string body;
      for (; index < lines.size() && trim(lines[index]).starts_with('>'); ++index) {
        const auto inner = trim(trim(lines[index]).substr(1));
        body += (body.empty() ? "" : "\n") + std::string(inner);
      }
      blocks.push_back({.kind = Block::Kind::Quote, .line = lineNumber, .runs = parseInline(body, colors)});
      continue;
    }
    if (tableRow(line) && index + 1 < lines.size() && separatorRow(lines[index + 1])) {
      endParagraph();
      Block table{.kind = Block::Kind::Table, .line = lineNumber};
      std::vector<std::vector<Run>> header;
      for (const auto cell : cells(line)) {
        header.push_back(parseInline(cell, colors));
      }
      table.rows.push_back(std::move(header));
      for (index += 2; index < lines.size() && tableRow(lines[index]); ++index) {
        std::vector<std::vector<Run>> row;
        for (const auto cell : cells(lines[index])) {
          row.push_back(parseInline(cell, colors));
        }
        table.rows.push_back(std::move(row));
      }
      blocks.push_back(std::move(table));
      continue;
    }
    // List items: "- ", "* ", "+ ", "1. ", "1) ", optionally "[ ] " / "[x] ".
    {
      std::size_t marker = 0;
      std::string bullet;
      if (t.size() > 1 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ') {
        marker = 2;
        bullet = "•";
      } else {
        std::size_t digits = 0;
        while (digits < t.size() && std::isdigit(static_cast<unsigned char>(t[digits]))) {
          ++digits;
        }
        if (digits > 0 && digits + 1 < t.size() && (t[digits] == '.' || t[digits] == ')') && t[digits + 1] == ' ') {
          marker = digits + 2;
          bullet = std::string(t.substr(0, digits + 1));
        }
      }
      if (marker > 0) {
        endParagraph();
        auto content = t.substr(marker);
        int task = -1;
        if (content.size() >= 3 && content[0] == '[' && content[2] == ']'
            && (content.size() == 3 || content[3] == ' ')) {
          task = content[1] == ' ' ? 0 : 1;
          content = trim(content.substr(3));
        }
        blocks.push_back({.kind = Block::Kind::ListItem, .level = indentOf(line) / 2, .line = lineNumber,
                          .task = task, .marker = bullet, .code = std::string(content),
                          .runs = parseInline(content, colors)});
        ++index;
        // Lines that follow without a blank line and are not new items continue this item.
        while (index < lines.size() && !trim(lines[index]).empty()) {
          const auto next = trim(lines[index]);
          const bool item = (next.size() > 1 && (next[0] == '-' || next[0] == '*' || next[0] == '+') && next[1] == ' ')
                            || (!next.empty() && std::isdigit(static_cast<unsigned char>(next[0]))
                                && next.find_first_not_of("0123456789") != std::string_view::npos
                                && (next[next.find_first_not_of("0123456789")] == '.'
                                    || next[next.find_first_not_of("0123456789")] == ')'));
          if (item || next.starts_with('>') || next.starts_with("```") || next.starts_with('#')
              || next.starts_with('|') || next == "---" || next == "***") {
            break;
          }
          auto& last = blocks.back();
          last.code += "\n" + std::string(next);
          last.runs = parseInline(last.code, colors);
          ++index;
        }
        continue;
      }
    }
    if (paragraph.empty()) {
      paragraphLine = lineNumber;
    }
    // A single newline is a line break in Obsidian's default ("strict line breaks" off).
    paragraph += (paragraph.empty() ? "" : "\n") + std::string(t);
    ++index;
  }
  endParagraph();
  return blocks;
}

std::string toggleTask(std::string_view text, int line) {
  std::string out(text);
  std::size_t start = 0;
  for (int i = 0; i < line; ++i) {
    start = out.find('\n', start);
    if (start == std::string::npos) {
      return out;
    }
    ++start;
  }
  // The box sits right after the list marker: "- [ ] ", "* [x] ", "1. [ ] ". Brackets later in
  // the item's text are left alone.
  std::size_t at = out.find_first_not_of(" \t", start);
  if (at == std::string::npos) {
    return out;
  }
  if (out[at] == '-' || out[at] == '*' || out[at] == '+') {
    ++at;
  } else {
    const auto digits = out.find_first_not_of("0123456789", at);
    if (digits == at || digits == std::string::npos || (out[digits] != '.' && out[digits] != ')')) {
      return out;
    }
    at = digits + 1;
  }
  if (at + 4 > out.size() || out[at] != ' ' || out[at + 1] != '[' || out[at + 3] != ']'
      || (at + 4 < out.size() && out[at + 4] != ' ' && out[at + 4] != '\r' && out[at + 4] != '\n')) {
    return out;
  }
  out[at + 2] = out[at + 2] == ' ' ? 'x' : ' ';
  return out;
}

} // namespace lucarne::md
