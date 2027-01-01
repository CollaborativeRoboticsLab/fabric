#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>
#include <fabric_server/utils/experience_artifacts.hpp>
#include <fabric_server/utils/experience_artifact_services.hpp>
#include <fabric_msgs/srv/list_experience_artifacts.hpp>
#include <fabric_msgs/srv/get_experience_artifact.hpp>

namespace
{
class ArtifactDirectory : public ::testing::Test
{
protected:
  void SetUp() override
  {
    char name[] = "/tmp/fabric-artifacts-XXXXXX";
    const char * directory = mkdtemp(name);
    ASSERT_NE(directory, nullptr);
    root = directory;
  }

  void TearDown() override
  {
    std::filesystem::remove_all(root);
  }

  void write(const std::filesystem::path & path, const std::string & content)
  {
    std::ofstream stream(path);
    stream << content;
    ASSERT_TRUE(stream.good());
  }

  std::filesystem::path root;
};
}  // namespace

TEST_F(ArtifactDirectory, ListsAndReadsKnownArtifacts)
{
  namespace artifacts = fabric::server::experience_artifacts;
  write(root / "request_1.json", "{\"iterations\":{}}");
  std::filesystem::create_directory(root / "execution_1");
  write(root / "execution_1" / "generated_plans.json", "{\"iteration_1\":{}}");
  EXPECT_EQ(artifacts::list(root, artifacts::Kind::PromptAudit),
    std::vector<std::string>({"request_1.json"}));
  EXPECT_EQ(artifacts::list(root, artifacts::Kind::GeneratedPlan),
    std::vector<std::string>({"execution_1"}));
  EXPECT_EQ(artifacts::read(root, artifacts::Kind::PromptAudit, "request_1.json"),
    "{\"iterations\":{}}");
  EXPECT_EQ(artifacts::read(root, artifacts::Kind::GeneratedPlan, "execution_1"),
    "{\"iteration_1\":{}}");
}

TEST_F(ArtifactDirectory, RejectsUnsafeInvalidAndOversizedArtifacts)
{
  namespace artifacts = fabric::server::experience_artifacts;
  write(root / "invalid.json", "{");
  write(root / "large.json", std::string(1024 * 1024 + 1, 'x'));
  std::filesystem::create_symlink(root / "invalid.json", root / "link.json");
  std::filesystem::create_directory_symlink(root, root / "link_dir");
  std::filesystem::create_directory(root / "linked_execution");
  std::filesystem::create_symlink(root / "invalid.json",
    root / "linked_execution" / "generated_plans.json");
  EXPECT_THROW(artifacts::read(root, artifacts::Kind::PromptAudit, "../invalid.json"),
    std::invalid_argument);
  EXPECT_THROW(artifacts::read(root, artifacts::Kind::GeneratedPlan, "link_dir"),
    std::runtime_error);
  EXPECT_THROW(artifacts::read(root, artifacts::Kind::GeneratedPlan, "linked_execution"),
    std::runtime_error);
  EXPECT_THROW(artifacts::read(root, artifacts::Kind::PromptAudit, "link.json"),
    std::runtime_error);
  EXPECT_THROW(artifacts::read(root, artifacts::Kind::PromptAudit, "invalid.json"),
    std::runtime_error);
  EXPECT_THROW(artifacts::read(root, artifacts::Kind::PromptAudit, "large.json"),
    std::runtime_error);
  const auto listed = artifacts::list(root, artifacts::Kind::PromptAudit);
  EXPECT_EQ(listed, std::vector<std::string>({"invalid.json", "large.json"}));
  EXPECT_TRUE(artifacts::list(root, artifacts::Kind::GeneratedPlan).empty());
  EXPECT_THROW(artifacts::list(root, artifacts::Kind::PromptAudit, true), std::runtime_error);
  EXPECT_THROW(artifacts::list(root, artifacts::Kind::GeneratedPlan, true), std::runtime_error);
}

TEST_F(ArtifactDirectory, PagesImmutableListsAndContent)
{
  namespace artifacts = fabric::server::experience_artifacts;
  write(root / "first.json", "{\"value\":\"original\"}");
  write(root / "second.json", "{}");
  artifacts::SnapshotCache cache;
  fabric_msgs::srv::ListExperienceArtifacts::Request list_request;
  fabric_msgs::srv::ListExperienceArtifacts::Response first_list;
  list_request.kind = 1;
  list_request.page_size = 1;
  artifacts::populateList(cache, root, list_request, first_list);
  ASSERT_TRUE(first_list.success);
  EXPECT_EQ(first_list.artifact_ids, std::vector<std::string>({"first.json"}));
  EXPECT_TRUE(first_list.has_more);
  write(root / "third.json", "{}");
  list_request.snapshot_id = first_list.snapshot_id;
  list_request.offset = first_list.next_offset;
  fabric_msgs::srv::ListExperienceArtifacts::Response second_list;
  artifacts::populateList(cache, root, list_request, second_list);
  ASSERT_TRUE(second_list.success);
  EXPECT_EQ(second_list.artifact_ids, std::vector<std::string>({"second.json"}));
  EXPECT_FALSE(second_list.has_more);

  fabric_msgs::srv::GetExperienceArtifact::Request request;
  fabric_msgs::srv::GetExperienceArtifact::Response first;
  request.kind = 1;
  request.artifact_id = "first.json";
  request.max_bytes = 4;
  artifacts::populateContent(cache, root, request, first);
  ASSERT_TRUE(first.success);
  EXPECT_TRUE(first.has_more);
  write(root / "first.json", "{\"value\":\"changed\"}");
  request.snapshot_id = first.snapshot_id;
  request.offset = first.next_offset;
  request.max_bytes = 32768;
  fabric_msgs::srv::GetExperienceArtifact::Response second;
  artifacts::populateContent(cache, root, request, second);
  ASSERT_TRUE(second.success);
  std::string content(first.data.begin(), first.data.end());
  content.append(second.data.begin(), second.data.end());
  EXPECT_EQ(content, "{\"value\":\"original\"}");
  request.artifact_id = "second.json";
  fabric_msgs::srv::GetExperienceArtifact::Response mismatch;
  artifacts::populateContent(cache, root, request, mismatch);
  EXPECT_FALSE(mismatch.success);

  for (int index = 0; index < 8; ++index) {
    cache.createList(root, artifacts::Kind::PromptAudit);
}
  request.artifact_id = "first.json";
  fabric_msgs::srv::GetExperienceArtifact::Response expired;
  artifacts::populateContent(cache, root, request, expired);
  EXPECT_FALSE(expired.success);
  EXPECT_NE(expired.message.find("expired"), std::string::npos);
}
