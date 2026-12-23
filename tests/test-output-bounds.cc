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

#include <array>
#include <cstring>
#include <memory>
#include <set>
#include <string>

#include <conky.h>
#include <content/text_object.h>
#include <lua/lua-config.hh>

#ifdef BUILD_GUI
#include <output/gui.h>
#include <output/output-setting.hh>
#endif
#ifdef BUILD_X11
#include <output/x11.h>
#endif
#ifdef __linux__
#include <data/network/net_stat.h>
#endif

#ifdef BUILD_CURL
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <chrono>
#include <future>
#include <thread>

#include <data/network/ccurl_thread.h>
#include <update-cb.hh>
#endif

namespace {

constexpr size_t kBufferSize = 8;
constexpr char kGuard = '\x7f';

using print_function = void (*)(struct text_object *, char *, unsigned int);

// Calls a print callback with a small buffer that is followed by guard bytes,
// and returns the text. A missing null byte makes the text run into them.
std::string print_small(print_function print, struct text_object *obj) {
  std::array<char, kBufferSize * 2> buffer;
  buffer.fill(kGuard);
  buffer[0] = '\0';
  buffer.back() = '\0';
  print(obj, buffer.data(), kBufferSize);
  return buffer.data();
}

#ifdef BUILD_CURL
// Answers one HTTP request on localhost.
class http_server {
 public:
  explicit http_server(const std::string &body)
      : fd_(socket(AF_INET, SOCK_STREAM, 0)),
        reply_("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
               std::to_string(body.size()) + "\r\n\r\n" + body) {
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
    REQUIRE(listen(fd_, 1) == 0);
    done_ = std::async(std::launch::async, [this] { serve(); });
  }

  ~http_server() {
    done_.wait();
    close(fd_);
  }

  std::string url() const {
    return "http://127.0.0.1:" + std::to_string(port_) + "/";
  }

 private:
  void serve() {
    int client = accept(fd_, nullptr, nullptr);
    if (client == -1) { return; }
    std::string request;
    std::array<char, 512> chunk;
    while (request.find("\r\n\r\n") == std::string::npos) {
      ssize_t received = recv(client, chunk.data(), chunk.size(), 0);
      if (received <= 0) { break; }
      request.append(chunk.data(), received);
    }
    send(client, reply_.data(), reply_.size(), 0);
    close(client);
  }

  int fd_;
  int port_{0};
  std::string reply_;
  std::future<void> done_;
};
#endif

}  // namespace

#ifdef BUILD_CURL
TEST_CASE("curl truncates a long reply to the output buffer",
          "[security][curl]") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);

  const size_t reply_size =
      GENERATE(kBufferSize - 1, kBufferSize, kBufferSize * 4);
  CAPTURE(reply_size);

  struct text_object obj{};
  std::string text;
  {
    http_server server(std::string(reply_size, 'x'));
    curl_parse_arg(&obj, server.url().c_str());

    // The first call registers the download, which then runs on a thread.
    text = print_small(curl_print, &obj);
    conky::run_all_callbacks();
    for (int i = 0; i < 500 && text.empty(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      text = print_small(curl_print, &obj);
    }
  }
  curl_obj_free(&obj);
  conky::stop_all_callbacks();

  REQUIRE(text == std::string(kBufferSize - 1, 'x'));
}
#endif

#ifdef __linux__
TEST_CASE("addrs truncates its text to the output buffer",
          "[security][addrs]") {
  auto ns = std::make_unique<struct net_stat>();
  struct text_object obj{};
  obj.data.opaque = ns.get();

  strcpy(ns->addrs, "192.168.100.200, ");
  REQUIRE(print_small(print_addrs, &obj) == "192.168");

  // Without an address the text just fits, null byte included.
  ns->addrs[0] = '\0';
  REQUIRE(print_small(print_addrs, &obj) == "0.0.0.0");
}
#endif

#ifdef BUILD_GUI
namespace conky {
extern std::set<output_t> resolved_outputs;
}

namespace {
// Makes the given display output look active.
struct active_output {
  std::set<conky::output_t> saved = conky::resolved_outputs;

  explicit active_output(conky::output_t output) {
    conky::resolved_outputs = {output};
  }
  ~active_output() { conky::resolved_outputs = saved; }
};
}  // namespace

TEST_CASE("desktop variables truncate their text to the output buffer",
          "[security][desktop]") {
  struct text_object obj{};

  SECTION("without a desktop output") {
    active_output console(conky::output_t::CONSOLE);
    // They all print "Not running in ...".
    for (auto print : {print_monitor, print_monitor_number, print_desktop,
                       print_desktop_number, print_desktop_name}) {
      REQUIRE(print_small(print, &obj) == "Not run");
    }
  }

#ifdef BUILD_X11
  SECTION("long desktop name") {
    active_output x11(conky::output_t::X11);
    const std::string saved = info.x11.desktop.name;
    info.x11.desktop.name = "workspace";
    const std::string text = print_small(print_desktop_name, &obj);
    info.x11.desktop.name = saved;
    REQUIRE(text == "workspa");
  }
#endif
}
#endif
