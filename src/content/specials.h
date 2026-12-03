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
#ifndef _SPECIALS_H
#define _SPECIALS_H

#include <string>
#include <tuple>
#include <variant>
#include <vector>
#include "colours.hh"

using graph_data_key = std::variant<std::monostate, std::string, size_t>;
inline const graph_data_key graph_parent_obj_key = std::monostate{};

/* special stuff in text_buffer */

#define SPECIAL_CHAR '\x01'

// don't use spaces in LOGGRAPH or NORMGRAPH if you change them
#define LOGGRAPH "-l"
#define TEMPGRAD "-t"
#define INVERTX "-x"
#define INVERTY "-y"
#define MINHEIGHT "-m"

enum class text_node_t : uint32_t {
  NONSPECIAL = 0,
  HORIZONTAL_LINE = 1,
  STIPPLED_HR,
  BAR,
  FG,
  BG,
  OUTLINE,
  ALIGNR,
  ALIGNC,
  GAUGE,
  GRAPH,
  OFFSET,
  VOFFSET,
  SAVE_COORDINATES,
  FONT,
  GOTO,
  TAB
};
constexpr uint32_t operator*(text_node_t index) {
  return static_cast<uint32_t>(index);
}

struct special_node {
  text_node_t type;
  short height;
  short width;
  double arg;
  std::vector<double> graph_data;
  size_t data_hash; /* identifies the data source; detects slot reuse */
  double scale;     /* maximum value */
  short show_scale;
  int graph_width;
  int scaled; /* auto adjust maximum */
  int scale_log;
  bool colours_set;
  Colour first_colour;  // for graph gradient
  Colour last_colour;
  short font_added;
  char tempgrad;
  char speedgraph;
  char invertx;
  char inverty;
  int minheight;
  struct special_node *next;
};

/* direct access to the registered specials (FIXME: bad encapsulation) */
extern struct special_node *specials;
extern int special_count;

// Isolate registrations while evaluating text whose special markers will be
// discarded. Preserve both the current frame and slots retained across frames.
class temporary_specials {
 public:
  temporary_specials();
  ~temporary_specials();
  temporary_specials(const temporary_specials &) = delete;
  temporary_specials &operator=(const temporary_specials &) = delete;

 private:
  special_node *saved_specials;
  int saved_count;
  double saved_maxspeedval;
  Colour saved_color;
  bool saved_temporary;
};

/* forward declare to avoid mutual inclusion between specials.h and
 * text_object.h */
struct text_object;

/* scanning special arguments */
const char *scan_bar(struct text_object *, const char *, double,
                     bool reverse = false);
const char *scan_gauge(struct text_object *, const char *, double);
std::pair<char *, size_t> scan_command(const char *);
#ifdef BUILD_GUI
void scan_font(struct text_object *, const char *);
bool scan_graph(struct text_object *, const char *, double, char,
                graph_data_key key = graph_parent_obj_key);
void scan_tab(struct text_object *, const char *);
void scan_hr(struct text_object *, const char *);
void scan_stippled_hr(struct text_object *, const char *);

/* printing specials */
void new_font(struct text_object *, char *, unsigned int);
void new_graph(struct text_object *, char *, int, double);
void new_hr(struct text_object *, char *, unsigned int);
void new_stippled_hr(struct text_object *, char *, unsigned int);
#endif /* BUILD_GUI */
void new_gauge(struct text_object *, char *, unsigned int, double);
void new_bar(struct text_object *, char *, unsigned int, double);
void new_fg(struct text_object *, char *, unsigned int);
void new_bg(struct text_object *, char *, unsigned int);
void new_outline(struct text_object *, char *, unsigned int);
void new_offset(struct text_object *, char *, unsigned int);
void new_voffset(struct text_object *, char *, unsigned int);
void new_save_coordinates(struct text_object *, char *, unsigned int);
void new_alignr(struct text_object *, char *, unsigned int);
void new_alignc(struct text_object *, char *, unsigned int);
void new_goto(struct text_object *, char *, unsigned int);
void new_tab(struct text_object *, char *, unsigned int);

struct special_node *new_special(char *buf, enum text_node_t t);

#endif /* _SPECIALS_H */
