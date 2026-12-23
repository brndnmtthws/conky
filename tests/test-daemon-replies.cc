/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Please see LICENSE.md and LICENSE.BSD for details
 *
 * Copyright (c) 2005-2027 Brenden Matthews, Philip Kovacs, et. al.
 *	(see AUTHORS)
 * All rights reserved.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "catch2/catch.hpp"

#include <config.h>

#if defined(BUILD_HDDTEMP) || defined(BUILD_APCUPSD)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <csignal>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <utility>

#include <conky.h>
#include <content/text_object.h>
#include <lua/lua-config.hh>

#ifdef BUILD_HDDTEMP
#include <data/hardware/hddtemp.h>
#endif
#ifdef BUILD_APCUPSD
#include <data/hardware/apcupsd.h>
#endif

namespace {
std::string print(void (*print_reply)(text_object *, char *, unsigned int),
                  std::string arg = "") {
  struct text_object obj{};
  if (!arg.empty()) { obj.data.s = arg.data(); }
  char buffer[64] = "";
  print_reply(&obj, buffer, sizeof(buffer));
  return buffer;
}

// Accepts one connection on localhost and runs `serve` on it.
class test_server {
 public:
  explicit test_server(std::function<void(int)> serve)
      : fd_(socket(AF_INET, SOCK_STREAM, 0)) {
    REQUIRE(fd_ != -1);
    // Do not wait forever if the client never shows up.
    set_timeout(fd_);

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    auto *sa = reinterpret_cast<struct sockaddr *>(&addr);
    REQUIRE(bind(fd_, sa, len) == 0);
    REQUIRE(getsockname(fd_, sa, &len) == 0);
    port_ = ntohs(addr.sin_port);
    REQUIRE(listen(fd_, 1) == 0);
    done_ = std::async(std::launch::async, [this, serve = std::move(serve)] {
      int client = accept(fd_, nullptr, nullptr);
      if (client == -1) { return; }
      set_timeout(client);
      serve(client);
      close(client);
    });
  }

  ~test_server() {
    wait();
    close(fd_);
  }

  void wait() { done_.wait(); }
  std::string port() const { return std::to_string(port_); }

 private:
  static void set_timeout(int fd) {
    struct timeval timeout{5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  }

  int fd_;
  int port_{0};
  std::future<void> done_;
};

void send_text(int fd, const std::string &text) {
  send(fd, text.data(), text.size(), 0);
}
}  // namespace

#ifdef BUILD_HDDTEMP
TEST_CASE("hddtemp replies can have any length", "[security][hddtemp]") {
  const double saved_time = current_update_time;
  // Updates are at least five seconds apart, also between test sections.
  static double now = 1000.0;
  current_update_time = now += 10.0;
  const auto reply = [](const std::string &text,
                        const std::string &drive = "") {
    test_server server([&text](int client) { send_text(client, text); });
    state = std::make_unique<lua::state>();
    conky::export_symbols(*state);
    state->loadstring(("conky.config = {hddtemp_host = '127.0.0.1', "
                       "hddtemp_port = '" +
                       server.port() + "'}")
                          .c_str());
    state->call(0, 0);
    update_hddtemp();
    return print(print_hddtemp, drive);
  };

  SECTION("complete") { REQUIRE(reply("|/dev/sda|Disk|38|C|") == "38"); }
  SECTION("nothing after the unit") {
    REQUIRE(reply("|/dev/sda|Disk|38|C") == "38");
  }
  SECTION("no unit") { REQUIRE(reply("|/dev/sda|Disk|38|") == "N/A"); }
  SECTION("many drives") {
    std::string text;
    for (int i = 0; i < 100; ++i) {
      text +=
          "|/dev/sd" + std::to_string(i) + "|Disk|" + std::to_string(i) + "|C|";
    }
    REQUIRE(text.size() > 2048);
    REQUIRE(reply(text, "/dev/sd99") == "99");
  }
  SECTION("too long") {
    // The connection closes while the server is still sending.
    const auto saved_handler = std::signal(SIGPIPE, SIG_IGN);
    REQUIRE(reply("|/dev/sda|Disk|38|C|" + std::string(200000, 'x'),
                  "/dev/sda") == "38");
    std::signal(SIGPIPE, saved_handler);
  }
  SECTION("no value") { REQUIRE(reply("|/dev/sda|Disk|") == "N/A"); }

  struct text_object obj{};
  free_hddtemp(&obj);
  current_update_time = saved_time;
}
#endif

#ifdef BUILD_APCUPSD
TEST_CASE("apcupsd connections can end early", "[security][apcupsd]") {
  const std::string line = "LINEV    : 230.0 Volts\n";
  test_server server([&line](int client) {
    std::array<char, 8> request;
    recv(client, request.data(), request.size(), MSG_WAITALL);
    // Each line starts with its length. A length of zero should end the reply,
    // but the connection is closed first.
    const uint16_t size = htons(static_cast<uint16_t>(line.size()));
    send(client, &size, sizeof(size), 0);
    send_text(client, line);
  });
  REQUIRE(apcupsd_scan_arg(("127.0.0.1 " + server.port()).c_str()) == 0);
  update_apcupsd();
  REQUIRE(print(print_apcupsd_linev) == "230.0");
}
#endif

#endif /* BUILD_HDDTEMP || BUILD_APCUPSD */
