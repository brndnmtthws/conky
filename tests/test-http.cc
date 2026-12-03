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

#ifdef BUILD_HTTP
#include <string>
#include <utility>
#include <vector>

#include <conky.h>
#include <lua/llua.h>
#include <lua/lua-config.hh>
#include <output/display-http.hh>

// lua_L (llua.cc) is the VM llua_do_call() uses, distinct from `state`.
extern lua_State *lua_L;

namespace {
// Sets conky.config.lua_http_response_hook in `state`, which is what
// simple_config_setting::get() reads from.
void set_hook_setting(const std::string &value) {
  state->loadstring(
      ("conky.config.lua_http_response_hook = '" + value + "'").c_str());
  state->call(0, 0);
}
}  // namespace

TEST_CASE("llua_http_response_hook", "[http][lua]") {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);
  llua_init();

  SECTION("returns nullopt when hook is not configured") {
    set_hook_setting("");

    auto result = llua_http_response_hook();

    REQUIRE_FALSE(result.has_value());
  }

  SECTION("fills body/status/headers from a full table") {
    set_hook_setting("test_full");
    REQUIRE(luaL_dostring(lua_L,
                          "function conky_test_full()\n"
                          "  return {\n"
                          "    body = 'hello',\n"
                          "    status = 201,\n"
                          "    headers = { ['X-Test'] = 'yes' }\n"
                          "  }\n"
                          "end") == 0);

    auto result = llua_http_response_hook();

    REQUIRE(result.has_value());
    REQUIRE(result->body == "hello");
    REQUIRE(result->status == 201);
    REQUIRE(result->headers.size() == 1);
    REQUIRE(result->headers[0].first == "X-Test");
    REQUIRE(result->headers[0].second == "yes");
  }

  SECTION("defaults status and headers when only body is returned") {
    set_hook_setting("test_body_only");
    REQUIRE(luaL_dostring(lua_L,
                          "function conky_test_body_only()\n"
                          "  return { body = 'just the body' }\n"
                          "end") == 0);

    auto result = llua_http_response_hook();

    REQUIRE(result.has_value());
    REQUIRE(result->body == "just the body");
    REQUIRE(result->status == 200);
    REQUIRE(result->headers.empty());
  }

  SECTION("returns nullopt when hook returns a non-table value") {
    set_hook_setting("test_not_table");
    REQUIRE(luaL_dostring(lua_L,
                          "function conky_test_not_table()\n"
                          "  return 'not a table'\n"
                          "end") == 0);

    auto result = llua_http_response_hook();

    REQUIRE_FALSE(result.has_value());
  }

  SECTION("warns and continues when body field is missing") {
    set_hook_setting("test_no_body");
    REQUIRE(luaL_dostring(lua_L,
                          "function conky_test_no_body()\n"
                          "  return { status = 204 }\n"
                          "end") == 0);

    auto result = llua_http_response_hook();

    REQUIRE(result.has_value());
    REQUIRE(result->body.empty());
    REQUIRE(result->status == 204);
    REQUIRE(result->headers.empty());
  }

  SECTION("falls back to 200 for non-finite status") {
    set_hook_setting("test_nan_status");
    REQUIRE(luaL_dostring(lua_L,
                          "function conky_test_nan_status()\n"
                          "  return { body = 'ok', status = 0/0 }\n"
                          "end") == 0);

    auto result = llua_http_response_hook();

    REQUIRE(result.has_value());
    REQUIRE(result->body == "ok");
    REQUIRE(result->status == 200);
  }

  SECTION("falls back to 200 for out-of-range status") {
    set_hook_setting("test_range_status");
    REQUIRE(luaL_dostring(lua_L,
                          "function conky_test_range_status()\n"
                          "  return { body = 'ok', status = 999 }\n"
                          "end") == 0);

    auto result = llua_http_response_hook();

    REQUIRE(result.has_value());
    REQUIRE(result->body == "ok");
    REQUIRE(result->status == 200);
  }

  SECTION("ignores non-string entries in the headers table") {
    set_hook_setting("test_mixed_headers");
    REQUIRE(luaL_dostring(lua_L,
                          "function conky_test_mixed_headers()\n"
                          "  return {\n"
                          "    body = 'ok',\n"
                          "    headers = { ['Good'] = 'yes', [42] = 'skip me' "
                          "}\n"
                          "  }\n"
                          "end") == 0);

    auto result = llua_http_response_hook();

    REQUIRE(result.has_value());
    REQUIRE(result->headers.size() == 1);
    REQUIRE(result->headers[0].first == "Good");
  }
}
#endif
