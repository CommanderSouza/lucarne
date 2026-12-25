#pragma once

#include "reader_selection.h"
#include "session.h"
#include "syntax.h"
#include "table.h"
#include "core/timer_manager.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "ui/palette.h"
#include "ui/signal.h"
#include "wayland/toplevel_surface.h"

#include <gio/gio.h>
#include <deque>
#include <memory>

class Box;
class Button;
class ContextMenuControl;
struct ContextMenuControlEntry;
class Flex;
class Input;
class InputArea;
class Label;
class Node;
class ScrollView;
class Select;
class SelectDropdownPopup;
class Stepper;
class TextInputService;
class Toggle;
struct KeyboardEvent;
struct PointerEvent;
struct _XdpPortal;

namespace lucarne {

class TableView;

namespace md {
struct Block;
struct Run;
} // namespace md

class Editor {
public:
  Editor(WaylandConnection& connection, RenderContext& renderer, TextInputService& textInput,
         std::vector<std::filesystem::path> initialFiles);
  ~Editor();
  bool running() const { return m_surface.isRunning(); }
  void openPaths(std::vector<std::filesystem::path> paths);

private:
  // Style::controlHeightSm + 2 * Style::spaceSm; shared by the header and the tab strip in it.
  static constexpr float headerHeight = 48.0F;
  enum class Action { New, Open, Save, SaveAs, Undo, Redo, Close, Quit, Info, Preferences, Recents, Find, Replace, Rename, Reading, Reload };
  enum class Panel { None, Info, Preferences, Recents };
  struct Tab {
    TabState state;
    Box* labelBox = nullptr;
    Label* label = nullptr;
    Button* close = nullptr;
    InputArea* select = nullptr;
    Input* input = nullptr;
    // Place in the tab strip, set by layoutTabs: tabs are as wide as their title.
    float stripX = 0.0F;
    float stripWidth = 0.0F;
    // Watches the file on disk; replaced when the tab's file changes.
    std::unique_ptr<GFileMonitor, void (*)(GFileMonitor*)> monitor{nullptr, +[](GFileMonitor* monitor) {
      g_file_monitor_cancel(monitor); // a cancelled monitor emits nothing more
      g_object_unref(monitor);
    }};
    std::filesystem::path watched;
    // The disk revision already reloaded, offered or refused, so it is not offered again.
    std::optional<FileVersion> seen;
    SyntaxColors colors;
  };
  struct DialogChoice {
    std::string text;
    std::function<void()> run;
  };
  struct TabDrag {
    Tab* source;
    float startX;
    float startY;
    float gripX;
    float x;
    float y;
    bool moving = false;
  };

  void buildScene();
  void buildTabs();
  void layoutTabs(float x, float width, float top);
  void updateTabDrag(float x, float y);
  void finishTabDrag(float x, float y, bool insideTab);
  void cancelTabDrag();
  std::size_t tabDropSlot(float x) const;
  int tabDragScrollDirection() const;
  void buildTools();
  float layoutSearch(float width, float top);
  void layout();
  void pointer(const PointerEvent& event);
  void key(const KeyboardEvent& event);
  void focusEditor();
  void setMenu(bool open);
  // The right-click menu: what it acts on, opened where the pointer is.
  enum class EditTarget { None, Editor, Inline, Reader, Table };
  static std::vector<ContextMenuControlEntry> mainMenuEntries();
  bool openEditMenu(float x, float y);
  void runEdit(EditTarget target, int id);
  void showDialog(std::string title, std::string message, DialogChoice other, DialogChoice primary);
  void dismissDialog();
  void chooseDialog(const DialogChoice& choice);
  void sync();
  void setStatus(std::string text, bool error = false);
  void activate(Action action);
  void runAction(Action action);
  void addTab(TabState state = {});
  void selectTab(std::size_t index);
  void stepTab(int delta);
  void closeTab(Tab* tab);
  void removeTab(std::size_t index);
  void setDocument(Document document);
  void configureTab(Tab& tab);
  void refreshTab(Tab& tab);
  void restoreSession();
  void queueSession();
  void persistSession(bool keepTabs = true);
  void quit(bool keepTabs = true);
  void remember(const std::filesystem::path& path);
  void drainOpenFiles();
  void openNow(std::filesystem::path path);
  void setPanel(Panel panel);
  void updatePanel();
  void refreshRecents();
  void setSearch(bool show, bool replace = false);
  // Searches again; `select` also goes to the nearest match, otherwise the view stays put.
  void updateSearch(bool select = true);
  void findNext(int delta);
  void showMatchCount();
  void replaceMatches(bool all);
  bool indentKey(Tab& tab, std::uint32_t sym, std::uint32_t modifiers);
  void chooseFile(bool saveAs);
  void openFile(std::filesystem::path path);
  // `recreate` saves to a path whose file was deleted on disk, as a new file.
  void saveFile(std::filesystem::path path, std::optional<FileVersion> approved = {}, bool recreate = false);
  template<class Work, class Done> void startJob(Work work, Done done);
  Tab& tab() { return *m_tabs[m_selected]; }
  const Tab& tab() const { return *m_tabs[m_selected]; }
  bool dirty() const { return tab().state.dirty(); }
  std::string tabTitle(const Tab& tab) const;
  static std::string displayName(const TabState& state);
  std::size_t freeUntitled(const Tab* except) const;
  void beginRename(Tab* tab);
  void finishRename(bool keep);
  void layoutRename();
  // Reading view (editor_reader.cpp).
  void buildReader();
  bool markdown(const Tab& tab) const;
  // .tsv and .csv files read as a table (automatic language only).
  std::optional<table::Format> tableFormat(const Tab& tab) const;
  bool reading() const;
  void setReading(bool on);
  void showView();
  void rebuildReader(bool keepScroll = true);
  void addRuns(Flex& parent, const std::vector<md::Run>& runs, float fontSize, bool bold, ColorRole color);
  void addBlock(Flex& parent, const md::Block& block);
  void openLink(const std::string& target);
  void toggleTask(int line);
  bool readerKey(std::uint32_t sym, std::uint32_t modifiers);
  // The reading view edited in place, like Obsidian's Live Preview a block at a time: a click on a
  // block turns it into its Markdown, typed straight into the document (with the editor's undo).
  void readerClicked(float sceneY);
  void editBlock(std::size_t index);
  void editNewBlock(); // a new paragraph at the end of the document
  void insertInlineEditor(Flex& parent, Node* replaced, const std::string& source, std::size_t caret);
  void inlineChanged(const std::string& text);
  // Shows the block rendered again; returns how many lines the edit added (or took away).
  std::ptrdiff_t finishInlineEdit();
  // Closes the editor without a rebuild, when the view goes away or is rebuilt.
  void dropInlineEdit();
  void fitInlineEdit();
  // Changes made by other programs (editor_files.cpp).
  void watchTabs();
  void scheduleDiskCheck();
  void checkDisk();
  void reloadTab(Tab* tab, bool confirmed = false);
  void applyReload(Tab& tab, Document document);

  WaylandConnection& m_connection;
  ToplevelSurface m_surface;
  AnimationManager m_animations;
  std::unique_ptr<SelectDropdownPopup> m_dropdown;
  std::unique_ptr<Box> m_root;
  InputDispatcher m_dispatcher;
  Signal<>::ScopedConnection m_paletteChanged;
  Box* m_header = nullptr;
  Box* m_tabHeader = nullptr;
  Box* m_tabClip = nullptr;
  Box* m_tabDropMarker = nullptr;
  Flex* m_tabGhost = nullptr;
  Label* m_tabGhostLabel = nullptr;
  Button* m_tabBack = nullptr;
  Button* m_tabForward = nullptr;
  Button* m_tabAdd = nullptr;
  Node* m_editorLayer = nullptr;
  Flex* m_headerLeft = nullptr;
  Flex* m_headerRight = nullptr;
  Input* m_editor = nullptr;
  void layoutEditorExtras(Renderer& renderer, float x, float y, float width, float height);
  void buildEditorExtras();
  Label* m_title = nullptr;
  Label* m_status = nullptr;
  Label* m_position = nullptr;
  Button* m_open = nullptr;
  Button* m_save = nullptr;
  Button* m_more = nullptr;
  Button* m_readButton = nullptr;
  ScrollView* m_reader = nullptr;
  TableView* m_table = nullptr;
  ReaderSelection m_selection;
  bool m_readerDragging = false;
  // Reading view blocks and the source lines [first, last) each one shows.
  struct ReaderBlock {
    Node* node = nullptr;
    std::size_t first = 0;
    std::size_t last = 0;
  };
  std::vector<ReaderBlock> m_readerBlocks;
  // The block being edited in place: its bytes [start, end) in the document.
  struct InlineEdit {
    Input* input = nullptr;
    const void* tab = nullptr;
    std::size_t first = 0; // its first line
    std::size_t lines = 0; // its line count before the edit
    std::size_t start = 0;
    std::size_t end = 0;
    bool fresh = false;    // a new paragraph at the end, not yet separated from the one before
  };
  std::optional<InlineEdit> m_inline;
  bool m_inlineApplying = false; // the document changes from the block editor: no rebuild
  Timer m_diskTimer;
  bool m_diskPending = false;
  Box* m_menuFrame = nullptr;
  InputArea* m_menuDismiss = nullptr;
  ContextMenuControl* m_menu = nullptr;
  EditTarget m_menuTarget = EditTarget::None; // None: the main menu
  float m_menuX = 0.0F;
  float m_menuY = 0.0F;
  Box* m_dialogShade = nullptr;
  Flex* m_dialog = nullptr;
  Label* m_dialogTitle = nullptr;
  Label* m_dialogMessage = nullptr;
  Button* m_dialogOther = nullptr;
  Button* m_dialogPrimary = nullptr;
  DialogChoice m_otherChoice;
  DialogChoice m_primaryChoice;

  std::vector<std::unique_ptr<Tab>> m_tabs;
  std::size_t m_selected = 0;
  std::size_t m_tabOffset = 0;
  std::size_t m_visibleTabs = 0;
  std::optional<TabDrag> m_tabDrag;
  Timer m_tabDragScroll;
  std::vector<std::filesystem::path> m_recent;
  Input* m_rename = nullptr;
  Tab* m_renaming = nullptr;
  Tab* m_lastTabClick = nullptr;
  std::uint32_t m_lastTabClickTime = 0;
  ViewOptions m_view;
  std::shared_ptr<SessionStore> m_session = std::make_shared<SessionStore>();
  Timer m_sessionTimer;
  bool m_sessionReady = false;
  std::deque<std::filesystem::path> m_openQueue;

  Panel m_panel = Panel::None;
  Box* m_sidebar = nullptr;
  ScrollView* m_info = nullptr;
  ScrollView* m_preferences = nullptr;
  ScrollView* m_recents = nullptr;
  Label* m_fileInfo = nullptr;
  Label* m_statistics = nullptr;
  Select* m_language = nullptr;
  Language m_detectedLanguage = Language::Plain;
  Select* m_endings = nullptr;
  Select* m_encoding = nullptr;
  Toggle* m_autoIndent = nullptr;
  Select* m_indentCharacter = nullptr;
  Stepper* m_tabWidth = nullptr;
  Stepper* m_indentWidth = nullptr;
  Select* m_font = nullptr;
  std::vector<std::string> m_fontFamilies;
  Stepper* m_fontSize = nullptr;
  Toggle* m_wrap = nullptr;
  Toggle* m_showMargin = nullptr;
  Toggle* m_scrollbarToggle = nullptr;
  Toggle* m_lineNumbersToggle = nullptr;
  Toggle* m_highlightToggle = nullptr;
  // Drawn over the editor: line numbers, the current line band and a scrollbar.
  Node* m_gutter = nullptr;
  std::vector<Label*> m_gutterLabels;
  std::vector<std::size_t> m_lineStarts;
  bool m_lineStartsDirty = true;
  Box* m_lineBand = nullptr;
  Box* m_scrollTrack = nullptr;
  Box* m_scrollThumb = nullptr;
  InputArea* m_scrollArea = nullptr;
  bool m_scrollDragging = false;
  float m_scrollGrabY = 0.0F;
  float m_scrollGrabOffset = 0.0F;
  float m_thumbTravel = 1.0F;
  float m_scrollRange = 0.0F;
  Stepper* m_marginColumn = nullptr;
  Input* m_recentFilter = nullptr;
  Flex* m_recentList = nullptr;
  std::optional<std::filesystem::path> m_firstRecent;

  Box* m_searchBar = nullptr;
  Flex* m_searchRow = nullptr;
  Flex* m_replaceRow = nullptr;
  Input* m_query = nullptr;
  Input* m_replacement = nullptr;
  Label* m_matchCount = nullptr;
  Button* m_caseButton = nullptr;
  Button* m_replaceOne = nullptr;
  Button* m_replaceAll = nullptr;
  bool m_matchCase = false;
  bool m_replacing = false;
  std::vector<std::pair<std::size_t, std::size_t>> m_matches; // in the text, while editing
  std::vector<std::size_t> m_matchRows; // table view: the rows that hold a match
  std::size_t m_matchTotal = 0;
  std::optional<std::size_t> m_match; // the current one
  float m_matchFrom = 0.0F; // reading view: where the last match was, in the scene
  bool m_searchPending = false; // the reading view was rebuilt: search it once it is laid out
  bool m_searchSelect = false;  // and go to the nearest match

  std::optional<Action> m_afterSave;
  bool m_working = false;
  bool m_opening = false;
  _XdpPortal* m_portal = nullptr;
  GCancellable* m_chooser = nullptr;
  std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
};

} // namespace lucarne
