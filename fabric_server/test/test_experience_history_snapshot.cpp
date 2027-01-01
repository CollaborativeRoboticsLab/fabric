#include <filesystem>
#include <string>

#include <gtest/gtest.h>
#include <fabric_server/utils/experience_history_snapshot.hpp>
#include <fabric_server/utils/experience_history_services.hpp>
#include <fabric_msgs/srv/get_experience_history.hpp>
#include <unistd.h>

namespace
{
class HistoryDatabase : public ::testing::Test
{
protected:
  void SetUp() override
  {
    char name[] = "/tmp/fabric-history-snapshot-XXXXXX";
    const int descriptor = mkstemp(name);
    ASSERT_GE(descriptor, 0);
    close(descriptor);
    path = name;
    ASSERT_EQ(sqlite3_open(path.c_str(), &database), SQLITE_OK);
    execute(
        "CREATE TABLE plan_feedback_statistics (planning_request_id TEXT, candidate_plan_id TEXT, graph_hash TEXT, "
            "selected INTEGER, feasible INTEGER, terminal_success_estimate REAL, final_rapfs REAL, terminal_outcome TEXT, "
            "terminal_success INTEGER, calibration_version TEXT, normalizer_version TEXT, estimator_version TEXT, "
            "weight_version TEXT, recorded_at_sec INTEGER);"
            "CREATE TABLE plan_node_score_explanation (planning_request_id TEXT, candidate_plan_id TEXT, graph_hash TEXT, "
            "candidate_node_id TEXT, skill_name TEXT, fallback_level TEXT, semantic_familiarity REAL, "
            "semantic_relevant_capabilities TEXT, semantic_related_entities TEXT, semantic_dependencies TEXT, "
            "semantic_plan_patterns TEXT, semantic_fault_concepts TEXT, semantic_community_summaries TEXT, reason TEXT, recorded_at_sec INTEGER);"
            "CREATE TABLE scoring_epoch_statistics (epoch_id TEXT, strategy_name TEXT, calibration_version TEXT, "
            "normalizer_version TEXT, estimator_version TEXT, weight_version TEXT, uncertainty_weight_locked INTEGER, "
            "active INTEGER, start_sec INTEGER, end_sec INTEGER, recorded_at_sec INTEGER);");
  }

  void TearDown() override
  {
    if (database) {
      sqlite3_close(database);
    }
    std::filesystem::remove(path);
  }

  void execute(const std::string & sql)
  {
    ASSERT_EQ(sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr),
        SQLITE_OK) << sqlite3_errmsg(database);
  }

  std::filesystem::path path;
  sqlite3 * database = nullptr;
};
}  // namespace

TEST_F(HistoryDatabase, CapturesAllTablesWithNullsAndStableRows)
{
  execute(
    "INSERT INTO plan_feedback_statistics (planning_request_id, terminal_success, recorded_at_sec) VALUES ('request', NULL, 42);"
          "INSERT INTO plan_node_score_explanation (planning_request_id, candidate_node_id, reason) VALUES ('request', 'node', 'reason');"
          "INSERT INTO scoring_epoch_statistics (epoch_id, active) VALUES ('epoch', 1);");
  const auto snapshot = fabric::server::experience_history::capture(path);
  ASSERT_EQ(snapshot.feedback.size(), 1u);
  ASSERT_EQ(snapshot.explanations.size(), 1u);
  ASSERT_EQ(snapshot.epochs.size(), 1u);
  const auto feedback = nlohmann::json::parse(snapshot.feedback[0]);
  EXPECT_EQ(feedback["planning_request_id"], "request");
  EXPECT_TRUE(feedback["terminal_success"].is_null());
  EXPECT_EQ(nlohmann::json::parse(snapshot.explanations[0])["reason"], "reason");
  EXPECT_EQ(nlohmann::json::parse(snapshot.epochs[0])["active"], 1);
  execute("UPDATE plan_feedback_statistics SET planning_request_id = 'changed'");
  EXPECT_EQ(nlohmann::json::parse(snapshot.feedback[0])["planning_request_id"], "request");
}

TEST_F(HistoryDatabase, RejectsOversizedFieldsAndMissingSchema)
{
  execute(
    "INSERT INTO plan_feedback_statistics (planning_request_id) VALUES (printf('%.*c', 8193, 'a'))");
  EXPECT_THROW(fabric::server::experience_history::capture(path), std::runtime_error);
  execute("DELETE FROM plan_feedback_statistics; DROP TABLE scoring_epoch_statistics");
  EXPECT_THROW(fabric::server::experience_history::capture(path), std::runtime_error);
}

TEST_F(HistoryDatabase, FailsPromptlyWhenDatabaseIsLocked)
{
  execute("BEGIN EXCLUSIVE");
  EXPECT_THROW(fabric::server::experience_history::capture(path), std::runtime_error);
  execute("ROLLBACK");
}

TEST_F(HistoryDatabase, PagesOneSnapshotAcrossKindsAndRejectsStaleInstances)
{
  using namespace fabric::server::experience_history;
  execute("INSERT INTO plan_feedback_statistics (planning_request_id) VALUES ('first'), ('second');"
          "INSERT INTO scoring_epoch_statistics (epoch_id) VALUES ('epoch');");
  SnapshotCache cache;
  fabric_msgs::srv::GetExperienceHistory::Request request;
  fabric_msgs::srv::GetExperienceHistory::Response first;
  request.kind = 1;
  request.expected_instance_id = "instance";
  request.page_size = 1;
  populatePage(cache, path, "instance", request, first);
  ASSERT_TRUE(first.success);
  ASSERT_EQ(first.rows_json.size(), 1u);
  ASSERT_TRUE(first.has_more);
  EXPECT_EQ(first.instance_id, "instance");
  execute("DELETE FROM scoring_epoch_statistics");
  request.snapshot_id = first.snapshot_id;
  request.offset = first.next_offset;
  fabric_msgs::srv::GetExperienceHistory::Response second;
  populatePage(cache, path, "instance", request, second);
  ASSERT_TRUE(second.success);
  EXPECT_FALSE(second.has_more);
  request.kind = 3;
  request.offset = 0;
  fabric_msgs::srv::GetExperienceHistory::Response epoch;
  populatePage(cache, path, "instance", request, epoch);
  ASSERT_TRUE(epoch.success);
  ASSERT_EQ(epoch.rows_json.size(), 1u);
  EXPECT_EQ(nlohmann::json::parse(epoch.rows_json[0])["epoch_id"], "epoch");
  request.expected_instance_id = "old";
  fabric_msgs::srv::GetExperienceHistory::Response wrong_instance;
  populatePage(cache, path, "instance", request, wrong_instance);
  EXPECT_FALSE(wrong_instance.success);
  request.expected_instance_id = "instance";
  cache.create(path);
  cache.create(path);
  fabric_msgs::srv::GetExperienceHistory::Response expired;
  populatePage(cache, path, "instance", request, expired);
  EXPECT_FALSE(expired.success);
  EXPECT_NE(expired.message.find("expired"), std::string::npos);
}
