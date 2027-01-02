#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>
#include <fabric_server/utils/experience_export_job.hpp>
#include <fabric_server/utils/experience_export_services.hpp>
#include <fabric_server/utils/experience_export_snapshot.hpp>
#include <fabric_msgs/srv/get_experience_export.hpp>
#include <unistd.h>

namespace
{
class ExportDatabase : public ::testing::Test
{
protected:
  void SetUp() override
  {
    char name[] = "/tmp/fabric-export-snapshot-XXXXXX";
    const int descriptor = mkstemp(name);
    ASSERT_GE(descriptor, 0);
    close(descriptor);
    path = name;
    audits = path.string() + "-audits";
    plans = path.string() + "-plans";
    std::filesystem::create_directory(audits);
    std::filesystem::create_directory(plans);
    ASSERT_EQ(sqlite3_open(path.c_str(), &database), SQLITE_OK);
    execute("CREATE TABLE data (value TEXT); INSERT INTO data VALUES ('before');");
  }

  void TearDown() override
  {
    if (database)
    {
      sqlite3_close(database);
    }
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + "-wal");
    std::filesystem::remove(path.string() + "-shm");
    std::filesystem::remove(path.string() + "-childpid");
    std::filesystem::remove_all(audits);
    std::filesystem::remove_all(plans);
  }

  void execute(const std::string& sql)
  {
    ASSERT_EQ(sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr), SQLITE_OK) << sqlite3_errmsg(database);
  }

  std::filesystem::path path;
  std::filesystem::path audits;
  std::filesystem::path plans;
  sqlite3* database = nullptr;
};
}  // namespace

TEST_F(ExportDatabase, CapturesCommittedWalDataAsIndependentSqliteDatabase)
{
  execute("PRAGMA journal_mode=WAL; INSERT INTO data VALUES ('wal');");
  const auto bytes = fabric::server::experience_export::captureDatabase(path);
  execute("INSERT INTO data VALUES ('after');");
  sqlite3* raw_copy = nullptr;
  ASSERT_EQ(sqlite3_open(":memory:", &raw_copy), SQLITE_OK);
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> copy(raw_copy, sqlite3_close);
  auto* data = static_cast<unsigned char*>(sqlite3_malloc64(bytes.size()));
  ASSERT_NE(data, nullptr);
  std::memcpy(data, bytes.data(), bytes.size());
  ASSERT_EQ(sqlite3_deserialize(copy.get(), "main", data, bytes.size(), bytes.size(), SQLITE_DESERIALIZE_FREEONCLOSE), SQLITE_OK);
  sqlite3_stmt* raw_statement = nullptr;
  ASSERT_EQ(sqlite3_prepare_v2(copy.get(), "SELECT group_concat(value, ',') FROM data", -1, &raw_statement, nullptr), SQLITE_OK);
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw_statement, sqlite3_finalize);
  ASSERT_EQ(sqlite3_step(statement.get()), SQLITE_ROW);
  EXPECT_STREQ(reinterpret_cast<const char*>(sqlite3_column_text(statement.get(), 0)), "before,wal");
}

TEST_F(ExportDatabase, RejectsOversizedAndLockedDatabases)
{
  EXPECT_THROW(fabric::server::experience_export::captureDatabase(path, 256), std::runtime_error);
  execute("BEGIN EXCLUSIVE");
  EXPECT_THROW(fabric::server::experience_export::captureDatabase(path, 16 * 1024 * 1024, std::chrono::milliseconds(100)), std::runtime_error);
  execute("ROLLBACK");
}

TEST_F(ExportDatabase, WorkerProducesBoundedSnapshotWithoutBlockingPolling)
{
  fabric::server::experience_export::Job job(EXPORT_WORKER_PATH, path);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!job.finished() && std::chrono::steady_clock::now() < deadline)
  {
    job.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(job.finished());
  ASSERT_TRUE(job.error().empty()) << job.error();
  ASSERT_GE(job.bytes().size(), 100u);
  EXPECT_EQ(std::string(job.bytes().begin(), job.bytes().begin() + 15), "SQLite format 3");
}

TEST_F(ExportDatabase, BundleMayOmitArtifactsForAnalysis)
{
  const auto bundle = fabric::server::experience_export::captureBundle(path, {}, {});
  ASSERT_GE(bundle.size(), 12u);
  EXPECT_EQ(std::string(bundle.begin(), bundle.begin() + 4), "FEX1");
  EXPECT_EQ(std::vector<std::uint8_t>(bundle.end() - 4, bundle.end()), (std::vector<std::uint8_t>{ 0, 0, 0, 0 }));
}

TEST_F(ExportDatabase, WorkerReportsFailureWithoutPartialSnapshot)
{
  fabric::server::experience_export::Job job(EXPORT_WORKER_PATH, path.string() + "-missing");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!job.finished() && std::chrono::steady_clock::now() < deadline)
  {
    job.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(job.finished());
  EXPECT_FALSE(job.error().empty());
  EXPECT_TRUE(job.bytes().empty());
}

TEST_F(ExportDatabase, WorkerFailureWithoutMessageIsNotASuccessfulSnapshot)
{
  fabric::server::experience_export::Job job("/usr/bin/printf", "0");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!job.finished() && std::chrono::steady_clock::now() < deadline)
  {
    job.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(job.finished());
  EXPECT_EQ(job.error(), "Experience export worker failed");
  EXPECT_TRUE(job.bytes().empty());
}

TEST_F(ExportDatabase, WorkerCancellationIsPolledWithoutBlocking)
{
  execute("BEGIN EXCLUSIVE");
  fabric::server::experience_export::Job job(EXPORT_WORKER_PATH, path);
  job.cancel();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!job.finished() && std::chrono::steady_clock::now() < deadline)
  {
    job.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(job.finished());
  EXPECT_EQ(job.error(), "Experience export canceled");
  EXPECT_TRUE(job.bytes().empty());
  execute("ROLLBACK");
}

TEST_F(ExportDatabase, IsolatedJobCancellationStopsItsChildProcess)
{
  const auto child_file = path.string() + "-childpid";
  const std::string script = "import subprocess,sys,time; child=subprocess.Popen(['/bin/sleep','30']); "
                             "open(sys.argv[1],'w').write(str(child.pid)); time.sleep(30)";
  fabric::server::experience_export::Job job("/usr/bin/python3", std::vector<std::string>{ "-c", script, child_file }, true, 4096);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  pid_t child = -1;
  while (child <= 0 && std::chrono::steady_clock::now() < deadline)
  {
    std::ifstream input(child_file);
    input >> child;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_GT(child, 0);
  job.cancel();
  while (!job.finished() && std::chrono::steady_clock::now() < deadline)
  {
    job.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(job.finished());
  EXPECT_FALSE(job.error().empty());
  bool stopped = false;
  while (!stopped && std::chrono::steady_clock::now() < deadline)
  {
    std::ifstream status("/proc/" + std::to_string(child) + "/stat");
    std::string pid, command;
    char state = '\0';
    if (!(status >> pid >> command >> state) || state == 'Z')
    {
      stopped = true;
    }
    else
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  EXPECT_TRUE(stopped);
}

TEST_F(ExportDatabase, ServiceRejectsWrongInstanceAndPagesOneBoundedJob)
{
  using Message = fabric_msgs::srv::GetExperienceExport;
  fabric::server::experience_export::Service service;
  Message::Request request;
  Message::Response response;
  request.action = Message::Request::START;
  request.expected_instance_id = "other";
  service.handle(request, response, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  EXPECT_FALSE(response.success);
  request.expected_instance_id = "instance";
  response = Message::Response();
  service.handle(request, response, false, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  EXPECT_FALSE(response.success);
  response = Message::Response();
  service.handle(request, response, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  ASSERT_TRUE(response.success) << response.message;
  ASSERT_FALSE(response.job_id.empty());
  request.job_id = response.job_id;
  request.action = Message::Request::POLL;
  request.max_bytes = 128;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (response.state == Message::Response::RUNNING && std::chrono::steady_clock::now() < deadline)
  {
    response = Message::Response();
    service.handle(request, response, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(response.success) << response.message;
  ASSERT_EQ(response.state, Message::Response::READY) << response.message;
  ASSERT_EQ(response.data.size(), 128u);
  EXPECT_TRUE(response.has_more);
  EXPECT_EQ(std::string(response.data.begin(), response.data.begin() + 4), "FEX1");
  request.offset = response.total_bytes + 1;
  response = Message::Response();
  service.handle(request, response, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  EXPECT_FALSE(response.success);
  request.action = Message::Request::RELEASE;
  request.offset = 0;
  response = Message::Response();
  service.handle(request, response, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  EXPECT_TRUE(response.success);
  request.action = Message::Request::POLL;
  response = Message::Response();
  service.handle(request, response, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  EXPECT_FALSE(response.success);
}

TEST_F(ExportDatabase, BundleIncludesArtifactsAndRejectsUnsafeEntries)
{
  std::ofstream(audits / "request.json") << "{\"audit\":true}";
  std::filesystem::create_directory(plans / "execution");
  std::ofstream(plans / "execution" / "generated_plans.json") << "{\"plan\":true}";
  const auto bundle = fabric::server::experience_export::captureBundle(path, audits, plans);
  const std::string contents(bundle.begin(), bundle.end());
  EXPECT_EQ(contents.substr(0, 4), "FEX1");
  EXPECT_NE(contents.find("request.json"), std::string::npos);
  EXPECT_NE(contents.find("{\"audit\":true}"), std::string::npos);
  EXPECT_NE(contents.find("execution"), std::string::npos);
  EXPECT_NE(contents.find("{\"plan\":true}"), std::string::npos);
  std::filesystem::create_symlink(audits / "request.json", audits / "unsafe.json");
  EXPECT_THROW(fabric::server::experience_export::captureBundle(path, audits, plans), std::runtime_error);
}

TEST_F(ExportDatabase, SeparateInstancesRetainIndependentImmutableExports)
{
  using Message = fabric_msgs::srv::GetExperienceExport;
  using Service = fabric::server::experience_export::Service;
  Service first_service;
  Service second_service;
  std::ofstream(audits / "request.json") << "{\"version\":\"before\"}";
  auto start = [&](Service& service, const std::string& instance) {
    Message::Request request;
    request.action = Message::Request::START;
    request.expected_instance_id = instance;
    Message::Response response;
    service.handle(request, response, true, instance, path, EXPORT_WORKER_PATH, audits, plans);
    return response;
  };
  auto poll = [&](Service& service, const std::string& instance, const std::string& job) {
    Message::Request request;
    request.action = Message::Request::POLL;
    request.expected_instance_id = instance;
    request.job_id = job;
    request.max_bytes = 32768;
    Message::Response response;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do
    {
      response = Message::Response();
      service.handle(request, response, true, instance, path, EXPORT_WORKER_PATH, audits, plans);
      if (!response.success || response.state != Message::Response::RUNNING)
      {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    return response;
  };

  const auto first = start(first_service, "first");
  ASSERT_TRUE(first.success) << first.message;
  const auto first_snapshot = poll(first_service, "first", first.job_id);
  ASSERT_TRUE(first_snapshot.success) << first_snapshot.message;
  ASSERT_EQ(first_snapshot.state, Message::Response::READY);
  ASSERT_FALSE(first_snapshot.has_more);

  execute("INSERT INTO data VALUES ('after');");
  std::ofstream(audits / "request.json") << "{\"version\":\"after\"}";
  const auto second = start(second_service, "second");
  ASSERT_TRUE(second.success) << second.message;
  EXPECT_NE(first.job_id, second.job_id);
  const auto second_snapshot = poll(second_service, "second", second.job_id);
  ASSERT_TRUE(second_snapshot.success) << second_snapshot.message;
  ASSERT_EQ(second_snapshot.state, Message::Response::READY);
  EXPECT_NE(first_snapshot.data, second_snapshot.data);
  EXPECT_EQ(poll(first_service, "first", first.job_id).data, first_snapshot.data);
  EXPECT_FALSE(poll(second_service, "second", first.job_id).success);
}

TEST_F(ExportDatabase, ServiceRejectsConcurrentJobsAndReleasesCancelledWorker)
{
  using Message = fabric_msgs::srv::GetExperienceExport;
  fabric::server::experience_export::Service service;
  execute("BEGIN EXCLUSIVE");
  Message::Request request;
  request.action = Message::Request::START;
  request.expected_instance_id = "instance";
  Message::Response started;
  service.handle(request, started, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  ASSERT_TRUE(started.success) << started.message;
  Message::Response concurrent;
  service.handle(request, concurrent, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  EXPECT_FALSE(concurrent.success);
  request.job_id = started.job_id;
  request.action = Message::Request::CANCEL;
  Message::Response canceled;
  service.handle(request, canceled, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  ASSERT_TRUE(canceled.success);
  request.action = Message::Request::POLL;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  do
  {
    canceled = Message::Response();
    service.handle(request, canceled, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while (canceled.state == Message::Response::RUNNING && std::chrono::steady_clock::now() < deadline);
  ASSERT_TRUE(canceled.success);
  EXPECT_EQ(canceled.state, Message::Response::FAILED);
  EXPECT_TRUE(canceled.data.empty());
  request.action = Message::Request::RELEASE;
  Message::Response released;
  service.handle(request, released, true, "instance", path, EXPORT_WORKER_PATH, audits, plans);
  EXPECT_TRUE(released.success);
  execute("ROLLBACK");
}
