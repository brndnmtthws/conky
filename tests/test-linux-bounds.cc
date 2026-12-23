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

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <memory>
#include <string>

#include <conky.h>
#include <content/text_object.h>
#include <core.h>
#include <data/network/net_stat.h>
#include <data/os/linux.h>
#include <data/proc.h>
#include <lua/lua-config.hh>

namespace {
// Runs a process with the given environment and lists its variables.
std::string list_environment(char *const environment[]) {
  int started[2];
  REQUIRE(pipe(started) == 0);
  const pid_t pid = fork();
  REQUIRE(pid != -1);
  if (pid == 0) {
    close(started[0]);
    fcntl(started[1], F_SETFD, FD_CLOEXEC);
    char name[] = "sleep";
    char seconds[] = "30";
    char *const arguments[] = {name, seconds, nullptr};
    execve("/bin/sleep", arguments, environment);
    _exit(1);
  }
  // The pipe closes once the new program has started.
  close(started[1]);
  char byte;
  const bool running = read(started[0], &byte, 1) == 0;
  close(started[0]);

  struct text_object obj{};
  struct text_object sub{};
  extract_variable_text_internal(&sub, std::to_string(pid).c_str());
  obj.sub = &sub;
  char buffer[64] = "";
  print_pid_environ_list(&obj, buffer, sizeof(buffer));
  free_text_objects(&sub);

  kill(pid, SIGKILL);
  waitpid(pid, nullptr, 0);
  REQUIRE(running);
  return buffer;
}
}  // namespace

TEST_CASE("pid_environ_list accepts an empty environment",
          "[security][linux]") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);

  char first[] = "FIRST=1";
  char second[] = "SECOND=2";
  char *const some[] = {first, second, nullptr};
  char *const none[] = {nullptr};
  REQUIRE(list_environment(some) == "FIRST;SECOND");
  REQUIRE(list_environment(none).empty());
}

TEST_CASE("negative network indexes print nothing", "[security][linux]") {
  struct text_object obj{};
  char buffer[64] = "";

  parse_nameserver_arg(&obj, "-1");
  print_nameserver(&obj, buffer, sizeof(buffer));
  REQUIRE(std::string(buffer).empty());

  char index[] = "-1";
  obj.data.s = index;
  print_gateway_iface2(&obj, buffer, sizeof(buffer));
  REQUIRE(std::string(buffer).empty());
}
