#include "editor.h"

#include "manual_layout.h"
#include "ui/builders.h"
#include "ui/controls/input.h"

#include <algorithm>
#include <format>
#include <linux/input-event-codes.h>

// Line numbers, the current line band and a scrollbar, drawn over the editor from the
// geometry Input reports (rowAt, documentHeight, viewportHeight, scrollY).

namespace lucarne {
namespace {

constexpr float trackWidth = 8.0F;
constexpr float minThumb = 28.0F;

} // namespace

void Editor::buildEditorExtras() {
  auto gutter = std::make_unique<ManualNode>();
  m_gutter = gutter.get();
  gutter->setZIndex(1);
  gutter->setHitTestVisible(false);
  m_editorLayer->addChild(std::move(gutter));

  m_editorLayer->addChild(ui::box({.out = &m_lineBand, .fill = colorSpecFromRole(ColorRole::OnSurface, 0.05F),
                                   .styleRadius = Style::radiusSm, .visible = false}));
  m_lineBand->setZIndex(1);
  m_lineBand->setHitTestVisible(false);

  m_editorLayer->addChild(ui::box({.out = &m_scrollTrack, .fill = clearColorSpec(), .visible = false}));
  m_scrollTrack->setZIndex(2);
  m_scrollTrack->addChild(ui::box({.out = &m_scrollThumb, .fill = colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.35F),
                                   .styleRadius = trackWidth / 2}));
  // Drag the thumb, or click the track to move a page.
  m_scrollTrack->addChild(ui::inputArea({
      .out = &m_scrollArea, .acceptedButtons = InputArea::buttonMask(BTN_LEFT),
      .onEnter = [this](const InputArea::PointerData&) {
        m_scrollThumb->setFill(colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.6F));
      },
      .onLeave = [this] {
        if (!m_scrollDragging) {
          m_scrollThumb->setFill(colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.35F));
        }
      },
      .onMotion = [this](const InputArea::PointerData& event) {
        if (m_scrollDragging && m_editor) {
          const float delta = (event.localY - m_scrollGrabY) / std::max(1.0F, m_thumbTravel) * m_scrollRange;
          m_editor->scrollToY(m_scrollGrabOffset + delta);
          m_surface.requestLayout();
        }
      },
      .onPress = [this](const InputArea::PointerData& event) {
        if (!m_editor) {
          return;
        }
        if (!event.pressed) {
          m_scrollDragging = false;
          return;
        }
        const float thumbTop = m_scrollThumb->y();
        const float thumbBottom = thumbTop + m_scrollThumb->height();
        if (event.localY >= thumbTop && event.localY <= thumbBottom) {
          m_scrollDragging = true;
          m_scrollGrabY = event.localY;
          m_scrollGrabOffset = m_editor->scrollY();
        } else {
          const float page = m_editor->viewportHeight() * 0.9F;
          m_editor->scrollToY(m_editor->scrollY() + (event.localY < thumbTop ? -page : page));
          m_surface.requestLayout();
        }
      },
  }));
}

void Editor::layoutEditorExtras(Renderer& renderer, float x, float y, float width, float height) {
  const bool numbers = m_view.lineNumbers && m_editor;
  if (numbers && m_lineStartsDirty) {
    m_lineStarts.assign(1, 0);
    const auto& text = m_editor->value();
    // LF, CR LF and classic Mac CR all end a line, as in the Ln, Col counter.
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\n' || (text[i] == '\r' && (i + 1 == text.size() || text[i + 1] != '\n'))) {
        m_lineStarts.push_back(i + 1);
      }
    }
    m_lineStartsDirty = false;
  }
  // The gutter is as wide as the largest line number needs.
  float gutterWidth = 0.0F;
  if (numbers) {
    const auto digits = std::to_string(m_lineStarts.size()).size();
    gutterWidth = static_cast<float>(std::max<std::size_t>(digits, 2) + 1) * static_cast<float>(m_view.fontSize) * 0.62F
                  + Style::spaceSm;
  }
  const float showScrollbar = m_view.scrollbar ? trackWidth + 4.0F : 0.0F;
  const float editorX = x + gutterWidth;
  const float editorWidth = std::max(1.0F, width - gutterWidth - showScrollbar);
  if (m_editor) {
    m_editor->arrange(renderer, {editorX, y, editorWidth, height});
  }
  m_gutter->setVisible(numbers);
  for (auto* label : m_gutterLabels) {
    label->setVisible(false);
  }
  m_lineBand->setVisible(false);
  m_scrollTrack->setVisible(false);
  if (!m_editor || !m_editor->visible()) {
    return;
  }
  const auto cursor = m_editor->cursorOffset();
  if (m_view.highlightLine && cursor == m_editor->anchorOffset()) {
    const auto [top, rowHeight] = m_editor->rowAt(cursor);
    if (top + rowHeight > 0.0F && top < height) {
      m_lineBand->setVisible(true);
      m_lineBand->arrange(renderer, {editorX, y + top, editorWidth, rowHeight});
    }
  }
  if (numbers) {
    m_gutter->arrange(renderer, {x, y, gutterWidth, height});
    // Only the lines on screen get a label: find the first one, then walk down.
    std::size_t first = 0;
    std::size_t low = 0;
    std::size_t high = m_lineStarts.size();
    while (low < high) {
      const auto mid = (low + high) / 2;
      const auto [top, rowHeight] = m_editor->rowAt(m_lineStarts[mid]);
      if (top + rowHeight < 0.0F) {
        low = mid + 1;
      } else {
        high = mid;
      }
    }
    first = low;
    const auto cursorLine = static_cast<std::size_t>(
        std::upper_bound(m_lineStarts.begin(), m_lineStarts.end(), cursor) - m_lineStarts.begin() - 1);
    std::size_t used = 0;
    for (auto line = first; line < m_lineStarts.size(); ++line) {
      const auto [top, rowHeight] = m_editor->rowAt(m_lineStarts[line]);
      if (top > height) {
        break;
      }
      if (used == m_gutterLabels.size()) {
        Label* label = nullptr;
        m_gutter->addChild(ui::label({.out = &label, .fontSize = static_cast<float>(m_view.fontSize) * 0.85F,
                                      .fontFeatures = "tnum=1", .maxLines = 1, .textAlign = TextAlign::End}));
        label->setHitTestVisible(false);
        m_gutterLabels.push_back(label);
      }
      auto* label = m_gutterLabels[used++];
      label->setVisible(true);
      label->setFontFamily(m_view.font);
      label->setFontSize(static_cast<float>(m_view.fontSize) * 0.85F);
      label->setText(std::to_string(line + 1));
      label->setColor(colorSpecFromRole(line == cursorLine ? ColorRole::OnSurface : ColorRole::OnSurfaceVariant,
                                        line == cursorLine ? 1.0F : 0.55F));
      label->measure(renderer);
      label->arrange(renderer, {0, top + (rowHeight - label->height()) / 2, gutterWidth - Style::spaceSm,
                                label->height()});
    }
  }
  const float document = m_editor->documentHeight();
  const float viewport = m_editor->viewportHeight();
  if (m_view.scrollbar && document > viewport + 1.0F && viewport > 0.0F) {
    const float trackX = editorX + editorWidth + 2.0F;
    m_scrollTrack->setVisible(true);
    m_scrollTrack->arrange(renderer, {trackX, y, trackWidth, height});
    m_scrollArea->arrange(renderer, {0, 0, trackWidth, height});
    const float thumb = std::max(minThumb, height * viewport / document);
    m_thumbTravel = std::max(1.0F, height - thumb);
    m_scrollRange = document - viewport;
    const float top = m_editor->scrollY() / m_scrollRange * m_thumbTravel;
    m_scrollThumb->arrange(renderer, {0, top, trackWidth, thumb});
  }
}

} // namespace lucarne
