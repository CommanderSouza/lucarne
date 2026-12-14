#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace lucarne {

// The toolkit lays out the entire document on each edit.
inline constexpr std::size_t maxFileBytes = 256 * 1024;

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
};

// The file's current metadata, when it differs from the version Lucarne last read or wrote.
// Empty when the file is unchanged or cannot be reached.
std::optional<struct stat> changedOnDisk(const FileVersion& version);
std::expected<Document, std::string> readDocument(const std::filesystem::path& path);
std::expected<FileVersion, SaveError> saveDocument(
    const std::filesystem::path& path, std::string_view text, bool bom,
    const std::filesystem::path& currentPath, const std::optional<FileVersion>& current,
    const std::optional<FileVersion>& approved);

} // namespace lucarne
