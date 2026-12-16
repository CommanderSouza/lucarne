#include "reader_selection.h"

#include "render/scene/rect_node.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/palette.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace {

constexpr std::uint32_t multiClickMs = 400;
constexpr float multiClickDistance = 4.0F;

bool wordByte(unsigned char c) {
  return std::isalnum(c) || c == '_' || c >= 0x80;
}

// Rectangles of one line of selected characters, in label coordinates.
struct Span {
  float x0;
  float x1;
  float y;
  float h;
};

} // namespace

void ReaderSelection::collect(Node& root) {
  m_entries.clear();
  m_anchor = m_focus = {};
  m_active = false;
  m_clicks = 0;
  std::vector<std::pair<Node*, const Node*>> stack; // node, its block
  for (auto it = root.children().rbegin(); it != root.children().rend(); ++it) {
    stack.emplace_back(it->get(), it->get());
  }
  while (!stack.empty()) {
    auto [node, top] = stack.back();
    stack.pop_back();
    if (!node->visible()) {
      continue;
    }
    if (auto* label = dynamic_cast<Label*>(node)) {
      if (!label->text().empty()) {
        const Node* flow = nullptr;
        for (const Node* up = label->parent(); up && up != &root; up = up->parent()) {
          if (const auto* flex = dynamic_cast<const Flex*>(up); flex && flex->wrap()) {
            flow = flex;
            break;
          }
        }
        m_entries.push_back({.label = label, .top = top, .flow = flow});
      }
      continue;
    }
    for (auto it = node->children().rbegin(); it != node->children().rend(); ++it) {
      stack.emplace_back(it->get(), top);
    }
  }
}

void ReaderSelection::reset() {
  m_entries.clear();
  m_rowJoins.clear();
  m_anchor = m_focus = {};
  m_active = false;
  m_clicks = 0;
}

void ReaderSelection::setRowJoin(const Node* row, std::string join) {
  m_rowJoins.emplace_back(row, std::move(join));
}

void ReaderSelection::measure(Renderer& renderer, Entry& entry) {
  const auto& text = entry.label->text();
  if (entry.width == entry.label->width() && entry.key == text) {
    return;
  }
  entry.label->measureLayout(renderer, entry.plain, entry.chars);
  entry.width = entry.label->width();
  entry.key = text;
}

ReaderSelection::Point ReaderSelection::hit(Renderer& renderer, float sceneX, float sceneY) {
  // The nearest label: first by rows, then along the row.
  std::size_t best = 0;
  float bestY = std::numeric_limits<float>::max();
  float bestX = std::numeric_limits<float>::max();
  for (std::size_t i = 0; i < m_entries.size(); ++i) {
    const auto* label = m_entries[i].label;
    float x = 0.0F;
    float y = 0.0F;
    Node::absolutePosition(label, x, y);
    const float dy = sceneY < y ? y - sceneY : std::max(0.0F, sceneY - (y + label->height()));
    const float dx = sceneX < x ? x - sceneX : std::max(0.0F, sceneX - (x + label->width()));
    if (dy < bestY || (dy == bestY && dx < bestX)) {
      best = i;
      bestY = dy;
      bestX = dx;
    }
  }
  auto& entry = m_entries[best];
  measure(renderer, entry);
  float originX = 0.0F;
  float originY = 0.0F;
  Node::absolutePosition(entry.label, originX, originY);
  const float x = sceneX - originX;
  const float y = sceneY - originY;
  if (entry.chars.empty()) {
    return {best, 0};
  }
  // The visual line nearest the pointer, then the character edge nearest along it.
  float lineY = entry.chars.front().y;
  float lineDistance = std::numeric_limits<float>::max();
  for (const auto& box : entry.chars) {
    const float d = y < box.y ? box.y - y : std::max(0.0F, y - (box.y + box.height));
    if (d < lineDistance) {
      lineDistance = d;
      lineY = box.y;
    }
  }
  const TextLayoutChar* last = nullptr;
  for (const auto& box : entry.chars) {
    if (box.y != lineY) {
      continue;
    }
    if (x < box.x + box.width / 2) {
      return {best, box.byte};
    }
    last = &box;
  }
  if (!last) {
    return {best, 0};
  }
  return {best, entry.plain[last->byte] == '\n' ? last->byte : last->byte + last->length};
}

void ReaderSelection::press(Renderer& renderer, float sceneX, float sceneY, std::uint32_t time) {
  if (m_entries.empty()) {
    return;
  }
  const bool again = m_clicks > 0 && time - m_lastTime <= multiClickMs
      && std::abs(sceneX - m_lastX) <= multiClickDistance && std::abs(sceneY - m_lastY) <= multiClickDistance;
  m_clicks = again ? m_clicks % 3 + 1 : 1;
  m_lastTime = time;
  m_lastX = sceneX;
  m_lastY = sceneY;
  m_anchor = m_focus = hit(renderer, sceneX, sceneY);
  m_active = true;
  paint(renderer);
}

void ReaderSelection::drag(Renderer& renderer, float sceneX, float sceneY) {
  if (!m_active || m_entries.empty()) {
    return;
  }
  m_focus = hit(renderer, sceneX, sceneY);
  paint(renderer);
}

void ReaderSelection::selectAll(Renderer& renderer) {
  if (m_entries.empty()) {
    return;
  }
  auto& last = m_entries.back();
  measure(renderer, last);
  m_anchor = {0, 0};
  m_focus = {m_entries.size() - 1, last.plain.size()};
  m_clicks = 1;
  m_active = true;
  paint(renderer);
}

void ReaderSelection::clear() {
  for (auto& entry : m_entries) {
    unpaint(entry);
  }
  m_anchor = m_focus = {};
  m_active = false;
}

bool ReaderSelection::empty() const noexcept {
  return !m_active || (m_clicks <= 1 && m_anchor == m_focus);
}

void ReaderSelection::unpaint(Entry& entry) {
  for (auto* rect : entry.rects) {
    entry.label->removeChild(rect);
  }
  entry.rects.clear();
}

void ReaderSelection::paint(Renderer& renderer) {
  for (auto& entry : m_entries) {
    unpaint(entry);
  }
  if (empty()) {
    return;
  }
  auto start = std::min(m_anchor, m_focus);
  auto end = std::max(m_anchor, m_focus);
  // Wider units after a double or triple click: whole words, or the whole paragraph (a label,
  // or a flow of word labels).
  if (m_clicks == 2) {
    measure(renderer, m_entries[start.entry]);
    measure(renderer, m_entries[end.entry]);
    const auto& first = m_entries[start.entry].plain;
    const auto& final = m_entries[end.entry].plain;
    if (start.byte < first.size() && wordByte(static_cast<unsigned char>(first[start.byte]))) {
      while (start.byte > 0 && wordByte(static_cast<unsigned char>(first[start.byte - 1]))) {
        --start.byte;
      }
    }
    if (end.byte < final.size() && wordByte(static_cast<unsigned char>(final[end.byte]))) {
      while (end.byte < final.size() && wordByte(static_cast<unsigned char>(final[end.byte]))) {
        ++end.byte;
      }
    } else if (end.byte < final.size() && end == start && final[end.byte] != '\n') {
      end.byte += 1; // a lone space or mark
    }
  } else if (m_clicks == 3) {
    const auto group = [&](std::size_t i) { return m_entries[i].flow ? m_entries[i].flow : m_entries[i].label; };
    const auto* head = group(start.entry);
    while (start.entry > 0 && group(start.entry - 1) == head) {
      --start.entry;
    }
    const auto* tail = group(end.entry);
    while (end.entry + 1 < m_entries.size() && group(end.entry + 1) == tail) {
      ++end.entry;
    }
    measure(renderer, m_entries[end.entry]);
    start.byte = 0;
    end.byte = m_entries[end.entry].plain.size();
  }
  m_start = start;
  m_end = end;
  const auto highlight = colorForRole(ColorRole::Primary);
  for (std::size_t i = start.entry; i <= end.entry; ++i) {
    auto& entry = m_entries[i];
    measure(renderer, entry);
    const auto from = i == start.entry ? start.byte : 0;
    const auto to = i == end.entry ? end.byte : entry.plain.size();
    std::vector<Span> spans;
    for (const auto& box : entry.chars) {
      if (box.byte < from || box.byte >= to) {
        continue;
      }
      if (!spans.empty() && spans.back().y == box.y) {
        spans.back().x0 = std::min(spans.back().x0, box.x);
        spans.back().x1 = std::max(spans.back().x1, box.x + box.width);
      } else {
        spans.push_back({box.x, box.x + box.width, box.y, box.height});
      }
    }
    for (const auto& span : spans) {
      auto rect = std::make_unique<RectNode>();
      rect->setStyle(RoundedRectStyle{.fill = highlight, .fillMode = FillMode::Solid, .radius = 2.0F});
      rect->setOpacity(0.3F);
      rect->setPosition(std::floor(span.x0), std::floor(span.y));
      rect->setFrameSize(std::max(2.0F, std::ceil(span.x1) - std::floor(span.x0)), std::ceil(span.h));
      // First child: under the label's text.
      entry.rects.push_back(static_cast<RectNode*>(entry.label->insertChildAt(0, std::move(rect))));
    }
  }
}

void ReaderSelection::relayout(Renderer& renderer) {
  if (empty()) {
    return;
  }
  const bool moved = std::ranges::any_of(m_entries, [](const Entry& entry) {
    return !entry.rects.empty() && (entry.width != entry.label->width() || entry.key != entry.label->text());
  });
  if (moved) {
    paint(renderer);
  }
}

std::string ReaderSelection::join(const Entry& before, const Entry& after) const {
  if (before.flow && before.flow == after.flow) {
    return {}; // words carry their own spaces
  }
  float bx = 0.0F;
  float by = 0.0F;
  float ax = 0.0F;
  float ay = 0.0F;
  Node::absolutePosition(before.label, bx, by);
  Node::absolutePosition(after.label, ax, ay);
  const bool sameLine = ay < by + before.label->height() && by < ay + after.label->height() && ax >= bx;
  if (sameLine) {
    for (const auto& [row, text] : m_rowJoins) {
      bool holdsBefore = false;
      bool holdsAfter = false;
      for (const Node* up = before.label; up; up = up->parent()) {
        holdsBefore |= up == row;
      }
      for (const Node* up = after.label; up; up = up->parent()) {
        holdsAfter |= up == row;
      }
      if (holdsBefore && holdsAfter) {
        return text;
      }
    }
    return " ";
  }
  return before.top == after.top ? "\n" : "\n\n";
}

std::string ReaderSelection::text(Renderer& renderer) {
  if (empty()) {
    return {};
  }
  std::string out;
  for (std::size_t i = m_start.entry; i <= m_end.entry; ++i) {
    auto& entry = m_entries[i];
    measure(renderer, entry);
    const auto from = std::min(i == m_start.entry ? m_start.byte : 0, entry.plain.size());
    const auto to = std::min(i == m_end.entry ? m_end.byte : entry.plain.size(), entry.plain.size());
    auto piece = std::string_view(entry.plain).substr(from, to - from);
    if (i > m_start.entry) {
      out += join(m_entries[i - 1], entry);
      // A flow puts a space after each link, so a word after it may bring a second one.
      while (!out.empty() && out.back() == ' ' && piece.starts_with(' ')) {
        piece.remove_prefix(1);
      }
    }
    out += piece;
  }
  return out;
}
