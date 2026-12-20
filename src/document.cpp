#include "document.h"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <glib.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace lucarne {
namespace {
constexpr std::string_view utf8Bom = "\xEF\xBB\xBF";
constexpr auto changed = "The file changed on disk. Use Save As to keep your edited copy.";

struct FileDescriptor {
  int fd;
  ~FileDescriptor() { if (fd >= 0) close(fd); }
  FileDescriptor(const FileDescriptor&) = delete;
  FileDescriptor& operator=(const FileDescriptor&) = delete;
  explicit FileDescriptor(int value) : fd(value) {}
};

struct TemporaryFile {
  const char* name;
  ~TemporaryFile() { if (name) unlink(name); }
};

std::string systemError() { return std::strerror(errno); }

bool sameTime(const timespec& a, const timespec& b) {
  return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

bool sameVersion(const struct stat& a, const struct stat& b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size
      && sameTime(a.st_mtim, b.st_mtim) && sameTime(a.st_ctim, b.st_ctim);
}

bool stillCurrent(const fs::path& path, const FileVersion& expected) {
  std::error_code error;
  struct stat latest {};
  return fs::canonical(path, error) == expected.target && !error
      && stat(expected.target.c_str(), &latest) == 0 && sameVersion(expected.metadata, latest);
}

// The permissions a new file gets: 0666 less the process umask, read without changing it
// (umask() itself is not safe to call from the saving thread).
mode_t newFileMode() {
  mode_t mask = 022;
  if (FILE* status = fopen("/proc/self/status", "re")) {
    char line[256];
    while (fgets(line, sizeof line, status)) {
      unsigned int value = 0;
      if (std::sscanf(line, "Umask: %o", &value) == 1) {
        mask = static_cast<mode_t>(value & 0777);
        break;
      }
    }
    fclose(status);
  }
  return 0666 & ~mask;
}

// Makes a rename in `folder` survive a crash. Failure only loses that guarantee.
void syncFolder(const fs::path& folder) {
  FileDescriptor directory(open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (directory.fd >= 0) {
    fsync(directory.fd);
  }
}

bool writeAll(int fd, std::string_view bytes) {
  while (!bytes.empty()) {
    const auto count = write(fd, bytes.data(), bytes.size());
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return false;
    }
    bytes.remove_prefix(static_cast<std::size_t>(count));
  }
  return true;
}
} // namespace

std::optional<struct stat> changedOnDisk(const FileVersion& version) {
  struct stat latest {};
  if (stat(version.target.c_str(), &latest) != 0 || !S_ISREG(latest.st_mode) || sameVersion(version.metadata, latest)) {
    return std::nullopt;
  }
  return latest;
}

std::expected<Document, std::string> readDocument(const fs::path& path) {
  std::error_code error;
  const auto target = fs::canonical(path, error);
  if (error) {
    return std::unexpected(error.message());
  }
  FileVersion version{.target = target};
  FileDescriptor file(open(target.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW));
  if (file.fd < 0 || fstat(file.fd, &version.metadata) < 0) {
    return std::unexpected(systemError());
  }
  if (!S_ISREG(version.metadata.st_mode)) {
    return std::unexpected("Choose a regular text file.");
  }
  const auto tooLarge = std::format("Lucarne opens files up to {} MiB.", maxFileBytes / (1024 * 1024));
  if (version.metadata.st_size > static_cast<off_t>(maxFileBytes + utf8Bom.size())) {
    return std::unexpected(tooLarge);
  }
  std::string text;
  text.reserve(static_cast<std::size_t>(version.metadata.st_size));
  std::array<char, 8192> buffer;
  for (;;) {
    const auto count = read(file.fd, buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count < 0) {
      return std::unexpected(systemError());
    }
    if (count == 0) {
      break;
    }
    text.append(buffer.data(), static_cast<std::size_t>(count));
    if (text.size() > maxFileBytes + utf8Bom.size()) {
      return std::unexpected(tooLarge);
    }
  }
  if (!stillCurrent(path, version)) {
    return std::unexpected("The file changed while it was being opened. Try opening it again.");
  }
  const bool bom = text.starts_with(utf8Bom);
  if (bom) {
    text.erase(0, utf8Bom.size());
  }
  if (text.size() > maxFileBytes) {
    return std::unexpected(tooLarge);
  }
  if (!g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr)) {
    return std::unexpected("This is not a UTF-8 text file, or it contains NUL bytes.");
  }
  std::string ending = "\n";
  if (const auto first = text.find_first_of("\r\n"); first != std::string::npos && text[first] == '\r') {
    ending = first + 1 < text.size() && text[first + 1] == '\n' ? "\r\n" : "\r";
  }
  return Document{path, std::move(version), std::move(text), std::move(ending), bom};
}

std::expected<FileVersion, SaveError> saveDocument(
    const fs::path& path, std::string_view text, bool bom,
    const fs::path& currentPath, const std::optional<FileVersion>& current,
    const std::optional<FileVersion>& approved) {
  const auto fail = [](std::string message) { return std::unexpected(SaveError{std::move(message), {}}); };
  std::error_code error;
  auto target = fs::canonical(path, error);
  const FileVersion* expected = nullptr;
  if (approved) {
    expected = &*approved;
  } else if (current && (path == currentPath || (!error && target == current->target))) {
    expected = &*current;
  }
  if (expected && !stillCurrent(path, *expected)) {
    std::error_code gone;
    if (!approved && fs::symlink_status(path, gone).type() == fs::file_type::not_found) {
      return std::unexpected(SaveError{"The file was deleted or moved by another program.", {}, true});
    }
    return fail(changed);
  }
  if (error) {
    if (error != std::errc::no_such_file_or_directory) {
      return fail(error.message());
    }
    auto parent = fs::canonical(path.parent_path(), error);
    if (error) {
      return fail(error.message());
    }
    target = parent / path.filename();
  } else if (!expected) {
    FileVersion existing{.target = target};
    if (stat(target.c_str(), &existing.metadata) < 0) {
      return fail(systemError());
    }
    if (!S_ISREG(existing.metadata.st_mode)) {
      return fail("The destination is not a regular file.");
    }
    return std::unexpected(SaveError{"A file already exists at this location.", std::move(existing)});
  }

  if (expected) {
    // Check write permission without truncating the original.
    FileDescriptor original(open(target.c_str(), O_WRONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW));
    if (original.fd < 0) {
      return fail(systemError());
    }
  }
  const auto pattern = (target.parent_path() / ".lucarne-save-XXXXXX").string();
  std::vector<char> temporaryName(pattern.begin(), pattern.end());
  temporaryName.push_back('\0');
  FileDescriptor temporary(mkostemp(temporaryName.data(), O_CLOEXEC));
  if (temporary.fd < 0) {
    return fail(systemError());
  }
  TemporaryFile cleanup{temporaryName.data()};
  if ((bom && !writeAll(temporary.fd, utf8Bom)) || !writeAll(temporary.fd, text)
      || fchmod(temporary.fd, expected ? expected->metadata.st_mode & 0777 : newFileMode()) < 0
      || fsync(temporary.fd) < 0) {
    return fail(systemError());
  }

  if (expected) {
    // Recheck after writing the temporary file, immediately before replacement.
    if (!stillCurrent(path, *expected)) {
      return fail(changed);
    }
    if (rename(temporaryName.data(), target.c_str()) < 0) {
      return fail(systemError());
    }
  } else if (renameat2(AT_FDCWD, temporaryName.data(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) < 0) {
    return fail(errno == EEXIST ? "The destination appeared while saving. Choose Save As again." : systemError());
  }
  cleanup.name = nullptr;
  syncFolder(target.parent_path());
  FileVersion saved{.target = std::move(target)};
  if (fstat(temporary.fd, &saved.metadata) < 0) {
    return fail(systemError());
  }
  return saved;
}

} // namespace lucarne
