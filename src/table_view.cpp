#include "table_view.h"

#include "core/input/key_modifiers.h"
#include "core/text_clipboard.h"
#include "ui/builders.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"

#include <algorithm>
#include <cmath>
#include <glib.h>
#include <xkbcommon/xkbcommon.h>

namespace lucarne {
namespace {

// Rows sampled to size the columns; enough to be representative, cheap for huge files.
constexpr std::size_t sampledRows = 2000;

// A cell on one line: line breaks and tabs inside CSV fields become spaces.
std::string oneLine(const std::string& cell) {
  std::string out = cell;
  std::ranges::replace_if(out, [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
  return out;
}

} // namespace

TableView::Row::Row() {
  setDirection(FlexDirection::Horizontal);
  setAlign(FlexAlign::Center);
  setGap(Style::spaceMd);
  setPadding(0.0F, Style::spaceSm);
  setStyleRadius(Style::radiusSm);
}

TableView::TableView() {
  setDirection(FlexDirection::Vertical);
  setAlign(FlexAlign::Stretch);
  setGap(0.0F);
  auto header = std::make_unique<Row>();
  m_header = header.get();
  addChild(std::move(header));
  auto rule = ui::box({.fill = colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.3F), .height = 1.0F});
  m_rule = rule.get();
  addChild(std::move(rule));
  addChild(ui::label({.out = &m_empty, .text = "This table is empty.", .fontSize = Style::fontSizeBody,
                      .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .visible = false}));
  addChild(ui::virtualListView({.out = &m_list, .itemGap = 0.0F, .overscanItems = 8, .adapter = &m_rows,
                                .flexGrow = 1.0F}));
  m_list->scrollView().setReserveScrollbarGutter(true); // keeps the rows as wide as the header
}

void TableView::setText(std::string_view text, table::Format format, const std::string& font, float fontSize) {
  m_table = table::parse(text, format);
  m_format = format;
  m_font = font;
  m_fontSize = fontSize;
  m_rowHeight = std::round(fontSize * 1.5F) + Style::spaceSm;
  m_selected.reset();
  // Each column gets a share of the width that follows its longest cell, within limits, so a
  // title column is wide and a yes/no column is narrow.
  m_weights.assign(m_table.columns, 3.0F);
  const auto sampled = std::min(m_table.rows.size(), sampledRows);
  for (std::size_t r = 0; r < sampled; ++r) {
    for (std::size_t c = 0; c < m_table.columns; ++c) {
      const auto& cell = m_table.rows[r][c];
      const auto length = static_cast<float>(g_utf8_strlen(cell.data(), static_cast<gssize>(cell.size())));
      m_weights[c] = std::clamp(length, m_weights[c], 40.0F);
    }
  }
  const auto empty = m_table.rows.empty();
  m_empty->setVisible(empty);
  m_header->setVisible(!empty);
  m_rule->setVisible(!empty);
  if (!empty) {
    fillCells(*m_header, m_table.rows.front(), true);
    // The rows leave room for the scrollbar; so does the header, to line up with them.
    m_header->setPadding(0.0F, Style::spaceSm + m_list->scrollView().scrollbarGutter(), 0.0F, Style::spaceSm);
    m_header->setMinHeight(m_rowHeight);
  }
  ++m_revision;
  m_list->scrollView().setScrollOffset(0.0F);
  m_list->notifyDataChanged();
  markLayoutDirty();
}

void TableView::fillCells(Row& row, const std::vector<std::string>& cells, bool header) {
  // Rows are recycled, so a row from a table with other columns is reshaped first.
  while (row.cells.size() > m_table.columns) {
    row.removeChild(row.cells.back());
    row.cells.pop_back();
  }
  while (row.cells.size() < m_table.columns) {
    Label* label = nullptr;
    row.addChild(ui::label({.out = &label, .fontSize = m_fontSize, .maxLines = 1, .ellipsize = TextEllipsize::End}));
    row.cells.push_back(label);
  }
  for (std::size_t c = 0; c < m_table.columns; ++c) {
    auto* label = row.cells[c];
    label->setFlexGrow(m_weights[c]);
    label->setFontSize(m_fontSize);
    label->setFontFamily(m_font);
    label->setFontFeatures("tnum");
    label->setFontWeight(header ? FontWeight::SemiBold : FontWeight::Normal);
    label->setColor(colorSpecFromRole(ColorRole::OnSurface));
    label->setText(oneLine(cells[c]));
  }
}

std::unique_ptr<Node> TableView::Rows::createItem() {
  return std::make_unique<Row>();
}

void TableView::Rows::bindItem(Renderer&, Node& item, std::size_t index, float, bool hovered) {
  auto& row = static_cast<Row&>(item);
  m_view.fillCells(row, m_view.m_table.rows[index + 1], false);
  const bool selected = m_view.m_selected == index;
  // Every other row is shaded, so a long row is easy to follow across the columns.
  row.setFill(selected  ? colorSpecFromRole(ColorRole::SecondaryContainer)
              : hovered ? colorSpecFromRole(ColorRole::Hover, 0.35F)
              : index % 2 == 1 ? colorSpecFromRole(ColorRole::SurfaceContainerLow)
                               : clearColorSpec());
  if (selected) {
    for (auto* label : row.cells) {
      label->setColor(colorSpecFromRole(ColorRole::OnSecondaryContainer));
    }
  }
}

void TableView::select(std::size_t index) {
  if (index >= rowCount()) {
    return;
  }
  m_selected = index;
  ++m_revision;
  m_list->notifyDataChanged();
  m_list->scrollToIndex(index);
  markLayoutDirty();
}

std::vector<std::size_t> TableView::findRows(const std::function<bool(std::string_view)>& matches) const {
  std::vector<std::size_t> rows;
  for (std::size_t i = 0; i < rowCount(); ++i) {
    if (std::ranges::any_of(m_table.rows[i + 1], [&](const std::string& cell) { return matches(cell); })) {
      rows.push_back(i);
    }
  }
  return rows;
}

bool TableView::key(std::uint32_t sym, std::uint32_t modifiers) {
  if (rowCount() == 0) {
    return false;
  }
  if (modifiers == KeyMod::Ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C)) {
    auto* clipboard = Input::textClipboard();
    if (!clipboard || !m_selected) {
      return false;
    }
    clipboard->setClipboardText(table::joinRow(m_table.rows[*m_selected + 1], m_format, m_table.separator));
    return true;
  }
  if (modifiers != 0) {
    return false;
  }
  const auto page = static_cast<std::size_t>(std::max(1.0F, m_list->height() / m_rowHeight - 1.0F));
  const auto last = rowCount() - 1;
  const auto at = m_selected.value_or(0);
  switch (sym) {
  case XKB_KEY_Up: select(m_selected ? (at > 0 ? at - 1 : 0) : 0); break;
  case XKB_KEY_Down: select(m_selected ? std::min(at + 1, last) : 0); break;
  case XKB_KEY_Page_Up: select(at > page ? at - page : 0); break;
  case XKB_KEY_Page_Down: select(std::min(at + page, last)); break;
  case XKB_KEY_Home: select(0); break;
  case XKB_KEY_End: select(last); break;
  default: return false;
  }
  return true;
}

} // namespace lucarne
