// NativeXRenderer - the render scale: host pixels per guest pixel (internal, D37).
//
// Everything the game renders is drawn at this scale: render targets, viewports, scissors, resolves and the
// textures they produce. It follows the screen (the largest at which the game's image fits the output), so
// it need not be a whole number. It is chosen once, at startup, per axis; both axes are equal for now (a
// different aspect ratio would make them differ).
//
// A guest pixel coordinate becomes a host one by HostX() and HostY(), with the same rounding for both edges
// of a rectangle: rectangles that touch in guest pixels touch on the host too, with no gap and no overlap.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace native_x_renderer {

struct RenderScale {
  float x = 1.0f, y = 1.0f;

  bool scaled() const { return x != 1.0f || y != 1.0f; }
  // A guest pixel coordinate (an edge, or a size from 0) on the host.
  int32_t HostX(int64_t guest) const { return int32_t(std::floor(double(guest) * x + 0.5)); }
  int32_t HostY(int64_t guest) const { return int32_t(std::floor(double(guest) * y + 0.5)); }
  uint32_t HostWidth(uint32_t guest) const { return uint32_t(std::max(HostX(guest), int32_t(1))); }
  uint32_t HostHeight(uint32_t guest) const { return uint32_t(std::max(HostY(guest), int32_t(1))); }
  // How many of a target's first host columns and rows a rectangle from the guest's pixel 0 does not reach. Direct3D
  // 9's pixel centers are at whole coordinates and the host's half a pixel after them, so everything is drawn half a
  // guest pixel to the right and down: half a pixel times the scale on the host, past the center of the first one (at
  // a scale above 1), the first two (above 3) and so on (D-next-11).
  uint32_t UndrawnColumns() const { return Undrawn(x); }
  uint32_t UndrawnRows() const { return Undrawn(y); }

 private:
  // The centers before the edge: a center on it is drawn. The margin is for a scale such as 3, whose edge is on one.
  static uint32_t Undrawn(float scale) { return uint32_t(std::max(std::ceil(scale * 0.5 - 0.5 - 0.001), 0.0)); }
};

}  // namespace native_x_renderer
