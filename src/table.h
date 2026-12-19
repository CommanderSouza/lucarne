#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Tables kept as plain text: tab-separated (.tsv) and comma-separated (.csv) values. The same
// file is in Carnet; change both copies together. Toolkit-free so it can be tested.
namespace lucarne::table {

enum class Format { Tsv, Csv };

struct Table {
  std::vector<std::vector<std::string>> rows; // the first row is the header
  std::size_t columns = 0;                    // the widest row; shorter rows are padded
  char separator = '\t';                      // ',' or ';' for CSV, found from the first row
};

// The format a file name implies, from its extension (case-insensitive).
std::optional<Format> formatFor(std::string_view path);
// TSV splits on tabs, with no quoting (the IANA definition); CSV follows RFC 4180: quoted fields
// may hold commas, doubled quotes and line breaks. A CSV file may also use semicolons, as
// spreadsheets do where the comma is the decimal mark: the separator the first row uses most wins. CR LF and LF endings both work, a trailing
// line break or a blank line adds no row, and every row is padded to the same width.
Table parse(std::string_view text, Format format);
// One row written back in the file's own format, for copying.
// `separator` 0 means the format's usual one.
std::string joinRow(const std::vector<std::string>& row, Format format, char separator = 0);

} // namespace lucarne::table
