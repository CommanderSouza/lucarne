#include "table.h"

#include <algorithm>

namespace lucarne::table {

std::optional<Format> formatFor(std::string_view path) {
  const auto dot = path.rfind('.');
  if (dot == std::string_view::npos || path.find('/', dot) != std::string_view::npos) {
    return std::nullopt;
  }
  std::string extension(path.substr(dot + 1));
  std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(c | 0x20); });
  if (extension == "tsv") {
    return Format::Tsv;
  }
  if (extension == "csv") {
    return Format::Csv;
  }
  return std::nullopt;
}

namespace {
// Counts the commas and semicolons outside quotes in the first record; ties go to the semicolon,
// since a semicolon file's decimals ("1,5") add commas to every row.
char csvSeparator(std::string_view text) {
  std::size_t commas = 0;
  std::size_t semicolons = 0;
  bool quoted = false;
  for (const char c : text) {
    if (c == '"') {
      quoted = !quoted;
    } else if (!quoted && (c == '\n' || c == '\r')) {
      if (commas || semicolons) {
        break;
      }
    } else if (!quoted) {
      commas += c == ',';
      semicolons += c == ';';
    }
  }
  return semicolons && semicolons >= commas ? ';' : ',';
}
} // namespace

Table parse(std::string_view text, Format format) {
  Table table;
  if (text.starts_with("\xEF\xBB\xBF")) {
    text.remove_prefix(3); // spreadsheet exports often start with a byte order mark
  }
  const char separator = format == Format::Tsv ? '\t' : csvSeparator(text);
  table.separator = separator;
  std::vector<std::string> row;
  std::string field;
  bool quoted = false;     // inside a quoted CSV field
  bool rowStarted = false; // something was read since the last line break
  const auto endField = [&] {
    row.push_back(std::move(field));
    field.clear();
  };
  const auto endRow = [&] {
    endField();
    table.columns = std::max(table.columns, row.size());
    table.rows.push_back(std::move(row));
    row.clear();
    rowStarted = false;
  };
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (quoted) {
      if (c != '"') {
        field += c;
      } else if (i + 1 < text.size() && text[i + 1] == '"') {
        field += '"';
        ++i;
      } else {
        quoted = false;
      }
      continue;
    }
    if (c == '"' && format == Format::Csv && field.empty()) {
      quoted = true;
      rowStarted = true;
    } else if (c == separator) {
      endField();
      rowStarted = true;
    } else if (c == '\n' || c == '\r') {
      if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
        ++i;
      }
      if (rowStarted || !row.empty()) {
        endRow(); // blank lines add no row
      }
    } else {
      field += c;
      rowStarted = true;
    }
  }
  if (rowStarted || quoted) {
    endRow();
  }
  for (auto& line : table.rows) {
    line.resize(table.columns);
  }
  return table;
}

std::string joinRow(const std::vector<std::string>& row, Format format, char separator) {
  if (!separator) {
    separator = format == Format::Tsv ? '\t' : ',';
  }
  std::string out;
  for (std::size_t i = 0; i < row.size(); ++i) {
    if (i > 0) {
      out += separator;
    }
    const auto& cell = row[i];
    if (format == Format::Csv && cell.find_first_of(std::string{separator, '"', '\r', '\n'}) != std::string::npos) {
      out += '"';
      for (const char c : cell) {
        out += c == '"' ? std::string("\"\"") : std::string(1, c);
      }
      out += '"';
    } else {
      out += cell;
    }
  }
  return out;
}

} // namespace lucarne::table
