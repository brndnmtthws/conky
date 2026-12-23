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

#include <memory>
#include <string>

#include <conky.h>
#include <content/text_object.h>
#include <data/fs.h>
#include <data/network/read_tcpip.h>
#include <data/tailhead.h>
#include <lua/lua-config.hh>

#ifdef BUILD_ICONV
#include <data/iconv_tools.h>
#endif

void fill_p(const char *, struct text_object *, char *, unsigned int);

namespace {
void configure() {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);
}
}  // namespace

TEST_CASE("long arguments fit their buffers", "[security][arguments]") {
  configure();
  const std::string name(1000, 'x');
  struct text_object obj{};

  SECTION("file system path") {
    const std::string longest(DEFAULT_TEXT_BUFFER_SIZE - 1, 'x');
    const auto *fs = prepare_fs_stat(longest.c_str());
    REQUIRE(fs != nullptr);
    REQUIRE(fs->path == longest);
    REQUIRE(prepare_fs_stat((longest + "x").c_str()) == nullptr);
    clear_fs_stats();
  }

  SECTION("head") {
    init_tailhead("head", ("/" + name + " 1").c_str(), &obj);
    obj.callbacks.free(&obj);
  }

  SECTION("read_tcp") {
    parse_read_tcpip_arg(&obj, (name + " 1234").c_str(), nullptr);
    free_read_tcpip(&obj);
  }

#ifdef BUILD_ICONV
  SECTION("iconv_start") {
    init_iconv_start(&obj, nullptr, (name + " " + name).c_str());
    REQUIRE(obj.data.i == 0);
  }
#endif
}

#ifdef BUILD_ICONV
TEST_CASE("iconv can start again after a reload", "[security][iconv]") {
  struct text_object obj{};
  for (int i = 0; i < 3; ++i) {
    init_iconv_start(&obj, nullptr, "UTF-8 ISO-8859-1");
    REQUIRE(obj.data.i == 1);
    init_iconv_stop();
    free_iconv(&obj);
  }
}
#endif

TEST_CASE("exec output drops characters before a backspace",
          "[security][exec]") {
  struct text_object obj{};
  char buffer[16];
  const auto fill = [&](const char *output) {
    fill_p(output, &obj, buffer, sizeof(buffer));
    return std::string(buffer);
  };

  REQUIRE(fill("dog\b\b\bcat") == "cat");
  REQUIRE(fill("\b\bcat") == "cat");
  REQUIRE(fill("cats\b") == "cat");
  REQUIRE(fill("a\bb\bc") == "c");
  REQUIRE(fill("cat") == "cat");
  REQUIRE(fill("").empty());
}
