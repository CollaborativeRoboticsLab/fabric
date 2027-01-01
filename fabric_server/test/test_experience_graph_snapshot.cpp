#include <filesystem>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>
#include <fabric_server/utils/experience_graph_snapshot.hpp>
#include <fabric_server/utils/experience_graph_services.hpp>
#include <fabric_msgs/srv/get_experience_nodes.hpp>
#include <unistd.h>

namespace
{
class GraphDatabase : public ::testing::Test
{
protected:
  void SetUp() override
  {
    char name[] = "/tmp/fabric-graph-snapshot-XXXXXX";
    const int descriptor = mkstemp(name);
    ASSERT_GE(descriptor, 0);
    close(descriptor);
    path = name;
    ASSERT_EQ(sqlite3_open(path.c_str(), &database), SQLITE_OK);
    execute(
        "CREATE TABLE node_information (id TEXT PRIMARY KEY, name TEXT, provider TEXT, descriptions TEXT, type INTEGER);"
            "CREATE TABLE graph_node (id TEXT PRIMARY KEY, level INTEGER, cluster_id INTEGER, feature_vector TEXT);"
            "CREATE TABLE edge_information (id TEXT PRIMARY KEY, source TEXT, target TEXT, relationship TEXT, "
            "edge_type TEXT, edge_strength_class TEXT, structural_score REAL);"
            "CREATE TABLE graph_edge (id TEXT PRIMARY KEY, source TEXT, target TEXT);"
            "CREATE TABLE graph_community (id TEXT PRIMARY KEY, level INTEGER, node_ids TEXT, edge_ids TEXT, occurrence REAL);"
            "CREATE TABLE community_information (id TEXT PRIMARY KEY, description TEXT);");
  }

  void TearDown() override
  {
    if (database) {
      sqlite3_close(database);
    }
    std::filesystem::remove(path);
  }

  void execute(const std::string & sql)
  {
    ASSERT_EQ(sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr),
        SQLITE_OK) << sqlite3_errmsg(database);
  }

  std::filesystem::path path;
  sqlite3 * database = nullptr;
};
}

TEST_F(GraphDatabase, CapturesOrderedImmutableGraph)
{
  execute(
    "INSERT INTO node_information VALUES ('b', 'Beta', 'provider', 'description', 1), ('a', 'Alpha', '', '', 2);"
          "INSERT INTO graph_node VALUES ('a', 3, 4, '0.5');"
          "INSERT INTO edge_information VALUES ('edge', 'Alpha', 'Beta', 'depends', 'dependency', 'strong', 0.75);"
          "INSERT INTO graph_edge VALUES ('edge', 'a', 'b');"
          "INSERT INTO graph_community VALUES ('community', 1, 'a,b', 'edge', 0.5);"
          "INSERT INTO community_information VALUES ('community', 'summary');");
  const auto snapshot = fabric::server::experience_graph::capture(path);
  ASSERT_EQ(snapshot.nodes.size(), 2u);
  EXPECT_EQ(snapshot.nodes[0].id, "a");
  EXPECT_TRUE(snapshot.nodes[0].has_projection);
  EXPECT_EQ(snapshot.nodes[0].cluster_id, 4);
  EXPECT_FALSE(snapshot.nodes[1].has_projection);
  ASSERT_EQ(snapshot.edges.size(), 1u);
  EXPECT_EQ(snapshot.edges[0].projected_target, "b");
  ASSERT_EQ(snapshot.communities.size(), 1u);
  EXPECT_EQ(snapshot.communities[0].description, "summary");
  execute("UPDATE node_information SET name = 'Changed' WHERE id = 'a'");
  EXPECT_EQ(snapshot.nodes[0].name, "Alpha");
  EXPECT_EQ(fabric::server::experience_graph::capture(path).nodes[0].name, "Changed");
}

TEST_F(GraphDatabase, RejectsOversizedRowsAndInvalidSchema)
{
  execute("INSERT INTO node_information VALUES ('node', 'name', '', '', 1)");
  sqlite3_stmt * statement = nullptr;
  ASSERT_EQ(sqlite3_prepare_v2(database, "UPDATE node_information SET descriptions = ?", -1,
    &statement, nullptr), SQLITE_OK);
  const std::string oversized(8193, 'x');
  ASSERT_EQ(sqlite3_bind_text(statement, 1, oversized.c_str(), -1, SQLITE_TRANSIENT), SQLITE_OK);
  ASSERT_EQ(sqlite3_step(statement), SQLITE_DONE);
  sqlite3_finalize(statement);
  EXPECT_THROW(fabric::server::experience_graph::capture(path), std::runtime_error);
  execute("DROP TABLE graph_node");
  EXPECT_THROW(fabric::server::experience_graph::capture(path), std::runtime_error);
  EXPECT_THROW(fabric::server::experience_graph::capture(path.string() + ".missing"),
    std::runtime_error);
}

TEST(ExperienceGraphPage, BoundsPagesAndRequiresSnapshotIdentity)
{
  using namespace fabric::server::experience_graph;
  std::vector<Node> nodes(70);
  auto first = page(nodes, "instance", "", 0, 1000);
  EXPECT_EQ(first.end, 64u);
  EXPECT_TRUE(first.has_more);
  auto second = page(nodes, "instance", "instance", first.end, 64);
  EXPECT_EQ(second.end, 70u);
  EXPECT_FALSE(second.has_more);
  EXPECT_THROW(page(nodes, "instance", "", 1, 1), std::invalid_argument);
  EXPECT_THROW(page(nodes, "instance", "other", 0, 1), std::invalid_argument);
  EXPECT_THROW(page(nodes, "instance", "instance", 71, 1), std::invalid_argument);
  nodes[0].descriptions = std::string(40000, 'a');
  nodes[1].descriptions = std::string(40000, 'b');
  EXPECT_EQ(page(nodes, "instance", "", 0, 64).end, 1u);
  nodes[0].descriptions = std::string(65536, 'a');
  EXPECT_THROW(page(nodes, "instance", "", 0, 64), std::runtime_error);
}

TEST(ExperienceGraphPage, PopulatesTypedResponseAndReportsUnavailable)
{
  using namespace fabric::server::experience_graph;
  fabric_msgs::srv::GetExperienceNodes::Request request;
  fabric_msgs::srv::GetExperienceNodes::Response response;
  populatePage(std::shared_ptr<const Snapshot>{}, "instance", request, response, &Snapshot::nodes);
  EXPECT_FALSE(response.success);
  EXPECT_FALSE(response.message.empty());

  auto snapshot = std::make_shared<Snapshot>();
  Node node;
  node.id = "node";
  node.name = "Example";
  node.has_projection = true;
  node.level = 3;
  snapshot->nodes.push_back(node);
  response = {};
  populatePage(std::shared_ptr<const Snapshot>(snapshot), "instance", request, response,
    &Snapshot::nodes);
  ASSERT_TRUE(response.success);
  ASSERT_EQ(response.items.size(), 1u);
  EXPECT_EQ(response.items[0].name, "Example");
  EXPECT_TRUE(response.items[0].has_projection);
  EXPECT_EQ(response.items[0].level, 3);
  EXPECT_EQ(response.snapshot_id, "instance");
  request.snapshot_id = "stale";
  response = {};
  populatePage(std::shared_ptr<const Snapshot>(snapshot), "instance", request, response,
    &Snapshot::nodes);
  EXPECT_FALSE(response.success);
  EXPECT_TRUE(response.items.empty());
}
