#include <gtest/gtest.h>
#include <fabric_msgs/action/analyze_experience.hpp>
#include <fabric_server/utils/experience_analysis.hpp>

TEST(ExperienceAnalysis, ValidatesInstanceAvailabilityAndBounds)
{
  using Goal = fabric_msgs::action::AnalyzeExperience::Goal;
  Goal goal;
  goal.report = Goal::RETRIEVAL_AUDIT;
  goal.expected_instance_id = "instance";
  goal.high_prompt_chars = 1200;
  goal.low_signal_items = 2;
  const auto valid = [&](bool enabled = true, const std::string& instance = "instance", bool database = true, bool audits = true,
                         bool artifacts = true, bool busy = false) {
    return fabric::server::experience_analysis::validGoal(goal, enabled, instance, database, audits, artifacts, busy);
  };
  EXPECT_TRUE(valid());
  EXPECT_TRUE(valid(true, "instance", true, false, false));
  EXPECT_FALSE(valid(false));
  EXPECT_FALSE(valid(true, "other"));
  EXPECT_FALSE(valid(true, ""));
  EXPECT_FALSE(valid(true, "instance", false));
  EXPECT_FALSE(valid(true, "instance", true, true, true, true));
  goal.report = Goal::PLANNER_SUMMARY;
  EXPECT_TRUE(valid());
  EXPECT_FALSE(valid(true, "instance", true, false));
  EXPECT_FALSE(valid(true, "instance", true, true, false));
  goal.report = 99;
  EXPECT_FALSE(valid());
  goal.report = Goal::RETRIEVAL_AUDIT;
  goal.high_prompt_chars = 10000001;
  EXPECT_FALSE(valid());
  goal.high_prompt_chars = 0;
  goal.low_signal_items = 10001;
  EXPECT_FALSE(valid());
}