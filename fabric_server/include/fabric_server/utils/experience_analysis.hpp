#pragma once

#include <string>

namespace fabric::server::experience_analysis
{
template <typename Goal>
bool validGoal(const Goal& goal, bool enabled, const std::string& instance, bool database_available, bool audits_available, bool artifacts_enabled,
               bool busy)
{
  if (!enabled || busy || !database_available || instance.empty() || goal.expected_instance_id != instance || goal.high_prompt_chars > 10000000 ||
      goal.low_signal_items > 10000)
  {
    return false;
  }
  if (goal.report == Goal::RETRIEVAL_AUDIT)
  {
    return true;
  }
  return goal.report == Goal::PLANNER_SUMMARY && audits_available && artifacts_enabled;
}
}  // namespace fabric::server::experience_analysis