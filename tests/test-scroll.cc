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

#include <algorithm>
#include <array>
#include <memory>
#include <string>

#include <conky.h>
#include <content/scroll.h>
#include <content/text_object.h>
#include <lua/lua-config.hh>

namespace {
// Calls a print callback with room for `size` bytes and returns the text. The
// bytes after that must stay untouched.
template <typename Print>
std::string print_small(Print print, struct text_object *obj,
                        unsigned int size = 8) {
  constexpr char kGuard = '\x7f';
  std::array<char, 128> buffer;
  buffer.fill(kGuard);
  buffer[0] = '\0';
  print(obj, buffer.data(), size);
  const char *text = buffer.data();
  const char *end = std::find(text, text + size, '\0');
  REQUIRE(end != text + size);
  REQUIRE(std::all_of(buffer.data() + size, buffer.data() + buffer.size(),
                      [](char c) { return c == kGuard; }));
  return {text, end};
}

void configure(const std::string &settings = "") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);
  state->loadstring(("conky.config = {" + settings + "}").c_str());
  state->call(0, 0);
}

struct scroll_object {
  struct text_object object{};

  explicit scroll_object(const char *arg) {
    parse_scroll_arg(&object, arg, nullptr, nullptr);
  }
  ~scroll_object() { free_scroll(&object); }

  std::string print(unsigned int size) {
    return print_small(print_scroll, &object, size);
  }
};
}  // namespace

TEST_CASE("scroll keeps its text within the output buffer",
          "[security][scroll]") {
  configure();

  SECTION("the visible part is longer than the buffer") {
    scroll_object scroll("wait 20 1 the quick brown fox jumps over the dog");
    REQUIRE(scroll.print(8) == "the qui");
    REQUIRE(scroll.print(8) == "he quic");
    REQUIRE(scroll.print(1).empty());
  }

  SECTION("the visible part fits") {
    scroll_object scroll("wait 5 2 abcdefgh");
    REQUIRE(scroll.print(64) == "abcde");
    REQUIRE(scroll.print(64) == "cdefg");
  }

  SECTION("spaces come before text that scrolls to the left") {
    scroll_object scroll("4 3 abcdefgh");
    REQUIRE(scroll.print(64) == "    ");
    REQUIRE(scroll.print(64) == " abc");
    REQUIRE(scroll.print(64) == "cdef");
    REQUIRE(scroll.print(64) == "fgh ");
  }

  SECTION("text that scrolls to the right") {
    scroll_object scroll("right 4 2 abcdefgh");
    REQUIRE(scroll.print(64) == "    ");
    REQUIRE(scroll.print(64) == "gh  ");
    REQUIRE(scroll.print(64) == "efgh");
    REQUIRE(scroll.print(4) == "cde");
  }
}

#ifdef BUILD_GUI
TEST_CASE("scroll handles UTF-8 text that is cut off inside a character",
          "[security][scroll]") {
  // The text fills its 64 byte buffer: 20 spaces, 21 characters of two bytes
  // and the first byte of another one.
  configure("override_utf8_locale = true, max_user_text = 64");
  std::string arg = "20 1 ";
  for (int i = 0; i < 100; ++i) { arg += "\xc3\xa9"; }
  scroll_object scroll(arg.c_str());

  std::string text;
  for (int i = 0; i < 42; ++i) { text = scroll.print(64); }
  REQUIRE(text == "\xc3" + std::string(19, ' '));
  REQUIRE(scroll.print(64) == std::string(20, ' '));
}
#endif
