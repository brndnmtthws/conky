/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Please see LICENSE.md and LICENSE.BSD for details
 *
 * Copyright (C) 2018 François Revol et al.
 * Copyright (c) 2004, Hannu Saransaari and Lauri Hakkarainen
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

#include <config.h>

#include <algorithm>
#include <string>
#include <vector>

#include "../conky.h"
#include "../logging.h"
#include "display-output.hh"
#include "output-setting.hh"
#ifdef BUILD_X11
#include "display-x11.hh"
#endif
#ifdef BUILD_HTTP
#include "display-http.hh"
#endif
#ifdef BUILD_NCURSES
#include "display-ncurses.hh"
#endif
#ifdef BUILD_WAYLAND
#include "display-wayland.hh"
#endif

namespace conky {
/*
 * The selected and active display output.
 *
 * This list contains pointers to output objects that are returned by
 * `output_backends`.
 */
std::vector<display_output_base *> active_display_outputs;

/*
 * the list of the only current output, when inside draw_text,
 * else we iterate over each active outputs.
 */
std::vector<conky::display_output_base *> current_display_outputs;

display_outputs_t &registered_outputs() {
  static display_outputs_t map;
  return map;
}

extern std::set<output_t> resolved_outputs;

static bool initialize_output(display_output_base *output) {
  struct reset_current {
    ~reset_current() { current_display_outputs.clear(); }
  } reset;
  current_display_outputs.push_back(output);
  if (!output->initialize()) { return false; }
  LOG_DEBUG("initialized display output '{}'", output->name);
  return true;
}

void initialize_display_outputs(lua::state &state) {
  for (auto [t, out] : registered_outputs()) {
    LOG_DEBUG("found display output '{}'", out->name);
  }

  auto plan = parse_output_settings(state);
  std::set<output_t> initialized_selection;
  auto format_selection = [](const std::set<output_t> &outputs) {
    std::string result;
    for (auto output : outputs) {
      if (!result.empty()) { result += ", "; }
      result += fmt::format("{}", output);
    }
    return result.empty() ? std::string("none") : result;
  };
  LOG_INFO("display startup: {} selection; requested [{}], will try [{}]",
           plan.explicit_selection ? "explicit" : "inferred or legacy",
           format_selection(plan.requested), format_selection(plan.selected));

  for (auto output_type : plan.selected) {
    auto primary_it = registered_outputs().find(output_type);
    if (primary_it == registered_outputs().end()) {
      LOG_WARNING("display backend '{}' was selected but is not registered",
                  output_type);
      continue;
    }
    auto output = primary_it->second;

    if (initialize_output(output)) {
      initialized_selection.insert(output_type);
    } else {
      LOG_WARNING("display backend '{}' failed to initialize", output->name);
    }
  }

  if (initialized_selection.empty()) {
    LOG_WARNING(
        "unable to initialize any outputs, falling back to console output");
    initialized_selection.insert(output_t::CONSOLE);
    registered_outputs()[output_t::CONSOLE]->initialize();
  }

  resolved_outputs = initialized_selection;

  for (output_t out : resolved_outputs) {
    active_display_outputs.push_back(registered_outputs()[out]);
  }
}

namespace {
void cancel_backend_reload(const output_selection_plan &plan) {
#ifdef BUILD_X11
  if (plan.selected.contains(output_t::X11)) { x11_cancel_reload(); }
#endif
#ifdef BUILD_HTTP
  if (plan.selected.contains(output_t::HTTP)) { http_cancel_reload(); }
#endif
#ifdef BUILD_NCURSES
  if (plan.selected.contains(output_t::NCURSES)) { ncurses_cancel_reload(); }
#endif
#ifdef BUILD_WAYLAND
  if (plan.selected.contains(output_t::WAYLAND)) { wayland_cancel_reload(); }
#endif
}
}  // namespace

display_reload::~display_reload() {
  if (prepared_resources) { cancel_backend_reload(plan); }
}

void display_reload::prepare(const output_selection_plan &selected,
                             lua::state &config) {
  plan = selected;
  prepared_resources = true;
#ifdef BUILD_X11
  if (plan.selected.contains(output_t::X11) && !x11_prepare_reload(config)) {
    USER_ERR("cannot prepare X11 display");
  }
#endif
#ifdef BUILD_HTTP
  if (plan.selected.contains(output_t::HTTP) && !http_prepare_reload(config)) {
    USER_ERR("cannot prepare HTTP port");
  }
#endif
#ifdef BUILD_NCURSES
  if (plan.selected.contains(output_t::NCURSES) && !ncurses_prepare_reload()) {
    USER_ERR("cannot prepare terminal output");
  }
#endif
#ifdef BUILD_WAYLAND
  if (plan.selected.contains(output_t::WAYLAND) &&
      !wayland_prepare_reload(config)) {
    USER_ERR("cannot prepare Wayland display");
  }
#endif
}

bool display_reload::retains(const display_output_base *output) const {
#ifdef BUILD_HTTP
  if (output->type == output_t::HTTP &&
      plan.selected.contains(output_t::HTTP) && http_retain_during_reload()) {
    return true;
  }
#endif
  return false;
}

bool display_reload::reuse_x11_drawable() const {
#ifdef BUILD_X11
  return plan.selected.contains(output_t::X11) && x11_reuse_drawable();
#endif
  return false;
}

void display_reload::activate() const {
  resolved_outputs = plan.selected;
  for (auto type : plan.selected) {
    auto *output = registered_outputs().at(type);
    if (!initialize_output(output)) {
      SYSTEM_ERR("prepared '{}' output failed during activation", output->name);
    }
    active_display_outputs.push_back(output);
  }
}
std::optional<display_output_base *> get_registered_output(output_t output) {
  auto located = registered_outputs().find(output);
  if (located == registered_outputs().end()) return std::nullopt;
  return located->second;
}

bool shutdown_display_outputs() {
  bool ret = true;
  for (auto output : active_display_outputs) { ret = output->shutdown(); }
  active_display_outputs.clear();
  return ret;
}

void set_active_output(conky::output_t output);

}  // namespace conky

void set_display_output(conky::display_output_base *output) {
  conky::current_display_outputs.clear();
  if (output != nullptr) {
    // OLD: std::vector always holding a single output
    conky::current_display_outputs.push_back(output);
    // NEW: thread-local single value
    conky::set_active_output(output->type);
  }
}
