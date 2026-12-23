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

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <future>
#include <memory>
#include <string>
#include <utility>

#include <conky.h>
#include <content/text_object.h>
#include <data/network/read_tcpip.h>
#include <lua/lua-config.hh>

namespace {

constexpr size_t kBufferSize = 16;
constexpr char kGuard = '\x7f';

// Sends one reply to the first client that connects (TCP) or writes (UDP).
class reply_server {
 public:
  reply_server(int type, std::string reply)
      : fd_(socket(AF_INET, type, 0)), reply_(std::move(reply)) {
    REQUIRE(fd_ != -1);
    // Do not wait forever if the client never shows up.
    struct timeval timeout{5, 0};
    setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    auto *sa = reinterpret_cast<struct sockaddr *>(&addr);
    REQUIRE(bind(fd_, sa, len) == 0);
    REQUIRE(getsockname(fd_, sa, &len) == 0);
    port_ = ntohs(addr.sin_port);
    if (type == SOCK_STREAM) { REQUIRE(listen(fd_, 1) == 0); }

    done_ = std::async(std::launch::async, [this, type] {
      type == SOCK_STREAM ? serve_tcp() : serve_udp();
    });
  }

  ~reply_server() {
    done_.wait();
    close(fd_);
  }

  std::string target() const { return "127.0.0.1 " + std::to_string(port_); }

 private:
  void serve_tcp() {
    int client = accept(fd_, nullptr, nullptr);
    if (client == -1) { return; }
    send(client, reply_.data(), reply_.size(), 0);
    // Hold the connection open until the client has read and closed it.
    char byte;
    recv(client, &byte, 1, 0);
    close(client);
  }

  void serve_udp() {
    char byte;
    struct sockaddr_storage peer{};
    socklen_t len = sizeof(peer);
    auto *sa = reinterpret_cast<struct sockaddr *>(&peer);
    if (recvfrom(fd_, &byte, 1, 0, sa, &len) == -1) { return; }
    sendto(fd_, reply_.data(), reply_.size(), 0, sa, len);
  }

  int fd_;
  int port_{0};
  std::string reply_;
  std::future<void> done_;
};

}  // namespace

TEST_CASE("read_tcp and read_udp stay within the output buffer",
          "[security][read_tcpip]") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);

  const int type = GENERATE(SOCK_STREAM, SOCK_DGRAM);
  const size_t reply_size =
      GENERATE(size_t{5}, kBufferSize - 1, kBufferSize, kBufferSize * 4);
  CAPTURE(type, reply_size);

  // One byte more than the callback is told about, to catch a write past it.
  std::array<char, kBufferSize + 1> buffer;
  buffer.fill(kGuard);
  buffer[0] = '\0';

  struct text_object obj{};
  {
    reply_server server(type, std::string(reply_size, 'x'));
    parse_read_tcpip_arg(&obj, server.target().c_str(), nullptr);
    if (type == SOCK_STREAM) {
      print_read_tcp(&obj, buffer.data(), kBufferSize);
    } else {
      print_read_udp(&obj, buffer.data(), kBufferSize);
    }
  }
  free_read_tcpip(&obj);

  REQUIRE(buffer[kBufferSize] == kGuard);
  REQUIRE(std::string(buffer.data()) ==
          std::string(std::min(reply_size, kBufferSize - 1), 'x'));
}

TEST_CASE("tcp_ping shows the time to connect", "[read_tcpip]") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);

  std::array<char, kBufferSize> buffer{};
  struct text_object obj{};
  {
    reply_server server(SOCK_STREAM, "x");
    parse_tcp_ping_arg(&obj, server.target().c_str(), nullptr);
    print_tcp_ping(&obj, buffer.data(), buffer.size());
  }
  free_tcp_ping(&obj);

  const std::string text = buffer.data();
  REQUIRE(!text.empty());
  REQUIRE(std::all_of(text.begin(), text.end(),
                      [](unsigned char c) { return std::isdigit(c) != 0; }));
}
