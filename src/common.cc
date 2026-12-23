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

#include "common.h"

#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <pwd.h>
#include <semaphore.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <vector>

#include "config.h"
#include "conky.h"
#include "content/specials.h"
#include "content/temphelper.h"
#include "core.h"
#include "data/fs.h"
#include "data/misc.h"
#include "data/network/net_stat.h"
#include "data/timeinfo.h"
#include "data/top.h"
#include "logging.h"

#if defined(_POSIX_C_SOURCE) && !defined(__OpenBSD__) && !defined(__HAIKU__)
#include <wordexp.h>
#endif

/* check for OS and include appropriate headers */
#if defined(__linux__)
#include "data/os/linux.h"
#elif defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
#include "data/os/freebsd.h"
#elif defined(__DragonFly__)
#include "data/os/dragonfly.h"
#elif defined(__OpenBSD__)
#include "data/os/openbsd.h"
#elif defined(__NetBSD__)
#include "data/os/netbsd.h"
#elif defined(__APPLE__) && defined(__MACH__)
#include "data/os/darwin.h"  // strings.h
#endif

#include "update-cb.hh"

#ifdef BUILD_CURL
#include "data/network/ccurl_thread.h"
#endif /* BUILD_CURL */

/* folds a string over top of itself, like so:
 *
 * if start is "blah", and you call it with count = 1, the result will be "lah"
 */
void strfold(char *start, int count) {
  char *curplace;
  for (curplace = start + count; *curplace != 0; curplace++) {
    *(curplace - count) = *curplace;
  }
  *(curplace - count) = 0;
}

#ifndef HAVE_STRNDUP
// use our own strndup() if it's not available
char *strndup(const char *s, size_t n) {
  if (strlen(s) > n) {
    char *ret = malloc(n + 1);
    strncpy(ret, s, n);
    ret[n] = 0;
    return ret;
  } else {
    return strdup(s);
  }
}
#endif /* HAVE_STRNDUP */

int update_uname() {
  uname(&info.uname_s);

#if defined(__DragonFly__)
  {
    size_t desc_n;
    char desc[256];

    if (sysctlbyname("kern.version", nullptr, &desc_n, NULL, 0) == -1 ||
        sysctlbyname("kern.version", desc, &desc_n, nullptr, 0) == -1)
      LOG_ERROR("kern.version: {}", strerror(errno));
    else {
      char *start = desc;
      strsep(&start, " ");
      strcpy(info.uname_v, strsep(&start, " "));
    }

    if (errno == ENOMEM) printf("desc_n %zu\n", desc_n);
  }
#endif

  return 0;
}

double get_time() {
  struct timespec tv{};
#ifdef _POSIX_MONOTONIC_CLOCK
  clock_gettime(CLOCK_MONOTONIC, &tv);
#else
  clock_gettime(CLOCK_REALTIME, &tv);
#endif
  return tv.tv_sec + (tv.tv_nsec * 1e-9);
}

/* Wall-clock (CLOCK_REALTIME) time in seconds. get_time() uses a monotonic
 * clock for robust interval timing, but its second boundaries are offset from
 * wall-clock seconds by an arbitrary, slowly drifting amount. Use this to
 * align the update schedule to real-second boundaries so that displayed clocks
 * (e.g. ${time}) tick on the wall second instead of lagging by that offset. */
double get_realtime() {
  struct timespec tv{};
  clock_gettime(CLOCK_REALTIME, &tv);
  return tv.tv_sec + (tv.tv_nsec * 1e-9);
}

namespace {
struct expanded_file_path {
  std::filesystem::path canonical;
  std::filesystem::path expanded;
};

#if defined(_POSIX_C_SOURCE) && !defined(__OpenBSD__) && !defined(__HAIKU__)
expanded_file_path expand_file_path(const std::string &source,
                                    bool allow_commands) {
  wordexp_t p;
  std::string checked = std::string(source);
  std::string::size_type n = 0;
  while ((n = checked.find(" ", n)) != std::string::npos) {
    checked.replace(n, 1, "\\ ");
    n += 2;
  }
  if (wordexp(checked.c_str(), &p, allow_commands ? 0 : WRDE_NOCMD) != 0) {
    return {};
  }
  std::filesystem::path path = p.we_wordc ? p.we_wordv[0] : "";
  wordfree(&p);
  if (path.empty()) { return {}; }
  std::error_code error;
  auto canonical = std::filesystem::weakly_canonical(path, error);
  if (error) {
    // permission issues or a path that is too long
    LOG_WARNING("can't canonicalize path '{}': {}", source, error.message());
    canonical = path;
  }
  return {std::move(canonical), std::move(path)};
}
#else
// TODO: Use this implementation once it's finished.
// `wordexp` calls shell which is inconsistent across different environments.
expanded_file_path expand_file_path(const std::string &source,
                                    bool /*allow_commands*/) {
  /*
  Wordexp (via default shell) does:
  - [x] tilde substitution `~`
  - [x] variable substitution (via `variable_substitute`)
  - [ ] command substitution `$(command)`
    - exec.cc does execution already; missing recursive descent parser for
      $(...) because they can be nested and mixed with self & other expressions
      from this list
  - [ ] [arithmetic
    expansion](https://www.gnu.org/software/bash/manual/html_node/Arithmetic-Expansion.html)
    `$((10 + 2))`
    - would be nice to have for other things as well, could possibly use lua and
      replace stuff like $VAR and $(...) with equivalent functions.
  - [ ] [field
    splitting](https://www.gnu.org/software/bash/manual/html_node/Word-Splitting.html)
  - [ ] wildcard expansion
  - [ ] quote removal Extra:
  - canonicalization added
  */
  try {
    std::filesystem::path path = variable_substitute(tilde_expand(source));
    auto canonical =
        std::filesystem::weakly_canonical(std::filesystem::absolute(path));
    return {std::move(canonical), std::move(path)};
  } catch (const std::filesystem::filesystem_error &e) {
    // file not found or permission issues
    LOG_WARNING("can't canonicalize path '{}': {}", source, e.what());
    return {source, {}};
  }
}
#endif
}  // namespace

std::filesystem::path to_real_path(const std::string &source,
                                   bool allow_commands) {
  return expand_file_path(source, allow_commands).canonical;
}

config_resource_path resolve_config_resource(const std::string &source,
                                             bool allow_commands) {
  auto [canonical, expanded] = expand_file_path(source, allow_commands);
  if (expanded.is_absolute()) { expanded.clear(); }
  return {std::move(canonical), std::move(expanded)};
}

std::filesystem::path config_resource_path::fallback_if_missing() const {
  if (relative.empty() || !current_config.has_parent_path() ||
      current_config == "/dev/stdin") {
    return {};
  }
  // Do not replace an existing file that the loader could not read or parse.
  std::error_code error;
  if (std::filesystem::symlink_status(primary, error).type() !=
          std::filesystem::file_type::not_found ||
      error == std::errc::not_a_directory) {
    return {};
  }
  return std::filesystem::weakly_canonical(
      current_config.parent_path() / relative, error);
}

int open_fifo(const char *file, int *reported) {
  int fd = 0;

  fd = open(file, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

  if (fd == -1) {
    if ((reported == nullptr) || *reported == 0) {
      LOG_ERROR("can't open fifo '{}': {}", file, strerror(errno));
      if (reported != nullptr) { *reported = 1; }
    }
    return -1;
  }

  return fd;
}

FILE *open_file(const char *file, int *reported) {
  FILE *fp = nullptr;

  fp = fopen(file, "re");

  if (fp == nullptr) {
    if ((reported == nullptr) || *reported == 0) {
      LOG_ERROR("can't open file '{}': {}", file, strerror(errno));
      if (reported != nullptr) { *reported = 1; }
    }
    return nullptr;
  }

  return fp;
}

std::filesystem::path get_cwd() {
  char *cwd;
  char buffer[1024];

  // Attempt to get the current working directory
  cwd = getcwd(buffer, sizeof(buffer));
  if (cwd == NULL) {
    LOG_ERROR("can't get current working directory: {}", strerror(errno));
    LOG_DEBUG("returning '.' as PWD fallback");
    return std::string(".");
  }

  return std::string(buffer);
}

std::string current_username() {
  const char *user = std::getenv("USER");

  if (!user) {
    LOG_ERROR(
        "can't determine current user (USER environment variable not set)");
    return std::string();
  }

  return std::string(user);
}

std::optional<std::filesystem::path> user_home(const std::string &username) {
  if (username == current_username()) {
    const char *home = std::getenv("HOME");
    if (home) { return std::filesystem::path(home); }
  }

  struct passwd *pw = getpwnam(username.c_str());
  if (!pw) {
    LOG_DEBUG(
        "can't determine HOME directory for user '{}' (neither w/ HOME nor "
        "getpwnam)",
        username);
    return std::nullopt;
  }
  return std::filesystem::path(pw->pw_dir);
}
std::optional<std::filesystem::path> user_home() {
  return user_home(current_username());
}

std::string tilde_expand(const std::string &unexpanded) {
  if (!unexpanded.starts_with('~')) { return unexpanded; }
  if (unexpanded.length() == 1) {
    auto home = user_home();
    if (home->empty()) {
      LOG_WARNING(
          "can't expand '~' path because user_home couldn't locate home "
          "directory");
      return unexpanded;
    }
    return home.value();
  }
  char next = unexpanded.at(1);
  if (next == '/') {
    auto home = user_home();
    if (home->empty()) {
      LOG_WARNING(
          "can't expand '~' path because user_home couldn't locate home "
          "directory");
      return unexpanded;
    }
    return home.value().string() + unexpanded.substr(1);
  }
  if (next == '+') { return get_cwd().string() + unexpanded.substr(2); }
  // if (next == '-') {
  //   auto oldpwd = std::getenv("OLDPWD");
  //   if (oldpwd == nullptr) {
  //     return unexpanded;
  //   }
  //   return std::string(oldpwd) + unexpanded.substr(2);
  // }
  // ~+/-N is tied to bash functionality
  if (std::isalpha(next)) {  // handles ~USERNAME
    auto name_end = unexpanded.find_first_of('/', 1);
    std::string name;
    if (name_end == std::string::npos) {
      name = unexpanded.substr(1);
      name_end = unexpanded.length();
    } else {
      name = unexpanded.substr(1, name_end - 1);
    }
    auto home = user_home(name);
    if (home->empty()) { return unexpanded; }
    return home.value().string() + unexpanded.substr(name_end);
  }
  return unexpanded;
}

std::string variable_substitute(std::string s) {
  std::string::size_type pos = 0;
  while ((pos = s.find('$', pos)) != std::string::npos) {
    if (pos + 1 >= s.size()) { break; }

    if (s[pos + 1] == '$') {
      s.erase(pos, 1);
      ++pos;
    } else {
      std::string var;
      std::string::size_type l = 0;

      if (isalpha(static_cast<unsigned char>(s[pos + 1])) != 0) {
        l = 1;
        while (pos + l < s.size() &&
               (isalnum(static_cast<unsigned char>(s[pos + l])) != 0)) {
          ++l;
        }
        var = s.substr(pos + 1, l - 1);
      } else if (s[pos + 1] == '{') {
        l = s.find('}', pos);
        if (l == std::string::npos) { break; }
        l -= pos - 1;
        var = s.substr(pos + 2, l - 3);
      } else {
        ++pos;
      }

      if (l != 0u) {
        s.erase(pos, l);
        const char *val = getenv(var.c_str());
        if (val != nullptr) {
          s.insert(pos, val);
          pos += strlen(val);
        }
      }
    }
  }

  return s;
}

void format_seconds(char *buf, unsigned int n, long seconds) {
  long days;
  int hours, minutes;

  if (times_in_seconds.get(*state)) {
    snprintf(buf, n, "%ld", seconds);
    return;
  }

  days = seconds / 86400;
  seconds %= 86400;
  hours = seconds / 3600;
  seconds %= 3600;
  minutes = seconds / 60;
  seconds %= 60;

  if (days > 0) {
    snprintf(buf, n, "%ldd %dh %dm", days, hours, minutes);
  } else {
    snprintf(buf, n, "%dh %dm %lds", hours, minutes, seconds);
  }
}

void format_seconds_short(char *buf, unsigned int n, long seconds) {
  long days;
  int hours, minutes;

  if (times_in_seconds.get(*state)) {
    snprintf(buf, n, "%ld", seconds);
    return;
  }

  days = seconds / 86400;
  seconds %= 86400;
  hours = seconds / 3600;
  seconds %= 3600;
  minutes = seconds / 60;
  seconds %= 60;

  if (days > 0) {
    snprintf(buf, n, "%ldd %dh", days, hours);
  } else if (hours > 0) {
    snprintf(buf, n, "%dh %dm", hours, minutes);
  } else {
    snprintf(buf, n, "%dm %lds", minutes, seconds);
  }
}

conky::simple_config_setting<bool> no_buffers("no_buffers", true, true);
conky::simple_config_setting<std::string> bar_fill("console_bar_fill", "#",
                                                   false);
conky::simple_config_setting<std::string> bar_unfill("console_bar_unfill", ".",
                                                     false);
conky::simple_config_setting<std::string> github_token("github_token", "",
                                                       false);

std::size_t scan_cpu_index(const char *str) {
  if (str == nullptr || *str == '\0') { return 1; }
  const char *end = str + std::strlen(str);

  while (str != end && std::isspace(static_cast<unsigned char>(*str))) {
    ++str;
  }
  if (str == end) { return 1; }

  std::size_t result;
  auto [ptr, error_const] = std::from_chars(str, end, result);
  while (ptr != end && std::isspace(static_cast<unsigned char>(*ptr))) {
    ++ptr;
  }

  bool valid = error_const == std::errc{} &&
               ptr == end &&  // consume entire string
               result >= 1 && result <= info.cpu_count;

  if (!valid) {
    LOG_WARNING("invalid CPU number '{}', falling back to CPU 1", str);
    return 1;
  }

  return result;
}

void update_stuff() {
  /* clear speeds, addresses and up status in case device was removed and
   *  doesn't get updated */

#ifdef HAVE_OPENMP
#pragma omp parallel for schedule(dynamic, 10)
#endif /* HAVE_OPENMP */
  for (int i = 0; i < MAX_NET_INTERFACES; ++i) {
    if (netstats[i].dev != nullptr) {
      netstats[i].up = 0;
      netstats[i].recv_speed = 0.0;
      netstats[i].trans_speed = 0.0;
      netstats[i].addr.sa_data[2] = 0;
      netstats[i].addr.sa_data[3] = 0;
      netstats[i].addr.sa_data[4] = 0;
      netstats[i].addr.sa_data[5] = 0;
    }
  }

  /* this is a stub on all platforms except solaris */
  prepare_update();

  /* if you registered a callback with conky::register_cb, this will run it */
  conky::run_all_callbacks();

#if !defined(__linux__)
  /* XXX: move the following into the update_meminfo() functions? */
  if (no_buffers.get(*state)) {
    info.mem -= info.bufmem;
    info.memeasyfree += info.bufmem;
  }
#endif
}

/* Ohkie to return negative values for temperatures */
int round_to_int_temp(float f) { return static_cast<int>(f); }
/* Don't return negative values for cpugraph, bar, gauge, percentage.
 * Causes unreasonable numbers to show */
unsigned int round_to_positive_int(float f) {
  if (f >= 0.0) { return static_cast<int>(f + 0.5); }
  return 0;
}

void scan_loadavg_arg(struct text_object *obj, const char *arg) {
  obj->data.i = 0;
  if ((arg != nullptr) && (arg[1] == 0) &&
      (isdigit(static_cast<unsigned char>(arg[0])) != 0)) {
    obj->data.i = strtol(arg, nullptr, 10);
    if (obj->data.i > 3 || obj->data.i < 1) {
      LOG_WARNING("loadavg arg '{}' out of range, expected 1-3", arg);
      obj->data.i = 0;
    }
  }
  /* convert to array index (or the default (-1)) */
  obj->data.i--;
}

void print_loadavg(struct text_object *obj, char *p, unsigned int p_max_size) {
  float *v = info.loadavg;

  if (obj->data.i < 0) {
    snprintf(p, p_max_size, "%.2f %.2f %.2f", v[0], v[1], v[2]);
  } else {
    snprintf(p, p_max_size, "%.2f", v[obj->data.i]);
  }
}

void scan_no_update(struct text_object *obj, const char *arg) {
  obj->data.s = static_cast<char *>(malloc(text_buffer_size.get(*state)));
  {
    temporary_specials guard;
    evaluate(arg, obj->data.s, text_buffer_size.get(*state));
  }

  /* Specials evaluated at scan time cannot work: their special nodes are
   * reused/overwritten by the first generate_text() pass, while the cached
   * SPECIAL_CHAR markers keep desyncing the specials list. Strip them. */
  char *src = obj->data.s;
  char *dst = obj->data.s;
  bool stripped = false;
  while (*src != 0) {
    if (*src == SPECIAL_CHAR) {
      stripped = true;
    } else {
      *dst++ = *src;
    }
    src++;
  }
  *dst = 0;
  if (stripped) {
    // eval/execp can scan this every update. Keep one warning per
    // configuration, including nested evaluations, and allow it again after a
    // config reload.
    static char warning_key;
    lua::stack_sentry restore_stack(*state);
    state->checkstack(2);
    state->pushlightuserdata(&warning_key);
    state->rawget(lua::REGISTRYINDEX);
    if (!state->toboolean(-1)) {
      state->pop();
      state->pushlightuserdata(&warning_key);
      state->pushboolean(true);
      state->rawset(lua::REGISTRYINDEX);
      LOG_WARNING(
          "$no_update does not support special objects (e.g. ${color}); "
          "they are ignored");
    }
  }

  obj->data.s =
      static_cast<char *>(realloc(obj->data.s, strlen(obj->data.s) + 1));
}

void free_no_update(struct text_object *obj) { free(obj->data.s); }

void print_no_update(struct text_object *obj, char *p,
                     unsigned int p_max_size) {
  snprintf(p, p_max_size, "%s", obj->data.s);
}

#ifdef BUILD_GUI
void scan_loadgraph_arg(struct text_object *obj, const char *arg) {
  scan_graph(obj, arg, 0, FALSE, "load");
}

double loadgraphval(struct text_object *obj) {
  (void)obj;

  return info.loadavg[0];
}
#endif /* BUILD_GUI */

uint8_t cpu_percentage(struct text_object *obj) {
  if (static_cast<unsigned int>(obj->data.i) > info.cpu_count) {
    USER_ERR(
        "attempting to use more CPUs than you have (requested CPU {}, but only "
        "{} available)",
        obj->data.i, info.cpu_count);
  }
  if (info.cpu_usage != nullptr) {
    return round_to_positive_int(info.cpu_usage[obj->data.i] * 100.0);
  }
  return 0;
}

double cpu_barval(struct text_object *obj) {
  if (static_cast<unsigned int>(obj->data.i) > info.cpu_count) {
    USER_ERR(
        "attempting to use more CPUs than you have (requested CPU {}, but only "
        "{} available)",
        obj->data.i, info.cpu_count);
  }
  if (info.cpu_usage != nullptr) { return info.cpu_usage[obj->data.i]; }
  return 0.;
}

#define PRINT_HR_GENERATOR(name)                                     \
  void print_##name(struct text_object *obj, char *p,                \
                    unsigned int p_max_size) {                       \
    human_readable(apply_base_multiplier(obj->data.s, info.name), p, \
                   p_max_size);                                      \
  }

PRINT_HR_GENERATOR(memwithbuffers)
PRINT_HR_GENERATOR(memeasyfree)
PRINT_HR_GENERATOR(legacymem)
PRINT_HR_GENERATOR(memactive)
PRINT_HR_GENERATOR(meminactive)
PRINT_HR_GENERATOR(memfree)
PRINT_HR_GENERATOR(memmax)
PRINT_HR_GENERATOR(memdirty)
PRINT_HR_GENERATOR(shmem)
PRINT_HR_GENERATOR(memavail)
PRINT_HR_GENERATOR(memwired)
PRINT_HR_GENERATOR(memlaundry)
PRINT_HR_GENERATOR(swap)
PRINT_HR_GENERATOR(swapfree)
PRINT_HR_GENERATOR(swapmax)

static unsigned long long memory_value(const struct text_object *obj) {
  switch (obj == nullptr ? memory_metric::used
                         : static_cast<memory_metric>(obj->data.i)) {
    case memory_metric::buffered:
      return info.memwithbuffers;
    case memory_metric::easyfree:
      return info.memeasyfree;
    case memory_metric::legacy:
      return info.legacymem;
    case memory_metric::free:
      return info.memfree;
    case memory_metric::dirty:
      return info.memdirty;
    case memory_metric::available:
      return info.memavail;
    case memory_metric::used:
      return info.mem;
  }
  return info.mem;
}

void print_mem(struct text_object *obj, char *p, unsigned int p_max_size) {
  human_readable(apply_base_multiplier("", memory_value(obj)), p, p_max_size);
}

void print_mem_si(struct text_object *obj, char *p, unsigned int p_max_size) {
  human_readable(apply_base_multiplier("si", memory_value(obj)), p, p_max_size);
}

uint8_t mem_percentage(struct text_object *obj) {
  const auto mem = memory_value(obj);
  if (info.memmax == 0) { return 0; }
  if (mem >= info.memmax) { return 100; }
  // Keep truncating fractional percentages, without multiplying a potentially
  // very large counter in integer arithmetic.
  return static_cast<uint8_t>(static_cast<long double>(mem) * 100 /
                              info.memmax);
}

static double memory_fraction(unsigned long long mem) {
  return info.memmax != 0u
             ? static_cast<double>(std::min(mem, info.memmax)) / info.memmax
             : 0;
}

double mem_barval(struct text_object *obj) {
  return memory_fraction(memory_value(obj));
}

double mem_with_buffers_barval(struct text_object *obj) {
  (void)obj;
  return memory_fraction(info.memwithbuffers);
}

uint8_t swap_percentage(struct text_object *obj) {
  (void)obj;

  return (info.swapmax != 0u
              ? round_to_positive_int(info.swap * 100 / info.swapmax)
              : 0);
}

double swap_barval(struct text_object *obj) {
  (void)obj;

  return info.swapmax != 0u ? (static_cast<double>(info.swap) / info.swapmax)
                            : 0;
}

void print_kernel(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  snprintf(p, p_max_size, "%s", info.uname_s.release);
}

void print_machine(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  snprintf(p, p_max_size, "%s", info.uname_s.machine);
}

void print_nodename(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  snprintf(p, p_max_size, "%s", info.uname_s.nodename);
}

void print_nodename_short(struct text_object *obj, char *p,
                          unsigned int p_max_size) {
  (void)obj;
  snprintf(p, p_max_size, "%s", info.uname_s.nodename);
  for (int i = 0; p[i] != 0; i++) {
    if (p[i] == '.') {
      p[i] = 0;
      break;
    }
  }
}

void print_sysname(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  snprintf(p, p_max_size, "%s", info.uname_s.sysname);
}

#if defined(__DragonFly__)
void print_version(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  snprintf(p, p_max_size, "%s", info.uname_v);
}
#endif

void print_uptime(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  format_seconds(p, p_max_size, static_cast<int>(info.uptime));
}

void print_uptime_short(struct text_object *obj, char *p,
                        unsigned int p_max_size) {
  (void)obj;
  format_seconds_short(p, p_max_size, static_cast<int>(info.uptime));
}

void print_processes(struct text_object *obj, char *p,
                     unsigned int p_max_size) {
  (void)obj;
  spaced_print(p, p_max_size, "%hu", 4, info.procs);
}

void print_running_processes(struct text_object *obj, char *p,
                             unsigned int p_max_size) {
  (void)obj;
  spaced_print(p, p_max_size, "%hu", 4, info.run_procs);
}

void print_running_threads(struct text_object *obj, char *p,
                           unsigned int p_max_size) {
  (void)obj;
  spaced_print(p, p_max_size, "%hu", 4, info.run_threads);
}

void print_threads(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  spaced_print(p, p_max_size, "%hu", 4, info.threads);
}

void print_buffers(struct text_object *obj, char *p, unsigned int p_max_size) {
  human_readable(apply_base_multiplier(obj->data.s, info.buffers), p,
                 p_max_size);
}

void print_cached(struct text_object *obj, char *p, unsigned int p_max_size) {
  human_readable(apply_base_multiplier(obj->data.s, info.cached), p,
                 p_max_size);
}

void print_free_bufcache(struct text_object *obj, char *p,
                         unsigned int p_max_size) {
  human_readable(apply_base_multiplier(obj->data.s, info.free_bufcache), p,
                 p_max_size);
}

void print_free_cached(struct text_object *obj, char *p,
                       unsigned int p_max_size) {
  human_readable(apply_base_multiplier(obj->data.s, info.free_cached), p,
                 p_max_size);
}

void print_evaluate(struct text_object *obj, char *p, unsigned int p_max_size) {
  std::vector<char> buf(text_buffer_size.get(*state));
  evaluate(obj->data.s, &buf[0], buf.size());
  evaluate(&buf[0], p, p_max_size);
}

int if_empty_iftest(struct text_object *obj) {
  std::vector<char> buf(max_user_text.get(*state));
  int result = 1;

  generate_text_internal(&(buf[0]), max_user_text.get(*state), *obj->sub);

  if (strlen(&(buf[0])) != 0) { result = 0; }
  return result;
}

static int check_contains(char *f, char *s) {
  int ret = 0;
  FILE *where = open_file(f, nullptr);

  if (where != nullptr) {
    char buf1[256];

    while (fgets(buf1, 256, where) != nullptr) {
      if (strstr(buf1, s) != nullptr) {
        ret = 1;
        break;
      }
    }
    fclose(where);
  } else {
    LOG_DEBUG("could not open file '{}' for contains check", f);
  }
  return ret;
}

int if_existing_iftest(struct text_object *obj) {
  char *spc;
  int result = 0;

  spc = strchr(obj->data.s, ' ');
  if (spc != nullptr) { *spc = 0; }
  if (access(obj->data.s, F_OK) == 0) {
    if (spc == nullptr || (check_contains(obj->data.s, spc + 1) != 0)) {
      result = 1;
    }
  }
  if (spc != nullptr) { *spc = ' '; }
  return result;
}

int if_running_iftest(struct text_object *obj) {
  if (!is_process_running(obj->data.s)) { return 0; }
  return 1;
}

#ifndef __OpenBSD__
void print_acpitemp(struct text_object *obj, char *p, unsigned int p_max_size) {
  temp_print(p, p_max_size, get_acpi_temperature(obj->data.i), TEMP_CELSIUS, 1);
}

void free_acpitemp(struct text_object *obj) { close(obj->data.i); }
#endif /* !__OpenBSD__ */

void print_freq(struct text_object *obj, char *p, unsigned int p_max_size) {
  get_freq(p, p_max_size, "%.0f", 1, obj->data.i);
}

void print_freq_g(struct text_object *obj, char *p, unsigned int p_max_size) {
#ifndef __OpenBSD__
  get_freq(p, p_max_size, "%'.2f", 1000, obj->data.i);
#else
  /* OpenBSD has no such flag (SUSv2) */
  get_freq(p, p_max_size, "%.2f", 1000, obj->data.i);
#endif /* __OpenBSD */
}

#ifndef __OpenBSD__
void print_acpifan(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  get_acpi_fan(p, p_max_size);
}

void print_acpiacadapter(struct text_object *obj, char *p,
                         unsigned int p_max_size) {
  get_acpi_ac_adapter(p, p_max_size,
                      static_cast<const char *>(obj->data.opaque));
}

void print_battery(struct text_object *obj, char *p, unsigned int p_max_size) {
  get_battery_stuff(p, p_max_size, obj->data.s, BATTERY_STATUS);
}

void print_battery_time(struct text_object *obj, char *p,
                        unsigned int p_max_size) {
  get_battery_stuff(p, p_max_size, obj->data.s, BATTERY_TIME);
}

void battery_power_draw(struct text_object *obj, char *p,
                        unsigned int p_max_size) {
  get_battery_power_draw(p, p_max_size, obj->data.s);
}

uint8_t battery_percentage(struct text_object *obj) {
  return get_battery_perct(obj->data.s);
}

void print_battery_short(struct text_object *obj, char *p,
                         unsigned int p_max_size) {
  get_battery_short_status(p, p_max_size, obj->data.s);
}

void print_battery_status(struct text_object *obj, char *p,
                          unsigned int p_max_size) {
  get_battery_stuff(p, p_max_size, obj->data.s, BATTERY_STATUS);
  if (0 == strncmp("charging", p, 8)) {
    snprintf(p, p_max_size, "%s", "charging");
  } else if (0 == strncmp("discharging", p, 11) ||
             0 == strncmp("remaining", p, 9)) {
    snprintf(p, p_max_size, "%s", "discharging");
  } else if (0 == strncmp("charged", p, 7)) {
    snprintf(p, p_max_size, "%s", "charged");
  } else if (0 == strncmp("not present", p, 11) ||
             0 == strncmp("absent/on AC", p, 12)) {
    snprintf(p, p_max_size, "%s", "not present");
  } else if (0 == strncmp("empty", p, 5)) {
    snprintf(p, p_max_size, "%s", "empty");
  } else if (0 == strncmp("unknown", p, 7)) {
    snprintf(p, p_max_size, "%s", "unknown");
  }
}
#endif /* !__OpenBSD__ */

void print_blink(struct text_object *obj, char *p, unsigned int p_max_size) {
  // blinking like this can look a bit ugly if the chars in the font don't have
  // the same width
  std::vector<char> buf(max_user_text.get(*state));
  static int visible = 1;
  static int last_len = 0;
  int i;

  if (visible != 0) {
    generate_text_internal(&(buf[0]), max_user_text.get(*state), *obj->sub);
    last_len = strlen(&(buf[0]));
  } else {
    for (i = 0; i < last_len; i++) { buf[i] = ' '; }
  }

  snprintf(p, p_max_size, "%s", &(buf[0]));
  visible = static_cast<int>(static_cast<int>(visible) == 0);
}

void print_include(struct text_object *obj, char *p, unsigned int p_max_size) {
  std::vector<char> buf(max_user_text.get(*state));

  if (obj->sub == nullptr) { return; }

  generate_text_internal(&(buf[0]), max_user_text.get(*state), *obj->sub);
  snprintf(p, p_max_size, "%s", &(buf[0]));
}

#ifdef BUILD_CURL
namespace {
constexpr char kGithubNotificationsUrl[] =
    "https://api.github.com/notifications";
}

std::string github_notifications_url() { return kGithubNotificationsUrl; }

std::string github_authorization_header(const std::string &token) {
  return "Authorization: Bearer " + token;
}

#define NEW_TOKEN                       \
  "https://github.com/settings/tokens/" \
  "new?scopes=notifications&description=conky-query-github\n"
static size_t read_github_data_cb(char *, size_t, size_t, char *);
static size_t read_github_data_cb(char *data, size_t size, size_t nmemb,
                                  char *p) {
  char *ptr = data;
  size_t sz = nmemb * size;
  size_t z = 0;
  static size_t x = 0;
  static unsigned int skip = 0U;

  for (; z < sz && *ptr; ptr++, z++) {
    if (z + 4 < sz) { /* Verifying up to *(ptr+4) */
      if ('u' == *ptr && 'n' == *(ptr + 1) && 'r' == *(ptr + 2) &&
          'e' == *(ptr + 3)) { /* "unread" */
        ++x;
        skip = 0U;
      }
      if ('m' == *ptr && 'e' == *(ptr + 1) && 's' == *(ptr + 2) &&
          's' == *(ptr + 3) && z + 13 < sz) { /* "message": */
        if ('B' == *(ptr + 10) && 'a' == *(ptr + 11) &&
            'd' == *(ptr + 12)) { /* "Bad credentials" */
          LOG_ERROR("github: bad credentials, generate a new token at {}",
                    NEW_TOKEN);
          snprintf(p, 80, "%s",
                   "GitHub: Bad credentials, generate a new token.");
          skip = 1U;
          break;
        }
        if ('M' == *(ptr + 10) && 'i' == *(ptr + 11) &&
            's' == *(ptr + 12)) { /* Missing the 'notifications' scope. */
          LOG_ERROR(
              "github: missing 'notifications' scope, generate a new token at "
              "{}",
              NEW_TOKEN);
          snprintf(
              p, 80, "%s",
              "GitHub: Missing the notifications scope. Generate a new token.");
          skip = 1U;
          break;
        }
      }
    }
  }
  if (0U == skip) { snprintf(p, 49, "%zu", x); }
  return sz;
}

void print_github(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  static char cached_result[256] = {""};
  static unsigned int last_update = 1U;
  char result[sizeof(cached_result)] = "";
  CURL *curl = nullptr;
  CURLcode res;
  struct curl_slist *headers = nullptr;
  std::string token = github_token.get(*state);

  if (token.empty()) {
    LOG_ERROR(
        "${{github_notifications}} requires a token, generate one at {} and "
        "add github_token='TOKEN' to conky.config",
        NEW_TOKEN);
    snprintf(p, p_max_size, "%s",
             "GitHub notifications requires token, generate a new one.");
    return;
  }

  if (1U != last_update) {
    --last_update;
    snprintf(p, p_max_size, "%s", cached_result);
    return;
  }

  curl_global_init(CURL_GLOBAL_ALL);
  if (nullptr == (curl = curl_easy_init())) { goto error; }
  headers =
      curl_slist_append(headers, github_authorization_header(token).c_str());
  if (headers == nullptr) { goto error; }
  curl_easy_setopt(curl, CURLOPT_URL, github_notifications_url().c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
#if defined(CURLOPT_ACCEPT_ENCODING)
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip");
#else  /* defined(CURLOPT_ACCEPT_ENCODING) */
  curl_easy_setopt(curl, CURLOPT_ENCODING, "gzip");
#endif /* defined(CURLOPT_ACCEPT_ENCODING) */
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "conky-github/1.0");
  curl_easy_setopt(curl, CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, read_github_data_cb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, result);

  res = curl_easy_perform(curl);
  if (CURLE_OK != res) { goto error; }
  snprintf(cached_result, sizeof(cached_result), "%s", result);
  last_update = 60U;

error:
  if (headers != nullptr) { curl_slist_free_all(headers); }
  if (nullptr != curl) { curl_easy_cleanup(curl); }
  curl_global_cleanup();

  snprintf(p, p_max_size, "%s", result);
  if (!isdigit(static_cast<unsigned char>(*result))) { last_update = 1U; }
}
#endif /* BUILD_CURL */

void print_to_bytes(struct text_object *obj, char *p, unsigned int p_max_size) {
  std::vector<char> buf(max_user_text.get(*state));
  long double bytes;
  // 15 characters because we can also have long names (like mega-bytes), plus
  // one to recognize names that are too long
  char unit[17];

  generate_text_internal(&(buf[0]), max_user_text.get(*state), *obj->sub);
  if (sscanf(&(buf[0]), "%Lf%16s", &bytes, unit) == 2 && strlen(unit) < 16) {
    if (strncasecmp("b", unit, 1) == 0) {
      snprintf(&(buf[0]), max_user_text.get(*state), "%Lf", bytes);
    } else if (strncasecmp("k", unit, 1) == 0) {
      snprintf(&(buf[0]), max_user_text.get(*state), "%Lf", bytes * 1024);
    } else if (strncasecmp("m", unit, 1) == 0) {
      snprintf(&(buf[0]), max_user_text.get(*state), "%Lf",
               bytes * 1024 * 1024);
    } else if (strncasecmp("g", unit, 1) == 0) {
      snprintf(&(buf[0]), max_user_text.get(*state), "%Lf",
               bytes * 1024 * 1024 * 1024);
    } else if (strncasecmp("t", unit, 1) == 0) {
      snprintf(&(buf[0]), max_user_text.get(*state), "%Lf",
               bytes * 1024 * 1024 * 1024 * 1024);
    }
  }
  snprintf(p, p_max_size, "%s", &(buf[0]));
}

void print_updates(struct text_object *obj, char *p, unsigned int p_max_size) {
  (void)obj;
  snprintf(p, p_max_size, "%d", get_total_updates());
}

int updatenr_iftest(struct text_object *obj) {
  if (get_total_updates() % get_updatereset() != obj->data.i - 1) { return 0; }
  return 1;
}
