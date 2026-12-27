/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Please see LICENSE.md and LICENSE.BSD for details
 *
 * Copyright (C) 2018-2021 François Revol et al.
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

#include "display-wayland.hh"

#include <spdlog/details/console_globals.h>
#include <wayland-client.h>
// #include "wayland.h"
#include <cairo.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-fontmap.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <fractional-scale-client-protocol.h>
#include <viewporter-client-protocol.h>
#include <wayland-client-protocol.h>
#include <wlr-layer-shell-client-protocol.h>
#include <xdg-output-client-protocol.h>
#include <xdg-shell-client-protocol.h>
#include "wayland-shell-policy.hh"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../conky.h"
#include "../geometry.h"
#include "../logging.h"
#include "../lua/llua.h"
#ifdef BUILD_IMLIB2
#include "../conky-imlib2.h"
#endif /* BUILD_IMLIB2 */
#include "display-output.hh"
#include "gui.h"
#include "output-setting.hh"
#include "wayland-dashes.hh"
#include "wayland-display.hh"
#include "wayland-graph.hh"
#include "wl-shell.h"

#include "../lua/fonts.h"

#ifdef BUILD_MOUSE_EVENTS
#include <array>
#include <map>
#include "../mouse-events.h"
#endif

#pragma GCC diagnostic ignored "-Wunused-parameter"

static int set_cloexec_or_close(int fd) {
  long flags;

  if (fd == -1) return -1;

  flags = fcntl(fd, F_GETFD);
  if (flags == -1) goto err;

  if (fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1) goto err;

  return fd;

err:
  close(fd);
  return -1;
}

static int create_tmpfile_cloexec(char *tmpname) {
  int fd;

#ifdef HAVE_MKOSTEMP
  fd = mkostemp(tmpname, O_CLOEXEC);
  if (fd >= 0) unlink(tmpname);
#else
  fd = mkstemp(tmpname);
  if (fd >= 0) {
    fd = set_cloexec_or_close(fd);
    unlink(tmpname);
  }
#endif

  return fd;
}

/*
 * Create a new, unique, anonymous file of the given size, and
 * return the file descriptor for it. The file descriptor is set
 * CLOEXEC. The file is immediately suitable for mmap()'ing
 * the given size at offset zero.
 *
 * The file should not have a permanent backing store like a disk,
 * but may have if XDG_RUNTIME_DIR is not properly implemented in OS.
 *
 * The file name is deleted from the file system.
 *
 * The file is suitable for buffer sharing between processes by
 * transmitting the file descriptor over Unix sockets using the
 * SCM_RIGHTS methods.
 *
 * If the C library implements posix_fallocate(), it is used to
 * guarantee that disk space is available for the file at the
 * given size. If disk space is insufficent, errno is set to ENOSPC.
 * If posix_fallocate() is not supported, program may receive
 * SIGBUS on accessing mmap()'ed file contents instead.
 */
static int os_create_anonymous_file(off_t size) {
  static const char templ[] = "/weston-shared-XXXXXX";
  const char *path;
  char *name;
  int fd;
  int ret;

  path = getenv("XDG_RUNTIME_DIR");
  if (!path) {
    errno = ENOENT;
    return -1;
  }

  name = static_cast<char *>(malloc(strlen(path) + sizeof(templ)));
  if (!name) return -1;

  strcpy(name, path);
  strcat(name, templ);

  fd = create_tmpfile_cloexec(name);

  free(name);

  if (fd < 0) return -1;
  ret = posix_fallocate(fd, 0, size);
  if (ret != 0) {
    if (ret == EOPNOTSUPP || ret == ENOSYS || ret == ENOTSUP) {
      /* posix_fallocate() is unsupported on this platform or filesystem (e.g.
       * FreeBSD/ZFS). Fall back to ftruncate(), which may yield SIGBUS on
       * mmap()'ed access if disk space is overcommitted. */
      if (ftruncate(fd, size) != 0) {
        int trunc_errno = errno;
        close(fd);
        LOG_ERROR("ftruncate failed: {}", strerror(trunc_errno));
        errno = trunc_errno;
        return -1;
      }
    } else {
      close(fd);
      errno = ret;
      return -1;
    }
  }
  return fd;
}

// TODO: cleanup externs (move to conky.h ?)
#ifdef OWN_WINDOW
extern int fixed_size, fixed_pos;
#endif
extern conky::vec2i text_start;  /* text start position in window */
extern conky::vec2i text_offset; /* offset for start position */
extern conky::vec2i
    text_size; /* initially 1 so no zero-sized window is created */
extern double current_update_time, next_update_time, last_update_time;
void update_text();
extern int need_to_update;
int get_border_total();
extern conky::range_config_setting<int> maximum_width;
extern Colour current_color;

/* set from the main loop's signal handler; used to request a clean shutdown
 * when the compositor closes our shell surface. */
extern volatile sig_atomic_t g_sigterm_pending;

/* for pango_fonts */
struct pango_font {
  PangoFontDescription *desc;

  struct {
    uint32_t ascent;
    uint32_t descent;
  } metrics;
  int font_alpha;

  pango_font() : desc(nullptr), metrics({0, 0}), font_alpha(0xffff) {}
};

static std::vector<pango_font> pango_fonts; /* indexed by selected_font */

static void wayland_create_window();

static void wayland_create_window() {
  // Load before setup: setup_fonts() forwards set_font(0), which warns (or
  // asserts in debug) when the backend cache is still empty.
  load_fonts(utf8_mode.get(*state));
  setup_fonts();
  update_text_area(); /* to position text/window on screen */

  selected_font = 0;
  update_text_area(); /* to get initial size of the window */
}

namespace conky {

namespace {
struct wayland_probe_state {
  bool xdg_shell = false;
  bool layer_shell = false;
  bool synchronized = false;
  wl_callback *sync = nullptr;
};

void probe_global(void *data, wl_registry *registry, uint32_t name,
                  const char *interface, uint32_t version) {
  auto *state = static_cast<wayland_probe_state *>(data);
  if (strcmp(interface, "xdg_wm_base") == 0) { state->xdg_shell = true; }
  if (strcmp(interface, "zwlr_layer_shell_v1") == 0) {
    state->layer_shell = true;
  }
}

void probe_global_remove(void *, wl_registry *, uint32_t) {}

void probe_sync_done(void *data, wl_callback *callback, uint32_t serial) {
  auto *state = static_cast<wayland_probe_state *>(data);
  state->synchronized = true;
  wl_callback_destroy(callback);
  state->sync = nullptr;
}

const wl_registry_listener probe_registry_listener = {probe_global,
                                                      probe_global_remove};
const wl_callback_listener probe_callback_listener = {probe_sync_done};

}  // namespace

wayland_capability_probe probe_wayland_capabilities(std::string_view display) {
  wayland_capability_probe result;
  std::string display_string(display);
  auto spec = parse_wayland_display(display_string);
  wl_display *display_connection = wl_display_connect(
      spec.socket_name.empty() ? nullptr : spec.socket_name.c_str());
  if (display_connection == nullptr) {
    result.error = strerror(errno);
    return result;
  }

  wayland_probe_state state;
  wl_registry *registry = wl_display_get_registry(display_connection);
  if (registry == nullptr ||
      wl_registry_add_listener(registry, &probe_registry_listener, &state) <
          0) {
    result.error = "could not create Wayland registry";
  } else {
    state.sync = wl_display_sync(display_connection);
    if (state.sync == nullptr ||
        wl_callback_add_listener(state.sync, &probe_callback_listener, &state) <
            0) {
      result.error = "could not synchronize Wayland registry";
    } else {
      constexpr auto timeout = std::chrono::milliseconds(1200);
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      while (!state.synchronized) {
        while (wl_display_prepare_read(display_connection) != 0) {
          if (wl_display_dispatch_pending(display_connection) < 0) {
            result.error = strerror(errno);
            break;
          }
        }
        if (state.synchronized) {
          wl_display_cancel_read(display_connection);
          break;
        }
        if (!result.error.empty()) { break; }
        const bool flush_pending = wl_display_flush(display_connection) < 0;
        if (flush_pending && errno != EAGAIN) {
          wl_display_cancel_read(display_connection);
          result.error = strerror(errno);
          break;
        }

        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0) {
          wl_display_cancel_read(display_connection);
          result.error = "Wayland registry probe timed out";
          break;
        }
        const short events = flush_pending ? POLLIN | POLLOUT : POLLIN;
        pollfd fd{wl_display_get_fd(display_connection), events, 0};
        const int ready = poll(&fd, 1, static_cast<int>(remaining.count()));
        if (ready <= 0) {
          const int error = errno;
          wl_display_cancel_read(display_connection);
          if (ready < 0 && error == EINTR) { continue; }
          result.error =
              ready == 0 ? "Wayland registry probe timed out" : strerror(error);
          break;
        }
        if (!(fd.revents & (POLLIN | POLLHUP | POLLERR))) {
          wl_display_cancel_read(display_connection);
          if (fd.revents & POLLNVAL) {
            result.error = "invalid Wayland connection";
            break;
          }
          continue;  // Socket is writable; retry the pending flush.
        }
        if (wl_display_read_events(display_connection) < 0) {
          result.error = strerror(errno);
          break;
        }
        if (wl_display_dispatch_pending(display_connection) < 0) {
          result.error = strerror(errno);
          break;
        }
      }
    }
  }

  if (state.sync != nullptr) { wl_callback_destroy(state.sync); }
  if (registry != nullptr) { wl_registry_destroy(registry); }
  wl_display_disconnect(display_connection);
  result.complete = state.synchronized && result.error.empty();
  result.xdg_shell = state.xdg_shell;
  result.layer_shell = state.layer_shell;
  return result;
}
namespace {
conky::display_output_wayland wayland_output;
}  // namespace

display_output_wayland::display_output_wayland()
    : display_output_base("wayland", output_t::WAYLAND) {
  is_graphical = true;
}

static int epoll_fd = -1;
static epoll_event ep[1];

struct window;
static window *global_window;
static wl_display *global_display;

struct wayland_connection;
static std::unique_ptr<wayland_connection> active_connection,
    pending_connection;

struct window {
  wayland_connection *connection;
  rect<size_t> rectangle;
  wl_shm *shm;
  wl_surface *surface;
  /// @brief Shell role (layer-shell or xdg-shell) bound to @ref surface.
  std::unique_ptr<conky::shell_surface> shell;
  /// @brief Surface viewport mapping the device-pixel buffer onto the logical
  /// surface size; null when the compositor lacks wp_viewporter.
  wp_viewport *viewport = nullptr;
  /// @brief Object reporting the compositor's preferred fractional scale; null
  /// when the compositor lacks wp_fractional_scale_v1.
  wp_fractional_scale_v1 *fractional_scale = nullptr;
  bool has_preferred_scale = false;
  bool surface_closed = false;
  bool needs_first_frame = false;
  /// @brief Logical-to-device scale factor currently applied to the buffers.
  ///
  /// Fractional when the compositor supports wp_fractional_scale_v1, otherwise
  /// the integer wl_output.scale.
  float scale = 1.0f;
  /// @brief Scale most recently advertised by the compositor.
  ///
  /// Updated asynchronously by the scale listeners and copied into @ref scale
  /// when the window is reallocated (see window_resize).
  float pending_scale = 1.0f;
  /// @brief Outputs the surface is currently mapped onto (from
  /// wl_surface.enter/leave), used for integer scaling when
  /// wp_fractional_scale_v1 is unavailable.
  std::vector<wl_output *> entered_outputs;
  int current_buffer;
  /// @brief Consecutive frames dropped because the compositor held both
  /// buffers (see window_commit_buffer).
  int skipped_frames = 0;
  /// @brief Consecutive commits where the other buffer's release never came
  /// (see window_commit_buffer).
  int missed_releases = 0;
  std::shared_ptr<cairo_surface_t> shm_surface[2];
  std::unique_ptr<uint8_t[]> private_buffer;
  std::shared_ptr<cairo_surface_t> cairo_surface;
  std::shared_ptr<cairo_t> cr;
  PangoLayout *layout;
  PangoContext *pango_context;
};

struct wayland_output_info {
  wayland_connection *connection;
  uint32_t registry_name = 0;
  wl_output *output = nullptr;
  zxdg_output_v1 *xdg_output = nullptr;
  std::string name;
  std::string description;
  wayland_output_geometry geometry;
  std::optional<vec2i> pending_logical_position;
  std::optional<vec2i> pending_logical_size;
  bool ready = false;
  bool unavailable = false;
};

// Registry callbacks receive this connection explicitly, including while a
// candidate's unbuffered surface is being configured alongside the live one.
struct wayland_connection {
  wl_display *display = nullptr;
  int epoll = -1;
  wl_registry *registry = nullptr;
  wl_compositor *compositor = nullptr;
  wl_shm *shm = nullptr;
  wl_seat *seat = nullptr;
  wl_pointer *pointer = nullptr;
  window *view = nullptr;
  bool closed = false;
  std::vector<std::unique_ptr<wayland_output_info>> outputs;
  wayland_output_info *selected_output = nullptr;
  std::string output_selector;
  std::string preferred_output_name;
  bool update_outputs = true;
  bool use_layer_shell = false;
  zxdg_output_manager_v1 *xdg_output_manager = nullptr;
  xdg_wm_base *shell = nullptr;
  zwlr_layer_shell_v1 *layer_shell = nullptr;
  wp_viewporter *viewporter = nullptr;
  wp_fractional_scale_manager_v1 *fractional_scale_manager = nullptr;

  ~wayland_connection();
};

static void xdg_wm_base_ping(void *data, xdg_wm_base *shell, uint32_t serial) {
  xdg_wm_base_pong(shell, serial);
}

static const xdg_wm_base_listener xdg_wm_base_listener = {
    /*.ping =*/&xdg_wm_base_ping,
};

static void output_geometry(void *data, wl_output *wl_output, int32_t x,
                            int32_t y, int32_t physical_width,
                            int32_t physical_height, int32_t subpixel,
                            const char *make, const char *model,
                            int32_t transform) {
  auto &info = *static_cast<wayland_output_info *>(data);
  info.geometry.position = vec2i(x, y);
  info.geometry.swaps_axes = (transform & 1) != 0;
}

static void output_mode(void *data, wl_output *wl_output, uint32_t flags,
                        int32_t width, int32_t height, int32_t refresh) {
  if ((flags & WL_OUTPUT_MODE_CURRENT) == 0) { return; }
  auto &info = *static_cast<wayland_output_info *>(data);
  info.geometry.mode_pixels = vec2i(width, height);
  // wl_output v1 has no done event.
  if (wl_output_get_version(wl_output) == 1) {
    info.ready = true;
    info.connection->update_outputs = true;
  }
}

#ifdef WL_OUTPUT_DONE_SINCE_VERSION
static void output_done(void *data, wl_output *wl_output) {
  auto &info = *static_cast<wayland_output_info *>(data);
  info.ready = true;
  info.connection->update_outputs = true;
}
#endif

static wayland_output_info *find_output_info(
    const wayland_connection &connection, wl_output *output) {
  for (auto &info : connection.outputs) {
    if (info && info->output == output) { return info.get(); }
  }
  return nullptr;
}

static bool output_available(const wayland_output_info &info) {
  return info.ready && !info.unavailable;
}

static void update_window_output_scale(window *win) {
  if (win->has_preferred_scale) { return; }
  int scale = 1;
  if (win->connection->selected_output != nullptr) {
    scale = win->connection->selected_output->geometry.scale;
  } else {
    for (auto *output : win->entered_outputs) {
      if (const auto *info = find_output_info(*win->connection, output)) {
        scale = std::max(scale, info->geometry.scale);
      }
    }
  }
  win->pending_scale = static_cast<float>(scale);
}

static void surface_enter(void *data, wl_surface *surface, wl_output *output) {
  auto *win = static_cast<window *>(data);
  if (win == nullptr || output == nullptr) { return; }
  if (std::find(win->entered_outputs.begin(), win->entered_outputs.end(),
                output) == win->entered_outputs.end()) {
    win->entered_outputs.push_back(output);
  }
  win->connection->update_outputs = true;
}

static void surface_leave(void *data, wl_surface *surface, wl_output *output) {
  auto *win = static_cast<window *>(data);
  if (win == nullptr || output == nullptr) { return; }
  auto &entered = win->entered_outputs;
  entered.erase(std::remove(entered.begin(), entered.end(), output),
                entered.end());
  win->connection->update_outputs = true;
}

static const wl_surface_listener surface_listener = {
    /*.enter =*/&surface_enter,
    /*.leave =*/&surface_leave,
};

#ifdef WL_OUTPUT_SCALE_SINCE_VERSION
static void output_scale(void *data, wl_output *wl_output, int32_t factor) {
  static_cast<wayland_output_info *>(data)->geometry.scale = factor;
}
#endif

#ifdef WL_OUTPUT_NAME_SINCE_VERSION
static void output_name(void *data, wl_output *wl_output, const char *name) {
  auto *info = static_cast<wayland_output_info *>(data);
  if (info != nullptr) { info->name = name != nullptr ? name : ""; }
}
#endif

#ifdef WL_OUTPUT_DESCRIPTION_SINCE_VERSION
static void output_description(void *data, wl_output *wl_output,
                               const char *description) {
  auto *info = static_cast<wayland_output_info *>(data);
  if (info != nullptr) {
    info->description = description != nullptr ? description : "";
  }
}
#endif

static const wl_output_listener output_listener = {
    /*.geometry =*/output_geometry,
    /*.mode =*/output_mode,
#ifdef WL_OUTPUT_DONE_SINCE_VERSION
    /*.done =*/output_done,
#endif
#ifdef WL_OUTPUT_SCALE_SINCE_VERSION
    /*.scale =*/&output_scale,
#endif
#ifdef WL_OUTPUT_NAME_SINCE_VERSION
    /*.name =*/&output_name,
#endif
#ifdef WL_OUTPUT_DESCRIPTION_SINCE_VERSION
    /*.description =*/&output_description,
#endif
};

static void logical_output_position(void *data, zxdg_output_v1 *, int32_t x,
                                    int32_t y) {
  static_cast<wayland_output_info *>(data)->pending_logical_position =
      vec2i(x, y);
}

static void logical_output_size(void *data, zxdg_output_v1 *, int32_t width,
                                int32_t height) {
  static_cast<wayland_output_info *>(data)->pending_logical_size =
      vec2i(width, height);
}

static void logical_output_done(void *data, zxdg_output_v1 *) {
  auto &info = *static_cast<wayland_output_info *>(data);
  info.geometry.logical_position = info.pending_logical_position;
  info.geometry.logical_size = info.pending_logical_size;
  info.connection->update_outputs = true;
}

static void logical_output_name(void *data, zxdg_output_v1 *,
                                const char *name) {
  auto &info = *static_cast<wayland_output_info *>(data);
  if (info.name.empty()) { info.name = name; }
}

static void logical_output_description(void *data, zxdg_output_v1 *,
                                       const char *description) {
  auto &info = *static_cast<wayland_output_info *>(data);
  if (info.description.empty()) { info.description = description; }
}

static const zxdg_output_v1_listener logical_output_listener = {
    logical_output_position, logical_output_size, logical_output_done,
    logical_output_name, logical_output_description};

static void bind_logical_output(wayland_output_info &info) {
  auto &wl_globals = *info.connection;
  if (wl_globals.xdg_output_manager == nullptr) { return; }
  info.xdg_output = zxdg_output_manager_v1_get_xdg_output(
      wl_globals.xdg_output_manager, info.output);
  zxdg_output_v1_add_listener(info.xdg_output, &logical_output_listener, &info);
}

static void fractional_scale_preferred(void *data,
                                       wp_fractional_scale_v1 *fractional_scale,
                                       uint32_t scale) {
  // scale is expressed in 1/120ths of the logical pixel size.
  auto *win = static_cast<window *>(data);
  win->has_preferred_scale = true;
  win->pending_scale = static_cast<float>(scale) / 120.0f;
  if (win->connection == active_connection.get()) { need_to_update = 1; }
  LOG_TRACE("received fractional scale event: {}/120", scale);
}

static const wp_fractional_scale_v1_listener fractional_scale_listener = {
    /*.preferred_scale =*/&fractional_scale_preferred};

#ifdef BUILD_MOUSE_EVENTS
extern const wl_seat_listener seat_listener;
#endif /* BUILD_MOUSE_EVENTS */

void registry_handle_global(void *data, wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
  auto &wl_globals = *static_cast<wayland_connection *>(data);
  if (strcmp(interface, "wl_compositor") == 0) {
    wl_globals.compositor = static_cast<wl_compositor *>(wl_registry_bind(
        registry, name, &wl_compositor_interface, std::min(version, 3u)));
  } else if (strcmp(interface, "wl_shm") == 0) {
    wl_globals.shm = static_cast<wl_shm *>(
        wl_registry_bind(registry, name, &wl_shm_interface, 1));
  } else if (strcmp(interface, "wl_seat") == 0) {
    wl_globals.seat = static_cast<wl_seat *>(
        wl_registry_bind(registry, name, &wl_seat_interface, 1));
#ifdef BUILD_MOUSE_EVENTS
    if (wl_globals.seat) {
      wl_seat_add_listener(wl_globals.seat, &seat_listener, data);
    }
#endif /* BUILD_MOUSE_EVENTS */
  } else if (strcmp(interface, "wl_output") == 0) {
    constexpr uint32_t max_output_version =
#ifdef WL_OUTPUT_DESCRIPTION_SINCE_VERSION
        WL_OUTPUT_DESCRIPTION_SINCE_VERSION;
#elif defined(WL_OUTPUT_NAME_SINCE_VERSION)
        WL_OUTPUT_NAME_SINCE_VERSION;
#elif defined(WL_OUTPUT_SCALE_SINCE_VERSION)
        WL_OUTPUT_SCALE_SINCE_VERSION;
#else
        1;
#endif
    uint32_t bind_version = std::min(version, max_output_version);
    auto info = std::make_unique<wayland_output_info>();
    info->connection = &wl_globals;
    info->registry_name = name;
    info->output = static_cast<wl_output *>(
        wl_registry_bind(registry, name, &wl_output_interface, bind_version));
    if (!info->output) { return; }
    wl_output_add_listener(info->output, &output_listener, info.get());
    bind_logical_output(*info);
    wl_globals.outputs.push_back(std::move(info));
  } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
    // Version 2 supplies output identity and keeps its own done event, even
    // when the compositor advertises an older wl_output.
    wl_globals.xdg_output_manager = static_cast<zxdg_output_manager_v1 *>(
        wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface,
                         std::min(version, 2u)));
    for (auto &info : wl_globals.outputs) { bind_logical_output(*info); }
  } else if (strcmp(interface, "xdg_wm_base") == 0) {
    wl_globals.shell = static_cast<xdg_wm_base *>(
        wl_registry_bind(registry, name, &xdg_wm_base_interface, 1));
    if (wl_globals.shell) {
      xdg_wm_base_add_listener(wl_globals.shell, &xdg_wm_base_listener,
                               nullptr);
    }
  } else if (strcmp(interface, "zwlr_layer_shell_v1") == 0) {
    wl_globals.layer_shell = static_cast<zwlr_layer_shell_v1 *>(
        wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1));
  } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
    wl_globals.viewporter = static_cast<wp_viewporter *>(
        wl_registry_bind(registry, name, &wp_viewporter_interface, 1));
  } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) ==
             0) {
    wl_globals.fractional_scale_manager =
        static_cast<wp_fractional_scale_manager_v1 *>(wl_registry_bind(
            registry, name, &wp_fractional_scale_manager_v1_interface, 1));
  }
}

static void destroy_wayland_output(const wayland_output_info &info) {
  if (info.xdg_output != nullptr) { zxdg_output_v1_destroy(info.xdg_output); }
  auto *output = info.output;
#ifdef WL_OUTPUT_RELEASE_SINCE_VERSION
  if (wl_output_get_version(output) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
    wl_output_release(output);
    return;
  }
#endif
  wl_output_destroy(output);
}

void registry_handle_global_remove(void *data, wl_registry *registry,
                                   uint32_t name) {
  auto &wl_globals = *static_cast<wayland_connection *>(data);
  auto &outputs = wl_globals.outputs;
  for (auto it = outputs.begin(); it != outputs.end(); ++it) {
    if ((*it)->registry_name == name) {
      wl_output *removed = (*it)->output;
      if (wl_globals.selected_output == it->get()) {
        wl_globals.selected_output = nullptr;
        if (wl_globals.view) { wl_globals.view->surface_closed = true; }
      }
      if (wl_globals.view != nullptr && removed != nullptr) {
        auto &entered = wl_globals.view->entered_outputs;
        entered.erase(std::remove(entered.begin(), entered.end(), removed),
                      entered.end());
      }
      destroy_wayland_output(**it);
      outputs.erase(it);
      wl_globals.update_outputs = true;
      break;
    }
  }
}

static const wl_registry_listener registry_listener = {
    registry_handle_global, registry_handle_global_remove};

static window *window_create(wayland_connection &connection);
static bool window_create_surface(window *win);
static void window_destroy_surface(window *win);

void window_resize(window *window, int width, int height);

static bool window_allocate_buffer(window *window);

void window_destroy(window *window);

void window_commit_buffer(window *window);

void window_get_width_height(window *window, int *w, int *h);

// Layer surfaces are passive unless Conky has a Lua mouse hook. Leave
// toplevels alone so the compositor can still focus and move them.
static bool layer_surface_needs_input([[maybe_unused]] lua::state &config) {
#ifdef BUILD_MOUSE_EVENTS
  return !conky::lua_mouse_hook.get(config).empty();
#else
  return false;
#endif
}

/// @brief Maps the configured `own_window_type` and `own_window_hints` onto a
/// wlr-layer-shell layer.
///
/// Explicit `above`/`below` hints take precedence and pick the top/bottom
/// layer. Otherwise the window type decides: desktop widgets sit on the
/// background, docks below regular windows, and panels above them; everything
/// else keeps the historical bottom layer.
static zwlr_layer_shell_v1_layer layer_for_window(lua::state &config) {
  uint16_t hints = own_window_hints.get(config);
  if (TEST_HINT(hints, window_hints::ABOVE)) {
    return ZWLR_LAYER_SHELL_V1_LAYER_TOP;
  }
  if (TEST_HINT(hints, window_hints::BELOW)) {
    return ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM;
  }
  switch (own_window_type.get(config)) {
    case window_type::DESKTOP:
      return ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND;
    case window_type::PANEL:
      return ZWLR_LAYER_SHELL_V1_LAYER_TOP;
    case window_type::DOCK:
    case window_type::NORMAL:
    case window_type::UTILITY:
    default:
      return ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM;
  }
}

/// @brief Updates the shell surface anchoring and reserved space (struts).
///
/// Docks and panels reserve a strip along a screen edge so other surfaces
/// (e.g. maximized windows) don't overlap them; other window types anchor
/// where they're aligned and reserve nothing.
///
/// @param window window whose shell surface should be updated
/// @param width current window width in surface-local pixels
/// @param height current window height in surface-local pixels
static void window_update_struts(window *window, int width, int height) {
  if (!window->shell->supports_struts()) { return; }

  LOG_DEBUG("defining struts");

  alignment text_align = text_alignment.get(*state);
  axis_align valign = vertical_alignment(text_align);
  axis_align halign = horizontal_alignment(text_align);

  window_type type = own_window_type.get(*state);
  bool reserve_space = type == window_type::DOCK || type == window_type::PANEL;

  conky::screen_edge edge = conky::screen_edge::NONE;
  int exclusive_zone = 0;

  if (reserve_space) {
    // Reservation only works against a single edge, so collapse the alignment
    // to one dominant edge and reserve the perpendicular size (plus margin).
    if (valign == axis_align::START) {
      edge = conky::screen_edge::TOP;
      exclusive_zone = height + gap_y.get(*state);
    } else if (valign == axis_align::END) {
      edge = conky::screen_edge::BOTTOM;
      exclusive_zone = height + gap_y.get(*state);
    } else if (halign == axis_align::START) {
      edge = conky::screen_edge::LEFT;
      exclusive_zone = width + gap_x.get(*state);
    } else if (halign == axis_align::END) {
      edge = conky::screen_edge::RIGHT;
      exclusive_zone = width + gap_x.get(*state);
    }
    // A fully centered (mm) dock/panel has no edge to reserve against, so the
    // exclusive zone stays zero.
  } else {
    // Normal windows anchor exactly where they're aligned.
    edge = static_cast<conky::screen_edge>(*text_align);
    // Desktop widgets behave like wallpapers and ignore exclusive zones.
    if (type == window_type::DESKTOP) { exclusive_zone = -1; }
  }

  window->shell->reserve_space(edge, exclusive_zone, gap_x.get(*state),
                               gap_y.get(*state));
}

#ifdef BUILD_MOUSE_EVENTS
static std::map<wl_pointer *, vec2<size_t>> last_known_positions{};

static void on_pointer_enter(void *data, wl_pointer *pointer,
                             std::uint32_t serial, wl_surface *surface,
                             wl_fixed_t surface_x, wl_fixed_t surface_y) {
  if (data != active_connection.get()) { return; }
  auto *w = global_window;
  if (w == nullptr) { return; }

  auto pos =
      vec2d(wl_fixed_to_double(surface_x), wl_fixed_to_double(surface_y));
  last_known_positions[pointer] = pos;
  auto pos_abs = w->rectangle.pos() + pos;

  mouse_crossing_event event{mouse_event_t::AREA_ENTER, pos, pos_abs};
  llua_mouse_hook(event);
}

static void on_pointer_leave(void *data, wl_pointer *pointer,
                             std::uint32_t serial, wl_surface *surface) {
  if (data != active_connection.get()) { return; }
  auto *w = global_window;
  if (w == nullptr) { return; }

  auto pos = last_known_positions[pointer];
  auto pos_abs = w->rectangle.pos() + pos;

  mouse_crossing_event event{mouse_event_t::AREA_LEAVE, pos, pos_abs};
  llua_mouse_hook(event);
}

static void on_pointer_motion(void *data, wl_pointer *pointer,
                              std::uint32_t _time, wl_fixed_t surface_x,
                              wl_fixed_t surface_y) {
  if (data != active_connection.get()) { return; }
  auto *w = global_window;
  if (w == nullptr) { return; }

  auto pos =
      vec2d(wl_fixed_to_double(surface_x), wl_fixed_to_double(surface_y));
  last_known_positions[pointer] = pos;
  auto pos_abs = w->rectangle.pos() + pos;

  mouse_move_event event{pos, pos_abs};
  llua_mouse_hook(event);
}

static void on_pointer_button(void *data, wl_pointer *pointer,
                              std::uint32_t serial, std::uint32_t time,
                              std::uint32_t button, std::uint32_t state) {
  if (data != active_connection.get()) { return; }
  auto *w = global_window;
  if (w == nullptr) { return; }

  auto pos = last_known_positions[pointer];
  auto pos_abs = w->rectangle.pos() + pos;

  mouse_button_event event{
      mouse_event_t::RELEASE,
      pos,
      pos_abs,
      static_cast<mouse_button_t>(button),
  };

  switch (static_cast<wl_pointer_button_state>(state)) {
    case WL_POINTER_BUTTON_STATE_RELEASED:
      // pass; default is MOUSE_RELEASE
      break;
    case WL_POINTER_BUTTON_STATE_PRESSED:
      event.type = mouse_event_t::PRESS;
      break;
    default:
      return;
  }
  llua_mouse_hook(event);
}

void on_pointer_axis(void *data, wl_pointer *pointer, std::uint32_t time,
                     std::uint32_t axis, wl_fixed_t value) {
  if (value == 0 || data != active_connection.get()) { return; }

  auto *w = global_window;
  if (w == nullptr) { return; }

  auto pos = last_known_positions[pointer];
  auto pos_abs = w->rectangle.pos() + pos;

  mouse_scroll_event event{
      pos,
      pos_abs,
      scroll_direction_t::UP,
  };

  switch (static_cast<wl_pointer_axis>(axis)) {
    case WL_POINTER_AXIS_VERTICAL_SCROLL:
      event.direction =
          value > 0 ? scroll_direction_t::DOWN : scroll_direction_t::UP;
      break;
    case WL_POINTER_AXIS_HORIZONTAL_SCROLL:
      event.direction =
          value > 0 ? scroll_direction_t::RIGHT : scroll_direction_t::LEFT;
      break;
    default:
      return;
  }
  llua_mouse_hook(event);
}

static const wl_pointer_listener pointer_listener = {
    .enter = on_pointer_enter,
    .leave = on_pointer_leave,
    .motion = on_pointer_motion,
    .button = on_pointer_button,
    .axis = on_pointer_axis,
};

static void seat_capability_listener(void *data, wl_seat *seat,
                                     uint32_t capability_int) {
  auto &wl_globals = *static_cast<wayland_connection *>(data);
  wl_seat_capability capabilities =
      static_cast<wl_seat_capability>(capability_int);
  if (wl_globals.seat == seat) {
    bool has_pointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) > 0;
    if (has_pointer && wl_globals.pointer == nullptr) {
      wl_globals.pointer = wl_seat_get_pointer(seat);

      if (wl_globals.pointer) {
        wl_pointer_add_listener(wl_globals.pointer, &pointer_listener, data);
      }
    } else if (!has_pointer && wl_globals.pointer != nullptr) {
      last_known_positions.erase(wl_globals.pointer);
      wl_pointer_destroy(wl_globals.pointer);
      wl_globals.pointer = nullptr;
    }
  }
}
static void seat_name_listener(void *data, wl_seat *wl_seat, const char *name) {
}

const wl_seat_listener seat_listener = {
    .capabilities = seat_capability_listener,
    .name = seat_name_listener,
};
#endif /* BUILD_MOUSE_EVENTS */

wayland_connection::~wayland_connection() {
  if (view) { window_destroy(view); }
  for (const auto &info : outputs) { destroy_wayland_output(*info); }
  if (xdg_output_manager) {
    zxdg_output_manager_v1_destroy(xdg_output_manager);
  }
#ifdef BUILD_MOUSE_EVENTS
  if (pointer) {
    last_known_positions.erase(pointer);
    wl_pointer_destroy(pointer);
  }
#endif
  if (seat) { wl_seat_destroy(seat); }
  if (fractional_scale_manager) {
    wp_fractional_scale_manager_v1_destroy(fractional_scale_manager);
  }
  if (viewporter) { wp_viewporter_destroy(viewporter); }
  if (layer_shell) { zwlr_layer_shell_v1_destroy(layer_shell); }
  if (shell) { xdg_wm_base_destroy(shell); }
  if (shm) { wl_shm_destroy(shm); }
  if (compositor) { wl_compositor_destroy(compositor); }
  if (registry) { wl_registry_destroy(registry); }
  if (display) { wl_display_disconnect(display); }
  if (epoll >= 0) { close(epoll); }
}

// A dead or wedged compositor must not leave the old runtime stuck waiting
// for a candidate. Only dispatch callbacks owned by the candidate here.
template <typename Done>
static bool wait_for_setup(wl_display *display, Done done) {
  using namespace std::chrono;
  const auto deadline = steady_clock::now() + seconds(2);
  while (!done()) {
    if (steady_clock::now() >= deadline) { return false; }
    if (wl_display_dispatch_pending(display) < 0) { return false; }
    if (done()) { break; }
    if (wl_display_prepare_read(display) != 0) { continue; }
    pollfd fd{wl_display_get_fd(display), POLLIN, 0};
    if (wl_display_flush(display) < 0) {
      if (errno != EAGAIN) {
        wl_display_cancel_read(display);
        return false;
      }
      fd.events |= POLLOUT;
    }
    const auto left =
        std::chrono::ceil<milliseconds>(deadline - steady_clock::now()).count();
    const auto ready = left > 0 ? poll(&fd, 1, static_cast<int>(left)) : 0;
    if (ready > 0 && (fd.revents & POLLIN) &&
        !(fd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
      if (wl_display_read_events(display) < 0) { return false; }
      continue;
    }
    wl_display_cancel_read(display);
    if (ready > 0 && !(fd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
      continue;
    }
    if (ready < 0 && errno == EINTR) { continue; }
    return false;
  }
  return wl_display_get_error(display) == 0;
}

static bool sync_setup(wl_display *display) {
  auto *callback = wl_display_sync(display);
  if (!callback) { return false; }
  static constexpr wl_callback_listener listener{
      [](void *data, wl_callback *, uint32_t) {
        *static_cast<bool *>(data) = true;
      }};
  bool done = false;
  wl_callback_add_listener(callback, &listener, &done);
  const bool result = wait_for_setup(display, [&] { return done; });
  wl_callback_destroy(callback);
  return result;
}

static wayland_output_info *find_target_output(wayland_connection &wl_globals) {
  if (!wl_globals.preferred_output_name.empty()) {
    for (const auto &info : wl_globals.outputs) {
      if (output_available(*info) &&
          info->name == wl_globals.preferred_output_name) {
        return info.get();
      }
    }
  } else if (auto idx = select_wayland_output(wl_globals.outputs,
                                              wl_globals.output_selector)) {
    const auto &info = wl_globals.outputs[*idx];
    if (output_available(*info)) {
      // Remember the connector, even if selected by description or index.
      wl_globals.preferred_output_name = info->name;
      return info.get();
    }
  }
  return nullptr;
}

static bool mount_layer_surface(window *win, wayland_output_info *target,
                                lua::state &config) {
  auto &wl_globals = *win->connection;
  if (!window_create_surface(win)) {
    window_destroy_surface(win);
    return false;
  }
  const std::string namespace_str = own_window_namespace.get(config);
  win->shell = conky::create_shell_surface<conky::layer_shell_surface>({
      [win] {
        auto &wl_globals = *win->connection;
        // A layer surface's output cannot be changed. Defer replacing it:
        // this callback can run while a draw is waiting for a buffer release.
        if (wl_globals.selected_output != nullptr) {
          wl_globals.selected_output->unavailable = true;
        }
        win->surface_closed = true;
        if (&wl_globals != active_connection.get()) {
          wl_globals.closed = true;
        }
      },
      win->surface,
      wl_globals.layer_shell,
      target != nullptr ? target->output : nullptr,
      static_cast<uint32_t>(layer_for_window(config)),
      namespace_str.c_str(),
  });
  if (!win->shell->valid()) {
    window_destroy_surface(win);
    return false;
  }
  win->shell->set_size(win->rectangle.width(), win->rectangle.height());
  if (win->connection == active_connection.get()) {
    window_update_struts(win, win->rectangle.width(), win->rectangle.height());
  }
  if (!layer_surface_needs_input(config)) {
    // A null region means the default (infinite) input region, not empty.
    if (auto *region = wl_compositor_create_region(wl_globals.compositor)) {
      wl_surface_set_input_region(win->surface, region);
      wl_region_destroy(region);
    } else {
      LOG_WARNING("Wayland: could not create an empty input region");
    }
  }
  wl_surface_commit(win->surface);
  return true;
}

static void sync_window_outputs(window *win) {
  auto &wl_globals = *win->connection;
  const bool outputs_changed = std::exchange(wl_globals.update_outputs, false);
  if (outputs_changed || win->surface_closed) {
    const wayland_output_info *fallback = nullptr;
    for (const auto &info : wl_globals.outputs) {
      if (output_available(*info)) {
        fallback = info.get();
        break;
      }
    }
    if (wl_globals.use_layer_shell) {
      auto *target = find_target_output(wl_globals);
      if (win->surface_closed || target != wl_globals.selected_output) {
        window_destroy_surface(win);
      }
      // If the compositor closes an unbound surface without any output
      // change, wait for one instead of repeatedly asking it for a layer.
      const bool retry =
          outputs_changed || wl_globals.selected_output != nullptr;
      wl_globals.selected_output = target;
      if (win->surface == nullptr && fallback != nullptr && retry) {
        mount_layer_surface(win, target, *state);
      }
    }
    const auto *area = wl_globals.selected_output;
    for (auto *output : win->entered_outputs) {
      if (area != nullptr) { break; }
      if (auto *info = find_output_info(wl_globals, output);
          info != nullptr && output_available(*info)) {
        area = info;
      }
    }
    if (area == nullptr) { area = fallback; }
    workarea = area != nullptr
                   ? area->geometry.bounds()
                   : absolute_rect<int>(vec2i::Zero(), vec2i::Zero());
    update_window_output_scale(win);
    need_to_update = 1;
  }
  if (win->needs_first_frame && win->shell && win->shell->configured()) {
    need_to_update = 1;
  }
}

static std::unique_ptr<wayland_connection> prepare_wayland(lua::state &config,
                                                           bool startup) {
  auto candidate = std::make_unique<wayland_connection>();
  auto &wl_globals = *candidate;
  auto disp_spec = parse_wayland_display(display_name.get(config));
  const char *socket =
      disp_spec.socket_name.empty() ? nullptr : disp_spec.socket_name.c_str();
  wl_globals.display = wl_display_connect(socket);
  if (!wl_globals.display) {
    LOG_ERROR("cannot connect to Wayland display '{}': {}",
              socket ? socket : "(default)", strerror(errno));
    return nullptr;
  }

  wl_globals.registry = wl_display_get_registry(wl_globals.display);
  if (!wl_globals.registry ||
      wl_registry_add_listener(wl_globals.registry, &registry_listener,
                               &wl_globals) < 0 ||
      !sync_setup(wl_globals.display) || !sync_setup(wl_globals.display) ||
      !wl_globals.compositor || !wl_globals.shm) {
    LOG_ERROR("Wayland display did not provide a compositor and shared memory");
    return nullptr;
  }

  // An own_window of normal/utility type becomes a regular compositor-managed
  // toplevel; everything else (desktop/dock/panel, or no own_window) mounts as
  // a layer surface, falling back to an xdg toplevel when the compositor lacks
  // wlr-layer-shell. own_window_hints that only a layer surface can satisfy
  // (below/above/sticky) also force the layer path.
  window_type type = own_window_type.get(config);
  uint16_t hints = own_window_hints.get(config);
  bool ordinary_role =
      type == window_type::NORMAL || type == window_type::UTILITY;
  bool force_layer_stacking = TEST_HINT(hints, window_hints::BELOW) ||
                              TEST_HINT(hints, window_hints::ABOVE);
  bool force_layer_sticky = TEST_HINT(hints, window_hints::STICKY);
  auto shell_policy = conky::choose_wayland_shell(
      own_window.get(config),
      ordinary_role
          ? (type == window_type::NORMAL ? conky::wayland_window_role::NORMAL
                                         : conky::wayland_window_role::UTILITY)
          : conky::wayland_window_role::POSITIONED,
      force_layer_stacking, force_layer_sticky,
      wl_globals.layer_shell != nullptr, wl_globals.shell != nullptr);
  bool use_layer_shell = shell_policy.shell == conky::wayland_shell::LAYER;

  if (shell_policy.shell == conky::wayland_shell::UNAVAILABLE) {
    if (wl_globals.layer_shell != nullptr) {
      LOG_WARNING(
          "Wayland: xdg-shell is unavailable for the configured toplevel role");
    } else {
      LOG_WARNING(
          "Wayland: neither xdg-shell nor wlr-layer-shell is available");
    }
    return nullptr;
  }

  wl_globals.use_layer_shell = use_layer_shell;
  if (!disp_spec.output_selector.empty()) {
    if (!use_layer_shell) {
      LOG_WARNING(
          "Wayland: display output '{}' ignored because xdg-shell toplevels "
          "cannot target a specific output (requires wlr-layer-shell)",
          disp_spec.output_selector);
    } else {
      wl_globals.output_selector = std::move(disp_spec.output_selector);
    }
  }
  if (!wl_globals.output_selector.empty()) {
    if (auto *target = find_target_output(wl_globals)) {
      LOG_DEBUG("Wayland: selected output '{}' ({})", target->name,
                target->description);
    } else {
      std::string available;
      for (size_t i = 0; i < wl_globals.outputs.size(); ++i) {
        if (i > 0) { available += ", "; }
        available +=
            std::to_string(i) + ": '" + wl_globals.outputs[i]->name + "'";
        if (!wl_globals.outputs[i]->description.empty()) {
          available += " (" + wl_globals.outputs[i]->description + ")";
        }
      }
      LOG_WARNING(
          "Wayland: display selector '{}' matched no output (available: {}); "
          "letting the compositor choose an output",
          wl_globals.output_selector, available);
    }
  }

  if (!use_layer_shell) {
    std::string limitations =
        "xdg-shell toplevel placement is controlled by the compositor";
    auto add_limitation = [&limitations](const char *text) {
      limitations += "; ";
      limitations += text;
    };
    if (type == window_type::DESKTOP || type == window_type::DOCK ||
        type == window_type::PANEL) {
      add_limitation("requested desktop/dock/panel placement is unavailable");
    }
    if (force_layer_stacking || force_layer_sticky) {
      add_limitation(
          "Conky cannot apply the requested stacking or sticky hints with "
          "xdg-shell");
    }
    if (TEST_HINT(hints, window_hints::SKIP_TASKBAR) ||
        TEST_HINT(hints, window_hints::SKIP_PAGER)) {
      add_limitation("requested taskbar/pager exclusions are unavailable");
    }
    if (type == window_type::DOCK || type == window_type::PANEL) {
      add_limitation("exclusive work-area reservation is unavailable");
    }
    if (!disp_spec.output_selector.empty()) {
      add_limitation("requested monitor targeting is unavailable");
    }
    if (shell_policy.requires_layer_shell) {
      LOG_WARNING(
          "Wayland: wlr-layer-shell is unavailable; falling back to "
          "xdg-shell. {}",
          limitations);
    } else {
      LOG_INFO("Wayland: using xdg-shell for the configured role; {}",
               limitations);
    }
  }

  auto *view = wl_globals.view = window_create(wl_globals);
  if (use_layer_shell) {
    wl_globals.selected_output = find_target_output(wl_globals);
    const bool has_output = std::any_of(
        wl_globals.outputs.begin(), wl_globals.outputs.end(),
        [](const auto &output) { return output_available(*output); });
    if (has_output) {
      if (!mount_layer_surface(view, wl_globals.selected_output, config)) {
        return nullptr;
      }
    } else if (!startup) {
      LOG_ERROR("Wayland compositor has no output for the replacement surface");
      return nullptr;
    }
  } else {
    if (!window_create_surface(view)) { return nullptr; }
    view->shell = conky::create_shell_surface<conky::xdg_shell_surface>({
        [connection = candidate.get()] {
          connection->closed = true;
          if (connection == active_connection.get()) { g_sigterm_pending = 1; }
        },
        view->surface,
        wl_globals.shell,
        own_window_title.get(config),
        own_window_class.get(config),
    });
    if (!view->shell->valid()) { return nullptr; }
    view->shell->set_size(view->rectangle.width(), view->rectangle.height());
    wl_surface_commit(view->surface);
  }
  // An unbuffered configure must complete before replacing the live output.
  if (view->shell && (!wait_for_setup(wl_globals.display, [&] {
        return wl_globals.closed || view->shell->configured();
      }) || wl_globals.closed)) {
    LOG_ERROR("Wayland compositor did not configure the replacement surface");
    return nullptr;
  }
  update_window_output_scale(view);
  view->scale = view->pending_scale;
  if (!window_allocate_buffer(view) || !sync_setup(wl_globals.display) ||
      wl_globals.closed || view->surface_closed) {
    LOG_ERROR("cannot allocate the initial Wayland surface buffers");
    return nullptr;
  }

  wl_globals.epoll = epoll_create1(EPOLL_CLOEXEC);
  epoll_event event{};
  event.events = EPOLLIN | EPOLLERR | EPOLLHUP | EPOLLET;
  if (wl_globals.epoll < 0 ||
      epoll_ctl(wl_globals.epoll, EPOLL_CTL_ADD,
                wl_display_get_fd(wl_globals.display), &event) < 0) {
    LOG_ERROR("cannot monitor the Wayland display: {}", strerror(errno));
    return nullptr;
  }
  return candidate;
}

bool wayland_prepare_reload(lua::state &config) {
  pending_connection = prepare_wayland(config, false);
  return pending_connection != nullptr;
}

void wayland_cancel_reload() { pending_connection.reset(); }

bool display_output_wayland::initialize() {
  active_connection = pending_connection ? std::move(pending_connection)
                                         : prepare_wayland(*state, true);
  if (!active_connection) { return false; }
  global_window = active_connection->view;
  global_display = active_connection->display;
  epoll_fd = active_connection->epoll;
  sync_window_outputs(global_window);
#ifdef BUILD_IMLIB2
  // Wayland composites images onto a Cairo surface, not an X drawable.
  cimlib_init_cpu();
#endif

  wayland_create_window();
  return true;
}

// Per-connection draw state used by the rest of the rendering implementation.
// The active display owns the singleton render state; a candidate owns its own
// wayland_connection until it is adopted at the commit point.
#define wl_globals (*active_connection)

bool display_output_wayland::shutdown() { return false; }

#define ARRAY_LENGTH(x) (sizeof(x) / sizeof(x[0]))

bool display_output_wayland::main_loop_wait(double t) {
  errno = 0;
  while (wl_display_prepare_read(global_display) != 0) {
    if (wl_display_dispatch_pending(global_display) == -1) {
      SYSTEM_ERR("wayland dispatch error: {}", strerror(errno));
    }
  }
  sync_window_outputs(global_window);

  errno = 0;
  if (wl_display_flush(global_display) < 0 && errno != EAGAIN) {
    wl_display_cancel_read(global_display);
    SYSTEM_ERR("wayland flush error: {}", strerror(errno));
  }

  if (t < 0.0) { t = 0.0; }
  const bool render_queued = need_to_update != 0;
  if (render_queued) { t = 0.0; }
  int ms = t * 1000;

  /* wait for Wayland event or timeout */
  int ep_count = epoll_wait(epoll_fd, ep, ARRAY_LENGTH(ep), ms);

  if (ep_count > 0) {
    if (ep[0].events & (EPOLLERR | EPOLLHUP)) {
      SYSTEM_ERR("wayland output closed unexpectedly");
    }
  }

  int read_status = 0;
  if (ep_count > 0) {
    read_status = wl_display_read_events(global_display);
  } else {
    wl_display_cancel_read(global_display);
  }

  if (read_status == 0) {
    int num = wl_display_dispatch_pending(global_display);
    (void)num;
    LOG_TRACE("dispatched {} Wayland events", num);
  }

  wl_display_flush(global_display);
  sync_window_outputs(global_window);

  // A queued redraw can wake epoll early, but must not suppress a due update.
  if (get_time() >= next_update_time || (ep_count == 0 && !render_queued)) {
    update_text();
  }

  if (need_to_update != 0) {
    need_to_update = 0;
    selected_font = 0;
    update_text_area();

    bool bounds_changed = false;
    int border_total = get_border_total();

    int width, height;
    window_get_width_height(global_window, &width, &height);

    int fixed_size = 0;

    // Scales are quantised to 1/120 (fractional-scale) or whole integers, so a
    // genuine change is always >= 1/120; half a step is comfortably above any
    // float-representation noise and below the smallest real change.
    constexpr float scale_change_threshold = 1.0f / 240.0f;
    bool scale_changed =
        std::abs(global_window->scale - global_window->pending_scale) >
        scale_change_threshold;
    if (scale_changed)
      LOG_TRACE("scale changed from {} to {}", global_window->scale,
                global_window->pending_scale);

    /* resize window if it isn't right size */
    if ((fixed_size == 0) &&
        (text_size.x() + 2 * border_total != width ||
         text_size.y() + 2 * border_total != height || scale_changed)) {
      /* clamp text_width to configured maximum; maximum_width is in logical
       * pixels like text_size, the compositor scale is applied later at the
       * cairo/viewport level. */
      int mw = maximum_width.get(*state);
      if (mw > 0) { text_size.set_x(std::min(mw, text_size.x())); }

      /* pending scale will be applied by resizing the window */
      global_window->scale = global_window->pending_scale;

      width = text_size.x() + 2 * border_total;
      height = text_size.y() + 2 * border_total;
      window_resize(global_window, width, height); /* resize window */

      bounds_changed |= true;
    }

    /* update struts */
    if (bounds_changed && global_window->shell &&
        !global_window->surface_closed) {
      window_update_struts(global_window, width, height);
    }

    /* update lua window globals */
    llua_update_window_table(conky::vec2i(width, height),
                             conky::rect<int>(text_start, text_size));

    clear_text(1);
    draw_stuff();
  }
  wl_display_flush(global_display);

  return true;
}

void display_output_wayland::sigterm_cleanup() {}

void display_output_wayland::cleanup() {
  global_window = nullptr;
  global_display = nullptr;
  epoll_fd = -1;
  active_connection.reset();
#ifdef BUILD_IMLIB2
  cimlib_deinit();
#endif /* BUILD_IMLIB2 */
  free_fonts(utf8_mode.get(*state));
}

void display_output_wayland::set_foreground_color(Colour c) {
  current_color = c;
  if (global_window->cr) {
    cairo_set_source_rgba(global_window->cr.get(), current_color.red / 255.0,
                          current_color.green / 255.0,
                          current_color.blue / 255.0,
                          current_color.alpha / 255.0);
  }
}

int display_output_wayland::calc_text_width(const char *s) {
  window *window = global_window;
  size_t slen = strlen(s);
  pango_layout_set_text(window->layout, s, slen);
  PangoRectangle margin_rect;
  pango_layout_set_font_description(window->layout,
                                    pango_fonts[selected_font].desc);
  pango_layout_get_pixel_extents(window->layout, nullptr, &margin_rect);
  return margin_rect.width;
}

static void adjust_coords(int &x, int &y) {
  x -= text_start.x();
  y -= text_start.y();
  int border = get_border_total();
  x += border;
  y += border;
}

void display_output_wayland::draw_string_at(int x, int y, const char *s,
                                            int w) {
  window *window = global_window;
  auto cr = window->cr.get();
  y -= pango_fonts[selected_font].metrics.ascent;
  adjust_coords(x, y);
  pango_layout_set_text(window->layout, s, strlen(s));
  cairo_save(cr);
  uint8_t r = current_color.red;
  uint8_t g = current_color.green;
  uint8_t b = current_color.blue;
  unsigned int a = pango_fonts[selected_font].font_alpha;
  cairo_set_source_rgba(cr, r / 255.0, g / 255.0, b / 255.0, a / 65535.);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, window->layout);
  cairo_restore(cr);
}

void display_output_wayland::set_line_style(int w, bool solid) {
  window *window = global_window;
  auto cr = window->cr.get();
  static double dashes[2] = {1.0, 1.0};
  if (solid)
    cairo_set_dash(cr, nullptr, 0, 0);
  else
    cairo_set_dash(cr, dashes, 2, 0);
  cairo_set_line_width(cr, w);
}

void display_output_wayland::set_dashes(char *s) {
  window *window = global_window;
  auto cr = window->cr.get();
  set_cairo_dashes(cr, s);
}

void display_output_wayland::draw_line(int x1, int y1, int x2, int y2) {
  window *window = global_window;
  auto cr = window->cr.get();
  adjust_coords(x1, y1);
  adjust_coords(x2, y2);
  cairo_save(cr);
  cairo_move_to(cr, x1 - 0.5, y1 - 0.5);
  cairo_line_to(cr, x2 - 0.5, y2 - 0.5);
  cairo_stroke(cr);
  cairo_restore(cr);
}

std::weak_ptr<conky::draw_surface> display_output_wayland::drawing_surface() {
  if (!global_window) { return {}; }
  return global_window->cairo_surface;
}

void display_output_wayland::draw_images() {
#ifdef BUILD_IMLIB2
  if (!global_window || !global_window->cr) { return; }
  int x = text_start.x(), y = text_start.y();
  adjust_coords(x, y);
  cimlib_render_cairo(global_window->cr.get(), x, y,
                      imlib_cache_flush_interval.get(*state),
                      imlib_draw_blended.get(*state));
#endif
}

template <bool Fill>
inline void do_rect(cairo_t *cr, int x, int y, int w, int h) {
  adjust_coords(x, y);

  cairo_save(cr);
  if constexpr (Fill) {
    /* Note that cairo interprets fill and stroke coordinates differently,
    so here we don't add 0.5 to move between centers and corners of pixels. */
    cairo_rectangle(cr, x, y, w - 1, h - 1);
    cairo_fill(cr);
  } else {
    cairo_rectangle(cr, x - 0.5, y - 0.5, w, h);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

void display_output_wayland::draw_rect(int x, int y, int w, int h) {
  auto cr = global_window->cr.get();
  do_rect<false>(cr, x, y, w, h);
}

void display_output_wayland::draw_graph_border(int x, int y, int w, int h) {
  adjust_coords(x, y);
  draw_cairo_graph_border(global_window->cr.get(), x, y, w, h);
}

void display_output_wayland::draw_graph_bar(int x, int y1, int y2) {
  const int delta = y2 - y1;
  adjust_coords(x, y1);
  draw_cairo_graph_bar(global_window->cr.get(), x, y1, y1 + delta);
}

void display_output_wayland::fill_rect(int x, int y, int w, int h) {
  auto cr = global_window->cr.get();
  do_rect<true>(cr, x, y, w, h);
}

void display_output_wayland::draw_arc(int x, int y, int w, int h, int a1,
                                      int a2) {
  window *window = global_window;
  auto cr = window->cr.get();
  adjust_coords(x, y);
  cairo_save(cr);
  cairo_translate(cr, x + w / 2. - 0.5, y + h / 2. - 0.5);
  cairo_scale(cr, w / 2., h / 2.);
  cairo_set_line_width(cr, 2. / (w + h));
  double mult = M_PI / (180. * 64.);
  cairo_arc_negative(cr, 0., 0., 1., a1 * mult, a2 * mult);
  cairo_stroke(cr);
  cairo_restore(cr);
}

void display_output_wayland::move_win(int x, int y) {
  // window.x = x;
  // window.y = y;
  // TODO
}

void display_output_wayland::end_draw_stuff() {
  window_commit_buffer(global_window);
}

void display_output_wayland::clear_text(int exposures) {
  window *window = global_window;
  auto cr = window->cr.get();
  cairo_save(cr);

  Colour color = get_background_colour_preference(*state);

  cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint(cr);
  cairo_set_source_rgba(cr, color.red / 255.0, color.green / 255.0,
                        color.blue / 255.0, color.alpha / 255.0);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  cairo_rectangle(cr, 0, 0, window->rectangle.width(),
                  window->rectangle.height());
  cairo_fill(cr);
  cairo_restore(cr);
}

int display_output_wayland::font_height(unsigned int f) {
  if (pango_fonts.size() == 0) { return 2; }
  assert(f < pango_fonts.size());
  return pango_fonts[f].metrics.ascent + pango_fonts[f].metrics.descent;
}

int display_output_wayland::font_ascent(unsigned int f) {
  if (pango_fonts.size() == 0) { return 1; }
  assert(f < pango_fonts.size());
  return pango_fonts[f].metrics.ascent;
}

int display_output_wayland::font_descent(unsigned int f) {
  if (pango_fonts.size() == 0) { return 1; }
  assert(f < pango_fonts.size());
  return pango_fonts[f].metrics.descent;
}

void display_output_wayland::setup_fonts(void) { /* Nothing to do here */ }

void display_output_wayland::set_font(unsigned int f) {
  assert(f < pango_fonts.size());
  if (pango_fonts.size() > f && pango_fonts[f].desc != nullptr) {
    pango_layout_set_font_description(global_window->layout,
                                      pango_fonts[f].desc);
  }
}

void display_output_wayland::free_fonts(bool utf8) {
  for (auto &font : pango_fonts) {
    if (font.desc != nullptr) {
      pango_font_description_free(font.desc);
      font.desc = nullptr;
    }
  }
  pango_fonts.clear();
}

void display_output_wayland::load_fonts(bool utf8) {
  free_fonts(utf8);
  pango_fonts.resize(fonts.size());
  for (unsigned int i = 0; i < fonts.size(); i++) {
    auto &font = fonts[i];
    auto &pango_font_entry = pango_fonts[i];
    FcPattern *fc_pattern =
        FcNameParse(reinterpret_cast<const unsigned char *>(font.name.c_str()));
    // pango_fc_font_description_from_pattern requires a FAMILY to be set,
    // so set an empty one if none is present.
    FcValue dummy;
    if (FcPatternGet(fc_pattern, FC_FAMILY, 0, &dummy) != FcResultMatch) {
      FcPatternAddString(fc_pattern, FC_FAMILY, (FcChar8 *)"");
    }
    pango_font_entry.desc =
        pango_fc_font_description_from_pattern(fc_pattern, true);

    // Handle pixel size ourselves because
    // pango_fc_font_description_from_pattern does not
    double pixel_size = -1;
    if (FcPatternGetDouble(fc_pattern, FC_PIXEL_SIZE, 0, &pixel_size) ==
        FcResultMatch) {
      pango_font_description_set_absolute_size(pango_font_entry.desc,
                                               pixel_size * PANGO_SCALE);
    }
    FcPatternDestroy(fc_pattern);

    PangoFont *pango_font = pango_context_load_font(
        global_window->pango_context, pango_font_entry.desc);
    PangoFontMetrics *font_metrics =
        pango_font_get_metrics(pango_font, nullptr);
    auto ascent = pango_font_metrics_get_ascent(font_metrics) / PANGO_SCALE;
    auto descent = pango_font_metrics_get_descent(font_metrics) / PANGO_SCALE;
    pango_font_metrics_unref(font_metrics);
    g_object_unref(pango_font);

    pango_font_entry.metrics.ascent = ascent;
    pango_font_entry.metrics.descent = descent;
  }
  if (!pango_fonts.empty()) {
    pango_fonts[0].font_alpha =
        static_cast<int>(text_alpha.get(*state) * 0xffff);
  }
}

struct shm_pool {
  wl_shm_pool *pool;
  size_t size;
  size_t used;
  void *data;
};

struct shm_surface_data {
  wl_buffer *buffer;
  shm_pool *pool;
  bool busy;
};

static const cairo_user_data_key_t shm_surface_data_key = {0};

static void buffer_release(void *data, wl_buffer *wl_buffer) {
  auto *surface_data = static_cast<shm_surface_data *>(data);
  surface_data->busy = false;
}

static const wl_buffer_listener buffer_listener = {buffer_release};

wl_buffer *get_buffer_from_cairo_surface(cairo_surface_t *surface) {
  shm_surface_data *data;

  data = static_cast<shm_surface_data *>(
      cairo_surface_get_user_data(surface, &shm_surface_data_key));

  return data->buffer;
}

static void shm_pool_destroy(shm_pool *pool);

static void shm_surface_data_destroy(void *p) {
  shm_surface_data *data = static_cast<shm_surface_data *>(p);
  wl_buffer_destroy(data->buffer);

  if (data->pool) { shm_pool_destroy(data->pool); }
  delete data;
}

static shm_surface_data *get_shm_surface_data(cairo_surface_t *surface) {
  if (surface == nullptr) return nullptr;
  return static_cast<shm_surface_data *>(
      cairo_surface_get_user_data(surface, &shm_surface_data_key));
}

static bool shm_surface_busy(const std::shared_ptr<cairo_surface_t> &surface) {
  auto *data = get_shm_surface_data(surface.get());
  return data != nullptr && data->busy;
}

// Wait up to timeout_ms for wl_buffer.release. Returns true if it came.
// Don't loop on wl_display_dispatch() here: if the compositor sits on the
// buffer (KWin does this now and then) conky hangs forever.
static bool wait_for_buffer_release(shm_surface_data *data, int timeout_ms) {
  if (data == nullptr || !data->busy) return true;
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);
  while (data->busy) {
    while (wl_display_prepare_read(global_display) != 0) {
      if (wl_display_dispatch_pending(global_display) == -1) return false;
    }
    if (!data->busy) {
      wl_display_cancel_read(global_display);
      break;
    }
    wl_display_flush(global_display);

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long elapsed = (now.tv_sec - start.tv_sec) * 1000 +
                   (now.tv_nsec - start.tv_nsec) / 1000000;
    int remaining = timeout_ms - static_cast<int>(elapsed);
    if (remaining <= 0) {
      wl_display_cancel_read(global_display);
      return false;
    }

    pollfd pfd = {wl_display_get_fd(global_display), POLLIN, 0};
    int ready = poll(&pfd, 1, remaining);
    if (ready > 0) {
      if (wl_display_read_events(global_display) == -1) return false;
    } else {
      wl_display_cancel_read(global_display);
      if (ready < 0 && errno != EINTR) return false;
    }
    if (wl_display_dispatch_pending(global_display) == -1) return false;
  }
  return true;
}

static wl_shm_pool *make_shm_pool(wl_shm *shm, int size, void **data) {
  wl_shm_pool *pool;
  int fd;

  fd = os_create_anonymous_file(size);
  if (fd < 0) {
    LOG_ERROR("creating a buffer file for {}B failed: {}", size,
              strerror(errno));
    return NULL;
  }

  *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (*data == MAP_FAILED) {
    LOG_ERROR("mmap failed for {}B buffer: {}", size, strerror(errno));
    close(fd);
    return NULL;
  }

  pool = wl_shm_create_pool(shm, fd, size);

  close(fd);

  return pool;
}

static shm_pool *shm_pool_create(wl_shm *shm, size_t size) {
  shm_pool *pool = new shm_pool;

  if (!pool) return NULL;

  pool->pool = make_shm_pool(shm, size, &pool->data);
  if (!pool->pool) {
    delete pool;
    return NULL;
  }

  pool->size = size;
  pool->used = 0;

  return pool;
}

static void *shm_pool_allocate(shm_pool *pool, size_t size, int *offset) {
  if (pool->used + size > pool->size) return NULL;

  *offset = pool->used;
  pool->used += size;

  return (char *)pool->data + *offset;
}

/* destroy the pool. this does not unmap the memory though */
static void shm_pool_destroy(shm_pool *pool) {
  munmap(pool->data, pool->size);
  wl_shm_pool_destroy(pool->pool);
  delete pool;
}

/// @brief Physical (device-pixel) dimensions of the buffer backing a logical
/// rectangle.
///
/// The scale may be fractional, so the result is rounded up to guarantee the
/// buffer is large enough to cover the logical area.
static vec2i scaled_size(rect<size_t> *rect, float scale) {
  return conky::ceil(rect->size().cast<float>() * scale).cast<int>();
}

static int stride_for_shm_surface(rect<size_t> *rect, float scale) {
  return cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32,
                                       scaled_size(rect, scale).x());
}

static int data_length_for_shm_surface(rect<size_t> *rect, float scale) {
  return stride_for_shm_surface(rect, scale) * scaled_size(rect, scale).y();
}

static std::shared_ptr<conky::draw_surface> create_shm_surface_from_pool(
    void *none, rect<size_t> *rectangle, shm_pool *pool, float scale) {
  shm_surface_data *data;
  uint32_t format;
  cairo_surface_t *surface;
  cairo_format_t cairo_format;
  int stride, length, offset;
  void *map;

  data = new shm_surface_data;
  if (data == NULL) return NULL;

  cairo_format = CAIRO_FORMAT_ARGB32; /*or CAIRO_FORMAT_RGB16_565 who knows??*/

  stride = stride_for_shm_surface(rectangle, scale);
  if (stride < 0) {
    LOG_ERROR("invalid buffer width {} for {}x{} window", stride,
              rectangle->width(), rectangle->height());
    delete data;
    return nullptr;
  }
  length = data_length_for_shm_surface(rectangle, scale);
  if (length <= 0) {
    LOG_ERROR("invalid buffer size {} for {}x{} window", length,
              rectangle->width(), rectangle->height());
    delete data;
    return nullptr;
  }
  data->pool = NULL;
  map = shm_pool_allocate(pool, length, &offset);

  if (!map) {
    delete data;
    return NULL;
  }

  auto scaled = scaled_size(rectangle, scale);
  surface = cairo_image_surface_create_for_data(
      static_cast<unsigned char *>(map), cairo_format, scaled.x(), scaled.y(),
      stride);

  if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
    LOG_ERROR("cairo image surface creation failed: {}",
              cairo_status_to_string(cairo_surface_status(surface)));
    cairo_surface_destroy(surface);
    delete data;
    return nullptr;
  }

  if (cairo_surface_set_user_data(surface, &shm_surface_data_key, data,
                                  shm_surface_data_destroy) !=
      CAIRO_STATUS_SUCCESS) {
    LOG_ERROR("cairo_surface_set_user_data failed for {}x{} window",
              rectangle->width(), rectangle->height());
    cairo_surface_destroy(surface);
    delete data;
    return nullptr;
  }

  format = WL_SHM_FORMAT_ARGB8888; /*or WL_SHM_FORMAT_RGB565*/

  data->buffer = wl_shm_pool_create_buffer(pool->pool, offset, scaled.x(),
                                           scaled.y(), stride, format);
  data->busy = false;
  wl_buffer_add_listener(data->buffer, &buffer_listener, data);

  return std::shared_ptr<conky::draw_surface>(surface, [](auto it) {
    if (it) cairo_surface_destroy(it);
  });
}

// Creates the two wl_shm buffers that frames are copied into before commit.
// On failure the window keeps whatever buffers it had.
static bool window_allocate_shm_buffers(window *window) {
  float scale = window->scale;
  shm_pool *pool;
  pool = shm_pool_create(
      window->shm, data_length_for_shm_surface(&window->rectangle, scale) * 2);
  if (!pool) {
    LOG_ERROR("could not allocate shm pool for {}x{} window",
              window->rectangle.width(), window->rectangle.height());
    return false;
  }
  std::shared_ptr<cairo_surface_t> fresh[2];
  for (int i = 0; i < 2; ++i) {
    fresh[i] = create_shm_surface_from_pool(window->shm, &window->rectangle,
                                            pool, scale);

    if (!fresh[i]) {
      fresh[0] = nullptr;
      shm_pool_destroy(pool);
      return false;
    }

    auto cs = fresh[i].get();
    cairo_surface_set_device_scale(cs, scale, scale);

    /* make sure we destroy the pool when the surface is destroyed */
    auto data = static_cast<shm_surface_data *>(
        cairo_surface_get_user_data(cs, &shm_surface_data_key));
    data->pool = (i == 1) ? pool : nullptr;
  }
  window->shm_surface[0] = std::move(fresh[0]);
  window->shm_surface[1] = std::move(fresh[1]);
  window->current_buffer = 0;
  window->skipped_frames = 0;
  window->missed_releases = 0;
  return true;
}

static bool window_allocate_buffer(window *window) {
  assert(window->shm != nullptr);

  float scale = window->scale;
  if (!window_allocate_shm_buffers(window)) { return false; }

  int stride = stride_for_shm_surface(&window->rectangle, scale);
  int length = data_length_for_shm_surface(&window->rectangle, scale);

  window->private_buffer = std::make_unique<uint8_t[]>(length);
  auto scaled = scaled_size(&window->rectangle, scale);

  window->cairo_surface = std::shared_ptr<conky::draw_surface>(
      cairo_image_surface_create_for_data(window->private_buffer.get(),
                                          CAIRO_FORMAT_ARGB32, scaled.x(),
                                          scaled.y(), stride),
      [](auto it) {
        if (it) cairo_surface_destroy(it);
      });
  if (cairo_surface_status(window->cairo_surface.get()) !=
      CAIRO_STATUS_SUCCESS) {
    return false;
  }

  cairo_surface_set_device_scale(window->cairo_surface.get(), scale, scale);

  window->cr = std::shared_ptr<cairo_t>(
      cairo_create(window->cairo_surface.get()), [](auto it) {
        if (it) cairo_destroy(it);
      });
  if (cairo_status(window->cr.get()) != CAIRO_STATUS_SUCCESS) { return false; }
  window->layout = pango_cairo_create_layout(window->cr.get());
  window->pango_context = pango_cairo_create_context(window->cr.get());
  return true;
}

static window *window_create(wayland_connection &connection) {
  auto *result = new window{};
  result->connection = &connection;
  result->rectangle.set_pos(vec2<size_t>::Zero());
  result->rectangle.set_size(1, 1);
  result->shm = connection.shm;
  return result;
}

static bool window_create_surface(window *win) {
  auto &connection = *win->connection;
  win->surface = wl_compositor_create_surface(connection.compositor);
  if (!win->surface ||
      wl_surface_add_listener(win->surface, &surface_listener, win) < 0) {
    return false;
  }
  win->needs_first_frame = true;

  // When the compositor supports viewporter we scale via a wp_viewport
  // destination rather than wl_surface.set_buffer_scale, which lets us honour
  // fractional scales reported through wp_fractional_scale_v1.
  if (connection.viewporter != nullptr) {
    win->viewport =
        wp_viewporter_get_viewport(connection.viewporter, win->surface);
  }
  if (win->viewport != nullptr &&
      connection.fractional_scale_manager != nullptr) {
    win->fractional_scale = wp_fractional_scale_manager_v1_get_fractional_scale(
        connection.fractional_scale_manager, win->surface);
    if (!win->fractional_scale ||
        wp_fractional_scale_v1_add_listener(
            win->fractional_scale, &fractional_scale_listener, win) < 0) {
      return false;
    }
  }
  return true;
}

void window_free_buffer(window *window) {
  for (int i = 0; i < 2; ++i) { window->shm_surface[i].reset(); }
  window->cr = nullptr;
  window->cairo_surface = nullptr;
  if (window->layout) g_object_unref(window->layout);
  if (window->pango_context) g_object_unref(window->pango_context);
  window->layout = nullptr;
  window->pango_context = nullptr;
  window->private_buffer.reset();
}

static void window_destroy_surface(window *win) {
  if (win->surface == nullptr) { return; }
  if (win->fractional_scale != nullptr) {
    wp_fractional_scale_v1_destroy(win->fractional_scale);
    win->fractional_scale = nullptr;
  }
  if (win->viewport != nullptr) {
    wp_viewport_destroy(win->viewport);
    win->viewport = nullptr;
  }
  win->shell.reset();
  wl_surface_destroy(win->surface);
  win->surface = nullptr;
  win->surface_closed = false;
  win->has_preferred_scale = false;
  win->needs_first_frame = false;
  win->entered_outputs.clear();
}

void window_destroy(window *window) {
  window_destroy_surface(window);
  window_free_buffer(window);
  delete window;
}

void window_resize(window *window, int width, int height) {
  LOG_TRACE("resizing conky display ({}) to {}x{}", window->rectangle, width,
            height);
  window_free_buffer(window);
  window->rectangle.set_size(width, height);
  window_allocate_buffer(window);
  if (window->shell && !window->surface_closed) {
    window->shell->set_size(window->rectangle.width(),
                            window->rectangle.height());
  }
}

void window_commit_buffer(window *window) {
  if (!window->shell || !window->shell->configured() ||
      window->surface_closed) {
    return;
  }
  assert(window->shm_surface[window->current_buffer] != nullptr);

  // Don't wait on the compositor forever. Use whichever buffer is free. If
  // both are held, skip this frame, and after a few skips just make new
  // buffers. Same if one buffer keeps missing its release while the other
  // one works, otherwise every frame eats the full wait below.
  constexpr int kMaxSkippedFrames = 3;
  if (window->missed_releases > kMaxSkippedFrames) {
    LOG_WARNING("compositor keeps holding a buffer, reallocating them");
    if (!window_allocate_shm_buffers(window)) window->missed_releases = 0;
  }
  if (shm_surface_busy(window->shm_surface[window->current_buffer])) {
    wait_for_buffer_release(
        get_shm_surface_data(window->shm_surface[window->current_buffer].get()),
        50);
  }
  if (window->surface_closed) { return; }
  if (shm_surface_busy(window->shm_surface[window->current_buffer]) &&
      !shm_surface_busy(window->shm_surface[1 - window->current_buffer])) {
    window->current_buffer = 1 - window->current_buffer;
  }
  if (shm_surface_busy(window->shm_surface[window->current_buffer])) {
    if (++window->skipped_frames <= kMaxSkippedFrames) {
      LOG_WARNING("compositor holds both buffers, skipping frame ({}/{})",
                  window->skipped_frames, kMaxSkippedFrames);
      wl_display_flush(global_display);
      return;
    }
    LOG_WARNING("compositor never released buffers, reallocating them");
    if (!window_allocate_shm_buffers(window)) {
      // Keep the old buffers and try again in a few frames.
      window->skipped_frames = 0;
      return;
    }
  }
  window->skipped_frames = 0;

  cairo_surface_flush(window->cairo_surface.get());

  float scale = window->scale;
  int length = data_length_for_shm_surface(&window->rectangle, scale);

  auto shm_surf = window->shm_surface[window->current_buffer].get();
  unsigned char *shm_data = cairo_image_surface_get_data(shm_surf);

  std::memcpy(shm_data, window->private_buffer.get(), length);

  if (window->viewport != nullptr) {
    // The buffer is rendered at device resolution; the viewport maps it back
    // down to the logical surface size, which is what carries the (possibly
    // fractional) scale to the compositor.
    wp_viewport_set_destination(window->viewport, window->rectangle.width(),
                                window->rectangle.height());
  } else {
    // No viewporter: fall back to integer buffer scaling.
    wl_surface_set_buffer_scale(window->surface,
                                static_cast<int>(std::lround(scale)));
  }
  wl_surface_attach(window->surface, get_buffer_from_cairo_surface(shm_surf), 0,
                    0);
  /* repaint all the pixels in the surface, change size to only repaint changed
   * area*/
  wl_surface_damage(window->surface, window->rectangle.x(),
                    window->rectangle.y(), window->rectangle.width(),
                    window->rectangle.height());
  wl_surface_commit(window->surface);
  window->needs_first_frame = false;
  shm_surface_data *data = static_cast<shm_surface_data *>(
      cairo_surface_get_user_data(shm_surf, &shm_surface_data_key));
  data->busy = true;
  window->current_buffer = 1 - window->current_buffer;
  // Still eat the release here (with a timeout). If it's left for
  // main_loop_wait() it wakes epoll every frame, update_text() never runs, and
  // the text goes stale.
  if (wait_for_buffer_release(
          get_shm_surface_data(
              window->shm_surface[window->current_buffer].get()),
          200)) {
    window->missed_releases = 0;
  } else {
    ++window->missed_releases;
  }
}

void window_get_width_height(window *window, int *w, int *h) {
  *w = window->rectangle.width();
  *h = window->rectangle.height();
}

}  // namespace conky
