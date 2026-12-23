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

#ifdef BUILD_IRC

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <functional>
#include <future>
#include <string>
#include <thread>
#include <utility>

#include <content/text_object.h>
#include <data/network/irc.h>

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

// Reads until the client has sent `text`.
bool receive(int fd, const std::string &text) {
  std::string received;
  std::array<char, 512> chunk;
  while (received.find(text) == std::string::npos) {
    ssize_t length = recv(fd, chunk.data(), chunk.size(), 0);
    if (length <= 0) { return false; }
    received.append(chunk.data(), length);
  }
  return true;
}
}  // namespace

TEST_CASE("irc shows channel messages", "[security][irc]") {
  test_server server([](int client) {
    if (!receive(client, "USER ")) { return; }
    send_text(client, ":test 001 conky :Welcome\r\n:test 376 conky :End\r\n");
    if (!receive(client, "JOIN #conky")) { return; }
    // These leave out the text or the sender.
    send_text(client,
              ":nick!user@host PRIVMSG #conky\r\nPRIVMSG #conky :text\r\n"
              ":test 433\r\n");
    for (int i = 0; i < 200; ++i) {
      send_text(client, ":nick!user@host PRIVMSG #conky :hello\r\n");
    }
    receive(client, "wait until the client disconnects");
  });

  struct text_object obj{};
  parse_irc_args(&obj, ("127.0.0.1:" + server.port() + " #conky").c_str());
  std::string text;
  const auto count = [&text] {
    size_t lines = 0;
    for (size_t i = 0; (i = text.find("nick: hello", i)) != std::string::npos;
         ++i) {
      ++lines;
    }
    return lines;
  };
  for (int i = 0; i < 1000 && count() < 200; ++i) {
    // Each message is shown once if there is no line limit.
    char buffer[8192] = "";
    print_irc(&obj, buffer, sizeof(buffer));
    text += buffer;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  free_irc(&obj);
  REQUIRE(count() == 200);
}

#endif /* BUILD_IRC */
