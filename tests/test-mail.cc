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

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <conky.h>
#include <content/text_object.h>
#include <data/network/mail.h>
#include <data/network/mboxscan.h>
#include <lua/lua-config.hh>
#include <update-cb.hh>

namespace {
void configure() {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);
}

template <typename Print>
std::string print(Print print_mail, struct text_object *obj) {
  char buffer[1024] = "";
  print_mail(obj, buffer, sizeof(buffer));
  return buffer;
}

struct temporary_directory {
  std::filesystem::path path;

  temporary_directory() {
    std::string name =
        (std::filesystem::temp_directory_path() / "conky-mail-XXXXXX").string();
    REQUIRE(mkdtemp(name.data()) != nullptr);
    path = name;
  }
  ~temporary_directory() { std::filesystem::remove_all(path); }
};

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

// Sends the greeting, then one reply for each command.
std::function<void(int)> replies(std::vector<std::string> lines) {
  return [lines = std::move(lines)](int client) {
    std::array<char, 512> request;
    bool first = true;
    for (const auto &line : lines) {
      if (!first && recv(client, request.data(), request.size(), 0) <= 0) {
        return;
      }
      first = false;
      send_text(client, line);
    }
  };
}

// Runs the mail thread once and returns the number it reports.
std::string fetch(void (*print_mail)(text_object *, char *, unsigned int),
                  struct text_object *obj, const std::string &expected,
                  const std::function<void()> &wait) {
  std::string text = print(print_mail, obj);
  conky::run_all_callbacks();
  wait();
  for (int i = 0; i < 100 && text != expected; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    text = print(print_mail, obj);
  }
  conky::stop_all_callbacks();
  return text;
}
}  // namespace

TEST_CASE("maildir flags come from the end of the file name",
          "[security][mail]") {
  configure();
  const double saved_time = std::exchange(current_update_time, 1000.0);
  temporary_directory maildir;
  std::filesystem::create_directory(maildir.path / "cur");
  std::filesystem::create_directory(maildir.path / "new");
  for (const char *name : {"1.no-flags", "2.HOST-TRFD:2,S", "3.host:2,FS"}) {
    std::ofstream(maildir.path / "cur" / name) << "mail";
  }

  struct text_object obj{};
  parse_local_mail_args(&obj, maildir.path.c_str());
  CHECK(print(print_mails, &obj) == "3");
  CHECK(print(print_seen_mails, &obj) == "2");
  CHECK(print(print_unseen_mails, &obj) == "1");
  CHECK(print(print_flagged_mails, &obj) == "1");
  CHECK(print(print_trashed_mails, &obj) == "0");
  free_local_mails(&obj);
  current_update_time = saved_time;
}

TEST_CASE("mail paths can be longer than their buffer", "[security][mail]") {
  configure();
  struct text_object obj{};
  parse_local_mail_args(&obj, ("/" + std::string(1000, 'x') + " 10").c_str());
  REQUIRE(obj.data.opaque != nullptr);
  free_local_mails(&obj);
}

TEST_CASE("mboxscan keeps its text within the buffer", "[security][mail]") {
  configure();
  const double saved_time = std::exchange(current_update_time, 1000.0);
  temporary_directory directory;
  const auto mbox = directory.path / "mbox";
  {
    std::ofstream file(mbox);
    for (int i = 0; i < 10; ++i) {
      file << "From someone\nFrom: " << std::string(40, 'f')
           << "\nSubject: " << std::string(40, 's') << "\n\nbody\n";
    }
  }

  struct text_object obj{};
  parse_mboxscan_arg(&obj, ("-n 10 " + mbox.string()).c_str());
  const std::string text = print(print_mboxscan, &obj);
  free_mboxscan(&obj);
  current_update_time = saved_time;

  REQUIRE(text.rfind("F: ffff", 0) == 0);
  // The buffer has text_buffer_size bytes, including the null byte.
  REQUIRE(text.size() == text_buffer_size.get(*state) - 1);
}

TEST_CASE("IMAP replies", "[security][mail]") {
  configure();
  const std::vector<std::string> login{"* OK ready\r\n",
                                       "* CAPABILITY IMAP4\r\nabc OK\r\n",
                                       "+ go\r\n", "a1 OK\r\n"};
  const auto check = [&login](const std::string &status,
                              const std::string &expected) {
    auto lines = login;
    lines.push_back(status);
    lines.emplace_back("a3 OK\r\n");
    test_server server(replies(lines));
    struct text_object obj{};
    parse_imap_mail_args(
        &obj, ("127.0.0.1 user pass -r 1 -p " + server.port()).c_str());
    REQUIRE(fetch(print_imap_unseen, &obj, expected,
                  [&server] { server.wait(); }) == expected);
    free_mail_obj(&obj);
  };

  SECTION("complete") {
    check("* STATUS INBOX (MESSAGES 3 UNSEEN 1)\r\na2 OK\r\n", "1");
  }
  SECTION("without the closing parenthesis") {
    check("* STATUS INBOX (MESSAGES 3 UNSEEN 1\r\na2 OK\r\n", "0");
  }
}

TEST_CASE("IMAP updates without their first character", "[security][mail]") {
  configure();
  test_server server([](int client) {
    replies({"* OK ready\r\n", "* CAPABILITY IMAP4 IDLE \r\nabc OK\r\n",
             "+ go\r\n", "a1 OK\r\n",
             "* STATUS INBOX (MESSAGES 3 UNSEEN 1)\r\na2 OK\r\n", "a4 OK\r\n",
             "+ idling\r\n"})(client);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    send_text(client, "4 EXISTS\r\n1 RECENT\r\n");
  });
  struct text_object obj{};
  parse_imap_mail_args(
      &obj, ("127.0.0.1 user pass -r 1 -p " + server.port()).c_str());
  REQUIRE(fetch(print_imap_messages, &obj, "3", [&server] { server.wait(); }) ==
          "3");
  free_mail_obj(&obj);
}

TEST_CASE("POP3 closes its connection", "[security][mail]") {
  configure();
  bool closed = false;
  test_server server([&closed](int client) {
    replies({"+OK ready\r\n", "+OK \r\n", "+OK \r\n", "+OK 2 300\r\n",
             "+OK bye\r\n"})(client);
    char byte;
    closed = recv(client, &byte, 1, 0) == 0;
  });
  struct text_object obj{};
  parse_pop3_mail_args(
      &obj, ("127.0.0.1 user pass -r 1 -p " + server.port()).c_str());
  REQUIRE(fetch(print_pop3_unseen, &obj, "2", [&server] { server.wait(); }) ==
          "2");
  REQUIRE(closed);
  free_mail_obj(&obj);
}

TEST_CASE("mail servers that do not resolve are not fatal",
          "[security][mail]") {
  configure();
  struct text_object obj{};
  parse_imap_mail_args(&obj, "invalid..host user pass -r 1");
  REQUIRE(fetch(print_imap_unseen, &obj, "0", [] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
          }) == "0");
  free_mail_obj(&obj);
}

TEST_CASE("IMAP folders work with and without quotes", "[security][mail]") {
  configure();
  const auto requested_folder = [](const std::string &option) {
    std::string status;
    test_server server([&status](int client) {
      std::array<char, 512> request;
      for (const char *line :
           {"* OK ready\r\n", "* CAPABILITY IMAP4\r\nabc OK\r\n", "+ go\r\n",
            "a1 OK\r\n", "* STATUS x (MESSAGES 3 UNSEEN 1)\r\na2 OK\r\n",
            "a3 OK\r\n"}) {
        send_text(client, line);
        const ssize_t size = recv(client, request.data(), request.size(), 0);
        if (size <= 0) { return; }
        const std::string text(request.data(), size);
        if (text.rfind("a2 ", 0) == 0) { status = text; }
      }
    });
    struct text_object obj{};
    parse_imap_mail_args(
        &obj, ("127.0.0.1 user pass " + option + " -r 1 -p " + server.port())
                  .c_str());
    REQUIRE(obj.data.opaque != nullptr);
    fetch(print_imap_unseen, &obj, "1", [&server] { server.wait(); });
    free_mail_obj(&obj);
    return status;
  };

  const std::string end = " (MESSAGES UNSEEN)\r\n";
  CHECK(requested_folder("") == "a2 STATUS \"INBOX\"" + end);
  CHECK(requested_folder("-f 'My Mail'") == "a2 STATUS \"My Mail\"" + end);
  CHECK(requested_folder("-f Work") == "a2 STATUS \"Work\"" + end);
}

TEST_CASE("mail options without a closing quote are rejected",
          "[security][mail]") {
  configure();
  struct text_object obj{};

  SECTION("folder") {
    parse_imap_mail_args(&obj, "127.0.0.1 user pass -f 'Work -p 1");
  }
  SECTION("IMAP command") {
    parse_imap_mail_args(&obj, "127.0.0.1 user pass -e 'true -p 1");
  }
  SECTION("POP3 command") {
    parse_pop3_mail_args(&obj, "127.0.0.1 user pass -e 'true -p 1");
  }
  REQUIRE(obj.data.opaque == nullptr);
  REQUIRE(print(print_imap_unseen, &obj).empty());
}
