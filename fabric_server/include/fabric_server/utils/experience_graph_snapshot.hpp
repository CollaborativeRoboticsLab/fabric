#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <sqlite3.h>

namespace fabric::server::experience_graph
{
struct Node
{
  std::string id, name, provider, descriptions, feature_vector;
  int type{}, level{}, cluster_id{};
  bool has_projection{};
};

struct Edge
{
  std::string id, source, target, relationship, edge_type, strength_class, projected_source,
    projected_target;
  double structural_score{};
  bool has_projection{};
};

struct Community
{
  std::string id, node_ids, edge_ids, description;
  int level{};
  double occurrence{};
};

struct Snapshot
{
  std::vector<Node> nodes;
  std::vector<Edge> edges;
  std::vector<Community> communities;
};

inline std::size_t rowBytes(const Node & node)
{
  return 256 + node.id.size() + node.name.size() + node.provider.size() + node.descriptions.size() +
         node.feature_vector.size();
}

inline std::size_t rowBytes(const Edge & edge)
{
  return 256 + edge.id.size() + edge.source.size() + edge.target.size() + edge.relationship.size() +
         edge.edge_type.size() +
         edge.strength_class.size() + edge.projected_source.size() + edge.projected_target.size();
}

inline std::size_t rowBytes(const Community & community)
{
  return 256 + community.id.size() + community.node_ids.size() + community.edge_ids.size() +
         community.description.size();
}

struct Page
{
  std::size_t begin{}, end{};
  bool has_more{};
};

template<typename Record>
inline Page page(
  const std::vector<Record> & records, const std::string & snapshot_id,
  const std::string & requested_id, std::size_t offset,
  std::size_t requested_size)
{
  if ((!requested_id.empty() && requested_id != snapshot_id) ||
    (offset != 0 && requested_id.empty()))
  {
    throw std::invalid_argument("Snapshot ID is missing or does not match this Fabric instance");
  }
  if (offset > records.size()) {
    throw std::invalid_argument("Page offset is outside the snapshot");
  }
  const std::size_t limit = requested_size == 0 ? 32 : std::min(requested_size, std::size_t{64});
  std::size_t end = offset;
  std::size_t bytes = 0;
  while (end < records.size() && end - offset < limit) {
    const auto size = rowBytes(records[end]);
    if (size > 65536) {
      throw std::runtime_error("Experience graph record exceeds the page size limit");
    }
    if (bytes + size > 65536) {
      break;
    }
    bytes += size;
    ++end;
  }
  return {offset, end, end < records.size()};
}

inline std::string text(sqlite3_stmt * statement, int column, std::size_t & total)
{
  const auto * value = sqlite3_column_text(statement, column);
  const auto length = static_cast<std::size_t>(sqlite3_column_bytes(statement, column));
  if (length > 8192 || total + length > 16 * 1024 * 1024) {
    throw std::runtime_error("Experience graph snapshot exceeds its size limit");
  }
  total += length;
  return value ? std::string(reinterpret_cast<const char *>(value), length) : std::string();
}

template<typename Callback>
inline void readRows(
  sqlite3 * database, const char * query, std::size_t & total,
  std::size_t & count, Callback callback)
{
  sqlite3_stmt * raw_statement = nullptr;
  if (sqlite3_prepare_v2(database, query, -1, &raw_statement, nullptr) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  std::unique_ptr<sqlite3_stmt, decltype(& sqlite3_finalize)> statement(raw_statement,
    sqlite3_finalize);
  int result;
  while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
    if (++count > 100000 || (total += 256) > 16 * 1024 * 1024) {
      throw std::runtime_error("Experience graph snapshot exceeds its size limit");
    }
    callback(statement.get());
  }
  if (result != SQLITE_DONE) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
}

inline Snapshot capture(const std::filesystem::path & path)
{
  sqlite3 * raw_database = nullptr;
  const int result = sqlite3_open_v2(path.c_str(), &raw_database,
      SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr);
  std::unique_ptr<sqlite3, decltype(& sqlite3_close)> database(raw_database, sqlite3_close);
  if (result != SQLITE_OK) {
    throw std::runtime_error(raw_database ? sqlite3_errmsg(raw_database) :
        "Could not open Experience database");
  }
  sqlite3_busy_timeout(database.get(), 100);
  if (sqlite3_exec(database.get(), "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database.get()));
  }

  Snapshot snapshot;
  std::size_t total = 0;
  std::size_t count = 0;
  readRows(database.get(),
           "SELECT ni.id, ni.name, ni.provider, ni.descriptions, ni.type, gn.id, gn.level, gn.cluster_id, gn.feature_vector "
           "FROM node_information ni LEFT JOIN graph_node gn ON gn.id = ni.id ORDER BY ni.id COLLATE BINARY",
           total, count, [&](sqlite3_stmt * row) {
      Node node;
      node.id = text(row, 0, total);
      node.name = text(row, 1, total);
      node.provider = text(row, 2, total);
      node.descriptions = text(row, 3, total);
      node.type = sqlite3_column_int(row, 4);
      node.has_projection = sqlite3_column_type(row, 5) != SQLITE_NULL;
      node.level = sqlite3_column_int(row, 6);
      node.cluster_id = sqlite3_column_int(row, 7);
      node.feature_vector = text(row, 8, total);
      if (node.id.empty()) {
        throw std::runtime_error("Experience graph contains a node without an ID");
      }
      if (rowBytes(node) > 65536) {
        throw std::runtime_error("Experience graph record exceeds the page size limit");
      }
      snapshot.nodes.push_back(std::move(node));
           });
  readRows(database.get(),
           "SELECT ei.id, ei.source, ei.target, ei.relationship, ei.edge_type, ei.edge_strength_class, "
           "ei.structural_score, ge.id, ge.source, ge.target FROM edge_information ei "
           "LEFT JOIN graph_edge ge ON ge.id = ei.id ORDER BY ei.id COLLATE BINARY",
           total, count, [&](sqlite3_stmt * row) {
      Edge edge;
      edge.id = text(row, 0, total);
      edge.source = text(row, 1, total);
      edge.target = text(row, 2, total);
      edge.relationship = text(row, 3, total);
      edge.edge_type = text(row, 4, total);
      edge.strength_class = text(row, 5, total);
      edge.structural_score = sqlite3_column_double(row, 6);
      edge.has_projection = sqlite3_column_type(row, 7) != SQLITE_NULL;
      edge.projected_source = text(row, 8, total);
      edge.projected_target = text(row, 9, total);
      if (edge.id.empty()) {
        throw std::runtime_error("Experience graph contains an edge without an ID");
      }
      if (rowBytes(edge) > 65536) {
        throw std::runtime_error("Experience graph record exceeds the page size limit");
      }
      snapshot.edges.push_back(std::move(edge));
           });
  readRows(database.get(),
           "SELECT gc.id, gc.level, gc.node_ids, gc.edge_ids, gc.occurrence, ci.description FROM graph_community gc "
           "LEFT JOIN community_information ci ON ci.id = gc.id ORDER BY gc.id COLLATE BINARY",
           total, count, [&](sqlite3_stmt * row) {
      Community community;
      community.id = text(row, 0, total);
      community.level = sqlite3_column_int(row, 1);
      community.node_ids = text(row, 2, total);
      community.edge_ids = text(row, 3, total);
      community.occurrence = sqlite3_column_double(row, 4);
      community.description = text(row, 5, total);
      if (community.id.empty()) {
        throw std::runtime_error("Experience graph contains a community without an ID");
      }
      if (rowBytes(community) > 65536) {
        throw std::runtime_error("Experience graph record exceeds the page size limit");
      }
      snapshot.communities.push_back(std::move(community));
           });
  if (sqlite3_exec(database.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database.get()));
  }
  return snapshot;
}
}  // namespace fabric::server::experience_graph
