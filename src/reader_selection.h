#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "render/core/renderer.h"

class Label;
class Node;
class RectNode;

// Text selection for a reading view built from labels, which cannot select text themselves:
// drag to select, double-click for a word, triple-click for a paragraph, copy as plain text.
// The labels' laid-out characters come from the toolkit's text-selection patch; the highlight
// is drawn behind the text, inside each label. Shared by Carnet and Lucarne: keep both in step.
class ReaderSelection {
public:
  // Forgets the labels and row joins without touching them, before the view is rebuilt.
  void reset();
  // Containers whose labels on one line copy with `join` between them (a table row: "\t").
  // Register them while building the view.
  void setRowJoin(const Node* row, std::string join);
  // Takes the visible labels under `root`, in reading order. Call once the view is built.
  void collect(Node& root);

  // Pointer, in scene coordinates. A press within a short time and distance of the last one
  // counts as a double or triple click.
  void press(Renderer& renderer, float sceneX, float sceneY, std::uint32_t time);
  void drag(Renderer& renderer, float sceneX, float sceneY);
  void selectAll(Renderer& renderer);
  // Clears the selection and its highlight.
  void clear();

  bool empty() const noexcept;
  std::string text(Renderer& renderer);
  // Re-places the highlight after a layout, if the labels were laid out again (a resize).
  void relayout(Renderer& renderer);

private:
  struct Entry {
    Label* label = nullptr;
    const Node* top = nullptr;  // the root's child holding it: one block
    const Node* flow = nullptr; // the wrapping row it flows in, word by word
    std::string key;            // text and width the geometry was measured for
    float width = -1.0F;
    std::string plain;
    std::vector<TextLayoutChar> chars;
    std::vector<RectNode*> rects;
  };
  struct Point {
    std::size_t entry = 0;
    std::size_t byte = 0;
    auto operator<=>(const Point&) const = default;
  };

  void measure(Renderer& renderer, Entry& entry);
  Point hit(Renderer& renderer, float sceneX, float sceneY);
  void paint(Renderer& renderer);
  void unpaint(Entry& entry);
  std::string join(const Entry& before, const Entry& after) const;

  std::vector<Entry> m_entries;
  std::vector<std::pair<const Node*, std::string>> m_rowJoins;
  Point m_anchor; // where the press was
  Point m_focus;  // where the pointer is
  Point m_start;  // the painted range, widened to words or paragraphs
  Point m_end;
  bool m_active = false;
  int m_clicks = 0; // 1 characters, 2 words, 3 paragraphs
  std::uint32_t m_lastTime = 0;
  float m_lastX = 0.0F;
  float m_lastY = 0.0F;
};
