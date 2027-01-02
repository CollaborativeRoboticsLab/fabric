#pragma once

#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

#include <unistd.h>

#include <ament_index_cpp/get_package_prefix.hpp>
#include <rclcpp/rclcpp.hpp>
#include <rclcpp_action/rclcpp_action.hpp>
#include <fabric_server/fabric_runtime.hpp>
#include <fabric_server/utils/plan_snapshot.hpp>
#include <fabric_server/utils/experience_graph_services.hpp>
#include <fabric_server/utils/experience_artifact_services.hpp>
#include <fabric_server/utils/experience_history_services.hpp>
#include <fabric_server/utils/experience_export_services.hpp>
#include <fabric_server/utils/experience_analysis.hpp>
#include <fabric_server/utils/score_services.hpp>
#include <fabric_server/utils/status.hpp>
#include <fabric_msgs/action/generate_plan.hpp>
#include <fabric_msgs/action/analyze_experience.hpp>
#include <fabric_msgs/msg/fabric_status.hpp>
#include <fabric_msgs/srv/cancel_fabric_plan.hpp>
#include <fabric_msgs/srv/complete_fabric.hpp>
#include <fabric_msgs/srv/get_plan_status.hpp>
#include <fabric_msgs/srv/get_fabric_plan_snapshot.hpp>
#include <fabric_msgs/srv/get_experience_info.hpp>
#include <fabric_msgs/srv/get_experience_nodes.hpp>
#include <fabric_msgs/srv/get_experience_edges.hpp>
#include <fabric_msgs/srv/get_experience_communities.hpp>
#include <fabric_msgs/srv/get_experience_history.hpp>
#include <fabric_msgs/srv/get_experience_export.hpp>
#include <fabric_msgs/srv/list_experience_artifacts.hpp>
#include <fabric_msgs/srv/get_experience_artifact.hpp>
#include <fabric_msgs/srv/parse_plan.hpp>
#include <fabric_msgs/srv/submit_fabric_plan.hpp>
#include <fabric_msgs/srv/validate_plan.hpp>

namespace fabric
{
/**
 * @brief Adapt ROS 2 requests and runtime events to the Fabric execution runtime.
 *
 * Owns the ROS endpoints and runtime. Planning and execution are delegated to
 * FabricRuntime; ROS messages and action goal handles remain in this adapter.
 */
class Fabric : public rclcpp::Node
{
public:
  using SubmitFabricPlan = fabric_msgs::srv::SubmitFabricPlan;
  using CancelFabricPlan = fabric_msgs::srv::CancelFabricPlan;
  using CompleteFabric = fabric_msgs::srv::CompleteFabric;
  using GetPlanStatus = fabric_msgs::srv::GetPlanStatus;
  using GetFabricPlanSnapshot = fabric_msgs::srv::GetFabricPlanSnapshot;
  using GetExperienceInfo = fabric_msgs::srv::GetExperienceInfo;
  using GetExperienceNodes = fabric_msgs::srv::GetExperienceNodes;
  using GetExperienceEdges = fabric_msgs::srv::GetExperienceEdges;
  using GetExperienceCommunities = fabric_msgs::srv::GetExperienceCommunities;
  using GetExperienceHistory = fabric_msgs::srv::GetExperienceHistory;
  using GetExperienceExport = fabric_msgs::srv::GetExperienceExport;
  using ListExperienceArtifacts = fabric_msgs::srv::ListExperienceArtifacts;
  using GetExperienceArtifact = fabric_msgs::srv::GetExperienceArtifact;
  using ParsePlan = fabric_msgs::srv::ParsePlan;
  using ValidatePlan = fabric_msgs::srv::ValidatePlan;
  using GetScoringEpoch = fabric_msgs::srv::GetScoringEpoch;
  using GetPlanScoreExplanation = fabric_msgs::srv::GetPlanScoreExplanation;
  using RecordPlanFeedback = fabric_msgs::srv::RecordPlanFeedback;
  using RecordScoringEpoch = fabric_msgs::srv::RecordScoringEpoch;
  using ScorePlan = fabric_msgs::srv::ScorePlan;
  using GeneratePlan = fabric_msgs::action::GeneratePlan;
  using GoalHandleGeneratePlan = rclcpp_action::ServerGoalHandle<GeneratePlan>;
  using AnalyzeExperience = fabric_msgs::action::AnalyzeExperience;
  using GoalHandleAnalyzeExperience = rclcpp_action::ServerGoalHandle<AnalyzeExperience>;

  /**
   * @brief Construct the node without starting its runtime or creating endpoints.
   * @param options ROS node configuration and parameter overrides.
   * @note Call initialize() after placing the node in a shared_ptr.
   */
  explicit Fabric(const rclcpp::NodeOptions& options = rclcpp::NodeOptions()) : Node("Fabric", options)
  {
  }

  /** @brief Stop the runtime before destroying ROS endpoints. */
  ~Fabric() override
  {
    shutdownRuntime();
  }

  /**
   * @brief Initialize the runtime and create the status publisher, services, and action.
   * @pre The node is owned by a shared_ptr and has not been initialized before.
   * @note Runtime readiness is asynchronous; an executor must service ROS dependencies.
   */
  void initialize()
  {
    this->declare_parameter<std::string>("telemetry.fabric_status_topic", "/fabric/status");
    fabric_status_pub_ = this->create_publisher<fabric_msgs::msg::FabricStatus>(this->get_parameter("telemetry.fabric_status_topic").as_string(),
                                                                                rclcpp::QoS(rclcpp::KeepLast(10)).transient_local().reliable());
    runtime_ = std::make_unique<FabricRuntime>(*this);
    runtime_->initialize([this](const fabric::plan::Plan& plan) { fabric_status_pub_->publish(fabric::server::status::toFabricStatusMsg(plan)); });
    createFabricServices();
    createFabricExperienceServices();
    createExperienceAnalysisAction();
    createGeneratePlanAction();
  }

  /**
   * @brief Stop runtime work and join its workers while this node remains alive.
   * @note Safe to call repeatedly, including before initialize().
   */
  void shutdownRuntime()
  {
    {
      std::lock_guard<std::mutex> lock(experience_analysis_mutex_);
      experience_analysis_shutdown_ = true;
      if (experience_analysis_job_)
      {
        experience_analysis_job_->cancel();
        experience_analysis_job_.reset();
      }
      experience_analysis_goal_.reset();
      experience_analysis_reserved_ = false;
    }
    if (runtime_)
    {
      runtime_->shutdownRuntime();
    }
  }

  /**
   * @brief Access the runtime for additional in-process adapters.
   * @return A reference valid only while this node and its runtime remain alive.
   * @throws std::runtime_error If initialize() has not created the runtime.
   */
  FabricRuntime& runtime()
  {
    if (!runtime_)
    {
      throw std::runtime_error("Fabric has not been initialized");
    }
    return *runtime_;
  }

private:
  /** @brief Register plan submission, cancellation, completion, status, and parsing services. */
  void createFabricServices()
  {
    snapshot_callback_group_ = this->create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
    submit_plan_server_ = this->create_service<SubmitFabricPlan>(
        "/fabric/plan/submit", std::bind(&Fabric::submitPlanCallback, this, std::placeholders::_1, std::placeholders::_2));
    cancel_server_ = this->create_service<CancelFabricPlan>(
        "/fabric/plan/cancel", std::bind(&Fabric::cancelPlanCallback, this, std::placeholders::_1, std::placeholders::_2));
    completion_server_ = this->create_service<CompleteFabric>(
        "/fabric/plan/set_completion", std::bind(&Fabric::setCompleteCallback, this, std::placeholders::_1, std::placeholders::_2));
    get_plan_status_server_ = this->create_service<GetPlanStatus>(
        "/fabric/plan/get_status", std::bind(&Fabric::getPlanStatusCallback, this, std::placeholders::_1, std::placeholders::_2));
    get_plan_snapshot_server_ = this->create_service<GetFabricPlanSnapshot>(
        "/fabric/plan/get_snapshot", std::bind(&Fabric::getPlanSnapshotCallback, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, snapshot_callback_group_);
    parse_plan_server_ = this->create_service<ParsePlan>("/fabric/plan/parse",
                                                         std::bind(&Fabric::parsePlanCallback, this, std::placeholders::_1, std::placeholders::_2));
    validate_plan_server_ = this->create_service<ValidatePlan>(
        "/fabric/plan/validate", std::bind(&Fabric::validatePlanCallback, this, std::placeholders::_1, std::placeholders::_2));
  }

  /** @brief Register scoring, explanation, epoch, and external-feedback services. */
  void createFabricExperienceServices()
  {
    rcl_interfaces::msg::ParameterDescriptor artifact_descriptor;
    artifact_descriptor.read_only = true;
    expose_experience_artifacts_ = this->declare_parameter<bool>("experience.services.expose_artifacts", true, artifact_descriptor);
    experience_artifact_callback_group_ = this->create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
    const auto list_artifacts_name = this->declare_parameter<std::string>("experience.services.list_artifacts", "/fabric/experience/list_artifacts");
    const auto get_artifact_name = this->declare_parameter<std::string>("experience.services.get_artifact", "/fabric/experience/get_artifact");
    list_experience_artifacts_service_ = this->create_service<ListExperienceArtifacts>(
        list_artifacts_name, std::bind(&Fabric::handleListExperienceArtifacts, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, experience_artifact_callback_group_);
    get_experience_artifact_service_ = this->create_service<GetExperienceArtifact>(
        get_artifact_name, std::bind(&Fabric::handleGetExperienceArtifact, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, experience_artifact_callback_group_);
    experience_history_callback_group_ = this->create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
    const auto history_name = this->declare_parameter<std::string>("experience.services.get_history", "/fabric/experience/get_history");
    get_experience_history_service_ = this->create_service<GetExperienceHistory>(
        history_name, std::bind(&Fabric::handleGetExperienceHistory, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, experience_history_callback_group_);
    expose_experience_export_ = this->declare_parameter<bool>("experience.services.expose_export", false, artifact_descriptor);
    experience_export_callback_group_ = this->create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
    const auto export_name = this->declare_parameter<std::string>("experience.services.get_export", "/fabric/experience/get_export");
    get_experience_export_service_ = this->create_service<GetExperienceExport>(
        export_name, std::bind(&Fabric::handleGetExperienceExport, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, experience_export_callback_group_);
    experience_export_timer_ =
        this->create_wall_timer(std::chrono::milliseconds(100), [this]() { experience_export_.update(); }, experience_export_callback_group_);
    experience_graph_callback_group_ = this->create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
    const auto nodes_name = this->declare_parameter<std::string>("experience.services.get_nodes", "/fabric/experience/get_nodes");
    const auto edges_name = this->declare_parameter<std::string>("experience.services.get_edges", "/fabric/experience/get_edges");
    const auto communities_name = this->declare_parameter<std::string>("experience.services.get_communities", "/fabric/experience/get_communities");
    get_experience_nodes_service_ = this->create_service<GetExperienceNodes>(
        nodes_name, std::bind(&Fabric::handleGetExperienceNodes, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, experience_graph_callback_group_);
    get_experience_edges_service_ = this->create_service<GetExperienceEdges>(
        edges_name, std::bind(&Fabric::handleGetExperienceEdges, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, experience_graph_callback_group_);
    get_experience_communities_service_ = this->create_service<GetExperienceCommunities>(
        communities_name, std::bind(&Fabric::handleGetExperienceCommunities, this, std::placeholders::_1, std::placeholders::_2),
        rmw_qos_profile_services_default, experience_graph_callback_group_);
    const auto info_name = this->declare_parameter<std::string>("experience.services.get_info", "/fabric/experience/get_info");
    get_experience_info_service_ = this->create_service<GetExperienceInfo>(
        info_name, std::bind(&Fabric::handleGetExperienceInfo, this, std::placeholders::_1, std::placeholders::_2), rmw_qos_profile_services_default,
        snapshot_callback_group_);
    get_plan_score_explanation_service_ = this->create_service<GetPlanScoreExplanation>(
        "/fabric/experience/score_explanation",
        std::bind(&Fabric::handleGetPlanScoreExplanation, this, std::placeholders::_1, std::placeholders::_2));
    score_plan_service_ = this->create_service<ScorePlan>("/fabric/experience/score",
                                                          std::bind(&Fabric::handleScorePlan, this, std::placeholders::_1, std::placeholders::_2));
    get_scoring_epoch_service_ = this->create_service<GetScoringEpoch>(
        "/fabric/experience/get_scoring_epoch", std::bind(&Fabric::handleGetScoringEpoch, this, std::placeholders::_1, std::placeholders::_2));
    record_plan_feedback_service_ = this->create_service<RecordPlanFeedback>(
        "/fabric/experience/record_plan_feedback", std::bind(&Fabric::handleRecordPlanFeedback, this, std::placeholders::_1, std::placeholders::_2));
    record_scoring_epoch_service_ = this->create_service<RecordScoringEpoch>(
        "/fabric/experience/record_scoring_epoch", std::bind(&Fabric::handleRecordScoringEpoch, this, std::placeholders::_1, std::placeholders::_2));
  }

  void createExperienceAnalysisAction()
  {
    rcl_interfaces::msg::ParameterDescriptor descriptor;
    descriptor.read_only = true;
    expose_experience_analysis_ = this->declare_parameter<bool>("experience.services.expose_analysis", true, descriptor);
    const auto name = this->declare_parameter<std::string>("experience.services.analyze", "/fabric/experience/analyze");
    experience_analysis_callback_group_ = this->create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
    experience_analysis_server_ = rclcpp_action::create_server<AnalyzeExperience>(
        shared_from_this(), name, std::bind(&Fabric::handleExperienceAnalysisGoal, this, std::placeholders::_1, std::placeholders::_2),
        std::bind(&Fabric::handleExperienceAnalysisCancel, this, std::placeholders::_1),
        std::bind(&Fabric::handleExperienceAnalysisAccepted, this, std::placeholders::_1), rcl_action_server_get_default_options(),
        experience_analysis_callback_group_);
    experience_analysis_timer_ = this->create_wall_timer(std::chrono::milliseconds(100), std::bind(&Fabric::updateExperienceAnalysis, this),
                                                         experience_analysis_callback_group_);
  }

  bool experienceAnalysisGoalValid(const AnalyzeExperience::Goal& goal, bool busy) const
  {
    if (experience_analysis_shutdown_)
    {
      return false;
    }
    return fabric::server::experience_analysis::validGoal(goal, expose_experience_analysis_, experience_instance_id_,
                                                          runtime_->experienceHistoryDatabasePath().has_value(),
                                                          runtime_->experienceArtifactRoot(true).has_value(), expose_experience_artifacts_, busy);
  }

  rclcpp_action::GoalResponse handleExperienceAnalysisGoal(const rclcpp_action::GoalUUID&, std::shared_ptr<const AnalyzeExperience::Goal> goal)
  {
    std::lock_guard<std::mutex> lock(experience_analysis_mutex_);
    if (!experienceAnalysisGoalValid(*goal, experience_analysis_reserved_ || experience_analysis_goal_ || experience_analysis_job_))
    {
      return rclcpp_action::GoalResponse::REJECT;
    }
    experience_analysis_reserved_ = true;
    return rclcpp_action::GoalResponse::ACCEPT_AND_EXECUTE;
  }

  rclcpp_action::CancelResponse handleExperienceAnalysisCancel(const std::shared_ptr<GoalHandleAnalyzeExperience> goal)
  {
    std::lock_guard<std::mutex> lock(experience_analysis_mutex_);
    return goal == experience_analysis_goal_ ? rclcpp_action::CancelResponse::ACCEPT : rclcpp_action::CancelResponse::REJECT;
  }

  void handleExperienceAnalysisAccepted(const std::shared_ptr<GoalHandleAnalyzeExperience> goal)
  {
    std::lock_guard<std::mutex> lock(experience_analysis_mutex_);
    experience_analysis_reserved_ = false;
    experience_analysis_goal_ = goal;
    try
    {
      const auto request = goal->get_goal();
      if (!experienceAnalysisGoalValid(*request, false))
      {
        throw std::runtime_error("Experience analysis is unavailable");
      }
      const auto database = runtime_->experienceHistoryDatabasePath();
      const auto audits = runtime_->experienceArtifactRoot(true);
      if (!database)
      {
        throw std::runtime_error("Experience analysis is unavailable");
      }
      const auto worker = std::filesystem::path(ament_index_cpp::get_package_prefix("fabric_server")) / "lib/fabric_server/"
                                                                                                        "experience_analysis_worker.py";
      experience_analysis_job_ = std::make_unique<fabric::server::experience_export::Job>(
          worker,
          std::vector<std::string>{ database->string(), audits ? audits->string() : "", "", std::to_string(request->report),
                                    std::to_string(request->high_prompt_chars), std::to_string(request->low_signal_items),
                                    std::to_string(::getpid()) },
          true, 4 * 1024 * 1024);
      auto feedback = std::make_shared<AnalyzeExperience::Feedback>();
      feedback->stage = "Capturing and analyzing";
      goal->publish_feedback(feedback);
    }
    catch (const std::exception&)
    {
      auto result = std::make_shared<AnalyzeExperience::Result>();
      result->instance_id = experience_instance_id_;
      result->message = "Experience analysis could not start";
      experience_analysis_job_.reset();
      experience_analysis_goal_.reset();
      try
      {
        goal->abort(result);
      }
      catch (const std::exception& error)
      {
        RCLCPP_WARN(this->get_logger(), "Could not report Experience analysis failure: %s", error.what());
      }
    }
  }

  void updateExperienceAnalysis()
  {
    std::lock_guard<std::mutex> lock(experience_analysis_mutex_);
    if (!experience_analysis_goal_ || !experience_analysis_job_)
    {
      return;
    }
    if (experience_analysis_goal_->is_canceling())
    {
      experience_analysis_job_->cancel("Experience analysis canceled");
    }
    else if (std::chrono::steady_clock::now() - experience_analysis_job_->created() > std::chrono::seconds(30))
    {
      experience_analysis_job_->cancel("Experience analysis timed out");
    }
    experience_analysis_job_->update();
    if (!experience_analysis_job_->finished())
    {
      return;
    }
    auto result = std::make_shared<AnalyzeExperience::Result>();
    result->instance_id = experience_instance_id_;
    const auto goal = experience_analysis_goal_;
    const bool canceled = goal->is_canceling();
    if (canceled)
    {
      result->message = "Experience analysis canceled";
    }
    else if (!experience_analysis_job_->error().empty())
    {
      result->message = experience_analysis_job_->error();
    }
    else
    {
      result->success = true;
      const auto& bytes = experience_analysis_job_->bytes();
      result->report_json.assign(bytes.begin(), bytes.end());
    }
    experience_analysis_job_.reset();
    experience_analysis_goal_.reset();
    try
    {
      if (canceled)
      {
        goal->canceled(result);
      }
      else if (!result->success)
      {
        goal->abort(result);
      }
      else
      {
        goal->succeed(result);
      }
    }
    catch (const std::exception& error)
    {
      RCLCPP_WARN(this->get_logger(), "Could not report Experience analysis result: %s", error.what());
    }
  }

  /** @brief Register the plan-generation action and its goal lifecycle callbacks. */
  void createGeneratePlanAction()
  {
    generate_plan_server_ = rclcpp_action::create_server<GeneratePlan>(
        shared_from_this(), "/fabric/plan/generate", std::bind(&Fabric::handleGeneratePlanGoal, this, std::placeholders::_1, std::placeholders::_2),
        std::bind(&Fabric::handleGeneratePlanCancel, this, std::placeholders::_1),
        std::bind(&Fabric::handleGeneratePlanAccepted, this, std::placeholders::_1));
  }

  /**
   * @brief Accept nonempty generation goals only when the runtime is ready.
   * @param goal Requested task and generation options.
   * @return Whether ROS should accept and execute the goal.
   */
  rclcpp_action::GoalResponse handleGeneratePlanGoal(const rclcpp_action::GoalUUID&, std::shared_ptr<const GeneratePlan::Goal> goal)
  {
    return runtime_->ready() && !goal->task.empty() ? rclcpp_action::GoalResponse::ACCEPT_AND_EXECUTE : rclcpp_action::GoalResponse::REJECT;
  }

  /** @brief Accept cancellation; the runtime observes it through the goal callback. */
  rclcpp_action::CancelResponse handleGeneratePlanCancel(const std::shared_ptr<GoalHandleGeneratePlan>)
  {
    return rclcpp_action::CancelResponse::ACCEPT;
  }

  /**
   * @brief Convert an internal generation stage to a ROS FabricStatus code.
   * @param stage Runtime progress stage.
   * @return Corresponding status code, or UNKNOWN for an unrecognized stage.
   */
  static uint8_t generationStatusCode(GenerationStage stage)
  {
    using Status = fabric_msgs::msg::FabricStatus;
    switch (stage)
    {
      case GenerationStage::Requested:
        return Status::GENERATION_REQUESTED;
      case GenerationStage::InformationCollected:
        return Status::INFORMATION_COLLECTED;
      case GenerationStage::PlansScored:
        return Status::PLANS_SCORED;
      case GenerationStage::PlanSelected:
        return Status::PLAN_SELECTED;
      case GenerationStage::Complete:
        return Status::GENERATION_COMPLETE;
    }
    return Status::UNKNOWN;
  }

  /**
   * @brief Translate an accepted goal into runtime work and wire ROS feedback/results.
   * @param goal_handle Goal retained by callbacks until generation completes.
   * @note Runtime workers invoke progress and completion; no detached thread is created here.
   */
  void handleGeneratePlanAccepted(const std::shared_ptr<GoalHandleGeneratePlan> goal_handle)
  {
    const auto goal = goal_handle->get_goal();
    const auto context = this->get_node_base_interface()->get_context();

    GenerationCallbacks callbacks;

    callbacks.cancelled = [goal_handle]() { return goal_handle->is_canceling(); };

    callbacks.progress = [goal_handle, context](const GenerationProgress& progress) {
      if (rclcpp::ok(context) && goal_handle->is_active())
      {
        auto feedback = std::make_shared<GeneratePlan::Feedback>();
        feedback->status.code = generationStatusCode(progress.stage);
        feedback->status.plan_id = progress.plan_id;
        goal_handle->publish_feedback(feedback);
      }
    };

    callbacks.complete = [goal_handle, context, header = goal->header](const GenerationResult& generated) {
      if (!rclcpp::ok(context) || !goal_handle->is_active())
      {
        return;
      }
      auto result = std::make_shared<GeneratePlan::Result>();
      result->header = header;
      result->plan = generated.plan;
      result->reasoning = generated.reasoning;
      result->plan_id = generated.plan_id;
      if (goal_handle->is_canceling())
      {
        goal_handle->canceled(result);
      }
      else if (generated.state == GenerationResult::State::Succeeded)
      {
        goal_handle->succeed(result);
      }
      else
      {
        goal_handle->abort(result);
      }
    };

    // try to start generation. or complete immediately if it fails.
    try
    {
      if (runtime_->startGeneration(GenerationRequest{ goal->task, goal->uuid, goal->flush, goal->auto_queue }, callbacks))
      {
        return;
      }
    }
    catch (const std::exception& error)
    {
      RCLCPP_ERROR(this->get_logger(), "Unable to start generation: %s", error.what());
    }

    // if we reach this point, generation could not be started, so complete immediately with an empty result.
    callbacks.complete(GenerationResult{});
  }

  /**
   * @brief Convert a submission to an internal plan and enqueue it through the runtime.
   * @param request Plan XML and optional generation metadata.
   * @param response Receives the execution plan ID or a submission error.
   */
  void submitPlanCallback(const std::shared_ptr<SubmitFabricPlan::Request> request, std::shared_ptr<SubmitFabricPlan::Response> response)
  {
    fabric::plan::Plan plan;
    plan.plan = request->plan;
    plan.metadata.planning_request_id = request->metadata.planning_request_id;
    plan.metadata.candidate_plan_id = request->metadata.candidate_plan_id;
    plan.metadata.graph_hash = request->metadata.graph_hash;
    try
    {
      response->plan_id = runtime_->submitPlan(std::move(plan));
      response->error.clear();
    }
    catch (const std::exception& error)
    {
      response->plan_id.clear();
      response->error = error.what();
    }
  }

  /**
   * @brief Convert parsed internal connections to ROS connection messages without dispatch.
   * @param request Plan XML to parse.
   * @param response Receives connections or a parsing error.
   */
  void parsePlanCallback(const std::shared_ptr<ParsePlan::Request> request, std::shared_ptr<ParsePlan::Response> response)
  {
    try
    {
      const auto plan = runtime_->parsePlan(request->plan);
      response->success = true;
      response->error.clear();

      for (const auto& entry : plan.connections)
      {
        response->connections.push_back(fabric::server::plan_snapshot::toFabricConnection(entry.second));
      }
    }
    catch (const std::exception& error)
    {
      response->success = false;
      response->error = error.what();
      response->connections.clear();
    }
  }

  /** @brief Validate a plan synchronously without queueing or executing it. */
  void validatePlanCallback(const std::shared_ptr<ValidatePlan::Request> request, std::shared_ptr<ValidatePlan::Response> response)
  {
    const int timeout_sec = static_cast<int>(this->get_parameter("validation.discovery_timeout_sec").as_int());
    try
    {
      const auto result = runtime_->validatePlan(request->plan, timeout_sec);
      response->completed = result.completed;
      response->valid = result.valid;
      response->message = result.message;
    }
    catch (const std::exception& error)
    {
      response->completed = false;
      response->valid = false;
      response->message = error.what();
    }
  }

  /**
   * @brief Forward execution-plan cancellation to the runtime.
   * @param request Execution plan ID to cancel.
   * @param response Reports whether a current or queued plan matched.
   */
  void cancelPlanCallback(const std::shared_ptr<CancelFabricPlan::Request> request, std::shared_ptr<CancelFabricPlan::Response> response)
  {
    response->success = runtime_->cancelPlan(request->plan_id);
  }

  /**
   * @brief Forward a completion notification for the current execution plan.
   * @param request Plan ID reported as complete.
   */
  void setCompleteCallback(const std::shared_ptr<CompleteFabric::Request> request, std::shared_ptr<CompleteFabric::Response>)
  {
    if (!runtime_->completePlan(request->plan_id))
    {
      RCLCPP_WARN(this->get_logger(), "[server] Received plan id does not match the current plan id");
    }
  }

  /**
   * @brief Convert a runtime plan snapshot to a timestamped ROS status response.
   * @param request Plan or bond ID; both empty selects the current plan.
   * @param response Receives status and any applicable validation rejections.
   */
  void getPlanStatusCallback(const std::shared_ptr<GetPlanStatus::Request> request, std::shared_ptr<GetPlanStatus::Response> response)
  {
    response->header.stamp = this->now();
    const auto plan = runtime_->getPlanStatus(request->plan_id, request->bond_id);
    response->rejected_list.clear();
    if (!plan)
    {
      response->status.code = fabric_msgs::msg::FabricStatus::UNKNOWN;
      return;
    }
    response->status = fabric::server::status::toFabricStatusMsg(*plan);
    if (fabric::server::status::shouldExposeRejectedList(*plan))
    {
      response->rejected_list = plan->rejected_list;
    }
  }

  template <typename Request, typename Response, typename Callback>
  void withExperienceArtifactRoot(const Request& request, Response& response, Callback callback)
  {
    response.instance_id = experience_instance_id_;
    if (!request.expected_instance_id.empty() && request.expected_instance_id != experience_instance_id_)
    {
      response.message = "Fabric instance does not match the requested Experience instance";
      return;
    }
    if (!expose_experience_artifacts_)
    {
      response.message = "Experience artifact inspection is disabled";
      return;
    }
    try
    {
      const auto kind = fabric::server::experience_artifacts::kindFromValue(request.kind);
      const auto root = runtime_->experienceArtifactRoot(kind == fabric::server::experience_artifacts::Kind::PromptAudit);
      if (!root)
      {
        response.message = "Experience artifact source is unavailable";
        return;
      }
      callback(*root);
    }
    catch (const std::exception& error)
    {
      response.message = error.what();
    }
  }

  void handleListExperienceArtifacts(const std::shared_ptr<ListExperienceArtifacts::Request> request,
                                     std::shared_ptr<ListExperienceArtifacts::Response> response)
  {
    withExperienceArtifactRoot(*request, *response, [&](const std::filesystem::path& root) {
      fabric::server::experience_artifacts::populateList(experience_artifact_snapshots_, root, *request, *response);
    });
  }

  void handleGetExperienceArtifact(const std::shared_ptr<GetExperienceArtifact::Request> request,
                                   std::shared_ptr<GetExperienceArtifact::Response> response)
  {
    withExperienceArtifactRoot(*request, *response, [&](const std::filesystem::path& root) {
      fabric::server::experience_artifacts::populateContent(experience_artifact_snapshots_, root, *request, *response);
    });
  }

  void handleGetExperienceHistory(const std::shared_ptr<GetExperienceHistory::Request> request,
                                  std::shared_ptr<GetExperienceHistory::Response> response)
  {
    response->instance_id = experience_instance_id_;
    const auto path = runtime_->experienceHistoryDatabasePath();
    if (!path)
    {
      response->message = "Experience history is unavailable";
      return;
    }
    fabric::server::experience_history::populatePage(experience_history_snapshots_, *path, experience_instance_id_, *request, *response);
  }

  void handleGetExperienceExport(const std::shared_ptr<GetExperienceExport::Request> request, std::shared_ptr<GetExperienceExport::Response> response)
  {
    const auto worker = std::filesystem::path(ament_index_cpp::get_package_prefix("fabric_server")) / "lib/fabric_server/experience_export_worker";
    experience_export_.handle(*request, *response, expose_experience_export_, experience_instance_id_, runtime_->experienceHistoryDatabasePath(),
                              worker, expose_experience_artifacts_ ? runtime_->experienceArtifactRoot(true) : std::nullopt,
                              expose_experience_artifacts_ ? runtime_->experienceArtifactRoot(false) : std::nullopt);
  }

  void handleGetExperienceNodes(const std::shared_ptr<GetExperienceNodes::Request> request, std::shared_ptr<GetExperienceNodes::Response> response)
  {
    fabric::server::experience_graph::populatePage(runtime_->experienceGraphSnapshot(), experience_instance_id_, *request, *response,
                                                   &fabric::server::experience_graph::Snapshot::nodes);
  }

  void handleGetExperienceEdges(const std::shared_ptr<GetExperienceEdges::Request> request, std::shared_ptr<GetExperienceEdges::Response> response)
  {
    fabric::server::experience_graph::populatePage(runtime_->experienceGraphSnapshot(), experience_instance_id_, *request, *response,
                                                   &fabric::server::experience_graph::Snapshot::edges);
  }

  void handleGetExperienceCommunities(const std::shared_ptr<GetExperienceCommunities::Request> request,
                                      std::shared_ptr<GetExperienceCommunities::Response> response)
  {
    fabric::server::experience_graph::populatePage(runtime_->experienceGraphSnapshot(), experience_instance_id_, *request, *response,
                                                   &fabric::server::experience_graph::Snapshot::communities);
  }

  void handleGetExperienceInfo(const std::shared_ptr<GetExperienceInfo::Request>, std::shared_ptr<GetExperienceInfo::Response> response)
  {
    response->api_version = 1;
    response->instance_id = experience_instance_id_;
    response->node_name = this->get_fully_qualified_name();
    response->fabric_ready = runtime_->ready();
    response->experience_enabled = runtime_->experienceEnabled();
    response->experience_ready = runtime_->experienceReady();
  }

  /** @brief Return a nonblocking snapshot of the current dequeued plan and its intended connections. */
  void getPlanSnapshotCallback(const std::shared_ptr<GetFabricPlanSnapshot::Request>, std::shared_ptr<GetFabricPlanSnapshot::Response> response)
  {
    const auto snapshot = runtime_->getCurrentPlanSnapshot();
    fabric::server::plan_snapshot::populateResponse(snapshot.get(), *response);
  }

  /**
   * @brief Serve stored internal score explanations as ROS messages.
   * @param request Candidate identity and optional node ID.
   * @param response Receives plan/node explanations or availability information.
   */
  void handleGetPlanScoreExplanation(const std::shared_ptr<GetPlanScoreExplanation::Request> request,
                                     std::shared_ptr<GetPlanScoreExplanation::Response> response)
  {
    namespace services = fabric::server::score_services;
    if (!runtime_->experienceReady())
    {
      services::setGetPlanScoreExplanationUnavailable(*response);
      return;
    }
    const auto bundle = runtime_->readScoreExplanation({ request->planning_request_id, request->candidate_plan_id, request->graph_hash });
    if (!bundle)
    {
      services::setGetPlanScoreExplanationNotFound(*response);
      return;
    }
    std::optional<fabric::experience::PlanNodeScoreExplanationRecord> node;
    if (!request->candidate_node_id.empty())
    {
      node = runtime_->readNodeScoreExplanation(
          { request->planning_request_id, request->candidate_plan_id, request->graph_hash, request->candidate_node_id });
    }
    services::populateGetPlanScoreExplanationResponse(*bundle, node, *response);
    if (!request->candidate_node_id.empty() && !node)
    {
      services::setGetPlanScoreExplanationNodeMissing(*response);
    }
  }

  /**
   * @brief Convert a score request and return runtime scoring results without execution.
   * @param request Task, plan XML, and optional candidate/node identities.
   * @param response Receives converted explanations or a scoring error.
   */
  void handleScorePlan(const std::shared_ptr<ScorePlan::Request> request, std::shared_ptr<ScorePlan::Response> response)
  {
    namespace services = fabric::server::score_services;
    if (!runtime_->experienceReady())
    {
      services::setScorePlanUnavailable(*response);
      return;
    }
    if (const auto error = services::validateScorePlanRequest(*request))
    {
      services::setScorePlanFailure(*response, *error);
      return;
    }
    try
    {
      const auto now = this->now();
      fabric::planning::Request scoring_request;
      scoring_request.planning_request_id =
          request->planning_request_id.empty() ? fabric::server::feedback::generatePlanningRequestId(now) : request->planning_request_id;
      scoring_request.task_description = request->task_description;
      scoring_request.recorded_at_sec = static_cast<int32_t>(now.seconds());
      scoring_request.recorded_at_nanosec = static_cast<uint32_t>(now.nanoseconds() % 1000000000ULL);
      const auto result = runtime_->scorePlan(scoring_request, request->candidate_plan_id, request->plan_xml);
      services::populateScorePlanResponse(fabric::server::feedback::buildScoreExplanationBundle(scoring_request, result), result,
                                          request->candidate_node_id, *response);
    }
    catch (const std::exception& error)
    {
      services::setScorePlanFailure(*response, error.what());
    }
  }

  /**
   * @brief Convert a stored scoring epoch and its feedback summaries to a ROS response.
   * @param request Epoch ID to retrieve.
   * @param response Receives the epoch or a missing/unavailable status.
   */
  void handleGetScoringEpoch(const std::shared_ptr<GetScoringEpoch::Request> request, std::shared_ptr<GetScoringEpoch::Response> response)
  {
    namespace services = fabric::server::score_services;
    if (!runtime_->experienceReady())
    {
      services::setGetScoringEpochUnavailable(*response);
      return;
    }
    if (request->epoch_id.empty())
    {
      services::setGetScoringEpochMissingId(*response);
      return;
    }
    const auto record = runtime_->readScoringEpoch(request->epoch_id);
    if (!record)
    {
      services::setGetScoringEpochNotFound(*response);
      return;
    }
    response->found = true;
    response->message = "scoring epoch loaded";
    response->epoch_id = record->epoch_id;
    response->strategy_name = record->strategy_name;
    response->calibration_version = record->calibration_version;
    response->normalizer_version = record->normalizer_version;
    response->estimator_version = record->estimator_version;
    response->weight_version = record->weight_version;
    response->uncertainty_weight_locked = record->uncertainty_weight_locked;
    response->calibration_summary = record->calibration_summary;
    response->selection_bias_summary = record->selection_bias_summary;
    response->active = record->active;
    response->start_sec = record->start_sec;
    response->start_nanosec = record->start_nanosec;
    response->end_sec = record->end_sec;
    response->end_nanosec = record->end_nanosec;
    response->recorded_at_sec = record->recorded_at_sec;
    response->recorded_at_nanosec = record->recorded_at_nanosec;
    response->provenance = record->provenance;
  }

  /**
   * @brief Convert an epoch update while retaining unspecified stored fields.
   * @param request Epoch identity and metadata updates.
   * @param response Reports whether the epoch existed and was stored.
   */
  void handleRecordScoringEpoch(const std::shared_ptr<RecordScoringEpoch::Request> request, std::shared_ptr<RecordScoringEpoch::Response> response)
  {
    namespace services = fabric::server::score_services;
    if (!runtime_->experienceReady())
    {
      services::setRecordScoringEpochUnavailable(*response);
      return;
    }
    if (request->epoch_id.empty())
    {
      services::setRecordScoringEpochMissingId(*response);
      return;
    }
    const auto existing = runtime_->readRawScoringEpoch(request->epoch_id);
    const auto now = this->now();
    const auto record = services::buildScoringEpochRecord(existing, *request, static_cast<int32_t>(now.seconds()),
                                                          static_cast<uint32_t>(now.nanoseconds() % 1000000000ULL));
    services::populateRecordScoringEpochResponse(existing.has_value(), runtime_->recordScoringEpoch(record), *response);
  }

  /**
   * @brief Convert external plan feedback while retaining prior score and runtime fields.
   * @param request Candidate identity, observed outcome, and optional feedback fields.
   * @param response Reports whether prior feedback existed and the update was stored.
   */
  void handleRecordPlanFeedback(const std::shared_ptr<RecordPlanFeedback::Request> request, std::shared_ptr<RecordPlanFeedback::Response> response)
  {
    namespace services = fabric::server::score_services;
    if (!runtime_->experienceReady())
    {
      services::setRecordPlanFeedbackUnavailable(*response);
      return;
    }
    if (const auto error = services::validateRecordPlanFeedbackRequest(*request))
    {
      response->stored = false;
      response->found_existing = false;
      response->message = *error;
      return;
    }
    const auto existing = runtime_->readScoreExplanation(services::buildPlanFeedbackQuery(*request));
    const auto now = this->now();
    const auto record = services::buildPlanFeedbackRecord(existing, *request, static_cast<int32_t>(now.seconds()),
                                                          static_cast<uint32_t>(now.nanoseconds() % 1000000000ULL));
    services::populateRecordPlanFeedbackResponse(existing.has_value(), runtime_->recordPlanFeedback(record), *response);
  }

  rclcpp::Publisher<fabric_msgs::msg::FabricStatus>::SharedPtr fabric_status_pub_;
  const std::string experience_instance_id_ = []() {
    uuid_t identifier;
    uuid_generate_random(identifier);
    char text[37];
    uuid_unparse_lower(identifier, text);
    return std::string(text);
  }();
  rclcpp::CallbackGroup::SharedPtr snapshot_callback_group_;
  rclcpp::CallbackGroup::SharedPtr experience_graph_callback_group_;
  rclcpp::CallbackGroup::SharedPtr experience_artifact_callback_group_;
  rclcpp::CallbackGroup::SharedPtr experience_history_callback_group_;
  rclcpp::CallbackGroup::SharedPtr experience_export_callback_group_;
  rclcpp::CallbackGroup::SharedPtr experience_analysis_callback_group_;
  bool expose_experience_artifacts_{ false };
  bool expose_experience_export_{ false };
  bool expose_experience_analysis_{ false };
  bool experience_analysis_reserved_{ false };
  std::mutex experience_analysis_mutex_;
  std::unique_ptr<fabric::server::experience_export::Job> experience_analysis_job_;
  bool experience_analysis_shutdown_{ false };
  std::shared_ptr<GoalHandleAnalyzeExperience> experience_analysis_goal_;
  rclcpp_action::Server<AnalyzeExperience>::SharedPtr experience_analysis_server_;
  rclcpp::TimerBase::SharedPtr experience_analysis_timer_;
  fabric::server::experience_artifacts::SnapshotCache experience_artifact_snapshots_;
  fabric::server::experience_history::SnapshotCache experience_history_snapshots_;
  fabric::server::experience_export::Service experience_export_;
  rclcpp::Service<ListExperienceArtifacts>::SharedPtr list_experience_artifacts_service_;
  rclcpp::Service<GetExperienceArtifact>::SharedPtr get_experience_artifact_service_;
  rclcpp::Service<GetExperienceHistory>::SharedPtr get_experience_history_service_;
  rclcpp::Service<GetExperienceExport>::SharedPtr get_experience_export_service_;
  rclcpp::TimerBase::SharedPtr experience_export_timer_;
  rclcpp::Service<GetExperienceInfo>::SharedPtr get_experience_info_service_;
  rclcpp::Service<GetExperienceNodes>::SharedPtr get_experience_nodes_service_;
  rclcpp::Service<GetExperienceEdges>::SharedPtr get_experience_edges_service_;
  rclcpp::Service<GetExperienceCommunities>::SharedPtr get_experience_communities_service_;
  rclcpp::Service<SubmitFabricPlan>::SharedPtr submit_plan_server_;
  rclcpp::Service<CancelFabricPlan>::SharedPtr cancel_server_;
  rclcpp::Service<CompleteFabric>::SharedPtr completion_server_;
  rclcpp::Service<GetPlanStatus>::SharedPtr get_plan_status_server_;
  rclcpp::Service<GetFabricPlanSnapshot>::SharedPtr get_plan_snapshot_server_;
  rclcpp::Service<ParsePlan>::SharedPtr parse_plan_server_;
  rclcpp::Service<ValidatePlan>::SharedPtr validate_plan_server_;
  rclcpp::Service<GetPlanScoreExplanation>::SharedPtr get_plan_score_explanation_service_;
  rclcpp::Service<ScorePlan>::SharedPtr score_plan_service_;
  rclcpp::Service<GetScoringEpoch>::SharedPtr get_scoring_epoch_service_;
  rclcpp::Service<RecordPlanFeedback>::SharedPtr record_plan_feedback_service_;
  rclcpp::Service<RecordScoringEpoch>::SharedPtr record_scoring_epoch_service_;
  rclcpp_action::Server<GeneratePlan>::SharedPtr generate_plan_server_;
  std::unique_ptr<FabricRuntime> runtime_;
};
}  // namespace fabric
