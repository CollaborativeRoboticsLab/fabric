#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace fabric::server::experience_export
{
class Job
{
public:
  Job(const std::filesystem::path& worker, const std::filesystem::path& database, const std::filesystem::path& audits = {},
      const std::filesystem::path& plans = {})
    : Job(worker, exportArguments(database, audits, plans), false, 52 * 1024 * 1024)
  {
  }

  Job(const std::filesystem::path& worker, const std::vector<std::string>& parameters, bool own_process_group, std::size_t max_bytes)
    : own_process_group_(own_process_group), max_bytes_(max_bytes), created_(std::chrono::steady_clock::now())
  {
    int descriptors[2];
    if (::pipe2(descriptors, O_CLOEXEC) != 0)
    {
      throw std::runtime_error("Cannot create Experience export pipe");
    }
    for (int index = 0; index < 2; ++index)
    {
      if (descriptors[index] <= STDERR_FILENO)
      {
        const int duplicate = ::fcntl(descriptors[index], F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        if (duplicate < 0)
        {
          ::close(descriptors[0]);
          ::close(descriptors[1]);
          throw std::runtime_error("Cannot create Experience export pipe");
        }
        ::close(descriptors[index]);
        descriptors[index] = duplicate;
      }
    }
    const int flags = ::fcntl(descriptors[0], F_GETFL);
    if (flags < 0 || ::fcntl(descriptors[0], F_SETFL, flags | O_NONBLOCK) != 0)
    {
      ::close(descriptors[0]);
      ::close(descriptors[1]);
      throw std::runtime_error("Cannot configure Experience export pipe");
    }
    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0)
    {
      ::close(descriptors[0]);
      ::close(descriptors[1]);
      throw std::runtime_error("Cannot configure Experience export worker");
    }
    const int action_result = ::posix_spawn_file_actions_adddup2(&actions, descriptors[1], STDOUT_FILENO) |
                              ::posix_spawn_file_actions_addclose(&actions, descriptors[0]) |
                              ::posix_spawn_file_actions_addclose(&actions, descriptors[1]);
    const std::string worker_path = worker.string();
    std::vector<std::string> values{ worker_path };
    values.insert(values.end(), parameters.begin(), parameters.end());
    std::vector<char*> arguments;
    for (auto& value : values)
    {
      arguments.push_back(value.data());
    }
    arguments.push_back(nullptr);
    posix_spawnattr_t attributes;
    bool attributes_initialized = false;
    int setup_result = action_result;
    if (own_process_group_ && setup_result == 0)
    {
      setup_result = ::posix_spawnattr_init(&attributes);
      attributes_initialized = setup_result == 0;
      if (setup_result == 0)
      {
        setup_result = ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
      }
      if (setup_result == 0)
      {
        setup_result = ::posix_spawnattr_setpgroup(&attributes, 0);
      }
    }
    const int spawn_result = setup_result == 0 ? ::posix_spawn(&pid_, worker_path.c_str(), &actions, own_process_group_ ? &attributes : nullptr,
                                                               arguments.data(), environ) :
                                                 setup_result;
    if (attributes_initialized)
    {
      ::posix_spawnattr_destroy(&attributes);
    }
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(descriptors[1]);
    if (spawn_result != 0)
    {
      ::close(descriptors[0]);
      throw std::runtime_error("Cannot start Experience export worker");
    }
    descriptor_ = descriptors[0];
  }

  ~Job()
  {
    if (descriptor_ >= 0)
    {
      ::close(descriptor_);
    }
    if (pid_ > 0)
    {
      ::kill(own_process_group_ ? -pid_ : pid_, SIGKILL);
      const auto child = pid_;
      try
      {
        std::thread([child]() {
          while (::waitpid(child, nullptr, 0) < 0 && errno == EINTR)
          {
          }
        }).detach();
      }
      catch (...)
      {
      }
    }
  }

  Job(const Job&) = delete;
  Job& operator=(const Job&) = delete;

  void update()
  {
    if (finished_)
    {
      return;
    }
    std::array<std::uint8_t, 32768> chunk{};
    for (int iteration = 0; descriptor_ >= 0 && iteration < 8; ++iteration)
    {
      const auto count = ::read(descriptor_, chunk.data(), chunk.size());
      if (count > 0)
      {
        if (buffer_.size() + static_cast<std::size_t>(count) > max_bytes_ + 1)
        {
          cancel("Experience export exceeds the size limit");
          break;
        }
        buffer_.insert(buffer_.end(), chunk.begin(), chunk.begin() + count);
      }
      else if (count == 0)
      {
        ::close(descriptor_);
        descriptor_ = -1;
        break;
      }
      else if (errno == EAGAIN || errno == EWOULDBLOCK)
      {
        break;
      }
      else if (errno != EINTR)
      {
        cancel("Experience export pipe failed");
        break;
      }
    }
    if (descriptor_ >= 0)
    {
      return;
    }
    int status = 0;
    const auto waited = ::waitpid(pid_, &status, WNOHANG);
    if (waited == 0 || (waited < 0 && errno == EINTR))
    {
      return;
    }
    pid_ = -1;
    finished_ = true;
    if (!error_.empty())
    {
      buffer_.clear();
    }
    else if (waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0 || buffer_.empty())
    {
      error_ = "Experience export worker failed";
    }
    else if (buffer_.front() == '0')
    {
      error_ = std::string(buffer_.begin() + 1, buffer_.end());
      if (error_.empty())
      {
        error_ = "Experience export worker failed";
      }
    }
    else if (buffer_.front() != '1' || buffer_.size() <= 1)
    {
      error_ = "Experience export worker returned invalid data";
    }
    if (error_.empty() && !buffer_.empty())
    {
      buffer_.erase(buffer_.begin());
    }
    if (!error_.empty())
    {
      buffer_.clear();
    }
  }

  void cancel(const std::string& reason = "Experience export canceled")
  {
    if (finished_ || !error_.empty())
    {
      return;
    }
    error_ = reason;
    buffer_.clear();
    if (descriptor_ >= 0)
    {
      ::close(descriptor_);
      descriptor_ = -1;
    }
    if (pid_ > 0)
    {
      ::kill(own_process_group_ ? -pid_ : pid_, SIGKILL);
    }
  }

  bool finished() const
  {
    return finished_;
  }
  const std::string& error() const
  {
    return error_;
  }
  const std::vector<std::uint8_t>& bytes() const
  {
    return buffer_;
  }
  std::chrono::steady_clock::time_point created() const
  {
    return created_;
  }

private:
  static std::vector<std::string> exportArguments(const std::filesystem::path& database, const std::filesystem::path& audits,
                                                  const std::filesystem::path& plans)
  {
    std::vector<std::string> arguments{ database.string() };
    if (!audits.empty())
    {
      arguments.push_back(audits.string());
      if (!plans.empty())
      {
        arguments.push_back(plans.string());
      }
    }
    return arguments;
  }

  pid_t pid_{ -1 };
  int descriptor_{ -1 };
  bool finished_{ false };
  bool own_process_group_{ false };
  std::size_t max_bytes_;
  std::string error_;
  std::vector<std::uint8_t> buffer_;
  std::chrono::steady_clock::time_point created_;
};
}  // namespace fabric::server::experience_export
