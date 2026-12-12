// Spline (spline.obj) as the projectile code uses it (docs/combat-spec.md 4.8 step 12, 4.9 step 3): a fresh Spline
// (Spline::clear: B-spline generator, flags 0) fed by Spline::calc_from_dir. The generated points drive the flight
// time (their count) and the homing test of rockets, torpedoes and missiles.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace ron::sim {

struct SplineV {
	float x = 0, y = 0, z = 0;
};

// Spline::calc_from_dir @913960 -> set_min_seg_length @9125e0 -> calc_spline @912f00 -> clamp_knots @910be0 +
// generate_bspline @911820 (calc_bspline_basis @9116e0). Control points: start, ctl, [dir when its length is not 0],
// end; order 2 (3 with dir); segments = (int)(polyline length / seg_len), capped at 4 x points. `out` receives the
// generated points (x, y, z triples).
void spline_calc_from_dir(std::vector<float>& out, const SplineV& start, const SplineV& ctl, const SplineV& end,
                          const SplineV& dir, float seg_len);

// Spline::calc_nuke_spline @913ad0 (OBJMASK_MISSILE shooters; the flight time is the point count - 1):
// - nuclear missile: 12 control points rising to 20000 above the midpoint, knot spans 100, 30, 15 then 10, order 3,
//   120 segments;
// - cruise missile (`cruise`): start, start + 250, one point per wcoord of the way at flight_z(x, y) (ground + 250, + 750
//   over forest, + 1250 over mountains), end + 250, end; spans 30, segments = length / 96.
void spline_calc_nuke(std::vector<float>& out, const SplineV& start, const SplineV& end, bool cruise,
                      const std::function<int32_t(int32_t, int32_t)>& flight_z);

// fast_half_degree_to_cosine @a29010 / fast_half_degree_to_sine @a29110: cos / sin of (deg / 2) degrees from a
// 360-entry float table (deg 0..359).
float half_degree_cos(int32_t deg);
float half_degree_sin(int32_t deg);

// Point<float>::rotate @420b10 by the quaternion (qx, qy, qz, qw).
void quat_rotate(SplineV& p, float qx, float qy, float qz, float qw);

}  // namespace ron::sim
