#pragma once

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <uuid/uuid.h>
#include <fabric_server/utils/experience_export_job.hpp>

namespace fabric::server::experience_export
{
class Service
{
public:
  void update()
  {
    if (!job_) {
      return;
    }
    if (!job_->finished() &&
      std::chrono::steady_clock::now() - job_->created() > std::chrono::seconds(30))
    {
      job_->cancel("Experience export timed out");
    }
    job_->update();
    if (job_->finished() &&
      std::chrono::steady_clock::now() - job_->created() > std::chrono::seconds(90))
    {
      job_.reset();
      id_.clear();
    }
  }

  template<typename Request, typename Response>
  void handle(
    const Request & request, Response & response, bool enabled, const std::string & instance,
    const std::optional<std::filesystem::path> & database, const std::filesystem::path & worker,
    const std::optional<std::filesystem::path> & audits,
    const std::optional<std::filesystem::path> & plans)
  {
    response.instance_id = instance;
    try {
      update();
      if (!enabled) {
        throw std::runtime_error("Experience database export is disabled");
      }
      if (request.expected_instance_id.empty() || request.expected_instance_id != instance) {
        throw std::invalid_argument(
            "Fabric instance does not match the requested Experience instance");
      }
      if (request.action == Request::START) {
        if (!request.job_id.empty() || request.offset != 0) {
          throw std::invalid_argument("New exports cannot specify a job ID or offset");
        }
        if (job_) {
          throw std::runtime_error("An Experience export is already active");
        }
        if (!database || !audits || !plans) {
          throw std::runtime_error("Experience database or artifact sources are unavailable");
        }
        uuid_t identifier;
        uuid_generate_random(identifier);
        char text[37];
        uuid_unparse_lower(identifier, text);
        job_ = std::make_unique<Job>(worker, *database, *audits, *plans);
        id_ = text;
      } else if (!job_ || request.job_id.empty() || request.job_id != id_) {
        throw std::invalid_argument("Experience export job is unavailable or expired");
      }

      response.job_id = id_;
      if (request.action == Request::CANCEL) {
        job_->cancel();
      } else if (request.action == Request::RELEASE) {
        if (!job_->finished()) {
          throw std::runtime_error("Experience export is still running");
        }
        job_.reset();
        id_.clear();
        response.success = true;
        return;
      } else if (request.action != Request::START && request.action != Request::POLL) {
        throw std::invalid_argument("Unknown Experience export action");
      }

      job_->update();
      response.success = true;
      if (!job_->finished()) {
        response.state = Response::RUNNING;
      } else if (!job_->error().empty()) {
        response.state = Response::FAILED;
        response.message = job_->error();
      } else {
        response.state = Response::READY;
        const auto & bytes = job_->bytes();
        if (request.offset > bytes.size()) {
          throw std::invalid_argument("Export offset is outside the database snapshot");
        }
        const auto limit = request.max_bytes == 0 ? 16384u : std::min(request.max_bytes, 32768u);
        const auto end = std::min(bytes.size(), static_cast<std::size_t>(request.offset) + limit);
        response.data.assign(bytes.begin() + request.offset, bytes.begin() + end);
        response.total_bytes = static_cast<std::uint32_t>(bytes.size());
        response.next_offset = static_cast<std::uint32_t>(end);
        response.has_more = end < bytes.size();
      }
    } catch (const std::exception & error) {
      response.success = false;
      response.message = error.what();
    }
  }

private:
  std::unique_ptr<Job> job_;
  std::string id_;
};
}  // namespace fabric::server::experience_export
