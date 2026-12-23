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

#include <common.h>
#include <conky.h>
#include <content/combine.h>
#include <content/text_object.h>
#include <core.h>
#include <data/misc.h>
#include <data/timeinfo.h>
#include <data/top.h>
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

// Prints a variable whose argument is evaluated first.
template <typename Print>
std::string print_evaluated(Print print, const char *arg, unsigned int size) {
  struct text_object obj{};
  struct text_object sub{};
  extract_variable_text_internal(&sub, arg);
  obj.sub = &sub;
  const std::string text = print_small(print, &obj, size);
  free_text_objects(&sub);
  return text;
}
}  // namespace

TEST_CASE("combine keeps its text within the output buffer",
          "[security][combine]") {
  configure();
  struct text_object obj{};
  parse_combine_arg(&obj, "${uppercase left} ${uppercase right}");

  REQUIRE(print_small(print_combine, &obj, 64) == "LEFT RIGHT\n");
  REQUIRE(print_small(print_combine, &obj, 8) == "LEFT RI");
  REQUIRE(print_small(print_combine, &obj, 3) == "LE");
  free_combine(&obj);
}

TEST_CASE("format_time keeps its text within the output buffer",
          "[security][format_time]") {
  configure("times_in_seconds = true");
  const auto format = [](const char *arg, unsigned int size) {
    return print_evaluated(print_format_time, arg, size);
  };

  REQUIRE(format("3725 \"\\h:\\m:\\s\"", 64) == "1:2:5");
  REQUIRE(format("3725 \"\\h:\\m:\\s\"", 6) == "1:2:5");
  REQUIRE(format("3725 \"\\h:\\m:\\s\"", 4) == "1:2");

  SECTION("only zeros after the decimal point are stripped") {
    REQUIRE(format("0.0000000001 \"\\Sx\"", 64) == "0");
    REQUIRE(format("100.0000000001 \"\\Sx\"", 64) == "100");
    REQUIRE(format("10.5 \"\\Sx\"", 64) == "10.5");
  }

  SECTION("the format ends after a backslash") {
    REQUIRE(format("5 \"\\s\\", 64) == "5");
  }
}

TEST_CASE("rstrip only looks at the text", "[security][rstrip]") {
  configure();
  struct text_object obj{};
  const auto strip = [&obj](std::string text, unsigned int size) {
    obj.data.s = text.data();
    return print_small(strip_trailing_whitespace, &obj, size);
  };

  REQUIRE(strip("ab \t ", 64) == "ab");
  REQUIRE(strip("a b", 64) == "a b");
  REQUIRE(strip("   ", 64).empty());
  REQUIRE(strip("ab", 1).empty());
}

TEST_CASE("to_bytes accepts any unit length", "[security][to_bytes]") {
  configure();
  const std::string unit(100, 'k');

  REQUIRE(print_evaluated(print_to_bytes, "2KiB", 64) == "2048.000000");
  REQUIRE(print_evaluated(print_to_bytes, ("2" + unit).c_str(), 64) ==
          ("2" + unit).substr(0, 63));
}

TEST_CASE("top name keeps its text within the output buffer",
          "[security][top]") {
  configure();
  char name[] = "a-rather-long-process-name";
  struct process process{};
  process.name = name;
  process.basename = name;
  struct process *saved = info.cpu[0];
  info.cpu[0] = &process;

  struct text_object obj{};
  REQUIRE(parse_top_args("top", "name 1", &obj) != 0);
  const std::string full = print_small(obj.callbacks.print, &obj, 64);
  const std::string cut = print_small(obj.callbacks.print, &obj, 8);
  obj.callbacks.free(&obj);
  info.cpu[0] = saved;

  REQUIRE(full == "a-rather-long-pr");
  REQUIRE(cut == "a-rathe");
}
