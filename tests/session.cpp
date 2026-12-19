#include "session.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <glib.h>
#include <memory>
#include <print>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace lucarne;

namespace {
void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

struct ScratchDirectory {
  fs::path path;
  ScratchDirectory() {
    const std::unique_ptr<char, decltype(&g_free)> name(g_dir_make_tmp("lucarne-session-XXXXXX", nullptr), g_free);
    require(name != nullptr, "Could not create scratch directory");
    path = name.get();
  }
  ~ScratchDirectory() {
    std::error_code error;
    fs::remove_all(path, error);
  }
};
} // namespace

int main() {
  try {
    ScratchDirectory scratch;
    g_setenv("XDG_STATE_HOME", scratch.path.c_str(), TRUE);
    const auto path = scratch.path / "notes.md";
    const std::string saved = "# Notes\r\n";
    std::ofstream(path, std::ios::binary) << saved;
    auto loaded = readDocument(path);
    require(loaded.has_value(), "Could not open fixture");
    auto document = std::move(*loaded);
    document.text += "Unsaved";
    SessionData latest;
    latest.tabs.resize(3);
    latest.tabs[0].document = std::move(document);
    latest.tabs[0].savedText = saved;
    latest.tabs[0].options.tabWidth = 8;
    latest.tabs[0].cursor = 5;
    latest.tabs[0].anchor = 1;
    latest.tabs[0].scrollY = 15;
    latest.tabs[1].document.text = "Café — draft";
    latest.tabs[1].name = "todo";
    latest.tabs[1].untitled = 1;
    latest.tabs[2].name = "draft";
    latest.tabs[2].untitled = 2;
    latest.recent.push_back(path);
    latest.view.wrap = false;
    latest.view.font = "DejaVu Sans Mono";
    latest.selected = 1;
    {
      SessionStore session;
      session.queue({});
      session.queue(latest);
      require(session.flush(), "Could not persist session");
    }
    const auto statePath = scratch.path / "lucarne/session.json";
    const auto mode = fs::status(statePath).permissions();
    require((mode & fs::perms::all) == (fs::perms::owner_read | fs::perms::owner_write),
            "Session containing drafts is not private");
    std::ofstream(path, std::ios::binary) << "External edit";
    const auto restored = SessionStore().load();
    require(restored.tabs.size() == 3 && restored.selected == 1, "Tab order or selection was lost");
    const auto& named = restored.tabs[0];
    require(named.dirty() && named.document.text == saved + "Unsaved" && named.document.lineEnding == "\r\n",
            "Named draft or line endings were lost");
    require(named.cursor == 5 && named.anchor == 1 && named.scrollY == 15 && named.options.tabWidth == 8,
            "Caret, viewport, or document options were lost");
    require(restored.tabs[1].dirty() && restored.tabs[1].document.text == "Café — draft"
            && restored.tabs[1].document.path.empty(), "Untitled draft was lost");
    require(restored.tabs[1].name == "todo" && restored.tabs[1].untitled == 1, "Tab name was lost");
    require(!restored.tabs[2].dirty() && restored.tabs[2].document.text.empty() && restored.tabs[2].name == "draft",
            "Empty named tab was lost");
    require(!restored.view.wrap && restored.view.font == latest.view.font && restored.recent == latest.recent,
            "View preferences or recent files were lost");
    require(!saveDocument(path, named.document.text, false, path, named.document.version, {}),
            "Restoring a draft allowed overwriting an external edit");

    // A damaged entry costs only itself, and the file is kept before it is written over.
    {
      std::ifstream in(statePath, std::ios::binary);
      std::string json{std::istreambuf_iterator<char>(in), {}};
      const auto second = json.find("\"path\"", json.find("\"path\"") + 1);
      require(second != std::string::npos, "Fixture has fewer tabs than expected");
      json.replace(second, 6, "\"path\":7,\"x\"");
      std::ofstream(statePath, std::ios::binary | std::ios::trunc) << json;
      const auto partial = SessionStore().load();
      require(partial.tabs.size() == 2 && partial.tabs[1].name == "draft", "One bad tab lost the others");
      require(!partial.view.wrap && partial.recent == latest.recent, "One bad tab lost the preferences");
      require(partial.damagedCopy == scratch.path / "lucarne/session.damaged.json"
              && fs::file_size(partial.damagedCopy) == json.size(), "The damaged session was not kept");
      std::ofstream(statePath, std::ios::binary | std::ios::trunc) << "{\"version\":1,\"tabs\":[";
      require(!SessionStore().load().damagedCopy.empty(), "A cut-off session was not kept");
    }
  } catch (const std::exception& error) {
    std::println(stderr, "{}", error.what());
    return EXIT_FAILURE;
  }
}
