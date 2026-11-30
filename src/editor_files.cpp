#include "editor.h"

#include "ui/controls/box.h"
#include "ui/controls/input.h"
#include "wayland/wayland_connection.h"
#include <algorithm>
#include <libportal/portal.h>
#include <utility>

namespace fs = std::filesystem;

namespace lucarne {

template<class Work, class Done>
void Editor::startJob(Work work, Done done) {
  struct Job {
    Editor* editor;
    std::weak_ptr<int> lifetime;
    Work work;
    Done done;
    std::optional<decltype(work())> result;
  };
  m_working = true;
  sync();
  auto* task = g_task_new(nullptr, nullptr, +[](GObject*, GAsyncResult* result, gpointer) {
    auto* job = static_cast<Job*>(g_task_get_task_data(G_TASK(result)));
    if (job->lifetime.expired()) {
      return;
    }
    auto& editor = *job->editor;
    editor.m_working = false;
    editor.m_opening = false;
    GError* error = nullptr;
    if (g_task_propagate_boolean(G_TASK(result), &error)) {
      job->done(std::move(*job->result));
    } else {
      editor.setStatus(error->message, true);
      editor.m_afterSave.reset();
      g_clear_error(&error);
    }
    editor.sync();
    editor.drainOpenFiles();
  }, nullptr);
  g_task_set_task_data(task, new Job{this, m_lifetime, std::move(work), std::move(done), {}},
                       +[](gpointer data) { delete static_cast<Job*>(data); });
  g_task_run_in_thread(task, +[](GTask* task, gpointer, gpointer data, GCancellable*) {
    auto& job = *static_cast<Job*>(data);
    try {
      job.result.emplace(job.work());
      g_task_return_boolean(task, true);
    } catch (const std::exception& error) {
      g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", error.what());
    }
  });
  g_object_unref(task);
}

void Editor::restoreSession() {
  m_opening = true;
  startJob([session = m_session] {
    try {
      return session->load();
    } catch (const std::exception& error) {
      g_printerr("lucarne: session restore failed: %s\n", error.what());
      return SessionData{};
    }
  }, [this](SessionData saved) {
    m_view = std::move(saved.view);
    m_recent = std::move(saved.recent);
    if (!saved.tabs.empty()) {
      m_dispatcher.setFocus(nullptr);
      m_tabClip->removeChild(tab().labelBox);
      m_editorLayer->removeChild(m_editor);
      m_tabs.clear();
      m_editor = nullptr;
      for (auto& state : saved.tabs) {
        addTab(std::move(state));
      }
    } else {
      configureTab(tab());
    }
    m_sessionReady = true;
    selectTab(std::min(saved.selected, m_tabs.size() - 1));
  });
}

void Editor::openPaths(std::vector<fs::path> paths) {
  if (m_sessionReady && m_connection.lastKeyboardSurface() != m_surface.wlSurface()) {
    m_connection.activateSurface(m_surface.wlSurface());
  }
  for (auto& path : paths) {
    m_openQueue.push_back(std::move(path));
  }
  drainOpenFiles();
}

void Editor::drainOpenFiles() {
  if (!m_sessionReady || m_working || m_chooser || m_dialogShade->visible()) {
    return;
  }
  while (!m_openQueue.empty() && !m_working) {
    auto path = std::move(m_openQueue.front());
    m_openQueue.pop_front();
    openNow(std::move(path));
  }
}

void Editor::chooseFile(bool saveAs) {
  if (!m_portal) {
    GError* error = nullptr;
    m_portal = xdp_portal_initable_new(&error);
    if (!m_portal) {
      setStatus(error ? error->message : "The desktop file chooser is unavailable.", true);
      g_clear_error(&error);
      m_afterSave.reset();
      return;
    }
  }
  struct Selection {
    Editor* editor;
    std::weak_ptr<int> lifetime;
    bool save;
  };
  auto* selection = new Selection{this, m_lifetime, saveAs};
  m_chooser = g_cancellable_new();
  sync();
  const GAsyncReadyCallback finished = +[](GObject* portal, GAsyncResult* result, gpointer data) {
    const std::unique_ptr<Selection> selection(static_cast<Selection*>(data));
    GError* error = nullptr;
    const std::unique_ptr<GVariant, decltype(&g_variant_unref)> response(
        selection->save ? xdp_portal_save_file_finish(XDP_PORTAL(portal), result, &error)
                        : xdp_portal_open_file_finish(XDP_PORTAL(portal), result, &error), g_variant_unref);
    if (selection->lifetime.expired()) {
      g_clear_error(&error);
      return;
    }
    auto& editor = *selection->editor;
    g_clear_object(&editor.m_chooser);
    if (!response) {
      editor.m_afterSave.reset();
      if (error && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        editor.setStatus(error->message, true);
      }
      g_clear_error(&error);
      editor.sync();
      editor.drainOpenFiles();
      return;
    }
    const std::unique_ptr<GVariant, decltype(&g_variant_unref)> uris(
        g_variant_lookup_value(response.get(), "uris", G_VARIANT_TYPE_STRING_ARRAY), g_variant_unref);
    std::vector<fs::path> paths;
    for (gsize i = 0; uris && i < g_variant_n_children(uris.get()) && i < maxTabs; ++i) {
      const char* uri = nullptr;
      g_variant_get_child(uris.get(), i, "&s", &uri);
      const std::unique_ptr<char, decltype(&g_free)> path(g_filename_from_uri(uri, nullptr, nullptr), g_free);
      if (path) {
        paths.emplace_back(path.get());
      }
    }
    if (paths.empty()) {
      editor.m_afterSave.reset();
      editor.setStatus("Choose a local file.", true);
      editor.sync();
      editor.drainOpenFiles();
    } else if (selection->save) {
      editor.saveFile(std::move(paths.front()));
    } else {
      editor.openPaths(std::move(paths));
      editor.sync();
    }
  };
  if (saveAs) {
    const auto& document = tab().state.document;
    const auto folder = document.path.parent_path();
    std::string suggested = displayName(tab().state);
    if (document.path.empty()) {
      // Turn a tab name such as "todo" into "todo.txt"; keep an extension the user typed.
      std::ranges::replace(suggested, '/', '-');
      if (suggested.find('.') == std::string::npos) {
        suggested += ".txt";
      }
    }
    const std::unique_ptr<char, decltype(&g_free)> name(g_strdup(suggested.c_str()), g_free);
    xdp_portal_save_file(m_portal, nullptr, "Save Text File", name.get(), folder.empty() ? nullptr : folder.c_str(),
                         nullptr, nullptr, nullptr, nullptr, XDP_SAVE_FILE_FLAG_NONE, m_chooser, finished, selection);
  } else {
    // Text often has no extension or a MIME type other than text/plain.
    xdp_portal_open_file(m_portal, nullptr, "Open Text File", nullptr, nullptr, nullptr,
                         XDP_OPEN_FILE_FLAG_MULTIPLE, m_chooser, finished, selection);
  }
}

void Editor::openFile(fs::path path) {
  openPaths({std::move(path)});
}

void Editor::openNow(fs::path path) {
  std::error_code error;
  path = fs::absolute(path, error);
  if (error) {
    setStatus(error.message(), true);
    sync();
    return;
  }
  const auto existing = std::ranges::find_if(m_tabs, [&path](const auto& item) {
    return item->state.document.path == path;
  });
  if (existing != m_tabs.end()) {
    selectTab(existing - m_tabs.begin());
    remember(path);
    return;
  }
  if (m_tabs.size() >= maxTabs) {
    setStatus("Close a tab before opening another.", true);
    return;
  }
  m_opening = true;
  setStatus("Opening…");
  startJob([path = std::move(path)] { return readDocument(path); },
           [this](std::expected<Document, std::string> result) {
    if (result) {
      remember(result->path);
      const auto existing = std::ranges::find_if(m_tabs, [&result](const auto& item) {
        const auto& version = item->state.document.version;
        return version && version->target == result->version->target;
      });
      if (existing == m_tabs.end()) {
        setDocument(std::move(*result));
      } else {
        selectTab(existing - m_tabs.begin());
      }
      setStatus("");
    } else {
      setStatus("Could not open the file. " + result.error(), true);
    }
  });
}

void Editor::saveFile(fs::path path, std::optional<FileVersion> approved) {
  const auto& document = tab().state.document;
  if (path == document.path && !document.version) {
    m_afterSave.reset();
    setStatus("The original revision is unavailable. Use Save As to keep a copy.", true);
    sync();
    return;
  }
  const auto snapshot = std::make_shared<const std::string>(document.text);
  std::vector<fs::path> openTargets;
  for (const auto& item : m_tabs) {
    if (item.get() == &tab() || item->state.document.path.empty()) {
      continue;
    }
    if (item->state.document.path == path) {
      m_afterSave.reset();
      setStatus("This file is already open in another tab.", true);
      sync();
      return;
    }
    if (const auto& version = item->state.document.version) {
      openTargets.push_back(version->target);
    }
  }
  const bool bom = document.bom;
  setStatus("Saving…");
  startJob([path, snapshot, bom, currentPath = document.path, version = document.version,
            approved = std::move(approved), openTargets = std::move(openTargets)]
            -> std::expected<FileVersion, SaveError> {
    std::error_code error;
    const auto target = fs::canonical(path, error);
    if (!error && std::ranges::find(openTargets, target) != openTargets.end()) {
      return std::unexpected(SaveError{"This file is already open in another tab.", {}});
    }
    return saveDocument(path, *snapshot, bom, currentPath, version, approved);
  }, [this, path, snapshot, bom](std::expected<FileVersion, SaveError> result) mutable {
    if (!result) {
      if (result.error().existingTarget) {
        setStatus("");
        showDialog("Replace existing file?", "The selected file already exists.",
                   {}, {"Replace", [this, path, target = std::move(*result.error().existingTarget)] {
                     saveFile(path, target);
                   }});
      } else {
        m_afterSave.reset();
        setStatus("Could not save the file. " + result.error().message, true);
      }
      return;
    }
    tab().state.document.path = std::move(path);
    tab().state.document.version = std::move(*result);
    tab().state.savedText = *snapshot;
    tab().state.savedBom = bom;
    m_editor->refreshHighlight();
    remember(tab().state.document.path);
    updatePanel();
    setStatus(dirty() ? "Saved an earlier version. Unsaved changes remain." : "Saved");
    if (const auto continuation = std::exchange(m_afterSave, {})) {
      activate(*continuation);
    }
  });
}

} // namespace lucarne
