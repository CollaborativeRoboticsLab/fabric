#pragma once

#include <algorithm>
#include <deque>
#include <stdexcept>
#include <string>
#include <utility>

#include <uuid/uuid.h>
#include <fabric_server/utils/experience_history_snapshot.hpp>

namespace fabric::server::experience_history
{
class SnapshotCache
{
public:
  struct Entry
  {
    std::string id;
    Snapshot snapshot;
  };

  const Entry & create(const std::filesystem::path & path)
  {
    auto snapshot = capture(path);
    uuid_t identifier;
    uuid_generate_random(identifier);
    char text[37];
    uuid_unparse_lower(identifier, text);
    if (entries_.size() == 2) {
      entries_.pop_front();
    }
    entries_.push_back({text, std::move(snapshot)});
    return entries_.back();
  }

  const Entry & find(const std::string & id) const
  {
    const auto found = std::find_if(entries_.begin(), entries_.end(), [&](const Entry & entry) {
          return entry.id == id;
                                                                                                                      });
    if (found == entries_.end()) {
      throw std::invalid_argument("Experience history snapshot is unavailable or expired");
    }
    return *found;
  }

private:
  std::deque<Entry> entries_;
};

template<typename Request, typename Response>
inline void populatePage(
  SnapshotCache & cache, const std::filesystem::path & path, const std::string & instance_id,
  const Request & request, Response & response)
{
  response.instance_id = instance_id;
  try {
    if (request.expected_instance_id.empty() || request.expected_instance_id != instance_id) {
      throw std::invalid_argument(
          "Fabric instance does not match the requested Experience instance");
    }
    if (request.kind < 1 || request.kind > 3) {
      throw std::invalid_argument("Unknown Experience history kind");
    }
    if (request.snapshot_id.empty() && request.offset != 0) {
      throw std::invalid_argument("Snapshot ID is required for subsequent pages");
    }
    const auto & entry =
      request.snapshot_id.empty() ? cache.create(path) : cache.find(request.snapshot_id);
    const auto & rows = request.kind == 1 ? entry.snapshot.feedback :
      request.kind == 2 ? entry.snapshot.explanations : entry.snapshot.epochs;
    if (request.offset > rows.size()) {
      throw std::invalid_argument("Page offset is outside the Experience history snapshot");
    }
    const auto limit = request.page_size == 0 ? 32u : std::min(request.page_size, 64u);
    std::size_t end = request.offset;
    std::size_t bytes = 0;
    while (end < rows.size() && end - request.offset < limit &&
      bytes + rows[end].size() + 16 <= 65536)
    {
      bytes += rows[end].size() + 16;
      ++end;
    }
    response.rows_json.assign(rows.begin() + request.offset, rows.begin() + end);
    response.success = true;
    response.snapshot_id = entry.id;
    response.next_offset = static_cast<uint32_t>(end);
    response.has_more = end < rows.size();
  } catch (const std::exception & error) {
    response.message = error.what();
  }
}
}  // namespace fabric::server::experience_history
