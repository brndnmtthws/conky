// SPDX-License-Identifier: GPL-3.0-or-later
#include "catch2/catch.hpp"
#include "config.h"

#ifdef BUILD_WAYLAND
#include <cairo.h>

#include <memory>

#include "output/wayland-graph.hh"

TEST_CASE("wayland_graph_pixels", "[wayland][graph]") {
  std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface{
      cairo_image_surface_create(CAIRO_FORMAT_A8, 16, 16),
      cairo_surface_destroy};
  std::unique_ptr<cairo_t, decltype(&cairo_destroy)> cr{
      cairo_create(surface.get()), cairo_destroy};
  auto pixel = [&](int x, int y) {
    cairo_surface_flush(surface.get());
    return cairo_image_surface_get_data(
        surface.get())[y * cairo_image_surface_get_stride(surface.get()) + x];
  };

  SECTION("columns from empty to full stay inside the outline") {
    cairo_set_line_width(cr.get(), 1);
    cairo_set_source_rgba(cr.get(), 1, 1, 1, 1);
    conky::draw_cairo_graph_border(cr.get(), 2, 2, 12, 11);
    // A distinct alpha makes even partial overdraw of the border observable.
    cairo_set_operator(cr.get(), CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr.get(), 1, 1, 1, 0.5);
    for (int i = 0; i <= 10; ++i) {
      conky::draw_cairo_graph_bar(cr.get(), 3 + i, 13, 13 - i);
    }

    for (int y = 0; y < 16; ++y) {
      for (int x = 0; x < 16; ++x) {
        CAPTURE(x, y);
        if (x < 2 || x > 14 || y < 2 || y > 13) {
          CHECK(pixel(x, y) == 0);
        } else if (x == 2 || x == 14 || y == 2 || y == 13) {
          CHECK(pixel(x, y) == 255);
        } else {
          CHECK(pixel(x, y) == (y >= 13 - (x - 3) ? 128 : 0));
        }
      }
    }
  }

  SECTION("even-width borders straddle the pixel boundary") {
    cairo_set_line_width(cr.get(), 2);
    conky::draw_cairo_graph_border(cr.get(), 2, 2, 12, 11);
    CHECK(pixel(5, 11) == 0);
    CHECK(pixel(5, 12) == 255);
    CHECK(pixel(5, 13) == 255);
    CHECK(pixel(5, 14) == 0);
  }
}
#endif
