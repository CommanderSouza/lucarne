#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace lucarne {

// Larger files are refused. The editor lays out only the rows on screen, but each edit still
// compares and copies the whole text, which stays quick up to this size.
inline constexpr std::size_t maxFileBytes = 8 * 1024 * 1024;

struct FileVersion {
  std::filesystem::path target;
  struct stat metadata {};
};

struct Document {
  std::filesystem::path path;
  std::optional<FileVersion> version;
  std::string text;
  std::string lineEnding = "\n";
  bool bom = false;
};

struct SaveError {
  std::string message;
  std::optional<FileVersion> existingTarget;
  // The file this document was read from is gone: deleted, or moved away by another program.
  bool missing = false;
};

// Saving the document over `current` checks that nobody changed the file since; with no
// `current`, the destination must not exist yet unless `approved` names the version to replace.
// The file's current metadata, when it differs from the version Lucarne last read or wrote.
// Empty when the file is unchanged or cannot be reached.
std::optional<struct stat> changedOnDisk(const FileVersion& version);
std::expected<Document, std::string> readDocument(const std::filesystem::path& path);
std::expected<FileVersion, SaveError> saveDocument(
    const std::filesystem::path& path, std::string_view text, bool bom,
    const std::filesystem::path& currentPath, const std::optional<FileVersion>& current,
    const std::optional<FileVersion>& approved);

} // namespace lucarne
