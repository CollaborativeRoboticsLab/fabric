#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <limits>
#include <string>
#include <vector>

#include <signal.h>
#include <sys/prctl.h>
#include <unistd.h>

#include <fabric_server/utils/experience_export_snapshot.hpp>

namespace
{
bool writeAll(const void* data, std::size_t length)
{
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  while (length > 0)
  {
    const auto count = ::write(STDOUT_FILENO, bytes, length);
    if (count < 0 && errno == EINTR)
    {
      continue;
    }
    if (count <= 0)
    {
      return false;
    }
    bytes += count;
    length -= static_cast<std::size_t>(count);
  }
  return true;
}
}  // namespace

int main(int argc, char** argv)
{
  if (argc != 2 && argc != 4 && argc != 5)
  {
    return 2;
  }
  if (argc == 5)
  {
    char* end = nullptr;
    errno = 0;
    const long parent = std::strtol(argv[4], &end, 10);
    if (errno != 0 || end == argv[4] || *end != '\0' || parent <= 0 || parent > std::numeric_limits<pid_t>::max() ||
        ::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || ::getppid() != parent)
    {
      return 2;
    }
  }
  ::signal(SIGPIPE, SIG_IGN);
  try
  {
    const auto bytes = argc >= 4 ? fabric::server::experience_export::captureBundle(argv[1], argv[2], argv[3]) :
                                   fabric::server::experience_export::captureDatabase(argv[1]);
    const char status = '1';
    return writeAll(&status, 1) && writeAll(bytes.data(), bytes.size()) ? 0 : 1;
  }
  catch (const std::exception& error)
  {
    const char status = '0';
    const std::string message = std::string(error.what()).substr(0, 1024);
    return writeAll(&status, 1) && writeAll(message.data(), message.size()) ? 0 : 1;
  }
}
