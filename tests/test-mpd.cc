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

#ifdef BUILD_MPD

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include <conky.h>
#include <content/text_object.h>
#include <data/audio/libmpdclient.h>
#include <data/audio/mpd.h>
#include <lua/lua-config.hh>
#include <update-cb.hh>

namespace {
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

void configure(const std::string &settings = "") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);
  state->loadstring(("conky.config = {" + settings + "}").c_str());
  state->call(0, 0);
}
}  // namespace

TEST_CASE("MPD replies can be long", "[security][mpd]") {
  configure();
  const std::string error = "ACK [5@0] {} " + std::string(2000, 'x');
  test_server server([&error](int client) {
    // The error arrives together with the shorter greeting.
    send_text(client, "OK MPD 0.23.5\n" + error + "\n");
    std::array<char, 64> request;
    recv(client, request.data(), request.size(), 0);
  });

  mpd_Connection *connection =
      mpd_newConnection("127.0.0.1", std::stoi(server.port()), 5);
  REQUIRE(connection->error == 0);
  CHECK(std::string(connection->buffer) == error + "\n");

  mpd_sendStatusCommand(connection);
  CHECK(mpd_getStatus(connection) == nullptr);
  CHECK(connection->error == MPD_ERROR_ACK);
  CHECK(connection->errorCode == 5);
  CHECK(std::string(connection->errorStr) ==
        error.substr(0, MPD_ERRORSTR_MAX_LENGTH - 1));
  mpd_closeConnection(connection);
}

TEST_CASE("MPD versions can leave out parts", "[security][mpd]") {
  configure();
  const std::string version = GENERATE("0", "0.23", "0.23.5");
  test_server server([&version](int client) {
    send_text(client, "OK MPD " + version + "\n");
    std::array<char, 64> request;
    if (recv(client, request.data(), request.size(), 0) <= 0) { return; }
    send_text(client, "volume: 50\nstate: play\nOK\n");
  });

  mpd_Connection *connection =
      mpd_newConnection("127.0.0.1", std::stoi(server.port()), 5);
  CHECK(connection->error == 0);
  CHECK(connection->version[0] == 0);
  CHECK(connection->version[1] == (version == "0" ? 0 : 23));
  CHECK(connection->version[2] == (version == "0.23.5" ? 5 : 0));

  mpd_sendStatusCommand(connection);
  mpd_Status *status = mpd_getStatus(connection);
  if (status != nullptr) {
    CHECK(status->volume == 50);
    CHECK(status->state == MPD_STATUS_STATE_PLAY);
    mpd_freeStatus(status);
  } else {
    FAIL_CHECK("no status: " << connection->errorStr);
  }
  mpd_closeConnection(connection);
}

TEST_CASE("MPD passwords are only sent if there is a connection",
          "[security][mpd]") {
  configure("mpd_host = '/nonexistent/socket', mpd_password = 'secret'");
  struct text_object obj{};
  char buffer[32] = "";

  const auto start = std::chrono::steady_clock::now();
  print_mpd_status(&obj, buffer, sizeof(buffer));
  conky::run_all_callbacks();
  for (int i = 0; i < 100 && buffer[0] == '\0'; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    print_mpd_status(&obj, buffer, sizeof(buffer));
  }
  conky::stop_all_callbacks();

  CHECK(std::string(buffer) == "MPD not responding");
  // Waiting for a reply takes ten seconds.
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

#endif /* BUILD_MPD */
