#include "app/main_loop.h"
#include "noctalia_corners.h"
#include "clipboard.h"
#include "core/application_identity.h"
#include "core/files/resource_paths.h"
#include "core/input/key_symbols.h"
#include "core/input/keybind_matcher.h"
#include "core/log.h"
#include "editor.h"
#include "event_loop/deferred_call_poll_source.h"
#include "event_loop/glib_poll_source.h"
#include "event_loop/timer_poll_source.h"
#include "lucarne_config.h"
#include "palette.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "render/text/system_font.h"
#include "ui/controls/input.h"
#include "ui/palette_file.h"
#include "wayland/key_repeat_poll_source.h"
#include "wayland/text_input_service.h"
#include "wayland/wayland_connection.h"

#include <clocale>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <print>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

int main(int argc, char** argv) {
  const std::string_view argument = argc > 1 ? argv[1] : "";
  if (argc == 2 && argument == "--help") {
    std::println("Usage: lucarne [--] [FILE...]\nEdit local UTF-8 text files on Wayland.");
    return EXIT_SUCCESS;
  }
  if (argc == 2 && argument == "--version") {
    std::println("Lucarne {}", LUCARNE_VERSION);
    return EXIT_SUCCESS;
  }
  const int firstPath = argument == "--" ? 2 : 1;
  try {
    std::vector<fs::path> files;
    for (int i = firstPath; i < argc; ++i) {
      if (firstPath == 1 && std::string_view(argv[i]).starts_with('-')) {
        std::println(stderr, "Usage: lucarne [--] [FILE...]");
        return EXIT_FAILURE;
      }
      files.push_back(fs::absolute(argv[i]));
    }
    std::setlocale(LC_CTYPE, "");
    std::signal(SIGPIPE, SIG_IGN);
    g_set_prgname(LUCARNE_APP_ID);
    g_set_application_name("Lucarne");
    const std::unique_ptr<GApplication, decltype(&g_object_unref)> app(
        g_application_new(LUCARNE_APP_ID, G_APPLICATION_HANDLES_OPEN), g_object_unref);
    GError* registrationError = nullptr;
    const bool registered = g_application_register(app.get(), nullptr, &registrationError);
    if (registrationError) {
      std::println(stderr, "lucarne: {}", registrationError->message);
      g_error_free(registrationError);
    }
    if (registered && g_application_get_is_remote(app.get())) {
      if (files.empty()) {
        g_application_activate(app.get());
      } else {
        std::vector<GFile*> locations;
        locations.reserve(files.size());
        for (const auto& path : files) {
          locations.push_back(g_file_new_for_path(path.c_str()));
        }
        g_application_open(app.get(), locations.data(), static_cast<int>(locations.size()), "");
        for (auto* location : locations) {
          g_object_unref(location);
        }
      }
      if (auto* bus = g_application_get_dbus_connection(app.get())) {
        g_dbus_connection_flush_sync(bus, nullptr, nullptr);
      }
      return EXIT_SUCCESS;
    }
    setApplicationIdentity({.name = "lucarne", .envPrefix = "LUCARNE"});
    initLogLevelFromEnvironment();

    const auto bin = fs::read_symlink("/proc/self/exe").parent_path();
    auto assets = fs::path(LUCARNE_INSTALL_ASSETS_DIR);
    for (const auto& candidate : {bin / "assets", bin.parent_path() / "share/lucarne/assets"}) {
      if (fs::is_regular_file(candidate / "fonts/noctalia-tabler.ttf")
          && fs::is_regular_file(candidate / "fonts/tabler.json")) {
        assets = candidate;
        break;
      }
    }
    paths::setAssetRoots({.application = assets, .library = assets});
    KeybindMatcher::setMatcher(KeybindAction::Validate, [](std::uint32_t sym, std::uint32_t modifiers) {
      return modifiers == 0 && KeySymbol::isEnterOrSpace(sym);
    });
    KeybindMatcher::setMatcher(KeybindAction::Cancel, [](std::uint32_t sym, std::uint32_t modifiers) {
      return modifiers == 0 && sym == XKB_KEY_Escape;
    });
    KeybindMatcher::setMatcher(KeybindAction::Up, [](std::uint32_t sym, std::uint32_t modifiers) {
      return modifiers == 0 && KeySymbol::isUp(sym);
    });
    KeybindMatcher::setMatcher(KeybindAction::Down, [](std::uint32_t sym, std::uint32_t modifiers) {
      return modifiers == 0 && KeySymbol::isDown(sym);
    });
    Input::setValidateKeyMatcher([](std::uint32_t sym, std::uint32_t modifiers) {
      return modifiers == 0 && KeySymbol::isEnter(sym);
    });

    GlibPollSource glib;
    noctalia::CornerWatcher corners;
    setPalette(luciole::defaultPalette(luciole::ColorScheme::Dark));
    const char* fixture = std::getenv("LUCARNE_USE_LUCIOLE_PALETTE");
    const bool forceLuciole = fixture && std::string_view(fixture) == "1";
    lucarne::PaletteWatcher palette(
        forceLuciole ? luciole::palettePath() : fs::path(g_get_user_config_dir()) / "lucarne/colors.toml",
        forceLuciole ? fs::path{} : luciole::palettePath());

    TextInputService textInput;
    WaylandConnection connection;
    auto& clipboard = connection.extension<lucarne::Clipboard>();
    if (!connection.connect()) {
      throw std::runtime_error("could not connect to Wayland: " + connection.describeDisplayError());
    }
    connection.setTextInputService(&textInput);
    clipboard.start();
    Input::setTextClipboard(&clipboard);
    struct ClipboardBinding {
      ~ClipboardBinding() { Input::setTextClipboard(nullptr); }
    } clipboardBinding;

    GlSharedContext graphics;
    graphics.initialize(connection.display());
    RenderContext renderer;
    renderer.initialize(graphics);
    text::refreshSystemFont();
    renderer.setTextFontFamily(text::resolveFontFamily(""));
    renderer.setTextScale(text::currentSystemFont().textScale(Style::fontSizeBody));

    lucarne::Editor editor(connection, renderer, textInput, std::move(files));
    const auto openSignal = g_signal_connect(app.get(), "open", G_CALLBACK((+[](
        GApplication*, GFile** locations, int count, const char*, gpointer data) {
      std::vector<fs::path> paths;
      for (int i = 0; i < count; ++i) {
        const std::unique_ptr<char, decltype(&g_free)> path(g_file_get_path(locations[i]), g_free);
        if (path) {
          paths.emplace_back(path.get());
        }
      }
      static_cast<lucarne::Editor*>(data)->openPaths(std::move(paths));
    })), &editor);
    const auto activateSignal = g_signal_connect(app.get(), "activate", G_CALLBACK(+[](GApplication*, gpointer data) {
      static_cast<lucarne::Editor*>(data)->openPaths({});
    }), &editor);
    TimerPollSource timers;
    DeferredCallPollSource deferred;
    KeyRepeatPollSource repeat(connection);
    MainLoop loop(connection, {&glib, &timers, &deferred, &repeat}, [&editor] { return editor.running(); });
    loop.run();
    g_signal_handler_disconnect(app.get(), openSignal);
    g_signal_handler_disconnect(app.get(), activateSignal);
  } catch (const std::exception& error) {
    std::println(stderr, "lucarne: {}", error.what());
    return EXIT_FAILURE;
  }
}
