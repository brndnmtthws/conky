/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Please see LICENSE.md and LICENSE.BSD for details
 *
 * Copyright (c) 2005-2027 Brenden Matthews, Philip Kovacs, et. al.
 *  (see AUTHORS)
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

#ifndef CONKY_X11_H
#define CONKY_X11_H

#include "config.h"

#ifndef BUILD_X11
#error x11.h included when BUILD_X11 is disabled
#endif

extern "C" {
#include <X11/X.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wvariadic-macros"
#include <X11/Xlib.h>
#pragma GCC diagnostic pop

#ifdef BUILD_XFT
#include <X11/Xft/Xft.h>
#endif
#ifdef BUILD_XDBE
#include <X11/extensions/Xdbe.h>
#endif
#ifdef BUILD_XDAMAGE
#include <X11/extensions/Xdamage.h>
#endif
#ifdef BUILD_XFIXES
#include <X11/extensions/Xfixes.h>
#endif
}

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "../geometry.h"
#include "x11-event.h"

#define ATOM(a) XInternAtom(display, #a, False)

/// @brief Display where conky is placed
extern Display *display;
/// @brief Screen with conky
extern int screen;

constexpr int argb8888_color_depth = 32;

#ifndef BUILD_XFIXES
using XserverRegion = XID;
#endif
#ifndef BUILD_XDAMAGE
using Damage = XID;
#endif
#ifndef BUILD_XFT
using XftDraw = void;
#endif
#ifdef BUILD_XDBE
using back_buffer_t = XdbeBackBuffer;
#else
using back_buffer_t = Pixmap;
#endif

struct conky_x11_window {
  /// XID of x11 root window
  Window root;
  /// XID of Conky window
  Window window;
  /// Whether Conky created this window (never true for the desktop/root).
  bool owned = false;
  /// XID of DE desktop window (or root if none)
  Window desktop;
  Drawable drawable;
  Visual *visual;
  Colormap colourmap;
  GC gc;

  /// Background opacity of the window (0-255).
  ///
  /// This is set directly by lua settings - read them directly from
  /// backend-agnostic code.
  uint8_t opacity;
  /// Window buffer color depth.
  ///
  /// Value `32` means X11 supports ARGB8888 (has a compositor).
  /// Value `24` means only full background transparency is supported (no
  /// compositor). Value `0` means `CopyFromParent`, i.e. default value, which
  /// is always `24`.
  ///
  /// It can be something other than those 3 values (e.g. monochrome displays),
  /// but that's exceedingly rare.
  uint8_t color_depth;

  // Mask containing all events captured by conky
  int64_t event_mask;

  /// XInput2 event base index; 0 if unavailable.
  int xdamage_event_base = 0;
  /// XDamage error base index; 0 if unavailable.
  int xdamage_error_base = 0;

  /// Client-side region accumulating areas needing repaint (from Expose
  /// events).
  Region repaint_region = 0;

  /// XDamage handle for conky's window; `None` if XDamage is unavailable.
  Damage window_damage = 0;
  /// Server-side region accumulating damaged areas reported by XDamage.
  XserverRegion damage_region = 0;
  /// Server-side scratch region holding a single XDamageNotify area before it
  /// is unioned into `damage_region`.
  XserverRegion damage_scratch = 0;

  back_buffer_t back_buffer;
#ifdef BUILD_XDBE
  // Absent for inherited backgrounds; those must be cleared by the server.
  std::optional<unsigned long> solid_background_pixel;
#endif
  XftDraw *xftdraw;

  /// XInput2 extension opcode; 0 if unavailable.
  std::int32_t xi_opcode;

  /// @brief Window geometry in screen coordinate space
  conky::rect<int> geometry;

  /// Single pending move/resize; geometry holds its size until it is resolved.
  std::optional<unsigned long> pending_configure_request;
  bool pending_configure_changes_size = true;
  conky::vec2i pending_configure_position;

  bool cursor_over_window = false;
};

extern struct conky_x11_window window;

void update_x11_resource_db(bool first_run = false);
void update_x11_workarea();
#ifdef HAVE_XRANDR
bool x11_handle_topology_event(XEvent &event);
conky::vec2i x11_keep_on_screen(const conky::rect<int> &geometry);
#endif
bool init_x11();
void destroy_window(void);
void create_gc(void);
void set_transparent_background(conky_x11_window *win);
void get_x11_desktop_info(Display *current_display, Atom atom);
// Update the current name from a bounded, NUL-separated desktop-name list.
void get_x11_desktop_current_name(const std::string &names);
/// @brief Sets reserved area atoms for the conky window to avoid other windows
/// covering it.
///
/// Prints out a warning if user is using one of sessions that are known not to
/// work.
void set_struts();
#ifdef OWN_WINDOW
// Monitor-local rectangle for _GNOME_WM_STRUT_AREA, including the edge gap.
// Returns no area when the panel is not contained by this monitor.
std::optional<std::array<long, 4>> x11_monitor_strut_area(
    const conky::rect<int> &panel, const conky::rect<int> &monitor);
void clear_struts();
#endif
void x11_init_window(lua::state &l);
/// Allocates the double-buffer back buffer (XDBE, or pixmap fallback); call
/// once the X window exists. Returns false when double buffering is
/// unavailable.
bool x11_set_up_double_buffer(lua::state &l);
void deinit_x11();

/// @brief Forwards argument event to the top-most window at event positon that
/// isn't conky.
///
/// Calling this function is time sensitive as it will query window at event
/// position **at invocation time**.
/// @param event event to forward
/// @param cookie optional cookie data
void propagate_x11_event(conky::x11::event &event);

/// @brief Returns a list of window values for the given atom.
/// @param display display with which the atom is associated
/// @param window window to query for the atom value
/// @param atom atom to query for
/// @return a list of window values for the given atom
std::vector<Window> x11_atom_window_list(Display *display, Window window,
                                         Atom atom);

/// @brief Tries getting a list of windows ordered from bottom to top.
///
/// Whether the list is correctly ordered depends on WM/DE providing the
/// `_NET_CLIENT_LIST_STACKING` atom. If only `_NET_CLIENT_LIST` is defined,
/// this function assumes the WM/DE is a tiling one without stacking order.
///
/// If neither of the atoms are provided, this function tries traversing the
/// window graph in order to collect windows. In this case, map state of windows
/// is ignored.
///
/// @param display which display to query for windows
/// @param eager fallback to very slow tree traversal to ensure a list of
/// windows is returned even if window list atoms aren't defined
/// @return a (likely) ordered list of windows
std::vector<Window> query_x11_windows(Display *display, bool eager = false);

/// @brief Finds the last ascendant of a window (trunk) before root.
///
/// If provided `child` is root or has no windows between root and itself, the
/// `child` is returned.
///
/// @param display display of parent
/// @param child window whose parents to query
/// @return the top level ascendant window
Window query_x11_top_parent(Display *display, Window child);

/// @brief Returns the top-most window overlapping provided screen coordinates.
///
/// @param display display of parent
/// @param x screen X position contained by window
/// @param y screen Y position contained by window
/// @param device_id pointer device id to be queried
/// @return a top-most window at provided screen coordinates, or root
Window query_x11_window_at_pos(Display *display, conky::vec2i pos,
                               int device_id);

/// @brief Returns a list of windows overlapping provided screen coordinates.
///
/// Vector returned by this function will never contain root because it's
/// assumed to always cover the entire display.
///
/// @param display display of parent
/// @param x screen X position contained by window
/// @param y screen Y position contained by window
/// @param predicate any additional predicates to apply for XWindowAttributes
/// (besides bounds testing).
/// @return a vector of windows at provided screen coordinates
std::vector<Window> query_x11_windows_at_pos(
    Display *display, conky::vec2i pos,
    std::function<bool(XWindowAttributes &)> predicate =
        [](XWindowAttributes &a) { return true; },
    bool eager = false);

void swap_x11_buffers();

/* Alpha of images drawn through imlib2, for own_window_input_from_alpha.
 * imlib2 renders only RGB onto the window, so the frame's alpha channel does
 * not know about ${image} pixels. cimlib_render() reports the alpha of its
 * buffer here instead; the input shape update merges it with the alpha read
 * back from the frame. Both are no-ops unless the feature is enabled. */
#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
void x11_image_alpha_reset();
void x11_image_alpha_add(int dst_x, int dst_y, int w, int h, int stride,
                         const uint32_t *argb);
#else
inline void x11_image_alpha_reset() {}
inline void x11_image_alpha_add(int, int, int, int, int, const uint32_t *) {}
#endif

#endif /* CONKY_X11_H */
