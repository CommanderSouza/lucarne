#include "editor.h"

#include "manual_layout.h"

#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "lucarne_config.h"
#include "core/deferred_call.h"
#include "table_view.h"
#include "text_tools.h"
#include "ui/builders.h"
#include "ui/controls/context_menu.h"
#include "ui/controls/input.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select_dropdown_popup.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <format>
#include <linux/input-event-codes.h>
#include <stdexcept>
#include <utility>
#include <xkbcommon/xkbcommon.h>

namespace lucarne {
namespace {
constexpr float menuWidth = 226.0F;
// The reading view keeps lines to a comfortable length and centres them.
constexpr float readableWidth = 760.0F;

std::unique_ptr<Button> toolbarButton(Button** out, std::string glyph, std::string text, std::string tooltip,
                                      std::function<void()> click) {
  return ui::button({.out = out, .text = std::move(text), .glyph = std::move(glyph), .glyphSize = Style::baseGlyphSize,
                     .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Ghost,
                     .tooltip = std::move(tooltip), .minWidth = Style::controlHeightSm, .onClick = std::move(click)});
}

// The edit menu's entries; their ids follow the actions'.
enum EditId { EditCut = 100, EditCopy, EditPaste, EditSelectAll, EditUndo, EditRedo };

bool inside(const Node* node, float x, float y) {
  float nx = 0.0F;
  float ny = 0.0F;
  Node::absolutePosition(node, nx, ny);
  return node->visible() && x >= nx && y >= ny && x < nx + node->width() && y < ny + node->height();
}
} // namespace

Editor::Editor(WaylandConnection& connection, RenderContext& renderer, TextInputService& textInput,
               std::vector<std::filesystem::path> initialFiles)
    : m_connection(connection), m_surface(connection),
      m_dropdown(std::make_unique<SelectDropdownPopup>(connection, renderer)) {
  buildScene();
  m_root->setPopupContext(m_dropdown.get());
  addTab();
  m_surface.setDebugName("lucarne");
  m_surface.setRenderContext(&renderer);
  m_surface.setAnimationManager(&m_animations);
  m_surface.setSceneRoot(m_root.get());
  m_surface.setPrepareFrameCallback([this](bool, bool) { layout(); });
  m_surface.setConfigureCallback([this](std::uint32_t, std::uint32_t) { m_surface.requestLayout(); });
  m_surface.setCloseRequestCallback([this] { activate(Action::Quit); });
  if (!m_surface.initialize(nullptr, {.width = 860, .height = 620, .minWidth = 420, .minHeight = 270,
                                      .title = tabTitle(tab()) + " — Lucarne", .appId = LUCARNE_APP_ID})) {
    throw std::runtime_error("could not create the Wayland window");
  }
  m_dispatcher.setSceneRoot(m_root.get());
  m_dispatcher.setTextInputContext(m_surface.wlSurface(), &textInput);
  m_dispatcher.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
    m_connection.setCursorShape(serial, shape);
  });
  m_paletteChanged = paletteChanged().connect([this] {
    for (const auto& tab : m_tabs) {
      tab->input->refreshHighlight();
    }
    if (reading()) {
      rebuildReader(); // its colours are baked into the markup
    }
    m_surface.requestLayout();
  });
  connection.setPointerEventCallback([this](const PointerEvent& event) { pointer(event); });
  connection.setKeyboardEventCallback([this](const KeyboardEvent& event) { key(event); });
  connection.setKeyboardFocusCallback([this](wl_surface* surface, bool entered) {
    if (surface != m_surface.wlSurface()) {
      return;
    }
    if (entered) {
      scheduleDiskCheck(); // catches changes a file monitor can miss, such as on network mounts
    }
    if (!entered) {
      m_dispatcher.setFocus(nullptr);
    } else if (!m_dialogShade->visible() && !m_menuFrame->visible()) {
      focusEditor();
    }
  });
  sync();
  openPaths(std::move(initialFiles));
  restoreSession();
}

Editor::~Editor() {
  cancelTabDrag();
  m_dropdown->closeSelectDropdown();
  m_sessionTimer.stop();
  if (m_sessionReady) {
    persistSession();
  }
  m_lifetime.reset();
  if (m_chooser) {
    g_cancellable_cancel(m_chooser);
    g_clear_object(&m_chooser);
  }
  g_clear_object(&m_portal);
  m_connection.setPointerEventCallback({});
  m_connection.setKeyboardEventCallback({});
  m_connection.setKeyboardFocusCallback({});
  m_dispatcher.setSceneRoot(nullptr);
  m_dispatcher.setTextInputContext(nullptr, nullptr);
  m_surface.setSceneRoot(nullptr);
}

void Editor::buildScene() {
  m_root = std::make_unique<ManualBox>();
  m_root->setFill(colorSpecFromRole(ColorRole::Surface));
  m_root->setAnimationManager(&m_animations);
  buildTabs();

  auto header = ui::box({.out = &m_header, .fill = colorSpecFromRole(ColorRole::SurfaceContainer)});
  header->addChild(ui::row({.out = &m_headerLeft, .align = FlexAlign::Center, .gap = Style::spaceXs},
      toolbarButton(&m_open, "folder-open", "", "Open a file (Ctrl+O)", [this] { activate(Action::Open); }),
      toolbarButton(nullptr, "history", "", "Recent documents (Ctrl+Shift+O)",
                    [this] { activate(Action::Recents); })));
  header->addChild(ui::row({.out = &m_headerRight, .align = FlexAlign::Center, .gap = Style::spaceXs},
      toolbarButton(&m_readButton, "book", "", "Reading view (Ctrl+E)", [this] { activate(Action::Reading); }),
      toolbarButton(&m_save, "device-floppy", "", "Save (Ctrl+S)", [this] { activate(Action::Save); }),
      toolbarButton(nullptr, "info-circle", "", "Document info", [this] { activate(Action::Info); }),
      toolbarButton(&m_more, "dots-vertical", "", "Main menu", [this] { setMenu(!m_menuFrame->visible()); })));
  header->addChild(ui::label({.out = &m_title, .text = "Untitled", .fontSize = Style::fontSizeBody,
                             .fontWeight = FontWeight::SemiBold, .color = colorSpecFromRole(ColorRole::OnSurface),
                             .maxLines = 1, .textAlign = TextAlign::Center, .ellipsize = TextEllipsize::Middle}));
  m_root->addChild(std::move(header));

  auto editorLayer = std::make_unique<ManualNode>();
  m_editorLayer = editorLayer.get();
  m_editorLayer->setClipChildren(true);
  m_root->addChild(std::move(editorLayer));
  buildEditorExtras();
  buildReader();
  buildTools();
  m_root->addChild(ui::label({.out = &m_status, .fontSize = Style::fontSizeCaption,
                             .maxLines = 2, .ellipsize = TextEllipsize::End, .visible = false}));
  m_root->addChild(ui::label({.out = &m_position, .fontSize = Style::fontSizeCaption,
                             .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .maxLines = 1}));

  auto dismiss = ui::inputArea({.out = &m_menuDismiss,
                                .acceptedButtons = InputArea::buttonMask({BTN_LEFT, BTN_RIGHT}),
                                .visible = false, .onPress = [this](const InputArea::PointerData& event) {
    if (event.pressed) {
      setMenu(false);
    }
  }});
  dismiss->setZIndex(10);
  m_root->addChild(std::move(dismiss));
  auto menuFrame = ui::box({.out = &m_menuFrame, .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh),
                            .styleRadius = Style::radiusLg, .visible = false});
  menuFrame->setZIndex(11);
  auto menu = std::make_unique<ContextMenuControl>();
  m_menu = menu.get();
  menu->setCompact(true);
  menu->setMenuWidth(menuWidth);
  menu->setEntries(mainMenuEntries());
  menu->setOnActivate([this](const ContextMenuControlEntry& entry) {
    const auto target = m_menuTarget;
    setMenu(false);
    if (target == EditTarget::None) {
      activate(static_cast<Action>(entry.id));
    } else {
      runEdit(target, entry.id);
    }
  });
  menuFrame->addChild(std::move(menu));
  m_root->addChild(std::move(menuFrame));

  auto shade = ui::box({.out = &m_dialogShade, .fill = colorSpecFromRole(ColorRole::Scrim, 0.56F), .visible = false});
  shade->setZIndex(20);
  auto blocker = std::make_unique<InputArea>();
  shade->addChild(std::move(blocker));
  shade->addChild(ui::column({.out = &m_dialog, .align = FlexAlign::Stretch, .gap = Style::spaceMd,
                              .padding = Style::spaceLg, .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh),
                              .styleRadius = Style::radiusLg},
      ui::label({.out = &m_dialogTitle, .fontSize = Style::fontSizeBody, .fontWeight = FontWeight::SemiBold}),
      ui::label({.out = &m_dialogMessage, .fontSize = Style::fontSizeBody,
                 .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .maxLines = 0}),
      ui::row({.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm},
          ui::button({.text = "Cancel", .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Ghost,
                      .onClick = [this] { dismissDialog(); }}),
          ui::button({.out = &m_dialogOther, .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Ghost,
                      .onClick = [this] { chooseDialog(m_otherChoice); }}),
          ui::button({.out = &m_dialogPrimary, .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Primary,
                      .onClick = [this] { chooseDialog(m_primaryChoice); }}))));
  m_root->addChild(std::move(shade));
}

void Editor::layout() {
  auto& renderer = m_surface.renderTarget().renderer();
  const float w = static_cast<float>(m_surface.width());
  const float h = static_cast<float>(m_surface.height());
  const float edge = Style::spaceSm;
  const float margin = Style::spaceMd;
  if (!m_dropdown->isSelectDropdownOpen()) {
    m_dropdown->setParent(m_surface.xdgSurface(), m_surface.wlSurface(),
                          m_connection.outputForSurface(m_surface.wlSurface()));
  }
  m_root->arrange(renderer, {0, 0, w, h});
  // One header bar: icon actions on both sides and the tabs in between, like a browser.
  m_header->arrange(renderer, {0, 0, w, headerHeight});
  const auto left = m_headerLeft->measure(renderer, {});
  const auto right = m_headerRight->measure(renderer, {});
  m_headerLeft->arrange(renderer, {edge, 0, left.width, headerHeight});
  m_headerRight->arrange(renderer, {w - edge - right.width, 0, right.width, headerHeight});
  const float tabsX = edge + left.width + Style::spaceMd;
  layoutTabs(tabsX, std::max(1.0F, w - tabsX - right.width - edge - Style::spaceMd), 0.0F);
  const float chromeEnd = headerHeight;
  m_title->setVisible(false); // the tabs name the documents; the window title still does too

  const auto [line, column] = lineColumn(tab().state.document.text, m_editor->cursorOffset(),
                                         tab().state.options.tabWidth);
  if (!reading()) {
    m_position->setText(std::format("Ln {}, Col {}", line, column));
  } else if (m_table->visible()) {
    const auto rows = m_table->rowCount();
    m_position->setText(std::format("{} row{}, {} column{}", rows, rows == 1 ? "" : "s", m_table->columnCount(),
                                    m_table->columnCount() == 1 ? "" : "s"));
  } else {
    m_position->setText("Reading view");
  }
  m_position->measure(renderer);
  const float positionWidth = m_position->width();
  float footer = m_position->height() + 2 * edge;
  if (m_status->visible()) {
    m_status->setMaxWidth(std::max(1.0F, w - positionWidth - 3 * margin));
    m_status->measure(renderer);
    const auto height = m_status->height();
    footer = std::max(footer, height + 2 * edge);
    m_status->arrange(renderer, {margin, h - footer + edge, m_status->maxWidth(), height});
  }
  m_position->arrange(renderer, {w - positionWidth - margin, h - footer + edge,
                                 positionWidth, m_position->height()});
  const float bodyTop = layoutSearch(w, chromeEnd);
  const float bodyHeight = std::max(1.0F, h - bodyTop - footer);
  const float minSidebarWidth = m_panel == Panel::Recents ? 250.0F : 292.0F;
  const float sidebarWidth = m_panel == Panel::None ? 0.0F : std::clamp(w * 0.41F, minSidebarWidth, 345.0F);
  const float editorWidth = std::max(1.0F, w - sidebarWidth);
  m_editorLayer->arrange(renderer, {0, bodyTop, editorWidth, bodyHeight});
  layoutEditorExtras(renderer, margin, edge, std::max(1.0F, editorWidth - 2 * margin),
                     std::max(1.0F, bodyHeight - 2 * edge));
  if (m_reader->visible()) {
    // The scrollbar sits at the pane's edge; the text is centred by padding inside it.
    const float side = std::max(margin, (editorWidth - readableWidth) / 2);
    m_reader->setViewportPaddingH(Style::spaceSm);
    m_reader->content()->setPadding(0.0F, side - Style::spaceSm, 0.0F, side - Style::spaceSm);
    m_reader->arrange(renderer, {0, 0, editorWidth, bodyHeight});
    fitInlineEdit();
    m_selection.relayout(renderer);
    if (m_searchPending && m_reader->visible()) {
      m_searchPending = false;
      updateSearch(std::exchange(m_searchSelect, false));
    }
  }
  if (m_table->visible()) {
    m_table->arrange(renderer, {margin, edge, std::max(1.0F, editorWidth - 2 * margin), std::max(1.0F, bodyHeight - edge)});
  }
  if (m_sidebar->visible()) {
    m_sidebar->arrange(renderer, {editorWidth, bodyTop, sidebarWidth, bodyHeight});
    auto* panel = m_panel == Panel::Info ? m_info : m_panel == Panel::Preferences ? m_preferences : m_recents;
    panel->arrange(renderer, {0, 0, sidebarWidth, bodyHeight});
  }
  if (m_menuFrame->visible()) {
    const auto height = m_menu->measure(renderer, {}).height;
    m_menuDismiss->arrange(renderer, {0, 0, w, h});
    if (m_menuTarget != EditTarget::None) {
      // At the pointer, kept inside the window; above it when there is no room below.
      const float menuX = std::clamp(m_menuX, edge, std::max(edge, w - menuWidth - edge));
      const float below = m_menuY + height <= h - edge ? m_menuY : m_menuY - height;
      m_menuFrame->arrange(renderer, {menuX, std::clamp(below, edge, std::max(edge, h - height - edge)), menuWidth, height});
    } else {
      // Directly under the menu button, right edges aligned.
      float buttonX = 0.0F;
      float buttonY = 0.0F;
      Node::absolutePosition(m_more, buttonX, buttonY);
      const float menuX = std::max(edge, buttonX + m_more->width() - menuWidth);
      m_menuFrame->arrange(renderer, {menuX, buttonY + m_more->height() + 2.0F, menuWidth, height});
    }
    m_menu->arrange(renderer, {0, 0, menuWidth, height});
  }
  if (m_dialogShade->visible()) {
    const float width = std::min(w - 2 * margin, 430.0F);
    m_dialogShade->arrange(renderer, {0, 0, w, h});
    m_dialogShade->children().front()->arrange(renderer, {0, 0, w, h});
    m_dialogMessage->setMaxWidth(std::max(1.0F, width - 2 * Style::spaceLg));
    const auto height = m_dialog->measure(renderer, {.minWidth = width, .maxWidth = width}).height;
    m_dialog->arrange(renderer, {(w - width) / 2, (h - height) / 2, width, height});
  }
}

void Editor::pointer(const PointerEvent& event) {
  if (m_dropdown->isSelectDropdownOpen()) {
    const bool onDropdown = event.surface == m_dropdown->wlSurface();
    if (m_dropdown->onPointerEvent(event) || onDropdown) {
      return;
    }
    if (event.type == PointerEvent::Type::Button && event.pressed) {
      m_dropdown->closeSelectDropdown();
      return;
    }
  }
  if (event.surface && event.surface != m_surface.wlSurface()) {
    return;
  }
  const auto x = static_cast<float>(event.sx);
  const auto y = static_cast<float>(event.sy);
  switch (event.type) {
  case PointerEvent::Type::Enter: m_dispatcher.pointerEnter(x, y, event.serial); break;
  case PointerEvent::Type::Leave: m_dispatcher.pointerLeave(); break;
  case PointerEvent::Type::Motion:
    updateTabDrag(x, y);
    m_dispatcher.pointerMotion(x, y, event.serial);
    break;
  case PointerEvent::Type::Button:
    // A right-click on the text opens the edit menu; the text never sees it, so the selection stays.
    if (event.button == BTN_RIGHT && event.pressed && !m_dialogShade->visible() && !m_menuFrame->visible()
        && !m_tabDrag && openEditMenu(x, y)) {
      break;
    }
    if (!m_dispatcher.pointerButton(x, y, event.button, event.pressed, event.serial, event.time, event.touch)
        && event.pressed && event.button == BTN_LEFT && y < headerHeight
        && !m_dialogShade->visible()) {
      m_surface.beginMove(event.serial);
    }
    break;
  case PointerEvent::Type::Axis:
    m_dispatcher.pointerAxis(x, y, event.axis, event.axisSource, event.axisValue, event.axisDiscrete, event.axisValue120,
                            event.axisLines, event.axisGestureSerial);
    break;
  }
}

void Editor::key(const KeyboardEvent& event) {
  if (m_dropdown->isSelectDropdownOpen()) {
    m_dropdown->onKeyboardEvent(event);
    return;
  }
  if (!event.pressed) {
    return;
  }
  if (event.sym == XKB_KEY_Escape && m_tabDrag) {
    cancelTabDrag();
    m_dispatcher.cancelPointerCapture();
    return;
  }
  if (m_renaming && event.sym == XKB_KEY_Escape) {
    finishRename(false);
    focusEditor();
    return;
  }
  if (m_dialogShade->visible()) {
    if (event.sym == XKB_KEY_Escape) {
      dismissDialog();
    } else if (event.sym == XKB_KEY_Tab || event.sym == XKB_KEY_ISO_Left_Tab) {
      m_dispatcher.cycleTabFocusInSubtree(m_dialog, event.modifiers & KeyMod::Shift);
    } else {
      m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, true, event.preedit);
    }
    return;
  }
  if (m_menuFrame->visible()) {
    if (event.sym == XKB_KEY_Escape) {
      setMenu(false);
    } else if (event.sym == XKB_KEY_Up || event.sym == XKB_KEY_Down) {
      m_menu->moveHighlight(event.sym == XKB_KEY_Up ? -1 : 1);
    } else if (!event.repeat && KeySymbol::isEnterOrSpace(event.sym)) {
      m_menu->activateHighlighted();
    }
    return;
  }
  if (!event.repeat && !event.preedit) {
    const auto shortcut = xkb_keysym_to_lower(event.sym);
    const bool tabKey = event.sym == XKB_KEY_Tab || event.sym == XKB_KEY_ISO_Left_Tab;
    if (tabKey && (event.modifiers == KeyMod::Ctrl || event.modifiers == (KeyMod::Ctrl | KeyMod::Shift))) {
      stepTab(event.modifiers & KeyMod::Shift ? -1 : 1);
      return;
    }
    if (event.modifiers == KeyMod::Ctrl) {
      switch (shortcut) {
      case XKB_KEY_t: case XKB_KEY_n: activate(Action::New); return;
      case XKB_KEY_o: activate(Action::Open); return;
      case XKB_KEY_s: activate(Action::Save); return;
      case XKB_KEY_w: activate(Action::Close); return;
      case XKB_KEY_q: activate(Action::Quit); return;
      case XKB_KEY_f: activate(Action::Find); return;
      case XKB_KEY_h: activate(Action::Replace); return;
      case XKB_KEY_comma: activate(Action::Preferences); return;
      case XKB_KEY_e: activate(Action::Reading); return;
      default: break;
      }
    }
    if (event.modifiers == (KeyMod::Ctrl | KeyMod::Shift) && (shortcut == XKB_KEY_s || shortcut == XKB_KEY_o)) {
      activate(shortcut == XKB_KEY_s ? Action::SaveAs : Action::Recents);
      return;
    }
    if (event.sym == XKB_KEY_F2 && !event.modifiers) {
      activate(Action::Rename);
      return;
    }
    if (event.sym == XKB_KEY_F5 && !event.modifiers) {
      activate(Action::Reload);
      return;
    }
    if (event.sym == XKB_KEY_F3 && m_searchBar->visible()) {
      findNext(event.modifiers & KeyMod::Shift ? -1 : 1);
      return;
    }
    if (KeySymbol::isEnter(event.sym) && event.modifiers == KeyMod::Shift
        && m_dispatcher.focusedArea() == m_query->inputArea()) {
      findNext(-1);
      return;
    }
    if (event.sym == XKB_KEY_Escape && m_inline) {
      finishInlineEdit(); // a block edited in the reading view shows rendered again
      return;
    }
    if (event.sym == XKB_KEY_Escape) {
      if (m_searchBar->visible()) {
        setSearch(false);
      } else if (m_panel != Panel::None) {
        setPanel(Panel::None);
      }
      return;
    }
    if (tabKey && m_dispatcher.focusedArea() != m_editor->inputArea()) {
      m_dispatcher.cycleTabFocus(event.modifiers & KeyMod::Shift);
      return;
    }
  }
  if (reading() && !m_dispatcher.focusedArea() && readerKey(event.sym, event.modifiers)) {
    return;
  }
  m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, true, event.preedit);
}

void Editor::focusEditor() {
  // Hidden behind the reading view, the editor must not take typing.
  if (m_editor->enabled() && m_editor->visible()) {
    m_dispatcher.setFocus(m_editor->inputArea());
  }
}

void Editor::setMenu(bool open) {
  if (open) {
    m_dropdown->closeSelectDropdown();
    cancelTabDrag();
  }
  if (open && m_menuTarget == EditTarget::None) {
    m_menu->setEntries(mainMenuEntries());
  }
  m_menuFrame->setVisible(open);
  m_menuDismiss->setVisible(open);
  if (open) {
    m_dispatcher.setFocus(nullptr);
    m_menu->setHighlightedIndex(0);
  } else {
    // Back to what the menu was opened on: the block being edited, the reading view or the editor.
    const auto target = m_menuTarget;
    m_menuTarget = EditTarget::None;
    if (target == EditTarget::Inline && m_inline && m_inline->input) {
      m_dispatcher.setFocus(m_inline->input->inputArea());
    } else if (target != EditTarget::Reader && target != EditTarget::Table) {
      focusEditor();
    }
  }
  m_surface.requestLayout();
}

void Editor::showDialog(std::string title, std::string message, DialogChoice other, DialogChoice primary) {
  m_dropdown->closeSelectDropdown();
  cancelTabDrag();
  m_otherChoice = std::move(other);
  m_primaryChoice = std::move(primary);
  m_dialogTitle->setText(std::move(title));
  m_dialogMessage->setText(std::move(message));
  m_dialogOther->setText(m_otherChoice.text);
  m_dialogOther->setVisible(static_cast<bool>(m_otherChoice.run));
  m_dialogPrimary->setText(m_primaryChoice.text);
  m_dialogShade->setVisible(true);
  m_dispatcher.setFocus(nullptr);
  m_dispatcher.cycleTabFocusInSubtree(m_dialog, false);
  m_surface.requestLayout();
}

void Editor::dismissDialog() {
  m_dialogShade->setVisible(false);
  m_otherChoice = {};
  m_primaryChoice = {};
  m_afterSave.reset();
  focusEditor();
  m_surface.requestLayout();
  const std::weak_ptr<int> lifetime = m_lifetime;
  DeferredCall::callLater([this, lifetime] {
    if (!lifetime.expired() && running()) {
      drainOpenFiles();
    }
  });
}

void Editor::chooseDialog(const DialogChoice& choice) {
  auto action = choice.run;
  auto continuation = m_afterSave;
  dismissDialog();
  m_afterSave = continuation;
  if (action) {
    action();
  }
}

void Editor::sync() {
  const auto title = tabTitle(tab());
  refreshTab(tab());
  watchTabs();
  if (m_title->text() != title) {
    m_title->setText(title);
    m_surface.setTitle(title + " — Lucarne");
  }
  const bool available = m_sessionReady && !m_working && !m_chooser;
  for (auto* button : {m_open, m_save, m_more, m_readButton}) {
    button->setEnabled(available);
  }
  m_tabAdd->setEnabled(available && m_tabs.size() < maxTabs);
  const bool edit = m_sessionReady && !m_opening && !m_chooser;
  if (edit != m_editor->enabled()) {
    if (!edit) {
      m_dispatcher.setFocus(nullptr);
    }
    m_editor->setEnabled(edit);
    if (edit && m_connection.lastKeyboardSurface() == m_surface.wlSurface()) {
      focusEditor();
    }
  }
}

void Editor::setStatus(std::string text, bool error) {
  m_status->setVisible(!text.empty());
  m_status->setText(std::move(text));
  m_status->setColor(colorSpecFromRole(error ? ColorRole::Error : ColorRole::OnSurfaceVariant));
  m_surface.requestLayout();
}

void Editor::activate(Action action) {
  if (m_dialogShade->visible()) {
    return;
  }
  if (!m_sessionReady || m_working || m_chooser) {
    if (action == Action::Close || action == Action::Quit) {
      if (m_chooser) {
        g_cancellable_cancel(m_chooser);
      } else {
        setStatus("Wait for the file operation to finish.");
      }
    }
    return;
  }
  if (dirty() && action == Action::Close) {
    showDialog("Save changes?", "Save this document before closing its tab?",
               {"Discard", [this, action] { runAction(action); }},
               {"Save", [this, action] {
                 m_afterSave = action;
                 runAction(Action::Save);
               }});
    return;
  }
  runAction(action);
}

std::vector<ContextMenuControlEntry> Editor::mainMenuEntries() {
  return {
    {.id = static_cast<int>(Action::New), .label = "New Tab", .glyph = "file-plus", .shortcut = "Ctrl+T"},
    {.id = static_cast<int>(Action::Rename), .label = "Rename Tab", .glyph = "pencil", .shortcut = "F2"},
    {.id = static_cast<int>(Action::Open), .label = "Open…", .glyph = "folder-open", .shortcut = "Ctrl+O"},
    {.id = static_cast<int>(Action::Save), .label = "Save", .glyph = "device-floppy", .shortcut = "Ctrl+S"},
    {.id = static_cast<int>(Action::SaveAs), .label = "Save As…", .glyph = "file-export", .shortcut = "Ctrl+Shift+S"},
    {.id = static_cast<int>(Action::Reload), .label = "Reload", .glyph = "refresh", .shortcut = "F5"},
    {.label = "", .separator = true},
    {.id = static_cast<int>(Action::Undo), .label = "Undo", .glyph = "arrow-back-up", .shortcut = "Ctrl+Z"},
    {.id = static_cast<int>(Action::Redo), .label = "Redo", .glyph = "arrow-forward-up", .shortcut = "Ctrl+Shift+Z"},
    {.label = "", .separator = true},
    {.id = static_cast<int>(Action::Find), .label = "Find", .glyph = "search", .shortcut = "Ctrl+F"},
    {.id = static_cast<int>(Action::Replace), .label = "Find and Replace", .glyph = "replace", .shortcut = "Ctrl+H"},
    {.id = static_cast<int>(Action::Reading), .label = "Reading View", .glyph = "book", .shortcut = "Ctrl+E"},
    {.id = static_cast<int>(Action::Info), .label = "Document Info", .glyph = "info-circle"},
    {.id = static_cast<int>(Action::Preferences), .label = "Preferences", .glyph = "settings", .shortcut = "Ctrl+,"},
    {.id = static_cast<int>(Action::Recents), .label = "Recent Documents", .glyph = "history", .shortcut = "Ctrl+Shift+O"},
    {.label = "", .separator = true},
    {.id = static_cast<int>(Action::Close), .label = "Close Tab", .glyph = "x", .shortcut = "Ctrl+W"},
    {.id = static_cast<int>(Action::Quit), .label = "Quit", .glyph = "logout", .shortcut = "Ctrl+Q"},
  };
}

bool Editor::openEditMenu(float x, float y) {
  if (!inside(m_editorLayer, x, y)) {
    return false;
  }
  EditTarget target = EditTarget::Editor;
  if (reading()) {
    target = m_table->visible() ? EditTarget::Table
           : m_inline && m_inline->input && inside(m_inline->input, x, y) ? EditTarget::Inline
                                                                          : EditTarget::Reader;
  } else if (!m_editor->enabled() || !m_editor->visible()) {
    return false;
  }
  std::vector<ContextMenuControlEntry> entries;
  if (target == EditTarget::Editor || target == EditTarget::Inline) {
    const Input* input = target == EditTarget::Inline ? m_inline->input : m_editor;
    const bool selection = input->anchorOffset() != input->cursorOffset();
    entries = {
        {.id = EditCut, .label = "Cut", .enabled = selection, .glyph = "cut", .shortcut = "Ctrl+X"},
        {.id = EditCopy, .label = "Copy", .enabled = selection, .glyph = "copy", .shortcut = "Ctrl+C"},
        {.id = EditPaste, .label = "Paste", .glyph = "clipboard", .shortcut = "Ctrl+V"},
        {.id = EditSelectAll, .label = "Select All", .glyph = "select-all", .shortcut = "Ctrl+A"},
    };
    if (target == EditTarget::Editor) {
      entries.push_back({.label = "", .separator = true});
      entries.push_back({.id = EditUndo, .label = "Undo", .glyph = "arrow-back-up", .shortcut = "Ctrl+Z"});
      entries.push_back({.id = EditRedo, .label = "Redo", .glyph = "arrow-forward-up", .shortcut = "Ctrl+Shift+Z"});
    }
  } else if (target == EditTarget::Reader) {
    entries = {
        {.id = EditCopy, .label = "Copy", .enabled = !m_selection.empty(), .glyph = "copy", .shortcut = "Ctrl+C"},
        {.id = EditSelectAll, .label = "Select All", .glyph = "select-all", .shortcut = "Ctrl+A"},
    };
  } else {
    entries = {{.id = EditCopy, .label = "Copy Row", .glyph = "copy", .shortcut = "Ctrl+C"}};
  }
  m_dropdown->closeSelectDropdown();
  m_menu->setEntries(std::move(entries));
  m_menuTarget = target;
  m_menuX = x;
  m_menuY = y;
  setMenu(true);
  return true;
}

void Editor::runEdit(EditTarget target, int id) {
  if (target == EditTarget::Reader || target == EditTarget::Table) {
    // The same keys as typed: the reading view and the table copy and select on their own.
    const auto sym = id == EditSelectAll ? XKB_KEY_a : XKB_KEY_c;
    if (target == EditTarget::Table) {
      m_table->key(sym, KeyMod::Ctrl);
    } else {
      readerKey(sym, KeyMod::Ctrl);
    }
    m_surface.requestLayout();
    return;
  }
  if (id == EditUndo || id == EditRedo) {
    activate(id == EditUndo ? Action::Undo : Action::Redo);
    return;
  }
  Input* input = target == EditTarget::Inline ? (m_inline ? m_inline->input : nullptr) : m_editor;
  if (!input) {
    return;
  }
  m_dispatcher.setFocus(input->inputArea());
  if (id == EditSelectAll) {
    input->selectAll();
    m_surface.requestLayout();
    return;
  }
  const auto sym = id == EditCut ? XKB_KEY_x : id == EditCopy ? XKB_KEY_c : XKB_KEY_v;
  m_dispatcher.keyEvent(sym, 0, KeyMod::Ctrl, true);
  m_dispatcher.keyEvent(sym, 0, KeyMod::Ctrl, false);
}

void Editor::runAction(Action action) {
  switch (action) {
  case Action::New:
    if (m_tabs.size() < maxTabs) {
      addTab();
    } else {
      setStatus("Close a tab before opening another.", true);
    }
    break;
  case Action::Open: chooseFile(false); break;
  case Action::Save:
    focusEditor();
    if (tab().state.document.path.empty()) {
      chooseFile(true);
    } else {
      saveFile(tab().state.document.path);
    }
    break;
  case Action::SaveAs: chooseFile(true); break;
  case Action::Undo:
    if (reading()) {
      setReading(false);
    }
    focusEditor();
    m_dispatcher.keyEvent(XKB_KEY_z, 'z', KeyMod::Ctrl, true);
    break;
  case Action::Redo:
    if (reading()) {
      setReading(false);
    }
    focusEditor();
    m_dispatcher.keyEvent(XKB_KEY_Z, 'Z', KeyMod::Ctrl | KeyMod::Shift, true);
    break;
  case Action::Close: removeTab(m_selected); break;
  case Action::Quit: quit(); break;
  case Action::Info: setPanel(m_panel == Panel::Info ? Panel::None : Panel::Info); break;
  case Action::Preferences: setPanel(m_panel == Panel::Preferences ? Panel::None : Panel::Preferences); break;
  case Action::Recents: setPanel(m_panel == Panel::Recents ? Panel::None : Panel::Recents); break;
  case Action::Find: setSearch(true); break;
  case Action::Replace: setSearch(true, true); break;
  case Action::Rename: beginRename(&tab()); break;
  case Action::Reading: setReading(!reading()); break;
  case Action::Reload: reloadTab(&tab()); break;
  }
}

} // namespace lucarne
