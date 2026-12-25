#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "render/core/renderer.h"
#include "ui/palette.h"

class Label;
class Node;
class RectNode;

// Text selection for a reading view built from labels, which cannot select text themselves:
// drag to select, double-click for a word, triple-click for a paragraph, copy as plain text.
// It also finds text in the view and marks the matches, for Find.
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

  // Find: `matcher` gives the byte ranges it matches in a text.
  using Matcher = std::function<std::vector<std::pair<std::size_t, std::size_t>>(std::string_view)>;
  // Searches each paragraph as it reads, links included, and marks every match. Returns how many.
  std::size_t find(Renderer& renderer, const Matcher& matcher);
  // The first match at or below a scene y, or the first of all when there is none.
  std::size_t matchFrom(Renderer& renderer, float sceneY);
  // Marks a match as the current one and returns its top and bottom in the scene.
  std::pair<float, float> showMatch(Renderer& renderer, std::size_t index);
  // Takes the marks away.
  void clearMatches();

private:
  struct Entry {
    Label* label = nullptr;
    const Node* top = nullptr;  // the root's child holding it: one block
    const Node* flow = nullptr; // the wrapping row it flows in, word by word
    std::string key;            // text and width the geometry was measured for
    float width = -1.0F;
    std::string plain;
    std::vector<TextLayoutChar> chars;
    std::vector<RectNode*> rects; // the selection
    std::vector<RectNode*> marks; // the matches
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
  // Fills behind the characters [from, to) of an entry.
  void fill(Renderer& renderer, Entry& entry, std::size_t from, std::size_t to, ColorRole role, float opacity,
            std::vector<RectNode*>& rects);
  void paintMatches(Renderer& renderer);
  void unpaintMatches();
  std::pair<float, float> matchPlace(Renderer& renderer, std::size_t index);
  std::string join(const Entry& before, const Entry& after) const;

  std::vector<Entry> m_entries;
  std::vector<std::pair<const Node*, std::string>> m_rowJoins;
  Point m_anchor; // where the press was
  Point m_focus;  // where the pointer is
  Point m_start;  // the painted range, widened to words or paragraphs
  Point m_end;
  std::vector<std::pair<Point, Point>> m_matches;
  std::optional<std::size_t> m_match; // the current one
  bool m_active = false;
  int m_clicks = 0; // 1 characters, 2 words, 3 paragraphs
  std::uint32_t m_lastTime = 0;
  float m_lastX = 0.0F;
  float m_lastY = 0.0F;
};
