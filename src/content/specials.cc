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
#include "specials.h"

#include <cmath>
#ifdef HAVE_SYS_PARAM_H
#include <sys/param.h>
#endif /* HAVE_SYS_PARAM_H */
#include <algorithm>
#include <functional>
#include <sstream>

#ifdef BUILD_GUI
#include "../lua/fonts.h"
#endif /* BUILD_GUI */
#include "../common.h"
#include "../conky.h"
#include "../logging.h"
#include "../output/display-output.hh"
#include "../output/output-setting.hh"
#include "colours.hh"

struct special_node *specials = nullptr;

int special_count;
double maxspeedval = 1e-47; /* The maximum value among the speed graphs */

namespace {
bool specials_are_temporary = false;

conky::range_config_setting<int> default_bar_width(
    "default_bar_width", 0, std::numeric_limits<int>::max(), 0, false);
conky::range_config_setting<int> default_bar_height(
    "default_bar_height", 0, std::numeric_limits<int>::max(), 6, false);

#ifdef BUILD_GUI
conky::range_config_setting<int> default_graph_width(
    "default_graph_width", 0, std::numeric_limits<int>::max(), 0, false);
conky::range_config_setting<int> default_graph_height(
    "default_graph_height", 0, std::numeric_limits<int>::max(), 25, false);

conky::range_config_setting<int> default_gauge_width(
    "default_gauge_width", 0, std::numeric_limits<int>::max(), 40, false);
conky::range_config_setting<int> default_gauge_height(
    "default_gauge_height", 0, std::numeric_limits<int>::max(), 25, false);

#endif /* BUILD_GUI */

conky::simple_config_setting<std::string> console_graph_ticks(
    "console_graph_ticks", " ,_,=,#", false);
}  // namespace

/* special data types flags */
#define SF_SCALED (1 << 0)
#define SF_SHOWLOG (1 << 1)
#define SF_REVERSE (1 << 2)

/* special flag for inverting axis */
#define SF_INVERTX (1 << 0)
#define SF_INVERTY (1 << 1)

/*
 * Special data typedefs
 */

struct bar {
  char flags;
  int width, height;
  double scale;
};

struct gauge {
  char flags;
  int width, height;
  double scale;
};

struct graph {
  char flags;
  int width, height;
  bool colours_set;
  Colour first_colour, last_colour;
  double scale;
  char tempgrad;
  char speedgraph;  /* If the current graph is a speed graph */
  char invertflag;  /* If the axis needs to be inverted */
  int minheight;    /* Clamp values below this threshold to this threshold */
  size_t data_hash; /* identifies the data source for slot reuse */
  std::vector<double> history; /* pre-allocated at scan time when width known */
};

struct stippled_hr {
  int width, height, space;
};

struct tab {
  int width, arg;
};

/*
 * Scanning arguments to various special text objects
 */

#ifdef BUILD_GUI
const char *scan_gauge(struct text_object *obj, const char *args,
                       double scale) {
  struct gauge *g;

  g = static_cast<struct gauge *>(malloc(sizeof(struct gauge)));
  memset(g, 0, sizeof(struct gauge));

  /*width and height*/
  g->width = default_gauge_width.get(*state);
  g->height = default_gauge_height.get(*state);

  if (scale != 0.0) {
    g->scale = scale;
  } else {
    g->flags |= SF_SCALED;
  }

  /* gauge's argument is either height or height,width */
  if (args != nullptr) {
    int n = 0;

    if (sscanf(args, "%d,%d %n", &g->height, &g->width, &n) <= 1) {
      if (sscanf(args, "%d %n", &g->height, &n) == 2) {
        g->width = g->height; /*square gauge*/
      }
    }
    args += n;
  }

  obj->special_data = g;
  return args;
}
#endif

const char *scan_bar(struct text_object *obj, const char *args, double scale,
                     bool reverse) {
  struct bar *b;

  b = static_cast<struct bar *>(malloc(sizeof(struct bar)));
  memset(b, 0, sizeof(struct bar));
  if (reverse) { b->flags |= SF_REVERSE; }

  /* zero width means all space that is available */
  b->width = default_bar_width.get(*state);
  b->height = default_bar_height.get(*state);

  if (scale != 0.0) {
    b->scale = scale;
  } else {
    b->flags |= SF_SCALED;
  }

  /* bar's argument is either height or height,width */
  if (args != nullptr) {
    int n = 0;

    if (sscanf(args, "%d,%d %n", &b->height, &b->width, &n) <= 1) {
      sscanf(args, "%d %n", &b->height, &n);
    }
    args += n;
  }

  obj->special_data = b;
  return args;
}

/**
 * parses a possibly-quoted command from the prefix of a string.
 * @param[in] s argument string to parse
 * @return pair of the command and the number of bytes parsed (counting quotes).
 *         The command will be nullptr if the string to parse started with a
 *         digit or an unpaired double-quote.
 **/
std::pair<char *, size_t> scan_command(const char *s) {
  if (s == nullptr) return {nullptr, 0};

  /* unquoted commands are not permitted to begin with digits. This allows
  distinguishing a commands from a position in execgraph objects */
  if (isdigit(*s)) { return {nullptr, 0}; }

  /* extract double-quoted command in case of execgraph */
  if (*s == '"') {
    size_t _size;
    char *_ptr;
    if (((_ptr = const_cast<char *>(strrchr(s, '"'))) != nullptr) &&
        _ptr != s) {
      _size = _ptr - s - 1;
    } else {
      LOG_ERROR("mismatched double-quote in execgraph object");
      return {nullptr, 0};
    }

    char *quoted_cmd = static_cast<char *>(malloc(_size + 1));
    quoted_cmd[0] = '\0';
    strncpy(quoted_cmd, s + 1, _size);
    quoted_cmd[_size] = '\0';
    return {quoted_cmd, _size + 2};
  } else {
    size_t len;
    for (len = 0; s[len] != '\0' && !isspace(s[len]); len++);
    return {strndup(s, len), len};
  }
}

#ifdef BUILD_GUI
void scan_font(struct text_object *obj, const char *args) {
  if ((args != nullptr) && (*args != 0)) {
    obj->data.s = strndup(args, DEFAULT_TEXT_BUFFER_SIZE);
  }
}

void apply_graph_colours(struct graph *g, const char *first_colour_name,
                         const char *last_colour_name) {
  g->first_colour = parse_color(first_colour_name);
  g->last_colour = parse_color(last_colour_name);
  g->colours_set = true;
}

static void free_graph(struct text_object *obj) {
  delete static_cast<struct graph *>(obj->special_data);
  obj->special_data = nullptr;
}

/**
 * parses for [height,width] [color1 color2] [scale] [-t] [-l] [-m value]
 *
 * -l will set the showlog flag, enabling logarithmic graph scales
 * -t will set the tempgrad member to true, enabling temperature gradient colors
 * -x will set the invertx flag to true, inverting the x axis
 * -y will set the invertx flag to true, inverting the y axis
 * -m will set the minheight to value, this will clamp values below the
 * threshold to the threshold
 *
 * @param[out] obj  struct in which to save width, height and other options
 * @param[in]  args argument string to parse
 * @param[in]  defscale default scale if no scale argument given
 * @param[in]  speedGraph if graph is network speed graph or not
 * @return whether parsing was successful
 **/
bool scan_graph(struct text_object *obj, const char *argstr, double defscale,
                char speedGraph, graph_data_key key) {
  char first_colour_name[1024] = {'\0'};
  char last_colour_name[1024] = {'\0'};

  auto *g = new graph{};
  obj->special_data = g;
  obj->callbacks.free = &free_graph;
  /* zero width means all space that is available */
  g->width = default_graph_width.get(*state);
  g->height = default_graph_height.get(*state);
  g->colours_set = false;
  g->first_colour = Colour();
  g->last_colour = Colour();
  g->scale = defscale;
  g->tempgrad = FALSE;
  g->invertflag = FALSE;
  g->minheight = 0;
  if (speedGraph) { g->speedgraph = TRUE; }
  if (argstr == nullptr) return false;

  /* set tempgrad to true if '-t' specified.
   * It doesn't matter where the argument is exactly. */
  if ((strstr(argstr, " " TEMPGRAD) != nullptr) ||
      strncmp(argstr, TEMPGRAD, strlen(TEMPGRAD)) == 0) {
    g->tempgrad = TRUE;
  }
  /* set showlog flag if '-l' specified.
   * It doesn't matter where the argument is exactly. */
  if ((strstr(argstr, " " LOGGRAPH) != nullptr) ||
      strncmp(argstr, LOGGRAPH, strlen(LOGGRAPH)) == 0) {
    g->flags |= SF_SHOWLOG;
  }
  /* set invertx to true if '-x' specified.
   * It doesn't matter where the argument is exactly. */
  if ((strstr(argstr, " " INVERTX) != nullptr) ||
      strncmp(argstr, INVERTX, strlen(INVERTX)) == 0) {
    g->invertflag |= SF_INVERTX;
  }
  /* set inverty to true if '-y' specified.
   * It doesn't matter where the argument is exactly. */
  if ((strstr(argstr, " " INVERTY) != nullptr) ||
      strncmp(argstr, INVERTY, strlen(INVERTY)) == 0) {
    g->invertflag |= SF_INVERTY;
  }

  /* set MINHEIGHT to specified value if '-m' specified.
   * It doesn't matter where the argument is exactly.
   * Accepted values are from [0-5] */
  const char *position = strstr(argstr, " " MINHEIGHT);
  if (position != nullptr) {
    position += 1;
  } else if (strncmp(argstr, MINHEIGHT, strlen(MINHEIGHT)) == 0) {
    position = argstr;
  }
  if (position != nullptr) {
    int minheight = 0;
    int size = strlen(argstr);
    position += strlen(MINHEIGHT);
    // Avoid whitespaces
    while (position < argstr + size && *position == ' ') { position++; }
    // Get the numeric value start and end position
    const char *numStart = position;
    while (position < argstr + size &&
           isdigit(static_cast<unsigned char>(*position))) {
      position++;
    }
    // Convert the numeric value to an integer
    std::string numStr(numStart, position);
    if (!numStr.empty()) { minheight = atoi(numStr.c_str()); }
    // If specified value is greater than the max threshold
    minheight = minheight > 5 ? 5 : minheight;
    g->minheight = minheight;
  }

  /* all the following functions try to interpret the beginning of a
   * a string with different format strings. If successful, they return from
   * the function */

  /* interpret the beginning(!) of the argument string as:
   * '[height],[width] [color1] [color2] [scale]'
   * This means parameters like -t and -l may not be in the beginning */
  if (sscanf(argstr, "%d,%d %1023s %1023s %lf", &g->height, &g->width,
             first_colour_name, last_colour_name, &g->scale) == 5) {
    apply_graph_colours(g, first_colour_name, last_colour_name);
    goto done;
  }
  g->height = default_graph_height.get(*state);
  g->width = default_graph_width.get(*state);
  first_colour_name[0] = '\0';
  last_colour_name[0] = '\0';
  g->scale = defscale;

  /* [height],[width] [color1] [color2]
   * This could match as [height],[width] [scale] [-l | -t],
   * therfore we ensure last_colour_name is not TEMPGRAD or LOGGRAPH */
  if (sscanf(argstr, "%d,%d %1023s %1023s", &g->height, &g->width,
             first_colour_name, last_colour_name) == 4 &&
      strchr(last_colour_name, '-') == NULL) {
    apply_graph_colours(g, first_colour_name, last_colour_name);
    goto done;
  }
  g->height = default_graph_height.get(*state);
  g->width = default_graph_width.get(*state);
  first_colour_name[0] = '\0';
  last_colour_name[0] = '\0';

  /* [height],[width] [scale] */
  if (sscanf(argstr, "%d,%d %lf", &g->height, &g->width, &g->scale) == 3) {
    goto done;
  }
  g->height = default_graph_height.get(*state);
  g->width = default_graph_width.get(*state);
  g->scale = defscale;

  /* [height],[width] */
  if (sscanf(argstr, "%d,%d", &g->height, &g->width) == 2) { goto done; }
  g->height = default_graph_height.get(*state);
  g->width = default_graph_width.get(*state);

  /* [height], */
  char comma[2];  // %[ also writes a terminating null byte
  if (sscanf(argstr, "%d%1[,]", &g->height, comma) == 2) { goto done; }
  g->height = default_graph_height.get(*state);

  /* [color1] [color2] [scale] */
  if (sscanf(argstr, "%1023s %1023s %lf", first_colour_name, last_colour_name,
             &g->scale) == 3) {
    apply_graph_colours(g, first_colour_name, last_colour_name);
    goto done;
  }
  first_colour_name[0] = '\0';
  last_colour_name[0] = '\0';
  g->scale = defscale;

  /* [color1] [color2]
   * This could match as [scale] [-l | -t],
   * therfore we ensure last_colour_name is not TEMPGRAD or LOGGRAPH */
  if (sscanf(argstr, "%1023s %1023s", first_colour_name, last_colour_name) ==
          2 &&
      strchr(last_colour_name, '-') == NULL) {
    apply_graph_colours(g, first_colour_name, last_colour_name);
    goto done;
  }
  first_colour_name[0] = '\0';
  last_colour_name[0] = '\0';

  /* [scale] */
  sscanf(argstr, "%lf", &g->scale);

done:
  if (std::holds_alternative<std::string>(key)) {
    g->data_hash = std::hash<std::string>{}(std::get<std::string>(key));
  } else if (std::holds_alternative<size_t>(key)) {
    g->data_hash = std::get<size_t>(key);
  } else {
    g->data_hash = reinterpret_cast<size_t>(obj);
  }
  /* pre-allocate history at scan time when width is known to avoid
   * reallocation on first draw */
  if (g->width > 0) { g->history.resize(dpi_scale(g->width), 0.0); }
  return true;
}
#endif /* BUILD_GUI */

/*
 * Printing various special text objects
 */

temporary_specials::temporary_specials()
    : saved_specials(specials),
      saved_count(special_count),
      saved_maxspeedval(maxspeedval),
      saved_color(get_current_text_color()),
      saved_temporary(specials_are_temporary) {
  specials = nullptr;
  special_count = 0;
  specials_are_temporary = true;
}

temporary_specials::~temporary_specials() {
  while (specials != nullptr) {
    auto *next = specials->next;
    delete specials;
    specials = next;
  }
  specials = saved_specials;
  special_count = saved_count;
  maxspeedval = saved_maxspeedval;
  set_current_text_color(saved_color);
  specials_are_temporary = saved_temporary;
}

struct special_node *new_special_t_node() { return new special_node{}; }

/**
 * expands the current global linked list specials to special_count elements
 *
 * increases special_count
 * @param[out] buf is set to "\x01\x00" not sure why ???
 * @param[in]  t   special type enum, e.g. alignc, alignr, fg, bg, ...
 * @return pointer to the newly inserted special of type t
 **/
struct special_node *new_special(char *buf, text_node_t t) {
  special_node *current;

  buf[0] = SPECIAL_CHAR;
  buf[1] = '\0';
  if (specials == nullptr) { specials = new_special_t_node(); }
  current = specials;
  /* allocate special_count linked list elements */
  for (int i = 0; i < special_count; i++) {
    if (current->next == nullptr) { current->next = new_special_t_node(); }
    current = current->next;
  }
  current->type = t;
  special_count++;
  return current;
}

// new_special() writes two bytes: the marker and the null byte.
static bool has_marker_space(unsigned int max_size) { return max_size >= 2; }

#ifdef BUILD_GUI
static void reserve_unavailable_special(char *buf, bool has_shell_history) {
  auto *output = display_output();
  const bool graphical = output != nullptr && output->graphical();
  if (!graphical && !has_shell_history) { return; }

  // The renderer walks marker slots in order, and graphs retain history in
  // those slots between updates. Keep the slot without drawing or sampling.
  // Shell graphs also use slots, but their markers are not rendered.
  char discarded_marker[2];
  new_special(graphical && !out_to_stdout.get(*state) ? buf : discarded_marker,
              text_node_t::NONSPECIAL);
}
#endif /* BUILD_GUI */

void new_gauge_in_shell(struct text_object *obj, char *p,
                        unsigned int p_max_size, double usage) {
  static const char *gaugevals[] = {"_. ", "\\. ", " | ", " ./", " ._"};
  auto *g = static_cast<struct gauge *>(obj->special_data);

  snprintf(
      p, p_max_size, "%s",
      gaugevals[std::min(round_to_positive_int(usage * 4 / g->scale), 4U)]);
}

#ifdef BUILD_GUI
void new_gauge_in_gui(struct text_object *obj, char *buf, double usage) {
  struct special_node *s = nullptr;
  auto *g = static_cast<struct gauge *>(obj->special_data);

  if (display_output() == nullptr || !display_output()->graphical()) { return; }

  if (g == nullptr) { return; }

  s = new_special(buf, text_node_t::GAUGE);

  s->arg = usage;
  s->width = dpi_scale(g->width);
  s->height = dpi_scale(g->height);
  s->scale = g->scale;
}
#endif /* BUILD_GUI */

void new_gauge(struct text_object *obj, char *p, unsigned int p_max_size,
               double usage) {
  auto *g = static_cast<struct gauge *>(obj->special_data);

  if (!has_marker_space(p_max_size) || (g == nullptr)) { return; }

  if (!std::isfinite(usage)) {
#ifdef BUILD_GUI
    reserve_unavailable_special(p, false);
#endif /* BUILD_GUI */
    return;
  }

  if ((g->flags & SF_SCALED) != 0) {
    g->scale = std::max(g->scale, usage);
  } else {
    usage = std::min(g->scale, usage);
  }

#ifdef BUILD_GUI
  if (display_output() && display_output()->graphical()) {
    new_gauge_in_gui(obj, p, usage);
  }
  if (out_to_stdout.get(*state)) {
    new_gauge_in_shell(obj, p, p_max_size, usage);
  }
#else  /* BUILD_GUI */
  new_gauge_in_shell(obj, p, p_max_size, usage);
#endif /* BUILD_GUI */
}

#ifdef BUILD_GUI
void new_font(struct text_object *obj, char *p, unsigned int p_max_size) {
  struct special_node *s;
  unsigned int tmp = selected_font;

  if (display_output() == nullptr || !display_output()->graphical()) { return; }

  if (!has_marker_space(p_max_size)) { return; }

  s = new_special(p, text_node_t::FONT);

  // The marker is still needed so no_update can strip it and warn, but a
  // discarded font must not allocate a new backend font on every evaluation.
  if (specials_are_temporary) { return; }

  if (obj->data.s != nullptr) {
    if (s->font_added >= static_cast<int>(fonts.size()) ||
        (s->font_added == 0) || obj->data.s != fonts[s->font_added].name) {
      selected_font = s->font_added = add_font(obj->data.s);
      selected_font = tmp;
    }
  } else {
    selected_font = s->font_added = 0;
    selected_font = tmp;
  }
}

/**
 * Adds value f to graph possibly truncating and scaling the graph
 **/
static void graph_append(struct special_node *graph, double f, char showaslog) {
  /* do nothing if we don't even have a graph yet */
  if (graph->graph_data.empty()) { return; }

  if (showaslog != 0) {
#ifdef BUILD_MATH
    f = log10(f + 1);
#endif
  }

  if ((graph->scaled == 0) && f > graph->scale) { f = graph->scale; }

  /* shift all the data by 1 */
  for (int i = static_cast<int>(graph->graph_data.size()) - 1; i > 0; i--) {
    graph->graph_data[i] = graph->graph_data[i - 1];
  }
  graph->graph_data[0] = f; /* add new data */

  if (graph->scaled != 0) {
    double *currentmax =
        std::max_element(graph->graph_data.data(),
                         graph->graph_data.data() + graph->graph_data.size());
    graph->scale = *currentmax;
    if (graph->speedgraph) {
      if (maxspeedval < graph->scale) { maxspeedval = graph->scale; }
      graph->scale = maxspeedval;
      /* If the currentmax is the maxspeedval and
       * currentmax location is at the last position
       * Then we reset our maxspeedval */
      if (*currentmax == maxspeedval &&
          currentmax ==
              (graph->graph_data.data() + graph->graph_data.size() - 1)) {
        maxspeedval = 1e-47;
      }
    }
    if (graph->scale < 1e-47) {
      /* avoid NaN's when the graph is all-zero (e.g. before the first update)
       * there is nothing magical about 1e-47 here */
      graph->scale = 1e-47;
    }
  }
}

void new_graph_in_shell(struct special_node *s, char *buf, int buf_max_size) {
  // Split config string on comma to avoid the hassle of dealing with the
  // idiosyncrasies of multi-byte unicode on different platforms.
  // TODO(brenden): Parse config string once and cache result.
  const std::string ticks = console_graph_ticks.get(*state);
  std::stringstream ss(ticks);
  std::string tickitem;
  std::vector<std::string> tickitems;
  while (std::getline(ss, tickitem, ',')) { tickitems.push_back(tickitem); }

  if (buf_max_size <= 0) { return; }
  if (tickitems.empty()) {
    *buf = '\0';
    return;
  }

  char *p = buf;
  char *buf_max = buf + buf_max_size - 1;  // leave room for the null byte
  double scale = (tickitems.size() - 1) / s->scale;
  for (int i = static_cast<int>(s->graph_data.size()) - 1; i >= 0; i--) {
    const size_t v = std::min<size_t>(
        round_to_positive_int(s->graph_data[i] * scale), tickitems.size() - 1);
    const char *tick = tickitems[v].c_str();
    size_t itemlen = tickitems[v].size();
    for (unsigned int j = 0; j < itemlen; j++) {
      if (p == buf_max) { goto graph_buf_end; }
      *p++ = tick[j];
    }
  }
graph_buf_end:
  *p = '\0';
}

/**
 * Creates a visual graph and/or appends val to the graph / plot
 *
 * @param[in] obj struct containing all relevant flags like width, height, ...
 * @param[in] buf buffer for ascii art graph in console
 * @param[in] buf_max_size maximum length of buf
 * @param[in] val value to plot i.e. to add to plot
 **/
void new_graph(struct text_object *obj, char *buf, int buf_max_size,
               double val) {
  struct special_node *s = nullptr;
  auto *g = static_cast<struct graph *>(obj->special_data);

  if ((g == nullptr) || !has_marker_space(buf_max_size)) { return; }

  if (!std::isfinite(val)) {
    reserve_unavailable_special(buf, true);
    return;
  }

  s = new_special(buf, text_node_t::GRAPH);

  /* set graph (special) width to width in obj */
  s->width = dpi_scale(g->width);
  if (s->width != 0) { s->graph_width = s->width; }

  if (s->data_hash != g->data_hash) {
    s->graph_data.clear();
    s->data_hash = g->data_hash;
  }

  /* on first use, take the pre-allocated storage from the scan-time struct
   * (O(1) pointer swap); otherwise resize to match the current width */
  if (s->graph_data.empty() && !g->history.empty()) {
    s->graph_data = std::move(g->history);
  }
  s->graph_data.resize(s->graph_width, 0.0);
  s->height = dpi_scale(g->height);
  s->colours_set = g->colours_set;
  s->first_colour = g->first_colour;
  s->last_colour = g->last_colour;
  if (g->scale != 0) {
    s->scaled = 0;
    s->scale = g->scale;
    s->show_scale = 0;
  } else {
    s->scaled = 1;
    s->scale = 1;
    s->show_scale = 1;
  }
  s->tempgrad = g->tempgrad;
  s->minheight = g->minheight;
#ifdef BUILD_MATH
  if ((g->flags & SF_SHOWLOG) != 0) {
    s->scale_log = 1;
    s->scale = log10(s->scale + 1);
  }
#endif
  if ((g->invertflag & SF_INVERTX) != 0) { s->invertx = 1; }
  if ((g->invertflag & SF_INVERTY) != 0) { s->inverty = 1; }
  if (g->speedgraph) { s->speedgraph = TRUE; }

  graph_append(s, val, g->flags);

  if (out_to_stdout.get(*state)) { new_graph_in_shell(s, buf, buf_max_size); }
}

void scan_hr(struct text_object *obj, const char *arg) {
  struct stippled_hr *sh;

  sh = static_cast<struct stippled_hr *>(malloc(sizeof(struct stippled_hr)));
  memset(sh, 0, sizeof(struct stippled_hr));

  sh->space = 0;
  sh->width = 0;
  sh->height = 1;

  if (arg != nullptr) {
    if (sscanf(arg, "%d %d", &sh->height, &sh->width) != 2) {
      sscanf(arg, "%d", &sh->height);
    }
  }

  sh->height = std::max(1, sh->height);
  obj->special_data = sh;
}

void new_hr(struct text_object *obj, char *p, unsigned int p_max_size) {
  struct special_node *s = nullptr;
  auto *sh = static_cast<struct stippled_hr *>(obj->special_data);

  if (display_output() == nullptr || !display_output()->graphical()) { return; }

  if (!has_marker_space(p_max_size)) { return; }

  s = new_special(p, text_node_t::HORIZONTAL_LINE);
  s->width = dpi_scale(sh->width);
  s->height = dpi_scale(sh->height);
}

void scan_stippled_hr(struct text_object *obj, const char *arg) {
  struct stippled_hr *sh;

  sh = static_cast<struct stippled_hr *>(malloc(sizeof(struct stippled_hr)));
  memset(sh, 0, sizeof(struct stippled_hr));

  sh->space = stippled_borders.get(*state);
  sh->width = 0;
  sh->height = 1;

  if (arg != nullptr) {
    if (sscanf(arg, "%d %d %d", &sh->space, &sh->height, &sh->width) != 3) {
      if (sscanf(arg, "%d %d", &sh->space, &sh->height) != 2) {
        sscanf(arg, "%d", &sh->height);
      }
    }
  }
  sh->space = std::max(1, sh->space);
  sh->height = std::max(1, sh->height);
  obj->special_data = sh;
}

void new_stippled_hr(struct text_object *obj, char *p,
                     unsigned int p_max_size) {
  struct special_node *s = nullptr;
  auto *sh = static_cast<struct stippled_hr *>(obj->special_data);

  if (display_output() == nullptr || !display_output()->graphical()) { return; }

  if ((sh == nullptr) || !has_marker_space(p_max_size)) { return; }

  s = new_special(p, text_node_t::STIPPLED_HR);

  s->width = dpi_scale(sh->width);
  s->height = dpi_scale(sh->height);
  s->arg = dpi_scale(sh->space);
}

#endif /* BUILD_GUI */

void new_fg(struct text_object *obj, char *p, unsigned int p_max_size) {
  // Text is generated in update_text(), before draw_stuff() selects an active
  // output — so query the resolved set, not the thread-local active output.
  if (conky::output_enabled({conky::output_t::X11, conky::output_t::WAYLAND,
                             conky::output_t::NCURSES}) &&
      has_marker_space(p_max_size)) {
    new_special(p, text_node_t::FG)->arg = obj->data.l;
  }
}

#ifdef BUILD_GUI
void new_bg(struct text_object *obj, char *p, unsigned int p_max_size) {
  if (display_output() == nullptr || !display_output()->graphical()) { return; }

  if (!has_marker_space(p_max_size)) { return; }

  new_special(p, text_node_t::BG)->arg = obj->data.l;
}
#endif /* BUILD_GUI */

static void new_bar_in_shell(struct text_object *obj, char *buffer,
                             unsigned int buf_max_size, double usage) {
  auto *b = static_cast<struct bar *>(obj->special_data);
  unsigned int width, i, scaledusage;

  if (b == nullptr) { return; }

  width = b->width;
  if (width == 0) { width = DEFAULT_BAR_WIDTH_NO_X; }

  // leave room for the null byte
  width = std::min(width, buf_max_size - 1);

  scaledusage =
      std::min(round_to_positive_int(usage * width / b->scale), width);

  for (i = 0; i < scaledusage; i++) {
    buffer[i] = *(bar_fill.get(*state).c_str());
  }

  for (; i < width; i++) { buffer[i] = *(bar_unfill.get(*state).c_str()); }

  buffer[i] = 0;
  if ((b->flags & SF_REVERSE) != 0) { std::reverse(buffer, buffer + width); }
}

#ifdef BUILD_GUI
static void new_bar_in_gui(struct text_object *obj, char *buf, double usage) {
  struct special_node *s = nullptr;
  auto *b = static_cast<struct bar *>(obj->special_data);

  if (display_output() == nullptr || !display_output()->graphical()) { return; }

  if (b == nullptr) { return; }

  s = new_special(buf, text_node_t::BAR);

  s->arg = usage;
  s->width = dpi_scale(b->width);
  s->height = dpi_scale(b->height);
  s->scale = b->scale;
  s->invertx = (b->flags & SF_REVERSE) != 0;
}
#endif /* BUILD_GUI */

/* usage is in range [0,255] */
void new_bar(struct text_object *obj, char *p, unsigned int p_max_size,
             double usage) {
  auto *b = static_cast<struct bar *>(obj->special_data);

  if (!has_marker_space(p_max_size) || (b == nullptr)) { return; }

  if (!std::isfinite(usage)) {
#ifdef BUILD_GUI
    reserve_unavailable_special(p, false);
#endif /* BUILD_GUI */
    return;
  }

  if ((b->flags & SF_SCALED) != 0) {
    b->scale = std::max(b->scale, usage);
  } else {
    usage = std::min(b->scale, usage);
  }

#ifdef BUILD_GUI
  if (display_output() && display_output()->graphical()) {
    new_bar_in_gui(obj, p, usage);
  }
  if (out_to_stdout.get(*state)) {
    new_bar_in_shell(obj, p, p_max_size, usage);
  }
#else  /* BUILD_GUI */
  new_bar_in_shell(obj, p, p_max_size, usage);
#endif /* BUILD_GUI */
}

void new_outline(struct text_object *obj, char *p, unsigned int p_max_size) {
  if (!has_marker_space(p_max_size)) { return; }
  new_special(p, text_node_t::OUTLINE)->arg = obj->data.l;
}

void new_offset(struct text_object *obj, char *p, unsigned int p_max_size) {
  if (!has_marker_space(p_max_size)) { return; }
  new_special(p, text_node_t::OFFSET)->arg = dpi_scale(obj->data.l);
}

void new_voffset(struct text_object *obj, char *p, unsigned int p_max_size) {
  if (!has_marker_space(p_max_size)) { return; }
  new_special(p, text_node_t::VOFFSET)->arg = dpi_scale(obj->data.l);
}

void new_save_coordinates(struct text_object *obj, char *p,
                          unsigned int p_max_size) {
  if (!has_marker_space(p_max_size)) { return; }
  new_special(p, text_node_t::SAVE_COORDINATES)->arg = obj->data.l;
}

void new_alignr(struct text_object *obj, char *p, unsigned int p_max_size) {
  if (!has_marker_space(p_max_size)) { return; }
  new_special(p, text_node_t::ALIGNR)->arg = dpi_scale(obj->data.l);
}

// A positive offset pushes the text further left
void new_alignc(struct text_object *obj, char *p, unsigned int p_max_size) {
  if (!has_marker_space(p_max_size)) { return; }
  new_special(p, text_node_t::ALIGNC)->arg = dpi_scale(obj->data.l);
}

void new_goto(struct text_object *obj, char *p, unsigned int p_max_size) {
  if (!has_marker_space(p_max_size)) { return; }
  new_special(p, text_node_t::GOTO)->arg = dpi_scale(obj->data.l);
}

void scan_tab(struct text_object *obj, const char *arg) {
  struct tab *t;

  t = static_cast<struct tab *>(malloc(sizeof(struct tab)));
  memset(t, 0, sizeof(struct tab));

  t->width = 10;
  t->arg = 0;

  if (arg != nullptr) {
    if (sscanf(arg, "%d %d", &t->width, &t->arg) != 2) {
      sscanf(arg, "%d", &t->arg);
    }
  }
  if (t->width <= 0) { t->width = 1; }
  obj->special_data = t;
}

void new_tab(struct text_object *obj, char *p, unsigned int p_max_size) {
  struct special_node *s = nullptr;
  auto *t = static_cast<struct tab *>(obj->special_data);

  if ((t == nullptr) || !has_marker_space(p_max_size)) { return; }

  s = new_special(p, text_node_t::TAB);
  s->width = dpi_scale(t->width);
  s->arg = dpi_scale(t->arg);
}
