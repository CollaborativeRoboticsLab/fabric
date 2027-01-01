#pragma once

#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <sqlite3.h>

namespace fabric::server::experience_history
{
struct Snapshot
{
  std::vector<std::string> feedback;
  std::vector<std::string> explanations;
  std::vector<std::string> epochs;
};

inline int interruptAfterDeadline(void * context)
{
  const auto * deadline = static_cast<const std::chrono::steady_clock::time_point *>(context);
  return std::chrono::steady_clock::now() >= *deadline;
}

inline void readRows(
  sqlite3 * database, const char * query, std::vector<std::string> & rows,
  std::size_t & total_bytes, std::size_t & total_rows)
{
  sqlite3_stmt * raw_statement = nullptr;
  if (sqlite3_prepare_v2(database, query, -1, &raw_statement, nullptr) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  std::unique_ptr<sqlite3_stmt, decltype(& sqlite3_finalize)> statement(raw_statement,
    sqlite3_finalize);
  int result;
  while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
    if (++total_rows > 100000) {
      throw std::runtime_error("Experience history exceeds the row limit");
    }
    nlohmann::json row = nlohmann::json::object();
    for (int column = 0; column < sqlite3_column_count(statement.get()); ++column) {
      const auto * name = sqlite3_column_name(statement.get(), column);
      switch (sqlite3_column_type(statement.get(), column)) {
        case SQLITE_NULL: row[name] = nullptr; break;
        case SQLITE_INTEGER: row[name] = sqlite3_column_int64(statement.get(), column); break;
        case SQLITE_FLOAT:
          {
            const double value = sqlite3_column_double(statement.get(), column);
            if (!std::isfinite(value)) {
              throw std::runtime_error("Experience history contains a non-finite value");
            }
            row[name] = value;
            break;
          }
        case SQLITE_TEXT:
          {
            const auto * value = sqlite3_column_text(statement.get(), column);
            const auto length = static_cast<std::size_t>(sqlite3_column_bytes(statement.get(),
              column));
            if (!value || length > 8192) {
              throw std::runtime_error("Experience history contains an oversized field");
            }
            row[name] = std::string(reinterpret_cast<const char *>(value), length);
            break;
          }
        default: throw std::runtime_error("Experience history contains an unsupported field type");
      }
    }
    auto encoded = row.dump();
    if (encoded.size() > 65000 || (total_bytes += encoded.size() + 256) > 16 * 1024 * 1024) {
      throw std::runtime_error("Experience history exceeds the snapshot size limit");
    }
    rows.push_back(std::move(encoded));
  }
  if (result != SQLITE_DONE) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
}

inline Snapshot capture(const std::filesystem::path & path)
{
  sqlite3 * raw_database = nullptr;
  const int result = sqlite3_open_v2(path.c_str(), &raw_database,
      SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr);
  std::unique_ptr<sqlite3, decltype(& sqlite3_close)> database(raw_database, sqlite3_close);
  if (result != SQLITE_OK) {
    throw std::runtime_error(raw_database ? sqlite3_errmsg(raw_database) :
        "Could not open Experience database");
  }
  sqlite3_busy_timeout(database.get(), 100);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  sqlite3_progress_handler(database.get(), 1000, interruptAfterDeadline, &deadline);
  if (sqlite3_exec(database.get(), "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database.get()));
  }
  Snapshot snapshot;
  std::size_t total_bytes = 0;
  std::size_t total_rows = 0;
  readRows(database.get(),
           "SELECT planning_request_id, candidate_plan_id, graph_hash, selected, feasible, terminal_success_estimate, "
           "final_rapfs, terminal_outcome, terminal_success, calibration_version, normalizer_version, estimator_version, "
           "weight_version, recorded_at_sec FROM plan_feedback_statistics ORDER BY recorded_at_sec DESC, planning_request_id DESC, rowid DESC",
           snapshot.feedback, total_bytes, total_rows);
  readRows(database.get(),
           "SELECT planning_request_id, candidate_plan_id, graph_hash, candidate_node_id, skill_name, fallback_level, "
           "semantic_familiarity, semantic_relevant_capabilities, semantic_related_entities, semantic_dependencies, "
           "semantic_plan_patterns, semantic_fault_concepts, semantic_community_summaries, reason, recorded_at_sec "
           "FROM plan_node_score_explanation ORDER BY recorded_at_sec DESC, candidate_node_id ASC, rowid DESC",
           snapshot.explanations, total_bytes, total_rows);
  readRows(database.get(),
           "SELECT epoch_id, strategy_name, calibration_version, normalizer_version, estimator_version, weight_version, "
           "uncertainty_weight_locked, active, start_sec, end_sec, recorded_at_sec FROM scoring_epoch_statistics "
           "ORDER BY recorded_at_sec DESC, epoch_id DESC, rowid DESC",
           snapshot.epochs, total_bytes, total_rows);
  if (sqlite3_exec(database.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database.get()));
  }
  return snapshot;
}
}  // namespace fabric::server::experience_history
