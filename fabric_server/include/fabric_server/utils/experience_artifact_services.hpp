#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <uuid/uuid.h>
#include <fabric_server/utils/experience_artifacts.hpp>

namespace fabric::server::experience_artifacts
{
class SnapshotCache
{
public:
  struct Snapshot
  {
    std::string id;
    Kind kind;
    std::string artifact_id;
    std::vector<std::string> ids;
    std::string content;
    bool listing;
  };

  const Snapshot & createList(const std::filesystem::path & root, Kind kind)
  {
    Snapshot snapshot{newId(), kind, {}, list(root, kind), {}, true};
    return insert(std::move(snapshot));
  }

  const Snapshot & createContent(
    const std::filesystem::path & root, Kind kind,
    const std::string & artifact_id)
  {
    Snapshot snapshot{newId(), kind, artifact_id, {}, read(root, kind, artifact_id), false};
    return insert(std::move(snapshot));
  }

  const Snapshot & find(
    const std::string & id, Kind kind, const std::string & artifact_id,
    bool listing) const
  {
    const auto found = std::find_if(snapshots_.begin(), snapshots_.end(),
        [&](const Snapshot & snapshot) {
          return snapshot.id == id && snapshot.kind == kind &&
                 snapshot.artifact_id == artifact_id && snapshot.listing == listing;
    });
    if (found == snapshots_.end()) {
      throw std::invalid_argument("Artifact snapshot is unavailable or expired");
    }
    return *found;
  }

private:
  static std::string newId()
  {
    uuid_t identifier;
    uuid_generate_random(identifier);
    char text[37];
    uuid_unparse_lower(identifier, text);
    return text;
  }

  const Snapshot & insert(Snapshot snapshot)
  {
    if (snapshots_.size() == 8) {
      snapshots_.pop_front();
    }
    snapshots_.push_back(std::move(snapshot));
    return snapshots_.back();
  }

  std::deque<Snapshot> snapshots_;
};

inline Kind kindFromValue(uint8_t value)
{
  if (value == 1) {
    return Kind::PromptAudit;
  }
  if (value == 2) {
    return Kind::GeneratedPlan;
  }
  throw std::invalid_argument("Unknown artifact kind");
}

template<typename Request, typename Response>
inline void populateList(
  SnapshotCache & cache, const std::filesystem::path & root,
  const Request & request, Response & response)
{
  try {
    const auto kind = kindFromValue(request.kind);
    if (request.snapshot_id.empty() && request.offset != 0) {
      throw std::invalid_argument("Snapshot ID is required for subsequent pages");
    }
    const auto & snapshot = request.snapshot_id.empty() ? cache.createList(root,
        kind) : cache.find(request.snapshot_id, kind, {}, true);
    if (request.offset > snapshot.ids.size()) {
      throw std::invalid_argument("Page offset is outside the artifact snapshot");
    }
    const auto limit = request.page_size == 0 ? 32u : std::min(request.page_size, 64u);
    const auto end = std::min(snapshot.ids.size(),
        static_cast<std::size_t>(request.offset) + limit);
    response.artifact_ids.assign(snapshot.ids.begin() + request.offset, snapshot.ids.begin() + end);
    response.success = true;
    response.snapshot_id = snapshot.id;
    response.next_offset = static_cast<uint32_t>(end);
    response.has_more = end < snapshot.ids.size();
  } catch (const std::exception & error) {
    response.message = error.what();
  }
}

template<typename Request, typename Response>
inline void populateContent(
  SnapshotCache & cache, const std::filesystem::path & root,
  const Request & request, Response & response)
{
  try {
    const auto kind = kindFromValue(request.kind);
    if (request.snapshot_id.empty() && request.offset != 0) {
      throw std::invalid_argument("Snapshot ID is required for subsequent chunks");
    }
    const auto & snapshot = request.snapshot_id.empty() ? cache.createContent(root, kind,
        request.artifact_id) :
      cache.find(request.snapshot_id, kind, request.artifact_id, false);
    if (request.offset > snapshot.content.size()) {
      throw std::invalid_argument("Chunk offset is outside the artifact snapshot");
    }
    const auto limit = request.max_bytes == 0 ? 16384u : std::min(request.max_bytes, 32768u);
    const auto end = std::min(snapshot.content.size(),
        static_cast<std::size_t>(request.offset) + limit);
    response.data.assign(snapshot.content.begin() + request.offset, snapshot.content.begin() + end);
    response.success = true;
    response.snapshot_id = snapshot.id;
    response.total_bytes = static_cast<uint32_t>(snapshot.content.size());
    response.next_offset = static_cast<uint32_t>(end);
    response.has_more = end < snapshot.content.size();
  } catch (const std::exception & error) {
    response.message = error.what();
  }
}
}  // namespace fabric::server::experience_artifacts
