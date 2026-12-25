#include "editor.h"

#include "manual_layout.h"

#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "table_view.h"
#include "text_tools.h"
#include "ui/builders.h"
#include "ui/controls/input.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select_dropdown_popup.h"

#include <algorithm>
#include <array>
#include <fontconfig/fontconfig.h>
#include <format>
#include <utility>

namespace lucarne {
namespace {
// Selects [start, end) and scrolls to it: selectRange alone leaves the view where it is, a step of
// the caret brings it into view.
void showRange(Input& input, std::size_t start, std::size_t end) {
  auto last = end;
  while (last > start && (static_cast<unsigned char>(input.value()[--last]) & 0xC0U) == 0x80U) {
  }
  input.selectRange(start, last);
  input.moveCaretRight(true);
}

constexpr float choiceWidth = 144.0F;
constexpr std::array endings{"\n", "\r\n", "\r"};

auto button(std::string text, std::string glyph, std::function<void()> click, Button** out = nullptr) {
  return ui::button({.out = out, .text = std::move(text),
                     .glyph = glyph.empty() ? std::nullopt : std::optional(std::move(glyph)),
                     .glyphSize = Style::baseGlyphSize, .controlHeight = Style::controlHeightSm,
                     .variant = ButtonVariant::Ghost, .minWidth = Style::controlHeightSm, .onClick = std::move(click)});
}

auto label(std::string text, Label** out = nullptr) {
  return ui::label({.out = out, .text = std::move(text), .fontSize = Style::fontSizeCaption,
                    .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .maxLines = 0});
}

auto field(Input** out, std::string_view placeholder) {
  auto input = std::make_unique<Input>();
  *out = input.get();
  input->setPlaceholder(placeholder);
  input->setControlHeight(Style::controlHeightSm);
  input->setFlexGrow(1);
  return input;
}

auto heading(std::string text, std::function<void()> close) {
  return ui::row({.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween, .gap = Style::spaceXs},
      ui::label({.text = std::move(text), .fontSize = Style::fontSizeBody, .fontWeight = FontWeight::SemiBold}),
      button("", "x", std::move(close)));
}

auto card() {
  return ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs, .padding = Style::spaceSm,
                     .fill = colorSpecFromRole(ColorRole::SurfaceContainer), .styleRadius = Style::radiusLg});
}

auto settingsCard(std::string title) {
  return ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs,
      .configure = [](Flex& card) {
        card.setCardStyle(1.0F, 1.0F, true);
        card.setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow));
      }},
      ui::label({.text = std::move(title), .fontSize = Style::fontSizeTitle, .fontWeight = FontWeight::Bold,
                 .color = colorSpecFromRole(ColorRole::OnSurface)}));
}

auto settingsRow(std::string title, std::unique_ptr<Node> control) {
  return ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm, .paddingV = 2.0F,
                  .minHeight = Style::controlHeight},
      ui::label({.text = std::move(title), .fontSize = Style::fontSizeCaption, .fontWeight = FontWeight::SemiBold,
                 .maxLines = 2, .flexGrow = 1.0F}),
      std::move(control));
}

auto choice(Select** out, std::vector<std::string> options,
            std::function<void(std::size_t, std::string_view)> changed) {
  return ui::select({.out = out, .options = std::move(options), .fontSize = Style::fontSizeCaption,
                     .controlHeight = Style::controlHeightSm, .horizontalPadding = Style::spaceSm,
                     .width = choiceWidth, .onSelectionChanged = std::move(changed)});
}

auto number(Stepper** out, int minimum, int maximum, std::function<void(int)> changed) {
  return ui::stepper({.out = out, .minValue = minimum, .maxValue = maximum, .scale = 0.85F,
                      .onValueCommitted = std::move(changed), .configure = [](Stepper& stepper) {
    stepper.setMinWidth(choiceWidth);
    stepper.setMaxWidth(choiceWidth);
  }});
}

std::vector<std::string> languageOptions(Language detected) {
  std::vector<std::string> options{std::format("Auto ({})", languageName(detected))};
  for (int option = static_cast<int>(Language::Plain); option <= static_cast<int>(Language::Cpp); ++option) {
    options.emplace_back(languageName(static_cast<Language>(option)));
  }
  return options;
}

std::vector<std::string> installedFontFamilies(const std::string& current) {
  std::vector<std::string> families{"Monospace"};
  const std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> pattern(FcPatternCreate(), FcPatternDestroy);
  const std::unique_ptr<FcObjectSet, decltype(&FcObjectSetDestroy)> fields(
      FcObjectSetBuild(FC_FAMILY, nullptr), FcObjectSetDestroy);
  if (pattern && fields) {
    const std::unique_ptr<FcFontSet, decltype(&FcFontSetDestroy)> fonts(
        FcFontList(nullptr, pattern.get(), fields.get()), FcFontSetDestroy);
    for (int i = 0; fonts && i < fonts->nfont; ++i) {
      FcChar8* family = nullptr;
      if (FcPatternGetString(fonts->fonts[i], FC_FAMILY, 0, &family) == FcResultMatch) {
        const auto* name = reinterpret_cast<const char*>(family);
        if (g_utf8_validate(name, -1, nullptr) && g_ascii_strcasecmp(name, "monospace") != 0) {
          families.emplace_back(name);
        }
      }
    }
  }
  if (!current.empty() && g_ascii_strcasecmp(current.c_str(), "monospace") != 0) {
    families.push_back(current);
  }
  std::sort(families.begin() + 1, families.end(), [](const std::string& a, const std::string& b) {
    const int order = g_utf8_collate(a.c_str(), b.c_str());
    return order == 0 ? a < b : order < 0;
  });
  families.erase(std::unique(families.begin() + 1, families.end()), families.end());
  return families;
}

std::string filenameDisplay(const std::filesystem::path& path) {
  const std::unique_ptr<char, decltype(&g_free)> value(g_filename_display_name(path.c_str()), g_free);
  return value.get();
}

std::string fold(std::string_view text) {
  const std::unique_ptr<char, decltype(&g_free)> value(g_utf8_casefold(text.data(), text.size()), g_free);
  return value.get();
}
} // namespace

void Editor::buildTools() {
  const auto close = [this] { setPanel(Panel::None); };
  auto sidebar = std::make_unique<ManualBox>();
  m_sidebar = sidebar.get();
  sidebar->setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow));
  sidebar->setVisible(false);
  const auto makePanel = [&](ScrollView** out, std::string title) -> Flex& {
    auto scroll = std::make_unique<ScrollView>();
    *out = scroll.get();
    scroll->setVisible(false);
    scroll->setViewportPaddingH(Style::spaceMd);
    scroll->setViewportPaddingV(Style::spaceSm);
    auto& content = *scroll->content();
    content.setAlign(FlexAlign::Stretch);
    content.setGap(Style::spaceMd);
    content.addChild(heading(std::move(title), close));
    sidebar->addChild(std::move(scroll));
    return content;
  };

  auto& info = makePanel(&m_info, "Document");
  auto details = settingsCard("File Format");
  details->addChild(label("", &m_fileInfo));
  details->addChild(settingsRow("Document type", choice(&m_language, languageOptions(m_detectedLanguage),
      [this](std::size_t index, std::string_view) {
    tab().state.options.language = static_cast<Language>(index);
    m_editor->refreshHighlight();
    showView(); // the reading view is offered for Markdown only
    queueSession();
  })));
  details->addChild(settingsRow("Encoding", choice(&m_encoding, {"UTF-8", "UTF-8 with BOM"},
      [this](std::size_t index, std::string_view) {
    tab().state.document.bom = index == 1;
    sync();
    queueSession();
  })));
  details->addChild(settingsRow("Line endings", choice(&m_endings, {"Unix (LF)", "Windows (CRLF)", "Classic Mac (CR)"},
      [this](std::size_t index, std::string_view) {
    auto& doc = tab().state.document;
    doc.lineEnding = endings[index];
    m_editor->setLineEnding(doc.lineEnding);
    const auto converted = changeEndings(doc.text, doc.lineEnding);
    if (converted != doc.text) {
      m_editor->replaceRange(0, doc.text.size(), converted);
    }
    queueSession();
  })));
  info.addChild(std::move(details));

  auto indent = settingsCard("Indentation");
  indent->addChild(settingsRow("Auto indentation", ui::toggle({.out = &m_autoIndent, .onChange = [this](bool checked) {
    tab().state.options.autoIndent = checked;
    queueSession();
  }})));
  indent->addChild(settingsRow("Indent using", choice(&m_indentCharacter, {"Spaces", "Tabs"},
      [this](std::size_t index, std::string_view) {
    tab().state.options.spaces = index == 0;
    queueSession();
  })));
  indent->addChild(settingsRow("Spaces per tab", number(&m_tabWidth, 1, 16, [this](int value) {
    tab().state.options.tabWidth = value;
    configureTab(tab());
    queueSession();
    m_surface.requestLayout();
  })));
  indent->addChild(settingsRow("Spaces per indent", number(&m_indentWidth, 1, 16, [this](int value) {
    tab().state.options.indentWidth = value;
    queueSession();
  })));
  info.addChild(std::move(indent));
  auto statistics = settingsCard("Statistics");
  statistics->addChild(label("", &m_statistics));
  info.addChild(std::move(statistics));

  auto& settings = makePanel(&m_preferences, "Preferences");
  const auto viewChanged = [this] {
    for (auto& tab : m_tabs) {
      configureTab(*tab);
    }
    if (reading()) {
      rebuildReader();
    }
    queueSession();
    m_surface.requestLayout();
  };
  auto font = settingsCard("Typography");
  font->addChild(settingsRow("Editor font", choice(&m_font, {},
      [this, viewChanged](std::size_t index, std::string_view family) {
    m_view.font = index == 0 ? "monospace" : std::string(family);
    viewChanged();
  })));
  font->addChild(settingsRow("Font size", number(&m_fontSize, 9, 36, [this, viewChanged](int value) {
    m_view.fontSize = value;
    viewChanged();
  })));
  settings.addChild(std::move(font));
  auto layout = settingsCard("Layout");
  layout->addChild(settingsRow("Wrap lines", ui::toggle({.out = &m_wrap, .onChange = [this, viewChanged](bool checked) {
    m_view.wrap = checked;
    viewChanged();
  }})));
  layout->addChild(settingsRow("Show right margin", ui::toggle({.out = &m_showMargin, .onChange = [this, viewChanged](bool checked) {
    m_view.showMargin = checked;
    viewChanged();
  }})));
  layout->addChild(settingsRow("Margin column", number(&m_marginColumn, 20, 240, [this, viewChanged](int value) {
    m_view.marginColumn = value;
    viewChanged();
  })));
  layout->addChild(settingsRow("Show scrollbar", ui::toggle({.out = &m_scrollbarToggle,
                                                            .onChange = [this, viewChanged](bool checked) {
    m_view.scrollbar = checked;
    viewChanged();
  }})));
  layout->addChild(settingsRow("Line numbers", ui::toggle({.out = &m_lineNumbersToggle,
                                                          .onChange = [this, viewChanged](bool checked) {
    m_view.lineNumbers = checked;
    viewChanged();
  }})));
  layout->addChild(settingsRow("Highlight current line", ui::toggle({.out = &m_highlightToggle,
                                                                    .onChange = [this, viewChanged](bool checked) {
    m_view.highlightLine = checked;
    viewChanged();
  }})));
  settings.addChild(std::move(layout));
  settings.addChild(label("Colors follow your Noctalia palette."));

  auto& recents = makePanel(&m_recents, "Recent Documents");
  recents.addChild(field(&m_recentFilter, "Search by name or folder…"));
  m_recentFilter->setOnChange([this](const std::string&) { refreshRecents(); });
  m_recentFilter->setOnSubmit([this](const std::string&) {
    if (m_firstRecent) {
      auto path = *m_firstRecent;
      setPanel(Panel::None);
      openFile(std::move(path));
    }
  });
  recents.addChild(ui::column({.out = &m_recentList, .align = FlexAlign::Stretch, .gap = Style::spaceXs}));
  recents.addChild(button("Browse files…", "folder-open", [this] { setPanel(Panel::None); activate(Action::Open); }));
  m_root->addChild(std::move(sidebar));

  auto search = ui::box({.out = &m_searchBar, .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh), .visible = false});
  search->addChild(ui::row({.out = &m_searchRow, .align = FlexAlign::Center, .gap = Style::spaceXs},
      field(&m_query, "Find in document…"),
      label("", &m_matchCount),
      button("Aa", "", [this] { m_matchCase = !m_matchCase; updateSearch(); }, &m_caseButton),
      button("", "chevron-up", [this] { findNext(-1); }),
      button("", "chevron-down", [this] { findNext(1); }),
      button("", "replace", [this] { setSearch(true, !m_replacing); }),
      button("", "x", [this] { setSearch(false); })));
  search->addChild(ui::row({.out = &m_replaceRow, .align = FlexAlign::Center, .gap = Style::spaceXs, .visible = false},
      field(&m_replacement, "Replace with…"),
      button("Replace", "", [this] { replaceMatches(false); }, &m_replaceOne),
      button("Replace All", "", [this] { replaceMatches(true); }, &m_replaceAll)));
  m_query->setOnChange([this](const std::string&) { updateSearch(); });
  m_query->setOnSubmit([this](const std::string&) { findNext(1); });
  m_replacement->setOnSubmit([this](const std::string&) { replaceMatches(false); });
  m_root->addChild(std::move(search));
}

void Editor::setPanel(Panel panel) {
  m_dropdown->closeSelectDropdown();
  m_panel = panel;
  m_sidebar->setVisible(panel != Panel::None);
  m_info->setVisible(panel == Panel::Info);
  m_preferences->setVisible(panel == Panel::Preferences);
  m_recents->setVisible(panel == Panel::Recents);
  if (panel == Panel::Preferences && m_fontFamilies.empty()) {
    m_fontFamilies = installedFontFamilies(m_view.font);
    m_font->setOptions(m_fontFamilies);
  }
  if (panel == Panel::Recents) {
    refreshRecents();
    m_dispatcher.setFocus(m_recentFilter->inputArea());
    m_recentFilter->selectAll();
  } else {
    focusEditor();
  }
  updatePanel();
  m_surface.requestLayout();
}

void Editor::updatePanel() {
  auto& state = tab().state;
  const auto& opts = state.options;
  const auto& doc = state.document;
  if (m_panel == Panel::Info) {
    const auto detected = languageFor(doc.path, doc.text);
    if (detected != m_detectedLanguage) {
      m_detectedLanguage = detected;
      m_language->setOptions(languageOptions(detected));
    }
    m_language->setSelectedIndexSilently(static_cast<std::size_t>(opts.language));
    m_encoding->setSelectedIndexSilently(doc.bom ? 1 : 0);
    const auto ending = std::ranges::find(endings, std::string_view(doc.lineEnding));
    m_endings->setSelectedIndexSilently(ending == endings.end() ? 0 : ending - endings.begin());
    m_fileInfo->setText(doc.path.empty() ? displayName(state) + "\nDraft" : filenameDisplay(doc.path));
    m_autoIndent->setCheckedImmediate(opts.autoIndent);
    m_indentCharacter->setSelectedIndexSilently(opts.spaces ? 0 : 1);
    if (m_tabWidth->value() != opts.tabWidth) {
      m_tabWidth->setValue(opts.tabWidth);
    }
    if (m_indentWidth->value() != opts.indentWidth) {
      m_indentWidth->setValue(opts.indentWidth);
    }
    const auto [lines, _] = lineColumn(doc.text, doc.text.size(), opts.tabWidth);
    std::size_t chars = 0, nonSpace = 0, words = 0;
    bool inWord = false;
    for (const char* ch = doc.text.data(); ch < doc.text.data() + doc.text.size(); ch = g_utf8_next_char(ch)) {
      const bool space = g_unichar_isspace(g_utf8_get_char(ch));
      ++chars;
      nonSpace += !space;
      words += !space && !inWord;
      inWord = !space;
    }
    m_statistics->setText(std::format("Lines  {}\nWords  {}\nCharacters without spaces  {}\nCharacters  {}",
        doc.text.empty() ? 0 : lines, words, nonSpace, chars));
  } else if (m_panel == Panel::Preferences) {
    const auto family = std::ranges::find(m_fontFamilies, m_view.font);
    m_font->setSelectedIndexSilently(family == m_fontFamilies.end() ? 0 : family - m_fontFamilies.begin());
    if (m_fontSize->value() != m_view.fontSize) {
      m_fontSize->setValue(m_view.fontSize);
    }
    m_wrap->setCheckedImmediate(m_view.wrap);
    m_showMargin->setCheckedImmediate(m_view.showMargin);
    m_scrollbarToggle->setCheckedImmediate(m_view.scrollbar);
    m_lineNumbersToggle->setCheckedImmediate(m_view.lineNumbers);
    m_highlightToggle->setCheckedImmediate(m_view.highlightLine);
    if (m_marginColumn->value() != m_view.marginColumn) {
      m_marginColumn->setValue(m_view.marginColumn);
    }
  }
}

void Editor::refreshRecents() {
  while (!m_recentList->children().empty()) {
    m_recentList->removeChild(m_recentList->children().back().get());
  }
  m_firstRecent.reset();
  const auto query = fold(m_recentFilter->value());
  for (const auto& path : m_recent) {
    const auto display = filenameDisplay(path);
    if (!query.empty() && fold(display).find(query) == std::string::npos) {
      continue;
    }
    if (!m_firstRecent) {
      m_firstRecent = path;
    }
    auto recent = card();
    recent->addChild(ui::row({.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween, .gap = Style::spaceXs},
        button(filenameDisplay(path.filename()), "file-text", [this, path] {
          setPanel(Panel::None);
          openFile(path);
        }),
        button("", "x", [this, path] {
          const std::weak_ptr<int> lifetime = m_lifetime;
          DeferredCall::callLater([this, path, lifetime] {
            if (!lifetime.expired()) {
              std::erase(m_recent, path);
              refreshRecents();
              queueSession();
            }
          });
        })));
    recent->addChild(label(filenameDisplay(path.parent_path())));
    m_recentList->addChild(std::move(recent));
  }
  if (!m_firstRecent) {
    m_recentList->addChild(label(query.empty() ? "No recent documents" : "No matching documents"));
  }
  m_recents->requestScrollToOffset(0);
  m_surface.requestLayout();
}

float Editor::layoutSearch(float width, float top) {
  if (!m_searchBar->visible()) {
    return top;
  }
  auto& renderer = m_surface.renderTarget().renderer();
  constexpr float rowHeight = Style::controlHeightSm;
  constexpr float gap = Style::spaceSm;
  const float height = (m_replacing ? 2 : 1) * (rowHeight + gap) + gap;
  m_searchBar->arrange(renderer, {0, top, width, height});
  m_searchRow->arrange(renderer, {gap, gap, width - 2 * gap, rowHeight});
  if (m_replacing) {
    m_replaceRow->arrange(renderer, {gap, rowHeight + 2 * gap, width - 2 * gap, rowHeight});
  }
  return top + height;
}

void Editor::setSearch(bool show, bool replace) {
  if (show && replace && reading()) {
    setReading(false); // the reading view shows rendered text, which has nothing to replace
  }
  m_replacing = show && replace;
  m_searchBar->setVisible(show);
  m_replaceRow->setVisible(m_replacing);
  if (show) {
    // Selected words are what to look for.
    std::string selection;
    if (m_reader->visible()) {
      selection = m_selection.text(m_surface.renderTarget().renderer());
    } else if (!reading() && !m_editor->composing()) {
      const auto start = std::min(m_editor->cursorOffset(), m_editor->anchorOffset());
      const auto length = std::max(m_editor->cursorOffset(), m_editor->anchorOffset()) - start;
      selection = tab().state.document.text.substr(start, length);
    }
    if (!selection.empty() && selection.size() <= 160 && selection.find_first_of("\r\n") == std::string::npos) {
      m_query->setValue(selection);
    }
    m_dispatcher.setFocus(m_query->inputArea());
    m_query->selectAll();
    updateSearch();
  } else {
    m_selection.clearMatches();
    m_dispatcher.setFocus(nullptr);
    focusEditor();
  }
  m_surface.requestLayout();
}

void Editor::updateSearch(bool select) {
  if (!m_searchBar->visible()) {
    return;
  }
  if (m_searchPending && m_reader->visible()) {
    m_searchSelect = m_searchSelect || select; // once the rebuilt view is laid out
    return;
  }
  const auto matcher = [this](std::string_view text) { return findMatches(text, m_query->value(), m_matchCase); };
  const auto previous = std::exchange(m_match, std::nullopt);
  m_matches.clear();
  m_matchRows.clear();
  if (!reading()) {
    m_matches = matcher(tab().state.document.text);
    m_matchTotal = m_matches.size();
    if (previous && *previous < m_matchTotal
        && m_matches[*previous] == Match{m_editor->anchorOffset(), m_editor->cursorOffset()}) {
      m_match = previous;
    }
  } else if (m_table->visible()) {
    m_matchRows = m_table->findRows([&](std::string_view cell) { return !matcher(cell).empty(); });
    m_matchTotal = m_matchRows.size();
    if (previous && *previous < m_matchTotal && m_matchRows[*previous] == m_table->selected()) {
      m_match = previous;
    }
  } else {
    auto& renderer = m_surface.renderTarget().renderer();
    // Typing more of a word stays on the match it was at.
    m_matchFrom = previous ? m_selection.showMatch(renderer, *previous).first : 0.0F;
    m_matchTotal = m_selection.find(renderer, matcher);
  }
  if (select && m_matchTotal > 0) {
    m_match.reset();
    findNext(0);
  } else {
    showMatchCount();
  }
}

void Editor::findNext(int delta) {
  if (!m_searchBar->visible() || m_matchTotal == 0) {
    return;
  }
  const auto count = static_cast<std::ptrdiff_t>(m_matchTotal);
  if (m_match) {
    m_match = static_cast<std::size_t>((static_cast<std::ptrdiff_t>(*m_match) + delta + count) % count);
  } else {
    // From where the reader is: the caret, the selected row or the top of the page.
    std::ptrdiff_t at = 0;
    if (!reading()) {
      const auto caret = std::min(m_editor->anchorOffset(), m_editor->cursorOffset());
      at = std::ranges::lower_bound(m_matches, caret, {}, &Match::first) - m_matches.begin();
    } else if (m_table->visible()) {
      at = std::ranges::lower_bound(m_matchRows, m_table->selected().value_or(0)) - m_matchRows.begin();
    } else {
      float x = 0.0F;
      float y = 0.0F;
      Node::absolutePosition(m_reader, x, y);
      at = static_cast<std::ptrdiff_t>(m_selection.matchFrom(m_surface.renderTarget().renderer(), std::max(y, m_matchFrom)));
    }
    m_match = static_cast<std::size_t>((at + (delta < 0 ? -1 : 0) + count) % count);
  }
  if (!reading()) {
    const auto [start, end] = m_matches[*m_match];
    showRange(*m_editor, start, end);
  } else if (m_table->visible()) {
    m_table->select(m_matchRows[*m_match]);
  } else {
    const auto [top, bottom] = m_selection.showMatch(m_surface.renderTarget().renderer(), *m_match);
    float x = 0.0F;
    float y = 0.0F;
    Node::absolutePosition(m_reader, x, y);
    if (top < y + Style::spaceMd || bottom > y + m_reader->height() - Style::spaceMd) {
      m_reader->setScrollOffset(std::max(0.0F, m_reader->scrollOffset() + top - y - m_reader->height() / 3));
    }
  }
  showMatchCount();
}

void Editor::showMatchCount() {
  m_caseButton->setVariant(m_matchCase ? ButtonVariant::Primary : ButtonVariant::Ghost);
  m_matchCount->setText(m_query->value().empty() ? "" : m_match ? std::format("{} / {}", *m_match + 1, m_matchTotal)
                                                               : std::format("{}", m_matchTotal));
  m_replaceOne->setEnabled(!reading() && m_match.has_value());
  m_replaceAll->setEnabled(!m_matches.empty());
  m_surface.requestLayout();
}

void Editor::replaceMatches(bool all) {
  if (!m_editor->enabled() || m_matches.empty() || (!all && !m_match)) {
    return;
  }
  const auto replacement = changeEndings(m_replacement->value(), tab().state.document.lineEnding);
  if (!all) {
    const auto [start, end] = m_matches[*m_match];
    if (tab().state.document.text.size() - (end - start) + replacement.size() > maxFileBytes) {
      setStatus("The replacement would exceed the document size limit.", true);
      return;
    }
    m_editor->replaceRange(start, end, replacement);
    findNext(1);
    return;
  }
  const auto& source = tab().state.document.text;
  std::string result;
  std::size_t last = 0;
  for (const auto& [start, end] : m_matches) {
    result.append(source, last, start - last);
    result += replacement;
    last = end;
    if (result.size() > maxFileBytes) {
      setStatus("The replacement would exceed the document size limit.", true);
      return;
    }
  }
  result.append(source, last);
  if (result.size() > maxFileBytes) {
    setStatus("The replacement would exceed the document size limit.", true);
    return;
  }
  m_editor->replaceRange(0, source.size(), result);
}

bool Editor::indentKey(Tab& tab, std::uint32_t sym, std::uint32_t modifiers) {
  auto& input = *tab.input;
  if (input.composing() || (modifiers & ~KeyMod::Shift) != 0) {
    return false;
  }
  const bool tabKey = sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab;
  if (!tabKey && !KeySymbol::isEnter(sym)) {
    return false;
  }
  const auto& state = tab.state;
  const auto& text = state.document.text;
  const auto& opts = state.options;
  const auto start = std::min(input.cursorOffset(), input.anchorOffset());
  const auto end = std::max(input.cursorOffset(), input.anchorOffset());
  const auto first = lineStart(text, start);
  if (!tabKey) {
    if (!opts.autoIndent) {
      return false;
    }
    const auto prefix = std::string_view(text).substr(first, start - first);
    const auto indent = prefix.substr(0, prefix.find_first_not_of(" \t"));
    if (indent.empty()) {
      return false;
    }
    input.replaceRange(start, end, state.document.lineEnding + std::string(indent));
    return true;
  }
  const bool outdent = (modifiers & KeyMod::Shift) != 0 || sym == XKB_KEY_ISO_Left_Tab;
  if (start == end && !outdent) {
    const auto [_, column] = lineColumn(std::string_view(text).substr(first), start - first, opts.tabWidth);
    input.replaceRange(start, end, opts.spaces ? std::string(opts.tabWidth - (column - 1) % opts.tabWidth, ' ') : "\t");
    return true;
  }

  const auto lastStart = lineStart(text, end > start ? end - 1 : end);
  const auto lastEnd = text.find_first_of("\r\n", lastStart);
  const auto limit = lastEnd == std::string::npos ? text.size() : lastEnd;
  const auto prefix = opts.spaces ? std::string(opts.indentWidth, ' ') : "\t";
  std::string replacement;
  std::size_t removedFirst = 0;
  for (std::size_t cursor = first; cursor <= limit;) {
    const auto newline = std::min(text.find_first_of("\r\n", cursor), limit);
    std::size_t skip = 0;
    if (outdent && cursor < newline) {
      if (text[cursor] == '\t') {
        skip = 1;
      } else {
        while (skip < static_cast<std::size_t>(opts.indentWidth) && cursor + skip < newline
               && text[cursor + skip] == ' ') {
          ++skip;
        }
      }
      if (cursor == first) {
        removedFirst = skip;
      }
    } else if (!outdent) {
      replacement += prefix;
    }
    replacement.append(text, cursor + skip, newline - cursor - skip);
    if (newline == limit) {
      break;
    }
    cursor = newline + (text[newline] == '\r' && text[newline + 1] == '\n' ? 2 : 1);
    replacement.append(text, newline, cursor - newline);
  }
  if (replacement != std::string_view(text).substr(first, limit - first)) {
    input.replaceRange(first, limit, replacement);
    if (start == end) {
      const auto offset = start - std::min(start - first, removedFirst);
      input.selectRange(offset, offset);
    } else {
      input.selectRange(first, first + replacement.size());
    }
  }
  return true;
}

} // namespace lucarne
