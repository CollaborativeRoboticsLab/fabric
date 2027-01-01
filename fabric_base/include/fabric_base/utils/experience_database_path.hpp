#pragma once

#include <cstdlib>
#include <cerrno>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

#include <fcntl.h>
#include <unistd.h>

#include <rcl_interfaces/msg/parameter_descriptor.hpp>

namespace fabric::experience
{
inline rcl_interfaces::msg::ParameterDescriptor databasePathDescriptor()
{
  rcl_interfaces::msg::ParameterDescriptor descriptor;
  descriptor.read_only = true;
  return descriptor;
}

inline std::filesystem::path resolveDatabasePath(
    const std::string& configured_path, const std::string& ros_home, const std::string& home)
{
  if (!configured_path.empty())
  {
    return std::filesystem::absolute(configured_path).lexically_normal();
  }
  if (!ros_home.empty())
  {
    return std::filesystem::absolute(std::filesystem::path(ros_home) / "fabric_experience.sqlite").lexically_normal();
  }
  if (!home.empty())
  {
    return std::filesystem::absolute(std::filesystem::path(home) / ".ros" / "fabric_experience.sqlite").lexically_normal();
  }
  throw std::runtime_error("Set experience.database_path, ROS_HOME, or HOME to locate the Experience database");
}

inline std::filesystem::path databasePath(const std::string& configured_path)
{
  const char* ros_home = std::getenv("ROS_HOME");
  const char* home = std::getenv("HOME");
  return resolveDatabasePath(configured_path, ros_home ? ros_home : "", home ? home : "");
}

inline void createDatabaseFileIfMissing(const std::filesystem::path& path)
{
  const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (descriptor >= 0)
  {
    if (::close(descriptor) != 0)
    {
      throw std::system_error(errno, std::generic_category(), "Could not close new Experience database file");
    }
    return;
  }
  if (errno != EEXIST)
  {
    throw std::system_error(errno, std::generic_category(), "Could not create Experience database file");
  }
}
}  // namespace fabric::experience