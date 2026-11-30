#include "palette.h"

#include "ui/palette_file.h"

#include <print>

namespace lucarne {

PaletteWatcher::PaletteWatcher(std::filesystem::path path, std::filesystem::path fallback)
    : m_sources{Source{std::move(path), {}}, Source{std::move(fallback), {}}} {
  reload();
}

PaletteWatcher::~PaletteWatcher() {
  if (m_reload) {
    g_source_remove(m_reload);
  }
  for (auto& source : m_sources) {
    g_clear_object(&source.monitor);
  }
}

void PaletteWatcher::reload() {
  for (auto& source : m_sources) {
    if (source.path.empty()) {
      continue;
    }
    auto folder = source.path.parent_path();
    std::error_code error;
    while (!std::filesystem::is_directory(folder, error) && folder.has_relative_path()) {
      folder = folder.parent_path();
    }
    if (folder == source.folder && source.monitor) {
      continue;
    }
    g_clear_object(&source.monitor);
    source.folder = std::move(folder);
    auto* directory = g_file_new_for_path(source.folder.c_str());
    source.monitor = g_file_monitor_directory(directory, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    g_object_unref(directory);
    if (source.monitor) {
      g_signal_connect(source.monitor, "changed", G_CALLBACK(+[](
          GFileMonitor* monitor, GFile* file, GFile* other, GFileMonitorEvent, gpointer data) {
        auto& self = *static_cast<PaletteWatcher*>(data);
        bool relevant = false;
        for (const auto& source : self.m_sources) {
          if (source.monitor != monitor) {
            continue;
          }
          auto* target = g_file_new_for_path(source.path.c_str());
          relevant = source.folder != source.path.parent_path() || g_file_equal(file, target)
              || (other && g_file_equal(other, target));
          g_object_unref(target);
        }
        if (relevant) {
          if (self.m_reload) {
            g_source_remove(self.m_reload);
          }
          self.m_reload = g_timeout_add(120, +[](gpointer watcher) -> gboolean {
            auto& self = *static_cast<PaletteWatcher*>(watcher);
            self.m_reload = 0;
            self.reload();
            return G_SOURCE_REMOVE;
          }, &self);
        }
      }), this);
    }
  }
  std::error_code error;
  const auto& preferred = m_sources[0].path;
  const auto& fallback = m_sources[1].path;
  const auto& path = !fallback.empty() && !std::filesystem::exists(preferred, error) && !error ? fallback : preferred;
  const auto palette = luciole::loadPalette(path, luciole::ColorScheme::Auto);
  if (palette) {
    setPalette(*palette);
  } else {
    std::println(stderr, "lucarne: {}", palette.error());
  }
}

} // namespace lucarne
