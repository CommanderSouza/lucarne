#include "table.h"

#include <cstdlib>
#include <print>

using namespace lucarne::table;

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
  check(formatFor("Hardware/games.TSV") == Format::Tsv, "tsv extension, any case");
  check(formatFor("list.csv") == Format::Csv, "csv extension");
  check(!formatFor("notes.md") && !formatFor("dir.csv/file"), "other files are not tables");

  // TSV: tabs only, quotes are ordinary text, CR LF and blank lines tolerated, short rows padded.
  const auto tsv = parse("\xEF\xBB\xBFtitle\tstore\thours\r\n\"Quoted\" game\tSteam\t3\r\n\r\nShort\tGOG\n", Format::Tsv);
  check(tsv.rows.size() == 3 && tsv.columns == 3, "tsv shape");
  check(tsv.rows[0][0] == "title", "byte order mark dropped");
  check(tsv.rows[1][0] == "\"Quoted\" game", "tsv keeps quotes");
  check(tsv.rows[2].size() == 3 && tsv.rows[2][2].empty(), "short row padded");
  check(parse("a\tb", Format::Tsv).rows.size() == 1, "no trailing line break");
  check(parse("", Format::Tsv).rows.empty(), "empty file");
  check(parse("a\t\n", Format::Tsv).rows[0].size() == 2, "trailing empty cell");

  // CSV: RFC 4180 quoting with commas, doubled quotes and line breaks inside fields.
  const auto csv = parse("name,note\n\"Smith, J\",\"said \"\"hi\"\"\nthen left\"\n,\"\"\n", Format::Csv);
  check(csv.rows.size() == 3, "csv rows");
  check(csv.rows[1][0] == "Smith, J", "comma in quotes");
  check(csv.rows[1][1] == "said \"hi\"\nthen left", "doubled quote and line break");
  check(csv.rows[2][0].empty() && csv.rows[2][1].empty(), "empty fields");

  // Semicolon CSV, as spreadsheets write it where the comma is the decimal mark.
  const auto semicolon = parse("Produto;Preço;Nota\nCafé;12,50;\"a; b\"\nPão;3,20;\n", Format::Csv);
  check(semicolon.separator == ';' && semicolon.columns == 3, "semicolon separator found");
  check(semicolon.rows[1][1] == "12,50" && semicolon.rows[1][2] == "a; b", "commas kept in semicolon files");
  check(joinRow(semicolon.rows[1], Format::Csv, semicolon.separator) == "Café;12,50;\"a; b\"",
        "semicolon row copies with semicolons");
  check(csv.separator == ',' && parse("\"a;b\",c\n", Format::Csv).separator == ',',
        "quoted semicolons do not count");
  check(parse("one\ntwo\n", Format::Csv).separator == ',', "single column stays comma");

  // Copying a row writes it back in the file's format.
  check(joinRow({"a", "b c"}, Format::Tsv) == "a\tb c", "tsv row");
  check(joinRow({"Smith, J", "said \"hi\"", "x"}, Format::Csv) == "\"Smith, J\",\"said \"\"hi\"\"\",x", "csv row quoting");
  const auto again = parse(joinRow(csv.rows[1], Format::Csv), Format::Csv);
  check(again.rows.size() == 1 && again.rows[0] == csv.rows[1], "csv round trip");

  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
