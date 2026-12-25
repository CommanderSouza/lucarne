#pragma once

#include "table.h"

#include "ui/controls/flex.h"
#include "ui/controls/virtual_list_view.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class Label;

// A read-only table for .tsv and .csv files: the header row stays in place over a virtual list,
// so files with thousands of rows scroll smoothly. The same file is in Carnet (namespace
// aside); change both copies together.
namespace lucarne {

class TableView final : public Flex {
public:
  TableView();

  // Shows `text` parsed as `format`, in `font` ("" for the UI font) at `fontSize`.
  void setText(std::string_view text, table::Format format, const std::string& font, float fontSize);
  // Rows below the header, and columns.
  std::size_t rowCount() const noexcept { return m_table.rows.empty() ? 0 : m_table.rows.size() - 1; }
  std::size_t columnCount() const noexcept { return m_table.columns; }
  // Arrows, Page Up/Down and Home/End move the selected row; Ctrl+C copies it in the file's
  // format. Returns true when the key was used.
  bool key(std::uint32_t sym, std::uint32_t modifiers);
  // Selects a row and scrolls to it.
  void select(std::size_t index);
  std::optional<std::size_t> selected() const noexcept { return m_selected; }
  // The rows with a cell that `matches`, for Find.
  std::vector<std::size_t> findRows(const std::function<bool(std::string_view)>& matches) const;

private:
  class Rows final : public VirtualListAdapter {
  public:
    explicit Rows(TableView& view) : m_view(view) {}
    std::size_t itemCount() const override { return m_view.rowCount(); }
    std::uint64_t itemRevision(std::size_t) const override { return m_view.m_revision; }
    bool itemInteractive(std::size_t) const override { return true; }
    float measureItem(Renderer&, std::size_t, float) override { return m_view.m_rowHeight; }
    std::unique_ptr<Node> createItem() override;
    void bindItem(Renderer& renderer, Node& item, std::size_t index, float width, bool hovered) override;
    void onActivate(std::size_t index) override { m_view.select(index); }

  private:
    TableView& m_view;
  };

  // A row of cell labels; Flex keeps a background node among its children, so the labels are
  // listed separately.
  class Row final : public Flex {
  public:
    Row();
    std::vector<Label*> cells;
  };

  void fillCells(Row& row, const std::vector<std::string>& cells, bool header);

  table::Table m_table;
  table::Format m_format = table::Format::Tsv;
  std::vector<float> m_weights; // column shares of the width, from their contents
  std::string m_font;
  float m_fontSize = 14.0F;
  float m_rowHeight = 28.0F;
  std::uint64_t m_revision = 0;
  std::optional<std::size_t> m_selected;
  Rows m_rows{*this};
  Row* m_header = nullptr;
  Node* m_rule = nullptr;
  Label* m_empty = nullptr;
  VirtualListView* m_list = nullptr;
};

} // namespace lucarne
