#pragma once

#include <fabric_msgs/msg/experience_graph_node.hpp>
#include <fabric_msgs/msg/experience_graph_edge.hpp>
#include <fabric_msgs/msg/experience_graph_community.hpp>
#include <fabric_server/utils/experience_graph_snapshot.hpp>

namespace fabric::server::experience_graph
{
inline fabric_msgs::msg::ExperienceGraphNode toMessage(const Node & node)
{
  fabric_msgs::msg::ExperienceGraphNode message;
  message.id = node.id;
  message.name = node.name;
  message.provider = node.provider;
  message.descriptions = node.descriptions;
  message.type = node.type;
  message.has_projection = node.has_projection;
  message.level = node.level;
  message.cluster_id = node.cluster_id;
  message.feature_vector = node.feature_vector;
  return message;
}

inline fabric_msgs::msg::ExperienceGraphEdge toMessage(const Edge & edge)
{
  fabric_msgs::msg::ExperienceGraphEdge message;
  message.id = edge.id;
  message.source = edge.source;
  message.target = edge.target;
  message.relationship = edge.relationship;
  message.edge_type = edge.edge_type;
  message.strength_class = edge.strength_class;
  message.structural_score = edge.structural_score;
  message.has_projection = edge.has_projection;
  message.projected_source = edge.projected_source;
  message.projected_target = edge.projected_target;
  return message;
}

inline fabric_msgs::msg::ExperienceGraphCommunity toMessage(const Community & community)
{
  fabric_msgs::msg::ExperienceGraphCommunity message;
  message.id = community.id;
  message.level = community.level;
  message.node_ids = community.node_ids;
  message.edge_ids = community.edge_ids;
  message.occurrence = community.occurrence;
  message.description = community.description;
  return message;
}

template<typename Request, typename Response, typename Record>
inline void populatePage(
  const std::shared_ptr<const Snapshot> & snapshot, const std::string & instance_id,
  const Request & request, Response & response, std::vector<Record> Snapshot::*member)
{
  if (!snapshot) {
    response.message = "Experience graph snapshot is unavailable";
    return;
  }
  try {
    const auto & records = snapshot.get()->*member;
    const auto selected = page(records, instance_id, request.snapshot_id, request.offset,
        request.page_size);
    response.items.reserve(selected.end - selected.begin);
    for (auto index = selected.begin; index < selected.end; ++index) {
      response.items.push_back(toMessage(records[index]));
    }
    response.success = true;
    response.snapshot_id = instance_id;
    response.next_offset = static_cast<uint32_t>(selected.end);
    response.has_more = selected.has_more;
  } catch (const std::exception & error) {
    response.message = error.what();
  }
}
}  // namespace fabric::server::experience_graph
