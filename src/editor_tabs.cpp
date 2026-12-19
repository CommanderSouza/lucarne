#include "editor.h"

#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "cursor-shape-v1-client-protocol.h"
#include "text_tools.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/select_dropdown_popup.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <linux/input-event-codes.h>
#include <span>

namespace lucarne {
namespace {
constexpr float tabHeight = Style::controlHeightSm;
constexpr float minTabWidth = 96.0F;
constexpr float maxTabWidth = 240.0F;
constexpr float dragThreshold = 8.0F;
constexpr float dragEdge = 14.0F;

auto tabButton(Button** out, std::string glyph, std::string tooltip, std::function<void()> click) {
  return ui::button({.out = out, .glyph = std::move(glyph), .glyphSize = Style::baseGlyphSize * 0.85F,
                     .controlHeight = tabHeight, .variant = ButtonVariant::Ghost, .tooltip = std::move(tooltip),
                     .minWidth = tabHeight, .onClick = std::move(click)});
}
} // namespace

void Editor::buildTabs() {
  // Transparent: the strip sits on the header bar.
  auto header = ui::box({.out = &m_tabHeader, .fill = clearColorSpec()});
  header->addChild(tabButton(&m_tabBack, "chevron-left", "Previous tab", [this] { stepTab(-1); }));
  header->addChild(tabButton(&m_tabForward, "chevron-right", "Next tab", [this] { stepTab(1); }));
  header->addChild(tabButton(&m_tabAdd, "plus", "New tab (Ctrl+T)", [this] { activate(Action::New); }));
  auto clip = ui::box({.out = &m_tabClip, .fill = clearColorSpec()});
  clip->setClipChildren(true);
  header->addChild(std::move(clip));
  auto marker = ui::box({.out = &m_tabDropMarker, .fill = colorSpecFromRole(ColorRole::Primary),
                         .styleRadius = 1.5F, .visible = false});
  marker->setHitTestVisible(false);
  marker->setZIndex(2);
  header->addChild(std::move(marker));
  auto ghost = ui::row({.out = &m_tabGhost, .align = FlexAlign::Center, .paddingH = Style::spaceSm,
                        .fill = colorSpecFromRole(ColorRole::SurfaceContainerHighest), .styleRadius = Style::radiusMd,
                        .border = colorSpecFromRole(ColorRole::OutlineVariant), .opacity = 0.94F, .visible = false},
      ui::label({.out = &m_tabGhostLabel, .fontSize = Style::fontSizeCaption,
                 .color = colorSpecFromRole(ColorRole::OnSurface), .maxLines = 1, .ellipsize = TextEllipsize::Middle}));
  ghost->setHitTestVisible(false);
  ghost->setZIndex(1);
  header->addChild(std::move(ghost));
  // Inline field shown over a tab while it is being renamed.
  auto rename = std::make_unique<Input>();
  m_rename = rename.get();
  rename->setControlHeight(tabHeight);
  rename->setFontSize(Style::fontSizeCaption);
  rename->setPlaceholder("Tab name");
  rename->setVisible(false);
  rename->setZIndex(3);
  rename->setOnSubmit([this](const std::string&) {
    finishRename(true);
    focusEditor();
  });
  rename->setOnFocusLoss([this] { finishRename(true); });
  header->addChild(std::move(rename));
  // The strip sits inside the header bar, which is added after it; draw it above the bar.
  header->setZIndex(1);
  m_root->addChild(std::move(header));
}

void Editor::layoutTabs(float left, float width, float top) {
  auto& renderer = m_surface.renderTarget().renderer();
  // The strip lives inside the header bar: no horizontal margin, centered vertically.
  const float gap = Style::spaceXs;
  const float height = headerHeight;
  const float edge = (height - tabHeight) / 2;
  m_tabHeader->arrange(renderer, {left, top, width, height});
  const float available = width - tabHeight - gap;
  // Each tab is as wide as its title, within limits; a long title is ellipsized.
  float total = 0.0F;
  for (auto& item : m_tabs) {
    item->label->setMaxWidth(maxTabWidth - tabHeight - 2 * edge);
    item->label->measure(renderer);
    item->stripWidth = std::clamp(std::ceil(item->label->width()) + tabHeight + 2 * edge, minTabWidth, maxTabWidth);
    total += item->stripWidth + gap;
  }
  const bool overflow = total - gap > available;
  const float x = overflow ? tabHeight + gap : 0.0F;
  const float contentWidth = std::max(minTabWidth, available - (overflow ? 2 * (tabHeight + gap) : 0.0F));
  // How many tabs from `first` fit in the strip; always at least one.
  const auto fitting = [&](std::size_t first) {
    std::size_t count = 0;
    float used = 0.0F;
    while (first + count < m_tabs.size()) {
      used += m_tabs[first + count]->stripWidth + (count ? gap : 0.0F);
      if (count && used > contentWidth) {
        break;
      }
      ++count;
    }
    return count;
  };
  m_tabOffset = std::min(m_tabOffset, m_tabs.empty() ? 0 : m_tabs.size() - 1);
  if (!m_tabDrag || !m_tabDrag->moving) {
    if (m_selected < m_tabOffset) {
      m_tabOffset = m_selected;
    }
    while (m_selected >= m_tabOffset + fitting(m_tabOffset)) {
      ++m_tabOffset;
    }
  }
  // Fill the strip: no empty room at the end while earlier tabs are scrolled away.
  while (m_tabOffset > 0 && m_tabOffset - 1 + fitting(m_tabOffset - 1) >= m_tabs.size()) {
    --m_tabOffset;
  }
  m_visibleTabs = fitting(m_tabOffset);
  float occupied = 0.0F;
  for (std::size_t index = m_tabOffset; index < m_tabOffset + m_visibleTabs; ++index) {
    auto& item = *m_tabs[index];
    item.stripWidth = std::min(item.stripWidth, contentWidth);
    item.stripX = occupied;
    occupied += item.stripWidth + gap;
  }
  occupied = std::max(0.0F, occupied - gap);
  m_tabClip->arrange(renderer, {x, edge, occupied, tabHeight});
  for (std::size_t index = 0; index < m_tabs.size(); ++index) {
    auto& tab = *m_tabs[index];
    const bool show = index >= m_tabOffset && index < m_tabOffset + m_visibleTabs;
    tab.labelBox->setVisible(show);
    if (!show) {
      continue;
    }
    const float tabWidth = tab.stripWidth;
    tab.labelBox->arrange(renderer, {tab.stripX, 0, tabWidth, tabHeight});
    tab.select->arrange(renderer, {0, 0, tabWidth - tabHeight, tabHeight});
    tab.label->setMaxWidth(tabWidth - tabHeight - 2 * edge);
    tab.label->measure(renderer);
    tab.label->arrange(renderer, {edge, (tabHeight - tab.label->height()) / 2, tab.label->maxWidth(), tab.label->height()});
    tab.close->arrange(renderer, {tabWidth - tabHeight, 0, tabHeight, tabHeight});
  }
  m_tabBack->setVisible(overflow);
  m_tabForward->setVisible(overflow);
  if (overflow) {
    m_tabBack->arrange(renderer, {0, edge, tabHeight, tabHeight});
    m_tabForward->arrange(renderer, {x + occupied + gap, edge, tabHeight, tabHeight});
  }
  m_tabAdd->arrange(renderer, {x + occupied + gap + (overflow ? tabHeight + gap : 0.0F), edge, tabHeight, tabHeight});
  const bool dragging = m_tabDrag && m_tabDrag->moving && m_tabHeader->containsScenePoint(m_tabDrag->x, m_tabDrag->y);
  m_tabGhost->setVisible(dragging);
  m_tabDropMarker->setVisible(dragging);
  if (dragging) {
    const auto slot = tabDropSlot(m_tabDrag->x);
    const float markerX = slot < m_tabOffset + m_visibleTabs ? x + m_tabs[slot]->stripX - gap / 2
                                                             : x + occupied + gap / 2;
    m_tabDropMarker->arrange(renderer, {markerX - 1.5F, 0, 3.0F, height});
    // Drag positions are in window coordinates; the strip starts at `left`.
    const float ghostWidth = m_tabDrag->source->stripWidth;
    const float ghostX = std::clamp(m_tabDrag->x - left - m_tabDrag->gripX, 0.0F, std::max(0.0F, width - ghostWidth));
    m_tabGhost->arrange(renderer, {ghostX, edge + 3.0F, ghostWidth, tabHeight});
  }
  if (m_renaming) {
    const auto index = static_cast<std::size_t>(
        std::ranges::find_if(m_tabs, [this](const auto& item) { return item.get() == m_renaming; }) - m_tabs.begin());
    const bool show = index >= m_tabOffset && index < m_tabOffset + m_visibleTabs;
    m_rename->setVisible(show);
    if (show) {
      // Cover the label but leave the close button usable.
      m_rename->arrange(renderer, {x + m_renaming->stripX, edge, m_renaming->stripWidth - tabHeight, tabHeight});
    }
  }
}

std::size_t Editor::tabDropSlot(float x) const {
  // The slot before the first visible tab whose middle lies right of the pointer.
  const float fromLeft = x - m_tabHeader->x() - m_tabClip->x();
  std::size_t slot = m_tabOffset;
  while (slot < m_tabOffset + m_visibleTabs && fromLeft > m_tabs[slot]->stripX + m_tabs[slot]->stripWidth / 2) {
    ++slot;
  }
  return slot;
}

int Editor::tabDragScrollDirection() const {
  if (!m_tabDrag || !m_tabDrag->moving || !m_tabHeader->containsScenePoint(m_tabDrag->x, m_tabDrag->y)) {
    return 0;
  }
  const float clipLeft = m_tabHeader->x() + m_tabClip->x();
  if (m_tabDrag->x < clipLeft + dragEdge && m_tabOffset > 0) {
    return -1;
  }
  if (m_tabDrag->x > clipLeft + m_tabClip->width() - dragEdge
      && m_tabOffset + m_visibleTabs < m_tabs.size()) {
    return 1;
  }
  return 0;
}

void Editor::updateTabDrag(float x, float y) {
  if (!m_tabDrag) {
    return;
  }
  auto& drag = *m_tabDrag;
  drag.x = x;
  drag.y = y;
  if (!drag.moving && m_tabs.size() > 1
      && std::max(std::abs(x - drag.startX), std::abs(y - drag.startY)) >= dragThreshold) {
    drag.moving = true;
    drag.source->labelBox->setOpacity(0.45F);
    drag.source->select->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING);
    m_tabGhostLabel->setText(tabTitle(*drag.source));
  }
  if (!drag.moving) {
    return;
  }
  if (!tabDragScrollDirection()) {
    m_tabDragScroll.stop();
  } else if (!m_tabDragScroll.active()) {
    m_tabDragScroll.startRepeating(std::chrono::milliseconds(180), [this] {
      if (const auto direction = tabDragScrollDirection()) {
        m_tabOffset = static_cast<std::size_t>(static_cast<int>(m_tabOffset) + direction);
        m_surface.requestLayout();
      } else {
        m_tabDragScroll.stop();
      }
    });
  }
  m_surface.requestLayout();
}

void Editor::cancelTabDrag() {
  if (m_tabDrag) {
    m_tabDrag->source->labelBox->setOpacity(1.0F);
    m_tabDrag->source->select->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB);
    m_tabDrag.reset();
    m_tabDragScroll.stop();
    m_surface.requestLayout();
  }
}

void Editor::finishTabDrag(float x, float y, bool insideTab) {
  if (!m_tabDrag) {
    return;
  }
  const auto drag = *m_tabDrag;
  cancelTabDrag();
  if (m_working || m_chooser) {
    return;
  }
  const auto source = std::ranges::find_if(m_tabs, [&drag](const auto& item) { return item.get() == drag.source; });
  if (!drag.moving) {
    if (insideTab) {
      selectTab(source - m_tabs.begin());
    }
    return;
  }
  if (!m_tabHeader->containsScenePoint(x, y)) {
    return;
  }
  auto* active = &tab();
  const auto destination = m_tabs.begin() + tabDropSlot(x);
  if (destination < source) {
    std::rotate(destination, source, source + 1);
  } else if (destination > source + 1) {
    std::rotate(source, source + 1, destination);
  } else {
    return;
  }
  m_selected = std::ranges::find_if(m_tabs, [active](const auto& item) { return item.get() == active; }) - m_tabs.begin();
  queueSession();
}

std::string Editor::displayName(const TabState& state) {
  if (state.document.path.empty()) {
    return state.name.empty() ? std::format("Untitled {}", std::max<std::size_t>(1, state.untitled)) : state.name;
  }
  const std::unique_ptr<char, decltype(&g_free)> name(
      g_filename_display_basename(state.document.path.c_str()), g_free);
  return name.get();
}

std::string Editor::tabTitle(const Tab& tab) const {
  const auto title = displayName(tab.state);
  return tab.state.dirty() ? "●  " + title : title;
}

std::size_t Editor::freeUntitled(const Tab* except) const {
  for (std::size_t number = 1;; ++number) {
    const auto name = std::format("Untitled {}", number);
    if (std::ranges::none_of(m_tabs, [&](const auto& item) {
          return item.get() != except && displayName(item->state) == name;
        })) {
      return number;
    }
  }
}

void Editor::beginRename(Tab* tab) {
  if (!m_sessionReady || m_working || m_chooser || m_dialogShade->visible()) {
    return;
  }
  if (!tab->state.document.path.empty()) {
    setStatus("Saved files are named after the file. Use Save As to rename.");
    return;
  }
  const auto position = std::ranges::find_if(m_tabs, [tab](const auto& item) { return item.get() == tab; });
  if (position == m_tabs.end()) {
    return;
  }
  if (tab != &this->tab()) {
    selectTab(static_cast<std::size_t>(position - m_tabs.begin()));
  }
  m_renaming = tab;
  m_rename->setValue(displayName(tab->state));
  m_rename->setVisible(true);
  m_surface.requestLayout();
  m_dispatcher.setFocus(m_rename->inputArea());
  m_rename->selectAll();
}

void Editor::finishRename(bool keep) {
  auto* tab = std::exchange(m_renaming, nullptr);
  if (!tab) {
    return;
  }
  m_rename->setVisible(false);
  if (keep) {
    const std::unique_ptr<char, decltype(&g_free)> stripped(g_strstrip(g_strdup(m_rename->value().c_str())), g_free);
    const std::string name = stripped.get();
    if (name.empty()) {
      // An empty name goes back to the "Untitled N" placeholder.
      if (!tab->state.name.empty()) {
        tab->state.name.clear();
        tab->state.untitled = freeUntitled(tab);
        queueSession();
      }
    } else if (name != displayName(tab->state)) {
      tab->state.name = name;
      queueSession();
    }
  }
  refreshTab(*tab);
  if (tab == &this->tab()) {
    sync();
    updatePanel();
  }
  m_surface.requestLayout();
}

void Editor::refreshTab(Tab& tab) {
  const bool selected = m_tabs[m_selected].get() == &tab;
  // The selected tab is a primary pill, the same as in Luciole and Carnet.
  tab.labelBox->setFill(selected ? colorSpecFromRole(ColorRole::Primary) : clearColorSpec());
  tab.label->setColor(colorSpecFromRole(selected ? ColorRole::OnPrimary : ColorRole::OnSurfaceVariant));
  tab.label->setFontWeight(selected ? FontWeight::SemiBold : FontWeight::Normal);
  tab.label->setText(tabTitle(tab));
  const auto ink = colorSpecFromRole(selected ? ColorRole::OnPrimary : ColorRole::OnSurfaceVariant);
  Button::ButtonPalette palette;
  palette.normal = {clearColorSpec(), clearColorSpec(), ink};
  palette.hover = {colorSpecFromRole(selected ? ColorRole::OnPrimary : ColorRole::OnSurface, 0.12F), clearColorSpec(),
                   colorSpecFromRole(selected ? ColorRole::OnPrimary : ColorRole::OnSurface)};
  palette.pressed = palette.hover;
  palette.disabled = palette.normal;
  tab.close->setCustomPalette(palette);
  tab.close->setOpacity(selected ? 1.0F : 0.7F);
}

void Editor::addTab(TabState state) {
  auto next = std::make_unique<Tab>();
  auto* tab = next.get();
  tab->state = std::move(state);
  if (tab->state.document.path.empty() && tab->state.name.empty()) {
    const auto title = displayName(tab->state);
    if (tab->state.untitled == 0
        || std::ranges::any_of(m_tabs, [&](const auto& item) { return displayName(item->state) == title; })) {
      tab->state.untitled = freeUntitled(nullptr);
    }
  }
  auto box = ui::box({.out = &tab->labelBox, .styleRadius = Style::radiusMd});
  box->addChild(ui::inputArea({
      .out = &tab->select, .acceptedButtons = InputArea::buttonMask(BTN_LEFT),
      .cursorShape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB,
      .onPress = [this, tab](const InputArea::PointerData& event) {
        if (event.button != BTN_LEFT) {
          return;
        }
        if (event.pressed && m_sessionReady && !m_working && !m_chooser) {
          m_tabDrag = TabDrag{tab, event.sceneX, event.sceneY, event.localX, event.sceneX, event.sceneY};
        } else if (!event.pressed && m_tabDrag && m_tabDrag->source == tab) {
          const bool inside = tab->select->containsScenePoint(event.sceneX, event.sceneY);
          const bool click = inside && !m_tabDrag->moving;
          finishTabDrag(event.sceneX, event.sceneY, inside);
          if (!click) {
            m_lastTabClick = nullptr;
          } else if (m_lastTabClick == tab && event.time - m_lastTabClickTime < 400) {
            m_lastTabClick = nullptr;
            beginRename(tab);
          } else {
            m_lastTabClick = tab;
            m_lastTabClickTime = event.time;
          }
        }
      },
      .configure = [this](InputArea& area) { area.setOnCancel([this] { cancelTabDrag(); }); }}));
  auto label = ui::label({.out = &tab->label, .fontSize = Style::fontSizeCaption, .maxLines = 1,
                           .ellipsize = TextEllipsize::Middle});
  label->setHitTestVisible(false);
  box->addChild(std::move(label));
  box->addChild(tabButton(&tab->close, "x", "Close tab (Ctrl+W)", [this, tab] {
    const std::weak_ptr<int> lifetime = m_lifetime;
    DeferredCall::callLater([this, tab, lifetime] {
      if (!lifetime.expired()) {
        closeTab(tab);
      }
    });
  }));
  m_tabClip->addChild(std::move(box));

  auto input = std::make_unique<Input>();
  tab->input = input.get();
  input->setMultiline(true);
  input->setHorizontalPadding(Style::spaceSm);
  input->setFrameVisible(false);
  input->setLineEnding(tab->state.document.lineEnding);
  input->setHighlight([tab](std::string_view value) {
    const auto choice = tab->state.options.language;
    return syntaxMarkup(choice == Language::Auto ? languageFor(tab->state.document.path, value) : choice, value);
  });
  configureTab(*tab);
  input->setValue(tab->state.document.text);
  input->selectRange(tab->state.anchor, tab->state.cursor);
  input->restoreDocumentScroll(tab->state.scrollX, tab->state.scrollY);
  input->setOnKeyEvent([this, tab](std::uint32_t sym, std::uint32_t mods) { return indentKey(*tab, sym, mods); });
  input->setOnChange([this, tab](const std::string& text) {
    tab->state.document.text = text;
    m_lineStartsDirty = true;
    if (text.size() > maxFileBytes) {
      // Typing has no cap, but opening does: say so before the file is saved this big.
      setStatus("This document is over 256 KiB. Lucarne can save it, but not open it again.", true);
    } else if (!m_working) {
      setStatus("");
    }
    sync();
    updatePanel();
    updateSearch(false);
    if (tab == &this->tab() && reading()) {
      rebuildReader();
    }
    queueSession();
  });
  input->setOnViewChanged([this] {
    queueSession();
    m_surface.requestLayout();
  });
  m_editorLayer->addChild(std::move(input));
  m_tabs.push_back(std::move(next));
  selectTab(m_tabs.size() - 1);
}

void Editor::configureTab(Tab& tab) {
  tab.input->setFontFamily(m_view.font);
  tab.input->setFontSize(m_view.fontSize);
  tab.input->setWrap(m_view.wrap);
  tab.input->setMarginColumn(m_view.showMargin ? m_view.marginColumn : 0);
  tab.input->setTabWidth(tab.state.options.tabWidth);
}

void Editor::selectTab(std::size_t index) {
  cancelTabDrag();
  if (index >= m_tabs.size()) {
    return;
  }
  m_dropdown->closeSelectDropdown();
  if (m_editor && index != m_selected) {
    const auto [x, y] = m_editor->documentScroll();
    tab().state.scrollX = x;
    tab().state.scrollY = y;
  }
  m_dispatcher.setFocus(nullptr);
  m_selected = index;
  m_editor = tab().input;
  m_lineStartsDirty = true;
  for (const auto& entry : m_tabs) {
    entry->input->setVisible(entry.get() == &tab());
    refreshTab(*entry);
  }
  m_editor->setEnabled(m_sessionReady && !m_opening && !m_chooser);
  showView();
  scheduleDiskCheck();
  setStatus("");
  focusEditor();
  m_editor->restoreDocumentScroll(tab().state.scrollX, tab().state.scrollY);
  sync();
  updatePanel();
  updateSearch(false);
  queueSession();
}

void Editor::stepTab(int delta) {
  if (m_working || m_chooser || !m_sessionReady || m_tabs.size() <= 1) {
    return;
  }
  const auto count = static_cast<int>(m_tabs.size());
  selectTab((static_cast<int>(m_selected) + delta + count) % count);
}

void Editor::closeTab(Tab* tab) {
  if (m_working || m_chooser || !m_sessionReady || m_dialogShade->visible()) {
    return;
  }
  const auto position = std::ranges::find_if(m_tabs, [tab](const auto& item) { return item.get() == tab; });
  if (position != m_tabs.end()) {
    const auto index = static_cast<std::size_t>(position - m_tabs.begin());
    if (tab->state.dirty()) {
      selectTab(index);
      activate(Action::Close);
    } else {
      removeTab(index);
    }
  }
}

void Editor::removeTab(std::size_t index) {
  if (m_tabs.size() == 1) {
    // Closing the last tab closes Lucarne; the next start opens an empty tab.
    quit(false);
    return;
  }
  cancelTabDrag();
  const auto [x, y] = m_editor->documentScroll();
  tab().state.scrollX = x;
  tab().state.scrollY = y;
  m_dispatcher.setFocus(nullptr);
  m_tabClip->removeChild(m_tabs[index]->labelBox);
  m_editorLayer->removeChild(m_tabs[index]->input);
  m_editor = nullptr;
  if (m_lastTabClick == m_tabs[index].get()) {
    m_lastTabClick = nullptr;
  }
  m_tabs.erase(m_tabs.begin() + index);
  if (index < m_selected) {
    --m_selected;
  }
  selectTab(std::min(m_selected, m_tabs.size() - 1));
}

void Editor::setDocument(Document document) {
  TabState state;
  state.savedText = document.text;
  state.savedBom = document.bom;
  state.document = std::move(document);
  if (m_tabs.size() == 1 && !dirty() && tab().state.document.path.empty()) {
    m_dropdown->closeSelectDropdown();
    tab().state = std::move(state);
    m_editor->setLineEnding(tab().state.document.lineEnding);
    m_editor->refreshHighlight();
    m_editor->setValue(tab().state.document.text);
    m_editor->selectRange(0, 0);
    configureTab(tab());
    m_editor->restoreDocumentScroll(0, 0);
    showView();
    sync();
    updatePanel();
    updateSearch(false);
  } else {
    addTab(std::move(state));
  }
  queueSession();
}

void Editor::queueSession() {
  if (m_sessionReady && !m_sessionTimer.active()) {
    m_sessionTimer.start(std::chrono::milliseconds(650), [this] { persistSession(); });
  }
}

void Editor::persistSession(bool keepTabs) {
  SessionData data{.tabs = {}, .recent = m_recent, .view = m_view, .selected = keepTabs ? m_selected : 0};
  // Without tabs when the last one was closed: the next start opens an empty tab.
  const std::size_t count = keepTabs ? m_tabs.size() : 0;
  data.tabs.reserve(count);
  for (const auto& tab : std::span(m_tabs).first(count)) {
    data.tabs.push_back(tab->state);
    auto& state = data.tabs.back();
    if (!tab->input->composing()) {
      state.cursor = tab->input->cursorOffset();
      state.anchor = tab->input->anchorOffset();
    }
    const auto [x, y] = tab->input->documentScroll();
    state.scrollX = x;
    state.scrollY = y;
  }
  m_session->queue(std::move(data));
}

void Editor::quit(bool keepTabs) {
  m_dispatcher.setFocus(nullptr);
  m_sessionTimer.stop();
  persistSession(keepTabs);
  const auto checkpoint = m_session->flush();
  if (!checkpoint && keepTabs && std::ranges::any_of(m_tabs, [](const auto& item) { return item->state.dirty(); })) {
    showDialog("Could not save the session", "Save your changed tabs before quitting, or quit without recovering them.",
               {}, {"Quit Without Recovery", [this] {
                 m_sessionReady = false;
                 m_surface.close();
               }});
    return;
  }
  m_sessionReady = false;
  m_surface.close();
}

void Editor::remember(const std::filesystem::path& path) {
  std::erase(m_recent, path);
  m_recent.insert(m_recent.begin(), path);
  if (m_recent.size() > maxRecents) {
    m_recent.resize(maxRecents);
  }
  if (m_panel == Panel::Recents) {
    refreshRecents();
  }
  queueSession();
}

} // namespace lucarne
