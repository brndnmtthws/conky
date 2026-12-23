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

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <conky.h>
#include <content/text_object.h>
#include <data/tailhead.h>
#include <lua/lua-config.hh>

namespace {

constexpr size_t kBufferSize = 16;
constexpr char kGuard = '\x7f';

class temp_dir {
 public:
  temp_dir() {
    std::string name =
        (std::filesystem::temp_directory_path() / "conky-XXXXXX").string();
    REQUIRE(mkdtemp(name.data()) != nullptr);
    path_ = name;
  }
  ~temp_dir() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  std::string file(const char *name) const { return (path_ / name).string(); }

 private:
  std::filesystem::path path_;
};

// A fifo that this process keeps open for writing.
class open_writer {
 public:
  explicit open_writer(const std::string &path) {
    REQUIRE(mkfifo(path.c_str(), 0600) == 0);
    fd_ = open(path.c_str(), O_RDWR | O_NONBLOCK);
    REQUIRE(fd_ != -1);
  }
  ~open_writer() { close(fd_); }

  void send(const std::string &text) const {
    REQUIRE(write(fd_, text.data(), text.size()) ==
            static_cast<ssize_t>(text.size()));
  }

 private:
  int fd_;
};

// An output buffer with guard bytes on both sides.
class guarded_buffer {
 public:
  guarded_buffer() {
    bytes_.fill(kGuard);
    *data() = '\0';
  }

  char *data() { return bytes_.data() + kMargin; }

  bool guards_intact(size_t size) const {
    auto is_guard = [](char c) { return c == kGuard; };
    return std::all_of(bytes_.begin(), bytes_.begin() + kMargin, is_guard) &&
           std::all_of(bytes_.begin() + kMargin + size, bytes_.end(), is_guard);
  }

 private:
  static constexpr size_t kMargin = 128;
  std::array<char, kMargin * 3> bytes_;
};

struct tailhead_object {
  struct text_object obj{};

  tailhead_object(const char *type, const std::string &path) {
    init_tailhead(type, (path + " 1").c_str(), &obj);
  }
  ~tailhead_object() { obj.callbacks.free(&obj); }
};

}  // namespace

TEST_CASE("head and tail stay within the output buffer",
          "[security][tailhead]") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);

  temp_dir dir;
  guarded_buffer buffer;

  SECTION("head of a fifo that sends no newline") {
    const std::string path = dir.file("fifo");
    open_writer writer(path);
    writer.send(std::string(kBufferSize * 4, 'x'));

    tailhead_object head("head", path);
    print_head(&head.obj, buffer.data(), kBufferSize);

    REQUIRE(buffer.guards_intact(kBufferSize));
    REQUIRE(std::string(buffer.data()) == std::string(kBufferSize - 1, 'x'));
  }

  SECTION("head of a fifo stops after the wanted lines") {
    const std::string path = dir.file("fifo");
    open_writer writer(path);
    writer.send("one\ntwo\n");

    tailhead_object head("head", path);
    print_head(&head.obj, buffer.data(), kBufferSize);

    REQUIRE(buffer.guards_intact(kBufferSize));
    REQUIRE(std::string(buffer.data()) == "one\n");
  }

  SECTION("tail of a fifo that has no data yet") {
    const std::string path = dir.file("fifo");
    open_writer writer(path);

    tailhead_object tail("tail", path);
    print_tail(&tail.obj, buffer.data(), kBufferSize);

    REQUIRE(buffer.guards_intact(kBufferSize));
    REQUIRE(std::string(buffer.data()).empty());
  }

  SECTION("cached text that no longer fits") {
    const std::string path = dir.file("file");
    std::ofstream(path) << std::string(kBufferSize * 4, 'x');

    tailhead_object head("head", path);
    print_head(&head.obj, buffer.data(), kBufferSize * 8);
    REQUIRE(std::string(buffer.data()).size() == kBufferSize * 4);

    guarded_buffer smaller;
    print_head(&head.obj, smaller.data(), kBufferSize);

    REQUIRE(smaller.guards_intact(kBufferSize));
    REQUIRE(smaller.data()[kBufferSize - 1] == '\0');
    REQUIRE(std::string(smaller.data(), kBufferSize - 1) ==
            std::string(kBufferSize - 1, 'x'));
  }
}
