#include "editor.h"

#include "markdown.h"
#include "syntax.h"
#include "table_view.h"
#include "text_tools.h"

#include "core/deferred_call.h"
#include "core/text_clipboard.h"
#include "cursor-shape-v1-client-protocol.h"
#include "core/input/key_modifiers.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/scroll_view.h"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <utility>
#include <xkbcommon/xkbcommon.h>

// The reading view: a Markdown tab shown rendered, with the same block layout as Carnet's, or a
// TSV or CSV file shown as a table.

namespace lucarne {
namespace {
namespace fs = std::filesystem;

md::Colors colors() {
  return {paletteHex(ColorRole::OnSurface), paletteHex(ColorRole::OnSurfaceVariant), paletteHex(ColorRole::Primary),
          paletteHex(ColorRole::Tertiary), paletteHex(ColorRole::Secondary), paletteHex(ColorRole::TertiaryContainer)};
}

// Visible text of a small piece of our own markup: tags dropped, entities decoded.
std::string plainText(std::string_view markup) {
  std::string out;
  bool tag = false;
  for (std::size_t i = 0; i < markup.size(); ++i) {
    const char c = markup[i];
    if (c == '<') {
      tag = true;
    } else if (c == '>') {
      tag = false;
    } else if (!tag) {
      if (c == '&' && markup.find(';', i) != std::string_view::npos) {
        const auto end = markup.find(';', i);
        const auto entity = markup.substr(i, end - i + 1);
        out += entity == "&lt;" ? "<" : entity == "&gt;" ? ">" : entity == "&amp;" ? "&"
             : entity == "&quot;" ? "\"" : entity == "&#39;" || entity == "&apos;" ? "'" : std::string(entity);
        i = end;
      } else {
        out += c;
      }
    }
  }
  return out;
}

// Splits Text markup at spaces outside tags, so a paragraph with links can wrap word by word.
std::vector<std::string> words(std::string_view markup) {
  std::vector<std::string> out;
  std::string current;
  int depth = 0;
  for (std::size_t i = 0; i < markup.size(); ++i) {
    const char c = markup[i];
    if (c == '<') {
      depth += (i + 1 < markup.size() && markup[i + 1] == '/') ? -1 : 1;
    }
    current += c == '\n' ? ' ' : c;
    if ((c == ' ' || c == '\n') && depth == 0) {
      out.push_back(std::move(current));
      current.clear();
    }
  }
  if (!current.empty()) {
    out.push_back(std::move(current));
  }
  return out;
}

const char* calloutGlyph(const std::string& type) {
  if (type == "info" || type == "todo" || type == "note") return "info-circle";
  if (type == "tip" || type == "hint" || type == "important") return "bulb";
  if (type == "warning" || type == "caution" || type == "attention" || type == "danger" || type == "error"
      || type == "bug" || type == "failure" || type == "fail" || type == "missing") return "alert-triangle";
  if (type == "success" || type == "check" || type == "done") return "check";
  if (type == "question" || type == "faq" || type == "help") return "help";
  if (type == "quote" || type == "cite") return "quote";
  return "pencil";
}

ColorRole calloutColor(const std::string& type) {
  if (type == "warning" || type == "caution" || type == "attention") return ColorRole::Tertiary;
  if (type == "danger" || type == "error" || type == "bug" || type == "failure" || type == "fail") {
    return ColorRole::Error;
  }
  if (type == "success" || type == "check" || type == "done" || type == "tip" || type == "hint") {
    return ColorRole::Secondary;
  }
  return ColorRole::Primary;
}
} // namespace

void Editor::buildReader() {
  auto reader = std::make_unique<ScrollView>();
  m_reader = reader.get();
  reader->setFill(clearColorSpec());
  reader->setRadius(0);
  reader->setViewportPaddingV(Style::spaceLg);
  reader->content()->setAlign(FlexAlign::Stretch);
  reader->content()->setGap(Style::spaceSm);
  reader->setVisible(false);
  m_editorLayer->addChild(std::move(reader));
  auto table = std::make_unique<TableView>();
  m_table = table.get();
  m_table->setVisible(false);
  m_editorLayer->addChild(std::move(table));
  // The scroll view's viewport holds the whole document, so a press anywhere on it but a link
  // lands here: dragging selects text instead of dragging the page. The wheel and the scrollbar
  // still scroll.
  auto* viewport = static_cast<InputArea*>(m_reader->content()->parent());
  viewport->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
  viewport->setOnMotion([this, viewport](const InputArea::PointerData& event) {
    if (m_readerDragging) {
      // Motion events carry local coordinates only.
      float x = 0.0F;
      float y = 0.0F;
      Node::absolutePosition(viewport, x, y);
      m_selection.drag(m_surface.renderTarget().renderer(), x + event.localX, y + event.localY);
      m_surface.requestLayout();
    }
  });
  viewport->setOnPress([this](const InputArea::PointerData& event) {
    if (event.button != BTN_LEFT) {
      return;
    }
    m_readerDragging = event.pressed;
    if (event.pressed) {
      m_dispatcher.setFocus(nullptr); // Ctrl+C now copies the selection
      m_selection.press(m_surface.renderTarget().renderer(), event.sceneX, event.sceneY, event.time);
      m_surface.requestLayout();
    } else if (m_selection.empty()) {
      readerClicked(event.sceneY);
    }
  });
}

bool Editor::markdown(const Tab& tab) const {
  const auto choice = tab.state.options.language;
  return (choice == Language::Auto ? languageFor(tab.state.document.path) : choice) == Language::Markdown;
}

std::optional<table::Format> Editor::tableFormat(const Tab& tab) const {
  if (tab.state.options.language != Language::Auto) {
    return std::nullopt;
  }
  return table::formatFor(tab.state.document.path.string());
}

bool Editor::reading() const {
  return tab().state.reading && (markdown(tab()) || tableFormat(tab()));
}

void Editor::setReading(bool on) {
  if (on && !markdown(tab()) && !tableFormat(tab())) {
    setStatus("The reading view is for Markdown, TSV and CSV documents.");
    return;
  }
  if (on && m_replacing) {
    setSearch(true); // replacing is for the text itself
  }
  m_searchSelect = m_searchBar->visible(); // the other view goes to the match nearest its place
  tab().state.reading = on;
  showView();
  queueSession();
}

void Editor::showView() {
  const bool read = reading();
  const bool table = tableFormat(tab()).has_value();
  const bool available = markdown(tab()) || table;
  m_readButton->setVisible(available);
  m_readButton->setGlyph(read ? "pencil" : table ? "table" : "book");
  m_readButton->setTooltip(read ? "Edit (Ctrl+E)" : table ? "Table view (Ctrl+E)" : "Reading view (Ctrl+E)");
  m_editor->setVisible(!read);
  m_reader->setVisible(read && !table);
  m_table->setVisible(read && table);
  const bool searching = m_dispatcher.focusedArea() == m_query->inputArea();
  if (read) {
    if (!searching) {
      m_dispatcher.setFocus(nullptr);
    }
    rebuildReader(false);
  } else {
    // Free the rendered blocks; they are rebuilt when the view opens again.
    dropInlineEdit();
    m_readerBlocks.clear();
    m_selection.reset();
    auto& content = *m_reader->content();
    while (!content.children().empty()) {
      content.removeChild(content.children().back().get());
    }
    m_table->setText({}, table::Format::Tsv, {}, static_cast<float>(m_view.fontSize));
    if (!searching) {
      focusEditor();
    }
    updateSearch(std::exchange(m_searchSelect, false));
  }
  m_surface.requestLayout();
}

void Editor::rebuildReader(bool keepScroll) {
  if (const auto format = tableFormat(tab())) {
    m_table->setText(tab().state.document.text, *format, m_view.font, static_cast<float>(m_view.fontSize));
    updateSearch(std::exchange(m_searchSelect, false));
    m_surface.requestLayout();
    return;
  }
  const float offset = keepScroll ? m_reader->scrollOffset() : 0.0F;
  // A block being edited stays in edit across a rebuild (a reload, a ticked task).
  std::optional<std::pair<std::size_t, std::size_t>> resume;
  if (m_inline) {
    if (m_inline->tab == &tab() && !m_inline->fresh) {
      resume.emplace(m_inline->first, m_inline->input->cursorOffset());
    }
    dropInlineEdit();
  }
  m_selection.reset(); // the labels go with the old view
  m_readerBlocks.clear();
  auto& content = *m_reader->content();
  while (!content.children().empty()) {
    content.removeChild(content.children().back().get());
  }
  const float body = static_cast<float>(m_view.fontSize);
  const auto& text = tab().state.document.text;
  const auto blocks = md::parse(text, colors());
  // Each block's Markdown runs from its first line to the line before the next block, less the
  // blank lines between them.
  std::vector<std::string_view> lines;
  for (std::size_t start = 0; start <= text.size();) {
    const auto end = std::min(text.find('\n', start), text.size());
    lines.push_back(std::string_view(text).substr(start, end - start));
    start = end + 1;
  }
  const auto rangeOf = [&](std::size_t index) {
    const auto first = static_cast<std::size_t>(std::max(blocks[index].line, 0));
    auto last = index + 1 < blocks.size() ? static_cast<std::size_t>(blocks[index + 1].line) : lines.size();
    while (last > first + 1 && (last - 1 >= lines.size() || lines[last - 1].find_first_not_of(" \t\r") == std::string_view::npos)) {
      --last;
    }
    return std::pair{first, std::min(last, lines.size())};
  };
  if (blocks.empty()) {
    content.addChild(ui::label({.text = "This document is empty.", .fontSize = body,
                                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)}));
  }
  // Consecutive list items share a tight group, so lists read as one block.
  Flex* list = nullptr;
  for (std::size_t index = 0; index < blocks.size(); ++index) {
    const auto& block = blocks[index];
    const auto [first, last] = rangeOf(index);
    if (block.kind != md::Block::Kind::ListItem) {
      list = nullptr;
      addBlock(content, block);
      if (!content.children().empty()) {
        m_readerBlocks.push_back({content.children().back().get(), first, last});
      }
      continue;
    }
    if (!list) {
      auto group = ui::column({.align = FlexAlign::Stretch, .gap = std::round(body * 0.6F)});
      list = group.get();
      content.addChild(std::move(group));
    }
    addBlock(*list, block);
    m_readerBlocks.push_back({list->children().back().get(), first, last});
  }
  m_selection.collect(content);
  m_searchPending = m_searchBar->visible();
  m_reader->setScrollOffset(offset);
  m_surface.requestLayout();
  if (resume) {
    for (std::size_t i = 0; i < m_readerBlocks.size(); ++i) {
      if (m_readerBlocks[i].first == resume->first) {
        editBlock(i);
        if (m_inline) {
          m_inline->input->selectRange(resume->second, resume->second);
        }
        break;
      }
    }
  }
}

namespace {

// Byte offset where 0-based `line` starts, or the end of the text.
std::size_t startOfLine(std::string_view text, std::size_t line) {
  std::size_t at = 0;
  for (std::size_t i = 0; i < line; ++i) {
    const auto next = text.find('\n', at);
    if (next == std::string_view::npos) {
      return text.size();
    }
    at = next + 1;
  }
  return at;
}

} // namespace

void Editor::readerClicked(float sceneY) {
  // A click that selected nothing edits the block under it; below the last block it starts a new
  // paragraph. A block being edited goes back to its rendering.
  std::optional<std::size_t> target;
  bool below = true;
  for (std::size_t i = 0; i < m_readerBlocks.size(); ++i) {
    Node* node = m_readerBlocks[i].node;
    if (!node->visible()) {
      continue;
    }
    float x = 0.0F;
    float y = 0.0F;
    Node::absolutePosition(node, x, y);
    if (sceneY >= y - 4.0F && sceneY <= y + node->height() + 4.0F) {
      target = i;
    }
    below = below && sceneY > y + node->height() + 4.0F;
  }
  if (m_inline) {
    float x = 0.0F;
    float y = 0.0F;
    Node::absolutePosition(m_inline->input, x, y);
    below = below && sceneY > y + m_inline->input->height() + 4.0F;
  }
  const auto first = target ? std::optional(m_readerBlocks[*target].first) : std::nullopt;
  DeferredCall::callLater([this, first, below, lifetime = std::weak_ptr<int>(m_lifetime)] {
    if (lifetime.expired() || !reading()) {
      return;
    }
    std::optional<std::size_t> edited;
    std::ptrdiff_t delta = 0;
    if (m_inline) {
      const bool wasFresh = m_inline->fresh;
      edited = wasFresh ? std::nullopt : std::optional(m_inline->first);
      delta = finishInlineEdit();
      if (below && wasFresh) {
        return; // a click under a new, empty paragraph just closes it
      }
    }
    if (below) {
      editNewBlock();
      return;
    }
    if (!first) {
      return;
    }
    auto line = static_cast<std::ptrdiff_t>(*first);
    if (edited && *first > *edited) {
      line += delta; // the edit above moved this block
    }
    for (std::size_t i = 0; i < m_readerBlocks.size(); ++i) {
      if (static_cast<std::ptrdiff_t>(m_readerBlocks[i].first) == line) {
        editBlock(i);
        return;
      }
    }
  });
}

void Editor::editBlock(std::size_t index) {
  if (index >= m_readerBlocks.size() || m_inline || !m_editor->enabled() || tableFormat(tab())) {
    return;
  }
  const auto& block = m_readerBlocks[index];
  auto* parent = dynamic_cast<Flex*>(block.node->parent());
  if (!parent) {
    return;
  }
  const auto& text = tab().state.document.text;
  const auto start = startOfLine(text, block.first);
  auto end = startOfLine(text, block.last);
  if (end > start && end <= text.size() && text[end - 1] == '\n') {
    --end; // the block's last line break stays outside it
    if (end > start && text[end - 1] == '\r') {
      --end;
    }
  }
  m_inline = InlineEdit{.tab = &tab(), .first = block.first, .lines = block.last - block.first, .start = start, .end = end};
  const auto source = text.substr(start, end - start);
  insertInlineEditor(*parent, block.node, source, source.size());
}

void Editor::editNewBlock() {
  if (m_inline || !m_editor->enabled() || tableFormat(tab())) {
    return;
  }
  // Before the document's final line break, which stays the last character.
  const auto& text = tab().state.document.text;
  auto at = text.size();
  if (at > 0 && text[at - 1] == '\n') {
    --at;
    if (at > 0 && text[at - 1] == '\r') {
      --at;
    }
  }
  m_inline = InlineEdit{.tab = &tab(), .first = 0, .lines = 0, .start = at, .end = at, .fresh = true};
  auto& content = *m_reader->content();
  // "This document is empty." goes while the first block is written.
  Node* placeholder = m_readerBlocks.empty() && !content.children().empty() ? content.children().back().get() : nullptr;
  insertInlineEditor(content, placeholder, {}, 0);
}

void Editor::insertInlineEditor(Flex& parent, Node* replaced, const std::string& source, std::size_t caret) {
  auto input = std::make_unique<Input>();
  Input* field = input.get();
  field->setMultiline(true);
  field->setWrap(true);
  field->setLineEnding(tab().state.document.lineEnding);
  field->setFontSize(static_cast<float>(m_view.fontSize));
  field->setFontFamily(m_view.font);
  field->setSurfaceRole(ColorRole::SurfaceContainerLow);
  field->setFrameRadius(Style::radiusMd);
  field->setHorizontalPadding(Style::spaceSm);
  // Coloured like the editor, with colours of its own so the document's stay as they are.
  auto syntax = std::make_shared<SyntaxColors>();
  field->setHighlight([syntax](std::string_view value, std::size_t from, std::size_t to) {
    return syntax->markup(Language::Markdown, value, from, to, syntaxPalette());
  });
  field->setValue(source);
  field->setSize(1.0F, static_cast<float>(m_view.fontSize) * 1.5F + 2 * Style::spaceSm);
  field->setOnChange([this](const std::string& value) { inlineChanged(value); });
  std::size_t at = parent.children().size();
  if (replaced) {
    for (std::size_t i = 0; i < parent.children().size(); ++i) {
      if (parent.children()[i].get() == replaced) {
        at = i + 1;
      }
    }
    replaced->setVisible(false);
    replaced->setParticipatesInLayout(false);
  }
  parent.insertChildAt(at, std::move(input));
  m_inline->input = field;
  m_selection.clear();
  m_dispatcher.setFocus(field->inputArea());
  const auto position = std::min(caret, source.size());
  field->selectRange(position, position);
  updateSearch(false); // the block's own text is not on the page while it is edited
  m_surface.requestLayout();
}

void Editor::inlineChanged(const std::string& value) {
  if (!m_inline || m_inline->tab != &tab()) {
    return;
  }
  const auto& text = tab().state.document.text;
  std::string replacement = value;
  if (m_inline->fresh) {
    if (value.empty()) {
      return; // nothing written yet: the document stays as it was
    }
    // A new paragraph needs a blank line after the one before it.
    const std::string_view before = std::string_view(text).substr(0, m_inline->start);
    const auto& ending = tab().state.document.lineEnding;
    const bool blankBefore = before.ends_with("\n\n") || before.ends_with("\n\r\n");
    const std::string separator = before.empty() || blankBefore ? ""
                                  : before.ends_with('\n')     ? ending
                                                               : ending + ending;
    m_inlineApplying = true;
    m_editor->replaceRange(m_inline->start, m_inline->end, separator);
    m_inlineApplying = false;
    m_inline->start += separator.size();
    m_inline->end = m_inline->start;
    m_inline->fresh = false;
  }
  // Through the editor, so the change has its undo step, marks the tab changed and is kept in the session.
  m_inlineApplying = true;
  m_editor->replaceRange(m_inline->start, m_inline->end, replacement);
  m_inlineApplying = false;
  m_inline->end = m_inline->start + replacement.size();
  m_surface.requestLayout();
}

std::ptrdiff_t Editor::finishInlineEdit() {
  if (!m_inline) {
    return 0;
  }
  const auto& text = tab().state.document.text;
  const auto now = static_cast<std::ptrdiff_t>(std::count(text.begin() + static_cast<std::ptrdiff_t>(m_inline->start),
                                                          text.begin() + static_cast<std::ptrdiff_t>(std::min(m_inline->end, text.size())), '\n')) + 1;
  const auto delta = m_inline->fresh ? 0 : now - static_cast<std::ptrdiff_t>(m_inline->lines);
  if (m_dispatcher.focusedArea() == m_inline->input->inputArea()) {
    m_dispatcher.setFocus(nullptr);
  }
  m_inline.reset();
  if (reading()) {
    rebuildReader();
  }
  return delta;
}

void Editor::dropInlineEdit() {
  if (!m_inline) {
    return;
  }
  if (m_dispatcher.focusedArea() == m_inline->input->inputArea()) {
    m_dispatcher.setFocus(nullptr);
  }
  m_inline->input->setEnabled(false);
  m_inline.reset();
}

void Editor::fitInlineEdit() {
  if (!m_inline || m_inline->input->width() <= 1.0F) {
    return;
  }
  // The editor grows with its text, so the page scrolls instead of the block.
  auto* input = m_inline->input;
  const float height = std::max(input->documentHeight(), static_cast<float>(m_view.fontSize) * 1.5F) + 2 * Style::spaceSm;
  if (std::abs(input->height() - height) > 0.5F) {
    input->setSize(input->width(), height);
    input->scrollToY(0.0F);
    m_surface.requestLayout();
  }
}

void Editor::addRuns(Flex& parent, const std::vector<md::Run>& runs, float fontSize, bool bold, ColorRole color) {
  const bool links = std::ranges::any_of(runs, [](const md::Run& run) { return run.kind == md::Run::Kind::Url; });
  const auto weight = bold ? FontWeight::Bold : FontWeight::Normal;
  // Wiki links and tags have no target outside a notes vault: they are shown as coloured text.
  const auto asMarkup = [](const md::Run& run) {
    if (run.kind == md::Run::Kind::Text || run.kind == md::Run::Kind::Url) {
      return run.markup;
    }
    const auto role = run.kind == md::Run::Kind::Tag ? ColorRole::Secondary : ColorRole::Primary;
    return "<span foreground=\"" + paletteHex(role) + "\">" + run.markup + "</span>";
  };
  if (!links) {
    std::string markup;
    for (const auto& run : runs) {
      markup += asMarkup(run);
    }
    Label* label = nullptr;
    parent.addChild(ui::label({.out = &label, .fontSize = fontSize, .fontWeight = weight,
                               .color = colorSpecFromRole(color), .maxLines = 0}));
    label->setUseMarkup(true);
    label->setText(markup);
    return;
  }
  // Links need their own clickable pieces, so the paragraph flows word by word.
  auto flow = ui::row({.align = FlexAlign::Center, .wrap = true, .gap = 0.0F});
  for (const auto& run : runs) {
    if (run.kind != md::Run::Kind::Url) {
      for (auto& word : words(asMarkup(run))) {
        Label* label = nullptr;
        flow->addChild(ui::label({.out = &label, .fontSize = fontSize, .fontWeight = weight,
                                  .color = colorSpecFromRole(color), .maxLines = 1}));
        label->setUseMarkup(true);
        label->setText(word);
      }
      continue;
    }
    Button* link = nullptr;
    flow->addChild(ui::button({.out = &link, .text = plainText(run.markup), .fontSize = fontSize,
                               .controlHeight = fontSize + 10.0F, .variant = ButtonVariant::Ghost,
                               .tooltip = run.target, .paddingH = 2.0F,
                               .onClick = [this, target = run.target] {
                                 DeferredCall::callLater([this, target, lifetime = std::weak_ptr<int>(m_lifetime)] {
                                   if (!lifetime.expired()) {
                                     openLink(target);
                                   }
                                 });
                               }}));
    // The button palette sets the text colour, so links get one in the accent colour.
    Button::ButtonPalette palette;
    palette.normal = {clearColorSpec(), clearColorSpec(), colorSpecFromRole(ColorRole::Primary)};
    palette.hover = {colorSpecFromRole(ColorRole::Primary, 0.12F), clearColorSpec(), colorSpecFromRole(ColorRole::Primary)};
    palette.pressed = palette.hover;
    palette.disabled = palette.normal;
    link->setCustomPalette(palette);
  }
  parent.addChild(std::move(flow));
}

void Editor::addBlock(Flex& parent, const md::Block& block) {
  const float body = static_cast<float>(m_view.fontSize);
  switch (block.kind) {
  case md::Block::Kind::Heading: {
    const float sizes[] = {body * 1.6F, body * 1.4F, body * 1.22F, body * 1.1F, body, body * 0.94F};
    parent.addChild(ui::label({.text = "", .height = block.level <= 2 ? 10.0F : 4.0F}));
    addRuns(parent, block.runs, sizes[std::clamp(block.level, 1, 6) - 1], true, ColorRole::OnSurface);
    break;
  }
  case md::Block::Kind::Paragraph:
  case md::Block::Kind::Embed: addRuns(parent, block.runs, body, false, ColorRole::OnSurface); break;
  case md::Block::Kind::ListItem: {
    // The marker sits beside the item's first line, not the middle of a long item.
    const bool links = std::ranges::any_of(block.runs, [](const md::Run& run) { return run.kind == md::Run::Kind::Url; });
    const float firstLine = links ? body + 10.0F : std::round(body * 1.32F);
    auto line = ui::row({.align = FlexAlign::Start, .gap = Style::spaceSm});
    if (block.level > 0) {
      line->addChild(ui::label({.text = "", .width = static_cast<float>(block.level) * 24.0F}));
    }
    auto mark = ui::column({.align = FlexAlign::Center, .justify = FlexJustify::Center, .width = 20.0F,
                            .height = firstLine});
    if (block.task >= 0) {
      const int source = block.line;
      mark->addChild(ui::checkbox({.checked = block.task == 1, .scale = 0.62F, .onChange = [this, source](bool) {
        DeferredCall::callLater([this, source, lifetime = std::weak_ptr<int>(m_lifetime)] {
          if (!lifetime.expired()) {
            toggleTask(source);
          }
        });
      }}));
    } else if (block.marker == "•") {
      // A dot in the accent colour; nested items get a ring.
      const float size = std::round(body * 0.5F);
      auto dot = ui::box({.fill = block.level % 2 == 0 ? colorSpecFromRole(ColorRole::Primary, 0.9F) : clearColorSpec(),
                          .styleRadius = size / 2, .width = size, .height = size});
      if (block.level % 2 == 1) {
        dot->setBorder(colorSpecFromRole(ColorRole::Primary, 0.9F), 1.5F);
      }
      mark->addChild(std::move(dot));
    } else {
      mark->addChild(ui::label({.text = block.marker, .fontSize = body, .fontWeight = FontWeight::SemiBold,
                                .color = colorSpecFromRole(ColorRole::Primary, 0.9F)}));
    }
    line->addChild(std::move(mark));
    auto content = ui::column({.align = FlexAlign::Stretch, .flexGrow = 1.0F});
    addRuns(*content, block.runs, body, false, block.task == 1 ? ColorRole::OnSurfaceVariant : ColorRole::OnSurface);
    line->addChild(std::move(content));
    parent.addChild(std::move(line));
    break;
  }
  case md::Block::Kind::Quote: {
    auto quote = ui::row({.align = FlexAlign::Stretch, .gap = Style::spaceMd});
    quote->addChild(ui::box({.fill = colorSpecFromRole(ColorRole::Primary, 0.7F), .styleRadius = 2.0F, .width = 3.0F}));
    auto content = ui::column({.align = FlexAlign::Stretch, .paddingV = 2.0F, .flexGrow = 1.0F});
    addRuns(*content, block.runs, body, false, ColorRole::OnSurfaceVariant);
    quote->addChild(std::move(content));
    parent.addChild(std::move(quote));
    break;
  }
  case md::Block::Kind::Callout: {
    const auto role = calloutColor(block.marker);
    auto card = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs, .padding = Style::spaceMd,
                            .fill = colorSpecFromRole(role, 0.12F), .styleRadius = Style::radiusLg});
    card->addChild(ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm},
                           ui::glyph({.glyph = calloutGlyph(block.marker), .glyphSize = 18.0F,
                                      .color = colorSpecFromRole(role)}),
                           ui::label({.text = block.title, .fontSize = body, .fontWeight = FontWeight::SemiBold,
                                      .color = colorSpecFromRole(role), .maxLines = 2})));
    if (!block.runs.empty()) {
      addRuns(*card, block.runs, body, false, ColorRole::OnSurface);
    }
    parent.addChild(std::move(card));
    break;
  }
  case md::Block::Kind::Code: {
    auto card = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs, .padding = Style::spaceMd,
                            .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh), .styleRadius = Style::radiusMd});
    if (!block.title.empty()) {
      card->addChild(ui::label({.text = block.title, .fontSize = Style::fontSizeCaption,
                                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)}));
    }
    Label* code = nullptr;
    card->addChild(ui::label({.out = &code, .fontSize = body * 0.94F, .color = colorSpecFromRole(ColorRole::OnSurface),
                              .maxLines = 0}));
    code->setFontFamily(m_view.font);
    code->setText(block.code);
    parent.addChild(std::move(card));
    break;
  }
  case md::Block::Kind::Rule:
    parent.addChild(ui::box({.fill = colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.3F), .height = 1.0F}));
    break;
  case md::Block::Kind::Table: {
    auto table = ui::column({.align = FlexAlign::Stretch, .padding = Style::spaceXs,
                             .fill = colorSpecFromRole(ColorRole::SurfaceContainerLow), .styleRadius = Style::radiusMd});
    for (std::size_t r = 0; r < block.rows.size(); ++r) {
      auto line = ui::row({.align = FlexAlign::Start, .gap = Style::spaceMd, .padding = Style::spaceXs});
      m_selection.setRowJoin(line.get(), "\t"); // cells copy as tab-separated values
      for (const auto& cell : block.rows[r]) {
        auto content = ui::column({.align = FlexAlign::Stretch, .flexGrow = 1.0F});
        addRuns(*content, cell, body * 0.94F, r == 0, ColorRole::OnSurface);
        line->addChild(std::move(content));
      }
      table->addChild(std::move(line));
      if (r == 0) {
        table->addChild(ui::box({.fill = colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.3F), .height = 1.0F}));
      }
    }
    parent.addChild(std::move(table));
    break;
  }
  case md::Block::Kind::Properties: {
    auto card = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs, .padding = Style::spaceMd,
                            .fill = colorSpecFromRole(ColorRole::SurfaceContainerLow), .styleRadius = Style::radiusMd});
    for (const auto& [name, value] : block.properties) {
      auto* row = card->addChild(ui::row({.align = FlexAlign::Start, .gap = Style::spaceMd},
                             ui::label({.text = name, .fontSize = Style::fontSizeCaption,
                                        .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .width = 130.0F,
                                        .maxLines = 1, .ellipsize = TextEllipsize::End}),
                             ui::label({.text = value, .fontSize = Style::fontSizeCaption,
                                        .color = colorSpecFromRole(ColorRole::OnSurface), .maxLines = 4,
                                        .flexGrow = 1.0F})));
      m_selection.setRowJoin(row, ": "); // a property copies as it is written
    }
    parent.addChild(std::move(card));
    break;
  }
  }
}

void Editor::toggleTask(int line) {
  if (!reading() || !m_editor->enabled()) {
    return;
  }
  // Change only the box's one character, so undo and the cursor stay put.
  const auto& text = tab().state.document.text;
  const auto next = md::toggleTask(text, line);
  const auto at = static_cast<std::size_t>(std::ranges::mismatch(text, next).in1 - text.begin());
  if (at < text.size()) {
    const auto cursor = m_editor->cursorOffset();
    const auto anchor = m_editor->anchorOffset();
    m_editor->replaceRange(at, at + 1, std::string(1, next[at]));
    m_editor->selectRange(anchor, cursor);
  }
}

void Editor::openLink(const std::string& target) {
  if (target.empty() || target.front() == '#') {
    return;
  }
  GError* error = nullptr;
  const char* scheme = g_uri_peek_scheme(target.c_str()); // interned, not freed
  if (scheme && std::string_view(scheme) != "file") {
    if (!g_app_info_launch_default_for_uri(target.c_str(), nullptr, &error)) {
      setStatus(std::string("Could not open the link. ") + error->message, true);
      g_clear_error(&error);
    }
    return;
  }
  // A local file: a file:// URI, or a path relative to this document.
  fs::path path;
  if (scheme) {
    const std::unique_ptr<char, decltype(&g_free)> local(g_filename_from_uri(target.c_str(), nullptr, nullptr), g_free);
    if (local) {
      path = local.get();
    }
  } else {
    const auto bare = target.substr(0, target.find('#'));
    const std::unique_ptr<char, decltype(&g_free)> decoded(g_uri_unescape_string(bare.c_str(), nullptr), g_free);
    path = decoded ? decoded.get() : bare;
    if (path.is_relative()) {
      const auto& document = tab().state.document.path;
      if (document.empty()) {
        setStatus("Save this document to follow links to other files.", true);
        return;
      }
      path = document.parent_path() / path;
    }
  }
  std::error_code exists;
  if (path.empty() || !fs::exists(path, exists)) {
    setStatus("Could not find " + path.string() + ".", true);
    return;
  }
  if (languageFor(path) == Language::Markdown) {
    openFile(path.lexically_normal());
    return;
  }
  const std::unique_ptr<char, decltype(&g_free)> uri(g_filename_to_uri(fs::absolute(path).c_str(), nullptr, nullptr),
                                                     g_free);
  if (!uri || !g_app_info_launch_default_for_uri(uri.get(), nullptr, &error)) {
    setStatus(std::string("Could not open the file. ") + (error ? error->message : ""), true);
    g_clear_error(&error);
  }
}

bool Editor::readerKey(std::uint32_t sym, std::uint32_t modifiers) {
  if (m_table->visible()) {
    return m_table->key(sym, modifiers);
  }
  if (modifiers == KeyMod::Ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C)) {
    auto* clipboard = Input::textClipboard();
    auto text = m_selection.text(m_surface.renderTarget().renderer());
    if (!clipboard || text.empty()) {
      return false;
    }
    clipboard->setClipboardText(std::move(text));
    return true;
  }
  if (modifiers == KeyMod::Ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) {
    m_selection.selectAll(m_surface.renderTarget().renderer());
    m_surface.requestLayout();
    return true;
  }
  if (modifiers & ~KeyMod::Shift) {
    return false;
  }
  const float page = std::max(40.0F, m_reader->height() - 3 * static_cast<float>(m_view.fontSize));
  const float line = std::round(static_cast<float>(m_view.fontSize) * 2.4F);
  switch (sym) {
  case XKB_KEY_Up: m_reader->scrollBy(-line); break;
  case XKB_KEY_Down: m_reader->scrollBy(line); break;
  case XKB_KEY_Page_Up: m_reader->scrollBy(-page); break;
  case XKB_KEY_Page_Down: case XKB_KEY_space: m_reader->scrollBy(modifiers & KeyMod::Shift ? -page : page); break;
  case XKB_KEY_Home: m_reader->setScrollOffset(0.0F); break;
  case XKB_KEY_End: m_reader->setScrollOffset(m_reader->maxScrollOffset()); break;
  default: return false;
  }
  m_surface.requestLayout();
  return true;
}

} // namespace lucarne
