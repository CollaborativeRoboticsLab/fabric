cmake_minimum_required(VERSION 3.8)
project(fabric_server)

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(ament_cmake_python REQUIRED)
find_package(ament_index_cpp REQUIRED)
find_package(bondcpp REQUIRED)
find_package(capabilities2_msgs REQUIRED)
find_package(diagnostic_msgs REQUIRED)
find_package(fabric_base REQUIRED)
find_package(fabric_msgs REQUIRED)
find_package(pluginlib REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(rclcpp REQUIRED)
find_package(rclcpp_action REQUIRED)
find_package(rclcpp_components REQUIRED)
find_package(rcl_interfaces REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(std_srvs REQUIRED)
find_package(tinyxml2_vendor REQUIRED)
find_package(TinyXML2 REQUIRED)
find_package(yaml-cpp REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(nlohmann_json REQUIRED)

pkg_check_modules(UUID REQUIRED uuid)

include_directories(
  include
  ${UUID_INCLUDE_DIRS}
)

ament_python_install_package(${PROJECT_NAME})

set(FABRIC_SERVER_DEPENDENCIES
  ament_index_cpp
  bondcpp
  capabilities2_msgs
  diagnostic_msgs
  fabric_base
  fabric_msgs
  pluginlib
  rclcpp
  rclcpp_action
  rclcpp_components
  rcl_interfaces
  sensor_msgs
  std_srvs
  TinyXML2
)

set(FABRIC_SERVER_LINK_LIBRARIES
  yaml-cpp
  SQLite::SQLite3
  nlohmann_json::nlohmann_json
  ${UUID_LIBRARIES}
)

add_executable(${PROJECT_NAME}
  src/server_node.cpp
)

add_executable(experience_export_worker src/experience_export_worker.cpp)
target_link_libraries(experience_export_worker SQLite::SQLite3)

ament_target_dependencies(${PROJECT_NAME}
  ${FABRIC_SERVER_DEPENDENCIES}
)

target_link_libraries(${PROJECT_NAME}
  ${FABRIC_SERVER_LINK_LIBRARIES}
)

add_library(${PROJECT_NAME}_comp SHARED
  src/server_component.cpp
)

ament_target_dependencies(${PROJECT_NAME}_comp
  ${FABRIC_SERVER_DEPENDENCIES}
)

target_link_libraries(${PROJECT_NAME}_comp
  ${FABRIC_SERVER_LINK_LIBRARIES}
)

rclcpp_components_register_node(${PROJECT_NAME}_comp
  PLUGIN "fabric::Fabric"
  EXECUTABLE fabric_component
)

install(TARGETS
  ${PROJECT_NAME}
  experience_export_worker
  ${PROJECT_NAME}_comp
  ARCHIVE DESTINATION lib
  LIBRARY DESTINATION lib
  RUNTIME DESTINATION lib/${PROJECT_NAME}
)

install(DIRECTORY include/
  DESTINATION include
)

install(DIRECTORY launch
  DESTINATION share/${PROJECT_NAME}
)

install(DIRECTORY config
  DESTINATION share/${PROJECT_NAME}
)

install(DIRECTORY plans
  DESTINATION share/${PROJECT_NAME}
)

install(PROGRAMS
  scripts/experience_analysis_worker.py
  scripts/export_experience.py
  scripts/export_core_graph_debug.py
  scripts/export_prompt_decision_support.py
  scripts/export_reasoning_outcomes.py
  scripts/export_retrieval_prompt_audit.py
  scripts/export_terminal_success_analysis.py
  scripts/get_scoring_epoch.py
  scripts/get_plan_score_explanation.py
  scripts/ingest_plan_feedback.py
  scripts/replay_plan_score.py
  scripts/record_plan_feedback.py
  scripts/record_scoring_epoch.py
  scripts/summarize_planner_prompt_audit.py
  scripts/verify_plan_score_explanation.py
  DESTINATION lib/${PROJECT_NAME}
)

if(BUILD_TESTING)
  find_package(ament_cmake_gtest REQUIRED)
  find_package(ament_cmake_pytest REQUIRED)
  find_package(ament_lint_auto REQUIRED)
  find_package(fabric_parser_xml REQUIRED)

  ament_add_pytest_test(test_export_experience test/test_export_experience.py)
  ament_add_pytest_test(test_experience_analysis_worker test/test_experience_analysis_worker.py
    ENV "FABRIC_TEST_EXPORT_WORKER=$<TARGET_FILE:experience_export_worker>")

  ament_add_gtest(test_experience_analysis test/test_experience_analysis.cpp)
  if(TARGET test_experience_analysis)
    ament_target_dependencies(test_experience_analysis fabric_msgs)
  endif()

  ament_add_gtest(test_experience_export_snapshot test/test_experience_export_snapshot.cpp)
  if(TARGET test_experience_export_snapshot)
    ament_target_dependencies(test_experience_export_snapshot fabric_msgs)
    target_link_libraries(test_experience_export_snapshot SQLite::SQLite3 ${UUID_LIBRARIES})
    add_dependencies(test_experience_export_snapshot experience_export_worker)
    target_compile_definitions(test_experience_export_snapshot PRIVATE
      EXPORT_WORKER_PATH="$<TARGET_FILE:experience_export_worker>")
  endif()

  ament_add_gtest(test_experience_graph_snapshot test/test_experience_graph_snapshot.cpp)
  if(TARGET test_experience_graph_snapshot)
    ament_target_dependencies(test_experience_graph_snapshot fabric_msgs)
    target_link_libraries(test_experience_graph_snapshot SQLite::SQLite3)
  endif()

  ament_add_gtest(test_experience_history_snapshot test/test_experience_history_snapshot.cpp)
  if(TARGET test_experience_history_snapshot)
    ament_target_dependencies(test_experience_history_snapshot fabric_msgs)
    target_link_libraries(test_experience_history_snapshot SQLite::SQLite3 nlohmann_json::nlohmann_json ${UUID_LIBRARIES})
  endif()

  ament_add_gtest(test_experience_artifacts test/test_experience_artifacts.cpp)
  if(TARGET test_experience_artifacts)
    ament_target_dependencies(test_experience_artifacts fabric_msgs)
    target_link_libraries(test_experience_artifacts nlohmann_json::nlohmann_json ${UUID_LIBRARIES})
  endif()

  add_library(fabric_server_test_parser SHARED test/gated_parser.cpp)
  ament_target_dependencies(fabric_server_test_parser fabric_base fabric_parser_xml pluginlib rclcpp TinyXML2)
  pluginlib_export_plugin_description_file(fabric_base test/test_parser_plugins.xml)
  install(TARGETS fabric_server_test_parser LIBRARY DESTINATION lib)

  ament_add_gtest(test_fabric_runtime test/test_fabric_runtime.cpp TIMEOUT 30)
  if(TARGET test_fabric_runtime)
    ament_target_dependencies(test_fabric_runtime ${FABRIC_SERVER_DEPENDENCIES})
    target_link_libraries(test_fabric_runtime ${FABRIC_SERVER_LINK_LIBRARIES})
  endif()

  ament_add_gtest(test_capability_metadata test/test_capability_metadata.cpp TIMEOUT 30)
  if(TARGET test_capability_metadata)
    ament_target_dependencies(test_capability_metadata
      ${FABRIC_SERVER_DEPENDENCIES})
    target_link_libraries(test_capability_metadata yaml-cpp)
  endif()

  ament_add_gtest(test_capability_lifecycle test/test_capability_lifecycle.cpp TIMEOUT 30)
  if(TARGET test_capability_lifecycle)
    ament_target_dependencies(test_capability_lifecycle ${FABRIC_SERVER_DEPENDENCIES})
    target_link_libraries(test_capability_lifecycle yaml-cpp)
  endif()

  ament_add_gtest(test_internal_parsing test/test_internal_parsing.cpp)
  if(TARGET test_internal_parsing)
    ament_target_dependencies(test_internal_parsing fabric_base fabric_parser_xml rclcpp TinyXML2)
  endif()

  ament_add_gtest(test_score_explanation_adapter test/test_score_explanation_adapter.cpp)
  if(TARGET test_score_explanation_adapter)
    ament_target_dependencies(test_score_explanation_adapter
      fabric_base
      fabric_msgs
      rclcpp
    )
  endif()

  ament_add_gtest(test_resource_telemetry test/test_resource_telemetry.cpp)
  if(TARGET test_resource_telemetry)
    ament_target_dependencies(test_resource_telemetry
      capabilities2_msgs
      fabric_base
      fabric_msgs
      rclcpp
    )
  endif()

  ament_add_pytest_test(test_export_retrieval_prompt_audit
    test/test_export_retrieval_prompt_audit.py
  )

  ament_add_pytest_test(test_export_prompt_decision_support
    test/test_export_prompt_decision_support.py
  )

  ament_add_pytest_test(test_summarize_planner_prompt_audit
    test/test_summarize_planner_prompt_audit.py
  )

  ament_add_pytest_test(test_export_reasoning_outcomes
    test/test_export_reasoning_outcomes.py
  )

  ament_add_pytest_test(test_export_terminal_success_analysis
    test/test_export_terminal_success_analysis.py
  )

  ament_add_pytest_test(test_verify_plan_score_explanation
    test/test_verify_plan_score_explanation.py
  )

  ament_add_pytest_test(test_python_entrypoints_smoke
    test/test_python_entrypoints_smoke.py
  )

  ament_add_pytest_test(test_component_lifecycle
    test/test_component_lifecycle.py
    TIMEOUT 100
  )

  set(ament_cmake_copyright_FOUND TRUE)
  set(ament_cmake_cpplint_FOUND TRUE)
  set(ament_cmake_flake8_CONFIG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/setup.cfg")
  ament_lint_auto_find_test_dependencies()
endif()

ament_export_include_directories(include)
ament_export_libraries(${PROJECT_NAME}_comp)
ament_package()

