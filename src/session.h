#pragma once

#include "document.h"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace lucarne {

inline constexpr std::size_t maxTabs = 40;
inline constexpr std::size_t maxRecents = 60;

enum class Language { Auto, Plain, Markdown, Configuration, Json, Shell, Python, Cpp };

struct DocumentOptions {
  Language language = Language::Auto;
  bool autoIndent = true;
  bool spaces = true;
  int tabWidth = 4;
  int indentWidth = 4;
};

struct ViewOptions {
  std::string font = "monospace";
  int fontSize = 15;
  bool wrap = true;
  bool showMargin = false;
  int marginColumn = 80;
  bool scrollbar = true;     // shown when the text is taller than the window
  bool lineNumbers = false;
  bool highlightLine = true; // the caret's row gets a soft band
};

struct TabState {
  Document document;
  std::string savedText;
  bool savedBom = false;
  DocumentOptions options;
  std::size_t cursor = 0;
  std::size_t anchor = 0;
  float scrollX = 0;
  float scrollY = 0;
  // Number in the placeholder name of a document with no path, such as "Untitled 2". New tabs
  // take the lowest number that no open tab is showing.
  std::size_t untitled = 0;
  // Name the user gave an unsaved tab, such as "todo". Empty means the placeholder is shown.
  std::string name;
  // Markdown tabs only: show the rendered reading view instead of the source.
  bool reading = false;

  bool dirty() const { return document.bom != savedBom || document.text != savedText; }
};

struct SessionData {
  std::vector<TabState> tabs;
  std::vector<std::filesystem::path> recent;
  ViewOptions view;
  std::size_t selected = 0;
  // Set by load() when part of the saved session could not be read: a copy of the file as it
  // was, kept before Lucarne writes over it.
  std::filesystem::path damagedCopy;
};

class SessionStore {
public:
  SessionStore();
  ~SessionStore();
  SessionStore(const SessionStore&) = delete;
  SessionStore& operator=(const SessionStore&) = delete;

  SessionData load() const;
  void queue(SessionData data);
  bool flush();

private:
  void writeLoop();
  std::filesystem::path m_path;
  int m_lock = -1;
  std::mutex m_mutex;
  std::condition_variable m_ready;
  std::optional<SessionData> m_pending;
  bool m_writing = false;
  bool m_written = false;
  bool m_stopping = false;
  std::thread m_worker;
};

} // namespace lucarne
