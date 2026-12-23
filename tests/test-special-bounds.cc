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

#ifdef BUILD_GUI

#include <algorithm>
#include <array>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <conky.h>
#include <content/specials.h>
#include <content/text_object.h>
#include <lua/lua-config.hh>
#include <output/display-output.hh>
#include <output/output-setting.hh>

namespace conky {
extern std::set<output_t> resolved_outputs;
}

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

// Prints to stdout, next to a graphical output that needs no display.
struct specials_context {
  special_node *saved_specials = std::exchange(specials, nullptr);
  int saved_count = std::exchange(special_count, 0);
  std::set<conky::output_t> saved_resolved = conky::resolved_outputs;
  std::vector<conky::display_output_base *> saved_active =
      conky::active_display_outputs;
  conky::display_output_base output{"bounds test", conky::output_t::X11};

  specials_context() {
    state = std::make_unique<lua::state>();
    conky::export_symbols(*state);
    state->loadstring("conky.config = {out_to_console = true}");
    state->call(0, 0);
    output.is_graphical = true;
    conky::resolved_outputs = {conky::output_t::X11};
    conky::active_display_outputs = {&output};
  }

  ~specials_context() {
    while (specials != nullptr) {
      delete std::exchange(specials, specials->next);
    }
    specials = saved_specials;
    special_count = saved_count;
    conky::resolved_outputs = saved_resolved;
    conky::active_display_outputs = saved_active;
  }
};
}  // namespace

TEST_CASE("text bars and graphs keep within the output buffer",
          "[security][specials]") {
  specials_context context;
  struct text_object obj{};

  SECTION("bar") {
    scan_bar(&obj, "10,20", 1.0);
    const auto half = [](text_object *o, char *p, unsigned int size) {
      new_bar(o, p, size, 0.5);
    };
    REQUIRE(print_small(half, &obj, 64) == "##########..........");
    REQUIRE(print_small(half, &obj, 8) == "####...");
    REQUIRE(print_small(half, &obj, 2) == "#");
    free(obj.special_data);
  }

  SECTION("graph") {
    scan_graph(&obj, "10,20", 1.0, FALSE);
    const auto full = [](text_object *o, char *p, unsigned int size) {
      special_count = 0;
      new_graph(o, p, static_cast<int>(size), 1.0);
    };
    const std::string text = print_small(full, &obj, 64);
    REQUIRE(text == std::string(19, ' ') + "#");
    REQUIRE(print_small(full, &obj, 8) == std::string(7, ' '));
    obj.callbacks.free(&obj);
  }

  SECTION("gauge") {
    scan_gauge(&obj, "10,20", 1.0);
    const auto full = [](text_object *o, char *p, unsigned int size) {
      new_gauge(o, p, size, 1.0);
    };
    REQUIRE(print_small(full, &obj, 8) == " ._");
    REQUIRE(print_small(full, &obj, 3) == " .");
    free(obj.special_data);
  }
}

TEST_CASE("special markers need room for their null byte",
          "[security][specials]") {
  specials_context context;
  struct text_object obj{};
  const std::string marker(1, SPECIAL_CHAR);

  for (auto print : {new_fg, new_bg, new_outline, new_offset, new_voffset,
                     new_save_coordinates, new_alignr, new_alignc, new_goto}) {
    special_count = 0;
    REQUIRE(print_small(print, &obj, 1).empty());
    REQUIRE(special_count == 0);
    REQUIRE(print_small(print, &obj, 2) == marker);
    REQUIRE(special_count == 1);
  }
}

#endif /* BUILD_GUI */
