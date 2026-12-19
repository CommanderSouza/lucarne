#include "session.h"

#include <algorithm>
#include <fcntl.h>
#include <glib.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <sys/file.h>
#include <unistd.h>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace lucarne {
namespace {
std::string encodePath(const fs::path& path) {
  const auto& bytes = path.native();
  const std::unique_ptr<char, decltype(&g_free)> encoded(
      g_base64_encode(reinterpret_cast<const guchar*>(bytes.data()), bytes.size()), g_free);
  return encoded.get();
}

fs::path decodePath(const std::string& encoded) {
  gsize size = 0;
  const std::unique_ptr<guchar, decltype(&g_free)> bytes(g_base64_decode(encoded.c_str(), &size), g_free);
  std::string path(reinterpret_cast<const char*>(bytes.get()), size);
  if (path.find('\0') != std::string::npos || (size && path.front() != '/')) {
    throw std::runtime_error("invalid saved path");
  }
  return path;
}

Json encodeVersion(const FileVersion& version) {
  const auto& st = version.metadata;
  return {{"target", encodePath(version.target)}, {"dev", st.st_dev}, {"ino", st.st_ino}, {"size", st.st_size},
          {"mode", st.st_mode}, {"mtime", {st.st_mtim.tv_sec, st.st_mtim.tv_nsec}},
          {"ctime", {st.st_ctim.tv_sec, st.st_ctim.tv_nsec}}};
}

FileVersion decodeVersion(const Json& json) {
  FileVersion result{.target = decodePath(json.at("target").get<std::string>())};
  auto& st = result.metadata;
  st.st_dev = json.at("dev").get<dev_t>();
  st.st_ino = json.at("ino").get<ino_t>();
  st.st_size = json.at("size").get<off_t>();
  st.st_mode = json.at("mode").get<mode_t>();
  const auto& mt = json.at("mtime");
  const auto& ct = json.at("ctime");
  st.st_mtim = {mt.at(0).get<time_t>(), mt.at(1).get<long>()};
  st.st_ctim = {ct.at(0).get<time_t>(), ct.at(1).get<long>()};
  return result;
}

Json snapshot(const SessionData& data) {
  Json tabs = Json::array();
  for (const auto& tab : data.tabs) {
    const auto& doc = tab.document;
    const auto& opts = tab.options;
    Json entry = {{"path", encodePath(doc.path)}, {"cursor", tab.cursor}, {"anchor", tab.anchor},
                  {"scrollX", tab.scrollX}, {"scrollY", tab.scrollY},
                  {"language", static_cast<int>(opts.language)}, {"autoIndent", opts.autoIndent},
                  {"spaces", opts.spaces}, {"tabWidth", opts.tabWidth}, {"indentWidth", opts.indentWidth},
                  {"untitled", tab.untitled}};
    if (!tab.name.empty()) {
      entry["name"] = tab.name;
    }
    if (tab.reading) {
      entry["reading"] = true;
    }
    if (tab.dirty()) {
      entry["draft"] = doc.text;
      entry["savedText"] = tab.savedText;
      entry["bom"] = doc.bom;
      entry["savedBom"] = tab.savedBom;
      entry["ending"] = doc.lineEnding;
      if (doc.version) {
        entry["version"] = encodeVersion(*doc.version);
      }
    }
    tabs.push_back(std::move(entry));
  }
  Json recent = Json::array();
  for (const auto& path : data.recent) {
    recent.push_back(encodePath(path));
  }
  const auto& view = data.view;
  return {{"version", 1}, {"selected", data.selected}, {"tabs", std::move(tabs)}, {"recent", std::move(recent)},
          {"view", {{"font", view.font}, {"fontSize", view.fontSize}, {"wrap", view.wrap},
                    {"showMargin", view.showMargin}, {"marginColumn", view.marginColumn},
                    {"scrollbar", view.scrollbar}, {"lineNumbers", view.lineNumbers},
                    {"highlightLine", view.highlightLine}}}};
}

std::optional<TabState> readTab(const Json& entry) {
  TabState tab;
  auto& doc = tab.document;
  doc.path = decodePath(entry.at("path").get<std::string>());
  if (entry.contains("draft")) {
    doc.text = entry.at("draft").get<std::string>();
    tab.savedText = entry.value("savedText", std::string{});
    doc.bom = entry.value("bom", false);
    tab.savedBom = entry.value("savedBom", false);
    doc.lineEnding = entry.value("ending", std::string("\n"));
    if (doc.lineEnding != "\r\n" && doc.lineEnding != "\r") {
      doc.lineEnding = "\n";
    }
    if (entry.contains("version")) {
      doc.version = decodeVersion(entry.at("version"));
    }
  } else if (!doc.path.empty()) {
    auto current = readDocument(doc.path);
    if (!current) {
      return std::nullopt;
    }
    doc = std::move(*current);
    tab.savedText = doc.text;
    tab.savedBom = doc.bom;
  }
  tab.options = {
    .language = static_cast<Language>(std::clamp(entry.value("language", 0), 0, static_cast<int>(Language::Cpp))),
    .autoIndent = entry.value("autoIndent", true),
    .spaces = entry.value("spaces", true),
    .tabWidth = std::clamp(entry.value("tabWidth", 4), 1, 16),
    .indentWidth = std::clamp(entry.value("indentWidth", 4), 1, 16),
  };
  tab.cursor = std::min(doc.text.size(), entry.value("cursor", std::size_t{}));
  tab.anchor = std::min(doc.text.size(), entry.value("anchor", tab.cursor));
  tab.scrollX = std::clamp(entry.value("scrollX", 0.0F), 0.0F, 10'000'000.0F);
  tab.scrollY = std::clamp(entry.value("scrollY", 0.0F), 0.0F, 10'000'000.0F);
  tab.untitled = entry.value("untitled", std::size_t{});
  tab.name = entry.value("name", std::string{});
  tab.reading = entry.value("reading", false);
  return tab;
}
} // namespace

SessionStore::SessionStore() {
  const auto directory = fs::path(g_get_user_state_dir()) / "lucarne";
  m_path = directory / "session.json";
  if (g_mkdir_with_parents(directory.c_str(), 0700) != 0) {
    return;
  }
  m_lock = open((directory / "session.lock").c_str(), O_CREAT | O_CLOEXEC | O_RDWR | O_NOFOLLOW, 0600);
  if (m_lock >= 0 && flock(m_lock, LOCK_EX | LOCK_NB) != 0) {
    close(m_lock);
    m_lock = -1;
  }
}

SessionStore::~SessionStore() {
  {
    const std::lock_guard lock(m_mutex);
    m_stopping = true;
  }
  m_ready.notify_all();
  if (m_worker.joinable()) {
    m_worker.join();
  }
  if (m_lock >= 0) {
    close(m_lock);
  }
}

SessionData SessionStore::load() const {
  SessionData data;
  std::error_code error;
  if (m_lock < 0 || fs::symlink_status(m_path, error).type() != fs::file_type::regular
      || fs::file_size(m_path, error) > 96 * 1024 * 1024 || error) {
    return data;
  }
  char* raw = nullptr;
  gsize length = 0;
  if (!g_file_get_contents(m_path.c_str(), &raw, &length, nullptr)) {
    return data;
  }
  const std::unique_ptr<char, decltype(&g_free)> bytes(raw, g_free);
  // One unreadable entry costs that entry only; the rest of the session is still restored.
  bool damaged = false;
  const auto report = [&damaged](const char* what, const std::exception& exception) {
    g_printerr("lucarne: could not restore %s: %s\n", what, exception.what());
    damaged = true;
  };
  try {
    const auto state = Json::parse(bytes.get(), bytes.get() + length);
    if (state.value("version", 0) != 1) {
      throw std::runtime_error("unknown session version");
    }
    try {
      const auto& view = state.at("view");
      data.view.font = view.value("font", std::string("monospace"));
      data.view.fontSize = std::clamp(view.value("fontSize", 15), 9, 36);
      data.view.wrap = view.value("wrap", true);
      data.view.showMargin = view.value("showMargin", false);
      data.view.marginColumn = std::clamp(view.value("marginColumn", 80), 20, 240);
      data.view.scrollbar = view.value("scrollbar", true);
      data.view.lineNumbers = view.value("lineNumbers", false);
      data.view.highlightLine = view.value("highlightLine", true);
    } catch (const std::exception& exception) {
      data.view = {};
      report("the preferences", exception);
    }
    const auto selected = state.value("selected", std::size_t{});
    std::size_t index = 0;
    for (const auto& entry : state.at("tabs")) {
      if (data.tabs.size() >= maxTabs) {
        break;
      }
      try {
        if (auto tab = readTab(entry)) {
          if (index <= selected) {
            data.selected = data.tabs.size();
          }
          data.tabs.push_back(std::move(*tab));
        }
      } catch (const std::exception& exception) {
        report("a tab", exception);
      }
      ++index;
    }
    for (const auto& entry : state.at("recent")) {
      if (data.recent.size() >= maxRecents) {
        break;
      }
      try {
        data.recent.push_back(decodePath(entry.get<std::string>()));
      } catch (const std::exception& exception) {
        report("a recent document", exception);
      }
    }
  } catch (const std::exception& exception) {
    report("the session", exception);
  }
  if (damaged) {
    // The next checkpoint replaces the file; keep what could not be read for the user.
    const auto copy = m_path.parent_path() / "session.damaged.json";
    if (g_file_set_contents_full(copy.c_str(), bytes.get(), static_cast<gssize>(length),
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr)) {
      data.damagedCopy = copy;
    }
  }
  return data;
}

void SessionStore::queue(SessionData data) {
  if (m_lock < 0) {
    return;
  }
  {
    const std::lock_guard lock(m_mutex);
    m_pending = std::move(data);
    if (!m_worker.joinable()) {
      m_worker = std::thread([this] { writeLoop(); });
    }
  }
  m_ready.notify_all();
}

bool SessionStore::flush() {
  std::unique_lock lock(m_mutex);
  m_ready.wait(lock, [this] { return !m_pending && !m_writing; });
  return m_written;
}

void SessionStore::writeLoop() {
  std::unique_lock lock(m_mutex);
  while (true) {
    m_ready.wait(lock, [this] { return m_pending || m_stopping; });
    if (!m_pending) {
      return;
    }
    auto data = std::move(*m_pending);
    m_pending.reset();
    m_writing = true;
    lock.unlock();
    bool written = false;
    try {
      const auto json = snapshot(data).dump(-1, ' ', false, Json::error_handler_t::replace);
      GError* error = nullptr;
      written = g_file_set_contents_full(m_path.c_str(), json.data(), json.size(),
          static_cast<GFileSetContentsFlags>(G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE), 0600, &error);
      if (error) {
        g_printerr("lucarne: could not save the session: %s\n", error->message);
        g_error_free(error);
      }
    } catch (const std::exception& exception) {
      g_printerr("lucarne: could not save the session: %s\n", exception.what());
    }
    lock.lock();
    m_written = written;
    m_writing = false;
    m_ready.notify_all();
  }
}

} // namespace lucarne
