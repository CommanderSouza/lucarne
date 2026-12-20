// The editor's paragraph index, from the Luciole patch in
// subprojects/packagefiles/luciole/visible-rows.patch.
#include "ui/controls/paragraph_index.h"

#include <cstdlib>
#include <print>
#include <random>
#include <string>

namespace {
int failures = 0;

void check(bool condition, const char* what) {
  if (!condition) {
    std::println(stderr, "FAIL: {}", what);
    ++failures;
  }
}

bool sameSplit(const ParagraphIndex& a, const ParagraphIndex& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].start != b[i].start || a[i].end != b[i].end) {
      return false;
    }
  }
  return true;
}

} // namespace

int main() {
  // Paragraphs end at LF, CR LF and lone CR; a final break leaves an empty last paragraph.
  ParagraphIndex index;
  index.setText("one\ntwo\r\nthree\rfour\n");
  check(index.size() == 5, "five paragraphs");
  check(index[1].start == 4 && index[1].end == 7 && index.next(1) == 9, "CR LF is one break");
  check(index[2].end == 14 && index[3].start == 15, "lone CR");
  check(index[4].start == index[4].end && index[4].start == index.text().size(), "empty last paragraph");
  check(index.indexForByte(8) == 1 && index.indexForByte(9) == 2, "a break belongs to the paragraph it ends");
  ParagraphIndex empty;
  empty.setText("");
  check(empty.size() == 1 && empty.totalHeight() > 0.0, "an empty text is one row");

  // Estimates, measurements and running tops.
  index.setEstimate(10.0F, 0.0F);
  check(index.totalHeight() == 50.0 && index.top(3) == 30.0, "one row each without wrapping");
  check(index.indexForY(-4.0) == 0 && index.indexForY(25.0) == 2 && index.indexForY(500.0) == 4, "paragraph at y");
  index.setMeasured(1, 32.0F, 120.0F);
  check(index.top(2) == 42.0 && index.totalHeight() == 72.0 && index[1].measured, "a measured height moves what follows");
  check(index.contentWidth() == 120.0F, "widest measured paragraph");
  check(index.indexForY(41.9) == 1 && index.indexForY(42.0) == 2, "y lookup after a measurement");
  index.setEstimate(10.0F, 2.0F);
  check(index[0].height == 20.0F && index[1].height == 32.0F, "wrapped estimate keeps measured heights");
  index.invalidate();
  check(!index[1].measured && index[1].height == 20.0F && index.contentWidth() == 0.0F, "invalidate");

  // An edit splits again only around the change; the rest keeps its measurements and lands
  // where a fresh split puts it.
  std::string text;
  for (int i = 0; i < 12; ++i) {
    text += "paragraph " + std::to_string(i) + "\n";
  }
  index = {};
  index.setText(text);
  index.setEstimate(10.0F, 0.0F);
  for (std::size_t i = 0; i < index.size(); ++i) {
    index.setMeasured(i, 15.0F, 1.0F);
  }
  text.insert(text.find("paragraph 6") + 4, "\nsplit ");
  index.setText(text);
  ParagraphIndex fresh;
  fresh.setText(text);
  check(sameSplit(index, fresh), "edit matches a fresh split");
  check(index[0].measured && index[4].measured && index[index.size() - 2].measured, "untouched paragraphs keep heights");
  check(!index[6].measured && !index[7].measured, "edited paragraphs are estimated again");

  // Random edits with every kind of line break, against a fresh split each time.
  std::mt19937 random(7);
  const std::string pieces[] = {"a", "bc", "\n", "\r", "\r\n", "\xC3\xA9", "  "};
  text.clear();
  index = {};
  index.setText(text);
  bool matches = true;
  for (int round = 0; round < 3000 && matches; ++round) {
    const std::size_t at = text.empty() ? 0 : random() % (text.size() + 1);
    const std::size_t length = text.empty() ? 0 : std::min<std::size_t>(random() % 4, text.size() - at);
    std::string insert;
    for (std::size_t n = random() % 4; n > 0; --n) {
      insert += pieces[random() % std::size(pieces)];
    }
    text.replace(at, length, insert);
    index.setText(text);
    fresh = {};
    fresh.setText(text);
    matches = sameSplit(index, fresh);
  }
  check(matches, "random edits match a fresh split");

  if (failures != 0) {
    return EXIT_FAILURE;
  }
  std::println("paragraph index: all checks passed");
}
