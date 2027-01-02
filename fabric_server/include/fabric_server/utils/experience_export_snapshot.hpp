#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <sqlite3.h>
#include <fabric_server/utils/experience_artifacts.hpp>

namespace fabric::server::experience_export
{
inline std::vector<std::uint8_t> captureDatabase(const std::filesystem::path& path, std::size_t max_bytes = 16 * 1024 * 1024,
                                                 std::chrono::milliseconds timeout = std::chrono::seconds(2))
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  sqlite3* raw_source = nullptr;
  const int open_result = sqlite3_open_v2(path.c_str(), &raw_source, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr);
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> source(raw_source, sqlite3_close);
  if (open_result != SQLITE_OK)
  {
    throw std::runtime_error(raw_source ? sqlite3_errmsg(raw_source) : "Cannot open Experience database");
  }
  sqlite3_busy_timeout(source.get(), 0);

  sqlite3_stmt* raw_statement = nullptr;
  if (sqlite3_prepare_v2(source.get(), "PRAGMA page_size", -1, &raw_statement, nullptr) != SQLITE_OK)
  {
    throw std::runtime_error(sqlite3_errmsg(source.get()));
  }
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw_statement, sqlite3_finalize);
  if (sqlite3_step(statement.get()) != SQLITE_ROW)
  {
    throw std::runtime_error(sqlite3_errmsg(source.get()));
  }
  const auto page_size = static_cast<std::size_t>(sqlite3_column_int(statement.get(), 0));
  if (page_size == 0 || page_size > max_bytes)
  {
    throw std::runtime_error("Experience database exceeds the export size limit");
  }
  statement.reset();

  sqlite3* raw_destination = nullptr;
  const int destination_result =
      sqlite3_open_v2(":memory:", &raw_destination, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr);
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> destination(raw_destination, sqlite3_close);
  if (destination_result != SQLITE_OK)
  {
    throw std::runtime_error(raw_destination ? sqlite3_errmsg(raw_destination) : "Cannot create export snapshot");
  }
  sqlite3_backup* raw_backup = sqlite3_backup_init(destination.get(), "main", source.get(), "main");
  if (!raw_backup)
  {
    throw std::runtime_error(sqlite3_errmsg(destination.get()));
  }
  std::unique_ptr<sqlite3_backup, decltype(&sqlite3_backup_finish)> backup(raw_backup, sqlite3_backup_finish);
  int result = SQLITE_OK;
  while (result != SQLITE_DONE)
  {
    if (std::chrono::steady_clock::now() >= deadline)
    {
      throw std::runtime_error("Experience database export timed out");
    }
    result = sqlite3_backup_step(backup.get(), 8);
    const int page_count = sqlite3_backup_pagecount(backup.get());
    if (page_count < 0 || static_cast<std::size_t>(page_count) > max_bytes / page_size)
    {
      throw std::runtime_error("Experience database exceeds the export size limit");
    }
    if (result == SQLITE_BUSY || result == SQLITE_LOCKED)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    else if (result != SQLITE_OK && result != SQLITE_DONE)
    {
      throw std::runtime_error(sqlite3_errmsg(destination.get()));
    }
  }
  if (sqlite3_backup_finish(backup.release()) != SQLITE_OK)
  {
    throw std::runtime_error(sqlite3_errmsg(destination.get()));
  }
  sqlite3_int64 length = 0;
  unsigned char* serialized = sqlite3_serialize(destination.get(), "main", &length, 0);
  std::unique_ptr<unsigned char, decltype(&sqlite3_free)> bytes(serialized, sqlite3_free);
  if (!serialized || length < 100 || static_cast<std::uint64_t>(length) > max_bytes)
  {
    throw std::runtime_error("Experience database export is unavailable or exceeds the size limit");
  }
  serialized[18] = 1;
  serialized[19] = 1;
  return std::vector<std::uint8_t>(serialized, serialized + length);
}

inline std::vector<std::uint8_t> captureBundle(const std::filesystem::path& database, const std::filesystem::path& audit_root,
                                               const std::filesystem::path& plan_root)
{
  namespace artifacts = fabric::server::experience_artifacts;
  auto database_bytes = captureDatabase(database);
  const auto audits = audit_root.empty() ? std::vector<std::string>{} : artifacts::list(audit_root, artifacts::Kind::PromptAudit, true);
  const auto plans = plan_root.empty() ? std::vector<std::string>{} : artifacts::list(plan_root, artifacts::Kind::GeneratedPlan, true);
  if (audits.size() > 256 || plans.size() > 256)
  {
    throw std::runtime_error("Experience export exceeds the artifact count limit");
  }
  std::vector<std::uint8_t> result{ 'F', 'E', 'X', '1' };
  const auto appendInteger = [&](std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
    {
      result.push_back(static_cast<std::uint8_t>(value >> shift));
    }
  };
  appendInteger(static_cast<std::uint32_t>(database_bytes.size()));
  result.insert(result.end(), database_bytes.begin(), database_bytes.end());
  appendInteger(static_cast<std::uint32_t>(audits.size() + plans.size()));
  const auto appendArtifacts = [&](const auto& ids, const auto& root, artifacts::Kind kind, std::uint8_t kind_value) {
    std::size_t total = 0;
    for (const auto& id : ids)
    {
      const auto content = artifacts::read(root, kind, id);
      total += content.size();
      if (total > 16 * 1024 * 1024)
      {
        throw std::runtime_error("Experience export exceeds the artifact size limit");
      }
      result.push_back(kind_value);
      appendInteger(static_cast<std::uint32_t>(id.size()));
      appendInteger(static_cast<std::uint32_t>(content.size()));
      result.insert(result.end(), id.begin(), id.end());
      result.insert(result.end(), content.begin(), content.end());
    }
  };
  appendArtifacts(audits, audit_root, artifacts::Kind::PromptAudit, 1);
  appendArtifacts(plans, plan_root, artifacts::Kind::GeneratedPlan, 2);
  return result;
}
}  // namespace fabric::server::experience_export
