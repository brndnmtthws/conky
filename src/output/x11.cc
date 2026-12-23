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

#include "config.h"

#include "../lua/x11-settings.h"
#include "output-setting.hh"
#include "x11-event.h"
#include "x11.h"

#include <X11/X.h>
#include <X11/Xlibint.h>
#include <X11/extensions/XI2.h>
#include <functional>
#undef min
#undef max
#include <sys/types.h>

#include "../common.h"
#include "../conky.h"
#include "../geometry.h"
#include "../logging.h"
#include "gui.h"

#include "../mouse-events.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <string>
#include <vector>

// #ifndef OWN_WINDOW
// #include <iostream>
// #endif

extern "C" {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wvariadic-macros"
#pragma GCC diagnostic ignored "-Wregister"
#include <X11/XKBlib.h>
#pragma GCC diagnostic pop
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xmd.h>
#include <X11/Xutil.h>

#ifdef BUILD_IMLIB2
#include "../conky-imlib2.h"
#endif /* BUILD_IMLIB2 */
#ifdef BUILD_XFT
#include <X11/Xft/Xft.h>
#endif
#ifdef BUILD_XINERAMA
#include <X11/extensions/Xinerama.h>
#endif
#ifdef HAVE_XRANDR
#include <X11/extensions/Xrandr.h>
#endif
#ifdef BUILD_XSHAPE
#include <X11/extensions/shape.h>
#endif /* BUILD_XSHAPE */
#ifdef BUILD_XFIXES
#include <X11/extensions/Xfixes.h>
#endif /* BUILD_XFIXES */
#include <X11/extensions/XInput.h>
#include <X11/extensions/XInput2.h>
#ifdef HAVE_XCB_ERRORS
#include <xcb/xcb.h>
#include <xcb/xcb_errors.h>
#endif
#include <X11/Xresource.h>
}

Display *display = nullptr;
int screen;

#ifdef HAVE_XRANDR
static int randr_event_base = -1;
static int randr_minor_version;
static Atom preferred_monitor = None;
static std::vector<conky::absolute_rect<int>> active_monitors;

static void init_xrandr() {
  preferred_monitor = None;
  active_monitors.clear();
  randr_event_base = -1;
  randr_minor_version = 0;
  int event_base, error_base, major, minor;
  if (!XRRQueryExtension(display, &event_base, &error_base) ||
      !XRRQueryVersion(display, &major, &minor) || major < 1) {
    return;
  }
  randr_event_base = event_base;
  randr_minor_version = major == 1 ? minor : 5;
  int mask = RRScreenChangeNotifyMask;
  if (randr_minor_version >= 2) {
    mask |= RRCrtcChangeNotifyMask | RROutputChangeNotifyMask;
  }
  if (randr_minor_version >= 4) { mask |= RRResourceChangeNotifyMask; }
  XRRSelectInput(display, RootWindow(display, screen), mask);
}

bool x11_handle_topology_event(XEvent &event) {
  if (randr_event_base < 0) { return false; }
  if (event.type == randr_event_base + RRScreenChangeNotify) {
    XRRUpdateConfiguration(&event);
    return true;
  }
  if (event.type != randr_event_base + RRNotify) { return false; }
  const auto &notify = reinterpret_cast<const XRRNotifyEvent &>(event);
  return notify.subtype == RRNotify_CrtcChange ||
         notify.subtype == RRNotify_OutputChange ||
         notify.subtype == RRNotify_ResourceChange;
}

conky::vec2i x11_keep_on_screen(const conky::rect<int> &geometry) {
  if (active_monitors.empty()) { return geometry.pos(); }
  for (const auto &monitor : active_monitors) {
    if (geometry.x() < monitor.end_x() && geometry.end_x() > monitor.x() &&
        geometry.y() < monitor.end_y() && geometry.end_y() > monitor.y()) {
      return geometry.pos();
    }
  }
  // A gap can offset an aligned window onto a head that no longer exists.
  const int right = std::max(workarea.x(), workarea.end_x() - geometry.width());
  const int bottom =
      std::max(workarea.y(), workarea.end_y() - geometry.height());
  return {std::clamp(geometry.x(), workarea.x(), right),
          std::clamp(geometry.y(), workarea.y(), bottom)};
}
#endif

#ifdef HAVE_XCB_ERRORS
xcb_connection_t *xcb_connection;
xcb_errors_context_t *xcb_errors_ctx;
#endif

/* Window stuff */
struct conky_x11_window window;

/* Config settings (declared in x11-settings.h / gui.h) */
conky::simple_config_setting<int> head_index("xinerama_head", 0, true);
#ifdef BUILD_XFT
conky::simple_config_setting<bool> use_xft("use_xft", false, false);
#endif
conky::simple_config_setting<bool> forced_redraw("forced_redraw", false, false);
conky::simple_config_setting<bool> use_double_buffer("double_buffer", false,
                                                     false);
#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
/* Click-through on transparent pixels: the window's input region is rebuilt
 * from the alpha channel of every rendered frame. */
conky::simple_config_setting<bool> own_window_input_from_alpha(
    "own_window_input_from_alpha", false, false);
#endif /* BUILD_XSHAPE */

#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
// SHAPE 1.0 has no ShapeInput. Cache per connection, not per frame/window.
static int input_shape_supported = -1;
extern int fixed_size, fixed_pos;

static bool has_input_shape() {
  if (input_shape_supported < 0) {
    int event_base, error_base, major = 0, minor = 0;
    input_shape_supported =
        XShapeQueryExtension(display, &event_base, &error_base) &&
        XShapeQueryVersion(display, &major, &minor) &&
        (major > 1 || (major == 1 && minor >= 1));
  }
  return input_shape_supported != 0;
}
#endif

/* local prototypes */
static Window find_desktop_window(Window *p_root, Window *p_desktop);
static Window find_desktop_window_impl(Window win, int w, int h);

/* WARNING, this type not in Xlib spec */
static int x11_error_handler(Display *d, XErrorEvent *err) {
  char *error_name = nullptr;
  bool name_allocated = false;

  char *code_description = nullptr;
  bool code_allocated = false;

#ifdef HAVE_XCB_ERRORS
  if (xcb_errors_ctx != nullptr) {
    const char *extension;
    const char *base_name = xcb_errors_get_name_for_error(
        xcb_errors_ctx, err->error_code, &extension);
    if (extension != nullptr) {
      const std::size_t size = strlen(base_name) + strlen(extension) + 4;
      error_name = new char[size];
      snprintf(error_name, size, "%s (%s)", base_name, extension);
      name_allocated = true;
    } else {
      error_name = const_cast<char *>(base_name);
    }

    const char *major =
        xcb_errors_get_name_for_major_code(xcb_errors_ctx, err->request_code);
    const char *minor = xcb_errors_get_name_for_minor_code(
        xcb_errors_ctx, err->request_code, err->minor_code);
    if (minor != nullptr) {
      const std::size_t size = strlen(major) + strlen(minor) + 4;
      code_description = new char[size];
      snprintf(code_description, size, "%s - %s", major, minor);
      code_allocated = true;
    } else {
      code_description = const_cast<char *>(major);
    }
  }
#endif

  if (error_name == nullptr) {
    if (err->error_code > 0 && err->error_code < 17) {
      static std::array<std::string, 17> NAMES = {
          "request", "value",         "window",    "pixmap",    "atom",
          "cursor",  "font",          "match",     "drawable",  "access",
          "alloc",   "colormap",      "G context", "ID choice", "name",
          "length",  "implementation"};
      error_name = const_cast<char *>(NAMES[err->error_code].c_str());
    } else {
      static char code_name_buffer[5];
      error_name = reinterpret_cast<char *>(&code_name_buffer);
      snprintf(error_name, 4, "%d", err->error_code);
    }
  }
  if (code_description == nullptr) {
    const std::size_t size = 37;
    code_description = new char[size];
    snprintf(code_description, size, "error code: [major: %i, minor: %i]",
             err->request_code, err->minor_code);
    code_allocated = true;
  }

  LOG_DEBUG("X {} error: display {:#x}, XID {}, serial {} -- {}", error_name,
            reinterpret_cast<uint64_t>(err->display),
            static_cast<int64_t>(err->resourceid), err->serial,
            code_description);

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wfree-nonheap-object"
  // *_allocated takes care of avoiding freeing unallocated objects
  if (name_allocated) delete[] error_name;
  if (code_allocated) delete[] code_description;
#pragma GCC diagnostic pop

  return 0;
}

__attribute__((noreturn)) static int x11_ioerror_handler(Display *d) {
  SYSTEM_ERR("X IO Error: Display {:#x}", reinterpret_cast<uint64_t>(d));
}

/// @brief Function to get virtual root windows of screen.
///
/// Some WMs (swm, tvtwm, amiwm, enlightenment, etc.) use virtual roots to
/// manage workspaces. These are direct descendants of root and WMs reparent all
/// children to them.
///
/// @param screen screen to get the (current) virtual root of
/// @return the virtual root window of the screen
static Window VRootWindowOfScreen(Screen *screen) {
  Window root = RootWindowOfScreen(screen);
  Display *dpy = DisplayOfScreen(screen);

  /* go look for a virtual root */
  Atom _NET_VIRTUAL_ROOTS = XInternAtom(display, "_NET_VIRTUAL_ROOTS", True);
  if (_NET_VIRTUAL_ROOTS == 0) return root;

  auto vroots = x11_atom_window_list(dpy, root, _NET_VIRTUAL_ROOTS);

  if (vroots.empty()) return root;

  Atom _NET_CURRENT_DESKTOP =
      XInternAtom(display, "_NET_CURRENT_DESKTOP", True);
  if (_NET_CURRENT_DESKTOP == 0) return root;

  Atom actual_type;
  int actual_format;
  unsigned long nitems, bytesafter;
  int *cardinal;

  XGetWindowProperty(dpy, root, _NET_CURRENT_DESKTOP, 0, 1, False, XA_CARDINAL,
                     &actual_type, &actual_format, &nitems, &bytesafter,
                     (unsigned char **)&cardinal);

  if (vroots.size() > *cardinal) { root = vroots[*cardinal]; }
  XFree(cardinal);

  return root;
}
inline Window VRootWindow(Display *display, int screen) {
  return VRootWindowOfScreen(ScreenOfDisplay(display, screen));
}
inline Window DefaultVRootWindow(Display *display) {
  return VRootWindowOfScreen(DefaultScreenOfDisplay(display));
}

/* X11 initializer */
bool init_x11() {
  auto _scope = LOG_SCOPE("init_x11");
  if (display == nullptr) {
    const std::string &dispstr = display_name.get(*state);
    // passing nullptr to XOpenDisplay should open the default display
    const char *disp = static_cast<unsigned int>(!dispstr.empty()) != 0u
                           ? dispstr.c_str()
                           : nullptr;
    if ((display = XOpenDisplay(disp)) == nullptr) {
      LOG_ERROR("can't open display: {}", XDisplayName(disp));
      return false;
    }
  }

  info.x11.monitor.number = 1;
  info.x11.monitor.current = 0;
  info.x11.desktop.current = 1;
  info.x11.desktop.number = 1;
  info.x11.desktop.all_names.clear();
  info.x11.desktop.name.clear();

  screen = DefaultScreen(display);

  XSetErrorHandler(&x11_error_handler);
  XSetIOErrorHandler(&x11_ioerror_handler);

#ifdef HAVE_XRANDR
  init_xrandr();
#endif

  update_x11_resource_db(true);
  update_x11_workarea();

  get_x11_desktop_info(display, 0);

#ifdef HAVE_XCB_ERRORS
  auto connection = xcb_connect(NULL, NULL);
  if (!xcb_connection_has_error(connection)) {
    if (xcb_errors_context_new(connection, &xcb_errors_ctx) != 0) {
      xcb_errors_ctx = nullptr;
    }
  }
#endif /* HAVE_XCB_ERRORS */
  return true;
}

void deinit_x11() {
  if (display && !g_is_reloading) {
    auto _scope = LOG_SCOPE("deinit_x11");
#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
    input_shape_supported = -1;
#endif
    XCloseDisplay(display);
    display = nullptr;
  }
}

static bool double_buffer_on_xwayland = false;

static bool is_xwayland(Display *dpy) {
  int opcode, event, error;
  if (XQueryExtension(dpy, "XWAYLAND", &opcode, &event, &error)) {
    return true;
  }

  // Older Xwayland releases use the ordinary X.Org vendor string and lack
  // the extension. Match their virtual input devices, as xinput does.
  int count = 0;
  XDeviceInfo *devices = XListInputDevices(dpy, &count);
  if (devices == nullptr) { return false; }
  const bool found =
      std::any_of(devices, devices + count, [](const XDeviceInfo &device) {
        return device.name && std::strncmp(device.name, "xwayland-", 9) == 0;
      });
  XFreeDeviceList(devices);
  return found;
}

bool x11_set_up_double_buffer(lua::state &l) {
  // double_buffer makes no sense when not drawing to a window
  if (!display || !window.window) { return false; }
  double_buffer_on_xwayland = is_xwayland(display);

  if (window.back_buffer != None) {
#ifdef BUILD_XDBE
    XdbeDeallocateBackBufferName(display, window.back_buffer);
#else
    XFreePixmap(display, window.back_buffer);
#endif
    window.back_buffer = None;
  }

#ifdef BUILD_XDBE
  int major, minor;
  if (XdbeQueryExtension(display, &major, &minor) == 0) {
    LOG_ERROR("no compatible double buffer extension found");
    return false;
  }

  window.back_buffer =
      XdbeAllocateBackBufferName(display, window.window, XdbeBackground);
  if (window.back_buffer != None) {
    window.drawable = window.back_buffer;
  } else {
    LOG_ERROR("failed to allocate xdbe back buffer");
    return false;
  }

  XFlush(display);
  return true;
#else
  unsigned int depth = window.color_depth != 0 ? window.color_depth
                                               : DefaultDepth(display, screen);
  window.back_buffer =
      XCreatePixmap(display, window.window, window.geometry.width() + 1,
                    window.geometry.height() + 1, depth);
  if (window.back_buffer != None) {
    window.drawable = window.back_buffer;
  } else {
    LOG_ERROR("failed to allocate pixmap back buffer");
    return false;
  }

  XFlush(display);
  return true;
#endif
}

// Source: dunst
// https://github.com/bebehei/dunst/blob/1bc3237a359f37905426012c0cca90d71c4b3b18/src/x11/x.c#L463
void update_x11_resource_db(bool first_run) {
  XrmDatabase db;
  XTextProperty prop;
  Window root;

  XFlush(display);

  root = RootWindow(display, screen);

  XLockDisplay(display);
  if (XGetTextProperty(display, root, &prop, XA_RESOURCE_MANAGER)) {
    if (!first_run) {
      db = XrmGetDatabase(display);
      XrmDestroyDatabase(db);
    }

    // https://github.com/dunst-project/dunst/blob/master/src/x11/x.c#L499
    display->db = NULL;  // should be new or deleted
    db = XrmGetStringDatabase((const char *)prop.value);
    XrmSetDatabase(display, db);
  }
  XUnlockDisplay(display);

  XFlush(display);
  XSync(display, false);
}

void update_x11_workarea() {
  /* default work area is display */
  workarea = conky::absolute_rect<int>(
      conky::vec2i::Zero(), conky::vec2i(DisplayWidth(display, screen),
                                         DisplayHeight(display, screen)));

#ifdef HAVE_XRANDR
  if (randr_event_base >= 0 && randr_minor_version >= 5) {
    int count = 0;
    auto *monitors =
        XRRGetMonitors(display, RootWindow(display, screen), True, &count);
    active_monitors.clear();
    if (monitors != nullptr && count > 0) {
      int index = head_index.get(*state);
      if (preferred_monitor == None && index >= 0 && index < count) {
        preferred_monitor = monitors[index].name;
      }
      size_t selected = 0;
      for (int i = 0; i < count; ++i) {
        const auto &monitor = monitors[i];
        if (monitor.name == preferred_monitor) { selected = i; }
        active_monitors.emplace_back(conky::vec2i(monitor.x, monitor.y),
                                     conky::vec2i(monitor.x + monitor.width,
                                                  monitor.y + monitor.height));
      }
      workarea = active_monitors[selected];
    }
    if (monitors != nullptr) { XRRFreeMonitors(monitors); }
    if (!active_monitors.empty()) { return; }
  }
#endif

#ifdef BUILD_XINERAMA
  /* if xinerama is being used, adjust workarea to the head's area */
  int useless1, useless2;
  if (XineramaQueryExtension(display, &useless1, &useless2) == 0) {
    return; /* doesn't even have xinerama */
  }

  if (XineramaIsActive(display) == 0) {
    return; /* has xinerama but isn't using it */
  }

  int heads = 0;
  XineramaScreenInfo *si = XineramaQueryScreens(display, &heads);
  if (si == nullptr) {
    LOG_WARNING(
        "XineramaQueryScreens returned nullptr, ignoring head settings");
    return; /* queryscreens failed? */
  }

  int i = head_index.get(*state);
  if (i < 0 || i >= heads) {
#ifdef HAVE_XRANDR
    if (randr_event_base >= 0) {
      i = 0;
    } else
#endif
    {
      LOG_WARNING("invalid head index {}, valid range 0-{}", i, heads - 1);
      XFree(si);
      return;
    }
  }
  if (heads > 0) {
    const auto &head = si[i];
    workarea.set_pos(head.x_org, head.y_org);
    workarea.set_size(head.width, head.height);
  }
  XFree(si);

  LOG_DEBUG("fixed xinerama area to {}", workarea);
#endif
}

/* Find root window and desktop window.
 * Return desktop window on success,
 * and set root and desktop byref return values.
 * Return 0 on failure. */
static Window find_desktop_window(Window root) {
  Window desktop = root;

  /* get subwindows from root */
  int display_width = DisplayWidth(display, screen);
  int display_height = DisplayHeight(display, screen);
  desktop = find_desktop_window_impl(root, display_width, display_height);
  desktop =
      find_desktop_window_impl(desktop, workarea.width(), workarea.height());

  if (desktop != root) {
    LOG_DEBUG("desktop window {:#x} is subwindow of root window {:#x}", desktop,
              root);
  } else {
    LOG_DEBUG("desktop window {:#x} is root window", desktop);
  }
  return desktop;
}

#ifdef OWN_WINDOW
/* if no argb visual is configured sets background to ParentRelative for the
   Window and all parents, else real transparency is used */
void set_transparent_background(conky_x11_window *window) {
  Window win = window->window;

  if (window->opacity < 0xff && window->color_depth == argb8888_color_depth) {
    // real transparency
    Colour colour = get_background_colour_preference(*state);
    unsigned long xcolor =
        colour.to_x11_color(display, screen, window->opacity < 0xff, true);
    LOG_DEBUG(
        "ARGB background: colour=({},{},{},{}) xcolor=0x{:08x} "
        "opacity={}",
        colour.red, colour.green, colour.blue, colour.alpha, xcolor,
        window->opacity);
#ifdef BUILD_XDBE
    window->solid_background_pixel = xcolor;
#endif
    XSetWindowBackground(display, window->window, xcolor);
    return;
  }

  // pseudo transparency
  if (window->opacity == 0) {
#ifdef BUILD_XDBE
    window->solid_background_pixel.reset();
#endif
    Window parent = win;
    unsigned int i;

    for (i = 0; i < 50 && parent != RootWindow(display, screen); i++) {
      Window r, *children;
      unsigned int n;

      XSetWindowBackgroundPixmap(display, parent, ParentRelative);

      XQueryTree(display, parent, &r, &parent, &children, &n);
      XFree(children);
    }
    return;
  }

  // opaque window, or alpha was requested but no ARGB visual is available
  // (e.g. no compositor): use the requested background colour as a solid
  // fill, ignoring the alpha channel.
  Colour colour = get_background_colour_preference(*state);
  unsigned long xcolor = colour.to_x11_color(display, screen, false, false);
#ifdef BUILD_XDBE
  window->solid_background_pixel = xcolor;
#endif
  XSetWindowBackground(display, window->window, xcolor);
}
#endif /* OWN_WINDOW */

static bool has_compositor() {
  // Check for a running compositor via the ICCCM _NET_WM_CM_Sn selection.
  // A compositor owns this selection on the screen it manages.
  char atom_name[32];
  snprintf(atom_name, sizeof(atom_name), "_NET_WM_CM_S%d", screen);
  Atom cm_atom = XInternAtom(display, atom_name, False);
  Window owner = XGetSelectionOwner(display, cm_atom);
  bool found = owner != None;
  LOG_DEBUG("compositor {}", found ? "detected" : "not detected");
  return found;
}

static bool try_set_argb_visual(conky_x11_window *window) {
  // ARGB visuals are useless without a compositor to blend the alpha.
  if (!has_compositor()) {
    LOG_DEBUG("skipping ARGB visual: no compositor");
    return false;
  }

  /* code from gtk project, gdk_screen_get_rgba_visual */
  XVisualInfo visual_template;
  XVisualInfo *visual_list;
  int nxvisuals = 0, i;

  visual_template.screen = screen;
  visual_list =
      XGetVisualInfo(display, VisualScreenMask, &visual_template, &nxvisuals);
  for (i = 0; i < nxvisuals; i++) {
    if (visual_list[i].depth == argb8888_color_depth &&
        (visual_list[i].red_mask == 0xff0000 &&
         visual_list[i].green_mask == 0x00ff00 &&
         visual_list[i].blue_mask == 0x0000ff)) {
      window->visual = visual_list[i].visual;
      window->color_depth = argb8888_color_depth;
      window->colourmap = XCreateColormap(display, DefaultRootWindow(display),
                                          window->visual, AllocNone);
      LOG_DEBUG("using ARGB visual (depth=32, id=0x{:x})",
                visual_list[i].visualid);
      XFree(visual_list);
      return true;
    }
  }
  // no argb visual available
  LOG_DEBUG("no ARGB visual found ({} visuals checked)", nxvisuals);

  XFree(visual_list);
  return false;
}

#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
/* State of own_window_input_from_alpha. The shaped window is remembered by its
 * XID so the cache can never be applied to a different (e.g. re-created)
 * window, and so the default input region can be restored if the feature is
 * switched off while the window is kept (config reload). */
static Window alpha_shaped_window = None;

/* Granularity of the input region, in pixels. */
static constexpr int ALPHA_CELL = 4;

/* Pixels covered by non-transparent imlib2 image pixels in the current frame
 * (see x11_image_alpha_add), one byte per window pixel. */
static std::vector<unsigned char> image_alpha_pixels;
static int image_alpha_w = 0;
static int image_alpha_h = 0;

void x11_image_alpha_reset() {
  image_alpha_pixels.clear();
  image_alpha_w = 0;
  image_alpha_h = 0;
}

/* argb points at the top-left pixel of a w x h region (rows are stride pixels
 * apart) that was rendered with its top-left corner at (dst_x, dst_y) of the
 * window. Alpha is the top byte, as in imlib2's DATA32. */
void x11_image_alpha_add(int dst_x, int dst_y, int w, int h, int stride,
                         const uint32_t *argb) {
  if (argb == nullptr || w <= 0 || h <= 0 ||
      !own_window_input_from_alpha.get(*state)) {
    return;
  }
  const int ww = window.geometry.width();
  const int wh = window.geometry.height();
  if (ww <= 0 || wh <= 0) return;
  if (ww != image_alpha_w || wh != image_alpha_h) {
    image_alpha_pixels.assign(static_cast<size_t>(ww) * wh, 0);
    image_alpha_w = ww;
    image_alpha_h = wh;
  }
  for (int y = 0; y < h; ++y) {
    const int wy = dst_y + y;
    if (wy < 0 || wy >= wh) continue;
    const uint32_t *row = argb + static_cast<size_t>(y) * stride;
    unsigned char *out =
        image_alpha_pixels.data() + static_cast<size_t>(wy) * ww;
    for (int x = 0; x < w; ++x) {
      const int wx = dst_x + x;
      if (wx < 0 || wx >= ww) continue;
      if ((row[x] >> 24) != 0) out[wx] = 1;
    }
  }
}
static std::vector<unsigned char> alpha_last_mask;
static int alpha_last_w = -1;
static int alpha_last_h = -1;

static void reset_alpha_input_state() {
  alpha_shaped_window = None;
  alpha_last_mask.clear();
  alpha_last_w = -1;
  alpha_last_h = -1;
}

// Keep creation and reload fallback identical, including override windows,
// whose hints are ignored. Never send ShapeInput requests to older servers.
static void set_default_input_shape(lua::state &l) {
  if (!has_input_shape()) return;
  const auto type = own_window_type.get(l);
  bool click_through =
      type != window_type::OVERRIDE &&
      TEST_HINT(own_window_hints.get(l), window_hints::UNDECORATED);
#ifdef BUILD_XFIXES
  click_through = click_through || type == window_type::UTILITY;
#endif
  if (click_through) {
    XShapeCombineRectangles(display, window.window, ShapeInput, 0, 0, nullptr,
                            0, ShapeSet, Unsorted);
  } else {
    XShapeCombineMask(display, window.window, ShapeInput, 0, 0, None, ShapeSet);
  }
}

/* Undo the shape installed by update_input_shape_from_alpha(). Creation
 * already installs this fallback, even before the first successful frame. */
static void restore_default_input_shape() {
  if (alpha_shaped_window != None && alpha_shaped_window == window.window &&
      window.owned) {
    set_default_input_shape(*state);
  }
  reset_alpha_input_state();
}
#endif /* BUILD_XSHAPE */

void destroy_window() {
#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
  reset_alpha_input_state();
#endif /* BUILD_XSHAPE */
#ifdef BUILD_XFT
  if (window.xftdraw != nullptr) { XftDrawDestroy(window.xftdraw); }
#endif /* BUILD_XFT */
  if (window.gc != nullptr) { XFreeGC(display, window.gc); }
  if (window.back_buffer != None) {
#ifdef BUILD_XDBE
    XdbeDeallocateBackBufferName(display, window.back_buffer);
#else
    XFreePixmap(display, window.back_buffer);
#endif
  }
  if (window.owned) {
    XDestroyWindow(display, window.window);
    if (window.colourmap != DefaultColormap(display, screen)) {
      XFreeColormap(display, window.colourmap);
    }
  }
  window = conky_x11_window{};
}

void x11_init_window(lua::state &l) {
  auto _scope = LOG_SCOPE("x11_init_window");

#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
  // A retained opaque visual cannot acquire an alpha channel. Recreate only
  // when ARGB is actually available, avoiding churn on unsupported servers.
  if (window.owned && own_window.get(l) && own_window_input_from_alpha.get(l) &&
      get_background_alpha_preference(l) < 0xff &&
      window.color_depth != argb8888_color_depth) {
    conky_x11_window candidate{};
    if (try_set_argb_visual(&candidate)) {
      XFreeColormap(display, candidate.colourmap);
      destroy_window();
      fixed_size = fixed_pos = 0;
    }
  }
#endif

  window.root = VRootWindow(display, screen);
  if (window.root == None) {
    LOG_DEBUG("no desktop window found");
    return;
  }
  window.desktop = find_desktop_window(window.root);

  /* Defaults — overridden below for own_window reuse (real window attrs)
   * and for own_window create (ARGB visual if available). */
  window.visual = DefaultVisual(display, screen);
  window.opacity = 0xff;
  window.colourmap = DefaultColormap(display, screen);

#ifdef OWN_WINDOW
  if (own_window.get(l)) {
    if (window.owned) {
      /* Reload path: window already alive — query its real attributes
       * instead of destroying and recreating. */
      XWindowAttributes attr;
      if (XGetWindowAttributes(display, window.window, &attr) != 0) {
        window.visual = attr.visual;
        window.color_depth = attr.depth;
        window.colourmap = attr.colormap;
        // Keep the outstanding target through reload until its notification
        // arrives; the WM may not have applied the resize yet.
        if (!window.pending_configure_request) {
          window.geometry.set_size(attr.width, attr.height);
        }
        LOG_INFO("reusing existing window {:#x} {}x{} (reload)", window.window,
                 attr.width, attr.height);
      } else {
        LOG_WARNING("XGetWindowAttributes failed for {:#x}", window.window);
        window.visual = DefaultVisual(display, screen);
        window.colourmap = DefaultColormap(display, screen);
      }
      uint8_t background_alpha = get_background_alpha_preference(l);
      if (background_alpha < 0xff) {
        if (window.visual != DefaultVisual(display, screen)) {
          window.opacity = background_alpha;
        } else if (background_alpha == 0) {
          window.opacity = 0;
        } else {
          window.opacity = 0xff;
        }
      } else {
        window.opacity = 0xff;
      }
    } else {
      // Keep the existing pixels anchored while a resize is in flight.
      // The redraw fills newly exposed space once the new frame is ready.
      int flags = CWOverrideRedirect | CWBackingStore | CWBitGravity;
      window.color_depth = CopyFromParent;

      uint8_t background_alpha = get_background_alpha_preference(l);
      bool wants_alpha = background_alpha < 0xff;
      LOG_DEBUG("background alpha={:#x} wants_alpha={}", background_alpha,
                wants_alpha);

      if (wants_alpha && try_set_argb_visual(&window)) {
        window.opacity = background_alpha;
      } else if (wants_alpha) {
        if (background_alpha != 0) {
          LOG_WARNING(
              "ARGB visual not available (no compositor?), window will be "
              "opaque");
        } else {
          window.opacity = 0;
          LOG_WARNING(
              "ARGB visual not available (no compositor?), using "
              "pseudo-transparency fallback");
        }
      }

      int b = border_inner_margin.get(l) + border_width.get(l) +
              border_outer_margin.get(l);

      /* Sanity check to avoid making an invalid 0x0 window */
      if (b == 0) { b = 1; }

      XClassHint classHint;

      // class_name must be a named local variable, so that c_str() remains
      // valid until we call XmbSetWMProperties() or XSetClassHint. We use
      // const_cast because, for whatever reason, res_name is not declared as
      // const char *. XmbSetWMProperties hopefully doesn't modify the value
      // (hell, even their own example app assigns a literal string constant to
      // the field)
      const std::string &class_name = own_window_class.get(l);

      classHint.res_name = const_cast<char *>(class_name.c_str());
      classHint.res_class = classHint.res_name;

      if (own_window_type.get(l) == window_type::OVERRIDE) {
        /* An override_redirect True window.
         * No WM hints or button processing needed. */
        XSetWindowAttributes attrs = {
            .background_pixmap = ParentRelative,
            .bit_gravity = NorthWestGravity,
            .backing_store = Always,
            .event_mask = StructureNotifyMask | ExposureMask,
            .override_redirect = True,
        };
        flags |= CWBackPixel;
        if (window.opacity < 0xff) {
          attrs.colormap = window.colourmap;
          flags &= ~CWBackPixel;
          flags |= CWBorderPixel | CWColormap;
        }

        /* Parent is desktop window (which might be a child of root) */
        window.window =
            XCreateWindow(display, window.desktop, window.geometry.x(),
                          window.geometry.y(), b, b, 0, window.color_depth,
                          InputOutput, window.visual, flags, &attrs);

        XLowerWindow(display, window.window);
        XSetClassHint(display, window.window, &classHint);

        LOG_INFO("window type - override");
      } else { /* own_window_type.get(l) != TYPE_OVERRIDE */

        /* A window managed by the window manager.
         * Process hints and buttons. */
        XSetWindowAttributes attrs = {
            .background_pixmap = ParentRelative,
            .bit_gravity = NorthWestGravity,
            .backing_store = Always,
            .event_mask = StructureNotifyMask | ExposureMask | ButtonPressMask |
                          ButtonReleaseMask,
            .override_redirect =
                own_window_type.get(l) == window_type::UTILITY ? True : False,
        };

        XWMHints wmHint;
        Atom xa;

        flags |= CWBackPixel;
        if (window.opacity < 0xff) {
          attrs.colormap = window.colourmap;
          flags &= ~CWBackPixel;
          flags |= CWBorderPixel | CWColormap;
        }

        if (own_window_type.get(l) == window_type::DOCK) {
          window.geometry.set_pos(conky::vec2i::Zero());
        }
        /* Parent is root window so WM can take control */
        window.window =
            XCreateWindow(display, window.root, window.geometry.x(),
                          window.geometry.y(), b, b, 0, window.color_depth,
                          InputOutput, window.visual, flags, &attrs);

        uint16_t hints = own_window_hints.get(l);

        wmHint.flags = InputHint | StateHint;
        /* allow decorated windows to be given input focus by WM */
        wmHint.input =
            TEST_HINT(hints, window_hints::UNDECORATED) ? False : True;
#ifdef BUILD_XSHAPE
        // Start with the normal input policy. Alpha shaping replaces it only
        // after all prerequisites and a frame readback succeed.
        set_default_input_shape(l);
#endif /* BUILD_XSHAPE */
        wmHint.initial_state = NormalState;
        if (own_window_type.get(l) == window_type::DOCK ||
            own_window_type.get(l) == window_type::PANEL) {
          // Docks and panels MUST have WithdrawnState initially for Fluxbox to
          // move the window into the slit area.
          // See: https://github.com/brndnmtthws/conky/issues/2046
          // But most other WMs will explicitly ignore windows in WithdrawnState
          // See: https://github.com/brndnmtthws/conky/issues/2112
          // So we must resort to checking for WM at runtime
          if (info.system.wm == conky::info::window_manager::fluxbox) {
            wmHint.initial_state = WithdrawnState;
          }
        }

        XmbSetWMProperties(display, window.window, nullptr, nullptr, argv_copy,
                           argc_copy, nullptr, &wmHint, &classHint);
        XStoreName(display, window.window, own_window_title.get(l).c_str());

        /* Sets an empty WM_PROTOCOLS property */
        XSetWMProtocols(display, window.window, nullptr, 0);

        /* Set window type */
        if ((xa = ATOM(_NET_WM_WINDOW_TYPE)) != None) {
          Atom prop;

          switch (own_window_type.get(l)) {
            case window_type::DESKTOP:
              prop = ATOM(_NET_WM_WINDOW_TYPE_DESKTOP);
              LOG_INFO("window type - desktop");
              break;
            case window_type::DOCK:
              prop = ATOM(_NET_WM_WINDOW_TYPE_DOCK);
              LOG_INFO("window type - dock");
              break;
            case window_type::PANEL:
              prop = ATOM(_NET_WM_WINDOW_TYPE_DOCK);
              LOG_INFO("window type - panel");
              break;
            case window_type::UTILITY:
              prop = ATOM(_NET_WM_WINDOW_TYPE_UTILITY);
              LOG_INFO("window type - utility");
              break;
            case window_type::NORMAL:
            default:
              prop = ATOM(_NET_WM_WINDOW_TYPE_NORMAL);
              LOG_INFO("window type - normal");
              break;
          }
          XChangeProperty(display, window.window, xa, XA_ATOM, 32,
                          PropModeReplace,
                          reinterpret_cast<unsigned char *>(&prop), 1);
        }

        /* Set desired hints */

        /* Window decorations */
        if (TEST_HINT(hints, window_hints::UNDECORATED)) {
          LOG_DEBUG("hint - undecorated");
          xa = ATOM(_MOTIF_WM_HINTS);
          if (xa != None) {
            long prop[5] = {2, 0, 0, 0, 0};
            XChangeProperty(display, window.window, xa, xa, 32, PropModeReplace,
                            reinterpret_cast<unsigned char *>(prop), 5);
          }
        }

        /* Below other windows */
        if (TEST_HINT(hints, window_hints::BELOW)) {
          LOG_DEBUG("hint - below");
          xa = ATOM(_WIN_LAYER);
          if (xa != None) {
            long prop = 0;

            XChangeProperty(display, window.window, xa, XA_CARDINAL, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&prop), 1);
          }

          xa = ATOM(_NET_WM_STATE);
          if (xa != None) {
            Atom xa_prop = ATOM(_NET_WM_STATE_BELOW);

            XChangeProperty(display, window.window, xa, XA_ATOM, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&xa_prop), 1);
          }
        }

        /* Above other windows */
        if (TEST_HINT(hints, window_hints::ABOVE)) {
          LOG_DEBUG("hint - above");
          xa = ATOM(_WIN_LAYER);
          if (xa != None) {
            long prop = 6;

            XChangeProperty(display, window.window, xa, XA_CARDINAL, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&prop), 1);
          }

          xa = ATOM(_NET_WM_STATE);
          if (xa != None) {
            Atom xa_prop = ATOM(_NET_WM_STATE_ABOVE);

            XChangeProperty(display, window.window, xa, XA_ATOM, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&xa_prop), 1);
          }
        }

        /* Sticky */
        if (TEST_HINT(hints, window_hints::STICKY)) {
          LOG_DEBUG("hint - sticky");
          xa = ATOM(_NET_WM_DESKTOP);
          if (xa != None) {
            CARD32 xa_prop = 0xFFFFFFFF;

            XChangeProperty(display, window.window, xa, XA_CARDINAL, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&xa_prop), 1);
          }

          xa = ATOM(_NET_WM_STATE);
          if (xa != None) {
            Atom xa_prop = ATOM(_NET_WM_STATE_STICKY);

            XChangeProperty(display, window.window, xa, XA_ATOM, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&xa_prop), 1);
          }
        }

        /* Skip taskbar */
        if (TEST_HINT(hints, window_hints::SKIP_TASKBAR)) {
          LOG_DEBUG("hint - skip taskbar");
          xa = ATOM(_NET_WM_STATE);
          if (xa != None) {
            Atom xa_prop = ATOM(_NET_WM_STATE_SKIP_TASKBAR);

            XChangeProperty(display, window.window, xa, XA_ATOM, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&xa_prop), 1);
          }
        }

        /* Skip pager */
        if (TEST_HINT(hints, window_hints::SKIP_PAGER)) {
          LOG_DEBUG("hint - skip pager");
          xa = ATOM(_NET_WM_STATE);
          if (xa != None) {
            Atom xa_prop = ATOM(_NET_WM_STATE_SKIP_PAGER);

            XChangeProperty(display, window.window, xa, XA_ATOM, 32,
                            PropModeAppend,
                            reinterpret_cast<unsigned char *>(&xa_prop), 1);
          }
        }
      }
      window.owned = true;
    } /* end of else — create new window */

    LOG_INFO("drawing to created window {:#x}", window.window);
    XMapWindow(display, window.window);
  } else
#endif /* OWN_WINDOW */
  {
    XWindowAttributes attrs;

    if (window.window == None) { window.window = window.desktop; }

    if (XGetWindowAttributes(display, window.window, &attrs) != 0) {
      window.geometry.set_size(attrs.width, attrs.height);
    }

    LOG_INFO("drawing to desktop window");
  }

  /* Drawable is same as window. This may be changed by double buffering. */
  window.drawable = window.window;

  XFlush(display);

  int64_t input_mask = ExposureMask | PropertyChangeMask;
#ifdef OWN_WINDOW
  if (own_window.get(l)) {
    // We use XI2 instead of ButtonPressMask and ButtonReleaseMask, but they
    // need to be set so Fluxbox doesn't passively steal our input.
    input_mask |= StructureNotifyMask | ButtonPressMask | ButtonReleaseMask;
  }
  // not a loop; substitutes goto with break - if checks fail
  do {
    int _ignored;  // segfault if NULL
    if (!XQueryExtension(display, "XInputExtension", &window.xi_opcode,
                         &_ignored, &_ignored)) {
      // events will still ~work but let the user know why they're buggy
      LOG_WARNING("XInput extension is not supported by X11");
      break;
    }

    int major = 2, minor = 0;
    int retval = XIQueryVersion(display, &major, &minor);
    if (retval != 0) {
      LOG_WARNING("XInput 2.0 is not supported (supported version {}.{})",
                  major, minor);
      break;
    }

    conky::xi_event_bitflags selected_events;
    selected_events.set(XI_HierarchyChanged);
    XIEventMask mask = selected_events.mask(XIAllDevices);
    XISelectEvents(display, window.root, &mask, 1);
#ifdef BUILD_MOUSE_EVENTS
    selected_events.clear(XI_HierarchyChanged);

    if (!own_window.get(l) && !conky::lua_mouse_hook.get(l).empty()) {
      LOG_WARNING(
          "registering `lua_mouse_hook` when `own_window = false` means conky "
          "has to steal root events; WM desktop interactivity will likely seem "
          "broken!");

      selected_events.set(XI_Motion);
      selected_events.set(XI_ButtonPress);
      selected_events.set(XI_ButtonRelease);
      selected_events.set(XI_Enter);
      selected_events.set(XI_Leave);

      mask = selected_events.mask(XIAllMasterDevices);
      XISelectEvents(display, window.root, &mask, 1);
    }
#endif

    if (own_window.get(l)) {
      selected_events.clear_all();
      // Desktop windows rely on an empty XShape input region for
      // click-through; only grab buttons if a mouse hook actually wants them.
      bool wants_button_events = own_window_type.get(l) != window_type::DESKTOP;
#ifdef BUILD_MOUSE_EVENTS
      wants_button_events =
          wants_button_events || !conky::lua_mouse_hook.get(l).empty();
#endif /* BUILD_MOUSE_EVENTS */
      if (wants_button_events) {
        selected_events.set(XI_ButtonPress);
        selected_events.set(XI_ButtonRelease);
      }
      // It's not recommended to add event masks to special windows in X; causes
      // a crash (thus own_window_type != window_type::DESKTOP)
      if (own_window_type.get(l) != window_type::DESKTOP) {
        selected_events.set(XI_Motion);
#ifdef BUILD_MOUSE_EVENTS
        selected_events.set(XI_Enter);
        selected_events.set(XI_Leave);
#endif /* BUILD_MOUSE_EVENTS */
      }
      mask = selected_events.mask(XIAllMasterDevices);
      XISelectEvents(display, window.window, &mask, 1);
    }

    // setup cache
    int num_devices;
    XDeviceInfo *info = XListInputDevices(display, &num_devices);
    for (int i = 0; i < num_devices; i++) {
      if (info[i].use == IsXPointer || info[i].use == IsXExtensionPointer) {
        conky::device_info::from_xi_id(info[i].id, display);
      }
    }
    XFreeDeviceList(info);
  } while (false);
#endif /* OWN_WINDOW */
  window.event_mask = input_mask;
  XSelectInput(display, window.window, input_mask);
}

static Window find_desktop_window_impl(Window win, int w, int h) {
  unsigned int i, j;
  Window troot, parent, *children;
  unsigned int n;

  /* search subwindows with same size as display or work area */

  for (i = 0; i < 10; i++) {
    XQueryTree(display, win, &troot, &parent, &children, &n);

    for (j = 0; j < n; j++) {
      XWindowAttributes attrs;
      if (XGetWindowAttributes(display, children[j], &attrs) != 0) {
        /* Window must be mapped and same size as display or
         * work space */
        if (attrs.map_state == IsViewable && attrs.override_redirect == false &&
            ((attrs.width == w && attrs.height == h))) {
          win = children[j];
          break;
        }
      }
    }

    XFree(children);
    if (j == n) { break; }
  }

  return win;
}

void create_gc() {
  if (window.gc != nullptr) {
    XFreeGC(display, window.gc);
    window.gc = nullptr;
  }
  XGCValues values;

  values.graphics_exposures = 0;
  values.function = GXcopy;
  window.gc = XCreateGC(display, window.drawable,
                        GCFunction | GCGraphicsExposures, &values);
}

// Get current desktop number
static inline void get_x11_desktop_current(Display *current_display,
                                           Window root, Atom atom) {
  Atom actual_type;
  int actual_format;
  unsigned long nitems;
  unsigned long bytes_after;
  unsigned char *prop = nullptr;
  struct information *current_info = &info;

  if (atom == None) { return; }

  if ((XGetWindowProperty(current_display, root, atom, 0, 1L, False,
                          XA_CARDINAL, &actual_type, &actual_format, &nitems,
                          &bytes_after, &prop) == 0) &&
      (actual_type == XA_CARDINAL) && (nitems == 1L) && (actual_format == 32)) {
    current_info->x11.desktop.current = prop[0] + 1;
  }
  if (prop != nullptr) { XFree(prop); }
}

// Get total number of available desktops
static inline void get_x11_desktop_number(Display *current_display, Window root,
                                          Atom atom) {
  Atom actual_type;
  int actual_format;
  unsigned long nitems;
  unsigned long bytes_after;
  unsigned char *prop = nullptr;
  struct information *current_info = &info;

  if (atom == None) { return; }

  if ((XGetWindowProperty(current_display, root, atom, 0, 1L, False,
                          XA_CARDINAL, &actual_type, &actual_format, &nitems,
                          &bytes_after, &prop) == 0) &&
      (actual_type == XA_CARDINAL) && (nitems == 1L) && (actual_format == 32)) {
    current_info->x11.desktop.number = prop[0];
  }
  if (prop != nullptr) { XFree(prop); }
}

// Get all desktop names
static inline void get_x11_desktop_names(Display *current_display, Window root,
                                         Atom atom) {
  Atom actual_type;
  int actual_format;
  unsigned long nitems;
  unsigned long bytes_after;
  unsigned char *prop = nullptr;
  struct information *current_info = &info;

  if (atom == None) { return; }

  if ((XGetWindowProperty(current_display, root, atom, 0, (~0L), False,
                          ATOM(UTF8_STRING), &actual_type, &actual_format,
                          &nitems, &bytes_after, &prop) == 0) &&
      (actual_type == ATOM(UTF8_STRING)) && (nitems > 0L) &&
      (actual_format == 8)) {
    current_info->x11.desktop.all_names.assign(
        reinterpret_cast<const char *>(prop), nitems);
  }
  if (prop != nullptr) { XFree(prop); }
}

// Get current desktop name
void get_x11_desktop_current_name(const std::string &names) {
  auto &desktop = info.x11.desktop;
  desktop.name.clear();
  if (desktop.current < 1) { return; }

  size_t start = 0;
  for (int index = 1; start < names.size(); ++index) {
    // Names are NUL-separated, but some WMs (e.g. bspwm) omit the final NUL.
    const size_t separator = names.find('\0', start);
    const size_t end =
        separator == std::string::npos ? names.size() : separator;
    if (index == desktop.current) {
      desktop.name.assign(names, start, end - start);
      return;
    }
    if (separator == std::string::npos) { return; }
    start = separator + 1;
  }
}

void get_x11_desktop_info(Display *current_display, Atom atom) {
  Window root;
  static Atom atom_current, atom_number, atom_names;
  struct information *current_info = &info;
  XWindowAttributes window_attributes;

  root = RootWindow(current_display, current_info->x11.monitor.current);

  /* Check if we initialise else retrieve changed property */
  if (atom == 0) {
    atom_current = XInternAtom(current_display, "_NET_CURRENT_DESKTOP", True);
    atom_number = XInternAtom(current_display, "_NET_NUMBER_OF_DESKTOPS", True);
    atom_names = XInternAtom(current_display, "_NET_DESKTOP_NAMES", True);
    get_x11_desktop_current(current_display, root, atom_current);
    get_x11_desktop_number(current_display, root, atom_number);
    get_x11_desktop_names(current_display, root, atom_names);
    get_x11_desktop_current_name(current_info->x11.desktop.all_names);

    /* Set the PropertyChangeMask on the root window, if not set */
    XGetWindowAttributes(display, root, &window_attributes);
    if ((window_attributes.your_event_mask & PropertyChangeMask) == 0) {
      XSetWindowAttributes attributes = {
          .event_mask = window_attributes.your_event_mask | PropertyChangeMask,
      };
      XChangeWindowAttributes(display, root, CWEventMask, &attributes);
      XGetWindowAttributes(display, root, &window_attributes);
    }
  } else {
    if (atom == atom_current) {
      get_x11_desktop_current(current_display, root, atom_current);
      get_x11_desktop_current_name(current_info->x11.desktop.all_names);
    } else if (atom == atom_number) {
      get_x11_desktop_number(current_display, root, atom_number);
    } else if (atom == atom_names) {
      get_x11_desktop_names(current_display, root, atom_names);
      get_x11_desktop_current_name(current_info->x11.desktop.all_names);
    }
  }
}

static const char NOT_IN_X[] = "Not running in X";

void print_monitor(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;

  if (!conky::output_enabled(conky::output_t::X11)) {
    snprintf(p, p_max_size, "%s", NOT_IN_X);
    return;
  }
  snprintf(p, p_max_size, "%d", XDefaultScreen(display));
}

void print_monitor_number(struct text_object *obj, char *p,
                          unsigned int p_max_size) {
  (void)obj;

  if (!conky::output_enabled(conky::output_t::X11)) {
    snprintf(p, p_max_size, "%s", NOT_IN_X);
    return;
  }
  snprintf(p, p_max_size, "%d", XScreenCount(display));
}

void print_desktop(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;

  if (!conky::output_enabled(conky::output_t::X11)) {
    snprintf(p, p_max_size, "%s", NOT_IN_X);
    return;
  }
  snprintf(p, p_max_size, "%d", info.x11.desktop.current);
}

void print_desktop_number(struct text_object *obj, char *p,
                          unsigned int p_max_size) {
  (void)obj;

  if (!conky::output_enabled(conky::output_t::X11)) {
    snprintf(p, p_max_size, "%s", NOT_IN_X);
    return;
  }
  snprintf(p, p_max_size, "%d", info.x11.desktop.number);
}

void print_desktop_name(struct text_object *obj, char *p,
                        unsigned int p_max_size) {
  (void)obj;

  if (!conky::output_enabled(conky::output_t::X11)) {
    snprintf(p, p_max_size, "%s", NOT_IN_X);
  } else {
    snprintf(p, p_max_size, "%s", info.x11.desktop.name.c_str());
  }
}

#ifdef OWN_WINDOW
std::optional<std::array<long, 4>> x11_monitor_strut_area(
    const conky::rect<int> &panel, const conky::rect<int> &monitor) {
  // Use wide intermediates before adding coordinates and sizes. The property
  // is CARDINAL, so negative coordinates and empty rectangles are not valid.
  int64_t x = panel.x(), y = panel.y();
  int64_t width = panel.width(), height = panel.height();
  const int64_t left = monitor.x(), top = monitor.y();
  const int64_t right = left + monitor.width();
  const int64_t bottom = top + monitor.height();
  if (left < 0 || top < 0 || width <= 0 || height <= 0 || x < left || y < top ||
      x + width > right || y + height > bottom) {
    return std::nullopt;
  }

  // Marco/Metacity infer the edge from the rectangle's aspect ratio. Prefer
  // the nearest edge of this monitor, not the edge of the whole X screen.
  const bool vertical = height > width;
  if (vertical) {
    if (x + width - left < right - x) {
      width += x - left;
      x = left;
    } else {
      width = right - x;
    }
  } else {
    if (y + height - top < bottom - y) {
      height += y - top;
      y = top;
    } else {
      height = bottom - y;
    }
  }
  // A very large gap can change the inferred orientation. Do not publish an
  // area that the WM would interpret as a reservation on a different edge.
  if ((height > width) != vertical) { return std::nullopt; }
  return std::array<long, 4>{static_cast<long>(x), static_cast<long>(y),
                             static_cast<long>(width),
                             static_cast<long>(height)};
}

namespace x11_strut {
enum value : size_t {
  LEFT,
  RIGHT,
  TOP,
  BOTTOM,
  LEFT_START_Y,
  LEFT_END_Y,
  RIGHT_START_Y,
  RIGHT_END_Y,
  TOP_START_X,
  TOP_END_X,
  BOTTOM_START_X,
  BOTTOM_END_X,
  COUNT,
};

inline std::array<long, x11_strut::COUNT> array() {
  std::array<long, COUNT> sizes;
  std::memset(sizes.data(), 0, sizeof(long) * COUNT);
  return sizes;
}

static std::optional<std::array<long, 4>> monitor_area() {
#ifdef HAVE_XRANDR
  if (!active_monitors.empty()) {
    for (const auto &monitor : active_monitors) {
      if (auto area =
              x11_monitor_strut_area(window.geometry, monitor.to_sized())) {
        return area;
      }
    }
    return std::nullopt;
  }
#endif
#ifdef BUILD_XINERAMA
  if (XineramaIsActive(display)) {
    int count = 0;
    XineramaScreenInfo *monitors = XineramaQueryScreens(display, &count);
    std::optional<std::array<long, 4>> area;
    if (monitors != nullptr) {
      for (int i = 0; i < count && !area; ++i) {
        const auto &monitor = monitors[i];
        area = x11_monitor_strut_area(
            window.geometry, conky::rect<int>({monitor.x_org, monitor.y_org},
                                              {monitor.width, monitor.height}));
      }
      XFree(monitors);
    }
    // A panel spanning monitors cannot be represented by this extension.
    return area;
  }
#endif
  return x11_monitor_strut_area(
      window.geometry,
      conky::rect<int>({0, 0}, {DisplayWidth(display, screen),
                                DisplayHeight(display, screen)}));
}
}  // namespace x11_strut

void clear_struts() {
  for (const char *name :
       {"_NET_WM_STRUT", "_NET_WM_STRUT_PARTIAL", "_GNOME_WM_STRUT_AREA"}) {
    XDeleteProperty(display, window.window, XInternAtom(display, name, False));
  }
}

void set_struts() {
  /* clang-format on */
  static bool warn_once = true;
  if (warn_once) {
    // Before adding new sessions to the unsupported list, please check whether
    // it's at all possible to support them by re-arranging values provided in
    // this function
    /* clang-format off */
    const bool unsupported = wm_is({
      /* clang-format off */
      conky::info::window_manager::enlightenment  // has its own gadgets system; requires a custom output and additional libraries
        /* clang-format on */
    });

    if (unsupported) {
      // feel free to add any special support
      LOG_WARNING(
          "WM/DE '{}' doesn't support WM_STRUT hints well, "
          "reserved area functionality might not work correctly",
          info.system.wm_name);
    }
    warn_once = false;
  }

  // Most WMs simply subtract the primary strut side from workarea where windows
  // will be placed. e.g. TOP_LEFT will cause all windows to be shifted down
  // even if conky is a thin and tall window. It's our responsibility to set the
  // primary strut side to the value that's going to eat up least available
  // space.
  //
  // compiz:
  // https://github.com/compiz-reloaded/compiz/blob/155c201ec62c289c5a44b6dd23eddec3e3c20e26/src/window.c#L1843
  // Fluxbox:
  // https://github.com/fluxbox/fluxbox/blob/88bbf811dade299ca2dac66cb81e4b3d96cfe741/src/Ewmh.cc#L1397
  // i3:
  // https://github.com/i3/i3/blob/cfa4cf16bea809c7c715a86c428757e577c85254/src/manage.c#L260
  // Mutter:
  // https://gitlab.gnome.org/GNOME/mutter/-/blob/ea8b65d0c92ebf84060ea0b5c61d02fa9004e1e9/src/core/boxes.c#L564
  // Openbox:
  // https://github.com/Mikachu/openbox/blob/dac6e2f6f8f2e0c5586a9e19f18508a03db639cb/openbox/screen.c#L1428
  // xfwm:
  // https://github.com/xfce-mirror/xfwm4/blob/37636f55bcbca064e62489d7fe183ef7b9371b4c/src/placement.c#L220
  //
  // EWMH cannot represent an internal monitor edge without covering other
  // monitors. Marco/Metacity support _GNOME_WM_STRUT_AREA for that case; keep
  // the standard properties as a fallback for WMs without that extension.
  // See: https://gitlab.freedesktop.org/xdg/xdg-specs/-/merge_requests/22

  Atom atom = ATOM(_NET_WM_STRUT);
  if (atom == None) return;

  auto sizes = x11_strut::array();

  const int display_width = DisplayWidth(display, screen);
  const int display_height = DisplayHeight(display, screen);

  bool supports_cutout =
      ENABLE_RUNTIME_TWEAKS &&
      wm_is({
          /* clang-format off */
      conky::info::window_manager::compiz,
      conky::info::window_manager::fluxbox,
      conky::info::window_manager::i3,  // only uses WM_STRUT_PARTIAL to determine top/bottom dock placement
      conky::info::window_manager::kwin,
          /* clang-format on */
      });

  if (supports_cutout) {
    alignment align = text_alignment.get(*state);
    // Middle and none align don't have least significant bit set.
    // Ensures either vertical or horizontal axis are start/end
    if ((*align & 0b0101) == 0) {
      clear_struts();
      return;
    }

    // Compute larger dimension only once; so we don't jump between axes for
    // corner alignments.
    // If window is wider than it's tall, top/bottom placement is preferred.
    // It's also preferred for WMs that completely ignore horizontal docks.
    static bool is_wide_window =
        window.geometry.width() > window.geometry.height() ||
        wm_is(conky::info::window_manager::i3);
    if (is_wide_window) {
      switch (align) {
        case alignment::TOP_LEFT:
        case alignment::TOP_RIGHT:
        case alignment::TOP_MIDDLE:
          sizes[x11_strut::TOP] =
              std::clamp(window.geometry.end_y(), 0, display_height);
          sizes[x11_strut::TOP_START_X] =
              std::clamp(window.geometry.x(), 0, display_width);
          sizes[x11_strut::TOP_END_X] =
              std::clamp(window.geometry.end_x(), 0, display_width);
          break;
        case alignment::BOTTOM_LEFT:
        case alignment::BOTTOM_RIGHT:
        case alignment::BOTTOM_MIDDLE:
          sizes[x11_strut::BOTTOM] =
              display_height -
              std::clamp(window.geometry.y(), 0, display_height);
          sizes[x11_strut::BOTTOM_START_X] =
              std::clamp(window.geometry.x(), 0, display_width);
          sizes[x11_strut::BOTTOM_END_X] =
              std::clamp(window.geometry.end_x(), 0, display_width);
          break;
        case alignment::MIDDLE_LEFT:
          sizes[x11_strut::LEFT] =
              std::clamp(window.geometry.end_x(), 0, display_width);
          sizes[x11_strut::LEFT_START_Y] =
              std::clamp(window.geometry.y(), 0, display_height);
          sizes[x11_strut::LEFT_END_Y] =
              std::clamp(window.geometry.end_y(), 0, display_height);
          break;
        case alignment::MIDDLE_RIGHT:
          sizes[x11_strut::RIGHT] =
              display_width - std::clamp(window.geometry.x(), 0, display_width);
          sizes[x11_strut::RIGHT_START_Y] =
              std::clamp(window.geometry.y(), 0, display_height);
          sizes[x11_strut::RIGHT_END_Y] =
              std::clamp(window.geometry.end_y(), 0, display_height);
          break;
        default:
          // can't reserve space in middle of the screen
          break;
      }
    } else {
      // if window is thin, prefer left/right placement
      switch (align) {
        case alignment::TOP_LEFT:
        case alignment::MIDDLE_LEFT:
        case alignment::BOTTOM_LEFT:
          sizes[x11_strut::LEFT] =
              std::clamp(window.geometry.end_x(), 0, display_width);
          sizes[x11_strut::LEFT_START_Y] =
              std::clamp(window.geometry.y(), 0, display_height);
          sizes[x11_strut::LEFT_END_Y] =
              std::clamp(window.geometry.end_y(), 0, display_height);
          break;
        case alignment::TOP_RIGHT:
        case alignment::MIDDLE_RIGHT:
        case alignment::BOTTOM_RIGHT:
          sizes[x11_strut::RIGHT] =
              display_width - std::clamp(window.geometry.x(), 0, display_width);
          sizes[x11_strut::RIGHT_START_Y] =
              std::clamp(window.geometry.y(), 0, display_height);
          sizes[x11_strut::RIGHT_END_Y] =
              std::clamp(window.geometry.end_y(), 0, display_height);
          break;
        case alignment::TOP_MIDDLE:
          sizes[x11_strut::TOP] =
              std::clamp(window.geometry.end_y(), 0, display_height);
          sizes[x11_strut::TOP_START_X] =
              std::clamp(window.geometry.x(), 0, display_width);
          sizes[x11_strut::TOP_END_X] =
              std::clamp(window.geometry.end_x(), 0, display_width);
          break;
        case alignment::BOTTOM_MIDDLE:
          sizes[x11_strut::BOTTOM] =
              display_height -
              std::clamp(window.geometry.y(), 0, display_height);
          sizes[x11_strut::BOTTOM_START_X] =
              std::clamp(window.geometry.x(), 0, display_width);
          sizes[x11_strut::BOTTOM_END_X] =
              std::clamp(window.geometry.end_x(), 0, display_width);
          break;
        default:
          // can't reserve space in middle of the screen
          break;
      }
    }
  } else {
    // This approach works better for fully spec-compliant WMs
    if (window.geometry.width() < window.geometry.height()) {
      const int space_left = window.geometry.end_x();
      const int space_right =
          display_width - window.geometry.end_x() + window.geometry.width();
      if (space_left < space_right) {
        sizes[x11_strut::LEFT] =
            std::clamp(window.geometry.end_x(), 0, display_width);
        sizes[x11_strut::LEFT_START_Y] =
            std::clamp(window.geometry.y(), 0, display_height);
        sizes[x11_strut::LEFT_END_Y] =
            std::clamp(window.geometry.end_y(), 0, display_height);
      } else {
        // we subtract x from display_width in case conky isn't flush with the
        // right screen side; i.e. there's a gap between conky and the right
        // side of the screen
        sizes[x11_strut::RIGHT] =
            display_width - std::clamp(window.geometry.x(), 0, display_width);
        sizes[x11_strut::RIGHT_START_Y] =
            std::clamp(window.geometry.y(), 0, display_height);
        sizes[x11_strut::RIGHT_END_Y] =
            std::clamp(window.geometry.end_y(), 0, display_height);
      }
    } else {
      const int space_top = window.geometry.end_y();
      const int space_bottom =
          display_height - window.geometry.end_y() + window.geometry.height();
      if (space_top < space_bottom) {
        sizes[x11_strut::TOP] =
            std::clamp(window.geometry.end_y(), 0, display_height);
        sizes[x11_strut::TOP_START_X] =
            std::clamp(window.geometry.x(), 0, display_width);
        sizes[x11_strut::TOP_END_X] =
            std::clamp(window.geometry.end_x(), 0, display_width);
      } else {
        // we subtract y from display_height in case conky isn't flush with the
        // bottom screen side; i.e. there's a gap between conky and the bottom
        // of the screen
        sizes[x11_strut::BOTTOM] =
            display_height - std::clamp(window.geometry.y(), 0, display_height);
        sizes[x11_strut::BOTTOM_START_X] =
            std::clamp(window.geometry.x(), 0, display_width);
        sizes[x11_strut::BOTTOM_END_X] =
            std::clamp(window.geometry.end_x(), 0, display_width);
      }
    }
  }

  // Like MATE Panel, publish this alongside EWMH. Marco prefers a valid area
  // but does not advertise the extension in _NET_SUPPORTED. Other WMs can
  // ignore it. Recompute on moves/resizes and remove an invalid old area.
  const Atom area_atom = ATOM(_GNOME_WM_STRUT_AREA);
  if (auto area = x11_strut::monitor_area()) {
    XChangeProperty(display, window.window, area_atom, XA_CARDINAL, 32,
                    PropModeReplace,
                    reinterpret_cast<unsigned char *>(area->data()), 4);
  } else {
    XDeleteProperty(display, window.window, area_atom);
  }

  LOG_DEBUG("reserved space: left={}, right={}, top={}, bottom={}", sizes[0],
            sizes[1], sizes[2], sizes[3]);

  XChangeProperty(display, window.window, atom, XA_CARDINAL, 32,
                  PropModeReplace, reinterpret_cast<unsigned char *>(&sizes),
                  4);

  atom = ATOM(_NET_WM_STRUT_PARTIAL);
  if (atom == None) return;

  LOG_DEBUG(
      "reserved space edges: left_start_y={}, left_end_y={}, "
      "right_start_y={}, right_end_y={}, top_start_x={}, "
      "top_end_x={}, bottom_start_x={}, bottom_end_x={}",
      sizes[4], sizes[5], sizes[6], sizes[7], sizes[8], sizes[9], sizes[10],
      sizes[11]);

  XChangeProperty(display, window.window, atom, XA_CARDINAL, 32,
                  PropModeReplace, reinterpret_cast<unsigned char *>(&sizes),
                  12);
}
#endif /* OWN_WINDOW */

#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
/* Rebuild the window's input region from the alpha channel of the frame that
 * is about to be shown, so clicks on (nearly) transparent pixels fall through
 * to whatever is below, while text/graphics still receive clicks.
 * Works on cells of CELL x CELL pixels so gaps between glyphs stay clickable.
 */
static void update_input_shape_from_alpha() {
  constexpr int CELL = ALPHA_CELL;
  static bool warned = false;

  const bool wanted = window.owned && own_window.get(*state) &&
                      own_window_input_from_alpha.get(*state);
  const bool supported = has_input_shape() && use_double_buffer.get(*state) &&
                         window.color_depth == argb8888_color_depth;
  if (!wanted || !supported) {
    /* leaving the enabled state: don't leave a stale region on the window */
    restore_default_input_shape();
    if (wanted && !warned) {
      LOG_WARNING(
          "own_window_input_from_alpha needs SHAPE 1.1, double_buffer = true "
          "and an ARGB visual; ignoring");
      warned = true;
    }
    return;
  }

  /* a different window than the one we shaped: its cache doesn't apply */
  if (window.window != alpha_shaped_window) {
    alpha_last_mask.clear();
    alpha_last_w = -1;
    alpha_last_h = -1;
  }

  // During auto-sizing, draw_stuff() can run after the logical geometry
  // grows but before XResizeWindow updates the XDBE drawable (or before the
  // pixmap is replaced). Reading the requested size then causes BadMatch.
  // Shape only the frame that actually exists; use its size in the cache so
  // the first frame after the real resize cannot reuse the old input mask.
  Window root;
  int x, y;
  unsigned int drawable_w, drawable_h, border, depth;
  if (!XGetGeometry(display, window.drawable, &root, &x, &y, &drawable_w,
                    &drawable_h, &border, &depth)) {
    return;
  }
  const int w = std::min(window.geometry.width(), static_cast<int>(drawable_w));
  const int h =
      std::min(window.geometry.height(), static_cast<int>(drawable_h));
  if (w <= 0 || h <= 0) return;

  XImage *img =
      XGetImage(display, window.drawable, 0, 0, w, h, AllPlanes, ZPixmap);
  if (img == nullptr) return;

  const int cols = (w + CELL - 1) / CELL;
  const int rows = (h + CELL - 1) / CELL;
  std::vector<unsigned char> mask(static_cast<size_t>(cols) * rows, 0);
  // Pixmap XGetImage results have no associated visual and may report zero
  // RGB masks. Use the window visual, or colored transparent pixels would be
  // mistaken for opaque pixels in the pixmap back buffer.
  const unsigned long alpha_mask =
      ~(window.visual->red_mask | window.visual->green_mask |
        window.visual->blue_mask) &
      0xffffffffUL;
  if (alpha_mask != 0) {
    int shift = 0;
    while (((alpha_mask >> shift) & 1UL) == 0) ++shift;
    const unsigned long rgb_mask = ~alpha_mask & 0xffffffffUL;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const unsigned long pixel = XGetPixel(img, x, y);
        bool opaque = ((pixel & alpha_mask) >> shift) != 0;
        /* imlib2 writes only RGB, so a non-transparent image pixel has zero
         * alpha in the frame. Count it, but only while it still has color:
         * drawing that cleared it later in the frame (e.g. from a lua draw
         * hook) leaves an all-zero pixel, which must not take input. */
        if (!opaque && (pixel & rgb_mask) != 0 && x < image_alpha_w &&
            y < image_alpha_h) {
          opaque =
              image_alpha_pixels[static_cast<size_t>(y) * image_alpha_w + x] !=
              0;
        }
        if (opaque) {
          mask[static_cast<size_t>(y / CELL) * cols + (x / CELL)] = 1;
        }
      }
    }
  }
  XDestroyImage(img);

  if (window.window == alpha_shaped_window && w == alpha_last_w &&
      h == alpha_last_h && mask == alpha_last_mask) {
    return;
  }
  alpha_last_w = w;
  alpha_last_h = h;
  alpha_last_mask = mask;

  /* run-length per row, merging identical runs of consecutive rows */
  std::vector<XRectangle> rects;
  std::vector<size_t> prev_open;  // indices into rects, still extendable
  for (int r = 0; r < rows; ++r) {
    std::vector<size_t> cur_open;
    int c = 0;
    while (c < cols) {
      if (!mask[static_cast<size_t>(r) * cols + c]) {
        ++c;
        continue;
      }
      int start = c;
      while (c < cols && mask[static_cast<size_t>(r) * cols + c]) ++c;
      const short rx = static_cast<short>(start * CELL);
      const unsigned short rw = static_cast<unsigned short>((c - start) * CELL);
      bool merged = false;
      for (size_t idx : prev_open) {
        if (rects[idx].x == rx && rects[idx].width == rw) {
          rects[idx].height += CELL;
          cur_open.push_back(idx);
          merged = true;
          break;
        }
      }
      if (!merged) {
        rects.push_back(XRectangle{rx, static_cast<short>(r * CELL), rw,
                                   static_cast<unsigned short>(CELL)});
        cur_open.push_back(rects.size() - 1);
      }
    }
    prev_open.swap(cur_open);
  }

  /* An empty list gives an empty region: everything is click-through.
   * XShapeCombineRectangles does not split its payload, and a single request
   * must fit the server's maximum request size (at least 16 KiB by protocol,
   * and smaller for some proxies). So a fragmented mask is sent in chunks sized
   * from XMaxRequestSize(): the first replaces the region (ShapeSet), the rest
   * are added to it (ShapeUnion). */
  constexpr size_t MAX_RECTS_PER_REQUEST = 8192;
  /* ShapeRectangles header is 16 bytes; keep a little extra headroom */
  constexpr size_t REQUEST_HEADER_BYTES = 32;
  const size_t max_request_bytes =
      static_cast<size_t>(XMaxRequestSize(display)) * 4;
  const size_t rects_per_request = std::clamp<size_t>(
      max_request_bytes > REQUEST_HEADER_BYTES
          ? (max_request_bytes - REQUEST_HEADER_BYTES) / sizeof(XRectangle)
          : 1,
      1, MAX_RECTS_PER_REQUEST);
  if (rects.empty()) {
    XShapeCombineRectangles(display, window.window, ShapeInput, 0, 0, nullptr,
                            0, ShapeSet, Unsorted);
  } else {
    for (size_t offset = 0; offset < rects.size();
         offset += rects_per_request) {
      const size_t count = std::min(rects_per_request, rects.size() - offset);
      XShapeCombineRectangles(display, window.window, ShapeInput, 0, 0,
                              rects.data() + offset, static_cast<int>(count),
                              offset == 0 ? ShapeSet : ShapeUnion, Unsorted);
    }
  }
  alpha_shaped_window = window.window;
}
#endif /* BUILD_XSHAPE */

void swap_x11_buffers() {
#if defined(BUILD_XSHAPE) && defined(OWN_WINDOW)
  update_input_shape_from_alpha();
#endif /* BUILD_XSHAPE */
  if (!use_double_buffer.get(*state)) { return; }

#ifdef BUILD_XDBE
  XdbeSwapInfo swap{window.window, XdbeBackground};
  XdbeSwapBuffers(display, &swap, 1);
  if (double_buffer_on_xwayland && window.owned &&
      window.solid_background_pixel) {
    // Some Xwayland setups leave pixels behind after XdbeBackground. Reset
    // the whole back buffer so the next frame cannot blend with stale pixels.
    // Keep server-side clearing for inherited/ParentRelative backgrounds.
    XSetClipMask(display, window.gc, None);
    XSetForeground(display, window.gc, *window.solid_background_pixel);
    XFillRectangle(display, window.back_buffer, window.gc, 0, 0,
                   window.geometry.width(), window.geometry.height());
  }
#else
  if (double_buffer_on_xwayland && window.owned) {
    // Present the whole owned window. On a shared drawable, keep the drawing
    // clip so the copy cannot overwrite pixels outside Conky's repaint region.
    XSetClipMask(display, window.gc, None);
  }
  XCopyArea(display, window.back_buffer, window.window, window.gc, 0, 0,
            window.geometry.width(), window.geometry.height(), 0, 0);
  Colour c = get_background_colour_preference(*state);
  unsigned long bg =
      window.color_depth == argb8888_color_depth
          ? c.to_x11_color(display, screen, window.opacity < 0xff, true)
          : c.to_x11_color(display, screen, false, false);
  XSetForeground(display, window.gc, bg);
  XFillRectangle(display, window.back_buffer, window.gc, 0, 0,
                 window.geometry.width(), window.geometry.height());
#endif /* BUILD_XDBE */

#ifdef BUILD_XDBE
  // Submit the Xwayland present without a round trip. XSync would only
  // fence X server processing, not the compositor's presentation.
  if (double_buffer_on_xwayland) { XFlush(display); }
#else
  XFlush(display);
#endif
}

void print_kdb_led(const int keybit, char *p, unsigned int p_max_size) {
  XKeyboardState x;
  XGetKeyboardControl(display, &x);
  snprintf(p, p_max_size, "%s", (x.led_mask & keybit ? "On" : "Off"));
}
void print_key_caps_lock(struct text_object *obj, char *p,
                         unsigned int p_max_size) {
  (void)obj;
  print_kdb_led(1, p, p_max_size);
}

void print_key_num_lock(struct text_object *obj, char *p,
                        unsigned int p_max_size) {
  (void)obj;
  print_kdb_led(2, p, p_max_size);
}

void print_key_scroll_lock(struct text_object *obj, char *p,
                           unsigned int p_max_size) {
  (void)obj;
  print_kdb_led(4, p, p_max_size);
}

void print_keyboard_layout(struct text_object *obj, char *p,
                           unsigned int p_max_size) {
  (void)obj;

  char *group = NULL;
  XkbStateRec state;
  XkbDescPtr desc;

  XkbGetState(display, XkbUseCoreKbd, &state);
  desc = XkbGetKeyboard(display, XkbAllComponentsMask, XkbUseCoreKbd);
  group = XGetAtomName(display, desc->names->groups[state.group]);

  snprintf(p, p_max_size, "%s", (group != NULL ? group : "unknown"));
  XFree(group);
  XkbFreeKeyboard(desc, XkbGBN_AllComponentsMask, True);
}

void print_mouse_speed(struct text_object *obj, char *p,
                       unsigned int p_max_size) {
  (void)obj;
  int acc_num = 0;
  int acc_denom = 0;
  int threshold = 0;

  XGetPointerControl(display, &acc_num, &acc_denom, &threshold);
  snprintf(p, p_max_size, "%d%%", (110 - threshold));
}

void propagate_x11_event(conky::x11::event &event) {
  if (!event.is_some()) { return; }

  auto xi_event = event.downcast<conky::xi_pointer_event>();
  if (!xi_event.has_value()) { return; }
  auto &ev = xi_event->get();

  Window target = window.root;
  Window child = None;
  conky::vec2i target_pos = ev.pos;
  {
    std::vector<Window> below = query_x11_windows_at_pos(
        display, ev.pos_absolute,
        [](XWindowAttributes &a) { return a.map_state == IsViewable; });
    auto it = std::remove_if(below.begin(), below.end(),
                             [](Window w) { return w == window.window; });
    below.erase(it, below.end());
    if (!below.empty()) {
      target = below.back();

      int read_x, read_y;
      // Update event x and y coordinates to be target window relative
      XTranslateCoordinates(display, window.desktop, ev.event,
                            ev.pos_absolute.x(), ev.pos_absolute.y(), &read_x,
                            &read_y, &child);
      target_pos = conky::vec2i(read_x, read_y);
    }
  }

  auto events = ev.generate_events(target, child, target_pos);

  XUngrabPointer(display, CurrentTime);
  for (auto it : events) {
    auto ev = std::get<1>(it);
    XSendEvent(display, target, True, std::get<0>(it), ev);
    delete ev;
  }

  XFlush(display);
}

Window query_x11_top_parent(Display *display, Window child) {
  Window root = DefaultVRootWindow(display);

  if (child == None || child == root) return child;

  Window ret_root, parent, *children;
  std::uint32_t child_count;

  Window current = child;
  int i;
  do {
    if (XQueryTree(display, current, &ret_root, &parent, &children,
                   &child_count) == 0) {
      break;
    }
    if (child_count != 0) XFree(children);
    if (parent == root) break;
    current = parent;
  } while (true);

  return current;
}

std::vector<Window> x11_atom_window_list(Display *display, Window window,
                                         Atom atom) {
  Atom actual_type;
  int actual_format;
  unsigned long nitems;
  unsigned long bytes_after;
  unsigned char *data = nullptr;

  if (XGetWindowProperty(display, window, atom, 0, (~0L), False, XA_WINDOW,
                         &actual_type, &actual_format, &nitems, &bytes_after,
                         &data) == 0) {
    if (actual_format == XA_WINDOW && nitems > 0) {
      Window *wdata = reinterpret_cast<Window *>(data);
      std::vector<Window> result(wdata, wdata + nitems);
      XFree(data);
      return result;
    }
  }

  return std::vector<Window>{};
}

std::vector<Window> query_x11_windows(Display *display, bool eager) {
  Window root = DefaultRootWindow(display);

  std::vector<Window> result;

  Atom clients_atom = XInternAtom(display, "_NET_CLIENT_LIST_STACKING", True);
  if (clients_atom != 0) {
    result = x11_atom_window_list(display, root, clients_atom);
    if (!result.empty()) { return result; }
  }

  clients_atom = XInternAtom(display, "_NET_CLIENT_LIST", True);
  if (clients_atom != 0) {
    result = x11_atom_window_list(display, root, clients_atom);
    if (!result.empty()) { return result; }
  }

  // slowest method

  if (eager) {
    std::vector<Window> queue = {DefaultVRootWindow(display)};

    Window _ignored, *children;
    std::uint32_t count;

    const auto has_wm_hints = [&](Window window) {
      auto hints = XGetWMHints(display, window);
      bool result = hints != NULL;
      if (result) XFree(hints);
      return result;
    };

    while (!queue.empty()) {
      Window current = queue.back();
      queue.pop_back();
      if (XQueryTree(display, current, &_ignored, &_ignored, &children,
                     &count)) {
        for (size_t i = 0; i < count; i++) queue.push_back(children[i]);
        if (has_wm_hints(current)) result.push_back(current);
        if (count > 0) XFree(children);
      }
    }
  }

  return result;
}

Window query_x11_window_at_pos(Display *display, conky::vec2i pos,
                               int device_id) {
  (void)device_id;
  Window root = DefaultVRootWindow(display);

  Window root_return;
  Window last = None;

  // these values are ignored but NULL can't be passed to XIQueryPointer.
  double root_x_return, root_y_return, win_x_return, win_y_return;
  XIButtonState buttons_return;
  XIModifierState modifiers_return;
  XIGroupState group_return;

  XIQueryPointer(display, device_id, window.root, &root_return, &last,
                 &root_x_return, &root_y_return, &win_x_return, &win_y_return,
                 &buttons_return, &modifiers_return, &group_return);

  if (last == 0) return root;
  return last;
}

std::vector<Window> query_x11_windows_at_pos(
    Display *display, conky::vec2i pos,
    std::function<bool(XWindowAttributes &)> predicate, bool eager) {
  std::vector<Window> result;

  Window root = DefaultVRootWindow(display);
  XWindowAttributes attr;

  for (Window current : query_x11_windows(display, eager)) {
    int pos_x, pos_y;
    Window _ignore;
    // Doesn't account for decorations. There's no sane way to do that.
    XTranslateCoordinates(display, current, root, 0, 0, &pos_x, &pos_y,
                          &_ignore);
    XGetWindowAttributes(display, current, &attr);

    if (pos_x <= pos.x() && pos_y <= pos.y() && pos_x + attr.width >= pos.x() &&
        pos_y + attr.height >= pos.y() && predicate(attr)) {
      result.push_back(current);
    }
  }

  return result;
}
