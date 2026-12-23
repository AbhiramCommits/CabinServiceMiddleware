// CAN frame -> service event latency over a real SocketCAN interface (Linux only).
//
// Writes a seat-position frame to the bus and waits for the matching SignalChanged
// event from signald, which travels CAN socket -> decode -> cache -> broker -> here.
// cabind and signald must already be running; scripts/run_vcan_latency.sh starts them.
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "cabin/client.hpp"
#include "cabin/log.hpp"
#include "cabin/runtime.hpp"
#include "cabin_serdes.hpp"
#include "cabin_services.hpp"

namespace {

using Clock = std::chrono::steady_clock;

constexpr canid_t kSeatFrame = 0x120;
constexpr int kPositions = 800;

int open_can(const std::string& interface_name) {
  const int fd = ::socket(PF_CAN, SOCK_RAW, CAN_RAW);
  if (fd < 0)
    return -1;
  ifreq request = {};
  std::snprintf(request.ifr_name, sizeof(request.ifr_name), "%s", interface_name.c_str());
  sockaddr_can address = {};
  address.can_family = AF_CAN;
  if (::ioctl(fd, SIOCGIFINDEX, &request) < 0) {
    ::close(fd);
    return -1;
  }
  address.can_ifindex = request.ifr_ifindex;
  if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

bool send_position(int fd, int position) {
  can_frame frame = {};
  frame.can_id = kSeatFrame;
  frame.can_dlc = 3;
  frame.data[0] = static_cast<std::uint8_t>(position & 0xFF);
  frame.data[1] = static_cast<std::uint8_t>((position >> 8) & 0xFF);
  frame.data[2] = 10;
  return ::write(fd, &frame, sizeof(frame)) == static_cast<ssize_t>(sizeof(frame));
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    std::fprintf(stderr, "usage: bench_can IFACE RUNTIME_DIR FRAMES\n");
    return 2;
  }
  const int frames = std::atoi(argv[3]);
  cabin::Logger::instance().set_level(cabin::Level::kError);

  const int fd = open_can(argv[1]);
  if (fd < 0) {
    std::perror("bench_can: cannot open the CAN interface");
    return 1;
  }
  cabin::ServiceClientOptions options;
  options.runtime_dir = argv[2];
  auto client = cabin::ServiceClient::connect(options);
  if (!client) {
    std::fprintf(stderr, "bench_can: %s\n", client.error().message.c_str());
    return 1;
  }

  std::mutex mutex;
  std::condition_variable arrived;
  int seen = -1;
  Clock::time_point seen_at;
  auto subscribed = client.value()->subscribe(
      cabin::gen::kSignalServiceId, cabin::gen::kSignalServiceEventSignalChanged,
      [&](std::uint16_t, std::uint16_t, const cabin::Bytes& payload) {
        const auto now = Clock::now();
        auto snapshot = cabin::gen::decode<cabin::gen::SignalSnapshot>(payload);
        if (!snapshot)
          return;
        const std::lock_guard<std::mutex> lock(mutex);
        seen = snapshot.value().seat_position_mm;
        seen_at = now;
        arrived.notify_one();
      });
  if (!subscribed) {
    std::fprintf(stderr, "bench_can: %s\n", subscribed.error().message.c_str());
    return 1;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  std::vector<double> micros;
  int lost = 0;
  for (int index = 0; index < frames; ++index) {
    const int position = 1 + index % kPositions; // differs from the frame before it
    const auto sent = Clock::now();
    if (!send_position(fd, position)) {
      std::perror("bench_can: write");
      return 1;
    }
    std::unique_lock<std::mutex> lock(mutex);
    if (arrived.wait_for(lock, std::chrono::seconds(1),
                         [&] { return seen == position; })) {
      micros.push_back(std::chrono::duration<double, std::micro>(seen_at - sent).count());
    } else {
      ++lost;
    }
    lock.unlock();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  client.value()->close();
  ::close(fd);
  if (micros.empty()) {
    std::fprintf(stderr, "bench_can: no frame came back as an event\n");
    return 1;
  }
  std::sort(micros.begin(), micros.end());
  const auto at = [&](double q) {
    return micros[static_cast<std::size_t>(q * static_cast<double>(micros.size() - 1))];
  };
  std::printf(
      "{\n  \"benchmark\": \"can_frame_to_service_event\",\n"
      "  \"interface\": \"%s\",\n  \"frames\": %d,\n  \"lost\": %d,\n"
      "  \"p50_us\": %.1f,\n  \"p95_us\": %.1f,\n  \"p99_us\": %.1f,\n"
      "  \"max_us\": %.1f\n}\n",
      argv[1], frames, lost, at(0.50), at(0.95), at(0.99), micros.back());
  return lost == 0 ? 0 : 1;
}
