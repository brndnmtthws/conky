/*
 * Conky, a system monitor, based on torsmo
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
#ifndef CONKY_WAYLAND_SHELL_POLICY_HH
#define CONKY_WAYLAND_SHELL_POLICY_HH

namespace conky {

enum class wayland_window_role { NORMAL, UTILITY, POSITIONED };
enum class wayland_shell { LAYER, XDG, UNAVAILABLE };

struct wayland_shell_policy {
  wayland_shell shell;
  bool requires_layer_shell;
};

/// Resolve the shell from configured role/hints and compositor globals only.
inline wayland_shell_policy choose_wayland_shell(
    bool own_window, wayland_window_role role, bool requests_layer_stacking,
    bool requests_sticky, bool has_layer_shell, bool has_xdg_shell) {
  const bool ordinary_toplevel = own_window &&
                                 (role == wayland_window_role::NORMAL ||
                                  role == wayland_window_role::UTILITY) &&
                                 !requests_layer_stacking && !requests_sticky;
  const bool requires_layer = !ordinary_toplevel;
  if (has_layer_shell && requires_layer) {
    return {wayland_shell::LAYER, true};
  }
  if (has_xdg_shell) { return {wayland_shell::XDG, requires_layer}; }
  return {wayland_shell::UNAVAILABLE, requires_layer};
}

}  // namespace conky

#endif
