#pragma once

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <unistd.h>

#include <nlohmann/json.hpp>
#include <rclcpp/rclcpp.hpp>

namespace fabric::server::experience_runtime
{
inline bool isKnowledgeCoreGraphRagPlugin(const std::string & plugin_name)
{
  return plugin_name == "fabric::KnowledgeCoreGraphRag";
}

inline std::string parameterName(const std::string & suffix)
{
  return "experience." + suffix;
}

inline std::string unqualifiedPluginName(const std::string & plugin_name)
{
  const std::size_t separator = plugin_name.rfind("::");
  if (separator == std::string::npos) {
    return plugin_name;
  }

  return plugin_name.substr(separator + 2);
}

inline std::string pluginParameterNamespace(const std::string & plugin_name)
{
  return parameterName(unqualifiedPluginName(plugin_name));
}

inline std::string validationParameterName(const bool use_experience)
{
  return use_experience ? parameterName("validation_plugins") : std::string("validation_plugins");
}

inline bool hasPersistedCoreDb(const std::filesystem::path & core_db_path)
{
  return std::filesystem::exists(core_db_path);
}

inline std::optional<std::filesystem::path> plannerPromptAuditPath(
  const rclcpp::Node & node, const std::string & planner_plugin_name)
{
  bool persist_audit = false;
  std::string audit_directory;
  if (planner_plugin_name == "fabric::PlanningPlugin" &&
    node.get_parameter("experience.PlanningPlugin.persist_prompt_audit",
      persist_audit) && persist_audit &&
    node.get_parameter("experience.PlanningPlugin.prompt_audit_dir",
      audit_directory) && !audit_directory.empty())
  {
    return std::filesystem::path(audit_directory);
  }
  return std::nullopt;
}

inline nlohmann::json guiProfileDefaults(
  const std::string & core_plugin_name, const std::filesystem::path & core_db_path,
  const std::string & planner_plugin_name, const std::optional<std::filesystem::path> & audit_path,
  const std::filesystem::path & generated_plans_path)
{
  nlohmann::json document = nlohmann::json::object();
  if (isKnowledgeCoreGraphRagPlugin(core_plugin_name)) {
    document["database"] = std::filesystem::absolute(core_db_path).lexically_normal().string();
  }
  if (planner_plugin_name == "fabric::PlanningPlugin" && audit_path && !audit_path->empty()) {
    document["prompt_audit"] = std::filesystem::absolute(*audit_path).lexically_normal().string();
  }
  document["generated_plans"] =
    std::filesystem::absolute(generated_plans_path).lexically_normal().string();
  return document;
}

inline void writeGuiProfileDefaults(
  const std::filesystem::path & path,
  const nlohmann::json & document)
{
  const char * config_home = std::getenv("XDG_CONFIG_HOME");
  const char * home = std::getenv("HOME");
  const std::filesystem::path config_root = config_home && *config_home ?
    std::filesystem::path(config_home) : (home &&
    *home ? std::filesystem::path(home) / ".config" : std::filesystem::path());
  if (!config_root.empty() && config_root.is_absolute() &&
    std::filesystem::weakly_canonical(path) ==
    std::filesystem::weakly_canonical(config_root / "fabric_gui" / "profile.yaml"))
  {
    throw std::invalid_argument("GUI defaults output must not overwrite the saved GUI profile");
  }
  if (document.contains("database") && document.at("database").is_string()) {
    const auto database = document.at("database").get<std::string>();
    for (const auto & suffix : {"", "-wal", "-shm", "-journal"}) {
      if (std::filesystem::weakly_canonical(path) ==
        std::filesystem::weakly_canonical(database + suffix))
      {
        throw std::invalid_argument(
            "GUI defaults output must not overwrite the experience database or its sidecars");
      }
    }
  }
  const std::string data = document.dump(2) + "\n";
  const std::string pattern = path.string() + ".tmp.XXXXXX";
  std::vector<char> temporary(pattern.begin(), pattern.end());
  temporary.push_back('\0');
  int descriptor = ::mkstemp(temporary.data());
  if (descriptor < 0) {
    throw std::system_error(errno, std::generic_category(),
        "Could not create GUI defaults temporary file");
  }
  try {
    std::size_t offset = 0;
    while (offset < data.size()) {
      const auto count = ::write(descriptor, data.data() + offset, data.size() - offset);
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count <= 0) {
        throw std::system_error(count < 0 ? errno : EIO, std::generic_category(),
            "Could not write GUI defaults");
      }
      offset += static_cast<std::size_t>(count);
    }
    if (::close(descriptor) != 0) {
      descriptor = -1;
      throw std::system_error(errno, std::generic_category(), "Could not close GUI defaults");
    }
    descriptor = -1;
    std::filesystem::rename(temporary.data(), path);
  } catch (...) {
    if (descriptor >= 0) {
      ::close(descriptor);
    }
    std::error_code error;
    std::filesystem::remove(temporary.data(), error);
    throw;
  }
}

inline void removePersistedCoreDbIfSupported(
  const rclcpp::Logger & logger,
  const std::string & core_plugin_name,
  const std::filesystem::path & core_db_path)
{
  if (!isKnowledgeCoreGraphRagPlugin(core_plugin_name)) {
    RCLCPP_WARN(logger,
        "rebuild=true does not know how to clear persisted state for core plugin: %s",
        core_plugin_name.c_str());
    return;
  }

  if (!hasPersistedCoreDb(core_db_path)) {
    return;
  }

  std::error_code error_code;
  if (!std::filesystem::remove(core_db_path, error_code) && error_code) {
    throw std::runtime_error("Failed to delete persisted core database: " +
          core_db_path.string() + " " + error_code.message());
  }

  RCLCPP_INFO(logger, "Removed persisted core database: %s", core_db_path.c_str());
}
}  // namespace fabric::server::experience_runtime
