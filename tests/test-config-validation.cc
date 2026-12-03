/*
 * Conky, a system monitor, based on torsmo
 *
 * Please see LICENSE.md and LICENSE.BSD for details
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "catch2/catch.hpp"

#include <conky.h>
#include <core.h>
#include <logging.h>
#include <lua/lua-config.hh>
#include <lua/setting.hh>
#include <output/display-output.hh>
#include <output/output-setting.hh>

#include <memory>
#include <string>
#include <thread>

namespace {
struct candidate_fixture {
  std::unique_ptr<lua::state> saved_state = std::move(state);
  const std::vector<conky::display_output_base *> saved_outputs =
      conky::active_display_outputs;
  lua::state config;

  candidate_fixture() {
    state = std::make_unique<lua::state>();
    conky::export_symbols(*state);
    conky::export_symbols(config);
  }

  ~candidate_fixture() {
    conky::active_display_outputs = saved_outputs;
    state = std::move(saved_state);
  }

  void load(const char *source) {
    config.loadstring(source);
    config.call(0, 0);
  }
};
}  // namespace

TEST_CASE("config validation logging is scoped to the validator thread",
          "[config]") {
  const auto logger = spdlog::default_logger();
  {
    conky::log::validation_scope validation;
    std::thread worker([] { LOG_ERROR("unrelated worker problem {}", 1); });
    worker.join();

    REQUIRE(spdlog::default_logger() == logger);
    REQUIRE_FALSE(validation.errors());
    REQUIRE(validation.count(spdlog::level::err) == 0);
    REQUIRE(validation.messages().find("unrelated worker problem") ==
            std::string::npos);

    LOG_WARNING("candidate deprecation warning includes [error] as plain text");
    REQUIRE_FALSE(validation.errors());
    LOG_ERROR("candidate problem {}", 42);
    REQUIRE(validation.count(spdlog::level::warn) == 1);
    REQUIRE(validation.count(spdlog::level::err) == 1);
    REQUIRE(validation.errors());
    REQUIRE(validation.messages().find("candidate problem 42") !=
            std::string::npos);
  }
  REQUIRE(spdlog::default_logger() == logger);
}

TEST_CASE("candidate parse errors are explicit and do not swap runtime state",
          "[config]") {
  candidate_fixture candidate;
  const auto logger = spdlog::default_logger();
  const auto outputs_before = conky::active_display_outputs;
  auto *const state_before = state.get();
  conky::log::validation_scope validation;

  SECTION("Lua syntax error") {
    REQUIRE_THROWS_AS(
        candidate.config.loadstring("conky.config = { update_interval = "),
        lua::syntax_error);
  }
  SECTION("invalid typed setting") {
    candidate.load("conky.config = {update_interval = 'not-a-number'}");
    REQUIRE_THROWS_AS(conky::validate_config_settings(candidate.config),
                      conky::error);
  }
  SECTION("unknown setting") {
    candidate.load("conky.config = {typo_in_config = true}");
    REQUIRE_THROWS_AS(conky::validate_config_settings(candidate.config),
                      conky::error);
    REQUIRE(validation.count(spdlog::level::err) > 0);
  }
  SECTION("unknown text object") {
    candidate.load("conky.config = {output_backend = 'console'}");
    REQUIRE_THROWS_AS(validate_config_text(candidate.config,
                                           "before ${no_such_object} after"),
                      conky::bad_command_arguments_error);
    REQUIRE(validation.count(spdlog::level::err) > 0);
  }
  SECTION("invalid color") {
    candidate.load("conky.config = {output_backend = 'console'}");
    validate_config_text(candidate.config, "${color definitely_not_a_color}");
    REQUIRE(validation.errors());
    REQUIRE(validation.count(spdlog::level::err) > 0);
  }
  SECTION("repeated invalid template expansion does not replace state") {
    candidate.load(
        "conky.config = {output_backend = 'console', "
        "template0 = [[before \\0]]}");
    REQUIRE_THROWS_AS(
        validate_config_text(candidate.config, "${template0 supplied}"),
        conky::error);
    REQUIRE_THROWS_AS(
        validate_config_text(candidate.config, "${template0 supplied}"),
        conky::error);
    REQUIRE(state.get() == state_before);
  }
  SECTION("valid template edit applies after rejected templates") {
    candidate.load(
        "conky.config = {output_backend = 'console', "
        "template0 = [[after \\1]]}");
    REQUIRE_NOTHROW(
        validate_config_text(candidate.config, "${template0 supplied}"));
  }

  candidate.load("conky.config = {output_backend = 'console'}");
  (void)conky::parse_output_settings(candidate.config);
  REQUIRE(state.get() == state_before);
  REQUIRE(conky::active_display_outputs == outputs_before);
  REQUIRE(spdlog::default_logger() == logger);
}
