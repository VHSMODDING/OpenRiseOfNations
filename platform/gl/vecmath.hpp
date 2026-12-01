// Portable stand-ins for the <simd/simd.h> types and functions the Metal front end uses, so the SDL2 / OpenGL port can
// keep the same maths code on Windows and Linux. Column-major 4x4 matrices (columns[i]), as simd and OpenGL.
#pragma once

#include <cmath>

struct simd_float2 {
	float x = 0, y = 0;
	float& operator[](int i) { return (&x)[i]; }
	float operator[](int i) const { return (&x)[i]; }
};
struct simd_float3 {
	float x = 0, y = 0, z = 0;
	float& operator[](int i) { return (&x)[i]; }
	float operator[](int i) const { return (&x)[i]; }
};
struct simd_float4 {
	float x = 0, y = 0, z = 0, w = 0;
	float& operator[](int i) { return (&x)[i]; }
	float operator[](int i) const { return (&x)[i]; }
	simd_float3 xyz() const { return {x, y, z}; }
};
struct simd_float4x4 {
	simd_float4 columns[4];
};

inline simd_float2 simd_make_float2(float x, float y) { return {x, y}; }
inline simd_float3 simd_make_float3(float x, float y, float z) { return {x, y, z}; }
inline simd_float4 simd_make_float4(float x, float y, float z, float w) { return {x, y, z, w}; }
inline simd_float4 simd_make_float4(simd_float3 v, float w) { return {v.x, v.y, v.z, w}; }

#define RON_VEC_OPS(T, N)                                                                             \
	inline T operator+(T a, T b) { for (int i = 0; i < N; i++) a[i] += b[i]; return a; }              \
	inline T operator-(T a, T b) { for (int i = 0; i < N; i++) a[i] -= b[i]; return a; }              \
	inline T operator*(T a, T b) { for (int i = 0; i < N; i++) a[i] *= b[i]; return a; }              \
	inline T operator/(T a, T b) { for (int i = 0; i < N; i++) a[i] /= b[i]; return a; }              \
	inline T operator*(T a, float s) { for (int i = 0; i < N; i++) a[i] *= s; return a; }             \
	inline T operator*(float s, T a) { return a * s; }                                                \
	inline T operator/(T a, float s) { for (int i = 0; i < N; i++) a[i] /= s; return a; }             \
	inline T operator+(T a, float s) { for (int i = 0; i < N; i++) a[i] += s; return a; }             \
	inline T operator-(T a, float s) { for (int i = 0; i < N; i++) a[i] -= s; return a; }             \
	inline T operator-(T a) { for (int i = 0; i < N; i++) a[i] = -a[i]; return a; }                   \
	inline T& operator+=(T& a, T b) { return a = a + b; }                                             \
	inline T& operator-=(T& a, T b) { return a = a - b; }                                             \
	inline T& operator*=(T& a, float s) { return a = a * s; }                                         \
	inline T& operator*=(T& a, T b) { return a = a * b; }                                             \
	inline T& operator/=(T& a, float s) { return a = a / s; }                                         \
	inline float simd_dot(T a, T b) { float d = 0; for (int i = 0; i < N; i++) d += a[i] * b[i]; return d; } \
	inline float simd_length(T a) { return std::sqrt(simd_dot(a, a)); }                               \
	inline float simd_distance(T a, T b) { return simd_length(a - b); }                               \
	inline T simd_normalize(T a) { const float l = simd_length(a); return l > 0 ? a / l : a; }       \
	inline T simd_min(T a, T b) { for (int i = 0; i < N; i++) a[i] = a[i] < b[i] ? a[i] : b[i]; return a; } \
	inline T simd_max(T a, T b) { for (int i = 0; i < N; i++) a[i] = a[i] > b[i] ? a[i] : b[i]; return a; } \
	inline T simd_mix(T a, T b, T t) { return a + (b - a) * t; }                                      \
	inline T simd_clamp(T v, T lo, T hi) { return simd_min(simd_max(v, lo), hi); }

RON_VEC_OPS(simd_float2, 2)
RON_VEC_OPS(simd_float3, 3)
RON_VEC_OPS(simd_float4, 4)
#undef RON_VEC_OPS

inline simd_float3 simd_cross(simd_float3 a, simd_float3 b) {
	return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline simd_float4x4 simd_matrix(simd_float4 c0, simd_float4 c1, simd_float4 c2, simd_float4 c3) {
	simd_float4x4 m;
	m.columns[0] = c0, m.columns[1] = c1, m.columns[2] = c2, m.columns[3] = c3;
	return m;
}

static const simd_float4x4 matrix_identity_float4x4 = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};

inline simd_float4 simd_mul(const simd_float4x4& m, simd_float4 v) {
	return m.columns[0] * v.x + m.columns[1] * v.y + m.columns[2] * v.z + m.columns[3] * v.w;
}
inline simd_float4x4 simd_mul(const simd_float4x4& a, const simd_float4x4& b) {
	simd_float4x4 r;
	for (int i = 0; i < 4; i++) r.columns[i] = simd_mul(a, b.columns[i]);
	return r;
}
inline simd_float4x4 matrix_multiply(const simd_float4x4& a, const simd_float4x4& b) { return simd_mul(a, b); }
inline simd_float4 operator*(const simd_float4x4& m, simd_float4 v) { return simd_mul(m, v); }
inline simd_float4x4 operator*(const simd_float4x4& a, const simd_float4x4& b) { return simd_mul(a, b); }

inline float simd_determinant(const simd_float4x4& m) {
	const float* a = &m.columns[0].x;
	auto e = [&](int c, int r) { return a[c * 4 + r]; };
	float det = 0;
	for (int c = 0; c < 4; c++) {
		float minor[9];
		int k = 0;
		for (int cc = 0; cc < 4; cc++) {
			if (cc == c) continue;
			for (int r = 1; r < 4; r++) minor[k++] = e(cc, r);
		}
		const float d3 = minor[0] * (minor[4] * minor[8] - minor[7] * minor[5]) - minor[3] * (minor[1] * minor[8] - minor[7] * minor[2]) +
		                 minor[6] * (minor[1] * minor[5] - minor[4] * minor[2]);
		det += ((c & 1) ? -1.0f : 1.0f) * e(c, 0) * d3;
	}
	return det;
}

inline simd_float4x4 simd_transpose(const simd_float4x4& m) {
	simd_float4x4 r;
	for (int c = 0; c < 4; c++)
		for (int k = 0; k < 4; k++) r.columns[c][k] = m.columns[k][c];
	return r;
}
