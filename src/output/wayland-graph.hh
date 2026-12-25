// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CONKY_WAYLAND_GRAPH_HH
#define CONKY_WAYLAND_GRAPH_HH

#include <cairo.h>

namespace conky {

inline void draw_cairo_graph_border(cairo_t *cr, int x, int y, int w, int h) {
  // XDrawRectangle centers odd-width strokes on a pixel, even ones on an edge.
  const double offset =
      static_cast<int>(cairo_get_line_width(cr)) % 2 ? 0.5 : 0;
  cairo_rectangle(cr, x + offset, y + offset, w, h);
  cairo_stroke(cr);
}

inline void draw_cairo_graph_bar(cairo_t *cr, int x, int y1, int y2) {
  // A one-pixel column is centered on x, but its butt caps must land on
  // pixel boundaries. A half-pixel shift in y blends into the border.
  cairo_move_to(cr, x + 0.5, y1);
  cairo_line_to(cr, x + 0.5, y2);
  cairo_stroke(cr);
}

}  // namespace conky

#endif
