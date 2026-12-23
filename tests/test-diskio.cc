/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Any original torsmo code is licensed under the BSD license
 *
 * All code written since the fork of torsmo is licensed under the GPL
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

#include <memory>
#include <string>

#include <config.h>
#include <conky.h>
#include <data/hardware/diskio.h>
#include <lua/lua-config.hh>

#if BUILD_X11
TEST_CASE("diskiographval returns correct value") {
  struct text_object obj;

  SECTION("for valid data") {
    diskio_stat *diskio = new diskio_stat;
    diskio->current = 2.5;

    obj.data.opaque = diskio;

    REQUIRE_THAT(diskiographval(&obj), Catch::Matchers::WithinRel(2.5, 0.05));

    delete diskio;
  }
}
#endif

TEST_CASE("diskio device names can be longer than their buffer",
          "[security][diskio]") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);
  clear_diskio_stats();

  for (const char *prefix : {"", "/dev/", "label:", "partuuid:"}) {
    const std::string name = prefix + std::string(1000, 'x');
    auto *first = prepare_diskio_stat(name.c_str());
    REQUIRE(first != nullptr);
    CHECK(std::string(first->dev).size() < DEFAULT_TEXT_BUFFER_SIZE);
    CHECK(prepare_diskio_stat(name.c_str()) == first);
  }
  clear_diskio_stats();
}
