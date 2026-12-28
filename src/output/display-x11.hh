/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Please see LICENSE.md and LICENSE.BSD for details
 *
 * Copyright (C) 2018-2021 François Revol et al.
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

#ifndef DISPLAY_X11_HH
#define DISPLAY_X11_HH

#include "config.h"

#include <memory>

#include "display-output.hh"

namespace conky {

/*
 * A base class for X11 display output.
 */
class display_output_x11 : public display_output_base {
 public:
  explicit display_output_x11();

  virtual ~display_output_x11() {}

  // connect to DISPLAY and other stuff
  virtual bool initialize();
  virtual bool shutdown();

  virtual bool main_loop_wait(double);

  virtual void sigterm_cleanup();
  virtual void cleanup();

  // drawing primitives
  virtual void set_foreground_color(Colour);

  virtual int calc_text_width(const char *);

  // GUI interface
  virtual void draw_string_at(int, int, const char *, int);
  // X11 lookalikes
  virtual void set_line_style(int, bool);
  virtual void set_dashes(char *);
  virtual void draw_line(int, int, int, int);
  virtual void draw_rect(int, int, int, int);
  virtual void fill_rect(int, int, int, int);
  virtual void draw_arc(int, int, int, int, int, int);
  virtual void move_win(int, int);
  virtual float get_dpi_scale();

  virtual void end_draw_stuff();
  virtual void clear_text(int);

  virtual int font_height(unsigned int);
  virtual int font_ascent(unsigned int);
  virtual int font_descent(unsigned int);
  virtual void setup_fonts(void);
  virtual void set_font(unsigned int);
  virtual void free_fonts(bool);
  virtual void load_fonts(bool);

  virtual std::weak_ptr<conky::draw_surface> drawing_surface();
  virtual void draw_images();

  /// (Re)create the cairo xlib surface for the current drawable/geometry if
  /// `BUILD_LUA_CAIRO_XLIB` is enabled, no-op otherwise.
  void update_surface();

#ifdef BUILD_LUA_CAIRO_XLIB
  void invalidate_surface() { current_surface.reset(); }
#endif

  // X11-specific
 private:
#ifdef BUILD_LUA_CAIRO_XLIB
  std::shared_ptr<conky::draw_surface> current_surface;
#endif /* BUILD_LUA_CAIRO_XLIB */
};

bool x11_prepare_reload(lua::state &config);
void x11_cancel_reload();
bool x11_reuse_drawable();

}  // namespace conky

#endif /* DISPLAY_X11_HH */
