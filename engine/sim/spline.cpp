// Spline generation for projectiles (see spline.hpp). Float arithmetic follows the original's SSE code order.
#include "sim/spline.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace ron::sim {

namespace {

// The tables are built once from float arguments (i * 0.5f * 0.017453292f). The libm results are rounded from
// double so every platform builds the same table.
const std::array<float, 360>& half_table(bool sine) {
	static const auto build = [](bool s) {
		std::array<float, 360> t{};
		for (int32_t i = 0; i < 360; i++) {
			const float a = (float(i) * 0.5f) * 0.017453292f;
			t[size_t(i)] = s ? float(std::sin(double(a))) : float(std::cos(double(a)));
		}
		return t;
	};
	static const std::array<float, 360> cos_t = build(false), sin_t = build(true);
	return sine ? sin_t : cos_t;
}

// Spline::calc_bspline_basis @9116e0 (Cox - de Boor; an index past the knots reads as 1).
float basis(const std::vector<float>& k, float t, int32_t i, int32_t p) {
	const int32_t kc = int32_t(k.size());
	if (i + p >= kc) return 1.0f;
	if (p == 0) return (t >= k[size_t(i)] && k[size_t(i + 1)] > t) ? 1.0f : 0.0f;
	float a = 0.0f;
	const float d1 = t - k[size_t(i)], e1 = k[size_t(i + p)] - k[size_t(i)];
	if (d1 > 0.0f && e1 > 0.0f) a = basis(k, t, i, p - 1) * (d1 / e1);
	if (i + p + 1 < kc) {  // (the original reads one past the knots here; never reached by the projectile splines)
		const float d2 = k[size_t(i + p + 1)] - t, e2 = k[size_t(i + p + 1)] - k[size_t(i + 1)];
		if (d2 > 0.0f && e2 > 0.0f) a = a + basis(k, t, i + 1, p - 1) * (d2 / e2);
	}
	return a;
}

}  // namespace

float half_degree_cos(int32_t deg) { return half_table(false)[size_t(deg) % 360]; }
float half_degree_sin(int32_t deg) { return half_table(true)[size_t(deg) % 360]; }

void quat_rotate(SplineV& p, float qx, float qy, float qz, float qw) {
	const float x = p.x, y = p.y, z = p.z;
	float a = qz * qz + qy * qy;
	const float b = (qz * qx - qw * qy) * z + (qw * qz + qy * qx) * y;
	const float c = qz * qz + qx * qx;
	const float d = (qw * qx + qz * qy) * z + (qy * qx - qw * qz) * x;
	p.x = (1.0f - (a + a)) * x + b + b;
	a = qy * qy + qx * qx;
	p.y = (1.0f - (c + c)) * y + d + d;
	const float e = (qz * qy - qw * qx) * y + (qw * qy + qz * qx) * x;
	p.z = (1.0f - (a + a)) * z + e + e;
}

void spline_calc_from_dir(std::vector<float>& out, const SplineV& start, const SplineV& ctl, const SplineV& end,
                          const SplineV& dir, float seg_len) {
	std::vector<SplineV> P{start, ctl};
	int32_t order = 2;
	const float dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);  // Vector<float>::length
	if (dl != 0.0f) {
		P.push_back(dir);
		order = 3;
	}
	P.push_back(end);
	const int32_t n = int32_t(P.size());
	// set_min_seg_length: float squares, double sqrt, float sum.
	float L = 0.0f;
	for (int32_t i = 1; i < n; i++) {
		const float dx = P[size_t(i)].x - P[size_t(i - 1)].x, dy = P[size_t(i)].y - P[size_t(i - 1)].y,
		            dz = P[size_t(i)].z - P[size_t(i - 1)].z;
		L = float(std::sqrt(double((dx * dx + dy * dy) + dz * dz))) + L;
	}
	const float q = L / seg_len;
	int32_t segs = uint16_t(int16_t(std::isfinite(q) && std::fabs(q) < 2147483648.0f ? int32_t(q) : INT32_MIN));
	// calc_spline (factor 4.0)
	if (n <= order) order = n - 1;
	const int32_t m = int32_t(float(n) * 4.0f);
	if (m != 0 && m < segs) segs = m;
	if (segs < order) segs = order;
	// clamp_knots (uniform, clamped)
	std::vector<float> k;
	float acc = 0.0f;
	for (int32_t i = 0; i <= order + n; i++) {
		if (i > order && i <= n) acc = acc + 1.0f;
		k.push_back(acc);
	}
	// generate_bspline
	out.clear();
	const int32_t last = int32_t(k.size()) - 1;
	float step = (k[size_t(last)] - k[0]) / float(segs);
	if (step == 0.0f) step = 1.0f;  // ("Spline knot problem, 0 delta")
	auto push = [&](float x, float y, float z) { out.push_back(x), out.push_back(y), out.push_back(z); };
	push(P[0].x, P[0].y, P[0].z);
	float t = k[0] + step;
	int32_t span = 0;
	while (t < k[size_t(last)]) {
		for (int32_t j = span + 1; j < int32_t(k.size()); j++, span++)
			if (t <= k[size_t(span + 1)] && k[size_t(span)] < k[size_t(span + 1)]) break;
		if (last < span) break;
		float sx = 0.0f, sy = 0.0f, sz = 0.0f;
		for (int32_t j = std::max(0, span - order); j <= span && j < n; j++) {
			const float N = basis(k, t, j, order);
			sx = sx + P[size_t(j)].x * N;
			sy = sy + P[size_t(j)].y * N;
			sz = sz + P[size_t(j)].z * N;
		}
		t = t + step;
		push(sx, sy, sz);
	}
	if (0.001 < double(k[size_t(last)] - (t - step))) push(P[size_t(n - 1)].x, P[size_t(n - 1)].y, P[size_t(n - 1)].z);
}

}  // namespace ron::sim
