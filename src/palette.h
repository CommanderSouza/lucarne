#pragma once

#include <filesystem>
#include <array>
#include <gio/gio.h>

namespace lucarne {

class PaletteWatcher {
public:
  explicit PaletteWatcher(std::filesystem::path path, std::filesystem::path fallback = {});
  ~PaletteWatcher();
  PaletteWatcher(const PaletteWatcher&) = delete;
  PaletteWatcher& operator=(const PaletteWatcher&) = delete;

private:
  void reload();
  struct Source {
    std::filesystem::path path;
    std::filesystem::path folder;
    GFileMonitor* monitor = nullptr;
  };
  std::array<Source, 2> m_sources;
  guint m_reload = 0;
};

} // namespace lucarne
