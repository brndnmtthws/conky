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

#ifdef BUILD_ICAL

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <content/text_object.h>
#include <data/ical.h>

TEST_CASE("ical shows upcoming events", "[security][ical]") {
  std::string path =
      (std::filesystem::temp_directory_path() / "conky-ical-XXXXXX").string();
  const int fd = mkstemp(path.data());
  REQUIRE(fd != -1);
  close(fd);
  std::ofstream(path) << "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n"
                         "BEGIN:VEVENT\r\nUID:1\r\n"
                         "DTSTART:20900101T120000Z\r\n"
                         "SUMMARY:Lunch\r\nEND:VEVENT\r\n"
                         "BEGIN:VEVENT\r\nUID:2\r\n"
                         "DTSTART:20900102T120000Z\r\nEND:VEVENT\r\n"
                         "END:VCALENDAR\r\n";

  const auto print = [&path](const std::string &number) {
    struct text_object obj{};
    char buffer[64] = "";
    parse_ical_args(&obj, (number + " " + path).c_str(), nullptr, nullptr);
    print_ical(&obj, buffer, sizeof(buffer));
    free_ical(&obj);
    return std::string(buffer);
  };
  CHECK(print("1") == "Lunch");
  CHECK(print("2").empty());  // has no summary
  CHECK(print("3").empty());  // does not exist
  std::filesystem::remove(path);
}

#endif /* BUILD_ICAL */
