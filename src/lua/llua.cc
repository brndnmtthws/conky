/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Copyright (c) 2009 Toni Spets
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

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <sstream>
#if defined(BUILD_LUA_CAIRO) || defined(BUILD_WAYLAND)
#include <cairo.h>
#endif

#include "../conky.h"
#include "../geometry.h"
#include "../logging.h"
#include "../output/display-http.hh"
#include "../output/display-output.hh"
#include "../output/output-setting.hh"
#include "build.h"
#include "llua.h"

#ifdef BUILD_GUI
#include "../output/gui.h"

#ifdef BUILD_X11
#include "../output/x11.h"
#endif /* BUILD_X11 */

#ifdef BUILD_MOUSE_EVENTS
#include "../mouse-events.h"
#endif /* BUILD_MOUSE_EVENTS */
#endif /* BUILD_GUI */

extern "C" {
#include <tolua++.h>
}

#ifdef HAVE_SYS_INOTIFY_H
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc99-extensions"
#include <sys/inotify.h>
#pragma clang diagnostic pop

void llua_append_notify(const char *name);
void llua_rm_notifies(void);
static int llua_block_notify = 0;
#endif /* HAVE_SYS_INOTIFY_H */

// POSIX compliant
#include <sys/stat.h>

static void llua_load(const char *script);

lua_State *lua_L = nullptr;
static std::recursive_mutex lua_call_mutex;

std::unique_lock<std::recursive_mutex> llua_lock_runtime() {
  return std::unique_lock(lua_call_mutex);
}

namespace {
// Keep the existing legacy space delimiter unless a semicolon is present.
template <typename Callback>
void for_each_lua_script(std::string files, Callback callback) {
  const char delimiter = files.find(';') != std::string::npos ? ';' : ' ';
  for (char &ch : files) {
    if (ch == delimiter) { ch = '\0'; }
  }

  const char *end = files.data() + files.size();
  for (const char *script = files.c_str(); script < end;
       script += strlen(script) + 1) {
    if (*script != '\0') { callback(script); }
  }
}

std::filesystem::path xdg_script_directory() {
  return to_real_path(XDG_CONFIG_FILE, false).parent_path();
}

bool file_exists(const std::filesystem::path &path) {
  struct stat info {};
  return stat(path.c_str(), &info) == 0;
}

std::string script_package_path(std::string package_path) {
  std::string prefix;
  const auto xdg = xdg_script_directory();
  const auto config = current_config.parent_path();
  if (file_exists(xdg)) { prefix += (xdg / "?.lua").string() + ';'; }
  if (config != xdg && file_exists(config)) {
    prefix += (config / "?.lua").string() + ';';
  }
  return prefix + package_path;
}

std::optional<std::filesystem::path> resolve_lua_script(
    const char *script, const std::string &package_path) {
  // Resolution is also used by the syntax validator, so path expansion must
  // not execute shell commands.
  auto path = to_real_path(script, false);
  if (file_exists(path)) { return path; }

  const std::filesystem::path script_path(script);
  if (!script_path.is_absolute()) {
    path = to_real_path((xdg_script_directory() / script_path).string(), false);
    if (file_exists(path)) { return path; }
  }

  std::istringstream templates(package_path);
  for (std::string pattern; std::getline(templates, pattern, ';');) {
    // lua_load accepts full filenames. Strip a template's .lua suffix,
    // while preserving templates such as ?/init.lua.
    if (auto suffix = pattern.find("?.lua"); suffix != std::string::npos) {
      pattern.replace(suffix, 5, "?");
    }
    const auto placeholder = pattern.find('?');
    if (placeholder == std::string::npos) { continue; }
    pattern.replace(placeholder, 1, script);
    path = to_real_path(pattern, false);
    if (file_exists(path)) { return path; }
  }
  return std::nullopt;
}

void validate_lua_scripts(const std::string &files) {
  if (files.empty()) { return; }

  // The config VM can change its package.path, but scripts run in a freshly
  // initialized scripting VM on startup/reload. Use the same default paths.
  lua::state scripts;
  scripts.getglobal("package");
  scripts.rawgetfield(-1, "path");
  const auto package_path = script_package_path(scripts.tostring(-1));
  scripts.pop(2);

  for_each_lua_script(files, [&](const char *script) {
    const auto path = resolve_lua_script(script, package_path);
    if (!path) {
      throw conky::error(
          fmt::format("lua_load '{}': script not found", script));
    }
    try {
      scripts.loadfile(path->c_str());
      scripts.pop();
    } catch (const lua::exception &error) {
      throw conky::error(
          fmt::format("lua_load '{}': {}", script, error.what()));
    }
  });
}

class lua_load_setting : public conky::simple_config_setting<std::string> {
  using Base = conky::simple_config_setting<std::string>;

 protected:
  bool valid(lua::state &l, int index) override {
    if (!Base::valid(l, index)) { return false; }
    if (!l.isnil(index)) { validate_lua_scripts(l.tostring(index)); }
    return true;
  }

  void lua_setter(lua::state &l, bool init) override {
    lua::stack_sentry s(l, -2);

    Base::lua_setter(l, init);

    if (init) { for_each_lua_script(do_convert(l, -1).first, llua_load); }

    ++s;
  }

  void cleanup(lua::state &l) override {
    lua::stack_sentry s(l, -1);
    std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);

#ifdef HAVE_SYS_INOTIFY_H
    llua_rm_notifies();
#endif /* HAVE_SYS_INOTIFY_H */
    lua_close(lua_L);
    lua_L = nullptr;
  }

 public:
  lua_load_setting() : Base("lua_load", std::string(), false) {}
};

lua_load_setting lua_load;

conky::simple_config_setting<std::string> lua_startup_hook("lua_startup_hook",
                                                           std::string(), true);
conky::simple_config_setting<std::string> lua_shutdown_hook("lua_shutdown_hook",
                                                            std::string(),
                                                            true);
#ifdef BUILD_GUI
conky::simple_config_setting<std::string> lua_draw_hook_pre("lua_draw_hook_pre",
                                                            std::string(),
                                                            true);
conky::simple_config_setting<std::string> lua_draw_hook_post(
    "lua_draw_hook_post", std::string(), true);
#endif /* BUILD_GUI */

conky::simple_config_setting<std::string> lua_http_response_hook(
    "lua_http_response_hook", std::string(), true);

}  // namespace

static int llua_conky_parse(lua_State *L) {
  int n = lua_gettop(L); /* number of arguments */
  char *str;
  auto *buf = static_cast<char *>(calloc(1, max_user_text.get(*state)));
  if (n != 1) {
    lua_pushstring(
        L, "incorrect arguments, conky_parse(string) takes exactly 1 argument");
    lua_error(L);
  }
  if (lua_isstring(L, 1) == 0) {
    lua_pushstring(L, "incorrect argument (expecting a string)");
    lua_error(L);
  }
  str = strdup(lua_tostring(L, 1));
  evaluate(str, buf, max_user_text.get(*state));
  lua_pushstring(L, buf);
  free(str);
  free(buf);
  return 1; /* number of results */
}

static int llua_conky_set_update_interval(lua_State *L) {
  int n = lua_gettop(L); /* number of arguments */
  if (n != 1) {
    lua_pushstring(L,
                   "incorrect arguments, conky_set_update_interval(number) "
                   "takes exactly 1 argument");
    lua_error(L);
  }
  if (lua_isnumber(L, 1) == 0) {
    lua_pushstring(L, "incorrect argument (expecting a number)");
    lua_error(L);
  }
  state->pushnumber(lua_tonumber(L, 1));
  update_interval.lua_set(*state);
  return 0; /* number of results */
}

static int llua_conky_surface(lua_State *L) {
  auto *output = display_output();
  if (output == nullptr) {
    lua_pushnil(L);
    return 1;
  }
  auto weak = output->drawing_surface();
  auto surface = weak.lock();
  if (!surface) {
    lua_pushnil(L);
    return 1;
  }
  tolua_pushusertype(L, surface.get(), "cairo_surface_t");
  return 1;
}

void llua_init() {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  std::string libs(PACKAGE_LIBDIR "/lib?.so;");
  // AppImages mount at a different path from the build-time install prefix.
  if (const char *appdir = std::getenv("APPDIR");
      appdir != nullptr && *appdir != '\0') {
    libs = std::string(appdir) + "/usr/lib/conky/lib?.so;" + libs;
  }
  std::string old_path, new_path;
  if (lua_L != nullptr) { return; }
  lua_L = luaL_newstate();

  /* add our library path to the lua package.cpath global var */
  luaL_openlibs(lua_L);
  lua_getglobal(lua_L, "package");   // stack: package
  lua_getfield(lua_L, -1, "cpath");  // stack: package.cpath, package

  old_path = std::string(lua_tostring(lua_L, -1));
  new_path = libs + old_path;

  lua_pushstring(lua_L,
                 new_path.c_str());  // stack: new_path, package.cpath, package
  lua_setfield(lua_L, -3, "cpath");  // stack: package.cpath, package
  lua_pop(lua_L, 1);                 // stack: package

  // Let scripts require modules from the XDG directory and config directory.
  lua_getfield(lua_L, -1, "path");
  new_path = script_package_path(lua_tostring(lua_L, -1));
  lua_pop(lua_L, 1);
  lua_pushstring(lua_L, new_path.c_str());
  lua_setfield(lua_L, -2, "path");
  lua_pop(lua_L, 1);  // stack is empty

  lua_pushstring(lua_L, PACKAGE_NAME " " VERSION " compiled for " BUILD_ARCH);
  lua_setglobal(lua_L, "conky_build_info");

  lua_pushstring(lua_L, VERSION);
  lua_setglobal(lua_L, "conky_version");

  lua_pushstring(lua_L, BUILD_ARCH);
  lua_setglobal(lua_L, "conky_build_arch");

  lua_pushstring(lua_L, current_config.c_str());
  lua_setglobal(lua_L, "conky_config");

  lua_pushcfunction(lua_L, &llua_conky_parse);
  lua_setglobal(lua_L, "conky_parse");

  lua_pushcfunction(lua_L, &llua_conky_set_update_interval);
  lua_setglobal(lua_L, "conky_set_update_interval");

  lua_pushcfunction(lua_L, &llua_conky_surface);
  lua_setglobal(lua_L, "conky_surface");

  /* register tolua++ user types */
  tolua_open(lua_L);
  tolua_usertype(lua_L, "cairo_surface_t");
#if defined(BUILD_X11)
  tolua_usertype(lua_L, "Drawable");
  tolua_usertype(lua_L, "Visual");
  tolua_usertype(lua_L, "Display");
#endif /* BUILD_X11 */
}

void llua_load(const char *script) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  std::string package_path;
  lua_getglobal(lua_L, "package");
  if (lua_istable(lua_L, -1)) {
    lua_pushliteral(lua_L, "path");
    lua_rawget(lua_L, -2);
    if (const char *path = lua_tostring(lua_L, -1)) { package_path = path; }
    lua_pop(lua_L, 1);
  }
  lua_pop(lua_L, 1);

  const auto path = resolve_lua_script(script, package_path);
  if (!path) {
    LOG_ERROR("lua script '{}' not found", script);
    return;
  }

  const int error = luaL_dofile(lua_L, path->c_str());
  if (error != 0) {
    LOG_ERROR("lua load error in '{}': {}", *path, lua_tostring(lua_L, -1));
    lua_pop(lua_L, 1);
#ifdef HAVE_SYS_INOTIFY_H
  } else if (!llua_block_notify && inotify_fd != -1) {
    llua_append_notify(path->c_str());
#endif /* HAVE_SYS_INOTIFY_H */
  }
}

/*
 * Returns the first space-delimited token of the string starting at position
 * *len. On return *len contains the length of the token. Spaces inside brackets
 * are ignored, so that eg. '${foo bar}' is treated as a single token. Sets *len
 * to zero and *str points to the end of the string when there are no more
 * tokens.
 */
static const char *tokenize(const char *str, size_t *len) {
  str += *len;
  *len = 0;
  while ((str != nullptr) && (isspace(static_cast<unsigned char>(*str)) != 0)) {
    ++str;
  }

  size_t level = 0;
  while ((str != nullptr) && (str[*len] != 0) &&
         (level > 0 || (isspace(static_cast<unsigned char>(str[*len])) == 0))) {
    switch (str[*len]) {
      case '{':
        ++level;
        break;
      case '}':
        --level;
        break;
    }
    ++*len;
  }

  if (str != nullptr && (str[*len] == 0) && level > 0) {
    LOG_ERROR("improperly nested token in lua call: {}", str);
  }

  return str;
}

/*
   llua_do_call does a flexible call to any Lua function
string: <function> [par1] [par2...]
retc: the number of return values expected

   Returns the resolved function name, or an empty string if the call could
   not be made. Returned by value: user Lua may re-enter here (e.g. via
   conky_parse) before the caller logs the name, so no shared buffer.
 */
static std::string llua_do_call(const char *string, int retc) {
  if (lua_L == nullptr) { return std::string(); }
  char func[64];
  int argc = 0;

  size_t len = 0;

  const char *ptr = tokenize(string, &len);

  /* proceed only if the function name is present */
  if (len == 0U) { return std::string(); }

  /* call only conky_ prefixed functions */
  if (strncmp(ptr, LUAPREFIX, strlen(LUAPREFIX)) != 0) {
    snprintf(func, sizeof func, "%s", LUAPREFIX);
  } else {
    *func = 0;
  }
  strncat(func, ptr, std::min(len, sizeof(func) - strlen(func) - 1));

  /* push the function name to stack */
  lua_getglobal(lua_L, func);

  /* parse all function parameters from args and push them to the stack */
  while (ptr = tokenize(ptr, &len), len != 0u) {
    lua_pushlstring(lua_L, ptr, len);
    argc++;
  }

  if (lua_pcall(lua_L, argc, retc, 0) != 0) {
    LOG_ERROR("lua function '{}' execution failed: {}", func,
              lua_tostring(lua_L, -1));
    lua_pop(lua_L, 1);
    return std::string();
  }

  return func;
}

/* call a function with args, and return a string from it (must be free'd) */
static char *llua_getstring(const char *args) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  std::string func;
  char *ret = nullptr;

  func = llua_do_call(args, 1);
  if (!func.empty()) {
    if (lua_isstring(lua_L, -1) == 0) {
      LOG_WARNING("lua function '{}' did not return a string, result discarded",
                  func);
      lua_pop(lua_L, 1);
    } else {
      ret = strdup(lua_tostring(lua_L, -1));
      lua_pop(lua_L, 1);
    }
  }

  return ret;
}

/* call the configured http response hook; returns the response table's
 * contents if it returned one, nullopt otherwise */
std::optional<conky::http_response> llua_http_response_hook() {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  if (!state || !lua_L) { return std::nullopt; }
  if (lua_http_response_hook.get(*state).empty()) { return std::nullopt; }

  std::string func =
      llua_do_call(lua_http_response_hook.get(*state).c_str(), 1);
  if (func.empty()) { return std::nullopt; }
  if (lua_istable(lua_L, -1) == 0) {
    LOG_WARNING("lua function '{}' did not return a table, result discarded",
                func);
    lua_pop(lua_L, 1);
    return std::nullopt;
  }
  conky::http_response response;

  lua_getfield(lua_L, -1, "body");
  if (lua_isstring(lua_L, -1) != 0) {
    response.body = lua_tostring(lua_L, -1);
  } else {
    LOG_WARNING("lua function '{}' table missing string 'body' field", func);
  }
  lua_pop(lua_L, 1);

  lua_getfield(lua_L, -1, "status");
  if (lua_isnumber(lua_L, -1) != 0) {
    double status = lua_tonumber(lua_L, -1);
    if (std::isfinite(status) && status >= 100 && status <= 599) {
      response.status = static_cast<int>(status);
    } else {
      LOG_WARNING(
          "lua function '{}' returned invalid status {}, using default {}",
          func, status, response.status);
    }
  }
  lua_pop(lua_L, 1);

  lua_getfield(lua_L, -1, "headers");
  if (lua_istable(lua_L, -1) != 0) {
    lua_pushnil(lua_L);
    while (lua_next(lua_L, -2) != 0) {
      if (lua_type(lua_L, -2) == LUA_TSTRING && lua_isstring(lua_L, -1) != 0) {
        response.headers.emplace_back(lua_tostring(lua_L, -2),
                                      lua_tostring(lua_L, -1));
      }
      lua_pop(lua_L, 1);
    }
  }
  lua_pop(lua_L, 1);  // pop headers field

  lua_pop(lua_L, 1);  // pop the response table
  return response;
}

/* call a function with args, and put the result in ret */
static int llua_getnumber(const char *args, double *ret) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);

  std::string func = llua_do_call(args, 1);
  if (!func.empty()) {
    if (lua_isnumber(lua_L, -1) == 0) {
      LOG_WARNING("lua function '{}' did not return a number, result discarded",
                  func);
      lua_pop(lua_L, 1);
    } else {
      *ret = lua_tonumber(lua_L, -1);
      lua_pop(lua_L, 1);
      return 1;
    }
  }
  return 0;
}

#ifdef HAVE_SYS_INOTIFY_H
struct _lua_notify_s {
  int wd;
  char name[DEFAULT_TEXT_BUFFER_SIZE];
  struct _lua_notify_s *next;
};
static struct _lua_notify_s *lua_notifies = 0;

static struct _lua_notify_s *llua_notify_list_do_alloc(const char *name) {
  struct _lua_notify_s *ret =
      (struct _lua_notify_s *)malloc(sizeof(struct _lua_notify_s));
  memset(ret, 0, sizeof(struct _lua_notify_s));
  strncpy(ret->name, name, DEFAULT_TEXT_BUFFER_SIZE);
  return ret;
}

void llua_append_notify(const char *name) {
  /* do it */
  struct _lua_notify_s *new_tail = 0;
  if (!lua_notifies) {
    /* empty, fresh new digs */
    new_tail = lua_notifies = llua_notify_list_do_alloc(name);
  } else {
    struct _lua_notify_s *tail = lua_notifies;
    while (tail->next) { tail = tail->next; }
    // should be @ the end now
    new_tail = llua_notify_list_do_alloc(name);
    tail->next = new_tail;
  }
  new_tail->wd = inotify_add_watch(inotify_fd, new_tail->name, IN_MODIFY);
}

void llua_rm_notifies(void) {
  /* git 'er done */
  struct _lua_notify_s *head = lua_notifies;
  struct _lua_notify_s *next = 0;
  if (!lua_notifies) return;
  inotify_rm_watch(inotify_fd, head->wd);
  if (head->next) next = head->next;
  free(head);
  while (next) {
    head = next;
    next = head->next;
    inotify_rm_watch(inotify_fd, head->wd);
    free(head);
  }
  lua_notifies = 0;
}

void llua_inotify_query(int wd, int mask) {
  struct _lua_notify_s *head = lua_notifies;
  if (mask & IN_MODIFY || mask & IN_IGNORED) {
    /* for whatever reason, i keep getting IN_IGNORED when the file is
     * modified */
    while (head) {
      if (head->wd == wd) {
        llua_block_notify = 1;
        llua_load(head->name);
        llua_block_notify = 0;
        LOG_INFO("lua script '{}' reloaded", head->name);
        if (mask & IN_IGNORED) {
          /* for some reason we get IN_IGNORED here
           * sometimes, so we need to re-add the watch */
          head->wd = inotify_add_watch(inotify_fd, head->name, IN_MODIFY);
        }
        return;
      }
      head = head->next;
    }
  }
}
#endif /* HAVE_SYS_INOTIFY_H */

// Caller must hold lua_call_mutex: these push onto the table the caller just
// created on top of the stack.
void llua_set_number(const char *key, double value) {
  lua_pushnumber(lua_L, value);
  lua_setfield(lua_L, -2, key);
}

void llua_startup_hook() {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  if (lua_startup_hook.get(*state).empty()) { return; }
  llua_do_call(lua_startup_hook.get(*state).c_str(), 0);
}

void llua_shutdown_hook() {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  if (lua_shutdown_hook.get(*state).empty()) { return; }
  llua_do_call(lua_shutdown_hook.get(*state).c_str(), 0);
}

#ifdef BUILD_GUI
void llua_draw_pre_hook() {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  if (lua_draw_hook_pre.get(*state).empty()) { return; }
  llua_do_call(lua_draw_hook_pre.get(*state).c_str(), 0);
}

void llua_draw_post_hook() {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  if (lua_draw_hook_post.get(*state).empty()) { return; }
  llua_do_call(lua_draw_hook_post.get(*state).c_str(), 0);
}

#ifdef BUILD_MOUSE_EVENTS
template <typename EventT>
bool llua_mouse_hook(const EventT &ev) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  if (conky::lua_mouse_hook.get(*state).empty()) { return false; }
  const std::string raw_hook_name = conky::lua_mouse_hook.get(*state);
  std::string hook_name;
  if (raw_hook_name.starts_with("conky_")) {
    hook_name = raw_hook_name;
  } else {
    hook_name = "conky_" + raw_hook_name;
  }

  int ty = lua_getglobal(lua_L, hook_name.c_str());
  if (ty == LUA_TNIL) {
    int ty_raw = lua_getglobal(lua_L, raw_hook_name.c_str());
    if (ty_raw == LUA_TFUNCTION) {
      // TODO: (1.22.0) Force conky_ prefix on use_mouse_hook like llua_do_call
      // does
      // - keep only else case, remove ty_raw and make hook_name const.
      LOG_WARNING("lua mouse hook '{}' is missing 'conky_' prefix",
                  raw_hook_name);
      hook_name = raw_hook_name;
      ty = ty_raw;
      lua_insert(lua_L, -2);
      lua_pop(lua_L, 1);
    } else {
      LOG_ERROR("lua mouse hook '{}' is not defined", hook_name);
      lua_pop(lua_L, 2);
      return false;
    }
  } else if (ty != LUA_TFUNCTION) {
    LOG_ERROR("lua mouse hook '{}' is not a function", hook_name);
    lua_pop(lua_L, 1);
    return false;
  }

  ev.push_lua_table(lua_L);

  bool result = false;
  if (lua_pcall(lua_L, 1, 1, 0) != LUA_OK) {
    LOG_ERROR("lua mouse hook '{}' execution failed: {}", hook_name,
              lua_tostring(lua_L, -1));
    lua_pop(lua_L, 1);
  } else {
    result = lua_toboolean(lua_L, -1);
    lua_pop(lua_L, 1);
  }

  return result;
}

template bool llua_mouse_hook<conky::mouse_scroll_event>(
    const conky::mouse_scroll_event &ev);
template bool llua_mouse_hook<conky::mouse_button_event>(
    const conky::mouse_button_event &ev);
template bool llua_mouse_hook<conky::mouse_move_event>(
    const conky::mouse_move_event &ev);
template bool llua_mouse_hook<conky::mouse_crossing_event>(
    const conky::mouse_crossing_event &ev);
#endif /* BUILD_MOUSE_EVENTS */

void llua_set_userdata(const char *key, const char *type, void *value) {
  tolua_pushusertype(lua_L, value, type);
  lua_setfield(lua_L, -2, key);
}

void llua_setup_window_table(conky::vec2i window_size,
                             conky::rect<int> text_rect) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  lua_newtable(lua_L);

#ifdef BUILD_X11
  if (conky::output_enabled(conky::output_t::X11)) {
    llua_set_userdata("drawable", "Drawable", (void *)&window.drawable);
    llua_set_userdata("visual", "Visual", window.visual);
    llua_set_userdata("display", "Display", display);
  }
#endif /*BUILD_X11*/

#ifdef BUILD_GUI
  if (conky::output_enabled({conky::output_t::X11, conky::output_t::WAYLAND})) {
    llua_set_number("width", window_size.x());
    llua_set_number("height", window_size.y());

    llua_set_number("border_inner_margin", border_inner_margin.get(*state));
    llua_set_number("border_outer_margin", border_outer_margin.get(*state));
    llua_set_number("border_width", border_width.get(*state));

    llua_set_number("text_start_x", text_rect.x());
    llua_set_number("text_start_y", text_rect.y());
    llua_set_number("text_width", text_rect.width());
    llua_set_number("text_height", text_rect.height());

    lua_setglobal(lua_L, "conky_window");
    llua_update_window_table(window_size, text_rect);
  }
#endif /*BUILD_GUI*/
}

void llua_update_window_table(conky::vec2i window_size,
                              conky::rect<int> text_rect) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  lua_getglobal(lua_L, "conky_window");
  if (lua_isnil(lua_L, -1)) {
    /* window table isn't populated yet */
    lua_pop(lua_L, 1);
    return;
  }

  /* Determine device scale from the drawing surface. */
  double scale_x = 1.0, scale_y = 1.0;
#if defined(BUILD_LUA_CAIRO) || defined(BUILD_WAYLAND)
  auto *output = display_output();
  if (output) {
    auto weak = output->drawing_surface();
    auto surface = weak.lock();
    if (surface) {
      cairo_surface_get_device_scale(surface.get(), &scale_x, &scale_y);
    }
  }
#endif

  llua_set_number("width", window_size.x());
  llua_set_number("height", window_size.y());

  lua_newtable(lua_L);
  llua_set_number("x", static_cast<int>(window_size.x() * scale_x));
  llua_set_number("y", static_cast<int>(window_size.y() * scale_y));
  lua_setfield(lua_L, -2, "pixel_size");

  llua_set_number("scale", scale_x);

  llua_set_number("text_start_x", text_rect.x());
  llua_set_number("text_start_y", text_rect.y());
  llua_set_number("text_width", text_rect.width());
  llua_set_number("text_height", text_rect.height());

  lua_setglobal(lua_L, "conky_window");
}
#endif /* BUILD_GUI */

void llua_setup_info(struct information *i, double u_interval) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  lua_newtable(lua_L);

  llua_set_number("update_interval", u_interval);
  llua_set_number("cpu_count", i->cpu_count);

  lua_setglobal(lua_L, "conky_info");
}

void llua_update_info(struct information *i, double u_interval) {
  std::lock_guard<std::recursive_mutex> lock(lua_call_mutex);
  lua_getglobal(lua_L, "conky_info");
  if (lua_isnil(lua_L, -1)) {
    /* window table isn't populated yet */
    lua_pop(lua_L, 1);
    return;
  }

  llua_set_number("update_interval", u_interval);
  (void)i;

  lua_setglobal(lua_L, "conky_info");
}

void print_lua(struct text_object *obj, char *p, unsigned int p_max_size) {
  char *str = llua_getstring(obj->data.s);
  if (str != nullptr) {
    snprintf(p, p_max_size, "%s", str);
    free(str);
  }
}

void print_lua_parse(struct text_object *obj, char *p,
                     unsigned int p_max_size) {
  char *str = llua_getstring(obj->data.s);
  if (str != nullptr) {
    evaluate(str, p, p_max_size);
    free(str);
  }
}

double lua_barval(struct text_object *obj) {
  double per;
  if (llua_getnumber(obj->data.s, &per) != 0) { return per; }
  return 0;
}
