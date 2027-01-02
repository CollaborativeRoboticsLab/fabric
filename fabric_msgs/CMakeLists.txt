cmake_minimum_required(VERSION 3.10)
project(fabric_msgs)

# Default to C++17
if(NOT CMAKE_CXX_STANDARD)
  set(CMAKE_CXX_STANDARD 17)
endif()

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(rosidl_default_generators REQUIRED)
find_package(action_msgs REQUIRED)
find_package(builtin_interfaces REQUIRED)
find_package(std_msgs REQUIRED)


set(srv_files
  "srv/SubmitFabricPlan.srv"
  "srv/CancelFabricPlan.srv"
  "srv/CompleteFabric.srv"
  "srv/GetPlanStatus.srv"
  "srv/GetFabricPlanSnapshot.srv"
  "srv/GetExperienceInfo.srv"
  "srv/GetExperienceNodes.srv"
  "srv/GetExperienceEdges.srv"
  "srv/GetExperienceCommunities.srv"
  "srv/GetExperienceHistory.srv"
  "srv/GetExperienceExport.srv"
  "srv/ListExperienceArtifacts.srv"
  "srv/GetExperienceArtifact.srv"
  "srv/ParsePlan.srv"
  "srv/ValidatePlan.srv"
  "srv/GetScoringEpoch.srv"
  "srv/GetPlanScoreExplanation.srv"
  "srv/ScorePlan.srv"
  "srv/RecordPlanFeedback.srv"
  "srv/RecordScoringEpoch.srv"
)

set(msg_files
  "msg/FabricMetaData.msg"
  "msg/FabricStatus.msg"
  "msg/FabricNode.msg"
  "msg/FabricConnection.msg"
  "msg/ExperienceGraphNode.msg"
  "msg/ExperienceGraphEdge.msg"
  "msg/ExperienceGraphCommunity.msg"
  "msg/EstimatorOutput.msg"
  "msg/PlanNodeScoreExplanation.msg"
  "msg/PlanScoreExplanation.msg"
)

set(action_files
  "action/AnalyzeExperience.action"
  "action/GeneratePlan.action"
)

rosidl_generate_interfaces(${PROJECT_NAME}
  ${srv_files}
  ${msg_files}
  ${action_files}
  DEPENDENCIES action_msgs builtin_interfaces std_msgs
)

# install the generated files
ament_export_dependencies(rosidl_default_runtime)

ament_package()
