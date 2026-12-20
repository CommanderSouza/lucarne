#include "document.h"

#include <cstdlib>
#include <fstream>
#include <glib.h>
#include <iterator>
#include <print>
#include <stdexcept>
#include <sys/stat.h>

namespace fs = std::filesystem;
using lucarne::readDocument;
using lucarne::saveDocument;

namespace {
void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void write(const fs::path& path, std::string_view bytes) {
  std::ofstream file(path, std::ios::binary);
  file.exceptions(std::ios::badbit | std::ios::failbit);
  file.write(bytes.data(), bytes.size());
  file.close();
}

std::string read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}

struct ScratchDirectory {
  fs::path path;
  ScratchDirectory() {
    char* tmp = g_dir_make_tmp("lucarne-test-XXXXXX", nullptr);
    require(tmp != nullptr, "Could not create scratch directory");
    path = tmp;
    g_free(tmp);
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
    const auto file = scratch.path / "sample.txt";
    const auto link = scratch.path / "link.txt";
    const auto copy = scratch.path / "copy.txt";
    for (const std::string_view bytes : {"", "\xEF\xBB\xBF", "one\r\ntwo\r\n", "one\rtwo\r", "one\ntwo\n",
                                        "\xEF\xBB\xBF" "Cafe\u0301\r\n日本語\nlast line"}) {
      write(file, bytes);
      const auto doc = readDocument(file);
      require(doc.has_value(), "Valid UTF-8 file rejected");
      const auto saved = saveDocument(file, doc->text, doc->bom, file, doc->version, {});
      require(saved.has_value(), "Round-trip save failed");
      require(read(file) == bytes, "Round-trip changed BOM or line endings");
      require(saveDocument(file, doc->text, doc->bom, file, *saved, {}).has_value(),
              "The new saved version did not allow a second save");
    }

    fs::create_symlink(file, link);
    auto doc = readDocument(link);
    require(doc.has_value(), "Symlink open failed");
    require(saveDocument(link, "edit", false, link, doc->version, {}).has_value(),
            "Save through a symlink failed");
    require(fs::is_symlink(link) && read(file) == "edit", "Saving replaced the symlink instead of its target");

    doc = readDocument(file);
    write(file, "disk");
    require(!saveDocument(file, "mine", false, file, doc->version, {}), "External modification was overwritten");
    require(!saveDocument(link, "mine", false, file, doc->version, {}), "External modification was overwritten via alias");
    require(read(file) == "disk", "External content was changed");

    require(saveDocument(copy, "draft", false, file, doc->version, {}).has_value(), "Save As to new path failed");
    const auto existing = saveDocument(copy, "draft 2", false, file, doc->version, {});
    require(!existing && existing.error().existingTarget.has_value(), "Existing destination did not need approval");
    write(copy, "another change");
    require(!saveDocument(copy, "draft 2", false, file, doc->version, existing.error().existingTarget),
            "Old approval allowed an overwrite");
    const auto latest = readDocument(copy);
    require(saveDocument(copy, "draft 2", false, file, doc->version, latest->version).has_value(),
            "Confirmed replacement failed");
    require(read(copy) == "draft 2", "Confirmed replacement saved incorrect text");

    // A new file gets the usual permissions, not the private ones of a temporary file.
    umask(022);
    const auto fresh = scratch.path / "fresh.txt";
    require(saveDocument(fresh, "new", false, {}, {}, {}).has_value(), "Saving a new file failed");
    struct stat freshInfo {};
    require(stat(fresh.c_str(), &freshInfo) == 0 && (freshInfo.st_mode & 0777) == 0644,
            "A new file did not get 0666 less the umask");
    // An existing file keeps its own permissions.
    chmod(fresh.c_str(), 0640);
    auto opened = readDocument(fresh);
    require(saveDocument(fresh, "again", false, fresh, opened->version, {}).has_value(), "Resave failed");
    require(stat(fresh.c_str(), &freshInfo) == 0 && (freshInfo.st_mode & 0777) == 0640,
            "Saving changed the file's permissions");

    // A file deleted on disk is reported as missing, and can be saved again as a new file.
    opened = readDocument(fresh);
    fs::remove(fresh);
    const auto gone = saveDocument(fresh, "kept", false, fresh, opened->version, {});
    require(!gone && gone.error().missing, "A deleted file was not reported as missing");
    require(!fs::exists(fresh), "Saving over a deleted file's old version created it");
    require(saveDocument(fresh, "kept", false, {}, {}, {}).has_value() && read(fresh) == "kept",
            "Saving a deleted file again failed");
    // A file changed on disk is not reported as missing.
    opened = readDocument(fresh);
    write(fresh, "changed elsewhere");
    const auto changed = saveDocument(fresh, "mine", false, fresh, opened->version, {});
    require(!changed && !changed.error().missing, "A changed file was reported as missing");

    for (const auto& bytes : {std::string("\xFF\xFE"), std::string("a\0b", 3),
                              std::string(lucarne::maxFileBytes + 1, 'x')}) {
      write(file, bytes);
      require(!readDocument(file), "Unsupported file was accepted");
    }
    // The size limit: 8 MiB opens, with or without a byte order mark; a byte more is refused by name.
    require(lucarne::maxFileBytes == 8 * 1024 * 1024, "Unexpected size limit");
    write(file, std::string(lucarne::maxFileBytes, 'x'));
    require(readDocument(file).has_value(), "A file at the size limit was refused");
    write(file, "\xEF\xBB\xBF" + std::string(lucarne::maxFileBytes, 'x'));
    require(readDocument(file).has_value(), "A file at the limit with a byte order mark was refused");
    write(file, std::string(lucarne::maxFileBytes + 1, 'x'));
    require(readDocument(file).error() == "Lucarne opens files up to 8 MiB.", "Unclear message for a large file");
  } catch (const std::exception& error) {
    std::println(stderr, "{}", error.what());
    return EXIT_FAILURE;
  }
}
