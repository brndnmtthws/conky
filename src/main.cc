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

#include <getopt.h>
#include <cstdio>
#include <iostream>
#include <optional>
#include <string>

#include "build.h"
#include "config.h"
#include "conky.h"
#include "logging.h"
#include "lua/lua-config.hh"
#include "output/display-output.hh"
#include "output/output-setting.hh"
#if defined(BUILD_X11) || defined(BUILD_WAYLAND)
#include "output/gui.h"
#endif
#ifdef BUILD_WAYLAND
#include "output/wayland-display.hh"
#include "output/wayland-shell-policy.hh"
#endif
#include "system-details.hh"

#ifdef BUILD_X11
#include "output/x11.h"
#endif /* BUILD_X11 */

#ifdef BUILD_NVIDIA_NVML
#include "data/hardware/nvidia_nvml.h"
#endif

#ifdef BUILD_CURL
#include "data/network/ccurl_thread.h"
#endif /* BUILD_CURL */

#if defined(__linux__)
#include "data/hardware/hwmon-devices.hh"
#include "data/os/linux.h"
#endif /* Linux */

#if defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
#include "data/os/freebsd.h"
#endif /* FreeBSD */

#if defined(__NetBSD__)
#include "data/os/netbsd.h"
#endif /* NetBSD */

#if defined(__OpenBSD__)
#include "data/os/openbsd.h"
#endif /* OpenBSD */

#if defined(__HAIKU__)
#include "data/os/haiku.h"
#endif /* Haiku */

#ifdef BUILD_BUILTIN_CONFIG
#include "defconfig.h"

#ifdef BUILD_OLD_CONFIG
#include "convertconf.h"
#endif /* BUILD_OLD_CONFIG */
#endif /* BUILD_BUILTIN_CONFIG */

#ifdef LEAKFREE_NCURSES
// libncurses-internal teardown used to free memory tracked by leak checkers;
// the `_nc_` prefix is ncurses' own exported symbol name.
extern "C" void _nc_free_and_exit(int);
#endif

static void print_short_version() { std::cout << VERSION << std::endl; }

static void print_version() {
  std::cout << _(PACKAGE_NAME " " VERSION " compiled for " BUILD_ARCH
                              "\n"
                              "\nCompiled in features:\n\n"
                              "System config file: " SYSTEM_CONFIG_FILE
                              "\n"
                              "Package library path: " PACKAGE_LIBDIR "\n\n")
            << _("\n General:\n")
#ifdef HAVE_OPENMP
            << _("  * OpenMP\n")
#endif /* HAVE_OPENMP */
#ifdef BUILD_MATH
            << _("  * math\n")
#endif /* BUILD_MATH */
#ifdef BUILD_HDDTEMP
            << _("  * hddtemp\n")
#endif /* BUILD_HDDTEMP */
#ifdef BUILD_PORT_MONITORS
            << _("  * portmon\n")
#endif /* BUILD_PORT_MONITORS */
#ifdef BUILD_HTTP
            << _("  * HTTP\n")
#endif /* BUILD_HTTP */
#ifdef BUILD_IPV6
            << _("  * IPv6\n")
#endif /* BUILD_IPV6 */
#ifdef BUILD_IRC
            << _("  * IRC\n")
#endif
#ifdef BUILD_CURL
            << _("  * Curl\n")
#endif /* BUILD_CURL */
#ifdef BUILD_RSS
            << _("  * RSS\n")
#endif /* BUILD_RSS */
#ifdef BUILD_ICAL
            << _("  * ICal\n")
#endif /* BUILD_ICAL */
#ifdef BUILD_ICONV
            << _("  * iconv\n")
#endif /* BUILD_ICONV */
#ifdef BUILD_MYSQL
            << _("  * MySQL\n")
#endif /* BUILD_MYSQL */
#ifdef BUILD_WLAN
            << _("  * wireless\n")
#endif /* BUILD_WLAN */
#ifdef BUILD_IBM
            << _("  * support for IBM/Lenovo notebooks\n")
#endif /* BUILD_IBM */
#ifdef BUILD_NVIDIA
            << _("  * nvidia\n")
#endif /* BUILD_NVIDIA */
#ifdef BUILD_NVIDIA_NVML
            << _("  * nvidia (NVML)\n")
#endif /* BUILD_NVIDIA_NVML */
#ifdef BUILD_BUILTIN_CONFIG
            << _("  * builtin default configuration\n")
#endif /* BUILD_BUILTIN_CONFIG */
#ifdef BUILD_OLD_CONFIG
            << _("  * old configuration syntax\n")
#endif /* BUILD_OLD_CONFIG */
#ifdef BUILD_IMLIB2
            << _("  * Imlib2\n")
#endif /* BUILD_IMLIB2 */
#ifdef HAVE_SOUNDCARD_H
            << _("  * OSS mixer support\n")
#endif /* HAVE_SOUNDCARD_H */
#ifdef BUILD_APCUPSD
            << _("  * apcupsd\n")
#endif /* BUILD_APCUPSD */
#ifdef BUILD_IOSTATS
            << _("  * iostats\n")
#endif /* BUILD_IOSTATS */
#ifdef BUILD_NCURSES
            << _("  * ncurses\n")
#endif /* BUILD_NCURSES */
#ifdef BUILD_I18N
            << _("  * Internationalization support\n")
#endif
#ifdef BUILD_PULSEAUDIO
            << _("  * PulseAudio\n")
#endif /* BUIL_PULSEAUDIO */
#ifdef DEBUG
            << _("  * Debugging extensions\n")
#endif
#if defined BUILD_LUA_CAIRO || defined BUILD_LUA_IMLIB2 || BUILD_LUA_RSVG || \
    BUILD_LUA_TEXT
            << _("\n Lua bindings:\n")
#endif
#ifdef BUILD_LUA_CAIRO
            << _("  * Cairo\n")
#endif /* BUILD_LUA_CAIRO */
#ifdef BUILD_LUA_IMLIB2
            << _("  * Imlib2\n")
#endif /* BUILD_LUA_IMLIB2 */
#ifdef BUILD_LUA_RSVG
            << _("  * RSVG\n")
#endif /* BUILD_LUA_RSVG */
#ifdef BUILD_LUA_TEXT
            << _("  * TEXT\n")
#endif /* BUILD_LUA_RSVG */
#ifdef BUILD_X11
            << _(" X11:\n")
#ifdef BUILD_XDAMAGE
            << _("  * Xdamage extension\n")
#endif /* BUILD_XDAMAGE */
#ifdef BUILD_XINERAMA
            << _("  * Xinerama extension (virtual display)\n")
#endif /* BUILD_XINERAMA */
#ifdef BUILD_XSHAPE
            << _("  * Xshape extension (click through)\n")
#endif /* BUILD_XSHAPE */
#ifdef BUILD_XDBE
            << _("  * XDBE (double buffer extension)\n")
#endif /* BUILD_XDBE */
#ifdef BUILD_XFT
            << _("  * Xft\n")
#endif /* BUILD_XFT */
            << _("  * Xinput\n") << _("  * ARGB visual\n")
#ifdef OWN_WINDOW
            << _("  * Own window\n")
#endif
#ifdef BUILD_MOUSE_EVENTS
            << _("  * Mouse events\n")
#endif /* BUILD_MOUSE_EVENTS */
#endif /* BUILD_X11 */
#ifdef BUILD_WAYLAND
            << _(" Wayland:\n")
#ifdef BUILD_MOUSE_EVENTS
            << _("  * Mouse events\n")
#endif /* BUILD_MOUSE_EVENTS */
#endif /* BUILD_WAYLAND */
#if defined BUILD_AUDACIOUS || defined BUILD_CMUS || defined BUILD_MPD || \
    defined BUILD_MOC || defined BUILD_XMMS2
            << _("\n Music detection:\n")
#endif
#ifdef BUILD_AUDACIOUS
            << _("  * Audacious\n")
#endif /* BUILD_AUDACIOUS */
#ifdef BUILD_CMUS
            << _("  * CMUS\n")
#endif /* BUILD_CMUS */
#ifdef BUILD_MPD
            << _("  * MPD\n")
#endif /* BUILD_MPD */
#ifdef BUILD_MOC
            << _("  * MOC\n")
#endif /* BUILD_MOC */
#ifdef BUILD_XMMS2
            << _("  * XMMS2\n")
#endif /* BUILD_XMMS2 */
            << _("\n Default values:\n") << "  * Netdevice: " DEFAULTNETDEV "\n"
            << "  * Local configfile: " CONFIG_FILE "\n"
#ifdef BUILD_I18N
            << "  * Localedir: " LOCALE_DIR "\n"
#endif /* BUILD_I18N */
#ifdef BUILD_HTTP
            << "  * HTTP-port: " << HTTPPORT << "\n"
#endif /* BUILD_HTTP */
            << "  * Maximum netdevices: " << MAX_NET_INTERFACES << "\n"
            << "  * Maximum text size: " << MAX_USER_TEXT_DEFAULT << "\n"
            << "  * Size text buffer: " << DEFAULT_TEXT_BUFFER_SIZE << "\n";
}

static void print_help(const char *prog_name) {
  printf("Usage: %s [OPTION]...\n" PACKAGE_NAME
         " is a system monitor that renders text on desktop or to own "
         "transparent\n"
         "window. Command line options will override configurations defined in "
         "config\n"
         "file.\n"
         "   -v, --version             version with build details\n"
         "   -V, --short-version       short version\n"
         "       --list-devices        list hardware selectors and exit\n"
         "   -q, --quiet               quiet mode\n"
         "   -D, --debug               increase logging output, e.g. -DD for "
         "tracing messages\n"
         "   -L, --concise             decrease logging output, e.g. -LL for "
         "only errors\n"
         "   -c, --config=FILE         config file to load\n"
         "       --check-config        evaluate trusted Lua and validate "
         "configuration\n"
         "       --check-config=syntax check Lua syntax without executing it\n"
#ifdef BUILD_BUILTIN_CONFIG
         "   -C, --print-config        print the builtin default config to "
         "stdout\n"
         "                             e.g. 'conky -C > ~/.conkyrc' will "
         "create a new default config\n"
#endif
         "   -d, --daemonize           daemonize, fork to background\n"
         "   -h, --help                help\n"
         "   --doctor                 report planned display backends and "
         "Wayland shell protocols\n"
#if defined(BUILD_X11) || defined(BUILD_WAYLAND)
         "   -X, --display=DISPLAY     display to use (X11 display or Wayland "
         "output)\n"
#endif /* BUILD_X11 || BUILD_WAYLAND */
#ifdef BUILD_X11
         "   -a, --alignment=ALIGNMENT text alignment on screen, "
         "{top,bottom,middle}_{left,right,middle}\n"
         "   -m, --xinerama-head=N     Xinerama monitor index (0=first)\n"
         "   -f, --font=FONT           font to use\n"
#ifdef OWN_WINDOW
         "   -o, --own-window          create own window to draw\n"
#endif
         "   -b, --double-buffer       double buffer (prevents flickering)\n"
         "   -w, --window-id=WIN_ID    window id to draw\n"
         "   -x X                      x position\n"
         "   -y Y                      y position\n"
#endif /* BUILD_X11 */
         "   -t, --text=TEXT           text to render, remember single quotes, "
         "like -t '$uptime'\n"
         "   -u, --interval=SECS       update interval\n"
         "   -i COUNT                  number of times to update " PACKAGE_NAME
         " (and quit)\n"
         "   -p, --pause=SECS          pause for SECS seconds at startup "
         "before doing anything\n"
#if defined(__linux__) || defined(__FreeBSD__) ||        \
    defined(__FreeBSD_kernel__) || defined(__HAIKU__) || \
    defined(__NetBSD__) || defined(__OpenBSD__)
         "   -U, --unique              only one conky process can be created\n"
#endif /* Linux || FreeBSD || Haiku || NetBSD || OpenBSD */
         ,
         prog_name);
}

inline void reset_optind() {
#if defined(__FreeBSD__) || defined(__FreeBSD_kernel__) || \
    defined(__OpenBSD__) || defined(__DragonFly__)
  optind = optreset = 1;
#else
  optind = 0;
#endif
}

void clean_up(void);             // defined in conky.cc
void handle_terminate();         // defined in conky.cc
void populate_system_details();  // defined in system-details.cc

static const char *backend_name(conky::output_t output) {
  switch (output) {
    case conky::output_t::WAYLAND:
      return "wayland";
    case conky::output_t::X11:
      return "x11";
    case conky::output_t::NCURSES:
      return "ncurses";
    case conky::output_t::HTTP:
      return "http";
    case conky::output_t::FILE:
      return "file";
    case conky::output_t::CONSOLE:
      return "console";
    case conky::output_t::OUTPUT_COUNT:
      return "unknown";
  }
  return "unknown";
}

static void print_backends(const char *key,
                           const std::set<conky::output_t> &outputs) {
  std::cout << key << '=';
  if (outputs.empty()) {
    std::cout << "none";
  } else {
    bool first = true;
    for (auto output : outputs) {
      if (!first) { std::cout << ','; }
      first = false;
      std::cout << backend_name(output);
    }
  }
  std::cout << '\n';
}
#ifdef BUILD_WAYLAND
template <typename T, typename Traits = conky::lua_traits<T>>
bool validate_raw_setting(lua::state &l, const char *name) {
  lua::stack_sentry sentry(l);
  l.getglobal("conky");
  l.getfield(-1, "config");
  l.getfield(-1, name);
  if (l.isnil(-1)) { return true; }
  if (l.type(-1) != Traits::type) {
    LOG_ERROR("invalid value for setting '{}'; expected '{}'", name,
              l.type_name(Traits::type));
    return false;
  }
  return Traits::convert(l, -1, name).second;
}
static bool validate_wayland_doctor_settings(lua::state &l) {
  bool valid = true;
  valid = validate_raw_setting<std::string>(l, "display") && valid;
  valid = validate_raw_setting<bool>(l, "own_window") && valid;
  valid = validate_raw_setting<window_type>(l, "own_window_type") && valid;
  valid = validate_raw_setting<uint16_t, window_hints_traits>(
              l, "own_window_hints") &&
          valid;
  valid = validate_raw_setting<alignment>(l, "alignment") && valid;
  valid = validate_raw_setting<int>(l, "gap_x") && valid;
  valid = validate_raw_setting<int>(l, "gap_y") && valid;
  return valid;
}
#endif  // BUILD_WAYLAND
static bool validate_doctor_config_table(lua::state &l) {
  lua::stack_sentry sentry(l);
  l.getglobal("conky");
  if (l.type(-1) != lua::TTABLE) {
    LOG_ERROR("missing or invalid `conky` table");
    return false;
  }
  l.getfield(-1, "config");
  if (l.type(-1) != lua::TTABLE) {
    LOG_ERROR("missing or invalid `conky.config` table");
    return false;
  }
  return true;
}

static int print_display_doctor(
    const std::optional<std::string> &display, bool own_window_override,
    const std::optional<std::string> &alignment,
    const std::optional<std::string> &gap_x_override,
    const std::optional<std::string> &gap_y_override) {
  state = std::make_unique<lua::state>();
  conky::export_symbols(*state);
  prepare_display_doctor_config();
  if (!validate_doctor_config_table(*state) ||
      !conky::validate_output_selection_settings(*state)) {
    return EXIT_FAILURE;
  }
#if defined(BUILD_X11) || defined(BUILD_WAYLAND)
  if (display.has_value()) {
    state->pushstring(display->c_str());
    display_name.lua_set(*state);
  }
#endif
#ifdef BUILD_X11
  if (alignment.has_value()) {
    state->pushstring(alignment->c_str());
    text_alignment.lua_set(*state);
  }
  if (gap_x_override.has_value()) {
    state->pushinteger(
        parse_integer_option(gap_x_override->c_str(), "X-position"));
    gap_x.lua_set(*state);
  }
  if (gap_y_override.has_value()) {
    state->pushinteger(
        parse_integer_option(gap_y_override->c_str(), "Y-position"));
    gap_y.lua_set(*state);
  }
#endif
#if defined(OWN_WINDOW) || defined(BUILD_WAYLAND)
  if (own_window_override) {
    state->pushboolean(true);
    own_window.lua_set(*state);
  }
#endif

  auto plan = conky::parse_output_settings(*state);
#ifdef BUILD_WAYLAND
  if (plan.selected.contains(conky::output_t::WAYLAND) &&
      !validate_wayland_doctor_settings(*state)) {
    return EXIT_FAILURE;
  }
#endif
  const char *session = "unknown";
  switch (user_system()->session) {
    case conky::info::display_session::x11:
      session = "x11";
      break;
    case conky::info::display_session::wayland:
      session = "wayland";
      break;
    case conky::info::display_session::unknown:
      break;
  }
  std::cout << "Conky display doctor\n"
            << "session=" << session << '\n'
#ifdef BUILD_X11
            << "build.x11=available\n"
#else
            << "build.x11=unavailable\n"
#endif
#ifdef BUILD_WAYLAND
            << "build.wayland=available\n"
#else
            << "build.wayland=unavailable\n"
#endif
            << "config=" << current_config.string() << '\n'
            << "config_evaluation=top-level Lua in the trusted config runs; "
               "setting initializers, lua_load, and Conky hooks are skipped\n"
            << "selection_origin="
            << (plan.explicit_selection ? "explicit output_backend"
                : plan.session_inferred ? "session inference"
                                        : "legacy/ambient/default")
            << '\n';
  print_backends("requested_backend", plan.requested);
  print_backends("candidate_backends", plan.candidates);
  print_backends("planned_backends", plan.selected);
  print_backends("filtered_unbuilt", plan.omitted_unbuilt);
  print_backends("filtered_primary", plan.filtered_primary);
  std::cout << "backend_initialization=not-run; no Conky widgets mapped\n";
#ifdef BUILD_WAYLAND
  if (plan.selected.contains(conky::output_t::WAYLAND)) {
    auto display_value = display_name.get(*state);
    auto probe = conky::probe_wayland_capabilities(display_value);
    std::cout << "wayland_probe=" << (probe.complete ? "complete" : "failed")
              << '\n';
    if (!probe.error.empty()) {
      std::cout << "wayland_probe_error=" << probe.error << '\n';
    }
    if (probe.complete) {
      std::cout << "wayland.xdg_shell=" << (probe.xdg_shell ? "yes" : "no")
                << '\n'
                << "wayland.layer_shell=" << (probe.layer_shell ? "yes" : "no")
                << '\n';
      auto type = own_window_type.get(*state);
      auto hints = own_window_hints.get(*state);
      bool ordinary_role =
          type == window_type::NORMAL || type == window_type::UTILITY;
      auto policy = conky::choose_wayland_shell(
          own_window.get(*state),
          ordinary_role ? (type == window_type::NORMAL
                               ? conky::wayland_window_role::NORMAL
                               : conky::wayland_window_role::UTILITY)
                        : conky::wayland_window_role::POSITIONED,
          TEST_HINT(hints, window_hints::BELOW) ||
              TEST_HINT(hints, window_hints::ABOVE),
          TEST_HINT(hints, window_hints::STICKY), probe.layer_shell,
          probe.xdg_shell);
      const char *shell =
          policy.shell == conky::wayland_shell::LAYER ? "layer-shell"
          : policy.shell == conky::wayland_shell::XDG ? "xdg-shell"
                                                      : "unavailable";
      std::cout << "wayland.planned_shell=" << shell << '\n';
      if (policy.shell == conky::wayland_shell::XDG) {
        std::string limitations =
            "xdg-shell placement is chosen by the compositor, not Conky";
        auto add_limitation = [&limitations](const char *text) {
          limitations += "; ";
          limitations += text;
        };
        if (!ordinary_role) {
          add_limitation(
              "requested desktop/dock/panel placement is unavailable");
        }
        if (TEST_HINT(hints, window_hints::BELOW) ||
            TEST_HINT(hints, window_hints::ABOVE) ||
            TEST_HINT(hints, window_hints::STICKY)) {
          add_limitation(
              "Conky cannot apply the requested stacking or sticky hints with "
              "xdg-shell");
        }
        if (TEST_HINT(hints, window_hints::SKIP_TASKBAR) ||
            TEST_HINT(hints, window_hints::SKIP_PAGER)) {
          add_limitation("requested taskbar/pager exclusions are unavailable");
        }
        if (type == window_type::DOCK || type == window_type::PANEL) {
          add_limitation(
              "requested exclusive work-area reservation is unavailable");
        }
        if (!conky::parse_wayland_display(display_value)
                 .output_selector.empty()) {
          add_limitation("requested monitor targeting is unavailable");
        }
        std::cout << "wayland.limits=" << limitations << '\n';
      } else if (policy.shell == conky::wayland_shell::LAYER) {
        std::cout << "wayland.positioning=layer-shell anchors; alignment="
#if defined(BUILD_X11) || defined(BUILD_WAYLAND)
                  << (text_alignment.is_set(*state) ? "explicit" : "default")
                  << ",gap_x=" << gap_x.get(*state)
                  << ",gap_y=" << gap_y.get(*state)
#else
                  << "configured"
#endif
                  << "; compositor placement policy unverified\n"
                  << "wayland.stacking="
                  << (TEST_HINT(hints, window_hints::ABOVE)    ? "above"
                      : TEST_HINT(hints, window_hints::BELOW)  ? "below"
                      : TEST_HINT(hints, window_hints::STICKY) ? "sticky"
                                                               : "role default")
                  << '\n'
                  << "wayland.reservation="
                  << (type == window_type::DOCK || type == window_type::PANEL
                          ? "requested for dock/panel; compositor behavior "
                            "unverified"
                          : "not requested by this window type")
                  << '\n';
      } else if (probe.layer_shell) {
        std::cout << "wayland.limits=the configured toplevel role requires "
                     "xdg-shell, which the compositor did not advertise\n";
      } else {
        std::cout << "wayland.limits=the compositor did not advertise "
                     "xdg-shell or wlr-layer-shell; Wayland cannot start\n";
      }
      auto target = conky::parse_wayland_display(display_value).output_selector;
      std::cout << "wayland.monitor_target="
                << (target.empty() ? "compositor default"
                    : policy.shell == conky::wayland_shell::XDG
                        ? "requested; xdg-shell cannot target a specific "
                          "output"
                    : policy.shell == conky::wayland_shell::LAYER
                        ? "requested; output match not probed"
                        : "requested; no compatible shell")
                << '\n';
    }
  } else if (plan.omitted_unbuilt.contains(conky::output_t::WAYLAND)) {
    std::cout << "wayland_probe=not-run (Wayland backend is not built)\n";
  } else {
    std::cout << "wayland_probe=not-requested\n";
  }
#else
  std::cout << "wayland_probe=not-built\n";
#endif
  std::cout << "xwayland=not-probed\n";
  return EXIT_SUCCESS;
}

int main(int argc, char **argv) {
  conky::log::init_logger();
  std::set_terminate(&handle_terminate);

#ifdef BUILD_I18N
  setlocale(LC_ALL, "");
  bindtextdomain(PACKAGE_NAME, LOCALE_DIR);
  textdomain(PACKAGE_NAME);
#endif
  populate_system_details();

  argc_copy = argc;
  argv_copy = argv;
  g_sigterm_pending = 0;
  g_sighup_pending = 0;
  bool doctor_mode = false;
  g_sigusr2_pending = 0;

  std::optional<std::string> doctor_display;
  bool doctor_own_window = false;
  std::optional<std::string> doctor_alignment;
  std::optional<std::string> doctor_gap_x;
  std::optional<std::string> doctor_gap_y;
  bool unique_process = false;
  bool check_requested = false;
  bool syntax_only = false;

#ifdef BUILD_CURL
  struct curl_global_initializer {
    curl_global_initializer() {
      if (curl_global_init(CURL_GLOBAL_ALL)) {
        LOG_WARNING("failed to initialize curl, curl variables may not work");
      }
    }
    ~curl_global_initializer() { curl_global_cleanup(); }
  };
  curl_global_initializer curl_global;
#endif

  /* handle command line parameters that don't change configs */
#ifdef BUILD_X11
  if (!setlocale(LC_CTYPE, "")) {
    LOG_WARNING("can't set the specified locale, check LANG, LC_CTYPE, LC_ALL");
  }
#endif /* BUILD_X11 */
  opterr = 0;
  while (1) {
    int c = getopt_long(argc, argv, getopt_string, longopts, nullptr);

    if (c == -1) { break; }

    switch (c) {
      case 'D':
        conky::log::log_more();
        break;
      case 'L':
        conky::log::log_less();
        break;
      case 'v':
        print_version();
        return EXIT_SUCCESS;
      case 'V':
        print_short_version();
        return EXIT_SUCCESS;
      case option_list_devices:
#if !defined(__linux__) && !defined(BUILD_NVIDIA_NVML)
        std::cout << "No hardware discovery providers in this build.\n";
#endif
#ifdef __linux__
        conky::hwmon::list_devices(std::cout, {});
#endif
#ifdef BUILD_NVIDIA_NVML
        list_nvml_devices(std::cout);
        shutdown_nvml();
#endif
        return EXIT_SUCCESS;
      case 'c':
        current_config = optarg;
        break;
      case check_config_option:
        check_requested = true;
        syntax_only = optarg != nullptr;
        if (syntax_only && std::string_view(optarg) != "syntax") {
          LOG_ERROR("unknown --check-config mode '{}'; expected 'syntax'",
                    optarg);
          return EXIT_FAILURE;
        }
        break;
      case 'q':
        conky::log::set_quiet();
        if (freopen("/dev/null", "w", stderr) == nullptr) {
          SYSTEM_ERR("could not open /dev/null as stderr");
        }
        break;
      case 'h':
        print_help(argv[0]);
        return 0;
#ifdef BUILD_BUILTIN_CONFIG
      case 'C':
        std::cout << defconfig;
        return 0;
#endif
#if defined(BUILD_X11) || defined(BUILD_WAYLAND)
      case 'X':
        doctor_display = optarg;
        break;
#endif
#ifdef OWN_WINDOW
      case 'o':
        doctor_own_window = true;
        break;
#endif
#ifdef BUILD_X11
      case 'a':
        doctor_alignment = optarg;
        break;
      case 'x':
        doctor_gap_x = optarg;
        break;
      case 'y':
        doctor_gap_y = optarg;
        break;
#endif
#ifdef BUILD_X11
      case 'w':
        window.window = strtol(optarg, nullptr, 0);
        break;
#endif /* BUILD_X11 */
#if defined(__linux__) || defined(__FreeBSD__) ||        \
    defined(__FreeBSD_kernel__) || defined(__HAIKU__) || \
    defined(__NetBSD__) || defined(__OpenBSD__)
      case 'U':
        unique_process = true;
        break;
#endif /* Linux || FreeBSD || Haiku || NetBSD || OpenBSD */
      case option_doctor:
        doctor_mode = true;
        break;
      case '?':
        if (optopt != 0) {
          LOG_ERROR("unknown option: '-{}'; try --help",
                    static_cast<char>(optopt));
        } else {
          LOG_ERROR("unknown option: '{}'; try --help", argv[optind - 1]);
        }
        return EXIT_FAILURE;
    }
  }
  if (doctor_mode && check_requested) {
    LOG_ERROR("--doctor and --check-config cannot be used together");
    return EXIT_FAILURE;
  }
  if (doctor_mode) {
    try {
      return print_display_doctor(doctor_display, doctor_own_window,
                                  doctor_alignment, doctor_gap_x, doctor_gap_y);
    } catch (const std::exception &e) {
      std::cerr << PACKAGE_NAME " --doctor: " << e.what() << '\n';
      return EXIT_FAILURE;
    }
  }

  if (check_requested) {
    try {
      check_config(argc, argv, syntax_only);
      return EXIT_SUCCESS;
    } catch (const std::exception &error) {
      std::cerr << PACKAGE_NAME ": " << error.what() << '\n';
      return EXIT_FAILURE;
    }
  }

#if defined(__linux__) || defined(__FreeBSD__) ||        \
    defined(__FreeBSD_kernel__) || defined(__HAIKU__) || \
    defined(__NetBSD__) || defined(__OpenBSD__)
  if (unique_process && is_conky_already_running()) {
    LOG_INFO("another conky instance is already running");
    return 0;
  }
#endif /* Linux || FreeBSD || Haiku || NetBSD || OpenBSD */

  try {
    set_current_config();

    state = std::make_unique<lua::state>();

    conky::export_symbols(*state);

    setup_inotify();

    initialisation(argc, argv);

    first_pass = 0; /* don't ever call fork() again */

    main_loop();
  } catch (std::exception &e) {
    std::cerr << PACKAGE_NAME ": " << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  conky::shutdown_display_outputs();

#ifdef BSD_COMMON
  bsdcommon::deinit_kvm();
#endif

// TODO(gmb): Move this to bsdcommon and remove external kd.
#if defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
  kvm_close(kd);
#endif

#ifdef LEAKFREE_NCURSES
  _nc_free_and_exit(0);  // hide false memleaks
#endif
  return 0;
}
