#pragma once

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <nlohmann/json.hpp>

namespace fabric::server::experience_artifacts
{
enum class Kind
{
  PromptAudit,
  GeneratedPlan
};

class FileDescriptor
{
public:
  explicit FileDescriptor(int descriptor)
  : descriptor_(descriptor)
  {
  }
  ~FileDescriptor()
  {
    if (descriptor_ >= 0) {
      ::close(descriptor_);
    }
  }
  FileDescriptor(const FileDescriptor &) = delete;
  FileDescriptor & operator=(const FileDescriptor &) = delete;
  int get() const
  {
    return descriptor_;
  }

private:
  int descriptor_;
};

inline bool validId(const std::string & id, Kind kind)
{
  if (id.empty() || id.size() > 255 || id == "." || id == "..") {
    return false;
  }
  for (const unsigned char character : id) {
    if (!std::isalnum(character) && character != '_' && character != '-' &&
      !(kind == Kind::PromptAudit && character == '.'))
    {
      return false;
    }
  }
  return kind != Kind::PromptAudit || (id.size() > 5 && id.compare(id.size() - 5, 5, ".json") == 0);
}

inline int openDirectory(const std::filesystem::path & path)
{
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (descriptor < 0) {
    throw std::runtime_error("Artifact directory is unavailable");
  }
  return descriptor;
}

inline std::vector<std::string> list(
  const std::filesystem::path & root, Kind kind,
  bool require_complete = false)
{
  const int descriptor = openDirectory(root);
  DIR * raw_directory = ::fdopendir(descriptor);
  if (!raw_directory) {
    ::close(descriptor);
    throw std::runtime_error("Artifact directory is unavailable");
  }
  std::unique_ptr<DIR, decltype(& closedir)> directory(raw_directory, closedir);
  std::vector<std::string> result;
  std::size_t visited = 0;
  errno = 0;
  while (const auto * entry = ::readdir(directory.get())) {
    const std::string id(entry->d_name);
    if (id == "." || id == "..") {
      continue;
    }
    if (++visited > 4096) {
      throw std::runtime_error("Artifact directory exceeds the listing limit");
    }
    struct stat status{};
    if (::fstatat(descriptor, id.c_str(), &status, AT_SYMLINK_NOFOLLOW) != 0) {
      if (require_complete) {
        throw std::runtime_error("Artifact entry changed during listing");
      }
      errno = 0;
      continue;
    }
    if (require_complete && S_ISLNK(status.st_mode)) {
      throw std::runtime_error("Complete export cannot include symbolic links");
    }
    if (!validId(id, kind)) {
      if (require_complete &&
        ((kind == Kind::PromptAudit && id.size() >= 5 && id.compare(id.size() - 5, 5,
          ".json") == 0) ||
        (kind == Kind::GeneratedPlan && S_ISDIR(status.st_mode)) ||
        (kind == Kind::GeneratedPlan && id == "generated_plans.json")))
      {
        throw std::runtime_error("Complete export contains an unsupported artifact path");
      }
      continue;
    }
    if (require_complete && kind == Kind::PromptAudit && !S_ISREG(status.st_mode)) {
      throw std::runtime_error("Complete export contains an unsupported prompt audit");
    }
    if (kind == Kind::PromptAudit && S_ISREG(status.st_mode)) {
      result.push_back(id);
    } else if (kind == Kind::GeneratedPlan && S_ISDIR(status.st_mode)) {
      FileDescriptor child(::openat(descriptor, id.c_str(),
          O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
      struct stat file_status{};
      if (child.get() < 0 && require_complete) {
        throw std::runtime_error("Artifact directory changed during listing");
      }
      if (child.get() >= 0 && ::fstatat(child.get(), "generated_plans.json", &file_status,
          AT_SYMLINK_NOFOLLOW) == 0)
      {
        if (S_ISREG(file_status.st_mode)) {
          result.push_back(id);
        } else if (require_complete) {
          throw std::runtime_error("Complete export contains an unsupported generated plan");
        }
      } else if (child.get() >= 0 && require_complete && errno != ENOENT) {
        throw std::runtime_error("Could not inspect generated plan artifact");
      }
      errno = 0;
    }
  }
  if (errno != 0) {
    throw std::runtime_error("Could not read artifact directory");
  }
  std::sort(result.begin(), result.end());
  return result;
}

inline std::string read(const std::filesystem::path & root, Kind kind, const std::string & id)
{
  if (!validId(id, kind)) {
    throw std::invalid_argument("Invalid artifact ID");
  }
  FileDescriptor directory(openDirectory(root));
  FileDescriptor child(kind == Kind::GeneratedPlan ? ::openat(directory.get(), id.c_str(),
      O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW) : -1);
  if (kind == Kind::GeneratedPlan && child.get() < 0) {
    throw std::runtime_error("Artifact is unavailable");
  }
  const int parent = kind == Kind::GeneratedPlan ? child.get() : directory.get();
  const char * name = kind == Kind::GeneratedPlan ? "generated_plans.json" : id.c_str();
  FileDescriptor file(::openat(parent, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
  struct stat before{};
  if (file.get() < 0 || ::fstat(file.get(), &before) != 0 || !S_ISREG(before.st_mode)) {
    throw std::runtime_error("Artifact is unavailable");
  }
  if (before.st_size < 0 || before.st_size > 1024 * 1024) {
    throw std::runtime_error("Artifact exceeds the size limit");
  }
  std::string content(static_cast<std::size_t>(before.st_size), '\0');
  std::size_t offset = 0;
  while (offset < content.size()) {
    const auto count = ::read(file.get(), content.data() + offset, content.size() - offset);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      throw std::runtime_error("Artifact changed during reading");
    }
    offset += static_cast<std::size_t>(count);
  }
  struct stat after{};
  if (::fstat(file.get(),
      &after) != 0 || before.st_size != after.st_size ||
    before.st_mtim.tv_sec != after.st_mtim.tv_sec ||
    before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
    before.st_ctim.tv_sec != after.st_ctim.tv_sec ||
    before.st_ctim.tv_nsec != after.st_ctim.tv_nsec)
  {
    throw std::runtime_error("Artifact changed during reading");
  }
  const auto document = nlohmann::json::parse(content, nullptr, false);
  if (document.is_discarded() || !document.is_object()) {
    throw std::runtime_error("Artifact is incomplete or invalid JSON");
  }
  return content;
}
}  // namespace fabric::server::experience_artifacts
