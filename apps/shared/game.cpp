#define _USE_MATH_DEFINES
// The in-game view of the SDL2 / OpenGL front end: the port of apps/map-mac/main.mm's MapRenderer.
#include "game.hpp"

#include <ctime>
#include "assets/strings.hpp"
#include "sim/taunts.hpp"
#include "sim/animals.hpp"
#include "sim/capture.hpp"
#include "sim/ai.hpp"
#include "sim/economy.hpp"
#include "sim/groups.hpp"
#include "sim/guard.hpp"
#include "sim/heroes.hpp"
#include "sim/search.hpp"
#include "../shared/command_card.hpp"
#include "keymap.hpp"
#include "sim/placement.hpp"
#include "sim/air.hpp"
#include "sim/nuke.hpp"
#include "sim/combat.hpp"
#include "sim/compass.hpp"
#include "sim/garrison.hpp"
#include "sim/snapshot.hpp"
#include "sim/fog.hpp"
#include "sim/orders.hpp"
#include "sim/production.hpp"
#include "sim/spells.hpp"
#include "sim/passability.hpp"
#include "tutorialwin.hpp"

#include <cstdarg>
#include <cstring>

// Game camera (docs/terrain-spec.md B7): orthographic, yaw 45 degrees, 30 degrees above the horizon.
// Basis from the disassembly; viewed from above, world +x runs right-down and +y left-down on screen.
static const simd_float3 kRight = {0.70710678f, -0.70710678f, 0.0f};
static const simd_float3 kUp = {-0.35355339f, -0.35355339f, 0.8660254f};
static const simd_float3 kBack = {0.61237244f, 0.61237244f, 0.5f};  // from the look-at point toward the eye
// World units per pixel at each zoom level, for screens at least 1280 pixels wide: 3 / ratio[level].
static const float kZoomRatio[7] = {0.08f, 0.1f, 0.25f, 1.0f / 3.0f, 0.5f, 2.0f / 3.0f, 1.0f};

static float units_per_pixel(int level, float screen_w) {
	return 3.0f * std::max(screen_w, 1280.0f) / screen_w / kZoomRatio[std::clamp(level, 0, 6)];
}

// View (rows: right, up, back) and orthographic projection to Metal clip space (depth 0..1).
static void camera_matrices(simd_float3 look_at, float upp, float w, float h, simd_float4x4& view, simd_float4x4& proj) {
	const float dist = 60000.0f;
	const simd_float3 eye = look_at + kBack * dist;
	view = simd_matrix(simd_make_float4(kRight.x, kUp.x, kBack.x, 0), simd_make_float4(kRight.y, kUp.y, kBack.y, 0),
	                   simd_make_float4(kRight.z, kUp.z, kBack.z, 0),
	                   simd_make_float4(-simd_dot(kRight, eye), -simd_dot(kUp, eye), -simd_dot(kBack, eye), 1));
	const float zn = 1000.0f, zf = 2.0f * dist;
	proj = simd_matrix(simd_make_float4(2.0f / (w * upp), 0, 0, 0), simd_make_float4(0, 2.0f / (h * upp), 0, 0),
	                   simd_make_float4(0, 0, -1.0f / (zf - zn), 0), simd_make_float4(0, 0, -zn / (zf - zn), 1));
}

// Terrain render states (TerrainOut's own, not in the named table): "Base Terrain" is TEXTURE x DIFFUSE (the baked
// vertex light) with vertex alpha, alpha-blended, depth test and write, and lit again in the shader; water is the
// vertex colour, lit, blended over everything, no depth write. docs/lighting-spec.md section 7.
static ron::RenderState land_state() {
	ron::RenderState rs;
	rs.name = "Terrain Land";
	rs.enables = ron::rs_enable::kDepthTest | ron::rs_enable::kDepthWrite | ron::rs_enable::kAlphaBlend | ron::rs_enable::kLighting;
	rs.src_blend = ron::BlendMode::SrcAlpha;
	rs.dst_blend = ron::BlendMode::InvSrcAlpha;
	rs.cull = ron::CullMode::CCW;
	rs.stage[0] = {ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Diffuse,
	               ron::TextureOp::SelectArg2, ron::TextureArg::Texture, ron::TextureArg::Diffuse, 0,
	               ron::TexAddress::Wrap, ron::TexAddress::Wrap};
	return rs;
}

// Trees: the game's "Tree Blend" (fake-lit). Its diffuse is the tree's vertex colour and tfactor is set per draw in
// flush_trees (not decoded yet): a neutral 0.5 grey diffuse makes ADDSIGNED pass the texture through.
static ron::RenderState tree_state() {
	ron::RenderState rs = *ron::find_render_state("Tree Blend");
	rs.cull = ron::CullMode::None;
	return rs;
}

// Transitions (TerrainOut+0x442c): depth test LESSEQUAL without write, blended, lit. Colour = ground texture x diffuse,
// alpha = diffuse alpha x mask alpha (stage 1 samples the mask with UV1). docs/terrain-spec.md B2a T8.
static ron::RenderState transition_state() {
	ron::RenderState rs = land_state();
	rs.name = "Transitions";
	rs.enables = ron::rs_enable::kDepthTest | ron::rs_enable::kAlphaBlend | ron::rs_enable::kLighting;
	rs.stage[0].address_u = rs.stage[0].address_v = ron::TexAddress::Clamp;
	rs.stage[1] = {ron::TextureOp::SelectArg2, ron::TextureArg::Texture, ron::TextureArg::Current,
	               ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Current, 1,
	               ron::TexAddress::Clamp, ron::TexAddress::Clamp};
	return rs;
}

// Ocean overlays ("CoralSandy", then "CoralTrans" with the coral texture): no depth test, alpha from the mask only.
static ron::RenderState coral_state(bool coral) {
	ron::RenderState rs = transition_state();
	rs.name = coral ? "CoralTrans" : "CoralSandy";
	rs.enables = ron::rs_enable::kAlphaBlend | ron::rs_enable::kLighting | ron::rs_enable::kPointSampling;
	rs.stage[0].address_u = rs.stage[0].address_v = coral ? ron::TexAddress::Clamp : ron::TexAddress::Wrap;
	rs.stage[1].alpha_op = ron::TextureOp::SelectArg1;
	return rs;
}

// "OceanFloor": depth test without write, no blending, lit; rgb = tex(UV0) x tex(UV1) x 2 x diffuse (water-spec 2.5).
static ron::RenderState floor_state() {
	ron::RenderState rs = land_state();
	rs.name = "OceanFloor";
	rs.enables = ron::rs_enable::kDepthTest | ron::rs_enable::kLighting;
	rs.stage[0] = {ron::TextureOp::Modulate2x, ron::TextureArg::Texture, ron::TextureArg::Diffuse,
	               ron::TextureOp::SelectArg2, ron::TextureArg::Texture, ron::TextureArg::Diffuse, 0,
	               ron::TexAddress::Wrap, ron::TexAddress::Wrap};
	rs.stage[1] = {ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Current,
	               ron::TextureOp::SelectArg2, ron::TextureArg::Texture, ron::TextureArg::Current, 1,
	               ron::TexAddress::Clamp, ron::TexAddress::Clamp};
	return rs;
}

// "Mountain Blend" (MountainsOut): rgb = tex0 x diffuse + tex1 - 0.5, a = tex0.a x tex1.a; depth test and write,
// alpha test > 0, lit. Stage 1 carries the range's RING/MAIN alpha with baked shading on UV1.
static ron::RenderState mountain_state() {
	ron::RenderState rs;
	rs.name = "Mountain Blend";
	rs.enables = 0x287;
	rs.src_blend = ron::BlendMode::SrcAlpha;
	rs.dst_blend = ron::BlendMode::InvSrcAlpha;
	rs.alpha_func = ron::CompareFunc::Greater;
	rs.cull = ron::CullMode::CCW;
	rs.stage[0] = {ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Diffuse,
	               ron::TextureOp::SelectArg1, ron::TextureArg::Texture, ron::TextureArg::Current, 0,
	               ron::TexAddress::Wrap, ron::TexAddress::Wrap};
	rs.stage[1] = {ron::TextureOp::AddSigned, ron::TextureArg::Texture, ron::TextureArg::Current,
	               ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Current, 1,
	               ron::TexAddress::Clamp, ron::TexAddress::Clamp};
	return rs;
}

// "Weathering Underlay" (snowcaps): no depth test, blended, fake-lit; rgb = tex(UV0) x diffuse, a = tex(UV1).a.
static ron::RenderState snowcap_state() {
	ron::RenderState rs = mountain_state();
	rs.name = "Weathering Underlay";
	rs.enables = 0x20004;
	rs.stage[0] = {ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Diffuse,
	               ron::TextureOp::SelectArg2, ron::TextureArg::Texture, ron::TextureArg::Diffuse, 0,
	               ron::TexAddress::Clamp, ron::TexAddress::Clamp};
	rs.stage[1] = {ron::TextureOp::SelectArg2, ron::TextureArg::Texture, ron::TextureArg::Current,
	               ron::TextureOp::SelectArg1, ron::TextureArg::Texture, ron::TextureArg::Current, 1,
	               ron::TexAddress::Clamp, ron::TexAddress::Clamp};
	return rs;
}

// Fog-of-war overlay (docs/fog-spec.md 9.2): the FOGTEX ramp's colour and alpha (black, alpha by fog level), blended
// over everything drawn on the ground; depth tested so objects standing in front are not covered, no depth write.
static ron::RenderState fog_state() {
	ron::RenderState rs;
	rs.name = "Fog Overlay";
	rs.enables = 0x5;
	rs.src_blend = ron::BlendMode::SrcAlpha;
	rs.dst_blend = ron::BlendMode::InvSrcAlpha;
	rs.cull = ron::CullMode::None;
	rs.stage[0] = {ron::TextureOp::SelectArg1, ron::TextureArg::Texture, ron::TextureArg::Diffuse,
	               ron::TextureOp::SelectArg1, ron::TextureArg::Texture, ron::TextureArg::Diffuse, 0,
	               ron::TexAddress::Clamp, ron::TexAddress::Clamp};
	return rs;
}

// "Farm Blend" (Farms::init, a RenderState of its own): RenderState defaults plus enables |= 0x20084 (depth test and
// write, blend, alpha test with the default ALWAYS, fake light), SRCALPHA / INVSRCALPHA, stage 0 colour and alpha both
// MODULATE(TEXTURE, DIFFUSE). docs/farms-spec.md section 4.
static ron::RenderState farm_state() {
	ron::RenderState rs;
	rs.name = "Farm Blend";
	rs.enables = 0x20087;
	rs.src_blend = ron::BlendMode::SrcAlpha;
	rs.dst_blend = ron::BlendMode::InvSrcAlpha;
	rs.cull = ron::CullMode::CCW;
	rs.stage[0] = {ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Current,
	               ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Current, 0,
	               ron::TexAddress::Wrap, ron::TexAddress::Wrap};
	return rs;
}

// River troughs ("trough_rs"): no depth test, blended, lit; colour and alpha = texture x diffuse.
static ron::RenderState trough_state() {
	ron::RenderState rs = land_state();
	rs.name = "River Trough";
	rs.enables = 0x204;
	rs.cull = ron::CullMode::None;
	rs.stage[0].alpha_op = ron::TextureOp::Modulate;
	rs.stage[0].alpha_arg1 = ron::TextureArg::Texture;
	rs.stage[0].alpha_arg2 = ron::TextureArg::Diffuse;
	return rs;
}

// River water sheen ("water_rs"): depth test without write, blended, unlit; the newwater frame x diffuse, alpha =
// diffuse x the RIVERTEX_WATER alpha on UV1.
static ron::RenderState river_water_state() {
	ron::RenderState rs = land_state();
	rs.name = "River Water";
	rs.enables = 0x5;
	rs.cull = ron::CullMode::None;
	rs.stage[1] = {ron::TextureOp::SelectArg2, ron::TextureArg::Texture, ron::TextureArg::Current,
	               ron::TextureOp::Modulate, ron::TextureArg::Texture, ron::TextureArg::Current, 1,
	               ron::TexAddress::Wrap, ron::TexAddress::Wrap};
	return rs;
}

static ron::RenderState water_state() {
	ron::RenderState rs = land_state();
	rs.name = "Terrain Water";
	rs.enables = ron::rs_enable::kDepthTest | ron::rs_enable::kAlphaBlend;
	rs.cull = ron::CullMode::None;
	rs.stage[0].color_op = ron::TextureOp::SelectArg2;
	return rs;
}

// GameInfo difficulty from --difficulty (0 easiest .. 5; -1 keeps the default 2). AI armies only attack once they
// have enough standard units for the current military epoch (ai-spec find_target); in tut5 that takes difficulty 4.
int g_difficulty = -1;
std::function<bool()> g_pump_frame;
// The LAN session of the game being loaded / played (nullptr: solo). Owned here; the front end creates it.
std::unique_ptr<ron::net::Lan> g_lan;
// The skirmish setup of a solo game (a LAN game uses g_lan->setup()).
ron::net::Setup g_setup;
ron::sim::CtwGame* g_ctw = nullptr;

// Applies a skirmish setup to the scenario players (before Game::load; every peer does the same) and returns the seat
// of each peer. Without per-player settings: peer 0 takes the first human seat, peer i the i-th computer seat.

// Debugging aid: RON_SKIP=floor,land,trans,coral,water skips those passes.
static bool debug_skip(const char* pass) {
	static const std::string skip = getenv("RON_SKIP") ? std::string(",") + getenv("RON_SKIP") + "," : std::string();
	return !skip.empty() && skip.find(std::string(",") + pass + ",") != std::string::npos;
}
// IFaceMiniLibrary::update_visibility @008145a0 for the console player. Epoch lines: military 572, civic 565,
// commerce 558, science 551 (+ LeaderDataEncrypt.epoch[cat]); finals 579..582. GameInfo.flags bit 31 (End Age "Early
// Info Age") stops each line at its last epoch tech (578, 571, 564, 557) and keeps the epoch view after Missile Shield.
static hud::MiniLib hud_mini_library(const ron::sim::Game* g, int who) {
	namespace sim = ron::sim;
	hud::MiniLib m;
	if (!g || who < 0 || who >= 8) return m;
	const sim::Leader& L = g->leaders[size_t(who)];
	if (!(L.flags & sim::leaderflag::kValid)) return m;
	m.valid = true;
	static const int kBase[4] = {572, 565, 558, 551};    // first epoch tech per line
	static const int kFinal[4] = {579, 580, 581, 582};   // MISSILE_SHIELD, GLOBAL_GOVERNMENT, VIRTUAL_REALITY, NANOTECH
	for (int c = 0; c < 4; c++) m.ticks[c] = L.epoch[size_t(c)];
	const int end_age = 543 + int(g->info.ending_technology);
	auto clamp_age = [&]() {
		const int t = 544 + L.age;
		return end_age < 544 ? 544 : std::min(t, end_age);
	};
	const int32_t lib = sim::get_first_library(*g, who);
	int age = -1;
	bool age_on = false, on[4] = {};
	int cat[4];
	if (lib < 0) {
		// No library: what the player has reached, all disabled.
		age = clamp_age();
		const bool early = (g->info.flags & 0x80000000u) != 0;
		for (int c = 0; c < 4; c++) cat[c] = kBase[c] + L.epoch[size_t(c)] > kBase[c] + 6 ? (early ? kBase[c] + 6 : kFinal[c])
		                                                                                     : kBase[c] + L.epoch[size_t(c)];
	} else {
		for (int t = 544; t < 551; t++) {
			if (sim::type_avail(*g, who, t, 1) && !sim::has_tech(*g, who, t)) {
				age = t, age_on = true;
				break;
			}
		}
		if (age < 0) age = clamp_age();
		if (!sim::has_preq(*g, who, 579) || (g->info.flags & 0x80000000u)) {
			for (int c = 0; c < 4; c++) cat[c] = -1;
			for (int t = 551; t < 579; t++) {
				if (!sim::type_avail(*g, who, t, 1) || sim::has_tech(*g, who, t)) continue;
				const int k = g->type(t).cat;  // TechTypeData +0x14: 0 military, 1 civic, 2 commerce, 3 science
				if (k >= 0 && k < 4) cat[k] = t;
			}
			for (int c = 0; c < 4; c++) {
				on[c] = cat[c] >= 0;
				if (!on[c]) cat[c] = kBase[c] - 1 + L.epoch[size_t(c)];
			}
		} else {
			for (int c = 0; c < 4; c++) cat[c] = kFinal[c], on[c] = !sim::has_tech(*g, who, kFinal[c]);
		}
		// Progress: items of the first library's queue.
		if (const sim::Build* b = g->build(who, lib)) {
			for (int i = 0; i < b->queued && i < b->build_queue.queue_size; i++) {
				const sim::QueueItem& q = b->build_queue.queue[size_t(i)];
				const int32_t tt = sim::train_time(*g, lib, who, q.type);
				float p = tt > 0 ? float(q.job_counter) / float(tt) : 0.f;
				if (p == 0) p = 0.001f;
				if (q.type == age) m.progress[4] = p;
				for (int c = 0; c < 4; c++) {
					if (q.type == cat[c]) m.progress[c] = p;
				}
			}
		}
	}
	for (int c = 0; c < 4; c++) m.type[c] = cat[c], m.enabled[c] = on[c] && m.progress[c] == 0;
	m.type[4] = age, m.enabled[4] = age_on && m.progress[4] == 0;
	for (int i = 0; i < 5; i++) {
		if (m.type[i] >= 0 && m.type[i] < sim::kNumTypes && g->type(m.type[i]).loaded) cmdcard::type_icon(g->type(m.type[i]), m.icon[i]);
		else m.type[i] = -1;
	}
	return m;
}

// IFaceLibrary::update_visibility @008081e0 for the console player `who` with the Library `sel` selected. Progress comes
// from the player's first library (else the selection), as in the original.
void MapRenderer::testGrantTech(int32_t t) {
	if (_game) ron::sim::gain_tech(*_game, localPlayer(), t, -1, -1, false, false);
}

void MapRenderer::testSetEndTech(int32_t n) {
	if (_game) _game->info.ending_technology = decltype(_game->info.ending_technology)(n);
}

int32_t MapRenderer::testSpawnBuild(int32_t who, int32_t type, int32_t x, int32_t y) {
	// Test only (outside the command stream): Objects::init_build, then a finished Build::activate, as the AI places.
	if (!_game) return -1;
	const int32_t o = ron::sim::init_build_site(*_game, who, type, x, y, false, -1);
	if (o >= 0) ron::sim::build_activate_full(*_game, *_game->build(who, o), false, true, false);
	return o;
}

int32_t MapRenderer::testSpawnUnit(int32_t who, int32_t type, int32_t x, int32_t y) {
	return _game ? ron::sim::init_unit(*_game, who, type, x, y) : -1;  // test only (outside the command stream)
}

void MapRenderer::testSetStock(int32_t n) {
	if (_game) _game->leaders[size_t(localPlayer())].bucket.fill(n);
}

static hud::Library hud_library(const ron::sim::Game* g, int who, int32_t sel) {
	namespace sim = ron::sim;
	hud::Library L;
	if (!g || who < 0 || who >= 8) return L;
	L.shown = true;
	L.partial_span = g->info.starting_technology != 0 || g->info.ending_technology != 7;
	const int start = std::min<int>(g->info.starting_technology, 7), end = int(g->info.ending_technology);
	const bool full = end - start >= 7;  // the panel art shows every item: unavailable ones are not drawn
	int32_t lib = sim::get_first_library(*g, who);
	if (lib < 0) lib = sel;
	const sim::Build* b = g->build(who, lib);
	// The queue progress of type t, < 0 when not queued (get_queue / get_job_counter / train_time).
	auto queued = [&](int t) -> float {
		if (!b) return -1;
		for (int i = 0; i < b->queued && i < b->build_queue.queue_size; i++) {
			const sim::QueueItem& q = b->build_queue.queue[size_t(i)];
			if (q.type != t) continue;
			const int32_t tt = sim::train_time(*g, lib, who, t);
			return tt > 0 ? float(q.job_counter) / float(tt) : 0.f;
		}
		return -1;
	};
	// update_visibility @008081e0: the final techs view replaces the grid (types BASE_FINALTYPES 579 + i; researched =
	// disabled at 1, queued at the library = disabled with job_counter / train_time, else enabled).
	if (sim::has_preq(*g, who, 579) && g->info.game_rules != 11 && !(g->info.flags & 0x80000000u)) {
		L.finals = true;
		for (int i = 0; i < 4; i++) {
			hud::LibCell& c = L.fin[i];
			c.type = 579 + i;
			if (sim::has_tech(*g, who, c.type)) {
				c.progress = 1;
				continue;
			}
			const float q = queued(c.type);
			if (q >= 0) c.progress = q;  // at 0 it draws like a disabled button
			else c.enabled = true;
		}
		return L;
	}
	static const uint32_t kOrange = 0xFFFFA000;
	static const uint32_t kTechColor[4] = {0xFFFF6464, 0xFF00FFFF, 0xFF00FF00, 0xFFFFFF00};  // get_tech_color
	auto icon = [&](hud::LibCell& c, int t) {
		c.type = t;
		cmdcard::type_icon(g->type(t), c.icon);
	};
	for (int i = 0; i < 7; i++) {
		const int t = 544 + i;
		if (t < 544 + start || t >= 544 + end || !g->type(t).loaded) continue;
		hud::LibCell& c = L.age[i];
		icon(c, t);
		c.tint = kOrange;
		if (sim::has_tech(*g, who, t)) {
			c.draw = true, c.progress = 1;
			continue;
		}
		const float q = queued(t);
		if (q >= 0) {
			c.draw = true, c.progress = q;
			L.cat[0].type = t;
			continue;
		}
		c.enabled = sim::type_avail(*g, who, t, 1) != 0;
		c.draw = !full || c.enabled;
		if (c.enabled) L.cat[0].type = t, L.cat[0].enabled = true;
	}
	for (int t = 551; t < 579; t++) {
		const sim::Type& T = g->type(t);
		if (!T.loaded || T.where != 435 || T.cat < 0 || T.cat > 3 || T.age < 0 || T.age > 6) continue;
		hud::LibCell& c = L.tech[T.cat][T.age];
		hud::LibCell& k = L.cat[1 + T.cat];
		icon(c, t);
		if (sim::has_tech(*g, who, t)) {
			c.draw = true, c.progress = 1, c.tint = kTechColor[T.cat];
			continue;
		}
		const float q = queued(t);
		if (q >= 0) {
			c.draw = true, c.progress = q, c.tint = q > 0 ? kTechColor[T.cat] : 0xFFFFFFFF;
			k.type = t, k.enabled = false;
			continue;
		}
		bool preqs = true;
		for (int i = 0; i < sim::num_preq(t); i++) {
			const int32_t p = sim::get_preq(*g, t, i, -1);
			if (p >= 0 && !sim::has_tech(*g, who, p)) preqs = false;
		}
		c.enabled = preqs;
		c.draw = !full || preqs;
		if (preqs) k.type = t, k.enabled = true;
	}
	return L;
}

static hud::Resources hud_resources(const ron::sim::Game* g, int who) {
	hud::Resources r;
	if (!g) return r;
	const ron::sim::LeaderView v = ron::sim::leader_view(*g, who);
	r.live = v.valid;
	for (size_t k = 0; k < 6; k++) {
		r.stock[k] = v.stockpile[k];  // indexed by good TypeIndex (food 0 ... oil 5)
		r.rate[k] = (v.income[k] + 8) / 16;  // draw_resource: (income + 8) / 16 (ui-spec, resource panel)
		r.buy[k] = v.buy[k], r.sell[k] = v.sell[k];
		r.workers[k] = v.workers[k], r.worker_limit[k] = v.worker_limit[k];
		if (v.over_cap[k]) r.over_cap |= 1u << k;
	}
	r.can_trade = v.can_trade;
	// draw_cap: the smallest commerce cap of the goods (resource_cap / 16; economy-spec 2.3).
	int cap = 999;
	for (size_t k = 0; k < 6; k++) {
		if (v.cap[k] > 0) cap = std::min(cap, v.cap[k] / 16);
	}
	r.commerce_cap = cap;
	r.pop = v.control;
	r.pop_cap = v.pop_cap;
	r.cities = v.cities;
	r.city_limit = v.city_limit;
	r.age = v.age;
	return r;
}
bool MapRenderer::init(const std::string& dir, const std::string& scenarioPath, bool simulate, uint32_t seed, std::string* error) {
	_simEnabled = simulate;
	_fogOn = true;
	_uiScale = 1;
	_targeting = -1, _buildPage = -1, _placeType = -1, _lastGroupKey = -1;
	_advancedMenu = prefs::get_int("AdvancedMenu", 0) != 0;
	_hud.set_res_flags(prefs::get_int("ResourcePanel", 2));
	_hud.set_opened(prefs::get_int("HudOpened", 1) != 0);
	_relationColors = prefs::get_int("RelationColors", 0) != 0;
	_statShown = prefs::get_int("StatShown", 0) != 0;
	_statMode = std::clamp(prefs::get_int("StatMode", 0), 0, 8);
	_hud.set_mini_lib_open(prefs::get_int("MiniLibraryOpen", 1) != 0);
	_gmHover = _gmPress = -1, _overMs = -1;
	_simSeed = seed;
	_scenarioArg = scenarioPath;
	_zoom = 5;
	_bloom = true;
	_landState = land_state();
	_waterState = water_state();
	_treeState = tree_state();
	std::string err;
	if (!_states.init(err) || !_overlayStates.init(err) || !_post.init(err)) {
		if (error) *error = err;
		return false;
	}
	try {
		_files = std::make_unique<ron::GameFiles>(dir);
		const ron::GameFiles& files = *_files;
		const auto anim_names = ron::load_anim_names(files);
		_builds = ron::load_build_catalog(files, anim_names);
		_constructSprites = ron::load_construction_sprites(files);
		_scaffolds = ron::load_scaffolds(files, anim_names);
		_lighting = ron::load_scene_lighting(files);
		_units.init(&_states, _files.get());
		const float* ua = _lighting.unit_ambient;
		const float* ud = _lighting.unit_diffuse;
		_units.set_unit_material(simd_make_float4(ua[0], ua[1], ua[2], 1), simd_make_float4(ud[0], ud[1], ud[2], 1));
		_ammo = ron::load_ammo_catalog(files, anim_names);
		std::string path = scenarioPath;
		if (!files.resolve(path).empty()) path = files.resolve(path);  // allow paths relative to the game dir
		const ron::Scenario sc = ron::mapgen::load_scenario(files, path);
		const ron::Tileset ts = ron::load_tileset(files, sc.terrain.tileset);
		const std::vector<ron::TransitionMask> masks = ron::load_transition_masks(files);
		_mesh = ron::build_terrain_mesh(sc.terrain, ts, &masks, sc.world_seed);
		_terrain = sc.terrain;
		for (int c = 0; c < 3; c++) _terrainLight[c] = ts.diffuse[c];  // the Sun during the terrain pass: tileset DIFFUSE
		_title = sc.name + "  (" + std::to_string(sc.terrain.xs) + "x" + std::to_string(sc.terrain.ys) + ", " + ts.name + ")";
		std::printf("%s: %zu land vertices, %zu textures, %zu water triangles\n", _title.c_str(), _mesh.land.size(),
		            _mesh.buckets.size(), _mesh.water_indices.size() / 3);
		buildTrees_tileset_files(sc.terrain, ts, files);
		std::map<std::string, rg::TexRef> tex_cache;
		auto tex = [&](const std::string& rel) {
			auto it = tex_cache.find(rel);
			if (it != tex_cache.end()) return it->second;
			return tex_cache[rel] = makeTexture(ron::parse_tga(ron::read_file(files.resolve(rel))));
		};
		size_t patches = 0;
		for (const ron::TransitionBucket& b : _mesh.transitions) {
			_transitions.push_back({rg::make_buffer(b.vertices.data(), b.vertices.size() * sizeof(ron::ColorVertex2)),
			                        rg::make_buffer(b.indices.data(), b.indices.size() * 4),
			                        b.indices.size(), tex(b.texture), tex(b.mask), b.ocean});
			patches += b.vertices.size() / 25;
		}
		if (!ts.coral.empty()) _coral = tex(ts.coral);
		const ron::Dressing dressing = ron::build_dressing(files, ron::load_graphics_txt(files), sc.terrain, ts);
		auto buffer = [&](const void* data, size_t bytes) { return rg::make_buffer(data, bytes); };
		if (!ts.mountain_base.empty() && !ts.mountain_alpha.empty()) {
			for (const ron::MountainRangeMesh& m : dressing.mountains) {
				if (m.indices.empty() || files.resolve(m.ring_alpha).empty() || files.resolve(m.main_alpha).empty()) continue;
				_mountainDraws.push_back({buffer(m.vertices.data(), m.vertices.size() * sizeof(ron::ColorVertex2)),
				                          buffer(m.indices.data(), m.indices.size() * 4), m.indices.size(),
				                          tex(ts.mountain_alpha), tex(m.ring_alpha), tex(ts.mountain_base), tex(m.main_alpha)});
			}
		}
		if (!dressing.snowcap_indices.empty()) {
			_snowcapDraw = {buffer(dressing.snowcaps.data(), dressing.snowcaps.size() * sizeof(ron::ColorVertex2)),
			                buffer(dressing.snowcap_indices.data(), dressing.snowcap_indices.size() * 4), dressing.snowcap_indices.size(),
			                tex(ts.snowcap), tex(ts.snowcap), nullptr, nullptr};
		}
		size_t ndoobers = 0;
		for (const ron::DooberBatch& d : dressing.doobers) {
			_dooberDraws.push_back({buffer(d.vertices.data(), d.vertices.size() * sizeof(ron::ColorVertex)),
			                        buffer(d.indices.data(), d.indices.size() * 4), d.indices.size(), tex(d.texture), nullptr, nullptr, nullptr});
			ndoobers += d.vertices.size() / 4;
		}
		const ron::RiverMesh rivers = ron::build_rivers(sc.terrain);
		const std::string river_tex[3] = {ts.river_normal, ts.river_delta, ts.river_halfdelta};
		for (int i = 0; i < 3; i++) {
			if (rivers.trough_indices[i].empty() || river_tex[i].empty()) continue;
			_troughDraws.push_back({buffer(rivers.trough[i].data(), rivers.trough[i].size() * sizeof(ron::ColorVertex)),
			                        buffer(rivers.trough_indices[i].data(), rivers.trough_indices[i].size() * 4),
			                        rivers.trough_indices[i].size(), tex(river_tex[i]), nullptr, nullptr, nullptr});
		}
		const std::string newwater = "terrain art/newwater/water0000.tga";
		if (!rivers.water_indices.empty() && !ts.river_water.empty() && !files.resolve(newwater).empty()) {
			_riverWaterDraw = {buffer(rivers.water.data(), rivers.water.size() * sizeof(ron::ColorVertex2)),
			                   buffer(rivers.water_indices.data(), rivers.water_indices.size() * 4), rivers.water_indices.size(),
			                   tex(newwater), tex(ts.river_water), nullptr, nullptr};
		}
		std::printf("rivers: %zu river(s), %zu sections\n", sc.terrain.rivers.size(), rivers.water.size() / 4);
		std::printf("dressing: %zu mountain ranges, %zu snowcap vertices, %zu doobers\n", _mountainDraws.size(), dressing.snowcaps.size(), ndoobers);
		if (!_mesh.floor_indices.empty() && !_mesh.floor_texture.empty()) {
			_floorVB = rg::make_buffer(_mesh.floor.data(), _mesh.floor.size() * sizeof(ron::ColorVertex2));
			_floorIB = rg::make_buffer(_mesh.floor_indices.data(), _mesh.floor_indices.size() * 4);
			_floorTex = tex(_mesh.floor_texture);
		}
		std::printf("transitions: %zu patches in %zu batches\n", patches, _transitions.size());

		// The scenario's objects (docs/scenario-objects-spec.md): buildings, cities and units with their graphics.
		const std::string rel = path.rfind(files.root() + "/", 0) == 0 ? path.substr(files.root().size() + 1) : path;
		const ron::Battlefield bf = ron::resolve_battlefield(files, sc, rel, ron::load_rules(files),
		                                                     _builds, _units.units());
		if (_simEnabled) {
			try {
				ron::sim::LoadOptions lo;
				lo.lang_suffix = ron::language_suffix(ron::current_language());  // display names only
				_simRules = std::make_unique<ron::sim::Rules>(ron::sim::load_rules(files, lo));
				if (g_ctw) ron::sim::ctw_battle_rules(*_simRules, *g_ctw);  // the battle's barbarians
				ron::sim::start_game(*_simRules, ron::sim::GameSetup());
				_art = ron::sim::load_anim_source(files, *_simRules);
				_game = std::make_unique<ron::sim::Game>();
				_game->anims = _art.get();
				if (g_ctw) ron::sim::ctw_begin_battle(*_game, *g_ctw);
				if (g_difficulty >= 0) _game->info.difficulty = uint8_t(g_difficulty);
				std::vector<int32_t> seats;
				if (g_lan || !g_setup.players.empty()) {
					ron::Scenario msc = sc;
					seats = apply_setup(msc, g_lan ? g_lan->setup() : g_setup, g_lan ? g_lan->peers() : 1);
					if (g_ctw) ron::net::ctw_apply_battle_header(msc, *g_ctw);
					for (int32_t seat : seats)
						if (seat < 0) throw std::runtime_error("a player has no seat on this map");
					ron::net::apply_game_options(*_game, g_lan ? g_lan->setup() : g_setup, g_lan != nullptr);
					_game->load(files, msc, *_simRules, _simSeed);
					_game->local_play = seats[0];
				}
				if (g_lan) {
					g_lan->set_seats(seats);
					_game->local_play = g_lan->seat();
					_cm.repeat_groups = false;
					const int32_t mine = g_lan->seat();
					MapRenderer* me = this;
					_cm.sink = [me, mine](int32_t play, std::vector<ron::sim::Command>&& cmds) {
						if (play != mine) return;  // only our own leader's units
						for (auto& c : cmds) me->_netLocal.push_back(std::move(c));
					};
					g_lan->begin(_game->frame);
					_netSent = _game->frame - 1;
					std::printf("lan: peer %d of %d plays seat %d\n", g_lan->index(), g_lan->peers(), mine);
				} else if (seats.empty()) {
					_game->load(files, sc, *_simRules, _simSeed);
				}
				// Scenario, general powers and AI production scripts (sim/script_host.hpp).
				const ron::sim::ScriptLoadReport srep = ron::sim::script_host_load(*_game, files, path, sc);
				for (const std::string& e : srep.errors) std::fprintf(stderr, "script: %s\n", e.c_str());
				if (g_ctw) {
					ron::sim::ctw_build_battle(*_game, *g_ctw);  // the campaign's layer: cards, scripts, reinforcements
					// Game::run: ConquestStartWin::exec(0) before the first frame, then the hero's pointer.
					_ctwWin.loc = [this](uint32_t off, const std::string& fb) {
						const std::string t = locStrings().translated_at_offset(off);
						return t.empty() ? fb : t;
					};
					_ctwWin.tr = [this](const std::string& e) { return e.empty() ? e : locStrings().lookup_any(e); };
					_ctwWin.open(*g_ctw, false);
					_ctwPointerPending = true;
				}
				_curView = ron::sim::make_view(*_game);
				_damageFlashes.clear();
				_prevView = _curView;
				indexPrevView();
			} catch (const std::exception& e) {
				std::fprintf(stderr, "simulation unavailable (%s); drawing the scenario's units where they stand\n", e.what());
				_game.reset();
			}
		}
		size_t nb = 0, nu = 0, nsim = 0;
		std::vector<ron::FarmSite> farm_sites;
		std::vector<ron::CitySite> city_sites;
		for (const ron::PlacedObject& o : bf.objects) {
			if (o.kind == ron::PlacedObject::Building && o.city) {
				const int level = o.graphic.rfind("METROPOLIS", 0) == 0 ? 3 : o.graphic.rfind("CITY", 0) == 0 ? 2 : 1;
				city_sites.push_back({o.x, o.y, o.who, level});
			}
			if (o.kind == ron::PlacedObject::Farm) farm_sites.push_back({o.x, o.y, o.who, o.slot});
			else if (o.kind == ron::PlacedObject::Good) placeGood_x_y_files(o.graphic, o.x, o.y, files);
			else if (o.kind == ron::PlacedObject::Building) {
				if (placeBuilding_x_y_team(o.graphic, o.x, o.y, o.color)) {
					nb++;
					for (PlacedBuilding& p : _placed) {
						if (p.x == o.x && p.y == o.y && p.who < 0) p.who = o.who, p.o = o.slot;
					}
				}
			}
			else if (_game && o.slot >= 0 && _units.find(o.graphic) >= 0) {
				_scenarioGraphic[{o.who, o.slot}] = _units.find(o.graphic);  // drawn where the simulation puts it
				nsim++;
			} else nu += placeUnit_x_y_angle_team(o.graphic, o.x, o.y, o.angle_deg, o.color) ? 1 : 0;
		}
		if (_game) std::printf("simulation: %zu scenario units bound, %zu simulated units alive\n", nsim, _curView.units.size());
		// Farms (docs/farms-spec.md): wheat boxes on a "wheatfarm" underlay, or an animal pen with five animals.
		_farmParams = ron::load_farm_params(files);
		_farms = ron::place_farms(sc.terrain, farm_sites, city_sites);
		_farmSeed = 1;
		const std::string farm_tex = !ts.farm_wheat.empty() ? ts.farm_wheat : (_builds.find("FARM") ? _builds.find("FARM")->texture : "");
		if (!farm_tex.empty() && !files.resolve(farm_tex).empty()) _farmTex = tex(farm_tex);
		size_t pens = 0;
		for (int k = 0; k < 2; k++) {
			const std::string& under = k == 0 ? ts.wheat_underlay : ts.animal_underlay;
			if (!under.empty() && !files.resolve(under).empty()) _farmUnderTex[k] = tex(under);
		}
		rebuildFarmUnderlays();
		for (const ron::Farm& f : _farms) {
			if (f.type != ron::FarmType::Animal) continue;
			pens++;
			if (_game) continue;  // the simulation creates the pen animals itself (Farms::add_animals)
			for (const ron::FarmAnimal& a : ron::farm_animals(f)) {
				const std::string name = a.type + "-TYPE" + std::to_string(a.variant);
				if (_units.find(name) >= 0) placeUnit_x_y_angle_team(name, a.x, a.y, a.angle_deg, 8);
			}
		}
		std::printf("objects: %zu buildings, %zu units, %zu goods, %zu farms (%zu animal pens), %zu without a graphic\n", nb, nu,
		            _placedGoods.size(), _farms.size(), pens, bf.unresolved.size());
		for (size_t i = 0; i < 8; i++) {
			if (sc.camera_x[i] >= 0 && sc.camera_y[i] >= 0) {
				_startCamera = simd_make_float3(float(sc.camera_x[i]), float(sc.camera_y[i]), 0);
				_hasStartCamera = true;
				break;
			}
		}
		if (!ts.fog.empty() && !files.resolve(ts.fog).empty()) {
			{
				// The ramp is sampled exactly by u (no mipmaps). Tilesets name fow_fade.tga or the stronger-falloff
				// fow_fade_dark.tga, whose "seen before" level (u 2/3) is almost clear (alpha 9).
				const ron::Image ramp = ron::parse_tga(ron::read_file(files.resolve(ts.fog)));
				_fogTex = rg::make_rgba(ramp.width, ramp.height, ramp.rgba.data());
			}
			ron::build_fog_overlay(sc.terrain, _fog);
			_fogLevels.assign(size_t(_fog.fxs) * size_t(_fog.fys), 3);
			_fogIB = buffer(_fog.indices.data(), _fog.indices.size() * 4);
			_fogVB = buffer(_fog.vertices.data(), _fog.vertices.size() * sizeof(ron::ColorVertex));
		}
		for (const ron::TerrainBucket& b : _mesh.buckets) {
			_bucketIB.push_back(rg::make_buffer(b.indices.data(), b.indices.size() * 4));
			_bucketTex.push_back(makeTexture(ron::parse_tga(ron::read_file(files.resolve(b.texture)))));
		}
	} catch (const std::exception& e) {
		if (error) *error = e.what();
		return false;
	}
	_landVB = rg::make_buffer(_mesh.land.data(), _mesh.land.size() * sizeof(ron::ColorVertex));
	if (!_mesh.water_indices.empty()) {
		_waterVB = rg::make_buffer(_mesh.water.data(), _mesh.water.size() * sizeof(ron::ColorVertex));
		_waterIB = rg::make_buffer(_mesh.water_indices.data(), _mesh.water_indices.size() * 4);
	}
	ron::Image white;
	white.width = white.height = 1;
	white.rgba = {255, 255, 255, 255};
	_white = makeTexture(white);
	_lookAt = _hasStartCamera ? _startCamera : simd_make_float3(_mesh.width / 2, _mesh.height / 2, 0);
	// The interface: layout, UI draw layer, HUD, cursors, the minimap background (docs/ui-port.md).
	try {
		_layout = std::make_unique<ron::IfaceLayout>(_files->read_text("Data/interface.xml"));
		std::string uerr;
		_hudOn = _ui.init(_files.get(), _layout.get(), uerr) && _hud.init(*_files, *_layout, uerr);
		if (!_hudOn) std::fprintf(stderr, "interface unavailable: %s\n", uerr.c_str());
		_sviewOn = _hudOn && _sview.init(*_files, *_layout, uerr);
		_uiReady = _hudOn;
	} catch (const std::exception& e) {
		std::fprintf(stderr, "interface unavailable: %s\n", e.what());
		_hudOn = false;
	}
	renderMinimapBackground();
	syncSimBuildings();
	_headless = true;
	_hiliteOverride = -1;
	_keys.fill(0);
	if (_game) {
		if (ron::sim::ScriptInput* in = ron::sim::script_input(*_game)) {
			// BasePop::exec: popup_dialog / popup_choice block inside the script run until a button is chosen.
			in->popup = [this](const ron::sim::ScriptEvent& e) -> int32_t { return runPopup(e); };
		}
	}
	return true;
}

// Batches every tree into one vertex buffer (CPU-transformed rest poses) with an index list per texture slot.
void MapRenderer::buildTrees_tileset_files(const ron::Terrain& terrain, const ron::Tileset& ts, const ron::GameFiles& files) {
	const ron::TreeSet set = ron::load_tree_set(files, ron::load_graphics_txt(files), ts);
	struct Model {
		std::vector<ron::PosedVertex> verts;
		std::vector<int> slot;  // per vertex
		std::vector<uint16_t> indices;
	};
	std::vector<Model> models;
	for (const std::string& path : set.models) {
		Model m;
		const ron::BH3Model bh3 = ron::parse_bh3(ron::read_file(files.resolve(path)));
		ron::pose_model(bh3, nullptr, 0, m.verts);
		m.slot.assign(m.verts.size(), -1);
		std::vector<const ron::BH3Node*> stack{&bh3.root};
		while (!stack.empty()) {
			const ron::BH3Node* n = stack.back();
			stack.pop_back();
			const int slot = ron::tree_slot_for_node(n->name);
			for (uint32_t v = n->first_vertex; v < n->first_vertex + n->vertex_count && v < m.slot.size(); v++) m.slot[v] = slot;
			for (const ron::BH3Node& c : n->children) stack.push_back(&c);
		}
		m.indices = bh3.meshes[0].indices;
		models.push_back(std::move(m));
	}
	const std::vector<ron::TreeInstance> trees = ron::place_trees(terrain, models.size());
	// Baked light for flat ground (as the terrain pass), at the tree's base.
	const float ndl = std::max(0.0f, -ron::kTerrainLightDir[2]);
	auto light = [&](int c) { return uint8_t(std::lround(std::clamp(ts.ambient[c] + ts.diffuse[c] * ndl, 0.0f, 1.0f) * 255)); };
	std::vector<ron::ColorVertex> verts;
	std::vector<uint32_t> idx[ron::kTreeSlots];
	const float s = set.scale;
	for (const ron::TreeInstance& t : trees) {
		const Model& m = models[size_t(t.model)];
		_treeXY.push_back(simd_make_float2(t.x, t.y));
		const uint32_t base = uint32_t(verts.size());
		_treeFirstVert.push_back(base);
		_treeFogCell.push_back(std::clamp(int(t.y / 384), 0, terrain.ys * 2 - 1) * terrain.xs * 2 +
		                       std::clamp(int(t.x / 384), 0, terrain.xs * 2 - 1));
		for (const ron::PosedVertex& p : m.verts) {
			verts.push_back({t.x + s * p.px, t.y - s * p.py, t.z + s * p.pz, p.nx, -p.ny, p.nz, p.u, p.v, light(0), light(1), light(2), 255});
		}
		for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
			const int slot = m.slot[m.indices[i]];
			if (slot < 0) continue;
			for (int k = 0; k < 3; k++) idx[slot].push_back(base + m.indices[i + size_t(k)]);
			_treeTriTree[slot].push_back(uint32_t(_treeFirstVert.size() - 1));
		}
	}
	_treeFirstVert.push_back(uint32_t(verts.size()));
	_treeVerts = verts;
	_treeLevel.assign(trees.size(), 3);
	std::printf("trees: %zu on %zu models\n", trees.size(), models.size());
	if (verts.empty()) return;
	_treeVB = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
	for (int i = 0; i < ron::kTreeSlots; i++) {
		_treeCount[i] = idx[i].size();
		if (idx[i].empty() || set.textures[i].empty()) continue;
		_treeIB[i] = rg::make_buffer(idx[i].data(), idx[i].size() * 4);
		_treeTris[i] = idx[i];
		_treeTex[i] = makeTexture(ron::parse_tga(ron::read_file(files.resolve(set.textures[i]))));
	}
}

rg::TexRef MapRenderer::makeTexture(const ron::Image& img) { return rg::make_texture(img); }

bool MapRenderer::placeBuilding_x_y_team(const std::string& name, float x, float y, int team) {
	BuildAsset* asset = buildAsset(name);
	if (!asset) {
		std::fprintf(stderr, "unknown or unloadable building graphic: %s\n", name.c_str());
		return false;
	}
	_placed.push_back({name, x, y, std::clamp(team, 0, 8), asset});
	// Painter's order: back to front by x + y (ObjectsOut::sort_all).
	std::stable_sort(_placed.begin(), _placed.end(), [](const PlacedBuilding& a, const PlacedBuilding& b) { return a.x + a.y < b.x + b.y; });
	return true;
}

bool MapRenderer::placeUnit_x_y_angle_team(const std::string& name, float x, float y, float deg, int team) {
	const int g = _units.find(name);
	if (g < 0) {
		std::fprintf(stderr, "unknown unit graphic: %s\n", name.c_str());
		return false;
	}
	_placedUnits.push_back({g, x, y, deg, std::clamp(team, 0, 8)});
	return true;
}

// Units: translate(L) * rotate_z(angle) * scale(s, -s, s), s = unit scale x guy_scale (GuyOut::draw).
// The cull mode is not flipped for this mirrored basis: D3D culls in screen space whatever the world matrix, so the
// original's CULL CCW applies as is. Flipped, open meshes lost their outer faces (ship hulls, gun shields, wheels).
void MapRenderer::drawUnitGraphic_anim_ms_x_y_angle_team_encoder(int graphic, int anim, double ms, float x, float y, float deg, int team, rg::Encoder& enc) {
	drawUnitGraphic_anim_ms_x_y_angle_team_scale_encoder(graphic, anim, ms, x, y, deg, team, 1, enc);
}

void MapRenderer::drawUnitGraphic_anim_ms_x_y_angle_team_scale_encoder(int graphic, int anim, double ms, float x, float y, float deg, int team, float extra, rg::Encoder& enc,
                                                                    float fz, float roll, float pitch) {
	const ron::UnitGraphic& g = _units.units()[size_t(graphic)];
	const float s = g.scale * kGuyScale * extra, a = deg * float(M_PI) / 180.0f;
	// Objects stand on the ground, but never below sea level: ships float at z = 0 over the sea floor; aircraft
	// fly at their own altitude.
	const float ground = std::max(0.0f, _terrain.sample_height(x, y));
	const float z = fz >= 0 ? std::max(ground, fz) : ground;
	const float c = std::cos(a), sn = std::sin(a);
	simd_float4x4 world = simd_matrix(simd_make_float4(c * s, sn * s, 0, 0), simd_make_float4(sn * s, -c * s, 0, 0),
	                                  simd_make_float4(0, 0, s, 0), simd_make_float4(x, y, z, 1));
	if (roll != 0 || pitch != 0) {
		// Model space: bank about the model's forward axis (y), pitch about its side axis (x).
		const float r = roll * float(M_PI) / 180.0f, p = pitch * float(M_PI) / 180.0f;
		const simd_float4x4 Rr = simd_matrix(simd_make_float4(std::cos(r), 0, -std::sin(r), 0), simd_make_float4(0, 1, 0, 0),
		                                     simd_make_float4(std::sin(r), 0, std::cos(r), 0), simd_make_float4(0, 0, 0, 1));
		const simd_float4x4 Rp = simd_matrix(simd_make_float4(1, 0, 0, 0), simd_make_float4(0, std::cos(p), std::sin(p), 0),
		                                     simd_make_float4(0, -std::sin(p), std::cos(p), 0), simd_make_float4(0, 0, 0, 1));
		world = simd_mul(world, simd_mul(Rr, Rp));
	}
	const uint8_t* tc = kUnitTeamColors[std::clamp(team, 0, 8)];  // TeamColor::get_unit
	_units.draw(enc, graphic, anim, ms, world, simd_make_float4(tc[0], tc[1], tc[2], 255) / 255.0f, false);
}

void MapRenderer::encodeUnits(rg::Encoder& enc) {
	encodeFlags(enc);
	for (const PlacedUnit& u : _placedUnits) drawUnitGraphic_anim_ms_x_y_angle_team_encoder(u.graphic, 0, _timeMs, u.x, u.y, u.angle_deg, u.team, enc);
	for (const SimFigure& f : _figures)
		drawUnitGraphic_anim_ms_x_y_angle_team_scale_encoder(f.graphic, f.anim, f.clip_ms, f.x, f.y, f.angle_deg, f.team, f.scale, enc,
		                                                     f.z, f.roll_deg, f.pitch_deg);
	// Projectiles at unit scale, oriented along the heading and pitched (an approximation of AmmoOut).
	for (const SimShot& sh : _shots) {
		const float s = kGuyScale, a = sh.angle_deg * float(M_PI) / 180.0f, pt = sh.pitch_deg * float(M_PI) / 180.0f;
		const simd_float4x4 T = simd_matrix(simd_make_float4(1, 0, 0, 0), simd_make_float4(0, 1, 0, 0), simd_make_float4(0, 0, 1, 0),
		                                    simd_make_float4(sh.x, sh.y, sh.z, 1));
		const simd_float4x4 R = simd_matrix(simd_make_float4(std::cos(a), std::sin(a), 0, 0), simd_make_float4(-std::sin(a), std::cos(a), 0, 0),
		                                    simd_make_float4(0, 0, 1, 0), simd_make_float4(0, 0, 0, 1));
		const simd_float4x4 P = simd_matrix(simd_make_float4(1, 0, 0, 0), simd_make_float4(0, std::cos(pt), -std::sin(pt), 0),
		                                    simd_make_float4(0, std::sin(pt), std::cos(pt), 0), simd_make_float4(0, 0, 0, 1));
		const simd_float4x4 S = simd_matrix(simd_make_float4(s, 0, 0, 0), simd_make_float4(0, -s, 0, 0), simd_make_float4(0, 0, s, 0),
		                                    simd_make_float4(0, 0, 0, 1));
		_units.draw_ammo(enc, sh.ammo, _timeMs, simd_mul(T, simd_mul(R, simd_mul(P, S))), false);

	}
}

// Include targets of selected troops and defenses only while in sight. Remembering
// an enemy building under fog does not grant live information about its health.
std::set<std::pair<int32_t, int32_t>> MapRenderer::healthBarObjects() {
	std::set<std::pair<int32_t, int32_t>> bars(_selected.begin(), _selected.end());
	const int me = localPlayer();
	if (!_game || me < 0 || me >= 8) return bars;
	auto add_target = [&](int who, int o) {
		const auto* target = _game->object(who, o);
		if (!target || !target->alive() || !ron::sim::is_enemy(*_game, me, who)) return;
		if (target->is_unit && !static_cast<const ron::sim::Unit&>(*target).on_map()) return;
		if (ron::sim::object_is_now_seen(*_game, *target, me)) bars.emplace(who, o);
	};
	for (const auto& u : _curView.units) {
		if (u.who == me && u.target_o >= 0 && u.alive && u.on_map && bars.count({me, u.o}))
			add_target(u.target_who, u.target_o);
	}
	for (const auto& [who, o] : _selectedBuilds) {
		if (who != me) continue;
		const auto* b = buildView_o(who, o);
		if (b && b->alive && b->active && b->attacking) add_target(b->target_who, b->target_o);
	}
	return bars;
}

// Compare consecutive simulation frames, including intermediate steps at fast speed.
// A hit or an attrition tick can hurt an unselected unit. Territory alone is not damage.
void MapRenderer::trackUnitDamage() {
	const int me = localPlayer(), frame = _game->frame;
	for (auto it = _damageFlashes.begin(); it != _damageFlashes.end();) {
		if (frame >= it->second.until) it = _damageFlashes.erase(it);
		else ++it;
	}
	for (const auto& u : _curView.units) {
		if (u.who != me || !u.alive || !u.on_map) continue;
		const auto key = sim_key(me, u.o);
		const auto it = _prevIndex.find(key);
		if (it == _prevIndex.end()) continue;
		const auto& prev = _prevView.units[it->second];
		if (prev.uid == u.uid && prev.alive && prev.on_map && prev.max_hit_points == u.max_hit_points &&
		    prev.hit_points > u.hit_points)
			_damageFlashes[key] = {u.uid, frame + 15};
	}
}

// Camera-facing health bars after tone mapping (ObjectsOut::draw_overlays).
std::vector<ron::ColorVertex> MapRenderer::healthBarVertices(float upp) {
	const auto bars = healthBarObjects();
	std::vector<ron::ColorVertex> verts;
	auto add_bar = [&](simd_float3 c, int hp, int max_hp, bool hurt) {
		const float frac = std::clamp(float(hp) / float(max_hp), 0.0f, 1.0f);
		const float w = 28 * upp, h = 4 * upp;
		auto vertex = [&](float x, float y, uint8_t r, uint8_t g, uint8_t b) {
			const simd_float3 p = c + kRight * x + kUp * y;
			return ron::ColorVertex{p.x, p.y, p.z, 0, 0, 1, 0, 0, r, g, b, 255};
		};
		if (hurt) {
			// A red downward marker just above the bar, independent of camera zoom.
			verts.push_back(vertex(-6 * upp, 14 * upp, 255, 40, 32));
			verts.push_back(vertex(6 * upp, 14 * upp, 255, 40, 32));
			verts.push_back(vertex(0, 6 * upp, 255, 40, 32));
		}
		auto quad = [&](float x0, float x1, uint8_t r, uint8_t g, uint8_t b) {
			auto v = [&](float x, float y) { return vertex(x, y, r, g, b); };
			const ron::ColorVertex q[6] = {v(x0, h), v(x1, h), v(x0, 0), v(x0, 0), v(x1, h), v(x1, 0)};
			verts.insert(verts.end(), q, q + 6);
		};
		quad(-w / 2, -w / 2 + w * frac, 40, 220, 40);
		if (frac < 1) quad(-w / 2 + w * frac, w / 2, 120, 0, 0);
	};
	for (const SimUnitDrawn& u : _drawnUnits) {
		if (u.max_hp <= 0) continue;
		const auto flash = _damageFlashes.find(sim_key(u.who, u.o));
		const bool hurt = flash != _damageFlashes.end() && u.who == localPlayer() && u.uid == flash->second.uid;
		if (!hurt && !bars.count({u.who, u.o})) continue;
		const auto feet = simd_make_float3(u.x, u.y, std::max(0.0f, _terrain.sample_height(u.x, u.y)));
		add_bar(feet + kUp * (34.0f * upp), u.hp, u.max_hp, hurt);
	}
	for (const auto& b : _placed) {
		if (!bars.count({b.who, b.o})) continue;
		const auto* v = buildView_o(b.who, b.o);
		if (!v || !v->alive || v->max_hit_points <= 0) continue;
		// Match the building sprite origin. Farms only have an underlay.
		const auto* g = b.asset ? b.asset->graphic : nullptr;
		const float h = g && g->halfoffset ? 96.0f : 0.0f;
		const auto base = simd_make_float3(b.x - h, b.y - h, _terrain.sample_height(b.x, b.y));
		const float top = g ? 3.0f * float(g->spriteyoff) : 0.0f;
		add_bar(base + kUp * std::max(34.0f * upp, top + 6.0f * upp), v->hit_points, v->max_hit_points, false);
	}
	return verts;
}

void MapRenderer::encodeHealthBars(rg::Encoder& enc) {
	if (_selected.empty() && _selectedBuilds.empty() && _damageFlashes.empty()) return;
	const auto verts = healthBarVertices(units_per_pixel(_zoom, float(_targets.width())));
	static const ron::RenderState& bar_rs = *ron::find_render_state("Circle Blend");
	if (verts.empty()) return;
	rg::DrawUniforms du = rg::draw_uniforms(bar_rs, matrix_identity_float4x4);
	enc.bind(bar_rs, rg::VertexKind::Colored);
	enc.no_cull();
	rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
	enc.vertex_buffer(vb, 0);
	enc.draw_uniforms(du);
	(void)0;
	enc.texture(0, _white);
	enc.draw(rg::kTriangles, int(0), int(verts.size()));
}

// ---------------------------------------------------------------- simulation

bool MapRenderer::simulating() {
	return _game != nullptr;
}

void MapRenderer::indexPrevView() {
	_prevIndex.clear();
	for (size_t i = 0; i < _prevView.units.size(); i++) _prevIndex[sim_key(_prevView.units[i].who, _prevView.units[i].o)] = i;
}

// One simulation frame per iteration: execute the commands issued since the last step, then Game::do_frame
// (docs/frame-spec.md section 2). The renderer only reads the views.
// TerrainOut::terraform_for_building changed the sim's height grid: copy it, then move the land and transition
// vertices (heights and normals; the land colours keep their load-time shading) and upload them again.
void MapRenderer::refreshTerrainHeights() {
	_heightsSeen = _game->heights_changes;
	if (_game->heights.h.size() != _terrain.heights.size()) return;
	_terrain.heights = _game->heights.h;
	const int vx = _terrain.vxs(), vy = _terrain.vys();
	auto patch = [&](ron::ColorVertex& v) {
		const int tx = int(std::lround(v.px / 192.0f)), ty = int(std::lround(v.py / 192.0f));
		if (tx < 0 || ty < 0 || tx >= vx || ty >= vy) return;
		v.pz = _terrain.height(tx, ty);
		float n[3];
		ron::terrain_normal(_terrain, tx, ty, n);
		v.nx = n[0], v.ny = n[1], v.nz = n[2];
	};
	for (ron::ColorVertex& v : _mesh.land) patch(v);
	_landVB = rg::make_buffer(_mesh.land.data(), _mesh.land.size() * sizeof(ron::ColorVertex));
	for (size_t i = 0; i < _mesh.transitions.size() && i < _transitions.size(); i++) {
		auto& vs = _mesh.transitions[i].vertices;
		for (ron::ColorVertex2& v : vs) patch(v.base);
		_transitions[i].vb = rg::make_buffer(vs.data(), vs.size() * sizeof(ron::ColorVertex2));
	}
}

void MapRenderer::stepSimulation(int frames) {
	if (!_game || _editor) return;  // the scenario editor: the world stays frozen
	for (int i = 0; i < frames; i++) {
		if (_headless) {
			_timeMs += kSimFrameMs;  // the virtual clock: graphic ticks advance with the frames
			cameraStep(kSimFrameMs);
		}
		// Game::do_frame @591ef0: the seat whose turn it is (frame & 7) sends its speed counters.
		if (_playback && _game->frame >= _playback->frame) {
			// The end of the recording: the game stops there (its commands are all spent).
			if (!_playbackEnded) {
				_playbackEnded = true, _paused = true;
				const bool fr = ron::current_language() == ron::Language::French;
				const std::string line = fr ? "Fin de la partie enregistrée." : "End of the recorded game.";
				const scriptview::Env env = scriptEnv();
				if (_sviewOn) _sview.game_message(line, 0xFFFF0000, env);
				if (_headless || !host) std::printf("frame %d: message: %s\n", _game->frame, line.c_str());
				updateTitle();
			}
			break;
		}
		if ((_game->frame & 7) == localPlayer() && !_game->game_over && !_playback) {
			_cm.play = _cm.play_who = localPlayer();
			_cm.issue_player_speed(_playerSpeed);
			_playerSpeed.fill(0);
		}
		_cm.process_turn(*_game);
		if (_playback) {  // RecordGame::read_package: the commands of this frame, as process_turn executed them
			const auto& cmds = _playback->commands;
			while (_playbackNext < cmds.size() && cmds[_playbackNext].frame <= _game->frame) _cm.replay(*_game, cmds[_playbackNext++]);
		}
		if (g_lan) {
			const int32_t f = _game->frame;
			if (_netSent < f) {
				g_lan->submit(f + g_lan->setup().delay, _netLocal, netChecksum());
				_netLocal.clear();
				_netSent = f;
			}
			if (g_lan->failed() || !g_lan->ready(f)) {
				_netWaiting = true;
				break;
			}
			_netWaiting = false;
			for (const auto& [seat, cmds] : g_lan->take(f)) _cm.execute(*_game, seat, cmds);
		}
		if (_playback) replayScriptInput();
		else fillScriptInput();
		_game->do_frame();
		if (!_playback) recordAchieve();
		// Leader::process_event_frame's JukeBox part (every 50 frames, the console leader).
		if (_audio && (_game->frame - 1) % 50 == 0) {
			static const char* const kMoods[4] = {nullptr, "economic", "winning", "losing"};
			if (const char* m = kMoods[ron::sim::leader_music_mood(*_game, localPlayer())]) _audio->set_music_mood(m);
		}
		if (_game->heights_changes != _heightsSeen) refreshTerrainHeights();
		// Game::do_frame: zoom levels 5 and 6 count as zoomed in, the others as zoomed out.
		_playerSpeed[_zoom >= 5 ? kZoomedIn : kZoomedOut]++;
		consumeScript();
		_prevView = std::move(_curView);
		indexPrevView();
		_curView = ron::sim::make_view(*_game);
		trackUnitDamage();
		// Test hook (headless): RON_RCLICK_TEST=frame,x,y right-clicks the world point (x, y) with every own citizen
		// selected, through the execute_at_cursor resource hints (no object under the cursor).
		static const char* rclick = getenv("RON_RCLICK_TEST");
		int rf = -1, rx = 0, ry = 0;
		if (_headless && rclick && std::sscanf(rclick, "%d,%d,%d", &rf, &rx, &ry) == 3 && rf == _game->frame) {
			std::vector<int32_t> cits;
			const int me = localPlayer();
			for (int32_t o = 0; me >= 0 && o < _game->objects[size_t(me)].unit_mark; o++) {
				const ron::sim::Unit* u = _game->unit(me, o);
				if (u && u->alive() && (u->type == ron::sim::ptype::kPeasants || u->type == ron::sim::ptype::kPeasantsKorean)) cits.push_back(o);
			}
			std::printf("frame %d: right-click (%d, %d) with %zu citizen(s): %s\n", _game->frame, rx, ry, cits.size(),
			            resourceHintAtGround(simd_make_float2(float(rx), float(ry)), cits, 0) ? "handled" : "falls through");
		}
		// RON_STATSPOT_TEST=frame,kind,id,right: the action of a click on a stats panel line (the spots themselves
		// need a drawn HUD; --hover checks their geometry).
		static const char* sspot = getenv("RON_STATSPOT_TEST");
		int sk = 0, si = 0, sr = 0;
		if (_headless && sspot && std::sscanf(sspot, "%d,%d,%d,%d", &rf, &sk, &si, &sr) == 4 && rf == _game->frame) {
			hud::Action a;
			a.kind = hud::ActionKind::StatSpot, a.option = sk, a.index = si, a.object = sr;
			handleHudAction_modifiers(a, 0);
			std::printf("frame %d: stat spot %d:%d -> diplo %d whom %d, %zu unit(s) %zu building(s) selected\n", _game->frame, sk, si,
			            int(_diploOn), _diploWhom, _selected.size(), _selectedBuilds.size());
		}
		// RON_MCLICK_TEST=frame,x,y: the same with every own merchant and fisherman selected (merchantHintAtGround).
		static const char* mclick = getenv("RON_MCLICK_TEST");
		if (_headless && mclick && std::sscanf(mclick, "%d,%d,%d", &rf, &rx, &ry) == 3 && rf == _game->frame) {
			const int me = localPlayer();
			_selected.clear();
			for (int32_t o = 0; me >= 0 && o < _game->objects[size_t(me)].unit_mark; o++) {
				const ron::sim::Unit* u = _game->unit(me, o);
				if (u && u->alive() && (ron::sim::type_is(*u->ptype, ron::sim::ptype::kMerchant) || ron::sim::type_is(*u->ptype, ron::sim::etype::kFishermen)))
					_selected.push_back({me, o});
			}
			std::printf("frame %d: right-click (%d, %d) with %zu merchant(s) / fishermen: %s\n", _game->frame, rx, ry, _selected.size(),
			            merchantHintAtGround(simd_make_float2(float(rx), float(ry))) ? "refused" : "move goes on");
		}
	}
	if (frames > 0) syncSimBuildings();
}

uint32_t MapRenderer::scriptChecksum() {
	const ron::sim::ScriptPresentation* p = _game ? pres() : nullptr;
	if (!p) return 0;
	uint32_t h = 2166136261u;
	auto mix = [&](uint32_t x) { h = (h ^ x) * 16777619u; };
	mix(uint32_t(p->next_seq));
	for (const ron::sim::ScriptObjective& o : p->objectives) {
		for (char c : o.id) mix(uint8_t(c));
		mix(uint32_t(o.frame)), mix(uint32_t(o.completed));
	}
	return h;
}

// LAN: a checksum of the simulation state the peers compare (frame, random seed, every unit's place and state).
uint32_t MapRenderer::netChecksum() {
	return ron::net::state_checksum(*_game, _curView);
}

// GROUP + MOVE_TO from leader `who`'s seat, executed at once (several process_turn calls per frame are allowed; each
// package is stamped with one seat, so one owner per call).
bool MapRenderer::issueMoveWho_objects_x_y(int who, const std::vector<int32_t>& objs, int32_t x, int32_t y) {
	if (!_game) return false;
	_cm.play = who;
	_cm.play_who = who;
	if (!_cm.issue_move_to(*_game, objs, x, y)) return false;
	_cm.process_turn(*_game);
	return true;
}

// The ground point under a drawable pixel: invert screenOf on the terrain (a few fixed-point steps for the height).
simd_float2 MapRenderer::groundAt(Pt p) {
	const Sz size = drawSize();
	const float upp = units_per_pixel(_zoom, float(size.width));
	const float R = (float(p.x) - float(size.width) / 2) * upp, U = (float(size.height) / 2 - float(p.y)) * upp;
	float h = 0, x = _lookAt.x, y = _lookAt.y;
	for (int it = 0; it < 4; it++) {
		const float diff = R / kRight.x;                          // dx - dy
		const float sum = (kUp.z * (h - _lookAt.z) - U) / -kUp.x;  // dx + dy
		x = _lookAt.x + (sum + diff) / 2;
		y = _lookAt.y + (sum - diff) / 2;
		h = std::max(0.0f, _terrain.sample_height(std::clamp(x, 0.0f, _mesh.width), std::clamp(y, 0.0f, _mesh.height)));
	}
	return simd_make_float2(x, y);
}

// Right-click (or the Garrison option's click) on an own or allied garrison building: GARRISON for the selected own
// units. GroupData::test_garrison @70b320: the first selected unit that may enter it decides: room left -> the order
// (S_GARRISON_ACK); full -> "Building is FULL." (0x8084). None may: 0x8070 when a foot soldier was selected (it garrisons
// elsewhere), else 0x805c; both RED feedback + S_INVALID_ORDER. Returns false when no such building is under the cursor,
// or (right-click) when no selected unit may enter it, so the click falls through to the other orders.
bool MapRenderer::commandGarrisonAt(Pt p, bool option) {
	if (!_game) return false;
	const int me = localPlayer();
	const simd_float2 g = groundAt(p);
	int32_t tw = -1, to = -1;
	float bestw = 450;
	for (const PlacedBuilding& b : _placed) {
		if (b.who < 0 || (b.who != me && !(_game->leaders[size_t(me)].diplos(b.who) == 2 && _game->leaders[size_t(b.who)].diplos(me) == 2))) continue;
		const float dist = simd_distance(g, simd_make_float2(b.x, b.y));
		if (dist < bestw) bestw = dist, tw = b.who, to = b.o;
	}
	if (tw < 0) return false;
	const ron::sim::Build* b = _game->build(tw, to);
	if (!b || !b->alive() || ron::sim::get_garrison_limit(*_game, b->type, b->who) <= 0) return false;
	std::vector<int32_t> objs;
	const ron::sim::Unit* first = nullptr;
	bool foot = false;
	for (const auto& [who, o] : _selected) {
		const ron::sim::Unit* u = _game->unit(who, o);
		if (who != me || !u || !u->alive()) continue;
		if (u->ptype->unit_flags & 0x1800) foot = true;
		if (ron::sim::type_can_garrison(*_game, *u->ptype, b->type)) {
			objs.push_back(o);
			if (!first) first = u;
		}
	}
	if (!first) {
		if (!option) return false;
		orderFeedback(foot ? 0x8070 : 0x805c);
		return true;
	}
	if (!ron::sim::garrison_has_room(*_game, *b, *first)) {
		orderFeedback(0x8084);
		return true;
	}
	issueAs_block(me, [&]() -> bool { return _cm.issue_garrison(*_game, objs, to, tw); });
	return true;
}

// Right-click with citizens / scholars on an own finished gather building (farm, camp, mine, university...): GATHER.
// GroupOut::issue_gather @70aa20: when its slots are taken (num_gatherers >= gather_max) and no selected worker is
// already one of its gatherers, "Building is FULL." (0x8084, RED + S_INVALID_ORDER) and no order. Shift queues last.
bool MapRenderer::commandGatherAt(Pt p, uint32_t m) {
	namespace sim = ron::sim;
	if (!_game) return false;
	const int me = localPlayer();
	std::vector<int32_t> objs;
	for (const auto& [who, o] : _selected) {
		const sim::Unit* u = _game->unit(who, o);
		if (who == me && u && u->alive() && (u->type >= sim::ptype::kPeasants && u->type <= 53)) objs.push_back(o);
	}
	if (objs.empty()) return false;
	const simd_float2 g = groundAt(p);
	int32_t to = -1;
	float bestw = 450;
	for (const PlacedBuilding& b : _placed) {
		if (b.who != me) continue;
		const float dist = simd_distance(g, simd_make_float2(b.x, b.y));
		if (dist < bestw) bestw = dist, to = b.o;
	}
	const sim::Build* b = to >= 0 ? _game->build(me, to) : nullptr;
	if (!b || !b->alive() || !(b->flags & sim::objflag::kActive) || !sim::is_gather_type(*b->ptype)) return false;
	if (sim::type_is(*b->ptype, sim::ptype::kUniversity)) {
		// execute_at_cursor: a university with no scholar selected (COUNT_CAN_BE_SCHOLARS == 0) and not damaged:
		// S_INVALID_ORDER, "Regular Citizens cannot study at the University" (0x3624), no order.
		bool scholars = false;
		for (int32_t o : objs) {
			const sim::Unit* u = _game->unit(me, o);
			scholars = scholars || (u && (u->type == sim::ptype::kScholars || u->type == sim::ptype::kScholarsKorean));
		}
		if (!scholars) {
			orderFeedback(0x3624);
			return true;
		}
	}
	if (b->gather_max <= sim::build_num_gatherers(*_game, *b, false, false)) {
		bool already = false;
		for (int32_t o : objs) already = already || sim::build_is_gathered_by(*_game, *b, o);
		if (!already) {
			orderFeedback(0x8084);
			return true;
		}
	}
	const sim::QueuePos q = (m & NSEventModifierFlagShift) ? sim::kQueueLast : sim::kQueueNew;
	issueAs_block(me, [&]() -> bool { return _cm.issue_gather(*_game, objs, to, q); });
	return true;
}

// Console::execute_at_cursor @7c6630, citizens (COUNT_CAN_GATHER) right-clicking explored ground with no object under
// the cursor: trees (is_tree_at) -> the nearest friendly finished WOODCUTTER (418) within 0x600, a mountain -> MINE
// (419), oil (WData OIL, OIL available) -> the OIL_WELL (421) or OIL_PLATFORM (422) covering the tile
// (find_building_at). Found but full (gather_max <= num_gatherers): "$BUILDINGNAME0 is FULL" (0x3610, RED,
// S_INVALID_ORDER, RED ping), no order. Found: 0x364c (woodcutter) / 0x3660 (mine) as a RED hint with S_INVALID_ORDER,
// then GATHER there and a GREEN ping. None: 0x3674 (forest) / 0x3688 (oil) / 0x369c (else) and the click goes on
// (right_resource = 1, usually a move).
bool MapRenderer::commandResourceHintAt(Pt p, uint32_t m) {
	namespace sim = ron::sim;
	if (!_game) return false;
	const int me = localPlayer();
	if (me < 0) return false;
	std::vector<int32_t> objs;
	for (const auto& [who, o] : _selected) {
		const sim::Unit* u = _game->unit(who, o);
		if (who == me && u && u->alive() && (u->type == sim::ptype::kPeasants || u->type == sim::ptype::kPeasantsKorean))
			objs.push_back(o);
	}
	if (objs.empty()) return false;
	int32_t pw = -1, po = -1, pt = -1;
	if (pickAt_who_o_type(p, pw, po, pt)) return false;
	return resourceHintAtGround(groundAt(p), objs, m);
}

bool MapRenderer::resourceHintAtGround(simd_float2 g, const std::vector<int32_t>& objs, uint32_t m) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	const int32_t x = int32_t(std::lround(std::clamp(g.x, 0.0f, _mesh.width - 1))),
	              y = int32_t(std::lround(std::clamp(g.y, 0.0f, _mesh.height - 1)));
	const sim::World& w = _game->world;
	const int32_t tx = x / 0xc0, ty = y / 0xc0, wx = x / 0x300, wy = y / 0x300;
	if (!w.in_t(tx, ty) || !w.in_w(wx, wy)) return false;
	const bool tree = w.is_tree_at(tx, ty), mountain = !tree && w.is_mountain_at(tx, ty);
	const bool oil = !tree && !mountain && (w.w(wx, wy).flags & sim::wflag::kOil) && sim::type_avail(*_game, me, sim::ptype::kOil, 1) != 0;
	if (!tree && !mountain && !oil) {
		// COUNT_WORKERS on a seen good (find_good) other than oil: RED ping of the good, S_INVALID_ORDER and "Build
		// Fishermen" (0x3700, fish 6 / whales 31) or "Build a Merchant" (0x3714), no order.
		const sim::GoodObj* best = nullptr;
		float bestd = 450;
		for (const sim::GoodObj& gd : _game->goods) {
			if (!gd.alive() || gd.type == sim::ptype::kOil || !sim::good_is_seen(*_game, gd, me)) continue;
			const float d = simd_distance(g, simd_make_float2(float(gd.x), float(gd.y)));
			if (d < bestd) bestd = d, best = &gd;
		}
		if (!best) return false;
		if (_sviewOn) _sview.add_event(float(best->x), float(best->y), 0xFFFF0000, scriptEnv());
		orderFeedback(best->type == 6 || best->type == 31 ? 0x3700 : 0x3714);
		return true;
	}
	if (!sim::was_seen(*_game, x / 384, y / 384, me)) return false;
	int32_t to = -1;
	if (tree || mountain) {
		to = sim::objects_find_building(*_game, x, y, sim::search::kFriendly, me, 0x600, 0, sim::filter::kType,
		                                tree ? sim::ptype::kWoodcutter : sim::ptype::kMine, 0);
		if (to >= 0 && _game->find_who != me) to = -1;
	} else {
		int32_t ow = -1;
		const int32_t o = sim::find_building_placed_at(*_game, tx, ty, me, -1, -1, &ow);
		const sim::Build* b = o >= 0 && ow == me ? _game->build(me, o) : nullptr;
		if (b && b->alive() && (b->flags & sim::objflag::kActive) && (b->type == sim::ptype::kOilWell || b->type == sim::ptype::kOilPlatform))
			to = o;
	}
	const ron::StringTables& loc = locStrings();
	if (to < 0) {
		const bool forest = (w.w(wx, wy).flags & sim::wflag::kForest) != 0;
		orderFeedback(forest ? 0x3674 : (w.w(wx, wy).flags & sim::wflag::kOil) && sim::type_avail(*_game, me, sim::ptype::kOil, 1) ? 0x3688 : 0x369c);
		return false;
	}
	const sim::Build* b = _game->build(me, to);
	if (!b) return false;
	if (b->gather_max <= sim::build_num_gatherers(*_game, *b, false, false)) {
		std::string text = loc.translated_at_offset(0x3610);
		const size_t i = text.find("$BUILDINGNAME0");
		if (i != std::string::npos) text.replace(i, 14, sim::to_utf8(b->ptype->display_name));
		if (_sviewOn) {
			_sview.set_feedback(text, scriptEnv());
			_sview.play_global("INVALID_ORDER", scriptCallbacks());
			_sview.add_event(float(b->x), float(b->y), 0xFFFF0000, scriptEnv());
		}
		if (_headless) std::printf("frame %d: feedback: %s\n", _game->frame, text.c_str());
		return true;
	}
	if (b->type == sim::ptype::kWoodcutter) orderFeedback(0x364c);
	else if (b->type == sim::ptype::kMine) orderFeedback(0x3660);
	const sim::QueuePos q = (m & NSEventModifierFlagShift) ? sim::kQueueLast : sim::kQueueNew;
	issueAs_block(me, [&]() -> bool { return _cm.issue_gather(*_game, objs, to, q); });
	if (_sviewOn) _sview.add_event(float(b->x), float(b->y), 0xFF00FF00, scriptEnv());
	return true;
}

// PingSplineGenerator::add_coord @9103a0: the ground point clamped to the map; skipped when closer than the
// too-close distance (2 tiles) to the last one; past max_control_points (32) every other point is dropped.
void MapRenderer::pingPathAdd(Pt p) {
	if (!_game) return;
	const simd_float2 g = groundAt(toDrawable(p));
	const int32_t x = int32_t(std::clamp(g.x, 0.0f, _mesh.width - 1)), y = int32_t(std::clamp(g.y, 0.0f, _mesh.height - 1));
	if (!_pingPath.empty()) {
		const int64_t dx = x - _pingPath.back()[0], dy = y - _pingPath.back()[1];
		if (dx * dx + dy * dy < int64_t(384) * 384) return;
	}
	if (_pingPath.size() >= 32) {
		std::vector<std::array<int32_t, 2>> half;
		for (size_t i = 0; i < _pingPath.size(); i += 2) half.push_back(_pingPath[i]);
		_pingPath = half;
	}
	_pingPath.push_back({x, y});
	if (_sviewOn) {
		std::vector<std::array<float, 2>> pts;
		for (const auto& q : _pingPath) pts.push_back({float(q[0]), float(q[1])});
		_sview.set_ping_preview(pts, _sview.leader_neon(scriptEnv(), localPlayer()));
	}
}

// Game::say_no_war @592b00: rush_rules > 8 (a peace timer) 0x5f00, 8 (no war) 0x5f14, else 0x5f28 with the age the
// rule names (type 543 + rush_rules: 544 CLASSICAL_AGE ...).
std::string MapRenderer::sayNoWar() {
	const ron::StringTables& loc = locStrings();
	const uint8_t r = _game ? _game->info.rush_rules : 0;
	if (r > 8) return loc.translated_at_offset(0x5f00);
	if (r == 8) return loc.translated_at_offset(0x5f14);
	std::string s = loc.translated_at_offset(0x5f28);
	const size_t i = s.find("$CLASSICALAGE0");
	if (i != std::string::npos && _game) s.replace(i, 14, ron::sim::to_utf8(_game->type(543 + r).display_name));
	return s;
}

// GroupOut::issue_queue_up @708c90, its console-side checks (read only: BuildData::could_queue writes queue_fail):
// unaffordable -> LeaderOut::warn_resources and ScenarioData::user_warnings bit 0, no order; some selected building
// that can make it with queue room -> the order (S_QUEUE_BUILDING). Otherwise the first reason, RED feedback:
// a university's 7 scholars (0x8278) or a full queue (0x828c infinitely queueing / 0x82a0), S_BUILDING_QUEUE_FULL;
// not available (0x82b4) or an unassimilated city (0x82f0), S_INVALID_ORDER; unfinished (0x8304); else 0x8318.
bool MapRenderer::validateQueueUp(const std::vector<int32_t>& builds, int32_t t) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0 || builds.empty() || t < 0) return false;
	if (sim::can_pay_cost(*_game, t, me, -1, builds.front(), 1) <= 0) {
		_pendingWarnings |= 1;
		warnResources(t, builds.front());
		return false;
	}
	auto scholars_full = [&](const sim::Build& b) {
		return sim::type_is(*b.ptype, sim::ptype::kUniversity) && (t == 52 || t == 53) &&
		       sim::build_count_queue(*_game, b, 1, sim::ptype::kScholars) + sim::build_num_gatherers(*_game, b, false, false) > 6;
	};
	for (int32_t o : builds) {
		const sim::Build* b = _game->build(me, o);
		if (b && b->alive() && sim::build_can_make(*_game, *b, t, 1) != 0 && b->queued < b->build_queue.queue_size && !scholars_full(*b)) {
			if (_sviewOn) _sview.play_global("QUEUE_BUILDING", scriptCallbacks());
			if (_headless) std::printf("frame %d: sound QUEUE_BUILDING\n", _game->frame);
			return true;
		}
	}
	auto fail = [&](uint32_t off, const char* sound) {
		const std::string text = locStrings().translated_at_offset(off);
		if (_sviewOn) {
			_sview.set_feedback(text, scriptEnv());
			_sview.play_global(sound, scriptCallbacks());
		}
		if (_headless) std::printf("frame %d: feedback: %s\n", _game->frame, text.c_str());
		return false;
	};
	for (int32_t o : builds) {
		const sim::Build* b = _game->build(me, o);
		if (!b || !b->alive() || !(b->flags & sim::objflag::kActive) || !sim::queue_here(*_game, b->type, t)) continue;
		if (scholars_full(*b)) return fail(0x8278, "BUILDING_QUEUE_FULL");
		if (b->queued >= b->build_queue.queue_size)
			return fail((b->build_masks & sim::bmask::kInfinite) ? 0x828c : 0x82a0, "BUILDING_QUEUE_FULL");
	}
	if (sim::type_avail(*_game, me, t, 1) == 0) return fail(0x82b4, "INVALID_ORDER");
	for (int32_t o : builds) {
		const sim::Build* b = _game->build(me, o);
		if (b && b->alive() && sim::queue_here(*_game, b->type, t) && sim::is_unassimilated(*_game, *b)) return fail(0x82f0, "INVALID_ORDER");
	}
	for (int32_t o : builds) {
		const sim::Build* b = _game->build(me, o);
		if (b && b->alive() && sim::queue_here(*_game, b->type, t) && !(b->flags & sim::objflag::kActive)) return fail(0x8304, "");
	}
	return fail(0x8318, "");
}

// Right-click with caravans (unit_flags2 & 8) on a city: TRADE from that city to the best partner (Console::
// execute_at_cursor -> verify_trade @7c4fa0 -> GroupOut::issue_trade, S_TRADE_ACK and a GREEN ping of the city).
// verify_trade, RED feedback + S_INVALID_TRADE: a city of a nation neither us, our team nor mutually at peace with us
// (0x355c); another nation's city without FOREIGN_TRADE (684): 0x3570 with the technology that gives it; no partner
// city with a free route (Search::valid_filter 0x11, sim::city_has_trade_partner): 0x3598. The two-city form (0x3584,
// a route between two given cities) has no caller in the port: right-click names one city.
bool MapRenderer::commandTradeAt(Pt p, uint32_t m) {
	namespace sim = ron::sim;
	if (!_game) return false;
	const int me = localPlayer();
	std::vector<int32_t> objs;
	for (const auto& [who, o] : _selected) {
		const sim::Unit* u = _game->unit(who, o);
		if (who == me && u && u->alive() && (u->ptype->unit_flags2 & 8)) objs.push_back(o);
	}
	if (objs.empty()) return false;
	const simd_float2 g = groundAt(p);
	int32_t tw = -1, to = -1;
	float bestw = 450;
	for (const PlacedBuilding& b : _placed) {
		if (b.who < 0 || b.who >= sim::kNumLeaders) continue;
		const sim::Build* c = _game->build(b.who, b.o);
		if (!c || !c->alive() || !(c->flags & sim::objflag::kCity)) continue;
		const float dist = simd_distance(g, simd_make_float2(b.x, b.y));
		if (dist < bestw) bestw = dist, tw = b.who, to = b.o;
	}
	if (tw < 0) return false;
	auto refuse = [&](const std::string& text) {
		if (_sviewOn) {
			_sview.set_feedback(text, scriptEnv());
			_sview.play_global("INVALID_TRADE", scriptCallbacks());
		}
		if (_headless) std::printf("frame %d: feedback: %s\n", _game->frame, text.c_str());
		return true;
	};
	const ron::StringTables& loc = locStrings();
	if (tw != me) {
		const sim::Leader& L = _game->leaders[size_t(me)];
		const bool friendly = sim::is_team(*_game, me, tw) || (L.diplos(tw) != 0 && _game->leaders[size_t(tw)].diplos(me) != 0);
		if (!friendly) return refuse(loc.translated_at_offset(0x355c));
		if (!sim::has_preq(*_game, me, 684)) {  // FOREIGN_TRADE
			std::string s = loc.translated_at_offset(0x3570);
			const int32_t from = _game->type(684).preq[0];  // (TypeData +0x30)
			const size_t i = s.find("$TECHNAME0");
			if (i != std::string::npos) s.replace(i, 10, from >= 0 ? sim::to_utf8(_game->type(from).display_name) : std::string());
			return refuse(s);
		}
	}
	if (!sim::city_has_trade_partner(*_game, tw, to)) return refuse(loc.translated_at_offset(0x3598));
	if (_sviewOn) {
		_sview.play_global("TRADE_ACK", scriptCallbacks());
		if (const sim::Build* c = _game->build(tw, to)) _sview.add_event(float(c->x), float(c->y), 0xFF00FF00, scriptEnv());
	}
	const sim::QueuePos q = (m & NSEventModifierFlagShift) ? sim::kQueueLast : sim::kQueueNew;
	issueAs_block(me, [&]() -> bool { return _cm.issue_trade(*_game, objs, to, tw, -1, -1, q); });
	return true;
}

void MapRenderer::orderFeedback(uint32_t off, const char* sound) {
	const std::string text = locStrings().translated_at_offset(off);
	if (_sviewOn) {
		_sview.set_feedback(text, scriptEnv());
		_sview.play_global(sound, scriptCallbacks());
	}
	if (_headless && _game) std::printf("frame %d: feedback: %s\n", _game->frame, text.c_str());
}

bool MapRenderer::commandDisembarkAt(Pt p, uint32_t m) {
	// Options::picked_spot, OPTION_DISEMBARK: SET_TRANSPORT 1 then MOVE_TO (x, y) with disembark = 1.
	if (!_game) return false;
	const simd_float2 gp = groundAt(toDrawable(p));
	const int32_t ix = int32_t(std::lround(std::clamp(gp.x, 0.0f, _mesh.width - 1))),
	              iy = int32_t(std::lround(std::clamp(gp.y, 0.0f, _mesh.height - 1)));
	const int me = localPlayer();
	const std::vector<int32_t> objs = ownSelectedUnits();
	if (objs.empty()) return false;
	const ron::sim::QueuePos q = (m & NSEventModifierFlagShift) ? ron::sim::kQueueLast : ron::sim::kQueueNew;
	issueAs_block(me, [&]() -> bool {
		return _cm.issue_set_transport(*_game, objs, true) &&
		       _cm.issue_move_to(*_game, objs, ix, iy, q, -1, false, 0, 1, -1, true);
	});
	return true;
}

bool MapRenderer::commandGuardAt(Pt p, uint32_t m) {
	if (!_game) return false;
	const int me = localPlayer();
	int32_t tw = -1, to = -1, tt = -1;
	if (!pickAt_who_o_type(p, tw, to, tt) || tw < 0 || !ron::sim::is_ally(*_game, me, tw)) return false;
	const std::vector<int32_t> objs = ownSelectedUnits();
	if (objs.empty()) return false;
	const ron::sim::QueuePos q = (m & NSEventModifierFlagShift) ? ron::sim::kQueueLast : (m & NSEventModifierFlagOption) ? ron::sim::kQueueFirst
	                                                                                                                     : ron::sim::kQueueNew;
	issueAs_block(me, [&]() -> bool { return _cm.issue_guard(*_game, objs, to, tw, q); });
	return true;
}

void MapRenderer::commandAttackGroundAt(float x, float y, uint32_t m) {
	if (!_game) return;
	const int me = localPlayer();
	const int32_t ix = int32_t(std::lround(std::clamp(x, 0.0f, _mesh.width - 1))), iy = int32_t(std::lround(std::clamp(y, 0.0f, _mesh.height - 1)));
	const ron::sim::QueuePos q = (m & NSEventModifierFlagShift) ? ron::sim::kQueueLast : (m & NSEventModifierFlagOption) ? ron::sim::kQueueFirst
	                                                                                                                     : ron::sim::kQueueNew;
	std::vector<int32_t> objs = ownSelectedUnits();
	// Planes and air bases (airbase, carrier, silo): the air group (Group::action_air_attack_ground).
	const std::vector<int32_t> air = ownAirObjects();
	if (!air.empty() && (objs.empty() || air.size() >= objs.size())) objs = air;
	issueAs_block(me, [&]() -> bool { return _cm.issue_attack_ground(*_game, objs, ix, iy, q); });
}

void MapRenderer::commandAdvance(uint32_t m) {
	// Options::exec OPTION_ADVANCE (0x18): from the selection's group location and angle (the leader's when the
	// selection is not that group), project 0x480 ahead; Shift queues last, Alt first; gathering workers drop out.
	if (!_game) return;
	const int me = localPlayer();
	std::vector<int32_t> objs;
	const ron::sim::Unit* L = nullptr;
	for (const auto& [who, o] : _selected) {
		const ron::sim::Unit* u = _game->unit(who, o);
		if (who != me || !u || !u->alive()) continue;
		if (u->order_type() == ron::sim::kGather) continue;
		objs.push_back(o);
		if (!L) L = u;
	}
	if (objs.empty() || !L) return;
	int32_t x = L->x, y = L->y;
	uint32_t a = L->angle;
	if (L->group >= 0) {
		const ron::sim::Group& G = _game->groups.g[size_t(L->group)];
		bool same = G.num == int32_t(objs.size());
		for (int32_t i = 0; same && i < G.num; i++)
			same = std::find(objs.begin(), objs.end(), int32_t(G.list[size_t(i)])) != objs.end();
		if (same && ron::sim::group_get_loc(*_game, G, &x, &y) == 0) {
			// GroupData::get_angle @70c560: the leader's angle less its slot's facing offset.
			const int32_t li = ron::sim::group_find_leader(*_game, G);
			const ron::sim::Unit* GL = li >= 0 ? _game->unit(G.who, G.list[size_t(li)]) : nullptr;
			a = GL ? GL->angle - (uint32_t(int32_t(G.angles[size_t(li)])) << 24) : 0;
		}
	}
	int32_t px = x, py = y;
	ron::sim::project(x, y, a, 0x480, &px, &py);
	const ron::sim::QueuePos q = (m & NSEventModifierFlagShift) ? ron::sim::kQueueLast : (m & NSEventModifierFlagOption) ? ron::sim::kQueueFirst
	                                                                                                                     : ron::sim::kQueueNew;
	issueAs_block(me, [&]() -> bool { return _cm.issue_move_to(*_game, objs, px, py, q, -1, true, a, ron::sim::kAttackTo); });
}

bool MapRenderer::commandRepairAt(Pt p, uint32_t m, bool repair_only) {
	if (!_game) return false;
	const int me = localPlayer();
	std::vector<int32_t> objs;
	for (const auto& [who, o] : _selected) {
		const ron::sim::Unit* u = _game->unit(who, o);
		if (who == me && u && u->alive() && (u->type == ron::sim::ptype::kPeasants || u->type == ron::sim::ptype::kPeasantsKorean)) objs.push_back(o);
	}
	if (objs.empty()) return false;
	const simd_float2 g = groundAt(p);
	int32_t tw = -1, to = -1;
	float bestw = 450;
	for (const PlacedBuilding& b : _placed) {
		if (b.who < 0 || !(b.who == me || (ron::sim::is_ally(*_game, me, b.who) && ron::sim::is_ally(*_game, b.who, me)))) continue;
		const float dist = simd_distance(g, simd_make_float2(b.x, b.y));
		if (dist < bestw) bestw = dist, tw = b.who, to = b.o;
	}
	if (tw < 0) return false;
	const ron::sim::Build* b = _game->build(tw, to);
	if (!b || !b->alive()) return false;
	const bool site = !(b->flags & ron::sim::objflag::kActive);
	int32_t order = -1;
	if (site && !repair_only) order = ron::sim::kBuildAt;
	else if (!site && b->damage > 0) order = ron::sim::kRepair;
	if (order < 0) return false;
	if (order == ron::sim::kRepair) {
		// execute_at_cursor: the territory under the building (WorldData::get_who) of a nation neither us nor allied:
		// S_INVALID_ORDER, a GREEN ping of the building, "Cannot repair buildings in enemy territory" (0x3638), no order.
		const ron::sim::World& w = _game->world;
		const int32_t wx = b->x / 0x300, wy = b->y / 0x300;
		const int32_t owner = w.in_w(wx, wy) ? w.w(wx, wy).who : -1;
		if (owner >= 0 && owner != me && !ron::sim::is_ally(*_game, me, owner)) {
			const std::string text = locStrings().translated_at_offset(0x3638);
			if (_sviewOn) {
				_sview.play_global("INVALID_ORDER", scriptCallbacks());
				_sview.add_event(float(b->x), float(b->y), 0xFF00FF00, scriptEnv());
				_sview.set_feedback(text, scriptEnv());
			}
			if (_headless) std::printf("frame %d: feedback: %s\n", _game->frame, text.c_str());
			return true;
		}
	}
	const ron::sim::QueuePos q = (m & NSEventModifierFlagShift) ? ron::sim::kQueueLast : ron::sim::kQueueNew;
	issueAs_block(me, [&]() -> bool { return _cm.issue_swarm_around(*_game, objs, to, tw, order, q); });
	return true;
}

std::vector<int32_t> MapRenderer::ownAirObjects() {
	std::vector<int32_t> v;
	if (!_game) return v;
	const int me = localPlayer();
	for (const auto& [who, o] : _selected) {
		const ron::sim::Unit* u = _game->unit(who, o);
		if (who == me && u && u->alive() && ron::sim::unit_is_plane(*u)) v.push_back(o);
	}
	for (const auto& [who, o] : _selectedBuilds) {
		const ron::sim::Build* b = _game->build(who, o);
		if (who == me && b && ron::sim::num_aircraft_limit(*_game, *b) > 0) v.push_back(o);
	}
	return v;
}

bool MapRenderer::commandSpellAt(Pt p) {
	// Options::picked_spot -> target_spell: the object under the cursor; GroupOut::validate_spell keeps the order
	// only if some selected caster may cast it there (the sim re-checks every frame).
	const std::vector<int32_t> objs = ownSelectedUnits();
	const int me = localPlayer();
	const int32_t t = _targetSpell;
	_targetSpell = -1;
	if (_sviewOn) _sview.set_instructions("");
	if (objs.empty() || t < 0) return false;
	int32_t tw = -1, to = -1, type = -1;
	if (!pickAt_who_o_type(p, tw, to, type)) return false;
	// Bribe / informer: the sim's validate_spell prelude explains a refusal (group_action_spell), so the order goes out.
	const bool explained = t == ron::sim::spell::kBribe || t == ron::sim::spell::kInformer;
	if (!explained && !ron::sim::spell_is_valid_target(*_game, t, me, to, tw)) return false;
	issueAs_block(me, [&]() -> bool { return _cm.issue_spell(*_game, objs, t, to, tw); });
	return true;
}

bool MapRenderer::commandAirstrikeAt(Pt p) {
	const std::vector<int32_t> objs = ownAirObjects();
	if (objs.empty()) return false;
	const int me = localPlayer();
	int32_t tw = -1, to = -1, type = -1;
	if (!pickAt_who_o_type(p, tw, to, type) || tw == me || !ron::sim::is_enemy(*_game, me, tw)) return false;
	// Console::execute_at_cursor: GroupData::is_in_air_range fails -> RED ping of the target, "You do not have the
	// range to reach this target." (0x35d4) with S_INVALID_ORDER, no order. The selection is the unit group when
	// it has units, else the building group.
	if (const ron::sim::Object* t = _game->object(tw, to)) {
		std::vector<int32_t> group;
		bool buildings = false;
		for (const auto& [who, o] : _selected)
			if (who == me) group.push_back(o);
		if (group.empty()) {
			buildings = true;
			for (const auto& [who, o] : _selectedBuilds)
				if (who == me) group.push_back(o);
		}
		if (!ron::sim::group_in_air_range(*_game, me, group, buildings, *t)) {
			if (_sviewOn) _sview.add_event(float(t->x), float(t->y), 0xFFFF0000, scriptEnv());
			orderFeedback(0x35d4);
			return true;
		}
	}
	issueAs_block(me, [&]() -> bool { return _cm.issue_flight(*_game, objs, to, tw); });
	return true;
}

void MapRenderer::commandAirPatrolAt(Pt p) {
	const std::vector<int32_t> objs = ownAirObjects();
	if (objs.empty()) return;
	const simd_float2 g = groundAt(p);
	const int32_t x = int32_t(std::lround(std::clamp(g.x, 0.0f, _mesh.width - 1))),
	              y = int32_t(std::lround(std::clamp(g.y, 0.0f, _mesh.height - 1)));
	issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_launch_patrol(*_game, objs, x, y); });
}

void MapRenderer::commandMoveAt(Pt p, uint32_t m) {
	if (!_game || _selected.empty()) return;
	if (commandRepairAt(p, m, false)) return;
	if (commandGatherAt(p, m)) return;
	if (commandTradeAt(p, m)) return;
	if (commandGarrisonAt(p)) return;
	if (commandResourceHintAt(p, m)) return;
	{
		// Planes: right-click an enemy = airstrike, the ground = patrol there.
		bool planes = true;
		for (const auto& [who, o] : _selected) {
			const ron::sim::Unit* u = _game->unit(who, o);
			if (!u || !ron::sim::unit_is_plane(*u)) planes = false;
		}
		if (planes) {
			if (!commandAirstrikeAt(p)) commandAirPatrolAt(p);
			return;
		}
	}
	if (commandAttackAt(p)) return;
	if (merchantHintAt(p)) return;
	const simd_float2 g = groundAt(p);
	const int32_t x = int32_t(std::lround(std::clamp(g.x, 0.0f, _mesh.width - 1))),
	              y = int32_t(std::lround(std::clamp(g.y, 0.0f, _mesh.height - 1)));
	transportHint(x, y);
	std::map<int32_t, std::vector<int32_t>> by_owner;
	for (const auto& [who, o] : _selected) by_owner[who].push_back(o);
	for (const auto& [who, objs] : by_owner) issueMoveWho_objects_x_y(who, objs, x, y);
	std::printf("move %zu unit(s) to (%d, %d) at frame %d\n", _selected.size(), x, y, _game->frame);
}

// Console::execute_at_cursor, merchants (COUNT_TYPE 61) or fishermen (317) right-clicking a seen good (find_good, not
// oil) with no object under the cursor. A friendly unit of that kind (the good's medium: fishermen on the ocean,
// merchants on land) other than the first selected one within 0x300 of the good is already on it: RED ping of the
// good, S_INVALID_MERCHANT, "You already have Fishermen / a Merchant collecting this resource" (0x36c4 / 0x36d8),
// no order. Otherwise on land, the 121 move offsets around the clicked tile are tried for a merchant spot
// (good_merchant_spot and not invalid_loc): none -> RED ping, S_INVALID_MERCHANT, "No room for merchant to unpack"
// (0x36ec); else (and always on water) a GREEN ping and S_MERCHANT_ACK. In both cases the move goes on (the
// merchant unpacks by itself when it gets there). good_merchant_spot: calc_gather writes
// its rare / good_obj / BAD_FISH fields (restored after): seat-local code must not change the simulation.
bool MapRenderer::merchantHintAt(Pt p) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0) return false;
	const sim::Unit* first = nullptr;
	for (const auto& [who, o] : _selected) {
		const sim::Unit* u = _game->unit(who, o);
		if (who == me && u && u->alive() && (sim::type_is(*u->ptype, sim::ptype::kMerchant) || sim::type_is(*u->ptype, sim::etype::kFishermen)))
			first = first ? first : u;
	}
	if (!first) return false;
	int32_t pw = -1, po = -1, pt = -1;
	if (pickAt_who_o_type(p, pw, po, pt)) return false;
	return merchantHintAtGround(groundAt(p));
}

bool MapRenderer::merchantHintAtGround(simd_float2 g) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0) return false;
	const sim::Unit* first = nullptr;
	for (const auto& [who, o] : _selected) {
		const sim::Unit* u = _game->unit(who, o);
		if (who == me && u && u->alive() && (sim::type_is(*u->ptype, sim::ptype::kMerchant) || sim::type_is(*u->ptype, sim::etype::kFishermen))) {
			first = u;
			break;
		}
	}
	if (!first) return false;
	const sim::GoodObj* best = nullptr;
	float bestd = 450;
	for (const sim::GoodObj& gd : _game->goods) {
		if (!gd.alive() || !sim::good_is_seen(*_game, gd, me)) continue;
		const float d = simd_distance(g, simd_make_float2(float(gd.x), float(gd.y)));
		if (d < bestd) bestd = d, best = &gd;
	}
	if (!best || best->type == sim::ptype::kOil) return false;
	const sim::World& w = _game->world;
	const int32_t gwx = best->x / 0x300, gwy = best->y / 0x300;
	const bool ocean = w.in_w(gwx, gwy) && w.is_ocean(gwx, gwy);
	const int32_t kind = ocean ? sim::etype::kFishermen : sim::ptype::kMerchant;
	const bool already = sim::objects_find_unit(*_game, best->x, best->y, sim::search::kFriendly, me, 0x300, 0,
	                                            sim::filter::kNotMe, first->o, first->who, sim::filter::kType, kind, 0) >= 0;
	auto ping = [&](uint32_t color) {
		if (_sviewOn) _sview.add_event(float(best->x), float(best->y), color, scriptEnv());
	};
	if (already) {
		ping(0xFFFF0000);
		orderFeedback(ocean ? 0x36c4 : 0x36d8, "INVALID_MERCHANT");
		return true;
	}
	bool found = ocean;
	if (!ocean) {
		// calc_gather writes rare / good_obj / BAD_FISH: restored afterwards (seat-local code must not touch the sim).
		sim::Unit& probe = *_game->unit(first->who, first->o);
		const auto rare = probe.rare;
		const auto good_obj = probe.good_obj;
		const auto masks = probe.unit_masks;
		const int32_t tx0 = int32_t(std::clamp(g.x, 0.0f, _mesh.width - 1)) / 0xc0,
		              ty0 = int32_t(std::clamp(g.y, 0.0f, _mesh.height - 1)) / 0xc0;
		for (int32_t k = 0; k < 0x1e4 / 4 && !found; k++) {
			const int32_t tx = tx0 + sim::move_x[size_t(k)], ty = ty0 + sim::move_y[size_t(k)];
			if (!w.in_t(tx, ty) || !sim::good_merchant_spot(*_game, probe, tx, ty)) continue;
			found = sim::unit_invalid_loc(*_game, probe, tx, ty, false, false, false, false, false) == 0;
		}
		probe.rare = rare, probe.good_obj = good_obj, probe.unit_masks = masks;
	}
	if (found) {
		ping(0xFF00FF00);
		if (_sviewOn) _sview.play_global("MERCHANT_ACK", scriptCallbacks());
	} else {
		ping(0xFFFF0000);
		orderFeedback(0x36ec, "INVALID_MERCHANT");
	}
	return false;
}

// Console::execute_at_cursor, the move: the group's first unit, a ground one (type domain 0), sent to an explored
// point that is open water or another land region than its own: the leader cannot transport (LeaderData::
// can_transport == 0) -> S_INVALID_ORDER and "You need a Dock and $TECHNAME0" (0x3750, the tech preq[0] of type 686)
// or "You need a Dock" (0x3764) when it has none; the unit may not board (UnitData::can_transport) -> unit_masks2
// NO_TRANSPORT: "This unit cannot be transported by sea." (0x3728), else "turn 'Auto Transport' back on" (0x373c).
// RED feedback; the move is issued all the same.
void MapRenderer::transportHint(int32_t x, int32_t y) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0 || _selected.empty() || _selected.front().first != me) return;
	const sim::Unit* u = _game->unit(me, _selected.front().second);
	if (!u || !u->alive() || u->ptype->domain != 0) return;
	const sim::World& w = _game->world;
	const int32_t wx = x / 0x300, wy = y / 0x300, ux = u->x / 0x300, uy = u->y / 0x300;
	if (!w.in_w(wx, wy) || !w.in_w(ux, uy) || !sim::was_seen(*_game, x / 384, y / 384, me)) return;
	if (!w.is_ocean(wx, wy) && w.w(ux, uy).region == w.w(wx, wy).region) return;
	const ron::StringTables& loc = locStrings();
	if (sim::leader_can_transport(*_game, me) == 0) {
		const int32_t tech = _game->type(686).preq[0];
		if (tech < 0) {
			orderFeedback(0x3764);
			return;
		}
		std::string text = loc.translated_at_offset(0x3750);
		const size_t i = text.find("$TECHNAME0");
		if (i != std::string::npos) text.replace(i, 10, sim::to_utf8(_game->type(tech).display_name));
		if (_sviewOn) {
			_sview.play_global("INVALID_ORDER", scriptCallbacks());
			_sview.set_feedback(text, scriptEnv());
		}
		if (_headless) std::printf("frame %d: feedback: %s\n", _game->frame, text.c_str());
		return;
	}
	if (!sim::unit_can_transport(*u)) orderFeedback((u->unit_masks2 & sim::kUnitMask2NoTransport) ? 0x3728 : 0x373c);
}

// Right-click on a drawn unit or building of another player: ATTACK for each owner's selected units that are at war
// with it. Returns false when nothing hostile is under the cursor.
bool MapRenderer::commandAttackAt(Pt p) {
	int32_t tw = -1, to = -1;
	float best = 30;  // pixels
	for (const SimUnitDrawn& d : _drawnUnits) {
		const simd_float3 base = simd_make_float3(d.x, d.y, std::max(0.0f, _terrain.sample_height(d.x, d.y)));
		const float dist = simd_distance(screenOf(base + simd_make_float3(0, 0, 60)), simd_make_float2(float(p.x), float(p.y)));
		if (dist < best) best = dist, tw = d.who, to = d.o;
	}
	if (tw < 0) {
		const simd_float2 g = groundAt(p);
		float bestw = 450;  // world units from the footprint centre
		for (const PlacedBuilding& b : _placed) {
			if (b.who < 0) continue;
			if (_fogOn && !ron::sim::build_seen_by(*_game, _game->local_play, b.who, b.o)) continue;
			const float dist = simd_distance(g, simd_make_float2(b.x, b.y));
			if (dist < bestw) bestw = dist, tw = b.who, to = b.o;
		}
	}
	if (tw < 0) return false;
	std::map<int32_t, std::vector<int32_t>> by_owner;
	for (const auto& [who, o] : _selected) {
		if (ron::sim::is_enemy(*_game, who, tw)) by_owner[who].push_back(o);
	}
	if (by_owner.empty()) {
		// Console::execute_at_cursor: a target of a nation we are neither allied nor at war with -> ping_target (RED)
		// and Console::tell_no_war; no order.
		const int me = localPlayer();
		if (me < 0 || tw == me || tw >= ron::sim::kNumLeaders || ron::sim::is_ally(*_game, me, tw) || ron::sim::is_enemy(*_game, me, tw))
			return false;
		const ron::sim::Object* t = _game->object(tw, to);
		if (_sviewOn && t) _sview.add_event(float(t->x), float(t->y), 0xFFFF0000, scriptEnv());
		ron::sim::GameEvent e;
		e.frame = _game->frame, e.kind = 29, e.who = me, e.value = ron::sim::kMsgTellNoWar, e.o = int32_t(ron::sim::kMsgFeedback);
		e.style = 1, e.text = "INVALID_ORDER";
		gameMessage(e, scriptEnv(), scriptCallbacks());
		return true;
	}
	for (const auto& [who, objs] : by_owner) {
		_cm.play = who;
		_cm.play_who = who;
		if (_cm.issue_attack(*_game, objs, to, tw)) _cm.process_turn(*_game);
	}
	std::printf("attack %d:%d with %zu owner group(s) at frame %d\n", tw, to, by_owner.size(), _game->frame);
	return true;
}

bool MapRenderer::issueAttackWho_objects_targetWho_target(int who, const std::vector<int32_t>& objs, int tw, int to) {
	if (!_game) return false;
	_cm.play = who;
	_cm.play_who = who;
	if (!_cm.issue_attack(*_game, objs, to, tw)) return false;
	_cm.process_turn(*_game);
	return true;
}

// The unit graphic of a simulated unit: the scenario's resolution for units loaded from the file, else the type's
// DEFAULT style graphic (units created during play).
int MapRenderer::graphicForUnit(const ron::sim::UnitView& u) {
	auto it = _scenarioGraphic.find({u.who, u.o});
	if (it != _scenarioGraphic.end()) return it->second;
	auto t = _typeGraphic.find(u.type);
	if (t != _typeGraphic.end()) return t->second;
	const std::string base = ron::sim::to_utf8(_game->type(u.type).graph_name);
	int g = -1;
	for (const char* age : {"-DEFAULT-AGE0", "-DEFAULT-AGE3", "-DEFAULT-AGE5", ""}) {
		if ((g = _units.find(base + age)) >= 0) break;
	}
	return _typeGraphic[u.type] = g;
}

// The unit graphic of a guy's graphics piece (the <UNIT> name the original draws), else `fallback`.
int MapRenderer::graphicForPiece_fallback(int32_t piece, int fallback) {
	if (!_art || piece < 0) return fallback;
	auto it = _pieceGraphic.find(piece);
	if (it == _pieceGraphic.end()) {
		const std::string name = _art->piece_name(piece);
		it = _pieceGraphic.emplace(piece, name.empty() ? -1 : _units.find(name)).first;
		if (it->second < 0 && !name.empty()) std::fprintf(stderr, "graphics piece %d (%s): no unit graphic\n", piece, name.c_str());
	}
	return it->second >= 0 ? it->second : fallback;
}

// The clip of `graphic` for animation `anim` (CHAR_*), with fallbacks for animations a graphic does not have.
int MapRenderer::clipFor_anim(int graphic, int anim) {
	const auto key = std::make_pair(graphic, anim);
	auto it = _clipIndex.find(key);
	if (it != _clipIndex.end()) return it->second;
	const std::vector<ron::UnitAnim>& anims = _units.units()[size_t(graphic)].anims;
	auto find = [&](const char* name) {
		for (size_t i = 0; i < anims.size(); i++) {
			if (anims[i].action == name && !anims[i].file.empty()) return int(i);
		}
		return -1;
	};
	int idx = anim >= 0 && anim < kNumCharNames ? find(kCharNames[anim]) : -1;
	if (idx < 0 && anim >= 7 && anim <= 10) {  // SLOG, WALK, JOG, ATTACKWALK
		for (const char* n : {"CHAR_WALK", "CHAR_JOG", "CHAR_SLOG"}) {
			if ((idx = find(n)) >= 0) break;
		}
	}
	if (idx < 0 && anim >= 4 && anim <= 6) idx = find("CHAR_IDLE1");  // GROUP_IDLE*
	if (idx < 0) idx = find("CHAR_DEFAULT");
	if (idx < 0) idx = anims.empty() ? -1 : 0;
	return _clipIndex[key] = idx;
}

// Fog levels for the local player (0 unexplored, 1 explored, 2 seen before, 3 visible) from the simulation's fog
// (make_fog_view); everything visible with fog off or without the simulation. Test patterns: RON_FOG_TEST=1 (around
// units), RON_FOG_LEVEL=N (all cells at N) or =MN (a checker of levels M and N).
void MapRenderer::updateFog() {
	if (!_fogVB) return;
	std::vector<uint8_t> levels(_fogLevels.size(), 3);
	if (_game && _fogOn && !getenv("RON_FOG_TEST") && !getenv("RON_FOG_LEVEL")) {
		ron::sim::make_fog_view(*_game, _game->local_play, _fogView);
		if (_fogView.fog_xs == _fog.fxs && _fogView.fog_ys == _fog.fys) levels = _fogView.level;
	} else if (getenv("RON_FOG_LEVEL")) {
		// "N": every cell at level N; "MN": a checker of 6-cell squares at levels M and N.
		const char* v = getenv("RON_FOG_LEVEL");
		for (int fy = 0; fy < _fog.fys; fy++) {
			for (int fx = 0; fx < _fog.fxs; fx++) {
				const bool odd = v[1] && ((fx / 6 + fy / 6) & 1);
				levels[size_t(fy * _fog.fxs + fx)] = uint8_t((odd ? v[1] : v[0]) - '0');
			}
		}
	} else if (getenv("RON_FOG_TEST")) {
		std::fill(levels.begin(), levels.end(), 0);
		for (int fy = 0; fy < _fog.fys; fy++) {
			for (int fx = 0; fx < _fog.fxs; fx++) {
				if ((fx / 6 + fy / 6) % 2) levels[size_t(fy * _fog.fxs + fx)] = 1;
			}
		}
		for (const SimUnitDrawn& d : _drawnUnits) {
			const int cx = int(d.x / 384), cy = int(d.y / 384);
			for (int dy = -6; dy <= 6; dy++) {
				for (int dx = -6; dx <= 6; dx++) {
					const int fx = cx + dx, fy = cy + dy;
					if (fx < 0 || fy < 0 || fx >= _fog.fxs || fy >= _fog.fys) continue;
					const int r2 = dx * dx + dy * dy;
					uint8_t& l = levels[size_t(fy * _fog.fxs + fx)];
					if (r2 <= 36) l = std::max<uint8_t>(l, r2 <= 16 ? 3 : 2);
				}
			}
		}
	}
	if (levels == _fogLevels && _fogUploaded) return;
	_fogLevels = std::move(levels);
	ron::update_fog_overlay(_fog, _fogLevels.data());
	std::memcpy(_fogVB->contents(), _fog.vertices.data(), _fog.vertices.size() * sizeof(ron::ColorVertex));
	_fogUploaded = true;
	applyFogToTrees();
}

// Trees in unexplored cells are not drawn; trees in cells not currently seen are darkened (DARK_GREY instead of the
// normal GREY diffuse: half the colour).
void MapRenderer::applyFogToTrees() {
	if (!_treeVB || _treeLevel.empty() || _fogLevels.empty()) return;
	bool visible = false;
	ron::ColorVertex* vb = static_cast<ron::ColorVertex*>(_treeVB->contents());
	for (size_t t = 0; t < _treeLevel.size(); t++) {
		const uint8_t l = _fogLevels[size_t(_treeFogCell[t])];
		if (l == _treeLevel[t]) continue;
		if ((l == 0) != (_treeLevel[t] == 0)) visible = true;
		if ((l == 3) != (_treeLevel[t] == 3)) {
			const int k = l == 3 ? 2 : 1;  // x 1 or x 1/2
			for (uint32_t v = _treeFirstVert[t]; v < _treeFirstVert[t + 1]; v++) {
				const ron::ColorVertex& src = _treeVerts[v];
				vb[v].r = uint8_t(src.r * k / 2), vb[v].g = uint8_t(src.g * k / 2), vb[v].b = uint8_t(src.b * k / 2);
			}
		}
		_treeLevel[t] = l;
	}
	if (!visible) return;
	for (int i = 0; i < ron::kTreeSlots; i++) {
		if (!_treeIB[i]) continue;
		uint32_t* ib = static_cast<uint32_t*>(_treeIB[i]->contents());
		size_t n = 0;
		for (size_t tri = 0; tri < _treeTriTree[i].size(); tri++) {
			if (_treeLevel[_treeTriTree[i][tri]] == 0) continue;
			std::memcpy(ib + n, &_treeTris[i][tri * 3], 12);
			n += 3;
		}
		_treeCount[i] = n;
	}
}

// The local player's fog level (0..3) at a world position; 3 without fog data.
int MapRenderer::fogLevelAtX_y(float x, float y) {
	if (_fogLevels.empty() || !_fogUploaded) return 3;
	const int fx = std::clamp(int(x / 384), 0, _fog.fxs - 1), fy = std::clamp(int(y / 384), 0, _fog.fys - 1);
	return _fogLevels[size_t(fy) * size_t(_fog.fxs) + size_t(fx)];
}

void MapRenderer::encodeFog(rg::Encoder& enc) {
	if (!_fogVB || debug_skip("fog")) return;
	static const ron::RenderState fog_rs = fog_state();
	rg::DrawUniforms du = rg::draw_uniforms(fog_rs, matrix_identity_float4x4);
	enc.bind(fog_rs, rg::VertexKind::Colored);
	enc.no_cull();
	enc.vertex_buffer(_fogVB, 0);
	enc.draw_uniforms(du);
	(void)0;
	enc.texture(0, _fogTex);
	enc.texture(1, _fogTex);
	enc.draw_indexed(rg::kTriangles, int(_fog.indices.size()), _fogIB, 0, rg::kIndexU32);
}

// Interpolates the last two simulation frames by the time since the last step (graphic_percent).
void MapRenderer::buildFigures() {
	_figures.clear();
	_drawnUnits.clear();
	if (!_game) return;
	const float t = float(std::clamp(_simMs / simFrameMs(), 0.0, 1.0));
	auto mix = [t](int32_t a, int32_t b) { return float(a) + float(b - a) * t; };
	auto angle = [t](uint32_t a, uint32_t b) {
		const double v = double(a) + double(int32_t(b - a)) * double(t);  // the short way round
		return float(v * 360.0 / 4294967296.0) + 180.0f;                  // GuyOut::draw adds 180 degrees
	};
	for (const ron::sim::UnitView& u : _curView.units) {
		if (!u.alive || !u.on_map) continue;
		if (_fogOn && !(u.seen_by & (1u << (_game->local_play & 7)))) continue;  // GraphicPieces::draw_unit: is_seen
		// Herd animals use -TYPE0/1/2 rather than age variants. Their simulation piece
		// selects the graphic even when graphicForUnit has no default for the type.
		const bool herd = u.who == ron::sim::kHerdWho;
		const int g = graphicForUnit(u);
		if (g < 0 && !herd) continue;
		auto pi = _prevIndex.find(sim_key(u.who, u.o));
		const ron::sim::UnitView& p = pi != _prevIndex.end() ? _prevView.units[pi->second] : u;
		SimUnitDrawn d{u.who, u.o, mix(p.x, u.x), mix(p.y, u.y), u.hit_points, u.max_hit_points, _figures.size(), 0, u.type, u.uid};
		const size_t n = std::max<size_t>(1, u.guys.size());
		for (size_t k = 0; k < n; k++) {
			ron::sim::GuyView cur{u.x, u.y, u.z, u.angle, 0}, prev{p.x, p.y, p.z, p.angle, 0};
			if (k < u.guys.size()) cur = u.guys[k];
			prev = k < p.guys.size() ? p.guys[k] : cur;
			SimFigure f;
			f.graphic = graphicForPiece_fallback(cur.gpiece, g);
			if (f.graphic < 0) continue;
			f.x = mix(prev.x, cur.x);
			f.y = mix(prev.y, cur.y);
			f.angle_deg = angle(prev.angle, cur.angle);
			if (u.type >= 0 && u.type < ron::sim::kNumTypes && _game->type(u.type).domain == 2) {
				// Aircraft fly at the sim's altitude, banked and pitched.
				f.z = float(prev.z) + float(cur.z - prev.z) * float(t);
				f.roll_deg = prev.roll + (cur.roll - prev.roll) * float(t);
				f.pitch_deg = prev.pitch + (cur.pitch - prev.pitch) * float(t);
			}
			f.anim = clipFor_anim(f.graphic, cur.anim);
			if (cur.end_time > 0 && f.anim >= 0) {
				// The sim's animation clock: frame cur_time of end_time, plus the interpolation fraction.
				const double len = _units.clip_ms(f.graphic, f.anim);
				f.clip_ms = std::min(1.0, (double(cur.cur_time) + double(t)) / double(cur.end_time)) * len;
				if (f.clip_ms >= len && len > 0) f.clip_ms = len - 0.5;  // hold the last pose, do not wrap
			} else {
				ClipClock& c = _clipClocks[sim_key(u.who, u.o, int32_t(k))];
				if (c.anim != cur.anim) c.anim = cur.anim, c.start_ms = _timeMs;
				f.clip_ms = _timeMs - c.start_ms;
			}
			f.team = u.color;
			if (const ron::sim::ScriptPresentation* sp = pres()) {
				auto us = sp->unit_scale.find(cur.gpiece);
				if (us != sp->unit_scale.end()) f.scale = us->second;
			}
			_figures.push_back(f);
		}
		d.count = _figures.size() - d.first;
		// The fish are scenery. Picking them as units would intercept a right-click on the resource.
		if (!herd) _drawnUnits.push_back(d);
	}
	// Corpses: the death animation, then its last pose until the corpse expires (combat-spec 6). Hidden where the
	// player does not see the cell now (deaths are skipped by is_seen of their cell, fog-spec 9.3).
	for (const ron::sim::CorpseView& c : _curView.corpses) {
		if (_fogOn && fogLevelAtX_y(float(c.x), float(c.y)) < 3) continue;
		SimFigure f;
		f.graphic = graphicForPiece_fallback(c.gpiece, -1);
		if (f.graphic < 0) continue;
		f.x = float(c.x), f.y = float(c.y);
		f.angle_deg = float(double(c.angle) * 360.0 / 4294967296.0) + 180.0f;
		f.anim = clipFor_anim(f.graphic, c.anim);
		const double len = f.anim >= 0 ? _units.clip_ms(f.graphic, f.anim) : 0;
		f.clip_ms = c.anim_frames > 0 ? std::min(1.0, (double(c.frame) + double(t)) / double(c.anim_frames)) * len : len;
		if (len > 0 && f.clip_ms >= len) f.clip_ms = len - 0.5;
		f.team = 8;
		for (const ron::sim::UnitView& u : _curView.units) {
			if (u.who == c.who) {
				f.team = u.color;
				break;
			}
		}
		_figures.push_back(f);
	}
	// Projectiles: heading from the shot, pitch from the launch-to-aim slope (AmmoOut::draw is not decoded).
	_shots.clear();
	for (const ron::sim::ProjectileView& pv : _curView.projectiles) {
		if (_fogOn && fogLevelAtX_y(float(pv.x), float(pv.y)) < 3) continue;
		SimShot sh;
		sh.ammo = _art ? _art->ammo_name(pv.ammo) : std::string();
		if (sh.ammo.empty()) continue;
		sh.x = float(pv.x), sh.y = float(pv.y), sh.z = float(pv.z);
		sh.angle_deg = float(double(pv.angle) * 360.0 / 4294967296.0);  // ammo models point the other way from units
		const float dx = float(pv.ex - pv.sx), dy = float(pv.ey - pv.sy), dz = float(pv.ez - pv.sz);
		sh.pitch_deg = pv.stuck ? 30.0f : std::atan2(dz, std::max(1.0f, std::sqrt(dx * dx + dy * dy))) * 57.29578f;
		_shots.push_back(sh);
	}
}

// The farm ground meshes (wheat field / animal pen underlays) for the current _farms.
void MapRenderer::rebuildFarmUnderlays() {
	for (int k = 0; k < 2; k++) {
		_farmUnderlays[k] = MeshDraw{};
		const ron::FarmType type = k == 0 ? ron::FarmType::Wheat : ron::FarmType::Animal;
		ron::UnderlayMesh m;
		ron::build_farm_underlays(_terrain, _farms, type, m);
		if (m.indices.empty() || !_farmUnderTex[k]) continue;
		_farmUnderlays[k] = {rg::make_buffer(m.vertices.data(), m.vertices.size() * sizeof(ron::ColorVertex2)),
		                     rg::make_buffer(m.indices.data(), m.indices.size() * 4),
		                     m.indices.size(), _farmUnderTex[k], _farmUnderTex[k], nullptr, nullptr};
	}
}

// Farms follow the simulation (Game::farms): the set is rebuilt when farms are added or removed (with the sim's
// wheat / pen choice), and every frame the growth, status and construction progress are copied for drawing.
void MapRenderer::syncSimFarms() {
	if (!_game) return;
	std::vector<std::pair<int32_t, int32_t>> keys;
	std::vector<ron::FarmSite> sites;
	std::vector<const ron::sim::FarmRec*> recs;
	for (const ron::sim::FarmRec& r : _game->farms) {
		if (!r.valid) continue;
		const ron::sim::Build* b = _game->build(r.who, r.o);
		if (!b) continue;
		keys.push_back({r.who, r.o});
		sites.push_back({float(b->x), float(b->y), r.who, r.o});
		recs.push_back(&r);
	}
	if (keys != _farmKeys) {
		_farmKeys = keys;
		_farms = ron::place_farms(_terrain, sites, {});
		for (size_t i = 0; i < _farms.size() && i < recs.size(); i++)
			_farms[i].type = (recs[i]->farm_type & 1) ? ron::FarmType::Animal : ron::FarmType::Wheat;
		rebuildFarmUnderlays();
	}
	for (size_t i = 0; i < _farms.size() && i < recs.size(); i++) {
		ron::Farm& f = _farms[i];
		for (int x = 0; x < 4; x++) {
			for (int y = 0; y < 4; y++) {
				f.percent[x][y] = recs[i]->percent[size_t(x)][size_t(y)];
				f.status[x][y] = recs[i]->status[size_t(x)][size_t(y)];
			}
		}
		const ron::sim::BuildView* bv = buildView_o(keys[i].first, keys[i].second);
		f.build = bv && !bv->active && bv->max_hit_points > 0 ? float(bv->hit_points) / float(bv->max_hit_points) : 1.0f;
	}
	_farmFrame = uint32_t(_game->frame);
}

// Wheat (FarmsOut::draw): rebuilt every frame from the growth state and the wind phase, after the objects.
void MapRenderer::encodeWheat(rg::Encoder& enc) {
	syncSimFarms();
	if (!_farmTex || _farms.empty()) return;
	if (_fogUploaded && _fogOn) {
		// Farms in unexplored cells are not drawn.
		std::vector<ron::Farm> seen;
		for (const ron::Farm& f : _farms) {
			if (fogLevelAtX_y(f.cx, f.cy) > 0) seen.push_back(f);
		}
		ron::build_wheat(seen, _farmParams, _farmFrame, _wheat);
	} else {
		ron::build_wheat(_farms, _farmParams, _farmFrame, _wheat);
	}
	if (_wheat.indices.empty()) return;
	static const ron::RenderState farm_rs = farm_state();
	rg::DrawUniforms du = rg::draw_uniforms(farm_rs, matrix_identity_float4x4);
	enc.bind(farm_rs, rg::VertexKind::Colored);
	rg::BufRef vb = rg::make_buffer(_wheat.vertices.data(), _wheat.vertices.size() * sizeof(ron::ColorVertex));
	rg::BufRef ib = rg::make_buffer(_wheat.indices.data(), _wheat.indices.size() * 4);
	enc.vertex_buffer(vb, 0);
	enc.draw_uniforms(du);
	(void)0;
	enc.texture(0, _farmTex);
	enc.texture(1, _farmTex);
	enc.draw_indexed(rg::kTriangles, int(_wheat.indices.size()), ib, 0, rg::kIndexU32);
}

// Goods (resources) with a 3D model (effects_graphics.xml <GOOD model=.bh3>). Billboard and underlay goods (oil, fish)
// are not drawn yet.
void MapRenderer::placeGood_x_y_files(const std::string& name, float x, float y, const ron::GameFiles& files) {
	auto it = _goodAssets.find(name);
	if (it == _goodAssets.end()) {
		std::unique_ptr<GoodAsset> a;
		const ron::XmlElement* found = nullptr;
		static const ron::XmlElement effects = ron::parse_xml(files.read_text("Data/effects_graphics.xml"));
		ron::for_each_element(effects, "GOOD", [&](const ron::XmlElement& e) {
			if (!found && e.get("name") == name) found = &e;
		});
		const std::string model = found ? ron::normalize_game_path(found->get("model")) : std::string();
		if (!model.empty() && !files.resolve(model).empty()) {
			try {
				a = std::make_unique<GoodAsset>();
				a->model = std::make_unique<ron::BH3Model>(ron::parse_bh3(ron::read_file(files.resolve(model))));
				const std::string tex = ron::normalize_game_path(found->get("texture"));
				a->texture = tex.empty() || files.resolve(tex).empty() ? _white : makeTexture(ron::parse_tga(ron::read_file(files.resolve(tex))));
				const auto& ix = a->model->meshes[0].indices;
				if (!ix.empty()) a->indices = rg::make_buffer(ix.data(), ix.size() * 2);
			} catch (const std::exception& e) {
				std::fprintf(stderr, "good %s: %s\n", name.c_str(), e.what());
				a.reset();
			}
		}
		it = _goodAssets.emplace(name, std::move(a)).first;
	}
	if (it->second && it->second->indices) _placedGoods.push_back({it->second.get(), x, y});
}

// Goods draw like building add-ons: rotate_z(270) * translate * scale(3, -3, 3), i.e. L + (-3y, -3x, 3z), "Good Blend".
void MapRenderer::encodeGoods(rg::Encoder& enc) {
	static const ron::RenderState& good_rs = *ron::find_render_state("Good Blend");
	for (PlacedGood& g : _placedGoods) {
		if (_fogOn && fogLevelAtX_y(g.x, g.y) == 0) continue;  // goods in unexplored cells (draw_good: was_seen)
		GoodAsset& a = *g.asset;
		ron::pose_model(*a.model, nullptr, 0, a.posed);
		std::vector<ron::ColorVertex> verts;
		verts.reserve(a.posed.size());
		for (const ron::PosedVertex& p : a.posed) verts.push_back({-3 * p.py, -3 * p.px, 3 * p.pz, -p.ny, -p.nx, p.nz, p.u, p.v, 255, 255, 255, 255});
		const float z = std::max(0.0f, _terrain.sample_height(g.x, g.y));
		const simd_float4x4 at = simd_matrix(simd_make_float4(1, 0, 0, 0), simd_make_float4(0, 1, 0, 0), simd_make_float4(0, 0, 1, 0),
		                                     simd_make_float4(g.x, g.y, z, 1));
		rg::DrawUniforms du = rg::draw_uniforms(good_rs, at);
		enc.bind(good_rs, rg::VertexKind::Colored);
		enc.no_cull();
		rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
		enc.vertex_buffer(vb, 0);
		enc.draw_uniforms(du);
		(void)0;
		enc.texture(0, a.texture);
		enc.draw_indexed(rg::kTriangles, int(a.model->meshes[0].indices.size()), a.indices, 0, rg::kIndexU16);
	}
}

// NukeOut models (art/nukestem.bh3, nukecap.bh3, nukeglowring.bh3, nukedustring.bh3) with their textures.
MapRenderer::NukeModel* MapRenderer::nukeModel(const std::string& bh3, const std::string& tga) {
	auto it = _nukeModels.find(bh3);
	if (it == _nukeModels.end()) {
		std::unique_ptr<NukeModel> m;
		try {
			const std::string mp = _files->resolve(bh3), tp = _files->resolve(tga);
			if (!mp.empty()) {
				m = std::make_unique<NukeModel>();
				m->model = std::make_unique<ron::BH3Model>(ron::parse_bh3(ron::read_file(mp)));
				m->texture = tp.empty() ? _white : makeTexture(ron::parse_tga(ron::read_file(tp)));
				const auto& ix = m->model->meshes[0].indices;
				if (!ix.empty()) m->indices = rg::make_buffer(ix.data(), ix.size() * 2);
				ron::pose_model(*m->model, nullptr, 0, m->posed);
			}
		} catch (const std::exception& e) {
			std::fprintf(stderr, "nuke %s: %s\n", bh3.c_str(), e.what());
			m.reset();
		}
		it = _nukeModels.emplace(bh3, std::move(m)).first;
	}
	return it->second && it->second->indices ? it->second.get() : nullptr;
}

// Nuke::draw @92b370 over NukeOut: t = frames since impact / Nuke Frames (110). The rings (fire, dust) follow the
// blast front (spread delay 10, spread time 30); the mushroom (stalk, fire, top) rises and fades by t = 1; the
// impact flash lights the first 5%. The camera shakes (Camera::set_loc_adjust) while 0.3 < t, strongest at 0.65.
void MapRenderer::encodeNukes(rg::Encoder& enc) {
	if (_nukeImpacts.empty() || !_game) return;
	static const ron::RenderState& fire_rs = *ron::find_render_state("Explosion Blend");
	static const ron::RenderState& smoke_rs = *ron::find_render_state("Smoke Blend");
	auto draw = [&](NukeModel* m, const ron::RenderState& rs, simd_float3 at, float sxy, float sz, float alpha, uint8_t r, uint8_t g, uint8_t b) {
		if (!m || alpha <= 0.0f) return;
		float ext = 1.0f, hz = 1.0f;
		for (const ron::PosedVertex& p : m->posed) ext = std::max(ext, std::hypot(p.px, p.py)), hz = std::max(hz, p.pz);
		const float kx = sxy / ext, kz = sz / hz;
		std::vector<ron::ColorVertex> verts;
		verts.reserve(m->posed.size());
		const uint8_t a = uint8_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
		for (const ron::PosedVertex& p : m->posed) verts.push_back({-p.py * kx, -p.px * kx, p.pz * kz, -p.ny, -p.nx, p.nz, p.u, p.v, r, g, b, a});
		const simd_float4x4 tm = simd_matrix(simd_make_float4(1, 0, 0, 0), simd_make_float4(0, 1, 0, 0), simd_make_float4(0, 0, 1, 0),
		                                     simd_make_float4(at.x, at.y, at.z, 1));
		rg::DrawUniforms du = rg::draw_uniforms(rs, tm);
		enc.bind(rs, rg::VertexKind::Colored);
		enc.no_cull();
		rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
		enc.vertex_buffer(vb, 0);
		enc.draw_uniforms(du);
		enc.texture(0, m->texture);
		enc.draw_indexed(rg::kTriangles, int(m->model->meshes[0].indices.size()), m->indices, 0, rg::kIndexU16);
	};
	for (const NukeImpact& n : _nukeImpacts) {
		const float f = float(_game->frame - n.frame);
		const float t = f / float(ron::sim::kNukeFrames);
		if (t < 0.0f || t > 1.0f) continue;
		if (_fogOn && fogLevelAtX_y(n.x, n.y) == 0) continue;
		const float gz = std::max(0.0f, _terrain.sample_height(n.x, n.y));
		const simd_float3 L = simd_make_float3(n.x, n.y, gz);
		// The blast front's progress (rings).
		const float ring = std::clamp((f - float(ron::sim::kNukeSpreadDelay)) / float(ron::sim::kNukeSpreadTime), 0.0f, 1.0f);
		const float fade = 1.0f - t * t;
		if (f >= float(ron::sim::kNukeSpreadDelay) && ring < 1.0f) {
			draw(nukeModel("art/nukeglowring.bh3", "art/nukeglow.tga"), fire_rs, L, n.r * ring, n.r * 0.08f, 1.0f - ring, 255, 200, 120);
			draw(nukeModel("art/nukedustring.bh3", "art/nukeflame.tga"), smoke_rs, L, n.r * (0.2f + 0.8f * ring), n.r * 0.15f,
			     (1.0f - ring) * 0.9f, 200, 170, 140);
		}
		// The mushroom: the stalk grows over the first half, the cap rises on it.
		const float grow = std::min(1.0f, t / 0.5f);
		const float rise = 1.0f - (1.0f - grow) * (1.0f - grow);
		const float h = n.r * 1.1f * rise;
		draw(nukeModel("art/nukestem.bh3", "art/nukestalk.tga"), smoke_rs, L, n.r * 0.12f, std::max(1.0f, h), fade, 230, 210, 190);
		draw(nukeModel("art/nukecap.bh3", "art/nukesmoke.tga"), smoke_rs, L + simd_make_float3(0, 0, h * 0.85f), n.r * (0.25f + 0.25f * rise),
		     n.r * 0.3f * (0.5f + 0.5f * rise), fade, 255, 220, 180);
		if (t < 0.05f) {  // impact flash
			const float a = 1.0f - t / 0.05f;
			draw(nukeModel("art/nukeglowring.bh3", "art/nukeglow.tga"), fire_rs, L + simd_make_float3(0, 0, n.r * 0.1f), n.r * 0.4f, n.r * 0.4f, a, 255, 255,
			     255);
		}
	}
}

// Nuke::draw_underlays @92b2f0 / NukeOut::draw_char_earth: the scorched earth (art/nukescorchedearth1..4.tga) stays
// where a nuke went off, darkening in over the blast; a grid following the ground.
void MapRenderer::encodeNukeUnderlays(rg::Encoder& enc) {
	if (_nukeImpacts.empty() || !_game) return;
	static const ron::RenderState& rs = *ron::find_render_state("Building Blend");
	for (size_t i = 0; i < _nukeImpacts.size(); i++) {
		const NukeImpact& n = _nukeImpacts[i];
		const float f = float(_game->frame - n.frame);
		if (f < 0.0f) continue;
		if (_fogOn && fogLevelAtX_y(n.x, n.y) == 0) continue;
		const std::string name = "art/nukescorchedearth" + std::to_string(int(i % 4) + 1) + ".tga";
		auto it = _nukeTex.find(name);
		if (it == _nukeTex.end()) {
			rg::TexRef tex = nullptr;
			try {
				const std::string p = _files->resolve(name);
				if (!p.empty()) tex = makeTexture(ron::parse_tga(ron::read_file(p)));
			} catch (const std::exception&) {
			}
			it = _nukeTex.emplace(name, tex).first;
		}
		if (!it->second) continue;
		const float rad = n.r * 0.9f * std::min(1.0f, f / float(ron::sim::kNukeSpreadDelay + ron::sim::kNukeSpreadTime));
		const uint8_t a = uint8_t(255.0f * std::min(1.0f, f / 20.0f));
		constexpr int kN = 12;
		auto vtx = [&](int gi, int gj) {
			const float u = float(gi) / kN, v = float(gj) / kN;
			const float x = n.x + (u * 2 - 1) * rad, y = n.y + (v * 2 - 1) * rad;
			const float z = std::max(0.0f, _terrain.sample_height(std::clamp(x, 0.0f, _mesh.width), std::clamp(y, 0.0f, _mesh.height))) + 3.0f;
			return ron::ColorVertex{x, y, z, 0, 0, 1, u, v, 255, 255, 255, a};
		};
		std::vector<ron::ColorVertex> verts;
		verts.reserve(kN * kN * 6);
		for (int gj = 0; gj < kN; gj++)
			for (int gi = 0; gi < kN; gi++) {
				const ron::ColorVertex a0 = vtx(gi, gj), a1 = vtx(gi + 1, gj), a2 = vtx(gi, gj + 1), a3 = vtx(gi + 1, gj + 1);
				verts.insert(verts.end(), {a0, a1, a2, a2, a1, a3});
			}
		rg::DrawUniforms du = rg::draw_uniforms(rs, matrix_identity_float4x4);
		enc.bind(rs, rg::VertexKind::Colored);
		enc.no_cull();
		rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
		enc.vertex_buffer(vb, 0);
		enc.draw_uniforms(du);
		enc.texture(0, it->second);
		enc.draw(rg::kTriangles, 0, int(verts.size()));
	}
}

BuildAsset* MapRenderer::buildAsset(const std::string& name) {
	auto it = _buildAssets.find(name);
	if (it != _buildAssets.end()) return it->second.get();
	std::unique_ptr<BuildAsset> a;
	if (const ron::BuildGraphic* g = _builds.find(name)) {
		try {
			a = std::make_unique<BuildAsset>();
			a->graphic = g;
			if (!g->texture.empty()) {
				const ron::Image img = ron::parse_tga(ron::read_file(_files->resolve(g->texture)));
				a->sprite_w = img.width;
				a->sprite_h = img.height;
				a->sprite = makeTexture(img);
			}
			if (!g->zbuffer.empty()) {
				const ron::BH3Model hull = ron::parse_bh3(ron::read_file(_files->resolve(g->zbuffer)));
				std::vector<ron::PosedVertex> posed;
				ron::pose_model(hull, nullptr, 0, posed);
				for (const ron::PosedVertex& p : posed) a->hull.push_back({-3 * p.py, -3 * p.px, 3 * p.pz, 0, 0, 1, 0, 0, 0, 0, 0, 0});
				a->hull_indices = hull.meshes[0].indices;
			}
			for (const ron::BuildAddon& ev : g->addons) {
				if (ev.anim != ron::BuildAnim::Default) continue;
				const ron::AmmoPiece* piece = _ammo.find(ev.subject);
				if (!piece) continue;
				BuildAsset::Addon ad;
				ad.model = std::make_unique<ron::BH3Model>(ron::parse_bh3(ron::read_file(_files->resolve(piece->model))));
				const std::string clip = ev.anim_file.empty() ? piece->anim : ev.anim_file;
				if (!clip.empty() && !_files->resolve(clip).empty()) {
					ad.anim = std::make_unique<ron::Animation>(ron::parse_bha(ron::read_file(_files->resolve(clip))));
				}
				const std::string tex = piece->texture.empty() ? std::string() : _files->resolve(piece->texture);
				ad.texture = tex.empty() ? _white : makeTexture(ron::parse_tga(ron::read_file(tex)));
				ad.state = ron::find_render_state(piece->renderstate);
				if (!ad.state) ad.state = ron::find_render_state("Ammo Blend");
				a->addons.push_back(std::move(ad));
			}
		} catch (const std::exception& e) {
			std::fprintf(stderr, "building %s: %s\n", name.c_str(), e.what());
			a.reset();
		}
	}
	BuildAsset* raw = a.get();
	_buildAssets[name] = std::move(a);
	return raw;
}

// Buildings in painter's order (docs/buildings-spec.md section 7): the sprite with depth off (team-colour pass, then the
// rest), the invisible depth hull, then the add-ons depth-tested against it.
void MapRenderer::encodeBuildings(rg::Encoder& enc) {
	static const ron::RenderState& team_rs = *ron::find_render_state("Team Color Blend");
	static const ron::RenderState& build_rs = *ron::find_render_state("Building Blend");
	static const ron::RenderState hull_rs = [] {
		ron::RenderState rs = *ron::find_render_state("Building ZBuffer Blend");
		rs.cull = ron::CullMode::None;  // the hull mapping is a mirror
		return rs;
	}();
	static const ron::RenderState& blocked_rs = *ron::find_render_state("Blocked Building Blend");
	std::vector<ron::PosedVertex> posed;
	// The building being placed (Options::draw_cursor_follows): a ghost drawn with the normal passes when the site is
	// valid, with Blocked Building Blend otherwise; no depth hull or add-ons.
	std::vector<PlacedBuilding> ghost;
	if (_game && _placeType >= 0 && _ghostValid) {
		const int me = _game->local_play;
		const std::string name = buildingGraphicForType_who(_placeType, me);
		if (BuildAsset* asset = name.empty() ? nullptr : buildAsset(name)) {
			ghost.push_back({name, _ghostX, _ghostY, std::clamp(_game->leaders[size_t(me)].color, 0, 8), asset, -2, -1});
		}
	}
	std::vector<const PlacedBuilding*> order;
	for (const PlacedBuilding& b : _placed) {
		if (b.asset) order.push_back(&b);  // farms have their own underlays and wheat / animals
	}
	for (const PlacedBuilding& b : ghost) order.push_back(&b);
	for (const PlacedBuilding* bp : order) {
		const PlacedBuilding& b = *bp;
		const bool is_ghost = b.who == -2;
		// Fog: never-seen buildings are not drawn (BuildData::is_seen; remembered ones stay).
		if (_game && _fogOn && b.who >= 0 && !ron::sim::build_seen_by(*_game, _game->local_play, b.who, b.o)) continue;
		const BuildAsset& a = *b.asset;
		const ron::BuildGraphic& g = *a.graphic;
		const float h = g.halfoffset ? 96.0f : 0.0f;
		const simd_float3 L = simd_make_float3(b.x - h, b.y - h, _terrain.sample_height(b.x, b.y));
		// Construction progress (WallOut::draw): p = hit points / max for unfinished buildings, 0 before the start.
		const ron::sim::BuildView* bv = _game && b.who >= 0 ? buildView_o(b.who, b.o) : nullptr;
		float p = 1.0f;
		bool unfinished = false;
		if (bv && !bv->active) {
			unfinished = true;
			p = bv->started && bv->max_hit_points > 0 ? float(bv->hit_points) / float(bv->max_hit_points) : 0.0f;
		}
		// The sprite is hidden below 0.84 and fades in over 0.84..0.88; the underlay is the mirror image.
		const int sprite_alpha = !unfinished ? 255 : int(255.0f - 255.0f * std::min(1.0f, std::max(0.0f, 25.0f * (0.88f - p))));
		if (unfinished) {
			encodeConstructionOf_graphic_type_at_alpha_encoder(b, g, bv->type, L, 255 - sprite_alpha, enc);
			if (bv->started) encodeScaffoldOf_type_at_half_progress_encoder(b, bv->type, L, h, p, enc);
			if (sprite_alpha <= 0) continue;
		}
		static const uint8_t kBlockedTint[3] = {255, 40, 40};  // the blocked ghost's diffuse (inferred; not decoded)
		const uint8_t* tc = is_ghost && _ghostBlocked != 0 ? kBlockedTint : kBuildTeamColors[b.team];
		if (a.sprite) {
			// One texel covers 3 world units along the camera's right and down axes; texel (spritexoff, spriteyoff) sits on L.
			auto corner = [&, sprite_alpha](float i, float j) {
				const simd_float3 p = L + kRight * (3.0f * (i - float(g.spritexoff))) - kUp * (3.0f * (j - float(g.spriteyoff)));
				return ron::ColorVertex{p.x, p.y, p.z, 0, 0, 1, i / float(a.sprite_w), j / float(a.sprite_h), tc[0], tc[1], tc[2],
				                        uint8_t(sprite_alpha)};
			};
			const float w = float(a.sprite_w), hh = float(a.sprite_h);
			const ron::ColorVertex quad[6] = {corner(0, 0), corner(w, 0), corner(0, hh), corner(0, hh), corner(w, 0), corner(w, hh)};
			const bool blocked = is_ghost && _ghostBlocked != 0;
			const ron::RenderState* passes[2] = {blocked ? &blocked_rs : &team_rs, blocked ? nullptr : &build_rs};
			for (const ron::RenderState* rs : passes) {
				if (!rs) continue;
				rg::DrawUniforms du = rg::draw_uniforms(*rs, matrix_identity_float4x4);
				enc.bind(*rs, rg::VertexKind::Colored);
				enc.no_cull();
				enc.vertex_bytes(quad, sizeof quad);
				enc.draw_uniforms(du);
				(void)0;
				enc.texture(0, a.sprite);
				enc.draw(rg::kTriangles, int(0), int(6));
			}
		}
		if (is_ghost) continue;
		const simd_float4x4 at = simd_matrix(simd_make_float4(1, 0, 0, 0), simd_make_float4(0, 1, 0, 0), simd_make_float4(0, 0, 1, 0),
		                                     simd_make_float4(L.x, L.y, L.z, 1));
		if (!a.hull_indices.empty()) {
			rg::DrawUniforms du = rg::draw_uniforms(hull_rs, at);
			enc.bind(hull_rs, rg::VertexKind::Colored);
			rg::BufRef vb = rg::make_buffer(a.hull.data(), a.hull.size() * sizeof(ron::ColorVertex));
			rg::BufRef ib = rg::make_buffer(a.hull_indices.data(), a.hull_indices.size() * 2);
			enc.vertex_buffer(vb, 0);
			enc.draw_uniforms(du);
			(void)0;
			enc.texture(0, _white);
			enc.draw_indexed(rg::kTriangles, int(a.hull_indices.size()), ib, 0, rg::kIndexU16);
		}
		for (const BuildAsset::Addon& ad : a.addons) {
			const uint32_t t = uint32_t(_timeMs);
			ron::pose_model(*ad.model, ad.anim.get(), t, posed);
			std::vector<ron::ColorVertex> verts;
			verts.reserve(posed.size());
			for (const ron::PosedVertex& p : posed) verts.push_back({-3 * p.py, -3 * p.px, 3 * p.pz, -p.ny, -p.nx, p.nz, p.u, p.v, 255, 255, 255, 255});
			const auto& ix = ad.model->meshes[0].indices;
			if (ix.empty()) continue;
			rg::DrawUniforms du = rg::draw_uniforms(*ad.state, at);
			du.tfactor = simd_make_float4(1, 1, 1, 1);
			enc.bind(*ad.state, rg::VertexKind::Colored);
			enc.no_cull();
			rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
			rg::BufRef ib = rg::make_buffer(ix.data(), ix.size() * 2);
			enc.vertex_buffer(vb, 0);
			enc.draw_uniforms(du);
			(void)0;
			enc.texture(0, ad.texture);
			enc.draw_indexed(rg::kTriangles, int(ix.size()), ib, 0, rg::kIndexU16);
		}
	}
}

// The construction underlay (WallOut::draw_underlays, get_construct_gpiece): CONSTRUCTION[constructsize - 1], or by the
// building type's size; docks and Senate-type buildings have their own entries (matched by graphic name here: the type
// flags are not in the simulation's rules yet). Drawn like a building sprite.
void MapRenderer::encodeConstructionOf_graphic_type_at_alpha_encoder(const PlacedBuilding& b, const ron::BuildGraphic& g, int32_t type, simd_float3 L, int alpha, rg::Encoder& enc) {
	if (alpha <= 0 || _constructSprites.empty()) return;
	const ron::sim::Type& T = _game->type(type);
	int size = g.constructsize > 0 ? g.constructsize : std::max(T.x_size, T.y_size);
	size_t idx = size_t(std::clamp(size, 1, 8) - 1);
	const std::string low = ron::to_lower(g.name);
	if (low.find("dock") != std::string::npos) idx = 9;
	else if (low.find("senate") != std::string::npos) idx = 10;
	if (idx >= _constructSprites.size()) return;
	const ron::ConstructionSprite& c = _constructSprites[idx];
	if (!_constructTex.count(idx)) {
		rg::TexRef t = nullptr;
		const std::string path = c.texture.empty() ? std::string() : _files->resolve(c.texture);
		if (!path.empty()) {
			const ron::Image img = ron::parse_tga(ron::read_file(path));
			t = makeTexture(img);
			_constructW[idx] = img.width, _constructH[idx] = img.height;
		}
		_constructTex[idx] = t;
	}
	rg::TexRef tex = _constructTex[idx];
	if (!tex) return;
	const float w = float(_constructW[idx]), hh = float(_constructH[idx]);
	const uint8_t* tc = kBuildTeamColors[b.team];
	auto corner = [&](float i, float j) {
		const simd_float3 q = L + kRight * (3.0f * (i - float(c.spritexoff))) - kUp * (3.0f * (j - float(c.spriteyoff)));
		return ron::ColorVertex{q.x, q.y, q.z, 0, 0, 1, i / w, j / hh, tc[0], tc[1], tc[2], uint8_t(alpha)};
	};
	const ron::ColorVertex quad[6] = {corner(0, 0), corner(w, 0), corner(0, hh), corner(0, hh), corner(w, 0), corner(w, hh)};
	static const ron::RenderState& build_rs = *ron::find_render_state("Building Blend");
	rg::DrawUniforms du = rg::draw_uniforms(build_rs, matrix_identity_float4x4);
	enc.bind(build_rs, rg::VertexKind::Colored);
	enc.no_cull();
	enc.vertex_bytes(quad, sizeof quad);
	enc.draw_uniforms(du);
	(void)0;
	enc.texture(0, tex);
	enc.draw(rg::kTriangles, int(0), int(6));
}

// Scaffolding (draw_scaffold @907420): SCAFFOLD_TIMING list size - 1 (the last list for Senate-type buildings); each
// piece of the owner's age set (0-2, 3-4, 5+) is drawn while start <= p <= end at coord - 96h + offset, rotated by its
// angle, scale (3, -3, 3). The offset uses the add-ons' building-space mapping (x, y, z) -> (-3y, -3x, 3z).
void MapRenderer::encodeScaffoldOf_type_at_half_progress_encoder(const PlacedBuilding& b, int32_t type, simd_float3 L, float h, float p, rg::Encoder& enc) {
	if (_scaffolds.timings.empty()) return;
	const ron::sim::Type& T = _game->type(type);
	size_t list = size_t(std::clamp(std::max(T.x_size, T.y_size), 1, int(_scaffolds.timings.size()) - 1) - 1);
	if (ron::to_lower(b.name).find("senate") != std::string::npos) list = _scaffolds.timings.size() - 1;
	const int age = _game->leaders[size_t(b.who)].age;
	const int age_set = age <= 2 ? 0 : age <= 4 ? 1 : 2;
	std::vector<ron::PosedVertex> posed;
	for (const ron::ScaffoldTiming& t : _scaffolds.timings[list]) {
		if (p < t.start || p > t.end) continue;
		const ron::ScaffoldPiece* piece = _scaffolds.find(age_set, t.name);
		if (!piece) continue;
		auto it = _scaffoldModels.find(piece);
		if (it == _scaffoldModels.end()) {
			std::unique_ptr<ScaffoldModel> m;
			try {
				if (!piece->model.empty() && !_files->resolve(piece->model).empty()) {
					m = std::make_unique<ScaffoldModel>();
					m->model = std::make_unique<ron::BH3Model>(ron::parse_bh3(ron::read_file(_files->resolve(piece->model))));
					if (!piece->anim_file.empty() && !_files->resolve(piece->anim_file).empty())
						m->anim = std::make_unique<ron::Animation>(ron::parse_bha(ron::read_file(_files->resolve(piece->anim_file))));
					const std::string tp = piece->texture.empty() ? std::string() : _files->resolve(piece->texture);
					m->texture = tp.empty() ? _white : makeTexture(ron::parse_tga(ron::read_file(tp)));
					m->state = ron::find_render_state(piece->renderstate);
					if (!m->state) m->state = ron::find_render_state("Ammo Blend");
				}
			} catch (const std::exception& e) {
				std::fprintf(stderr, "scaffold %s: %s\n", piece->name.c_str(), e.what());
				m.reset();
			}
			it = _scaffoldModels.emplace(piece, std::move(m)).first;
		}
		ScaffoldModel* m = it->second.get();
		if (!m || m->model->meshes.empty() || m->model->meshes[0].indices.empty()) continue;
		ron::pose_model(*m->model, m->anim.get(), uint32_t(_timeMs), posed);
		const float a = t.angle * float(M_PI) / 180.0f, ca = std::cos(a), sa = std::sin(a);
		std::vector<ron::ColorVertex> verts;
		verts.reserve(posed.size());
		for (const ron::PosedVertex& v : posed) {
			// Rotate in model space by the piece's angle, then the building-space mapping of the add-ons.
			const float px = v.px * ca - v.py * sa, py = v.px * sa + v.py * ca;
			const float nx = v.nx * ca - v.ny * sa, ny = v.nx * sa + v.ny * ca;
			verts.push_back({-3 * (py + t.y), -3 * (px + t.x), 3 * (v.pz + t.z), -ny, -nx, v.nz, v.u, v.v, 255, 255, 255, 255});
		}
		const simd_float4x4 at = simd_matrix(simd_make_float4(1, 0, 0, 0), simd_make_float4(0, 1, 0, 0), simd_make_float4(0, 0, 1, 0),
		                                     simd_make_float4(L.x, L.y, L.z, 1));
		const auto& ix = m->model->meshes[0].indices;
		rg::DrawUniforms du = rg::draw_uniforms(*m->state, at);
		du.tfactor = simd_make_float4(1, 1, 1, 1);
		enc.bind(*m->state, rg::VertexKind::Colored);
		enc.no_cull();
		rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
		rg::BufRef ib = rg::make_buffer(ix.data(), ix.size() * 2);
		enc.vertex_buffer(vb, 0);
		enc.draw_uniforms(du);
		(void)0;
		enc.texture(0, m->texture);
		enc.draw_indexed(rg::kTriangles, int(ix.size()), ib, 0, rg::kIndexU16);
	}
	(void)h;
}

void MapRenderer::lookAtX_y(float x, float y) {
	_lookAt = simd_make_float3(x, y, 0);
}

// World point -> drawable pixel (top-left origin), with the same camera as the renderer.
simd_float2 MapRenderer::screenOf(simd_float3 p) {
	const Sz size = drawSize();
	const float upp = units_per_pixel(_zoom, float(size.width));
	const simd_float3 d = p - _lookAt;
	return simd_make_float2(float(size.width) / 2 + simd_dot(kRight, d) / upp, float(size.height) / 2 - simd_dot(kUp, d) / upp);
}

void MapRenderer::selectAll() {
	_selected.clear();
	if (!_game) return;
	for (const ron::sim::UnitView& u : _curView.units) {
		if (u.alive && u.on_map && graphicForUnit(u) >= 0) _selected.push_back({u.who, u.o});
	}
}

void MapRenderer::selectInRect_add(UiRect r, bool add) {
	if (!add) _selected.clear();
	const bool click = r.size.width < 4 && r.size.height < 4;
	float best = 40;  // pick radius in pixels for a click
	const SimUnitDrawn* best_u = nullptr;
	auto selected = [&](const SimUnitDrawn& d) {
		return std::find(_selected.begin(), _selected.end(), std::make_pair(d.who, d.o)) != _selected.end();
	};
	for (const SimUnitDrawn& d : _drawnUnits) {
		// Aim at the unit's middle rather than its feet.
		const simd_float3 base = simd_make_float3(d.x, d.y, std::max(0.0f, _terrain.sample_height(d.x, d.y)));
		const simd_float2 sp = screenOf(base + simd_make_float3(0, 0, 60));
		if (click) {
			const float dist = simd_distance(sp, simd_make_float2(float(r.origin.x), float(r.origin.y)));
			if (dist < best) best = dist, best_u = &d;
		} else if (CGRectContainsPoint(r, Pt(sp.x, sp.y)) && !selected(d)) {
			_selected.push_back({d.who, d.o});
		}
	}
	if (click && best_u && !selected(*best_u)) _selected.push_back({best_u->who, best_u->o});
	updateTitle();
}

// Selection rings under selected units: a ground ring in the "Circle Blend" state (vertex colour, no depth test).
// The original draws one per guy at a radius from the unit type (UnitOut::draw_unit_circles); one ring per unit for now.
void MapRenderer::encodeSelection(rg::Encoder& enc) {
	if (_selected.empty() && _selectedBuilds.empty()) return;
	static const ron::RenderState& circle_rs = *ron::find_render_state("Circle Blend");
	std::vector<ron::ColorVertex> verts;
	std::vector<uint32_t> idx;
	const int kSeg = 24;
	for (const SimUnitDrawn& u : _drawnUnits) {
		if (std::find(_selected.begin(), _selected.end(), std::make_pair(u.who, u.o)) == _selected.end()) continue;
		const float r0 = 70, r1 = 85;
		const uint32_t base = uint32_t(verts.size());
		for (int k = 0; k <= kSeg; k++) {
			const float a = float(k) / kSeg * 2 * float(M_PI), c = std::cos(a), s = std::sin(a);
			for (float r : {r0, r1}) {
				const float x = u.x + c * r, y = u.y + s * r;
				verts.push_back({x, y, std::max(0.0f, _terrain.sample_height(x, y)) + 4, 0, 0, 1, 0, 0, 255, 255, 255, 255});
			}
		}
		for (uint32_t k = 0; k < uint32_t(kSeg); k++) {
			const uint32_t a = base + k * 2;
			idx.insert(idx.end(), {a, a + 1, a + 2, a + 2, a + 1, a + 3});
		}
	}
	// Selected buildings: a ring at the footprint's radius.
	for (const auto& [who, o] : _selectedBuilds) {
		const ron::sim::BuildView* v = buildView_o(who, o);
		if (!v || !_game) continue;
		const float r0 = float(std::max(_game->type(v->type).x_size, _game->type(v->type).y_size)) * 96.0f + 60, r1 = r0 + 18;
		const uint32_t base = uint32_t(verts.size());
		for (int k = 0; k <= kSeg; k++) {
			const float a = float(k) / kSeg * 2 * float(M_PI), c = std::cos(a), sn = std::sin(a);
			for (float r : {r0, r1}) {
				const float x = float(v->x) + c * r, y = float(v->y) + sn * r;
				verts.push_back({x, y, std::max(0.0f, _terrain.sample_height(x, y)) + 4, 0, 0, 1, 0, 0, 255, 255, 255, 255});
			}
		}
		for (uint32_t k = 0; k < uint32_t(kSeg); k++) {
			const uint32_t a = base + k * 2;
			idx.insert(idx.end(), {a, a + 1, a + 2, a + 2, a + 1, a + 3});
		}
	}
	if (verts.empty()) return;
	rg::DrawUniforms du = rg::draw_uniforms(circle_rs, matrix_identity_float4x4);
	// Drawn after tone mapping (ObjectsOut::draw_overlays, lighting-spec step 10), so Circle Blend's plain vertex colour
	// shows at full brightness (lighting-spec open question 2).
	enc.bind(circle_rs, rg::VertexKind::Colored);
	enc.no_cull();
	rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
	rg::BufRef ib = rg::make_buffer(idx.data(), idx.size() * 4);
	enc.vertex_buffer(vb, 0);
	enc.draw_uniforms(du);
	(void)0;
	enc.texture(0, _white);
	enc.draw_indexed(rg::kTriangles, int(idx.size()), ib, 0, rg::kIndexU32);
}

void MapRenderer::scrollByPixelsX_y(float dx, float dy) {
	// Screen right = kRight, screen up = the ground projection of kUp. Clamp to the map, as the game does.
	const Sz size = drawSize();
	const float upp = units_per_pixel(_zoom, float(size.width));
	const simd_float3 ground_up = simd_normalize(simd_make_float3(kUp.x, kUp.y, 0)) / 0.5f;  // 1 px up = 2 ground units/upp
	_lookAt += (kRight * dx + ground_up * dy) * upp;
	_lookAt.x = std::clamp(_lookAt.x, 0.0f, _mesh.width);
	_lookAt.y = std::clamp(_lookAt.y, 0.0f, _mesh.height);
}

void MapRenderer::textInput(const std::string& utf8) {
	if (_edAsk) {
		for (char ch : utf8)
			if (static_cast<unsigned char>(ch) >= 0x20 && _edAskValue.size() < 120) _edAskValue += ch;
		return;
	}
	if (_gameMenu == 3 && _opts) _opts->text(utf8);
	else if (_chatOpen || _diploOn) {
		for (char ch : utf8) {
			if (static_cast<unsigned char>(ch) >= 0x20 && _chatText.size() < 200) _chatText += ch;
		}
	}
}

// Snapshot check of the ping path: OPTION_PING, a press, drags across the view and the release (the real handlers).
void MapRenderer::testPingPath() {
	if (!_game) return;
	_pingPick = true;
	const double y0 = _uiH * 0.35;
	uiMouseDown_right_modifiers_clicks(Pt(_uiW * 0.2, y0), false, 0, 1);
	for (int i = 1; i <= 12; i++) {
		const Pt p(_uiW * (0.2 + 0.05 * i), y0 + std::sin(i * 0.5) * _uiH * 0.1);
		uiMouseDragged_right_delta(p, false, Pt(0, 0));
	}
	uiMouseUp_right_modifiers(Pt(_uiW * 0.85, y0), false, 0);
}

void MapRenderer::testChat(const std::string& text) {
	if (!_game) return;
	if (getenv("RON_FLOOD_TEST")) {
		// Headless check of the flood protection: five lines in a row, as in a LAN game.
		_floodTest = true;
		for (int i = 0; i < 5; i++) {
			_chatText = text + " " + std::to_string(i);
			std::printf("chat %d\n", i);
			sendChat(1);
		}
		return;
	}
	issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_chat(text, 1); });
	const simd_float2 g = groundAt(toDrawable(Pt(_uiW / 2.0, _uiH / 3.0)));
	issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_ping(int32_t(g.x), int32_t(g.y)); });
	openChat(2);
	_chatText = text;
}

// Console::chat_flood_protection @7cb920, timeGetTime milliseconds. Outside a multiplayer game (semaphore bit 4):
// never. While not flooded, chat_count loses one per window ((flooded / 2 + 1) s, at most 5 s) since the last chat;
// flooded, it clears 5 s after it began. Each call counts one; reaching the limit (4 - flooded / 2, at least 3 below
// 20 floods, else at least 2) starts a 5 s flood and flooded + 1.
bool MapRenderer::chatFlooded() {
	if (!g_lan && !_floodTest) return false;
	const uint32_t t = uint32_t(int64_t(now_seconds() * 1000.0));
	if (_floodProtection == 0) {
		int32_t n = int32_t(_chatCount);
		if (n > 0) {
			int32_t dt = int32_t(t - _lastChat);
			const int32_t win = std::min(5000, int32_t((_flooded >> 1) + 1) * 1000);
			if (win <= dt) {
				do {
					dt -= win;
					if (n != 0) n--;
				} while (win <= dt);
				_chatCount = uint32_t(n);
			}
		}
	} else if (t - _floodProtection > 4999) {
		_floodProtection = 0;
		_chatCount = 0;
	}
	_lastChat = t;
	int32_t limit = 4 - int32_t(_flooded >> 1);
	if (limit < 3 && _flooded < 0x14) limit = 3;
	else if (limit < 2) limit = 2;
	if (_floodProtection == 0 && int32_t(++_chatCount) >= limit) {
		_floodProtection = t ? t : 1;
		_flooded++;
	}
	return _floodProtection != 0;
}

bool MapRenderer::chatFloodedMessage() {
	if (!chatFlooded()) return false;
	const std::string text = locStrings().translated_at_offset(0xb298);
	if (_sviewOn) {
		_sview.game_message(text, 0xFFFF0000, scriptEnv());
		_sview.play_global("INVALID_ORDER", scriptCallbacks());
	}
	if (_headless && _game) std::printf("frame %d: message: %s\n", _game->frame, text.c_str());
	return true;
}

// LeaderOut::issue_chat: 1 all, 2 allies, 3 enemies; 0 "Chat" = the leaders whose chat state is 1 (custom), allies
// when none is (audience 4 + mask in the port's command).
const MapRenderer::TauntEntry* MapRenderer::taunt(int index) {
	if (!_tauntsLoaded && _files) {
		_tauntsLoaded = true;
		try {
			// ron::XmlElement keeps no text content: the TAUNT blocks are scanned directly (attributes + STRING).
			const std::string x = ron::read_localised(*_files, "sound.xml", ron::current_language());
			auto attr = [](const std::string& tag, const char* key) {
				const std::string k = std::string(key) + "=\"";
				const size_t i = tag.find(k);
				if (i == std::string::npos) return std::string();
				const size_t j = tag.find('"', i + k.size());
				return tag.substr(i + k.size(), j == std::string::npos ? std::string::npos : j - i - k.size());
			};
			for (size_t at = x.find("<TAUNT "); at != std::string::npos; at = x.find("<TAUNT ", at + 1)) {
				const size_t te = x.find('>', at), end = x.find("</TAUNT>", at);
				if (te == std::string::npos) break;
				const std::string tag = x.substr(at, te - at);
				TauntEntry e;
				e.index = std::atoi(attr(tag, "index").c_str());
				e.id = attr(tag, "id");
				e.file = attr(tag, "file");
				const size_t s0 = x.find("<STRING>", te);
				if (s0 != std::string::npos && (end == std::string::npos || s0 < end)) {
					const size_t s1 = x.find("</STRING>", s0);
					if (s1 != std::string::npos) e.text = x.substr(s0 + 8, s1 - s0 - 8);
					for (const auto& [ent, ch] : {std::pair<const char*, const char*>{"&apos;", "'"}, {"&quot;", "\""},
					                              {"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}})
						for (size_t i = e.text.find(ent); i != std::string::npos; i = e.text.find(ent, i + 1))
							e.text.replace(i, std::strlen(ent), ch);
				}
				_taunts.push_back(std::move(e));
			}
		} catch (const std::exception&) {
		}
	}
	for (const TauntEntry& e : _taunts)  // Taunts::id_to_index: the first entry with that number
		if (e.index == index) return &e;
	return nullptr;
}

void MapRenderer::playTaunt(int index) {
	const TauntEntry* e = taunt(index);
	if (!e || !_audio || !opt::on("allow_taunts")) return;
	const std::string f = _files->resolve(ron::normalize_game_path(e->file));
	if (!f.empty()) _audio->play_effect(f, float(opt::get("taunt_volume")) / 255.f);
}

void MapRenderer::sendChat(int audience) {
	if (!_game) return;
	std::string t = _chatText;
	_chatText.clear();
	if (chatFloodedMessage()) return;  // before the empty-text test, as the original
	int32_t mask = 0;
	if (audience == 0) {
		for (int i = 0; i < 8; i++) {
			if (_chatState[i] == 1) mask |= 1 << i;
		}
		audience = mask ? 4 : 2;
	} else if (audience == 4 && _diploWhom >= 0) {
		mask = 1 << _diploWhom;  // the negotiation window's "Chat": to that leader
	}
	// LeaderOut::issue_chat: Taunts::check_for_order (the leading number's TAUNT id -> the AI request), then a text of
	// at most 3 characters that is a taunt number becomes loc 0xb2ac "(Taunt $NUMBER0) $STRING0" and is heard.
	int request = -1, number = 0;
	{
		const size_t a = t.find_first_not_of(' ');
		const std::string body = a == std::string::npos ? std::string() : t.substr(a, t.find_last_not_of(' ') - a + 1);
		const TauntEntry* e = taunt(std::atoi(body.c_str()));
		if (e && !e->id.empty()) request = ron::sim::taunt_request_of(e->id);
		const bool digits = !body.empty() && body.size() < 4 && body.find_first_not_of("0123456789") == std::string::npos;
		number = digits ? std::atoi(body.c_str()) : 0;
		if (number != 0) {
			if (const TauntEntry* n = taunt(number)) {
				std::string line = locStrings().translated_at_offset(0xb2ac);
				auto put = [&](const std::string& k, const std::string& v) {
					const size_t i = line.find(k);
					if (i != std::string::npos) line.replace(i, k.size(), v);
				};
				put("$NUMBER0", std::to_string(number));
				put("$STRING0", n->text);
				t = line;
			}
		}
	}
	issueAs_block(localPlayer(), [&]() -> bool {
		if (!_cm.issue_chat(t, audience, request, number)) return false;
		_cm.set_last_chat_mask(mask);
		return true;
	});
}

void MapRenderer::openChat(int audience) {
	_chatOpen = true, _chatAudience = audience, _chatText.clear();
	if (host) host->text_input(true);
}

// ChatBox::on_redraw: the entry line above the bottom bar, "To Allies: " / "To All: " / "To Enemies: " and the text.
void MapRenderer::drawChat() {
	if (!_chatOpen) return;
	const ron::StringTables& loc = locStrings();
	// ChatBox::exec: loc 0x13c4 "Chat All: ", 0x13ec "Chat Allies: ", 0x1400 "Chat Enemies: ".
	static const uint32_t kTo[4] = {0x13ec, 0x13c4, 0x13ec, 0x1400};
	const std::string label = loc.translated_at_offset(kTo[std::clamp(_chatAudience, 0, 3)]);
	const int f = _ui.font_tag("message_size");
	const int w = std::min(_uiW - 40, 640), h = 28;
	const int x = (_uiW - w) / 2, y = (hudVisible() ? _hud.bar_top() : _uiH) - h - 60;
	_ui.next_layer();
	_ui.fill(float(x), float(y), float(w), float(h), 0xC0000000);
	_ui.next_layer();
	const std::string caret = (int(_timeMs / 500) % 2) ? "_" : " ";
	_ui.text(f, label + " " + _chatText + caret, float(x + 8), float(y + 6), 0xFFFFFFFF, 0xFF000000);
	_ui.next_layer();
}

void MapRenderer::handleKey(const KeyEvent& event) {
	_keyMods = event.modifierFlags;  // Options::exec reads GetKeyState(CONTROL / SHIFT / MENU)
	if (_editor && !_gameMenu && event.down) {
		if (_edAsk) {
			editorAskKey(event);
			return;
		}
		if (editorKey(event)) return;
	}
	if (_chatOpen && !_gameMenu) {
		if (event.keyCode == 53) _chatOpen = false;  // Esc: cancel
		else if (event.keyCode == 36 || event.keyCode == 76) {  // Return: send
			_chatOpen = false;
			sendChat(_chatAudience == 0 ? 2 : _chatAudience);
		} else if (event.keyCode == 51 && !_chatText.empty()) {  // Backspace: one UTF-8 character
			size_t n = _chatText.size() - 1;
			while (n > 0 && (static_cast<unsigned char>(_chatText[n]) & 0xC0) == 0x80) n--;
			_chatText.resize(n);
		}
		if (!_chatOpen && host) host->text_input(false);
		return;
	}
	if (_pingPick && event.keyCode == 53) {
		_pingPick = false, _pingPath.clear();
		if (_sviewOn) _sview.set_instructions(""), _sview.set_ping_preview({}, 0);
		return;
	}
	if (_gameMenu) {
		gameMenuKey(event);
		return;
	}
	if (_diploOn) {
		// The chat EDITBOX has the focus: Return sends ("Chat", the custom audience), Backspace edits, Esc closes.
		if (event.keyCode == 53) _diploOn = false, _diploWhom = -1, _chatText.clear();
		else if ((event.keyCode == 36 || event.keyCode == 76) && !_chatText.empty()) sendChat(_diploWhom >= 0 ? 4 : 0);
		else if (event.keyCode == 51 && !_chatText.empty()) {
			size_t n = _chatText.size() - 1;
			while (n > 0 && (static_cast<unsigned char>(_chatText[n]) & 0xC0) == 0x80) n--;
			_chatText.resize(n);
		}
		return;
	}
	if (event.keyCode == 109 && !_inPopup) {  // F10: the game menu
		openGameMenu(1);
		return;
	}
	if (handleGroupKey(event)) {
		_playerSpeed[kHotkeys]++;
		updateTitle();
		return;
	}
	if (_inPopup) {  // BasePop: Return takes the first (accept) button; other keys wait for a click
		if (event.keyCode == 36 || event.keyCode == 76) _popupResult = 0;
		return;
	}
	if (g_ctw && _ctwWin.key(event.keyCode)) return;
	if (_sviewOn && _sview.goal_dialog_open() && (event.keyCode == 53 || event.keyCode == 36)) {  // Esc / Return close
		_sview.close_goal_dialog();
		return;
	}
	const ron::sim::ScriptPresentation* sp = pres();
	const bool scroll_locked = sp && (sp->scroll_lock_flags & 1), zoom_locked = sp && (sp->zoom_lock_flags & 1);
	if (event.keyCode == 53 && (_placeType >= 0 || _targeting >= 0 || _buildPage >= 0)) {  // Escape: cancel the mode
		_placeType = -1, _targeting = -1, _buildPage = -1;
		return;
	}
	if (handleHotkey(event)) {
		_playerSpeed[kHotkeys]++;
		updateTitle();
		return;
	}
	const uint32_t c = event.ch;
	const float step = 120;
	const bool dbg = (event.modifierFlags & NSEventModifierFlagControl) && (event.modifierFlags & NSEventModifierFlagOption);
	switch (c) {
		case NSRightArrowFunctionKey: if (!scroll_locked) scrollByPixelsX_y(step, 0); break;
		case NSLeftArrowFunctionKey: if (!scroll_locked) scrollByPixelsX_y(-step, 0); break;
		case NSUpArrowFunctionKey: if (!scroll_locked) scrollByPixelsX_y(0, step); break;
		case NSDownArrowFunctionKey: if (!scroll_locked) scrollByPixelsX_y(0, -step); break;
		case 'b': case 'B': if (dbg) _bloom = !_bloom; break;  // debug: Ctrl+Alt+B
		case 27:  // Escape: clear the selection, else the game menu
			if (_selected.empty() && _selectedBuilds.empty() && !(_sviewOn && _sview.modal())) openGameMenu(1);
			_selected.clear(), _selectedBuilds.clear();
			break;
		case 'f': case 'F': if (dbg) _fogOn = !_fogOn; break;  // debug: Ctrl+Alt+F
		default: break;
	}
	updateTitle();
}

void MapRenderer::updateTitle() {
	if (!host) return;
	std::string t = strf("%s  —  zoom %d  (%.0f, %.0f)%s", _title.c_str(), _zoom, _lookAt.x, _lookAt.y, _bloom ? "  [bloom]" : "");
	if (!_selected.empty()) t += strf("  —  %zu selected", _selected.size());
	if (_game) t += strf("  —  frame %d%s%s", _game->frame, _paused ? " (paused)" : "", _playback ? "  [playback]" : "");
	if (g_lan) {
		const std::string st = g_lan->failed() ? "LAN: " + g_lan->error()
		                     : g_lan->desync() ? strf("LAN: DESYNC at frame %d", g_lan->desync_frame())
		                     : _netWaiting ? std::string("LAN: waiting for players…") : strf("LAN: %d players", g_lan->peers());
		t += "  —  " + st;
	}
	if (host) host->set_title(t);
}

void MapRenderer::renderInto(int w, int h, const rg::Output& output) {
	_drawW = double(w), _drawH = double(h);
	_targets.ensure(w, h);
	buildFigures();
	updateFog();
	_targets.begin_scene(0.02f, 0.05f, 0.12f, 1);
	rg::Encoder enc(&_states);

	rg::SceneUniforms scene{};
	// Nuke::draw's Camera::set_loc_adjust: the view shakes while a blast's t is past 0.3 (strongest at 0.65).
	simd_float3 shake = simd_make_float3(0, 0, 0);
	if (_game)
		for (const NukeImpact& n : _nukeImpacts) {
			const float t = float(_game->frame - n.frame) / float(ron::sim::kNukeFrames);
			if (t < 0.3f || t > 1.0f) continue;
			float k = (t - 0.3f) / 0.7f;
			if (k >= 0.5f) k = 1.0f - k;
			const float amp = t * 500.0f * (2 * k) * (2 * k) * 4.0f * 0.1f, ph = t * 500.0f;
			shake += kRight * (std::sin(ph) * amp) + kUp * (std::cos(ph) * amp);
		}
	camera_matrices(_lookAt + shake, units_per_pixel(_zoom, float(w)), float(w), float(h), scene.view, scene.proj);
	scene.light_dir = simd_make_float4(ron::kSunDir[0], ron::kSunDir[1], ron::kSunDir[2], 0);
	scene.ambient_light = simd_make_float4(_lighting.ambient_light[0], _lighting.ambient_light[1], _lighting.ambient_light[2], 1);
	// Terrain pass: the Sun carries the tileset's diffuse light (prep_terrain_lighting).
	scene.light_diffuse = simd_make_float4(_terrainLight[0], _terrainLight[1], _terrainLight[2], 1);
	enc.scene(scene);
	(void)0;

	// The camera basis is mirrored relative to a right-handed view (the original's world is left-handed). Together with
	// the terrain's index order, CULL CCW then removes back faces exactly as in the original: no flip needed.
	const bool flip = false;
	// Ocean floor sheet: covers the faded-out shelf and deep land under the sea. The original draws it right after the
	// land, where faded land (still writing depth) between z = -52 and -101 would show the black clear colour as a dark
	// rim along every coast (docs/water-spec.md 2.5, unconfirmed). Drawing it first lets that land fade over the floor
	// instead; revisit once compared with an in-game screenshot.
	if (_floorVB && !debug_skip("floor")) {
		static const ron::RenderState floor_rs = floor_state();
		rg::DrawUniforms fu = rg::draw_uniforms(floor_rs, matrix_identity_float4x4);
		enc.bind(floor_rs, rg::VertexKind::Colored2, false, flip);
		enc.vertex_buffer(_floorVB, 0);
		enc.draw_uniforms(fu);
		(void)0;
		enc.texture(0, _floorTex);
		enc.texture(1, _floorTex);
		enc.draw_indexed(rg::kTriangles, int(_mesh.floor_indices.size()), _floorIB, 0, rg::kIndexU32);
	}
	rg::DrawUniforms du = rg::draw_uniforms(_landState, matrix_identity_float4x4);
	enc.bind(_landState, rg::VertexKind::Colored, false, flip);
	enc.vertex_buffer(_landVB, 0);
	enc.draw_uniforms(du);
	(void)0;
	for (size_t i = 0; i < _bucketIB.size() && !debug_skip("land"); i++) {
		enc.texture(0, _bucketTex[i]);
		enc.draw_indexed(rg::kTriangles, int(_mesh.buckets[i].indices.size()), _bucketIB[i], 0, rg::kIndexU32);
	}
	// Transitions (after land, before objects): ground texture on stage 0, mask on stage 1 with UV1.
	static const ron::RenderState trans_rs = transition_state(), sandy_rs = coral_state(false), coral_rs = coral_state(true);
	for (const TransitionDraw& t : _transitions) {
		// Ocean overlays (CoralSandy + CoralTrans, no depth test) come out as hard turquoise bands over deep water rather
		// than the faint fringe the spec expects (docs/water-spec.md 2.6), so they are off unless RON_CORAL=1.
		if (t.ocean && !getenv("RON_CORAL")) continue;
		if (debug_skip(t.ocean ? "coral" : "trans")) continue;
		const int passes = t.ocean && _coral ? 2 : 1;
		for (int pass = 0; pass < passes; pass++) {
			const ron::RenderState& rs = !t.ocean ? trans_rs : pass == 0 ? sandy_rs : coral_rs;
			rg::DrawUniforms tu = rg::draw_uniforms(rs, matrix_identity_float4x4);
			enc.bind(rs, rg::VertexKind::Colored2, false, flip);
			enc.vertex_buffer(t.vb, 0);
			enc.draw_uniforms(tu);
			(void)0;
			enc.texture(0, (pass == 0 ? t.texture : _coral));
			enc.texture(1, t.mask);
			enc.draw_indexed(rg::kTriangles, int(t.count), t.ib, 0, rg::kIndexU32);
		}
	}
	// River troughs, mountains (two draws per range), snowcaps, then doobers (terrain-dressing-spec section 6).
	static const ron::RenderState mtn_rs = mountain_state(), snow_rs = snowcap_state(), trough_rs = trough_state();
	auto draw_mesh = [&](const ron::RenderState& rs, rg::VertexKind kind, const MeshDraw& m, rg::TexRef t0, rg::TexRef t1) {
		rg::DrawUniforms du = rg::draw_uniforms(rs, matrix_identity_float4x4);
		enc.bind(rs, kind, false, flip);
		enc.vertex_buffer(m.vb, 0);
		enc.draw_uniforms(du);
		(void)0;
		enc.texture(0, t0);
		enc.texture(1, (t1 ?: t0));
		enc.draw_indexed(rg::kTriangles, int(m.count), m.ib, 0, rg::kIndexU32);
	};
	// Farm ground (render_weathering(0, 3): the pigfarm and wheatfarm underlays), before roads and river troughs.
	for (int k = 1; k >= 0; k--) {
		if (_farmUnderlays[k].vb) draw_mesh(snow_rs, rg::VertexKind::Colored2, _farmUnderlays[k], _farmUnderlays[k].tex0, _farmUnderlays[k].tex1);
	}
	for (const MeshDraw& m : _troughDraws) draw_mesh(trough_rs, rg::VertexKind::Colored, m, m.tex0, nullptr);
	for (const MeshDraw& m : _mountainDraws) {
		draw_mesh(mtn_rs, rg::VertexKind::Colored2, m, m.tex0, m.tex1);
		draw_mesh(mtn_rs, rg::VertexKind::Colored2, m, m.tex0b, m.tex1b);
	}
	if (_snowcapDraw.vb) draw_mesh(snow_rs, rg::VertexKind::Colored2, _snowcapDraw, _snowcapDraw.tex0, _snowcapDraw.tex1);
	// Object pass onward (objects, water): the Sun at full white (prep_unit_lighting).
	scene.light_diffuse = simd_make_float4(1, 1, 1, 1);
	enc.scene(scene);
	(void)0;
	static const ron::RenderState& doober_rs = *ron::find_render_state("Doober Blend");
	for (const MeshDraw& m : _dooberDraws) draw_mesh(doober_rs, rg::VertexKind::Colored, m, m.tex0, nullptr);
	scene.light_diffuse = simd_make_float4(1, 1, 1, 1);
	enc.scene(scene);
	(void)0;
	encodeFootprint(enc);
	encodeBuildings(enc);
	encodeNukeUnderlays(enc);
	encodeGoods(enc);
	encodeUnits(enc);
	encodeNukes(enc);
	if (_treeVB) {
		rg::DrawUniforms tu = rg::draw_uniforms(_treeState, matrix_identity_float4x4);
		tu.diffuse = simd_make_float4(0.5f, 0.5f, 0.5f, 1);
		enc.bind(_treeState, rg::VertexKind::Colored, false, flip);
		enc.vertex_buffer(_treeVB, 0);
		enc.draw_uniforms(tu);
		(void)0;
		for (int i = 0; i < ron::kTreeSlots; i++) {
			if (!_treeIB[i]) continue;
			enc.texture(0, _treeTex[i]);
			enc.draw_indexed(rg::kTriangles, int(_treeCount[i]), _treeIB[i], 0, rg::kIndexU32);
		}
	}
	encodeWheat(enc);
	if (_waterIB && !debug_skip("water")) {
		rg::DrawUniforms wu = rg::draw_uniforms(_waterState, matrix_identity_float4x4);
		wu.mat_ambient = simd_make_float4(0.2f, 0.2f, 0.2f, 1);  // the water material (TerrainOut::one_time_init)
		wu.mat_diffuse = simd_make_float4(1, 1, 1.5f, 1);
		enc.bind(_waterState, rg::VertexKind::Colored, false, flip);
		enc.vertex_buffer(_waterVB, 0);
		enc.draw_uniforms(wu);
		(void)0;
		enc.texture(0, _white);
		enc.draw_indexed(rg::kTriangles, int(_mesh.water_indices.size()), _waterIB, 0, rg::kIndexU32);
	}
	if (_riverWaterDraw.vb) {  // the faint river sheen, after the sea water
		static const ron::RenderState river_rs = river_water_state();
		draw_mesh(river_rs, rg::VertexKind::Colored2, _riverWaterDraw, _riverWaterDraw.tex0, _riverWaterDraw.tex1);
	}
	// Fog of war last, so it also covers water (the original draws it before objects and water, terrain-spec B6).
	encodeFog(enc);
	

	_post.encode(_targets.hdr(), w, h, output, rg::tonemap_params(ron::ToneMapSettings{}), _bloom);

	// Post-tonemap overlays (Scene::render step 10): selection circles and health bars (no depth buffer).
	rg::begin_overlay(output, w, h);
	rg::Encoder oe(&_overlayStates);
	oe.scene(scene);
	encodeSelection(oe);
	encodeAnnounce(oe);
	encodeHealthBars(oe);
	// The interface (Window::update_screen + IFaceRenderManager::flush_all + FontFamily::flush_fonts), after the overlays.
	encodeHud_width_height(oe, size_t(w), size_t(h));
}

void MapRenderer::drawFrame(int dw, int dh) {
	_headless = false;
	const double now = now_seconds(), before = _timeMs;
	if (_lastFrame > 0) _timeMs += std::min(0.1, now - _lastFrame) * 1000.0;
	_lastFrame = now;
	advanceFarmsTo(_farmFrame + uint32_t(_timeMs * 0.015) - uint32_t(before * 0.015));  // 15 simulation frames a second
	if (_ctwPointerPending && !_ctwWin.modal() && g_ctw && _game) {
		_ctwPointerPending = false;
		_ctwWin.showBattlePointer(*g_ctw, *_game, localPlayer());
	}
	const bool modal = _inPopup || (_sviewOn && _sview.goal_dialog_open()) || _gameMenu != 0 || (g_ctw && _ctwWin.modal());
	// The game is over for the local player: after the notice has played, offer the way back (ENDGAMEWIN's role).
	if (_sviewOn && _sview.game_is_over() && !_overOffered) {
		if (_overMs < 0) _overMs = _timeMs;
		if (_timeMs - _overMs > 5000 && !_inPopup && !_gameMenu) {
			_overOffered = true;
			openGameMenu(2);
		}
	}
	if (_game && !_paused && !modal) {
		_simMs += _timeMs - before;
		const double fms = simFrameMs();
		int steps = int(_simMs / fms);
		if (steps > 4) {  // fell behind (a stall): drop the backlog rather than fast-forwarding
			_simMs = std::fmod(_simMs, fms);
			steps = 4;
		} else {
			_simMs -= steps * fms;
		}
		stepSimulation(steps);
		if ((steps && (_game->frame % 15) == 0) || (g_lan && (int(_timeMs) / 500) != (int(before) / 500))) updateTitle();
	}
	if (!_inPopup) cameraStep(_timeMs - before);
	if (_audio) _audio->update(_timeMs);
	edgeScroll(_timeMs - before);
	renderInto(dw, dh, rg::window_output());
}

// Unattended farm growth, one Farms::inc_time per simulation frame (15 per second).
void MapRenderer::advanceFarmsTo(uint32_t frame) {
	if (_game) return;  // the simulation grows its farms (Farms::inc_time); syncSimFarms copies the state
	for (; _farmFrame < frame; _farmFrame++) ron::farms_inc_time(_farms, _farmSeed);
}

void MapRenderer::testCtwCloseObjectives() {
	while (_ctwWin.key(36)) {
	}
	if (_ctwPointerPending && g_ctw && _game) {
		_ctwPointerPending = false;
		_ctwWin.showBattlePointer(*g_ctw, *_game, localPlayer());
	}
}

bool MapRenderer::snapshotTo_width_height_scale(const std::string& path, int w, int h, float scale) {
	rg::RenderTarget out;
	out.ensure(w, h);
	_uiScale = scale > 0 ? scale : 1;  // UI pixels drawn at `scale` snapshot pixels (1: the original's screen pixels)
	renderInto(w, h, out.output());
	const std::vector<uint8_t> px = out.read();
	if (!rg::write_png_rgba(path, w, h, px.data())) {
		std::fprintf(stderr, "could not write %s\n", path.c_str());
		return false;
	}
	std::printf("wrote %s (%dx%d, zoom %d)\n", path.c_str(), w, h, _zoom);
	return true;
}

// ---------------------------------------------------------------- interface (docs/ui-port.md)

// The drawable size of the frame being rendered (the window's drawable, or the snapshot target).
Sz MapRenderer::drawSize() {
	if (_drawW > 0 && _drawH > 0) return Sz(_drawW, _drawH);
	int w = 1280, h = 800;
	if (host) return host->drawable_size();
	return Sz(w, h);
}

// WorldMapBackground::render @008cfc40: the map drawn once, top-down (yaw 0, ortho over [0,W] x [0,H]), into a 256 x 256
// texture: terrain and water, then the trees as flat tree_minimap_color (0x425542) squares. Rivers, mountain tints and
// the ocean gradient quad are not drawn yet.
void MapRenderer::renderMinimapBackground() {
	if (!_hudOn || _bucketIB.empty()) return;
	const size_t S = 256;
	rg::RenderTarget target;
	target.ensure(int(S), int(S), true);
	rg::StateCache cache;
	std::string err;
	if (!cache.init(err)) return;
	target.begin(0, 0, 0, 1);
	rg::Encoder enc(&cache);
	rg::SceneUniforms scene{};
	scene.view = matrix_identity_float4x4;
	const float W = _mesh.width, H = _mesh.height;
	// Texture row 0 is the map's top: Metal targets keep row 0 at the top; GL targets at the bottom (kTargetFlipY).
	const float fy = rg::kTargetFlipY ? 1.0f : -1.0f;
	scene.proj = simd_matrix(simd_make_float4(2 / W, 0, 0, 0), simd_make_float4(0, fy * 2 / H, 0, 0), simd_make_float4(0, 0, -1.0f / 20000, 0),
	                         simd_make_float4(-1, -fy, 0.5f, 1));
	scene.light_dir = simd_make_float4(ron::kSunDir[0], ron::kSunDir[1], ron::kSunDir[2], 0);
	scene.ambient_light = simd_make_float4(_lighting.ambient_light[0], _lighting.ambient_light[1], _lighting.ambient_light[2], 1);
	scene.light_diffuse = simd_make_float4(_terrainLight[0], _terrainLight[1], _terrainLight[2], 1);
	enc.scene(scene);
	(void)0;
	rg::DrawUniforms du = rg::draw_uniforms(_landState, matrix_identity_float4x4);
	enc.bind(_landState, rg::VertexKind::Colored, true);
	enc.no_cull();
	enc.vertex_buffer(_landVB, 0);
	enc.draw_uniforms(du);
	(void)0;
	for (size_t i = 0; i < _bucketIB.size(); i++) {
		enc.texture(0, _bucketTex[i]);
		enc.draw_indexed(rg::kTriangles, int(_mesh.buckets[i].indices.size()), _bucketIB[i], 0, rg::kIndexU32);
	}
	if (_waterIB) {
		rg::DrawUniforms wu = rg::draw_uniforms(_waterState, matrix_identity_float4x4);
		wu.mat_ambient = simd_make_float4(0.2f, 0.2f, 0.2f, 1);
		wu.mat_diffuse = simd_make_float4(1, 1, 1.5f, 1);
		enc.bind(_waterState, rg::VertexKind::Colored, true);
		enc.no_cull();
		enc.vertex_buffer(_waterVB, 0);
		enc.draw_uniforms(wu);
		(void)0;
		enc.texture(0, _white);
		enc.draw_indexed(rg::kTriangles, int(_mesh.water_indices.size()), _waterIB, 0, rg::kIndexU32);
	}
	if (!_treeXY.empty()) {
		ron::RenderState rs = *ron::find_render_state("Circle Blend");
		rs.enables = 0;  // opaque, no depth test
		std::vector<ron::ColorVertex> v;
		const float r = std::max(W, H) / 256.0f * 0.75f;
		for (const simd_float2& t : _treeXY) {
			auto p = [&](float dx, float dy) { return ron::ColorVertex{t.x + dx, t.y + dy, 5000, 0, 0, 1, 0, 0, 0x42, 0x55, 0x42, 255}; };
			const ron::ColorVertex q[6] = {p(-r, -r), p(r, -r), p(-r, r), p(-r, r), p(r, -r), p(r, r)};
			v.insert(v.end(), q, q + 6);
		}
		rg::DrawUniforms tu = rg::draw_uniforms(rs, matrix_identity_float4x4);
		enc.bind(rs, rg::VertexKind::Colored, true);
		enc.no_cull();
		rg::BufRef vb = rg::make_buffer(v.data(), v.size() * sizeof(ron::ColorVertex));
		enc.vertex_buffer(vb, 0);
		enc.draw_uniforms(tu);
		(void)0;
		enc.texture(0, _white);
		enc.draw(rg::kTriangles, int(0), int(v.size()));
	}
	target.read();  // finish the GPU work before the texture is sampled (Metal); no-op cost for a 256 x 256 target
	_miniBG = target.color();
	_ui.set_texture("MINIMAP_BG", _miniBG, int(S), int(S));
}

// The minimap territory (render_borders @8cc490, WorldMapFog::fill_colors_who @8d1070): one texel per half-wcoord in
// the owner's border colour, alpha 0x50 inside, 0xC8 on edges (an 8-neighbour unowned or not allied), 0 unowned.
void MapRenderer::updateMinimapTerritory() {
	if (!_game || _fog.fxs <= 0) return;
	const ron::sim::World& w = _game->world;
	const int xs = w.xs, ys = w.ys;
	if (xs <= 0 || ys <= 0 || _fog.fxs != 2 * xs || _fog.fys != 2 * ys) return;
	std::vector<int8_t> own(size_t(xs) * size_t(ys), -1);
	for (int y = 0; y < ys; y++)
		for (int x = 0; x < xs; x++) {
			const int who = w.w(x, y).who;
			own[size_t(y) * size_t(xs) + size_t(x)] = int8_t(who >= 0 && who < 8 ? who : -1);
		}
	// Re-colour when the owners, the relation-colours pref or the tab (edges only) change.
	own.push_back(int8_t(_relationColors)), own.push_back(int8_t(_statShown ? _statMode : -1));
	if (_miniTerritory && own == _miniTerritoryOwners) return;
	_miniTerritoryOwners = own;
	if (!_miniTerritory) {
		_miniTerritory = rg::make_rgba(_fog.fxs, _fog.fys, nullptr);
		_ui.set_texture("MINIMAP_TERRITORY", _miniTerritory, _fog.fxs, _fog.fys);
	}
	// TeamColor::get_border slot colours (ui-spec 6.6).
	static const uint8_t kSlot[8][3] = {{255, 0, 0}, {0, 0, 255}, {188, 0, 250}, {0, 255, 0},
	                                    {255, 255, 0}, {0, 255, 255}, {255, 255, 255}, {255, 128, 0}};
	auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= xs || y >= ys ? -1 : int(own[size_t(y) * size_t(xs) + size_t(x)]); };
	std::vector<uint8_t> rgba(size_t(_fog.fxs) * size_t(_fog.fys) * 4, 0);
	for (int y = 0; y < ys; y++)
		for (int x = 0; x < xs; x++) {
			const int who = at(x, y);
			if (who < 0) continue;
			bool edge = false;
			for (int dy = -1; dy <= 1 && !edge; dy++)
				for (int dx = -1; dx <= 1 && !edge; dx++) {
					const int n = at(x + dx, y + dy);
					edge = n < 0 || (n != who && !(ron::sim::is_ally(*_game, n, who) && ron::sim::is_ally(*_game, who, n)));
				}
			const int slot = std::clamp(_game->leaders[size_t(who)].color, 0, 7);
			uint8_t c[3] = {kSlot[slot][0], kSlot[slot][1], kSlot[slot][2]};
			if (_relationColors) minimapColor_rgb(who, slot, c);
			// Alpha test ref 100 (edges only) on a tab other than Normal while the stats panel shows.
			const uint8_t a = edge ? 0xC8 : (_statShown && _statMode != 0 ? 0 : 0x50);
			for (int sy = 0; sy < 2; sy++)
				for (int sx = 0; sx < 2; sx++) {
					uint8_t* p = &rgba[(size_t(2 * y + sy) * size_t(_fog.fxs) + size_t(2 * x + sx)) * 4];
					p[0] = c[0], p[1] = c[1], p[2] = c[2], p[3] = a;
				}
		}
	rg::update_texture(_miniTerritory, 0, 0, _fog.fxs, _fog.fys, rgba.data());
}

// TeamColor with the relation-colours pref (0x100): self BLUE, ally CYAN, enemy RED, neutral WHITE.
void MapRenderer::minimapColor_rgb(int who, int slot, uint8_t rgb[3]) {
	(void)slot;
	const int me = localPlayer();
	if (!_game || !_relationColors || me < 0) return;
	if (who == me) rgb[0] = 0, rgb[1] = 0, rgb[2] = 255;
	else if (ron::sim::is_ally(*_game, me, who)) rgb[0] = 0, rgb[1] = 255, rgb[2] = 255;
	else if (ron::sim::is_enemy(*_game, me, who)) rgb[0] = 255, rgb[1] = 0, rgb[2] = 0;
	else rgb[0] = rgb[1] = rgb[2] = 255;
}

// WorldMapFog::fill_colors_fog @8d1420: luminance 0xff (visible), 0x80 (seen), 0x50 (explored), 0 (unexplored).
void MapRenderer::updateMinimapFog() {
	if (!_fogUploaded || _fogLevels.empty() || _fog.fxs <= 0) return;
	if (_miniFog && _miniFogLevels == _fogLevels) return;
	_miniFogLevels = _fogLevels;
	if (!_miniFog) {
		_miniFog = rg::make_rgba(_fog.fxs, _fog.fys, nullptr);
		_ui.set_texture("MINIMAP_FOG", _miniFog, _fog.fxs, _fog.fys);
	}
	static const uint8_t lum[4] = {0, 0x50, 0x80, 0xff};
	std::vector<uint8_t> rgba(_miniFogLevels.size() * 4);
	for (size_t i = 0; i < _miniFogLevels.size(); i++) {
		const uint8_t l = lum[std::min<uint8_t>(_miniFogLevels[i], 3)];
		rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = l;
		rgba[i * 4 + 3] = 255;
	}
	rg::update_texture(_miniFog, 0, 0, _fog.fxs, _fog.fys, rgba.data());
}

// The building_graphics.xml graphic of a building type for leader `who` (nation build style, age), as the scenario
// resolver picks it; "" for farms and graphics without a sprite.
std::string MapRenderer::buildingGraphicForType_who(int32_t type, int32_t who) {
	if (!_game || !_simRules || who < 0 || who >= int32_t(_game->leaders.size())) return std::string();
	const std::string graph = ron::sim::to_utf8(_game->type(type).graph_name);
	if (graph.empty() || graph == "FARM") return std::string();
	const ron::sim::Leader& L = _game->leaders[size_t(who)];
	int bc = 0, backup = 0;
	if (L.tribe >= 0 && size_t(L.tribe) < _simRules->tribes.size()) {
		bc = _simRules->tribes[size_t(L.tribe)].build_continent;
		backup = _simRules->tribes[size_t(L.tribe)].backup_build_continent;
	}
	const ron::BuildGraphic* g = _builds.find_variant(graph, ron::build_style_name(bc), L.age, ron::build_style_name(backup));
	return g && !g->texture.empty() ? g->name : std::string();
}

// Keep scenario artwork until the building changes type or its owner advances.
// Refresh in place to preserve selection, position and painter's order.
void MapRenderer::syncSimBuildings() {
	if (!_game) return;
	std::map<std::pair<int32_t, int32_t>, const ron::sim::BuildView*> alive;
	for (const ron::sim::BuildView& b : _curView.builds) {
		if (b.alive) alive[{b.who, b.o}] = &b;
	}
	_placed.erase(std::remove_if(_placed.begin(), _placed.end(),
	                             [&](const PlacedBuilding& p) { return p.who >= 0 && !alive.count({p.who, p.o}); }),
	              _placed.end());
	std::set<std::pair<int32_t, int32_t>> have;
	for (PlacedBuilding& p : _placed) {
		if (p.who < 0) continue;
		have.insert({p.who, p.o});
		const auto& b = *alive.at({p.who, p.o});
		const int age = _game->leaders[size_t(p.who)].age;
		if (p.sim_type == b.type && p.sim_age == age) continue;
		if (p.sim_type >= 0) {
			// A remembered building must not reveal an upgrade through fog.
			if (_fogOn && p.who != localPlayer() && !(b.now_seen_by & (1u << (localPlayer() & 7)))) continue;
			const std::string g = buildingGraphicForType_who(b.type, b.who);
			if (!g.empty() && g != p.name) {
				if (BuildAsset* asset = buildAsset(g)) {
					p.name = g;
					p.asset = asset;
				}
			}
		}
		p.sim_type = b.type;
		p.sim_age = age;
	}
	for (const ron::sim::BuildView& b : _curView.builds) {
		if (!b.alive || have.count({b.who, b.o})) continue;
		// Farms have no building sprite, but picking, selection and worker orders use the same placement list.
		if (ron::sim::type_is(_game->type(b.type), ron::sim::ptype::kFarm)) {
			_placed.push_back({"FARM", float(b.x), float(b.y), b.color, nullptr, b.who, b.o, b.type, _game->leaders[size_t(b.who)].age});
			continue;
		}
		const std::string g = buildingGraphicForType_who(b.type, b.who);
		if (g.empty() || !placeBuilding_x_y_team(g, float(b.x), float(b.y), b.color)) continue;
		for (PlacedBuilding& p : _placed) {
			if (p.who < 0 && p.x == float(b.x) && p.y == float(b.y) && p.name == g) {
				p.who = b.who, p.o = b.o;
				p.sim_type = b.type;
				p.sim_age = _game->leaders[size_t(b.who)].age;
				break;
			}
		}
	}
	// Selected buildings that no longer exist leave the selection.
	_selectedBuilds.erase(std::remove_if(_selectedBuilds.begin(), _selectedBuilds.end(), [&](const auto& k) { return !alive.count(k); }),
	                      _selectedBuilds.end());
	followTransports();
}

// SpellType::cast_transport / Object::eject_contents switch the console selection between a unit and its transport
// barge: a selected unit that boarded is replaced by the barge; a selected barge that unloaded by its cargo.
void MapRenderer::followTransports() {
	if (!_game || _selected.empty()) return;
	bool changed = false;
	std::vector<std::pair<int, int>> next;
	auto add = [&](int who, int o) {
		if (std::find(next.begin(), next.end(), std::make_pair(who, o)) == next.end()) next.push_back({who, o});
	};
	for (const auto& [who, o] : _selected) {
		const ron::sim::Unit* u = _game->unit(who, o);
		if (u && u->alive() && !u->on_map()) {
			const ron::sim::Unit* c = _game->unit(u->inside_up_who, u->inside_up);
			if (c && c->alive() && c->on_map()) {
				_boatCargo[{c->who, c->o}].push_back(o);
				add(c->who, c->o);
				changed = true;
				continue;
			}
		}
		auto it = _boatCargo.find({who, o});
		if (it != _boatCargo.end() && !(u && u->alive() && u->inside_down >= 0)) {
			for (int co : it->second) {
				const ron::sim::Unit* cu = _game->unit(who, co);
				if (cu && cu->alive() && cu->on_map()) add(who, co);
			}
			_boatCargo.erase(it);
			changed = true;
			continue;
		}
		add(who, o);
	}
	if (changed) {
		_selected = std::move(next);
		selectionChanged();
	}
}

const ron::sim::UnitView* MapRenderer::unitView_o(int32_t who, int32_t o) {
	for (const ron::sim::UnitView& u : _curView.units) {
		if (u.who == who && u.o == o) return &u;
	}
	return nullptr;
}

const ron::sim::BuildView* MapRenderer::buildView_o(int32_t who, int32_t o) {
	for (const ron::sim::BuildView& b : _curView.builds) {
		if (b.who == who && b.o == o) return &b;
	}
	return nullptr;
}

std::string MapRenderer::typeName(int32_t t) {
	const ron::sim::Type& T = _game->type(t);
	std::string n = ron::sim::to_utf8(T.display_name);
	if (n.empty()) n = ron::sim::to_utf8(T.name);
	return n;
}

// The interface icon of a unit type for an owner: its graphic's tex_id / tex_col / tex_row.
void MapRenderer::unitIcon_who_o_into_col_row_x_y(int32_t type, int32_t who, int32_t o, std::string& tex, int& col, int& row, int& tx, int& ty) {
	ron::sim::UnitView u;
	u.who = who, u.o = o, u.type = type;
	const int g = graphicForUnit(u);
	if (g < 0) return;
	const ron::UnitGraphic& ug = _units.units()[size_t(g)];
	tex = ug.tex_id, col = ug.tex_col, row = ug.tex_row, tx = ug.tex_x, ty = ug.tex_y;
}

int MapRenderer::localPlayer() {
	return _game ? _game->local_play : 0;
}

// The command card (Options, docs/ui-spec.md 6.4): unit orders (UnitOut::make_options), the build menu pages
// (BUILD_OPTIONS: building types the leader can build, type_avail == 4, by GRID_X / GRID_Y and page = cat), or a
// building's train / research buttons (BuildData::can_make: 4 train, 2 research; units at (GRID_X, GRID_Y), their
// upgrades one row down, techs and building upgrades at their own slots).
std::vector<hud::Option> MapRenderer::hudOptions() {
	// One command card for Mac and SDL: apps/shared/command_card.hpp.
	cmdcard::Ctx c;
	c.game = _game.get();
	c.me = localPlayer();
	c.selected = &_selected, c.selected_builds = &_selectedBuilds;
	c.targeting = _targeting, c.place_type = _placeType, c.build_page = _buildPage, c.target_spell = _targetSpell;
	c.own_air = !_selected.empty() && !ownAirObjects().empty();
	c.advanced = _advancedMenu;
	c.unit_type = [this](int who, int o) {
		const ron::sim::UnitView* u = unitView_o(who, o);
		return u ? int(u->type) : -1;
	};
	c.unit_icon = [this](int t, int who, hud::Option& op) {
		unitIcon_who_o_into_col_row_x_y(t, who, -1, op.tex_id, op.tex_col, op.tex_row, op.tex_x, op.tex_y);
	};
	return cmdcard::build_options(c);
}

// StatWin::setup_entries @7ed7b0, tabs 7 (DIPLOMATIC STATUS) and 8 (WONDERS); the title line first.
void MapRenderer::fillStatEntries(std::vector<hud::StatEntry>& out) {
	namespace sim = ron::sim;
	const sim::Game& g = *_game;
	const ron::StringTables& loc = locStrings();
	const int me = localPlayer();
	const int n = std::min<int>(8, int(g.leaders.size()));
	auto subst = [](std::string s, const std::string& key, const std::string& v) {
		for (size_t p; (p = s.find(key)) != std::string::npos;) s.replace(p, key.size(), v);
		return s;
	};
	auto line = [&](const std::string& t, int who = -1, int flags = 0, int extra = 0) {
		hud::StatEntry e;
		e.text = t, e.who = who, e.flags = flags, e.extra = extra;
		out.push_back(std::move(e));
		return &out.back();
	};
	auto valid = [&](int w) { return w >= 0 && w < n && (g.leaders[size_t(w)].flags & sim::leaderflag::kValid); };
	// The name the viewer may see (setup_normal_entries' "Computer" rule).
	auto shown_name = [&](int who) {
		const sim::Leader& L = g.leaders[size_t(who)];
		if ((L.flags & 0x10) && who != me && me >= 0 && size_t(me) < g.leaders.size()) {
			const bool met = (g.leaders[size_t(me)].treaty(who) & 1) != 0;
			if (!sim::is_ally(g, me, who) && !(L.flags & sim::leaderflag::kHuman) && !met && g.info.team_style != 3)
				return loc.translated_at_offset(0x10be4);
		}
		return L.name;
	};
	if (_statMode == 8) {
		// get_wonder_value: the VALID wonder records' wonder_val; the wonders held (types 526..542, "$WONDERNAME0
		// ($NUMBER0)" with the type's wonder value); the unbuilt ones ("$WONDERNAME0 ($NUMBER0%)", construction
		// progress job_counter * 100 / constr_time: the viewer's own, or another leader's the viewer has seen).
		line(loc.translated_at_offset(0x10b80));
		std::vector<int> order;
		if (valid(me)) order.push_back(me);
		for (int w = 0; w < n; w++)
			if (w != me) order.push_back(w);
		for (int w : order) {
			if (!valid(w)) continue;
			int value = 0;
			const auto& W = g.wonder_records[size_t(w)];
			for (int32_t i = 0; i < g.leaders[size_t(w)].wonder_mark && size_t(i) < W.size(); i++) {
				if (!(W[size_t(i)].wonder_flags & 1)) continue;
				const sim::Build* b = g.build(W[size_t(i)].who, W[size_t(i)].o);
				if (b && b->ptype) value += b->ptype->wonder_val;
			}
			std::vector<const sim::Build*> unbuilt;
			for (const sim::Unbuilt& u : g.unbuilt_wonders[size_t(w)]) {
				if (u.o < 0) continue;
				const sim::Build* b = g.build(w, u.o);
				if (!b) continue;
				if (w != me && !(me >= 0 && me < 8 && ((b->ever_seen >> me) & 1))) continue;
				unbuilt.push_back(b);
			}
			if (value == 0 && unbuilt.empty()) continue;
			line(subst(subst(loc.translated_at_offset(0x10b94), "$LEADERNAME0", shown_name(w)), "$NUMBER0", std::to_string(value)));
			for (int t = 0x20e; t < 0x21f; t++) {
				if (!sim::has_wonder(g, w, t)) continue;
				line(subst(subst(loc.translated_at_offset(0x10ba8), "$WONDERNAME0", typeName(t)), "$NUMBER0", std::to_string(g.type(t).wonder_val)));
			}
			for (const sim::Build* b : unbuilt) {
				const int pct = b->constr_time > 0 ? int(int64_t(b->job_counter) * 100 / b->constr_time) : 0;
				line(subst(subst(loc.translated_at_offset(0x10bbc), "$WONDERNAME0", typeName(b->type)), "$NUMBER0", std::to_string(pct)));
			}
		}
	} else if (_statMode == 7) {
		// Every other valid leader: name, " (" nation ")" once met, ": " Ally / Peace / War (that leader toward the
		// viewer) and " "; flags: defeated, and the diplomacy letters with team_style 0 / 7 / 8 / 11.
		line(loc.translated_at_offset(0x10bd0));
		static constexpr uint8_t kText[9][3] = {{255, 100, 100}, {70, 100, 255}, {188, 0, 250}, {0, 236, 33}, {255, 239, 55},
		                                        {0, 255, 255},   {255, 255, 255}, {255, 182, 6}, {255, 255, 255}};
		const uint8_t ts = g.info.team_style;
		for (int w = 0; w < n; w++) {
			if (!valid(w) || w == me) continue;
			const sim::Leader& L = g.leaders[size_t(w)];
			std::string t = shown_name(w);
			if (me >= 0 && size_t(me) < g.leaders.size() && (g.leaders[size_t(me)].treaty(w) & 1) && _simRules && L.tribe >= 0 &&
			    size_t(L.tribe) < _simRules->tribes.size())
				t += loc.translated_at_offset(0x10bf8) + sim::to_utf8(_simRules->tribes[size_t(L.tribe)].name) + loc.translated_at_offset(0x10c0c);
			t += loc.translated_at_offset(0x10c20);
			t += loc.translated_at_offset(sim::is_ally(g, w, me) ? 0x10c34 : sim::is_peace(g, w, me) ? 0x10c48 : 0x10c5c);
			t += loc.translated_at_offset(0x10c70);
			int flags = (L.flags & sim::leaderflag::kDefeated) ? 1 : 0;
			if (ts == 0 || ts == 8 || ts == 11 || ts == 7) flags |= 2;
			hud::StatEntry* e = line(t, w, flags);
			const int c = std::clamp(L.color, 0, 8);
			for (int k = 0; k < 3; k++) e->unit[k] = kUnitTeamColors[c][k];
			if (flags & 2) {
				// on_redraw: leaders 0..7 (valid; alive, or out by defeat type 6 / 7), right to left.
				for (int j = 0; j < n; j++) {
					const sim::Leader& J = g.leaders[size_t(j)];
					if (!(J.flags & sim::leaderflag::kValid)) continue;
					if (!(J.flags & sim::leaderflag::kActive) && J.defeat_type != 6 && J.defeat_type != 7) continue;
					hud::StatRel r;
					r.text = loc.translated_at_offset(j == w ? 0x10b30 : sim::is_ally(g, w, j) ? 0x10b44 : sim::is_peace(g, w, j) ? 0x10b58 : 0x10b6c);
					const int jc = std::clamp(J.color, 0, 8);
					for (int k = 0; k < 3; k++) r.rgb[k] = kText[jc][k];
					e->rel.push_back(r);
				}
			}
		}
	} else if (_statMode == 6) {
		fillStatGroups(out);
	} else if (_statMode >= 1 && _statMode <= 5 && valid(me)) {
		fillStatEconomy(out);
	}
}

// HotKeyGroupOut::update_name @7152f0 for group slot n of the viewer: the composition name and the statwin icon.
// Buildings: the city name when all are in one city, then " Buildings" when the types differ, else the type name
// (nothing more for villages). Units: each live captain (a transport that carries ground units and is not a carrier
// counts as the first unit it carries) adds to its type's category (Type.cat 0..8) and to sub-counters; the name is
// the ordinal of the slot ("1st ".."9th ", "10th " for slot 0) and the main category ("Infantry", "Cavalry", "Armor",
// "Artillery", "Support", "Fleet", "Air Force"), or "Army" / "Expeditionary Force" (when a fleet is in the group)
// when the second category has at least half the units of the first; the icon (rows 0..0x10 of first_group_icon)
// follows the sub-counters. Empty groups get icon 0x11, bookmarks 0x12, building groups 0x13.
std::pair<std::string, int> MapRenderer::groupName(int n) {
	namespace sim = ron::sim;
	namespace pt = sim::ptype;
	const sim::Game& g = *_game;
	const ron::StringTables& loc = locStrings();
	auto S = [&](uint32_t off) { return loc.translated_at_offset(off); };
	const ControlGroup& cg = _groups[n];
	const bool buildings = cg.units.empty() && !cg.builds.empty();
	const auto& list = buildings ? cg.builds : cg.units;
	std::string name;
	int icon = 0;
	if (list.empty()) return {name, cg.bookmark ? 0x12 : 0x11};
	if (buildings) {
		icon = 0x13;
		int type = -1, city = -1;
		bool mixed_types = false, mixed_cities = false;
		for (const auto& k : list) {
			const sim::Build* b = g.build(k.first, k.second);
			if (!b || !b->ptype) continue;  // the original's vslot 0x1c (is_wall: any building) on its live objects
			if (type == -1) type = b->type;
			else if (type != b->type) mixed_types = true;
			if (city < 0) city = b->city;
			else if (city != b->city) mixed_cities = true;
		}
		const int who = list[0].first;
		if (city >= 0 && !mixed_cities && size_t(city) < g.cities[size_t(who)].size() && g.cities[size_t(who)][size_t(city)].valid())
			name += g.cities[size_t(who)][size_t(city)].name;
		if (mixed_types || (type >= 0 && (mixed_cities || !sim::type_is(g.type(type), pt::kVillage)))) {
			if (!name.empty()) name += S(0x8688);
			name += mixed_types ? S(0x869c) : typeName(type);
		}
		return {name, icon};
	}
	int cats[9] = {};
	// Sub-counters (the original's locals): ground melee / ranged / "is 100" / hero-special / 0x10-mask / 0x1000-mask
	// melee / ranged; sea transports / non-combat / warships before age 5 / from age 5.
	int melee = 0, ranged = 0, is100 = 0, special = 0, mask10 = 0, m1000_melee = 0, m1000_ranged = 0;
	int transports = 0, sea_other = 0, sea_young = 0, sea_old = 0;
	auto carries_ground = [&](const sim::Unit& u) {  // ObjectData::can_carry(GROUND) @646c40
		return u.ptype->carry != 0 && !sim::unit_is(g, u, 0x15f);
	};
	for (const auto& k : list) {
		const sim::Unit* u = g.unit(k.first, k.second);
		if (!u || !u->alive() || !u->ptype || u->o_up >= 0) continue;  // live captains
		if (carries_ground(*u) && u->inside_down >= 0) {
			if (const sim::Unit* in = g.unit(u->inside_down_who, u->inside_down)) u = in;
		}
		const sim::Type& T = *u->ptype;
		if (T.cat >= 0 && T.cat < 9) cats[T.cat]++;
		if (T.domain == 2) continue;
		if (T.domain == 1) {
			if (carries_ground(*u)) transports++;
			else if (!(T.role & 0x10) && T.attack != 0) (T.age < 5 ? sea_young : sea_old)++;
			else sea_other++;
			continue;
		}
		if (u->type >= 50 && u->type <= 53) continue;  // ObjectData::is_worker
		if ((T.unit_flags2 & 0x20) || (T.unit_flags2 & 0x10)) {  // is_hero, is_special
			special++;
			continue;
		}
		const uint32_t om = uint32_t(T.obj_masks);
		if (om & 0x10) mask10++;
		else if (sim::unit_is(g, *u, 0x109) || sim::unit_is(g, *u, 0x117) || sim::unit_is(g, *u, 0x116)) {
		} else if (om & 0x1000) (T.max_range == 0 ? m1000_melee : m1000_ranged)++;
		else if (om & 0x200000) {
		} else if (sim::unit_is(g, *u, 100)) is100++;
		else (T.max_range == 0 || T.attack == 0 ? melee : ranged)++;
	}
	int first = -1, second = -1, n1 = 0, n2 = 0;
	bool naval = false;
	for (int c = 0; c < 9; c++) {
		const int v = cats[c];
		if (v != 0 && (c == 6 || c == 7)) naval = true;
		if (n1 < v) second = first, n2 = n1, first = c, n1 = v;
		else if (n2 < v) n2 = v, second = c;
	}
	int mix = n1 <= n2 * 2 ? n2 : 0;
	const int second_cat = n1 <= n2 * 2 ? second : -1;
	if ((first == 6 || first == 7) && (second_cat == 6 || second_cat == 7)) mix = 0;
	// The ordinal: slot 0 is the tenth group, slots 1..9 the first to ninth (slots 10..17 would be 11th..18th).
	const int ord = n == 0 ? 10 : n;
	name = ord >= 1 && ord <= 18 ? S(0x86d8 + uint32_t(ord - 1) * 0x14) : std::to_string(ord);
	const std::string army = S(naval ? 0x86b0 : 0x86c4);
	switch (first) {
		case 0:
			name += mix == 0 ? S(0x8840) : army;
			if (special <= melee + ranged + is100) icon = is100 ? 3 : ranged ? (melee != 0) + 9 : 10;
			else icon = 0xc;
			break;
		case 1:
			name += mix == 0 ? S(0x8854) : army;
			if (m1000_ranged + m1000_melee < mask10) icon = 7;
			else if (is100 == 0 && ranged == 0 && melee == 0) icon = m1000_melee < m1000_ranged ? 1 : 0;
			else icon = 2;
			break;
		case 2: name += naval ? army : S(0x8868), icon = 0x10; break;
		case 3: name += naval ? army : S(0x887c), icon = 0xd; break;
		case 4: name += S(0x8890), icon = 0xc; break;
		case 5: name += S(0x8890), icon = 4; break;
		case 6:
		case 7: {
			name += S(0x88a4);
			int best = transports, which = 10;
			if (best < sea_other) which = 0xd, best = sea_other;
			if (best < sea_young) which = 0xc, best = sea_young;
			if (best < sea_old) which = 0xb;
			icon = which == 10 ? 0xf : which == 0xb ? 5 : which == 0xc ? 6 : 0xe;
			break;
		}
		case 8: name += S(0x88b8), icon = 8; break;
		default: break;
	}
	return {name, icon};
}

// StatWin::setup_entries @7ed7b0, tab 6 (CONTROL GROUPS): groups 1..9 then 0 (the original's groups 10..17, "F" +
// n - 9, have no counterpart here). The count is of live objects (GroupData::get_num_const). An empty group shows
// "Empty", or "Camera" for a bookmark (icon 0x11 / 0x12); a named group (update_name, groupName above) its name and
// statwin icon; otherwise one object its type name (none alive: "Unit" / "Building"), several "Units" / "Buildings"
// (icon 0x13 for buildings); then " (" n ")". Lines carry flag 4 (room for the group icon) and the icon row in
// `extra`. Clicks: Hud stat spots (kind 1, id = group).
void MapRenderer::fillStatGroups(std::vector<hud::StatEntry>& out) {
	namespace sim = ron::sim;
	const sim::Game& g = *_game;
	const ron::StringTables& loc = locStrings();
	auto add = [&](std::string t, int who, int icon) {
		hud::StatEntry e;
		e.text = std::move(t), e.who = who, e.flags = 4, e.extra = icon;
		out.push_back(std::move(e));
	};
	add(loc.translated_at_offset(0x10c84), -1, 0);
	out.back().flags = 0;
	for (int k = 0; k < 10; k++) {
		const int n = k < 9 ? k + 1 : 0;
		const ControlGroup& cg = _groups[n];
		const bool buildings = cg.units.empty() && !cg.builds.empty();
		const auto& list = buildings ? cg.builds : cg.units;
		const sim::Object* alive = nullptr;
		int live = 0;
		for (const auto& o : list) {
			const sim::Object* ob = g.object(o.first, o.second);
			if (ob && ob->alive()) live++, alive = alive ? alive : ob;
		}
		auto [t, icon] = live ? groupName(n) : std::pair<std::string, int>{};
		if (live == 0) {
			t = loc.translated_at_offset(cg.bookmark ? 0x10cfc : 0x10d10);
			icon = cg.bookmark ? 0x12 : 0x11;
		} else if (t.empty()) {
			if (live == 1) t = alive->ptype ? typeName(alive->type) : loc.translated_at_offset(buildings ? 0x10c98 : 0x10cac);
			else t = loc.translated_at_offset(buildings ? 0x10cc0 : 0x10cd4);
			if (buildings) icon = 0x13;
		}
		t += loc.translated_at_offset(0x10bf8) + std::to_string(n) + loc.translated_at_offset(0x10c0c);
		add(std::move(t), n, icon);
	}
}

// StatWin::setup_entries @7ed7b0, tabs 1..5 for the viewer (console->who): white lines, the title first.
//   1 MILITARY: "type: n" for each unit type 50..401 alive (num_units) that is not a worker, a caravan (59), a
//     merchant or a fisherman (317); then the military buildings (current upgrade of barracks, stable, siege
//     factory, dock, airbase, missile silo, tower, fortress; num_buildings plus the `to` chain), "Cities: " city_num,
//     lookouts (each only when non-zero).
//   2 ECONOMY: one pass over the units (caravans trading / not, merchants packed / not, idle fishermen, workers by
//     their action or container); then trade routes (" (Max: " get_caravan_limit ")" while below it), idle
//     caravans, fishermen, farmers / lumberjacks / scholars / miners / oil drillers against the gather slots
//     (+0x8a4: food, timber, knowledge, metal, oil), builders, repairers, garrison, rare resources, idle merchants,
//     idle scholars, idle citizens (always).
//   3 MARKET: without can_buy_sell the reason ("$TECHNAME0" = BUY_SELL's preq[0]); else each available basic good
//     but wealth and knowledge, "  Buy: b / Sell: s" (calc_market_prices), and "n market".
//   4 CITIES: villages, towns (+ type 531), metropolises, senates, "Wonder Points: " (team), universities, libraries,
//     markets, temples, granaries, lumber mills, smelters, refineries (libraries and markets even at 0).
//   5 UPGRADES AVAIL.: for 16 buildings the viewer has, the count of techs (ages..techs) and unit upgrades
//     (type_avail 2) researched there that are open and not queued: "current upgrade (n)".
void MapRenderer::fillStatEconomy(std::vector<hud::StatEntry>& out) {
	namespace sim = ron::sim;
	namespace pt = sim::ptype;
	const sim::Game& g = *_game;
	const ron::StringTables& loc = locStrings();
	const int me = localPlayer();
	const sim::Leader& L = g.leaders[size_t(me)];
	auto line = [&](const std::string& t) {
		hud::StatEntry e;
		e.text = t, e.who = me;
		out.push_back(std::move(e));
	};
	auto S = [&](uint32_t off) { return loc.translated_at_offset(off); };
	auto num = [&](int32_t t) -> int32_t {
		return t >= sim::kBuilds && t < sim::kEndBuilds ? L.num_buildings[size_t(t - sim::kBuilds)] : 0;
	};
	// num_buildings of t plus get_buildings over its `to` chain (the +0x2e0 pattern).
	auto count = [&](int32_t t) {
		int32_t n = num(t);
		const int32_t to = g.type(t).to;
		if (to >= sim::kBuilds && to < sim::kEndBuilds && to != t) n += sim::get_buildings(g, me, to, num(to));
		return n;
	};
	// "current upgrade: n" (skipped at 0 unless `always`).
	auto building_line = [&](int32_t t, bool always) {
		const int32_t c = sim::current_upgrade(g, me, t);
		const int32_t n = count(c);
		if (n != 0 || always) line(typeName(c) + S(0x10c20) + std::to_string(n));
	};
	switch (_statMode) {
		case 1: {
			line(S(0x10f68));
			for (int32_t t = sim::kUnits; t < sim::kEndUnits; t++) {
				const int32_t n = L.num_units[size_t(t - sim::kUnits)];
				if (n == 0) continue;
				const sim::Type& T = g.type(t);
				if ((t >= 50 && t <= 53) || sim::type_is(T, pt::kCara) || t == pt::kMerchant || t == pt::kMerchantDutch ||
				    t == sim::etype::kFurTrapper || sim::type_is(T, sim::etype::kFishermen))
					continue;
				line(typeName(t) + S(0x10c20) + std::to_string(n));
			}
			for (int32_t t : {pt::kBarracks, pt::kStable, pt::kSiegeFactory, pt::kDock, pt::kAirbase, pt::kMissileSilo, pt::kTower, pt::kFortX})
				building_line(t, false);
			if (L.city_num != 0) line(S(0x10f7c) + S(0x10c20) + std::to_string(L.city_num));
			building_line(pt::kLookout, false);
			break;
		}
		case 2: {
			line(S(0x10e00));
			int trading = 0, idle_caravans = 0, idle_fish = 0, rare = 0, idle_merchants = 0, builders = 0, repairers = 0,
			    garrison = 0, farmers = 0, lumber = 0, scholars = 0, miners = 0, oil = 0, idle_scholars = 0, idle = 0;
			auto idle_worker = [&](const sim::Unit& u) { (u.type == pt::kScholars || u.type == pt::kScholarsKorean ? idle_scholars : idle)++; };
			for (int32_t o = 0; o < g.objects[size_t(me)].unit_mark; o++) {
				const sim::Unit* u = g.unit(me, o);
				if (!u || !(u->flags & sim::objflag::kValid)) continue;
				if (sim::type_is(*u->ptype, pt::kCara)) {
					const sim::Order* a = sim::get_action(*u);
					(a && a->type == sim::kTradeRoute ? trading : idle_caravans)++;
					continue;
				}
				if (sim::unit_is_merchant(*u)) ((u->unit_masks & sim::umask::kPacked) ? idle_merchants : rare)++;
				if (sim::unit_is(g, *u, sim::etype::kFishermen)) {
					if (u->orders.empty()) idle_fish++;
					continue;
				}
				if (u->type < 50 || u->type > 53) continue;  // ObjectData::is_worker
				if (u->on_map()) {
					const sim::Order* a = sim::get_action(*u);
					if (!a) idle_worker(*u);
					else if (a->type == sim::kBuildAt) builders++;
					else if (a->type == sim::kRepair) repairers++;
					else if (a->type == sim::kGather) {
						const sim::Object* t = g.object(a->whom, a->ox);
						switch (t ? t->type : -1) {
							case pt::kFarm: farmers++; break;
							case pt::kWoodcutter: lumber++; break;
							case pt::kMine: miners++; break;
							case pt::kUniversity: scholars++; break;
							case pt::kOilWell: case pt::kOilPlatform: oil++; break;
							default: break;
						}
					} else idle_worker(*u);
					continue;
				}
				// Inside: a university (scholars), an oil platform, a unit (builders when it builds), else garrison.
				const sim::Object* in = g.object(u->inside_up_who, u->inside_up);
				auto in_is = [&](int32_t t) {  // ObjectData::is (vslot 0xb8)
					return in->is_unit ? sim::unit_is(g, static_cast<const sim::Unit&>(*in), t) : sim::type_is(*in->ptype, t);
				};
				if (!in || !in->ptype) {
					garrison++;
				} else if (in_is(pt::kUniversity) && (u->type == pt::kScholars || u->type == pt::kScholarsKorean)) {
					scholars++;
				} else if (in_is(pt::kOilPlatform)) {
					oil++;
				} else if (in->is_unit) {
					if (sim::action_type(static_cast<const sim::Unit&>(*in)) == sim::kBuildAt) builders++;
					else idle_worker(*u);
				} else {
					garrison++;
				}
			}
			const std::string open = S(0x10bf8), close = S(0x10c0c), colon = S(0x10c20);
			const int32_t limit = sim::get_caravan_limit(g, me, 0);
			if (trading != 0 || limit != 0) {
				std::string t = S(0x10e14) + std::to_string(trading);
				if (trading < limit) t += open + S(0x10e28) + std::to_string(limit) + close;
				line(t);
			}
			if (idle_caravans != 0)
				line(S(0x10e3c) + typeName(sim::current_upgrade(g, me, pt::kCara)) + colon + std::to_string(idle_caravans));
			// The original assigns "Idle Fishermen: " then overwrites it with "Fishermen: " (idle ones counted).
			if (idle_fish != 0) line(S(0x10e64) + std::to_string(idle_fish));
			auto slots_line = [&](uint32_t label, int n, int slots, const std::string& more) {
				if (n == 0 && slots <= 0) return;
				std::string t = S(label) + std::to_string(n);
				if (n < slots) t += open + more + std::to_string(slots - n) + close;
				line(t);
			};
			slots_line(0x10e78, farmers, L.gather_slots[0], S(0x10e3c) + typeName(pt::kFarm) + colon);
			slots_line(0x10e8c, lumber, L.gather_slots[1], S(0x10ea0));
			slots_line(0x10eb4, scholars, L.gather_slots[3], S(0x10ec8));
			slots_line(0x10edc, miners, L.gather_slots[4], S(0x10ea0));
			// Oil drillers: the original tests `drillers || slots < 0` (sic), so the line shows with drillers only.
			if (oil != 0 || L.gather_slots[5] < 0) {
				std::string t = S(0x10ef0) + std::to_string(oil);
				if (oil < L.gather_slots[5]) t += open + S(0x10e3c) + typeName(pt::kOilWell) + colon + std::to_string(L.gather_slots[5] - oil) + close;
				line(t);
			}
			if (builders) line(S(0x10f04) + std::to_string(builders));
			if (repairers) line(S(0x10f18) + std::to_string(repairers));
			if (garrison) line(S(0x10f2c) + std::to_string(garrison));
			if (rare) line(S(0x10f40) + std::to_string(rare));
			if (idle_merchants) line(S(0x10f54) + std::to_string(idle_merchants));
			auto tribe_type = [&](int32_t t) { return sim::tribe_can_type(g, me, t) ? t : sim::get_graft(g, me, t); };
			if (idle_scholars) line(S(0x10e3c) + typeName(tribe_type(pt::kScholars)) + colon + std::to_string(idle_scholars));
			line(S(0x10e3c) + typeName(tribe_type(50)) + colon + std::to_string(idle));
			break;
		}
		case 3: {
			line(S(0x10d60));
			if (!sim::can_buy_sell(g, me)) {
				uint32_t off;
				if (sim::ai_has_market(g, me)) off = 0x10d9c;
				else if (sim::has_tribe_bonus(g, me, 4) || sim::has_preq(g, me, sim::etype::kBuySell)) off = 0x10d88;
				else off = 0x10d74;
				const int32_t p = g.type(sim::etype::kBuySell).preq[0];
				std::string t = S(off);
				const std::string name = p >= 0 ? typeName(p) : std::string();
				for (size_t q; (q = t.find("$TECHNAME0")) != std::string::npos;) t.replace(q, 10, name);
				line(t);
				break;
			}
			for (int32_t k = 0; k < sim::kNumBasicGoods; k++) {
				if (k == 2 || k == 3 || sim::type_avail(g, me, k, 1) == 0) continue;  // WEALTH, KNOWLEDGE
				int32_t buy = 0, sell = 0;
				sim::calc_market_prices(g, me, k, &buy, &sell);
				line(typeName(k) + S(0x10db0) + S(0x10dc4) + std::to_string(buy) + S(0x10dd8) + S(0x10dec) + std::to_string(sell));
			}
			const int32_t c = sim::current_upgrade(g, me, pt::kMarket);
			line(std::to_string(count(c)) + S(0x10c70) + typeName(c));
			break;
		}
		case 4: {
			line(S(0x10d38));
			const std::string colon = S(0x10c20);
			auto n_line = [&](int32_t t, int32_t n) {
				if (n != 0) line(typeName(t) + colon + std::to_string(n));
			};
			n_line(pt::kVillage, num(pt::kVillage));
			n_line(pt::kTown, num(pt::kTown) + num(531));
			n_line(pt::kMetropolis, num(pt::kMetropolis));
			n_line(pt::kSenate, num(pt::kSenate));
			line(S(0x10d4c) + std::to_string(sim::get_team_wonder_value(g, me)));
			building_line(pt::kUniversity, false);
			building_line(pt::kLibrary, true);
			building_line(pt::kMarket, true);
			for (int32_t t : {pt::kTemple, pt::kGranary, pt::kLumberMill, pt::kSmelter, pt::kRefinery}) building_line(t, false);
			break;
		}
		case 5: {
			line(S(0x10d24));
			out.back().who = -1;  // add_line(-1, ...): the title has no spot
			static constexpr int32_t kBlds[16] = {pt::kLibrary, pt::kSenate, pt::kTemple, pt::kMarket, pt::kUniversity, pt::kGranary,
			                                      pt::kLumberMill, pt::kSmelter, pt::kFortX, pt::kTower, pt::kBarracks, pt::kStable,
			                                      pt::kSiegeFactory, pt::kDock, pt::kAirbase, pt::kMissileSilo};
			for (int32_t b : kBlds) {
				if (count(b) == 0) continue;
				int n = 0;
				for (int32_t t = sim::kAges; t < sim::kEndTechs; t++) {
					if (g.type(t).where != b || L.has_tech_bit(t) || !sim::has_preq(g, me, t)) continue;
					if (sim::researching(g, me, t, -1, false, false) || !sim::type_eligible(g, me, t, 1)) continue;
					n++;
				}
				for (int32_t t = sim::kUnits; t < sim::kEndUnits; t++) {
					if (g.type(t).where != b || sim::type_avail(g, me, t, 1) != 2) continue;
					if (!sim::researching(g, me, t, -1, false, false)) n++;
				}
				if (n == 0) continue;
				const int32_t c = sim::current_upgrade(g, me, b);
				line(typeName(c) + S(0x10bf8) + std::to_string(n) + S(0x10c0c));
				out.back().who = c;  // add_line(current_upgrade, ...): the spot's id (OPTION_CYCLE_BUILDING)
			}
			break;
		}
	}
}

// StatWin::setup_normal_entries @7ecc40 (stat_mode 0): one line per valid leader (flags & 1), sorted by score
// (descending; the original's key is team + team score * 8, with no team scoring here the score alone). Name ("Computer"
// for an unmet hidden computer leader: leader flags 0x10, not the viewer, another team, not human, team_style != 3),
// age (say_age; "-" and the next age while it is being researched; only when the game spans ages), territory (victory
// 0 / 1 / 7: team territory x 100 / World land_size, "0%" without land), wonders (victory 0 / 1 / 6: get_wonder_net,
// "N #ICON46"), score (Leader +0x18). The scores of a networked game with hidden scores are not modelled (no LAN
// score hiding yet). flags: bit 0 kDefeated, bit 1 the diplomacy letters when team_style is 0, 7, 8 or 11.
void MapRenderer::fillStatLines(std::vector<hud::StatLine>& out) {
	namespace sim = ron::sim;
	const sim::Game& g = *_game;
	const ron::StringTables& loc = locStrings();
	const int me = localPlayer();
	const int n = std::min<int>(8, int(g.leaders.size()));
	std::vector<int> order;
	for (int w = 0; w < n; w++)
		if (g.leaders[size_t(w)].flags & sim::leaderflag::kValid) order.push_back(w);
	std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return g.leaders[size_t(a)].score > g.leaders[size_t(b)].score; });
	const uint8_t v = g.info.victory, ts = g.info.team_style;
	const std::string self = loc.translated_at_offset(0x10b30), allied = loc.translated_at_offset(0x10b44),
	                  peace = loc.translated_at_offset(0x10b58), war = loc.translated_at_offset(0x10b6c);
	static constexpr uint8_t kText[9][3] = {{255, 100, 100}, {70, 100, 255}, {188, 0, 250}, {0, 236, 33}, {255, 239, 55},
	                                        {0, 255, 255},   {255, 255, 255}, {255, 182, 6}, {255, 255, 255}};
	static constexpr uint8_t kNeon[9][3] = {{255, 0, 0},   {70, 100, 255},  {188, 0, 250}, {0, 255, 0}, {255, 255, 0},
	                                        {0, 255, 255}, {255, 255, 255}, {255, 128, 0}, {255, 255, 255}};
	for (int who : order) {
		const sim::Leader& L = g.leaders[size_t(who)];
		hud::StatLine l;
		l.who = who;
		const int c = std::clamp(L.color, 0, 8);
		for (int k = 0; k < 3; k++) l.unit[k] = kUnitTeamColors[c][k], l.neon[k] = kNeon[c][k];
		l.name = L.name;
		if ((L.flags & 0x10) && who != me && me >= 0 && size_t(me) < g.leaders.size()) {
			const sim::Leader& M = g.leaders[size_t(me)];
			const bool met = (M.treaty(who) & 1) != 0;
			if (!sim::is_ally(g, me, who) && !(L.flags & sim::leaderflag::kHuman) && !met && ts != 3) l.name = loc.translated_at_offset(0x10be4);
		}
		if (g.info.starting_technology < g.info.ending_technology) {
			auto age_name = [&](int a) { return a >= 1 && a <= 7 ? typeName(543 + a) : std::string("Ancient Age"); };
			l.age = age_name(L.age);
			const int t = 544 + L.age;
			if (t >= 544 && t <= 550 && sim::researching(g, who, t, -1, false, false))
				l.age += loc.translated_at_offset(0x10fa4) + age_name(L.age + 1);
		}
		if (v == 7 || v == 0 || v == 1) {
			if (g.world_total_land == 0) l.territory = loc.translated_at_offset(0x10fcc);
			else l.territory = std::to_string(sim::get_team_terr(g, who) * 100 / g.world_total_land) + loc.translated_at_offset(0x10fe0);
		}
		if (v == 0 || v == 1 || v == 6) {
			if (const int wn = sim::wonder_net(g, who)) l.wonder = std::to_string(wn) + " #ICON46";
		}
		if (v == 8) l.econ = std::to_string(ron::sim::get_economic(*_game, who));
		else if (v != 9) l.score = std::to_string(L.score);
		l.flags = (L.flags & sim::leaderflag::kDefeated) ? 1 : 0;
		if (v != 8 && v != 9 && (ts == 0 || ts == 8 || ts == 11 || ts == 7)) l.flags |= 2;
		if (l.flags & 2) {
			for (int j = 0; j < n; j++) {
				const sim::Leader& J = g.leaders[size_t(j)];
				if (!(J.flags & sim::leaderflag::kValid)) continue;
				if (!(J.flags & sim::leaderflag::kActive) && J.defeat_type != 6 && J.defeat_type != 7) continue;
				hud::StatRel r;
				r.text = j == who ? self : sim::is_ally(g, who, j) ? allied : sim::is_peace(g, who, j) ? peace : war;
				const int jc = std::clamp(J.color, 0, 8);
				for (int k = 0; k < 3; k++) r.rgb[k] = kText[jc][k];
				l.rel.push_back(r);
			}
		}
		out.push_back(std::move(l));
	}
}

// The indices in BUILDINGS help are sparse and do not follow the order of the bullets.
static std::map<std::string, std::string> wonder_help(const ron::sim::Game& g, int type) {
	namespace sim = ron::sim;
	using namespace ron::sim::ptype;
	std::map<std::string, std::string> values{{"$STRING0", std::to_string(g.type(type).wonder_val)}};
	auto rule = [&](const char* name) {
		const int off = sim::constant_offset(name);
		return off < 0 ? -1 : g.rules->constants.at(uint32_t(off));
	};
	auto set = [&](int index, const char* name) {
		const int n = rule(name);
		if (n >= 0) values["$NUMBER" + std::to_string(index)] = std::to_string(n);
	};
	switch (type) {
		case kPyramids: set(1, "pyramids_commerce"); set(2, "pyramids_city_limit"); set(3, "pyramids_food"); break;
		case kColossus: set(1, "colossus_wealth"); set(2, "colossus_pop_cap"); set(4, "colossus_commerce"); break;
		case kHangingGardens: set(1, "hanging_gardens_knowledge"); break;
		case kTerraCotta: {
			set(2, "terra_cotta_free");
			// Build::process uses 15 ticks per second with a special half-second delay for 7.
			const int d = rule("terra_cotta_delay");
			if (d < 0) break;
			char seconds[32];
			std::snprintf(seconds, sizeof seconds, "%.3g", d == 7 ? 0.5 : d / 15.0);
			std::string delay = seconds;
			using L = ron::Language;
			const auto lang = ron::current_language();
			if (lang == L::French || lang == L::German || lang == L::Italian || lang == L::Spanish)
				std::replace(delay.begin(), delay.end(), '.', ',');
			// Spanish uses NUMBER3 where the other translations use STRING3.
			values["$NUMBER3"] = values["$STRING3"] = delay;
			break;
		}
		case kColosseum: set(1, "colosseum_territory_bonus"); set(2, "colosseum_attrition"); set(5, "colosseum_fort_cost"); break;
		case kTikal: set(1, "tikal_timber"); set(3, "tikal_timber_commerce"); set(4, "tikal_temple_hp"); break;
		case kPorcelain:
			set(1, "porcelain_ships");
			// The text gives one percentage for two bonuses, which can differ in rules.xml.
			if (rule("porcelain_rare") == rule("porcelain_market")) set(2, "porcelain_rare");
			break;
		case kRedFort: set(1, "red_fort_heal"); break;
		case kAngkorWat: set(2, "angkor_metal"); set(3, "angkor_ships"); set(4, "angkor_metal_commerce"); break;
		case kVersailles: set(1, "versailles_knowledge_costs"); set(4, "versailles_units_move"); break;
		case kLiberty:
			set(2, "liberty_attrition");
			if (rule("liberty_bombers") == rule("liberty_air_defense")) set(3, "liberty_bombers");
			break;
		case kKremlin: set(1, "kremlin_commerce"); set(2, "kremlin_attrition"); break;
		case kTajMahal: set(1, "taj_building_hp"); set(2, "taj_wealth"); set(3, "taj_wealth_commerce"); break;
		case kEiffel: set(1, "eiffel_oil"); set(2, "eiffel_tower_territory_bonus"); set(3, "eiffel_oil_commerce"); break;
		case kSupercollider: set(1, "super_buy"); set(2, "super_sell"); break;
		case kSpaceProgram: set(3, "space_air_speed"); set(4, "space_air_cost"); break;
	}
	return values;
}

// Match the gather order's slot check, including assigned citizens on their way and scholars
// inside the university. Never read live staffing for another player's buildings through fog.
std::string MapRenderer::staffing(int who, int o) {
	namespace sim = ron::sim;
	if (!_game || who < 0 || who != localPlayer()) return {};
	const sim::Build* b = _game->build(who, o);
	if (!b || !b->alive() || !(b->flags & sim::objflag::kActive) || !sim::is_gather_type(*b->ptype)) return {};
	const bool university = sim::type_is(*b->ptype, sim::ptype::kUniversity);
	const int assigned = sim::build_num_gatherers(*_game, *b, false, false);
	return typeName(university ? sim::ptype::kScholars : sim::ptype::kPeasants) + " " + std::to_string(assigned) + "/" +
	       std::to_string(b->gather_max);
}

void MapRenderer::describeType(int type, hud::Tip& tip) {
	namespace sim = ron::sim;
	const sim::Type& t = _game->type(type);
	if (_hud.verbosity() <= 0) return;
	// Library research has no GRAPH/help_name. Age buttons describe the destination
	// age, and the four repeatable research rows share help by technology category.
	if (type >= sim::kAges && type < sim::kEndAges) {
		_hud.type_help("LIBRARY/AGE" + std::to_string(type - sim::kAges + 1), tip);
		return;
	}
	if (type >= sim::kEpochs && type < sim::kEndEpochs) {
		static const char* const keys[] = {"MILITARY", "CIVIC", "COMMERCE"};
		if (t.cat == 3) {
			const auto& c = _game->rules->constants;
			_hud.type_help("LIBRARY/SCIENCE", tip, c.at(sim::constant_offset("tech_science_discount")),
			               c.at(sim::constant_offset("tech_science_speedup")));
		} else if (t.cat >= 0 && t.cat < 3) _hud.type_help(std::string("LIBRARY/") + keys[t.cat], tip);
		return;
	}
	if (t.help_name.empty()) return;
	const std::string key = sim::to_utf8(t.help_name);
	const int me = localPlayer();
	auto bonus = [&](const char* name, int level = 1) {
		const int off = sim::constant_offset(name);
		return off < 0 ? -1 : _game->rules->constants.at(uint32_t(off + 4 * (level - 1)));
	};
	const bool player = me >= 0 && me < sim::kNumLeaders;
	if (t.kind == sim::Kind::Spell) {
		_hud.type_help("SPELLS/" + key, tip);
	} else if (t.kind == sim::Kind::Unit) {
		if (key == "GENERAL" && player) {
			const int armor = bonus("general_rally_armor") * (1 + sim::general_upgrade(*_game, me));
			const int range = bonus("general_building_range");
			// The garrison bullet uses a single value for both stats.
			_hud.type_help("UNITS/" + key, tip, armor, range == bonus("general_building_attack") ? range : -1);
		} else _hud.type_help("UNITS/" + key, tip);
	} else if (t.kind == sim::Kind::Build) {
		if (sim::is_wonder_type(type)) {
			_hud.type_help("BUILDINGS/" + key, tip, wonder_help(*_game, type));
			return;
		}
		// Use the same level-dependent percentages as City::calc_gather.
		int number = -1, number1 = -1;
		if (type == sim::ptype::kTemple && player) {
			// Border and HP research are independent of one another and of attack range.
			auto level = [&](int first) {
				for (int i = 2; i >= 0; --i)
					if (sim::has_preq(*_game, me, first + i)) return i + 2;
				return 1;
			};
			int borders = bonus("temple_upgrade_terr", level(712));
			int hp = bonus("temple_upgrade_hp", level(715));
			int range = sim::get_temple_range(*_game, me);
			if (sim::has_wonder(*_game, me, sim::ptype::kTikal)) {
				// Match territory.cpp (floor), build.cpp and unit_stats.cpp (ceil).
				const int factor = 100 + bonus("tikal_temple_hp");
				borders = borders * factor / 100;
				hp = (hp * factor + 99) / 100;
				range = (range * factor + 99) / 100;
			}
			if (_game->ctw && _game->leaders[size_t(me)].num_bonus_cards[32])
				borders = borders * (100 + bonus("ctw_missionaries_bonus")) / 100;
			_hud.type_help("BUILDINGS/" + key, tip, {{"$NUMBER0", std::to_string(borders)},
			                                      {"$NUMBER1", std::to_string(hp)}, {"$NUMBER2", std::to_string(range)}});
			return;
		}
		if (type == sim::ptype::kFarm && player && bonus("farms_per_city_level") == 0) {
			// If city level affects the cap there is no single limit for the build menu.
			number = sim::get_farm_limit(*_game, me);
		} else if (type >= sim::ptype::kVillage && type <= sim::ptype::kMetropolis) {
			number = bonus("city_gather", 1);
			number1 = bonus("city_gather", 2);
		} else if (type == sim::ptype::kRefinery) {
			number = bonus("refinery_bonus", 1);
			number1 = 2 * number;  // the example in help.xml is for two refineries
		} else if (type == sim::ptype::kMarket) number = bonus("market_taxes", 1);
		else if (type == sim::ptype::kGranary) number = bonus("granary_bonus", sim::get_granary(*_game, me));
		else if (type == sim::ptype::kLumberMill) number = bonus("lumbermill_bonus", sim::get_lumbermill(*_game, me));
		else if (type == sim::ptype::kSmelter) number = bonus("smelter_bonus", sim::get_smelter(*_game, me));
		_hud.type_help("BUILDINGS/" + key, tip, number, number1);
	}
}

// A discovered deposit can still be unavailable at the viewer's current age.
static bool resource_visible(const ron::sim::Game& game, const ron::sim::GoodObj& gd, int me) {
	namespace sim = ron::sim;
	return gd.alive() && gd.type >= sim::ptype::kOil && gd.type < sim::kEndGoods && me >= 0 && me < sim::kNumLeaders &&
	       sim::good_is_seen(game, gd, me) && sim::type_avail(game, me, gd.type, 1);
}

// draw_stat (ui-spec 6): use the same bonuses as combat, including temporary ones.
// A remembered building may stay selected after it leaves sight.
static void combat_stats(const ron::sim::Game& game, int me, hud::Object& panel) {
	namespace sim = ron::sim;
	const auto* ob = game.object(panel.who, panel.o);
	if (!ob || !ob->alive() || !ob->ptype || ob->type != panel.type) return;
	if (!panel.own && !sim::object_is_now_seen(game, *ob, me)) return;
	const auto& type = *ob->ptype;
	if (panel.building && (!(ob->flags & sim::objflag::kActive) || type.attack <= 0)) return;
	auto stat = [](int base, int total) -> std::string {
		if (total <= 0) return {};
		if (total > base && base > 0) return std::to_string(base) + "+" + std::to_string(total - base);
		return std::to_string(total);
	};
	panel.attack = stat(type.attack / 10, sim::obj_attack(game, *ob) / 10);
	panel.armor = stat(type.armor, sim::obj_armor(game, *ob));
	const int lo = sim::obj_min_range(game, *ob), hi = sim::obj_max_range(game, *ob);
	if (hi > 0) panel.range = lo > 0 && lo < hi ? std::to_string(lo) + "-" + std::to_string(hi) : std::to_string(hi);
}

hud::State MapRenderer::makeHudState() {
	// A merchant probes nearby resources before unpacking, and can retain the previous
	// good while moving. Only label an idle, deployed collector after an income update.
	auto collectionLabel = [this](const ron::sim::UnitView& u) -> std::string {
		if (!_game || u.who != localPlayer() || u.who < 0 || u.who >= int(_game->leaders.size())) return {};
		if (!u.alive || !u.on_map || u.packed || u.order != ron::sim::kOrderNone || u.collecting < 6 || u.collecting >= 50)
			return {};
		if (!_game->leaders[size_t(u.who)].rares_collected[size_t(u.collecting - 6)]) return {};
		const std::string name = typeName(u.collecting);
		return name.empty() ? std::string{} : " (" + name + ")";
	};
	hud::State s;
	s.world_w = std::max(1.0f, _mesh.width);
	s.world_h = std::max(1.0f, _mesh.height);
	if (_fogOn && _miniFog && !_miniFogLevels.empty()) {
		s.fog = &_miniFogLevels;
		s.fog_xs = _fog.fxs, s.fog_ys = _fog.fys;
	}
	s.has_minimap_bg = _miniBG != nullptr;
	s.has_territory = _miniTerritory != nullptr;
	s.territory_xs = _fog.fxs, s.territory_ys = _fog.fys;
	const int me = localPlayer();
	if (_game) {
		if (me >= 0 && me < int(_game->leaders.size()))
			s.idle_citizen = (_game->leaders[size_t(me)].flags & ron::sim::leaderflag::kIdlePeasant) != 0;
		// Unit filter by the stats tab (render_blips): 1 military only, 2 own and allied economic units (idle ones
		// blink), 4 none; otherwise all.
		const int tab = _statShown ? _statMode : 0;
		namespace pt = ron::sim::ptype;
		auto military = [&](int t) {
			auto is = [&](int base) { return ron::sim::type_is(_game->type(t), base); };
			return _game->type(t).attack > 0 && !(is(pt::kPeasants) || is(pt::kPeasantsKorean) || is(pt::kScholars) ||
			       is(pt::kScholarsKorean) || is(pt::kGeneral) || is(pt::kSpy) || is(pt::kScout) || is(pt::kCara) ||
			       is(pt::kMerchant) || is(pt::kMerchantDutch));
		};
		// WorldMap::render_blips (ui-spec 6.6). Keep the static markers underneath buildings and units.
		if (me >= 0 && me < ron::sim::kNumLeaders) {
			for (const auto& item : _game->items) {
				if (item.alive() && ron::sim::item_is_seen(*_game, item, me))
					s.blips.push_back({float(item.x), float(item.y), {210, 210, 210}, 2});
			}
		}
		for (const auto& gd : _game->goods) {
			if (!resource_visible(*_game, gd, me)) continue;
			const float x = float(gd.x), y = float(gd.y);
			if (gd.type == pt::kOil) s.blips.push_back({x, y, {0, 0, 0}, 3, true});
			else if (gd.type == ron::sim::etype::kFish || gd.type == ron::sim::etype::kWhales)
				s.blips.push_back({x, y, {80, 160, 80}, gd.type == ron::sim::etype::kFish ? 2 : 3});
			else s.blips.push_back({x, y, {160, 160, 255}, 3});
		}
		for (const ron::sim::BuildView& v : _curView.builds) {
			if (!v.alive) continue;
			if (_fogOn && !(v.seen_by & (1u << (me & 7)))) continue;
			hud::Blip b;
			b.x = float(v.x), b.y = float(v.y);
			const uint8_t* tc = kUnitTeamColors[std::clamp(v.color, 0, 8)];
			b.rgb[0] = tc[0], b.rgb[1] = tc[1], b.rgb[2] = tc[2];
			minimapColor_rgb(v.who, v.color, b.rgb);
			b.size = v.city ? 6 : 3;
			s.blips.push_back(b);
		}
		for (const ron::sim::UnitView& u : _curView.units) {
			if (!u.alive || !u.on_map || tab == 4) continue;
			if (_fogOn && !(u.seen_by & (1u << (me & 7)))) continue;
			if (tab == 1 && !military(u.type)) continue;
			if (tab == 2) {
				if (military(u.type) || !(u.who == me || ron::sim::is_ally(*_game, me, u.who))) continue;
				if (u.order == 0 && (int(_timeMs / 66.0) & 8)) continue;  // idle economic units blink
			}
			hud::Blip b;
			b.x = float(u.x), b.y = float(u.y);
			const uint8_t* tc = kUnitTeamColors[std::clamp(u.color, 0, 8)];
			b.rgb[0] = tc[0], b.rgb[1] = tc[1], b.rgb[2] = tc[2];
			minimapColor_rgb(u.who, u.color, b.rgb);
			b.size = u.type >= 50 && u.type <= 53 ? 1 : 2;  // citizens and scholars size 1
			s.blips.push_back(b);
		}
	}
	const Sz size = drawSize();
	const simd_float2 a = groundAt(Pt(0, 0)), b = groundAt(Pt(size.width, size.height));
	s.view_corners[0] = a.x, s.view_corners[1] = a.y, s.view_corners[2] = b.x, s.view_corners[3] = b.y;
	for (const auto& [who, o] : _selected) {
		const ron::sim::UnitView* u = unitView_o(who, o);
		if (!u) continue;
		hud::Object ob;
		ob.who = who, ob.o = o, ob.type = u->type, ob.hp = u->hit_points, ob.max_hp = u->max_hit_points, ob.own = who == me;
		const uint8_t* tc = kUnitTeamColors[std::clamp(u->color, 0, 8)];
		ob.rgb[0] = tc[0], ob.rgb[1] = tc[1], ob.rgb[2] = tc[2];
		ob.name = typeName(u->type) + collectionLabel(*u);
		unitIcon_who_o_into_col_row_x_y(u->type, who, o, ob.tex_id, ob.tex_col, ob.tex_row, ob.tex_x, ob.tex_y);
		s.selection.push_back(ob);
	}
	for (const auto& [who, o] : _selectedBuilds) {
		const ron::sim::BuildView* v = buildView_o(who, o);
		if (!v) continue;
		hud::Object ob;
		ob.building = true;
		ob.who = who, ob.o = o, ob.type = v->type, ob.hp = v->hit_points, ob.max_hp = v->max_hit_points, ob.own = who == me;
		const uint8_t* tc = kUnitTeamColors[std::clamp(v->color, 0, 8)];
		ob.rgb[0] = tc[0], ob.rgb[1] = tc[1], ob.rgb[2] = tc[2];
		ob.name = typeName(v->type);
		if (_selectedBuilds.size() == 1 && _selected.empty()) ob.staffing = staffing(who, o);
		const ron::sim::Type& T = _game->type(v->type);
		ob.tex_id = ron::sim::to_utf8(T.tex.id), ob.tex_col = T.tex.col, ob.tex_row = T.tex.row;
		ob.tex_x = T.tex.x > 0 ? T.tex.x : -1, ob.tex_y = T.tex.y > 0 ? T.tex.y : -1;
		if (!v->active && v->construct_time > 0) ob.progress = std::clamp(v->job_counter * 100 / v->construct_time, 0, 100), ob.building_site = true;
		for (const auto& q : v->queue) {
			hud::QueueItem qi;
			qi.type = q.type;
			qi.percent = q.time > 0 ? std::clamp(int(int64_t(q.job_counter) * 100 / q.time), 0, 100) : 0;
			if (ron::sim::is_unit_type(q.type)) unitIcon_who_o_into_col_row_x_y(q.type, who, -1, qi.tex_id, qi.tex_col, qi.tex_row, qi.tex_x, qi.tex_y);
			else {
				const ron::sim::Type& Q = _game->type(q.type);
				qi.tex_id = ron::sim::to_utf8(Q.tex.id), qi.tex_col = Q.tex.col, qi.tex_row = Q.tex.row;
			}
			qi.name = typeName(q.type);
			ob.queue.push_back(qi);
		}
		ob.repeat = v->repeat;
		s.selection.push_back(ob);
	}
	if (_game && s.selection.size() == 1) combat_stats(*_game, me, s.selection.front());
	s.options = hudOptions();
	if (_game && _selectedBuilds.size() == 1 && _selectedBuilds.front().first == me) {
		// IFaceMain: a finished own Library replaces the command card with IFaceLibrary.
		const ron::sim::BuildView* v = buildView_o(me, _selectedBuilds.front().second);
		if (v && v->type == 435 && v->active) s.library = hud_library(_game.get(), me, _selectedBuilds.front().second);
	}
	if (_game && _selectedBuilds.size() == 1) {
		// options_disabled (building half): the message replaces the card / library; only EJECT_ALL, ALARM, ALL_CLEAR,
		// BACK_TO_WORK, GATHER and DISBAND stay, forced into row 3.
		const auto [bw, bo] = _selectedBuilds.front();
		int32_t left = -1;
		if (const ron::sim::Build* b = _game->build(bw, bo)) s.disabled = ron::sim::build_options_disabled(*_game, *b, &left);
		if (s.disabled) {
			// IFaceOptions strings (IFaceLibrary has its own copies with the same text at 0x9cb8..0x9d08).
			static const uint32_t kMsg[6] = {0, 0xa0c8, 0xa0a0, 0xa0b4, 0xa08c, 0xa0dc};
			s.disabled_msg = locStrings().translated_at_offset(kMsg[s.disabled]);
			if (s.disabled == 1 && left >= 0) {
				// say_short_timer: m:ss (15 frames per second).
				const int secs = (left + 14) / 15;
				s.disabled_msg += strf(" %d:%02d", secs / 60, secs % 60);
			}
			std::vector<hud::Option> keep;
			bool used[5] = {};
			for (hud::Option o : s.options) {
				const int k = o.option;
				if (k != hud::kOptEjectAll && k != hud::kOptAlarm && k != hud::kOptAllClear && k != hud::kOptBackToWork &&
				    k != hud::kOptGather && k != hud::kOptDisband)
					continue;
				int x = o.grid_x >= 0 && o.grid_x < 5 && !used[o.grid_x] ? o.grid_x : -1;
				for (int i = 0; x < 0 && i < 5; i++)
					if (!used[i]) x = i;
				if (x < 0) break;
				used[x] = true;
				o.grid_x = x, o.grid_y = 3;
				keep.push_back(o);
			}
			s.options = keep;
		}
	}
	s.object_tip = [this, collectionLabel](int x, int y, hud::Tip& tip, int& id) -> bool {
		// OPTION_MOUSEOVER_OBJECT: name, owner, hit points of the visible unit or building under the mouse.
		if (!_game || _placeType >= 0) return false;
		int32_t who = -1, o = -1, type = -1;
		if (!pickAt_who_o_type(Pt(x, y), who, o, type)) {
			// No unit or building: a resource, then the border or the land.
			const simd_float2 g = groundAt(toDrawable(Pt(x, y)));
			if (resourceTip(g, tip, id)) return true;
			if (borderTip(g, tip) || landTip(g, tip)) {
				id = 0x20000000 | (int(g.x) / 192) * 4096 + int(g.y) / 192;
				return true;
			}
			return false;
		}
		if (type < 0 || type >= ron::sim::kNumTypes) return false;
		tip.title = "{" + ron::sim::to_utf8(_game->type(type).display_name) + "}";
		if (who >= 0 && who < int(_game->leaders.size()) && !_game->leaders[size_t(who)].name.empty())
			tip.title += " (" + _game->leaders[size_t(who)].name + ")";
		int hp = 0, mhp = 0;
		if (const ron::sim::UnitView* u = unitView_o(who, o)) {
			hp = u->hit_points, mhp = u->max_hit_points;
			tip.title += collectionLabel(*u);
		} else if (const ron::sim::BuildView* b = buildView_o(who, o)) hp = b->hit_points, mhp = b->max_hit_points;
		if (mhp > 0) tip.lines.push_back(strf("Hit Points: %d/%d", hp, mhp));
		if (_game->type(type).kind == ron::sim::Kind::Build) {
			const std::string slots = staffing(who, o);
			if (!slots.empty()) tip.lines.push_back(slots);
		}
		if (who == localPlayer()) describeType(type, tip);
		id = who * 65536 + o;
		return true;
	};
	s.panel_tip = [this](int option, int index, hud::Tip& tip) { return panelTip(option, index, tip); };
	s.describe = [this](const hud::Option& o, hud::Tip& tip) {
		// Options::describe @724460: a type's name and its cost (Scene::set_good_required: {*1#ICONn amount} when
		// affordable, {*2...} when not, ", " between goods, in " (Cost: ...)").
		if (!_game || o.object < 0 || o.object >= ron::sim::kNumTypes) return;
		if (o.option == hud::kOptDiplo || o.option == 180) return;  // the object is a leader / a tribe (StatWin lines)
		if (o.option == 166) {
			// OPTION_QUEUE: the queued item's name (the option's DESC stays as the line), no cost.
			tip.title = "{" + ron::sim::to_utf8(_game->type(o.object).display_name) + "}";
			return;
		}
		if (o.option == hud::kOptBuy || o.option == hud::kOptSell) {
			// Options::describe @724460, BUY / SELL (@724af4), by the help verbosity v (prefs +0x14, message_detail):
			//   Alt: "{Buy all $GOODTYPE0}"-like lines 0xd3b8 (v >= 2) / 0xd3cc, sell 0xd3e0 / 0xd3f4;
			//   Shift (500), or no market access (100): 0xd408 / 0xd41c, sell 0xd430 / 0xd444, with the lot size;
			//   else 100 at the current price: 0xd458 (v >= 3) / 0xd46c (v >= 2) / 0xd480, sell 0xd494 / 0xd4a8 / 0xd4bc.
			const ron::StringTables* loc = &locStrings();
			const int me = localPlayer();
			const bool buy = o.option == hud::kOptBuy;
			const int v = opt::get("message_detail");
			const bool alt = (_keys[0x12] & 0x80) != 0, shift = (_keys[0x10] & 0x80) != 0;
			const bool trade = ron::sim::can_buy_sell(*_game, me);
			std::string t;
			int32_t lot = 100;
			bool price = false;
			if (alt) t = loc->translated_at_offset(buy ? (v >= 2 ? 0xd3b8 : 0xd3cc) : (v >= 2 ? 0xd3e0 : 0xd3f4));
			else if (shift || !trade) {
				if (shift) lot = 500;
				t = loc->translated_at_offset(buy ? (v >= 2 ? 0xd408 : 0xd41c) : (v >= 2 ? 0xd430 : 0xd444));
			} else {
				price = true;
				t = loc->translated_at_offset(buy ? (v >= 3 ? 0xd458 : v >= 2 ? 0xd46c : 0xd480)
				                                  : (v >= 3 ? 0xd494 : v >= 2 ? 0xd4a8 : 0xd4bc));
			}
			int32_t pb = 0, ps = 0;
			if (price) ron::sim::calc_market_prices(*_game, me, o.object, &pb, &ps);
			auto subst = [&](const std::string& key, const std::string& val) {
				const size_t i = t.find(key);
				if (i != std::string::npos) t.replace(i, key.size(), val);
			};
			subst("$NUMBER0", std::to_string(lot));
			subst("$NUMBER1", std::to_string(buy ? pb : ps));
			subst("$GOODTYPE0", ron::sim::to_utf8(_game->type(o.object).display_name));
			tip.title = t;
			tip.lines.clear();
			return;
		}
		const ron::sim::Type& T = _game->type(o.object);
		if (!T.loaded) return;
		const std::string name = ron::sim::to_utf8(T.display_name);
		if (!name.empty()) tip.title = "{" + name + "}";
		if (o.option == cmdcard::kOptSpell) {
			describeType(o.object, tip);
			return;  // spells cost mana, not goods
		}
		const int me = localPlayer();
		const int32_t bo = o.option == hud::kOptTrain || o.option == hud::kOptResearch
		                       ? (_selectedBuilds.empty() ? -1 : _selectedBuilds.front().second) : -1;
		const ron::sim::Leader& L = _game->leaders[size_t(me)];
		std::string goods;
		for (int k = 0; k < 6; k++) {
			const int32_t c = ron::sim::get_cost(*_game, o.object, k, me, bo, -1, 0, 1, -1);
			if (c <= 0) continue;
			if (!goods.empty()) goods += ", ";
			goods += std::string(L.bucket[size_t(k)] >= c ? "{*1" : "{*2") + "#ICON" + std::to_string(k + 1) + " " + std::to_string(c) + "}";
		}
		if (!goods.empty()) tip.cost = " (Cost: " + goods + ")";
		// KeyMap::get_hotkey_string: the key that runs this button, after the name.
		const int kopt = o.option == cmdcard::kOptPlaceBuild ? 0 : o.option;
		const std::string hk = keymap::hotkey_for(kopt, o.object);
		if (!hk.empty() && !tip.title.empty()) tip.title += " [[" + hk + "]]";
		_hud.set_hotkey_text(hk);
		if (o.option == cmdcard::kOptPlaceBuild || o.option == hud::kOptTrain || o.option == hud::kOptResearch)
			describeType(o.object, tip);
	};
	s.res = hud_resources(_game.get(), me);
	s.minilib = hud_mini_library(_game.get(), me);
	if (_flashStamp != 0 && int(_timeMs / 66.0) - _flashStamp <= 7) s.res.flash = _flashFlags;
	if (_game && me >= 0 && me < int(_game->leaders.size())) {
		const ron::sim::Leader& L = _game->leaders[size_t(me)];
		std::string nation;
		if (_simRules && L.tribe >= 0 && size_t(L.tribe) < _simRules->tribes.size()) nation = ron::sim::to_utf8(_simRules->tribes[size_t(L.tribe)].name);
		// The age name: the age tech's display name (Classical = 544 .. Information = 550); Ancient has no tech.
		const std::string age = L.age >= 1 && L.age <= 7 ? typeName(543 + L.age) : std::string("Ancient Age");
		s.caption = nation.empty() ? age : nation + " - " + age;
		int bc = 0;
		if (_simRules && L.tribe >= 0 && size_t(L.tribe) < _simRules->tribes.size()) bc = _simRules->tribes[size_t(L.tribe)].build_continent;
		_ui.set_skin(ron::iface_skin_code(L.age, bc));
	}
	if (_game && _statShown && _statMode == 0) fillStatLines(s.stats);
	if (_game && _statShown && _statMode != 0) fillStatEntries(s.stat_entries);
	s.stat_mode = _statMode;
	s.frame = _game ? _game->frame : 0;
	s.viewer = _game ? localPlayer() : -1;
	s.viewer_tribe = s.viewer >= 0 && s.viewer < 8 ? _game->leaders[size_t(s.viewer)].tribe : -1;
	s.paused = _paused;
	s.speed = _speed;
	s.cannon = 0, s.cannon_left = -1;
	if (_game && _game->info.cannon_times > 0 && localPlayer() >= 0) {
		const int left = _game->leaders[size_t(localPlayer())].cannon_times;
		s.cannon_left = left;
		if (g_lan) s.cannon = left == 0 || _game->cannon_time_who >= 0 ? 1 : 2;
	}
	s.graphic_tick = int(_timeMs / 66.0);
	if (const ron::sim::ScriptPresentation* p = pres()) {
		s.highlight = p->highlight_active;
		s.hilite_option = p->hilite_option >= 0 ? p->hilite_option : _hiliteOverride;
		s.hilite_object = p->hilite_object;
		if (s.highlight) {
			static std::string highlight_tex;
			if (highlight_tex.empty()) {
				// effects_graphics.xml BUTTONHIGHLIGHT (GraphicPieces::button_high_light).
				std::string file = "art/tutorial_button_highlight_01.tga";
				try {
					ron::for_each_element(ron::parse_xml(_files->read_text("Data/effects_graphics.xml")), "BUTTONHIGHLIGHT",
					                      [&](const ron::XmlElement& e) { file = ron::normalize_game_path(e.get("file")); });
				} catch (const std::exception&) {
				}
				_ui.file_texture(file, &highlight_tex);
			}
			s.highlight_tex = highlight_tex;
		}
	}
	if (_sviewOn) {
		s.pings = _sview.pings();
		if (!s.pings.empty()) _ui.file_texture("art/AttackAlertCircle1.tga", &s.ping_tex);  // EFFECTS/MINIMAP/PING "default"
	}
	return s;
}

void MapRenderer::encodeHud_width_height(rg::Encoder& enc, size_t w, size_t h) {
	if (!_uiReady) return;
	const float sc = _uiScale > 0 ? _uiScale : 1;
	_uiW = int(std::lround(double(w) / sc));
	_uiH = int(std::lround(double(h) / sc));
	if (!_hudOn) {  // H: no interface, but the game menu still shows
		if (!_gameMenu) return;
		_ui.begin(_uiW, _uiH, sc);
		drawGameMenu();
		_ui.encode(int(w), int(h));
		return;
	}
	updateMinimapFog();
	if (_game && _game->frame % 15 == 0) updateMinimapTerritory();
	_hudState = makeHudState();
	_ui.begin(_uiW, _uiH, sc);
	_hud.layout(_uiW, _uiH);
	if (!hudVisible()) {  // ui_hide (or H): only the script layers
		if (_sviewOn) _sview.draw(_ui, pres(), scriptEnv());
		if (g_ctw) _ctwWin.draw(_ui, _uiW, _uiH, scriptEnv().project);
		drawChat();
		drawDiplo();
		drawGameMenu();
		_ui.encode(int(w), int(h));
		return;
	}
	if (_boxing) {
		// The drag box (post-tonemap, Scene::render step 10): a white frame.
		const double x0 = std::min(_press.x, _mouse.x), y0 = std::min(_press.y, _mouse.y);
		_ui.frame(float(std::floor(x0)), float(std::floor(y0)), float(std::fabs(_mouse.x - _press.x)), float(std::fabs(_mouse.y - _press.y)), 0xFFFFFFFF);
	}
	if (_editor) {  // the editor's panels replace the game interface
		drawEditor();
		drawEditorAsk();
		drawGameMenu();
		_ui.encode(int(w), int(h));
		return;
	}
	_hud.draw(_ui, _hudState);
	// MessageWin, AnimNotice, ScreenArrowSpline, the modal windows (docs/ui-port.md "Script UI").
	if (_sviewOn) _sview.draw(_ui, pres(), scriptEnv());
	if (g_ctw) _ctwWin.draw(_ui, _uiW, _uiH, scriptEnv().project);
	drawChat();
	drawDiplo();
	drawGameMenu();
	_ui.encode(int(w), int(h));
}

// ---------------------------------------------------------------- the game menu (docs/ui-port.md "Front end")

// MainMenu::go @599e70 (re/decomp/gamemenu): Return to Game, Options, Save Game (the interface visible), Load Game
// (solo), Game Stats (once out of the game), Show Tips, Resign Game / Resign Scenario (still playing), Quit Game
// (Quit to Tutorial Menu in a tutorial). Labels: loc_str_array 0xcb5c... (translated_strings.xml).
std::vector<MapRenderer::GmItem> MapRenderer::gameMenuItems() {
	const ron::StringTables& L = locStrings();
	auto t = [&](uint32_t off, const char* en) {
		const std::string s = L.translated_at_offset(off);
		return s.empty() ? std::string(en) : s;
	};
	if (_gameMenu == 5) return achieveItems();
	if (_gameMenu == 4) return {{30, L.lookup_any("Previous Tip")}, {31, L.lookup_any("Next Tip")}, {32, L.lookup_any("Close")}};
	if (_gameMenu == 2) {
		// ENDGAMEWIN BUTTON titles (examine_map, achievements, view_playback, quit).
		auto b = [&](const char* en) {
			const std::string s = L.lookup_any(en);
			return s.empty() ? std::string(en) : s;
		};
		return {{23, b("Examine Map")}, {24, b("Game Stats")}, {25, b("View Playback")}, {20, b("Quit")}};
	}
	std::vector<GmItem> v;
	v.push_back({0, t(0xcb5c, "Return to Game")});
	v.push_back({1, t(0xcb70, "Options")});
	const bool out = _sviewOn && _sview.game_is_over();
	if (!g_lan) {
		if (hudVisible()) v.push_back({2, t(0xcb84, "Save Game")});
		v.push_back({3, t(0xcb98, "Load Game")});
	}
	if (out) v.push_back({5, t(0x1309c, "Game Stats")});
	v.push_back({6, t(0xcbc0, "Show Tips")});
	const bool scenario = _scenarioArg.find("random:") == std::string::npos &&
	                      _scenarioArg.find("skirmish") == std::string::npos;
	if (!out) v.push_back({4, scenario ? t(0xcbd4, "Resign Scenario") : t(0xcbe8, "Resign Game")});
	const bool tutorial = _scenarioArg.find("Tutorial") != std::string::npos || _scenarioArg.find("tutorial") != std::string::npos;
	v.push_back({9, tutorial ? t(0xcc10, "Quit to Tutorial Menu") : t(0xcc38, "Quit Game")});
	return v;
}

// OPTION_OPTIONS (F11) and the game menu's Options: the options window over the game (the game waits).
void MapRenderer::openOptions() {
	if (!_uiReady) return;
	if (!_opts) {
		_opts = std::make_unique<OptionsWin>();
		if (!_opts->init(*_files, _ui, &locStrings(), host, true)) {
			_opts.reset();
			return;
		}
		_opts->onClose = [this](bool saved) {
			_gameMenu = 0, _lastFrame = 0;
			if (saved) {
				applyOptions();
				sendLeaderOptions();
			}
		};
		_opts->onDisplay = [this]() {
			if (host) host->set_fullscreen(prefs::get_int("Fullscreen", 0) != 0);
		};
		_opts->askText = [](const std::string&, const std::string&, std::function<void(const std::string&)>) {};
	}
	_gameMenu = 3;
	_pressing = _boxing = _hudPress = _rightPress = false;
	_opts->show();
}

// The settings the game reads (Options > Game / Mouse / Graphics), as PlayerProfile::prefs does.
void MapRenderer::applyOptions() {
	if (!g_lan) _speed = std::clamp(opt::get("game_speed"), 0, 3);
	_relationColors = opt::on("friend_foe_color");
	_hud.set_verbosity(opt::get("message_detail"));
	if (_audio) {
		_audio->set_volumes(opt::get("fx_volume") / 255.0f, opt::get("fx_volume") / 255.0f,
		                    opt::on("allow_in_game_music") ? opt::get("music_volume") / 255.0f : 0.0f);
	}
	if (_uiReady) updateMinimapTerritory();
}

// LeaderOption::synch_with_prefs @6f1b50 + LEADER_OPTIONS: auto citizens, their delay, building stances and the flags
// (1 craft as group, 2 scouts auto transport, 8 siege deploys when idle, 0x10 auto cast, 0x20 auto all-clear).
void MapRenderer::sendLeaderOptions() {
	if (!_game) return;
	const int me = localPlayer();
	if (me < 0 || me >= ron::sim::kNumLeaders) return;
	uint32_t flags = 0;
	if (opt::on("craft_as_group")) flags |= 1;
	if (opt::on("auto_transport")) flags |= 2;
	if (opt::on("auto_deploy")) flags |= 8;
	if (opt::on("auto_cast")) flags |= 0x10;
	if (opt::on("auto_all_clear")) flags |= 0x20;
	issueAs_block(me, [&]() -> bool {
		return _cm.issue_leader_options(opt::get("auto_peasants"), opt::get("auto_peasants_timing") != 0 ? 2 : 0,
		                                opt::get("building_stances"), flags);
	});
}

// Show Tips (TipWin): help.xml TIPS / T0..T72, Previous Tip / Next Tip.
void MapRenderer::showTip(int step) {
	if (_tips.empty()) {
		try {
			const std::string t = ron::read_localised(*_files, "help.xml", ron::current_language());
			const size_t a = t.find("<TIPS"), b = t.find("</TIPS>", a);
			for (size_t i = a; a != std::string::npos && (i = t.find("<STRING>", i)) != std::string::npos && i < b;) {
				const size_t e = t.find("</STRING>", i);
				std::string raw = t.substr(i + 8, e - i - 8), out;
				bool sp = false;
				for (char c : raw) {
					if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
						if (!out.empty()) sp = true;
					} else {
						if (sp) out += ' ';
						sp = false;
						out += c;
					}
				}
				_tips.push_back(out);
				i = e;
			}
		} catch (const std::exception&) {
		}
		if (_tips.empty()) return;
	}
	const int n = int(_tips.size());
	_tip = _tip < 0 ? prefs::get_int("TipIndex", 0) % n : ((_tip + step) % n + n) % n;
	prefs::set_int("TipIndex", (_tip + 1) % n);  // the next session starts on the following tip
	_gameMenu = 4;
	_gmHover = -1, _gmPress = -1;
}

void MapRenderer::openGameMenu(int kind) {
	if (!_uiReady) return;
	if (kind == 3) return openOptions();
	if (kind == 4) return showTip(0);
	if (kind == 2) return openEndGame();
	if (kind == 5) {  // test hook: RON_GAME_MENU=5 [RON_ACHIEVE_TAB=n]
		openAchieve(0);
		if (const char* t = std::getenv("RON_ACHIEVE_TAB")) _achTab = std::clamp(std::atoi(t), 0, 12);
		return;
	}
	_gameMenu = kind;
	_gmHover = 0, _gmPress = -1;
	_pressing = _boxing = _hudPress = _rightPress = false;
}

// MainMenuBase (interface.xml MAINMENU): the 9-piece scroll background bg0..bg8, the title in font 24, a column of
// 173 x 32 buttons (butnormal / buthighlight / butdown), centred on the screen.
void MapRenderer::drawGameMenu() {
	_gmRects.clear();
	if (_gameMenu == 3) {  // the options window
		if (_opts) _opts->draw(_uiW, _uiH);
		return;
	}
	if (!_gameMenu || !_layout) return;
	if (_gameMenu == 2) return drawEndGame();
	if (_gameMenu == 5) return drawAchieve();
	const ron::XmlElement* mm = nullptr;
	for (const ron::XmlElement& c : _layout->root().children) {
		if (ron::iface_tag_is(c, "MAINMENU")) mm = &c;
	}
	const std::vector<GmItem> items = gameMenuItems();
	const int tf = _ui.font(24, -1), bf = _ui.font(14, -1);
	const ron::FontMetrics* bm = _ui.font_metrics(bf);
	const int lh = bm ? bm->line_height : 16;
	const bool tip = _gameMenu == 4;
	const int bw = 173, bh = 32, gap = 8, pad = 22, titleH = 44;
	const int w = tip ? 3 * bw + 2 * gap + pad * 2 : bw + pad * 2;
	std::vector<std::string> lines;
	if (tip && _tip >= 0 && _tip < int(_tips.size())) {
		// Word wrap (spaces; CJK text without spaces breaks per character).
		std::string line, word;
		const std::string& txt = _tips[size_t(_tip)];
		auto flush = [&]() {
			if (word.empty()) return;
			const std::string cand = line.empty() ? word : line + " " + word;
			if (!line.empty() && _ui.text_width(bf, cand) > w - pad * 2) lines.push_back(line), line = word;
			else line = cand;
			word.clear();
		};
		for (char ch : txt) {
			if (ch == ' ') flush();
			else word += ch;
		}
		flush();
		if (!line.empty()) lines.push_back(line);
	}
	const int textH = tip ? int(lines.size()) * lh + 12 : 0;
	const int h = tip ? titleH + textH + bh + pad * 2 : titleH + int(items.size()) * (bh + gap) - gap + pad * 2;
	const int x = (_uiW - w) / 2, y = (_uiH - h) / 2 - 40;
	_ui.next_window();
	_ui.fill(0, 0, float(_uiW), float(_uiH), rg::argb(90, 0, 0, 0), rg::UiType::ColorBlend);
	_ui.next_layer();
	ron::IfacePiece bg[9];
	if (mm) {
		for (int k = 0; k < 9; k++) bg[k] = ron::iface_find_piece(*mm, "bg" + std::to_string(k));
	}
	if (bg[0].valid() && bg[4].valid() && bg[8].valid()) {
		const int lw = bg[0].width, rw = bg[2].width, th = bg[0].height, bh2 = bg[6].height;
		const int cx[3] = {x, x + lw, x + w - rw}, cw[3] = {lw, w - lw - rw, rw};
		const int cy[3] = {y, y + th, y + h - bh2}, ch[3] = {th, h - th - bh2, bh2};
		for (int r = 0; r < 3; r++) {
			for (int c = 0; c < 3; c++) _ui.add(bg[r * 3 + c], float(cx[c]), float(cy[r]), float(cw[c]), float(ch[r]));
		}
	} else {
		_ui.fill(float(x), float(y), float(w), float(h), rg::argb(224, 39, 40, 43), rg::UiType::ColorBlend);
	}
	_ui.next_layer();
	std::string title = _gameMenu == 2 ? locStrings().lookup_any("Game Over")
	                    : tip          ? locStrings().translated_at_offset(0xcbc0)
	                                   : locStrings().translated_at_offset(0xcb48);
	if (title.empty()) title = _gameMenu == 2 ? "Game Over" : tip ? "Show Tips" : "Game Menu";
	_ui.text_centered(tf, title, {x, x + w, y + pad - 6, y + pad - 6 + titleH}, 0xFFFFFFFF, 0xFF000000);
	int ty = y + pad + titleH;
	for (const std::string& line : lines) {
		_ui.text(bf, line, float(x + pad), float(ty), 0xFFFFFFFF, 0xFF000000);
		ty += lh;
	}
	for (size_t i = 0; i < items.size(); i++) {
		const int bx = tip ? x + pad + int(i) * (bw + gap) : x + pad;
		const int by = tip ? y + pad + titleH + textH : y + pad + titleH + int(i) * (bh + gap);
		const ron::IfaceRect r{bx, bx + bw, by, by + bh};
		_gmRects.push_back(r);
		const char* kind = _gmPress == int(i) ? "butdown" : _gmHover == int(i) ? "buthighlight" : "butnormal";
		ron::IfacePiece p[3];
		if (mm) {
			for (int k = 0; k < 3; k++) p[k] = ron::iface_find_piece(*mm, std::string(kind) + std::to_string(k));
		}
		_ui.next_layer();
		if (p[0].valid()) _ui.expander(p[0], p[1], p[2], r);
		else _ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), rg::argb(255, 70, 70, 70));
		_ui.next_layer();
		_ui.text_centered(bf, items[i].label, r, 0xFFFFFFFF, 0xFF000000);
	}
}

int MapRenderer::gameMenuAt(Pt p) {
	for (size_t i = 0; i < _gmRects.size(); i++) {
		if (_gmRects[i].contains(int(p.x), int(p.y))) return int(i);
	}
	return -1;
}

void MapRenderer::gameMenuChoose(int i) {
	const std::vector<GmItem> items = gameMenuItems();
	if (i < 0 || size_t(i) >= items.size()) return;
	const int id = items[size_t(i)].id;
	const int from = _gameMenu;
	if (id >= 100 && id <= 112) {  // AchieveWin::on_button_clicked: a tab
		if (_achTab != id - 100 && _sviewOn) _sview.play_global("ACHIEVEMENTS_BUTTON", scriptCallbacks());
		_achTab = id - 100;
		return;
	}
	if (id >= 114 && id < 114 + 8) {  // AchieveGraphPane::on_spot_left_click: show / hide a player's line
		_achHidden ^= 1u << (id - 114);
		return;
	}
	_gameMenu = 0;
	_lastFrame = 0;  // no catch-up after the pause
	switch (id) {
		case 1: openOptions(); break;
		case 2: {
			// The saves folder, named after the scenario and the wall-clock time.
			std::time_t now = std::time(nullptr);
			char stamp[32];
			std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H.%M.%S", std::localtime(&now));
			std::string name = _scenarioArg;
			if (const size_t k = name.find_last_of("/\\:"); k != std::string::npos) name = name.substr(k + 1);
			if (const size_t k = name.rfind('.'); k != std::string::npos) name = name.substr(0, k);
			const std::string path = savegame::folder() + "/" + name + " " + stamp + ".ronsave";
			std::string e;
			const bool ok = saveGame(path, &e);
			if (_sviewOn) _sview.game_message(ok ? locStrings().lookup_any("Game saved.") : "The game could not be saved: " + e, ok ? 0xFFFFFFFF : 0xFFFF0000, scriptEnv());
			std::printf("save: %s\n", ok ? path.c_str() : e.c_str());
			break;
		}
		case 3:  // Load Game: the front end's saved-game list (the game ends; the list resumes a save)
			prefs::set("MenuScreen", "load");
			if (onExit) onExit(false);
			break;
		case 4:  // Resign: CommandManager::issue_resign (local seat only)
			issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_resign(); });
			break;
		case 5: case 24: openAchieve(from == 2 ? 2 : 0); break;  // Game Stats: AchieveWin
		case 113: _gameMenu = _achBack; break;                  // AchieveWin Close: back to the game-over window
		case 25:  // View Playback: the game ends, then its recording plays (App::closeGame)
			if (!playbackAvailable()) break;
			_playbackAfterQuit = true;
			if (onExit) onExit(false);
			break;
		case 6: _tip = -1, showTip(0); break;
		case 20:
			std::printf("%s\n", locStrings().internal_at_offset(0xd0ac).c_str());  // GLOG_MISC: "EndGameWin ended via quit button."
			[[fallthrough]];
		case 9:
			if (_scenarioArg.find("utorial") != std::string::npos) prefs::set("MenuScreen", "tutorials");
			if (onExit) onExit(false);
			break;
		case 22:
			if (onExit) onExit(true);
			else std::exit(0);
			break;
		case 30: showTip(-1); break;  // Previous Tip
		case 31: showTip(1); break;   // Next Tip
		default: break;               // 0 Return to Game, 21 Keep Watching, 32 Close
	}
}

void MapRenderer::gameMenuKey(const KeyEvent& e) {
	if (_gameMenu == 3) {
		if (_opts) _opts->key(e);
		return;
	}
	const uint32_t c = e.ch;
	if (_gameMenu == 5) {  // AchieveWin::on_key_click: Enter / Esc close
		if (c == '\r' || c == 3 || e.keyCode == 53) _gameMenu = _achBack, _lastFrame = 0;
		return;
	}
	if (_gameMenu == 2) {  // EndGameWin::on_key_click: Enter quits, Esc examines the map
		if (c == '\r' || c == 3) gameMenuChoose(3);
		else if (e.keyCode == 53) gameMenuChoose(0);
		return;
	}
	const int n = int(gameMenuItems().size());
	if (c == NSUpArrowFunctionKey || c == NSLeftArrowFunctionKey) _gmHover = (std::max(_gmHover, 0) + n - 1) % n;
	else if (c == NSDownArrowFunctionKey || c == NSRightArrowFunctionKey) _gmHover = (_gmHover + 1) % n;
	else if (c == '\r' || c == 3) gameMenuChoose(std::max(_gmHover, 0));
	else if (e.keyCode == 53 || e.keyCode == 109) _gameMenu = 0, _lastFrame = 0;  // Esc / F10: back to the game
}

// ---------------------------------------------------------------- building placement (docs/ui-spec.md 4.5)

void MapRenderer::startPlacement(int type) {
	_placeType = type;
	_ghostValid = false;
	_targeting = -1;
}

void MapRenderer::previewPlacementAtWorldX_y(float x, float y) {
	if (!_game || _placeType < 0) return;
	const int me = localPlayer();
	int32_t sx = int32_t(x), sy = int32_t(y);
	// BuildTypeData::snap_center + blocked_site: the same validation Group::action_build runs (no RNG draws).
	ron::sim::snap_center_who(*_game, _placeType, int32_t(x), int32_t(y), &sx, &sy, me);
	_ghostBlocked = ron::sim::blocked_site(*_game, _placeType, sx, sy, me, -1, nullptr);
	_ghostX = float(sx), _ghostY = float(sy);
	_ghostValid = true;
	if (getenv("RON_PLACE_DEBUG")) std::fprintf(stderr, "place %d at (%.0f,%.0f) -> snapped (%d,%d) size %dx%d blocked %d\n", _placeType, x, y, sx, sy,
	                                         _game->type(_placeType).x_size, _game->type(_placeType).y_size, _ghostBlocked);
}

// The footprint (BuildTypeOut::draw_template): Template Blend tiles, green checkerboard when the site is valid, orange
// for the soft blocks (city / fort distance, one-per-city, farm, wonder), red otherwise.
void MapRenderer::encodeFootprint(rg::Encoder& enc) {
	if (!_game || _placeType < 0 || !_ghostValid) return;
	const ron::sim::Type& T = _game->type(_placeType);
	const int xs = std::max(1, T.x_size), ys = std::max(1, T.y_size);
	const int tx0 = int(_ghostX) / 192 - (xs >> 1), ty0 = int(_ghostY) / 192 - (ys >> 1);
	namespace bk = ron::sim::block;
	const int32_t c = _ghostBlocked;
	const bool soft = c == bk::kOne || c == bk::kOneOther || c == bk::kFarm || c == bk::kCityDistance || c == bk::kFortDistance ||
	                  c == bk::kFortCityDistance || c == bk::kWonder;
	std::vector<ron::ColorVertex> v;
	for (int ty = ty0; ty < ty0 + ys; ty++) {
		for (int tx = tx0; tx < tx0 + xs; tx++) {
			uint8_t r = 0, g = ((tx + ty) & 1) ? 200 : 255, b = 0;
			if (c != 0) r = 255, g = soft ? 140 : 0;
			auto p = [&](int ix, int iy) {
				const float x = float(ix * 192), y = float(iy * 192);
				return ron::ColorVertex{x, y, std::max(0.0f, _terrain.sample_height(x, y)) + 6, 0, 0, 1, 0, 0, r, g, b, 0x70};
			};
			const ron::ColorVertex q[6] = {p(tx, ty), p(tx + 1, ty), p(tx, ty + 1), p(tx, ty + 1), p(tx + 1, ty), p(tx + 1, ty + 1)};
			v.insert(v.end(), q, q + 6);
		}
	}
	static const ron::RenderState& tmpl = *ron::find_render_state("Template Blend");
	rg::DrawUniforms du = rg::draw_uniforms(tmpl, matrix_identity_float4x4);
	enc.bind(tmpl, rg::VertexKind::Colored);
	enc.no_cull();
	rg::BufRef vb = rg::make_buffer(v.data(), v.size() * sizeof(ron::ColorVertex));
	enc.vertex_buffer(vb, 0);
	enc.draw_uniforms(du);
	(void)0;
	enc.texture(0, _white);
	enc.draw(rg::kTriangles, int(0), int(v.size()));
}

// Options::picked_spot: BUILD with the selected citizens; Ctrl or Shift keeps placing (Ctrl QUEUE_FIRST, Shift QUEUE_LAST).
void MapRenderer::placeAt_modifiers(Pt p, uint32_t m) {
	const simd_float2 g = groundAt(toDrawable(p));
	placeAtWorldX_y_modifiers(g.x, g.y, m);
}

void MapRenderer::placeAtWorldX_y_modifiers(float wx, float wy, uint32_t m) {
	if (!_game || _placeType < 0) return;
	const int me = localPlayer();
	const simd_float2 g = simd_make_float2(wx, wy);
	previewPlacementAtWorldX_y(wx, wy);
	std::vector<int32_t> objs;
	for (const auto& [who, o] : _selected) {
		if (who == me) objs.push_back(o);
	}
	const bool ctrl = (m & NSEventModifierFlagControl) != 0, shift = (m & NSEventModifierFlagShift) != 0;
	const ron::sim::QueuePos q = ctrl ? ron::sim::kQueueFirst : shift ? ron::sim::kQueueLast : ron::sim::kQueueNew;
	if (!objs.empty()) {
		_cm.play = me, _cm.play_who = me;
		if (_cm.issue_build(*_game, objs, _placeType, int32_t(g.x), int32_t(g.y), q)) _cm.process_turn(*_game);
		stepSimulation(0);
		_curView = ron::sim::make_view(*_game);
		syncSimBuildings();
		std::printf("build %d at (%.0f, %.0f) with %zu citizen(s): %s\n", _placeType, g.x, g.y, objs.size(), _ghostBlocked ? "blocked" : "ok");
	}
	if (!ctrl && !shift) _placeType = -1, _buildPage = -1;
}

// ---------------------------------------------------------------- commands from the card

void MapRenderer::issueAs_block(int who, const std::function<bool()>& issue) {
	if (!_game) return;
	_cm.play = who, _cm.play_who = who;
	if (issue()) _cm.process_turn(*_game);
}

std::vector<int32_t> MapRenderer::ownSelectedUnits() {
	std::vector<int32_t> v;
	for (const auto& [who, o] : _selected) {
		if (who == localPlayer()) v.push_back(o);
	}
	return v;
}

std::vector<int32_t> MapRenderer::ownSelectedBuilds() {
	std::vector<int32_t> v;
	for (const auto& [who, o] : _selectedBuilds) {
		if (who == localPlayer()) v.push_back(o);
	}
	return v;
}

void MapRenderer::runOption_object_modifiers(int option, int object, uint32_t m) {
	if (!_game) return;
	const int me = localPlayer();
	switch (option) {
		case hud::kOptMoveTo: case hud::kOptAttackTo: case hud::kOptPatrol: case hud::kOptRepair: case hud::kOptGuard:
		case hud::kOptAttackGround: case hud::kOptDisembark: _targeting = option; break;
		case hud::kOptTransport: {
			// Options::do_transport @71c500: SET_TRANSPORT to the opposite of GroupData::can_transport.
			const std::vector<int32_t> objs = ownSelectedUnits();
			const bool on = !ron::sim::units_can_transport(*_game, me, objs);
			issueAs_block(me, [&]() -> bool { return _cm.issue_set_transport(*_game, objs, on); });
			break;
		}
		case hud::kOptAdvance: commandAdvance(m); break;
		case hud::kOptAutoExplore: {
			// UNITMASK AUTO_EXPLORE (Group::action_unitmask toggles it from the first member's state).
			const std::vector<int32_t> objs = ownSelectedUnits();
			issueAs_block(me, [&]() -> bool { return _cm.issue_unitmask(*_game, objs, ron::sim::umask::kAutoExplore, true); });
			break;
		}
		case hud::kOptStance: case hud::kOptForm: {
			// STANCE / FORM: the next one (-1), the previous with Shift (-2 / FORM_BACK).
			const std::vector<int32_t> objs = ownSelectedUnits();
			const bool back = (m & NSEventModifierFlagShift) != 0;
			if (option == hud::kOptStance) issueAs_block(me, [&]() -> bool { return _cm.issue_stance(*_game, objs, back ? -2 : -1); });
			else issueAs_block(me, [&]() -> bool { return _cm.issue_form(*_game, objs, back ? ron::sim::kFormBack : ron::sim::kFormNext); });
			break;
		}
		case hud::kOptToggleMarket: case hud::kOptToggleResources: case hud::kOptToggleInfra: {
			// OPTION_TOGGLE_IFACE_*: flip the section (player_profile.market_open / resource_open / infra_open).
			const int bit = option == hud::kOptToggleMarket ? 1 : option == hud::kOptToggleResources ? 2 : 4;
			_hud.set_res_flags(_hud.res_flags() ^ bit);
			prefs::set_int("ResourcePanel", _hud.res_flags());
			break;
		}
		case hud::kOptBuy: case hud::kOptSell: {
			// OPTION_BUY / _SELL (Shift: *_500 = flags 1, Alt: *_ALL = flags 2), a lot of 100 of the good.
			const int32_t fl = (m & NSEventModifierFlagShift) ? 1 : (m & NSEventModifierFlagOption) ? 2 : 0;
			const int32_t good = object;
			if (option == hud::kOptBuy) issueAs_block(me, [&]() -> bool { return _cm.issue_buy(good, fl); });
			else issueAs_block(me, [&]() -> bool { return _cm.issue_sell(good, fl); });
			break;
		}
		case hud::kOptDiplo:
			openDiplo();
			break;
		case hud::kOptToggleIfaceMain:  // OPTION_TOGGLE_IFACE_MAIN: opened / streamlined (player_profile, kept)
			_hud.set_opened(!_hud.opened());
			prefs::set_int("HudOpened", _hud.opened() ? 1 : 0);
			break;
		case hud::kOptToggleAdvanced:
			_advancedMenu = !_advancedMenu;
			prefs::set_int("AdvancedMenu", _advancedMenu ? 1 : 0);
			break;
		case hud::kOptHalt: {
			const std::vector<int32_t> objs = ownSelectedUnits();
			issueAs_block(me, [&]() -> bool { return _cm.issue_halt(*_game, objs); });
			break;
		}
		case hud::kOptGarrison: _targeting = option; break;
		case hud::kOptAirstrike: case hud::kOptAirPatrol: _targeting = option; break;
		case hud::kOptRecall: {
			const std::vector<int32_t> objs = ownAirObjects();
			issueAs_block(me, [&]() -> bool { return _cm.issue_flight(*_game, objs, -1, -1); });
			break;
		}
		case hud::kOptEjectAll: case hud::kOptBackToWork: {
			const std::vector<int32_t> objs = ownSelectedBuilds();
			const bool work = option == hud::kOptBackToWork;
			issueAs_block(me, [&]() -> bool { return _cm.issue_eject_all(*_game, objs, work); });
			break;
		}
		case hud::kOptAlarmPeasant: case hud::kOptAlarm: case hud::kOptAllClear: {
			// ALARM: citizens take shelter (units) or the cities raise / clear their alarm (buildings).
			std::vector<int32_t> objs = ownSelectedUnits();
			if (option != hud::kOptAlarmPeasant) objs = ownSelectedBuilds();
			issueAs_block(me, [&]() -> bool { return _cm.issue_alarm(*_game, objs); });
			break;
		}
		case hud::kOptDisband: {
			// DISBAND: units die, unfinished sites are refunded, finished buildings are demolished.
			std::vector<int32_t> objs = ownSelectedUnits();
			if (objs.empty()) objs = ownSelectedBuilds();
			issueAs_block(me, [&]() -> bool { return _cm.issue_disband(*_game, objs, objs.size() > 1); });
			break;
		}
		case cmdcard::kOptSpell: {
			// Options::do_spell @71d7a0: GroupData::get_spellcaster (no member of the selection can cast it: nothing);
			// To Arms (660) needs MILITIA (66), else nothing; then, but for DISBAND / DEPOPULATE,
			// get_valid_spellcaster (none can cast it now, SpellTypeData::is_castable 3): RED feedback 0xe7b8 restock
			// supplies (638), 0xe7a4 paradrop (644), 0xe7cc to arms, else 0xe7e0, S_INVALID_ORDER.
			{
				namespace sim = ron::sim;
				const int32_t sp = object;
				// A member that may cast: valid, a unit or an active building (any building for DEPOPULATE 0x286), of the
				// spell's FROM (+0x3c) or FROM2 (+0x1dc) type or the nation's replacement of it.
				auto caster = [&](int32_t who, int32_t o, bool valid) {
					const sim::Object* ob = _game->object(who, o);
					if (!ob || !ob->alive() || !ob->ptype) return false;
					if (!ob->is_unit && !sim::is_build_active(*ob) && (valid || sp != sim::ptype::kDepopulate)) return false;
					bool match = false;
					for (int32_t f : {_game->type(sp).from, _game->type(sp).from2}) {
						if (f < 0) continue;
						const int32_t g2 = sim::tribe_can_type(*_game, who, f) ? f : sim::get_graft(*_game, who, f);
						match |= sim::type_is(*ob->ptype, f, false) || (g2 >= 0 && sim::type_is(*ob->ptype, g2, false));
					}
					return match && (!valid || sim::spell_is_castable(*_game, sp, o, who, false) == 3);
				};
				bool any = false, ok = false;
				for (const auto& [who, o] : _selected) {
					if (who != me) continue;
					any |= caster(who, o, false);
					ok |= caster(who, o, true);
				}
				if (!any) break;
				if (sp == 660 && !sim::has_tech(*_game, me, 66)) break;
				if (sp != sim::ptype::kDisband && sp != sim::ptype::kDepopulate && !ok) {
					const uint32_t off = sp == 638 ? 0xe7b8 : sp == 644 ? 0xe7a4 : sp == 660 ? 0xe7cc : 0xe7e0;
					orderFeedback(off);
					break;
				}
			}
			// SPELL: the selected units cast `object` (Group::action_spell picks the casters).
			// Options::do_spell: a spell with a target flag (spell_flags & 0xe) enters selecting_spot; the click goes
			// through picked_spot -> target_spell.
			if (_game->type(object).spell_flags & ron::sim::spell::kTargetMask) {
				_targeting = cmdcard::kOptSpell, _targetSpell = object;
				// Options::do_spell: the prompt as MessageWin instructions (bribe 0xe7f4, pilfer 0xe830, decoy 0xe808,
				// informer 0xe81c, sabotage 0xe844, paradrop 0xe858, else 0xe86c).
				const uint32_t prompt = object == 629 ? 0xe7f4 : object == 630 ? 0xe830 : object == 634 ? 0xe808
				                      : object == 639 ? 0xe81c : object == 640 ? 0xe844 : object == 644 ? 0xe858 : 0xe86c;
				if (_sviewOn) _sview.set_instructions(locStrings().translated_at_offset(prompt));
				break;
			}
			const std::vector<int32_t> objs = ownSelectedUnits();
			issueAs_block(me, [&]() -> bool { return _cm.issue_spell(*_game, objs, object); });
			break;
		}
		case hud::kOptBuild: case hud::kOptBuildMilitary: case hud::kOptBuildWonder: _buildPage = option; break;
		case 1000:
			// validate_build: a building the player cannot pay for raises ScenarioData::user_warnings bit 0.
			if (ron::sim::can_pay_cost(*_game, object, me, -1, -1, 1) <= 0) _pendingWarnings |= 1, warnResources(object, -1);
			startPlacement(object);
			break;
		case 65: _buildPage = (_buildPage + 1) % 3; break;  // NEXT
		case 66: _buildPage = -1; break;                     // BACK
		case hud::kOptCancel:
			_buildPage = -1, _placeType = -1, _targeting = -1;
			if (_sviewOn) _sview.set_instructions("");
			break;
		case hud::kOptTrain: case hud::kOptResearch: {
			// Options::exec: QUEUE_UP (Shift x5 on TRAIN).
			const std::vector<int32_t> objs = ownSelectedBuilds();
			const int n = option == hud::kOptTrain && (m & NSEventModifierFlagShift) ? 5 : 1;
			if (!validateQueueUp(objs, object)) break;
			issueAs_block(me, [&]() -> bool { return _cm.issue_queue(*_game, objs, object, n); });
			break;
		}
		default: break;
	}
}

// LeaderOut::warn_resources @6d3650 (console player only). The limiting good (TypeData::get_limiting_resource
// @667730: the one good the stockpile is short of, -1 when several are) decides the message:
// - several: the flash on every short good, "Not enough resources. You need: n Good, n Good" (loc 0xb07c, 0xb090
//   joiner, 0xb0a4 item; 0xb0b8 alone without a type) and S_NOFF_NOFF_RESOURCES;
// - one: its flash, "Not enough Good. You need n." (0xb0cc; 0xb0e0 when the cost is negative), a hint, and the good's
//   S_NOFF_NOFF_* sound. Hints: income capped (over_cap 1, not knowledge) "Research Commerce" (0xb108), then by good
//   from the player's units (gatherers at farms / camps / mines / oil, caravans trading or not, scholars inside
//   universities) and the active city buildings' gather slots (woodcutter's camps, mines, universities).
// The line is a RED MessageWin feedback.
void MapRenderer::warnResources(int32_t type, int32_t bo) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0 || me >= 8) return;
	const sim::Game& g = *_game;
	const sim::Leader& L = g.leaders[size_t(me)];
	const ron::StringTables& loc = locStrings();
	auto cost = [&](int k) { return sim::get_cost(g, type, k, me, bo, -1, 0, 1, -1); };
	auto subst = [](std::string s, const std::string& key, const std::string& v) {
		const size_t i = s.find(key);
		if (i != std::string::npos) s.replace(i, key.size(), v);
		return s;
	};
	auto good_name = [&](int k) { return sim::to_utf8(g.type(k).display_name); };
	_flashFlags = 0;
	_flashStamp = std::max(1, int(_timeMs / 66.0));
	int limiting = -1;
	if (type >= 0) {
		for (int k = 0; k < 6; k++) {
			if (sim::type_avail(g, me, k, 1) == 0 || L.bucket[size_t(k)] >= cost(k)) continue;
			if (limiting != -1) {
				limiting = -1;
				break;
			}
			limiting = k;
		}
	}
	std::string text, sound;
	if (limiting < 0) {
		if (type < 0) {
			text = loc.translated_at_offset(0xb0b8);
		} else {
			text = loc.translated_at_offset(0xb07c);
			bool first = true;
			for (int k = 0; k < 6; k++) {
				if (sim::type_avail(g, me, k, 1) == 0) continue;
				const int32_t c = cost(k);
				if (c == 0 || L.bucket[size_t(k)] >= c) continue;
				_flashFlags |= 1u << k;
				if (!first) text += loc.translated_at_offset(0xb090);
				first = false;
				text += subst(subst(loc.translated_at_offset(0xb0a4), "$NUMBER0", std::to_string(c)), "$RESOURCE0", good_name(k));
			}
		}
		sound = "NOFF_NOFF_RESOURCES";
	} else {
		const int k = limiting;
		_flashFlags |= 1u << k;
		const int32_t c = cost(k);
		text = c < 0 ? subst(loc.translated_at_offset(0xb0e0), "$GOODNAME0", good_name(k))
		             : subst(subst(loc.translated_at_offset(0xb0cc), "$GOODNAME0", good_name(k)), "$NUMBER0", std::to_string(c));
		text += loc.translated_at_offset(0xb0f4);
		// The player's units.
		int trading = 0, idle_caravans = 0, farmers = 0, woodcutters = 0, miners = 0, oilers = 0, studying = 0;
		for (int32_t o = 0; o < g.objects[size_t(me)].unit_mark; o++) {
			const sim::Unit* u = g.unit(me, o);
			if (!u || !(u->flags & sim::objflag::kValid)) continue;
			if (sim::type_is(*u->ptype, sim::ptype::kCara)) {
				const sim::Order* a = sim::get_action(*u);
				(a && a->type == sim::kTradeRoute ? trading : idle_caravans)++;
				continue;
			}
			const int32_t wt = u->ptype->type;
			if (wt < 0x32 || wt > 0x35) continue;  // ObjectData::is_worker
			if (u->on_map()) {
				const sim::Order* a = sim::get_action(*u);
				const sim::Object* t = a && a->type == sim::kGather ? g.object(a->whom, a->ox) : nullptr;
				if (!t) continue;
				switch (t->type) {
					case sim::ptype::kFarm: farmers++; break;
					case sim::ptype::kWoodcutter: woodcutters++; break;
					case sim::ptype::kMine: miners++; break;
					case sim::ptype::kOilWell: case sim::ptype::kOilPlatform: oilers++; break;
					default: break;
				}
			} else if (wt == sim::ptype::kScholars || wt == sim::ptype::kScholarsKorean) {
				const sim::Object* in = g.object(u->inside_up_who, u->inside_up);
				if (in && sim::type_is(*in->ptype, sim::ptype::kUniversity)) studying++;
			}
		}
		// The gather slots of the active buildings of the player's cities.
		int wood_slots = 0, mine_slots = 0, uni_slots = 0;
		const auto& cl = g.cities[size_t(me)];
		for (int32_t c = 0; c < L.city_mark && size_t(c) < cl.size(); c++) {
			if (!cl[size_t(c)].valid()) continue;
			for (int32_t o = cl[size_t(c)].o; o >= 0;) {
				const sim::Build* b = g.build(me, o);
				if (!b) break;
				o = b->city_down;
				if (!(b->flags & sim::objflag::kValid) || !(b->flags & sim::objflag::kActive)) continue;
				if (sim::type_is(*b->ptype, sim::ptype::kWoodcutter)) wood_slots += b->gather_max;
				else if (sim::type_is(*b->ptype, sim::ptype::kMine)) mine_slots += b->gather_max;
				else if (sim::type_is(*b->ptype, sim::ptype::kUniversity)) uni_slots += b->gather_max;
			}
		}
		if (k != 3 && L.over_cap[size_t(k)] == 1) text += loc.translated_at_offset(0xb108);
		uint32_t hint = 0;
		switch (k) {
			case 0:
				if (sim::has_tribe_bonus(g, me, 0x13)) hint = 0xb11c;
				else hint = sim::get_buildings(g, me, sim::ptype::kFarm, L.num_buildings[3]) - farmers < 3 ? 0xb144 : 0xb130;
				break;
			case 1: hint = woodcutters < wood_slots ? 0xb158 : 0xb16c; break;
			case 2:
				if (trading >= sim::get_caravan_limit(g, me, 0)) hint = 0xb1f8;
				else if (trading != 0 && !sim::has_preq(g, me, sim::etype::kTax1)) hint = 0xb20c;
				else hint = idle_caravans == 0 ? 0xb234 : 0xb220;
				break;
			case 3: hint = studying < uni_slots ? 0xb180 : 0xb194; break;
			case 4: hint = miners < mine_slots ? 0xb1d0 : 0xb1e4; break;
			case 5:
				hint = sim::get_buildings(g, me, sim::ptype::kOilWell, L.num_buildings[7]) +
				                   sim::get_buildings(g, me, sim::ptype::kOilPlatform, L.num_buildings[8]) - oilers < 3
				           ? 0xb1bc : 0xb1a8;
				break;
		}
		if (hint) text += loc.translated_at_offset(hint);
		static const char* const kSound[6] = {"NOFF_NOFF_FOOD", "NOFF_NOFF_TIMBER", "NOFF_NOFF_GOLD",
		                                      "NOFF_NOFF_KNOWLEDGE", "NOFF_NOFF_METAL", "NOFF_NOFF_OIL"};
		sound = kSound[k];
	}
	if (_sviewOn) {
		_sview.set_feedback(text, scriptEnv());
		_sview.play_global(sound, scriptCallbacks());
	}
	if (_headless) std::printf("frame %d: feedback: %s (sound %s)\n", g.frame, text.c_str(), sound.c_str());
}

void MapRenderer::handleHudAction_modifiers(const hud::Action& a, uint32_t m) {
	switch (a.kind) {
		case hud::ActionKind::MinimapLook:
			if (!(pres() && (pres()->scroll_lock_flags & 4))) lookAtX_y(a.wx, a.wy);  // scrolling_lock minimap bit
			break;
		case hud::ActionKind::MinimapOrder: orderAtWorldX_y_modifiers(a.wx, a.wy, m); break;
		case hud::ActionKind::GlobalOption: runGlobalOption_param(a.option, a.object); break;
		case hud::ActionKind::Option: runOption_object_modifiers(a.option, a.object, m); break;
		case hud::ActionKind::StatSpot: {
			// StatWin::on_spot_left_click / on_spot_right_click @7f0cb0 / @7f0db0.
			const int me = localPlayer();
			if (a.option == 0 && a.object == 0) {
				// A leader line: OPTION_DIRECT_DIPLO for a met other leader (LeaderData treaties[who] & 1).
				if (_game && me >= 0 && a.index >= 0 && a.index < 8 && a.index != me && (_game->leaders[size_t(me)].treaty(a.index) & 1)) {
					openDiplo();
					_diploWhom = a.index;
				}
			} else if (a.option == 1 && a.index >= 0 && a.index < 10) {
				// A group line: the console key of group n ('0' + n). Left: Shift held -> Shift+n (add), else n
				// (recall); right: Shift held -> Shift+n, else Ctrl+n (store).
				static const unsigned short codes[10] = {29, 18, 19, 20, 21, 23, 22, 26, 28, 25};
				KeyEvent e;
				e.keyCode = codes[a.index];
				const bool shift = (m & NSEventModifierFlagShift) != 0;
				e.modifierFlags = shift ? NSEventModifierFlagShift : a.object ? NSEventModifierFlagControl : 0;
				handleGroupKey(e);
			} else if (a.option == 2 && a.object == 0 && a.index >= 0) {
				runGlobalOption_param(101, a.index);  // OPTION_CYCLE_BUILDING / type
			}
			break;
		}
		case hud::ActionKind::SelectIndex: {
			if (a.index < int(_hudState.selection.size())) {
				const hud::Object& o = _hudState.selection[size_t(a.index)];
				_selected.clear(), _selectedBuilds.clear();
				(o.building ? _selectedBuilds : _selected).push_back({o.who, o.o});
				selectionChanged();
			}
			break;
		}
		case hud::ActionKind::MiniLibToggle:
			// IFaceMiniLibrary::toggle (player_profile.mini_lib_open), S_COLLAPSE_INTERFACE.
			_hud.set_mini_lib_open(!_hud.mini_lib_open());
			prefs::set_int("MiniLibraryOpen", _hud.mini_lib_open() ? 1 : 0);
			break;
		case hud::ActionKind::MiniLibResearch: {
			// on_button_clicked @00813d10: QUEUE_UP the type at the player's first library.
			const int me = localPlayer();
			const int32_t lib = _game ? ron::sim::get_first_library(*_game, me) : -1;
			if (lib >= 0) {
				const std::vector<int32_t> objs{lib};
				if (ron::sim::can_pay_cost(*_game, a.object, me, -1, lib, 1) <= 0) {
					_pendingWarnings |= 1;
					warnResources(a.object, lib);
				}
				issueAs_block(me, [&]() -> bool { return _cm.issue_queue(*_game, objs, a.object, 1); });
			}
			break;
		}
		case hud::ActionKind::QueueItem: {
			// OPTION_QUEUE: remove the clicked queue item.
			if (!_selectedBuilds.empty() && _selectedBuilds.front().first == localPlayer()) {
				const int32_t o = _selectedBuilds.front().second;
				const int idx = a.index;
				issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_unqueue(*_game, o, idx); });
			}
			break;
		}
		default: break;
	}
}

void MapRenderer::selectionChanged() {
	_buildPage = -1, _targeting = -1, _placeType = -1;
	updateTitle();
}

// A right-click order at a world point: units move (MOVE_TO; Shift QUEUE_LAST, Alt QUEUE_FIRST); own buildings set their
// rally point (GATHER_POINT).
void MapRenderer::orderAtWorldX_y_modifiers(float x, float y, uint32_t m, int kind) {
	if (!_game) return;
	const int me = localPlayer();
	const int32_t ix = int32_t(std::lround(std::clamp(x, 0.0f, _mesh.width - 1))), iy = int32_t(std::lround(std::clamp(y, 0.0f, _mesh.height - 1)));
	const ron::sim::QueuePos q = (m & NSEventModifierFlagShift) ? ron::sim::kQueueLast : (m & NSEventModifierFlagOption) ? ron::sim::kQueueFirst
	                                                                                                                     : ron::sim::kQueueNew;
	if (!_selected.empty()) {
		const std::vector<int32_t> objs = ownSelectedUnits();
		if (kind == 0) issueAs_block(me, [&]() -> bool { return _cm.issue_patrol(*_game, objs, ix, iy, q); });
		else issueAs_block(me, [&]() -> bool { return _cm.issue_move_to(*_game, objs, ix, iy, q, -1, false, 0, kind); });
	} else if (!_selectedBuilds.empty()) {
		const std::vector<int32_t> objs = ownSelectedBuilds();
		const bool add = (m & NSEventModifierFlagShift) != 0;
		issueAs_block(me, [&]() -> bool { return _cm.issue_gather_point(*_game, objs, ix, iy, 0, add); });
		std::printf("rally %zu building(s) at (%d, %d)\n", objs.size(), ix, iy);
	}
}

// Options::describe @724460 (title) + Scene::set_help_type @8be140 (help key, verbosity >= 2) for the panel spots.
//   OPTION_STATX 176: "#ICONn {name}" (0 pop cap #ICON20 0xe36c, 1 commerce cap #ICON21 0xe380 + ": " + 0xe394 "no
//     more than +N every M seconds", 2 city cap #ICON22 0xe3a8, 3..8 the wealth, food, timber, metal, knowledge, oil
//     infrastructure #ICON9 / 7 / 8 / 11 / 10 / 12 0xe3bc..0xe420); help CAPS/POPCAP ($NUMBER0 pop, $NUMBER1 cap),
//     RESCAP, CITYCAP, CARAVANCAP, FOODCAP, WOODCAP, METALCAP, KNOWLEDGECAP, OILCAP.
//   OPTION_GOOD 165: "#ICONg name: " then, for the six basic goods, 0xe150 "gathering +N every M seconds" (N = income /
//     16 rounded, M = gather_rate / 15 x 100 / (100 + gather handicap), x 2/3 in turbo resources, knowledge x 4/3 or
//     x 2 with tech costs 5..6 / 7+). Not ported: say_income_bonus and the support / stock lines after it.
//   OPTION_UNIT_INFO 192: the stat's name (jump table @72bbdc over 0xe448.. by 0x14) and STATS/<key>.
// MouseOver spot ids: STATX 0 / 1 / 2 the top strip caps, 3 caravans, 4 farmers, 5 woodcutters, 6 miners, 7 scholars,
// 8 oil; UNIT_INFO 0 armor, 1 attack, 2 anti-air, 3 range...
bool MapRenderer::panelTip(int option, int index, hud::Tip& tip) {
	namespace sim = ron::sim;
	if (!_game) return false;
	const int me = localPlayer();
	if (me < 0) return false;
	const ron::StringTables& loc = locStrings();
	auto L = [&](uint32_t off) { return loc.translated_at_offset(off); };
	const bool help = _hud.verbosity() >= 2;
	int nums[2] = {0, 0};
	const sim::Leader& ld = _game->leaders[size_t(me)];
	// gather_rate frames in seconds (15 frames a second), scaled by the gather handicap and the turbo rules.
	auto gather_secs = [&](int good) {
		static const int k_gr = sim::constant_offset("gather_rate");
		int32_t secs = (k_gr >= 0 ? _game->rules->constants.at(uint32_t(k_gr)) : 0) / 15 * 100 / (100 + sim::get_gather_handicap(*_game, me));
		if ((_game->info.flags & 2) || _game->info.game_rules == 9) secs = secs * 2 / 3;
		const int tc = _game->info.tech_cost;
		if (good == 3 && tc > 1 && tc > 4) secs = tc <= 6 ? secs * 4 / 3 : secs * 2;
		return secs;
	};
	auto subst = [](std::string t, int n0, int n1) {
		for (size_t p; (p = t.find("$NUMBER0")) != std::string::npos;) t.replace(p, 8, std::to_string(n0));
		for (size_t p; (p = t.find("$NUMBER1")) != std::string::npos;) t.replace(p, 8, std::to_string(n1));
		return t;
	};
	if (option == 176 && index >= 0 && index <= 8) {
		static const int icons[9] = {20, 21, 22, 9, 7, 8, 11, 10, 12};
		static const uint32_t names[9] = {0xe36c, 0xe380, 0xe3a8, 0xe3bc, 0xe3d0, 0xe3e4, 0xe3f8, 0xe40c, 0xe420};
		static const char* keys[9] = {"POPCAP", "RESCAP", "CITYCAP", "CARAVANCAP", "FOODCAP", "WOODCAP", "METALCAP", "KNOWLEDGECAP", "OILCAP"};
		tip.title = "#ICON" + std::to_string(icons[index]) + L(0xd50c) + L(names[index]);
		if (index == 1) {
			int32_t cap = ld.resource_cap[0];
			for (int k = 1; k < 6; k++) cap = std::min(cap, ld.resource_cap[size_t(k)]);
			tip.title += L(0xdb38) + subst(L(0xe394), cap / 16, gather_secs(0));
		}
		if (index == 0) nums[0] = _hudState.res.pop, nums[1] = _hudState.res.pop_cap;
		if (help) _hud.help_key(keys[index], tip, nums);
		return true;
	}
	if (option == 165 && index >= 0 && index < 50) {
		tip.title = "#ICON" + std::to_string(index + 1) + L(0xd50c) + sim::to_utf8(_game->type(index).display_name) + L(0xdb38);
		if (index < 6) {
			const int rate = (ld.income[size_t(index)] + 8) / 16;
			tip.lines.push_back(subst(L(0xe150), rate, gather_secs(index)));
			_hud.good_help(index, tip, ld.bucket[size_t(index)], rate);
		}
		return true;
	}
	if (option == 192 && index >= 0 && index < 24) {
		// Title jump table @72bbdc (stat -> 0xe448 + 0x14 n) and set_help_type case 0x61 (STATS/...).
		static const int title_n[24] = {2, 0, 1, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 21, 16, 17, 18, 19, 20, 3, 4, 21, 21};
		static const char* keys[24] = {"STATARMOR", "STATATTACK", "STATANTIAIR", "STATRANGE", "STATCLOAK", "STATBLOWNCLOAK",
		                               "STATENTRENCHED", "STATGARRISON", "STATPOWER", "STATCRAFT", "STATSUPPLIES", "STATDECOY",
		                               "STATAIRBASE", "STATSPLASH", "INFORMERMINE", "STATBUILDINGS", "STATINSUPPLY",
		                               "STATOUTOFSUPPLY", "STATATTRITION", "STATRADIUS", "STATHITPOINTS", "STATSUPPORT",
		                               "STATGARRISONQ", "INFORMERMINE"};
		tip.title = L(0xe448 + 0x14 * uint32_t(title_n[index]));
		if (help) _hud.help_key(keys[index], tip, nums);
		return true;
	}
	return false;
}

// Keep resources out of the unit hit test so they never intercept merchant or fishing orders.
// Oil retains its land / sea-specific help in landTip.
bool MapRenderer::resourceTip(simd_float2 g, hud::Tip& tip, int& id) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	size_t best = _game->goods.size();
	float distance = 450;  // same radius as merchantHintAtGround
	for (size_t i = 0; i < _game->goods.size(); ++i) {
		const auto& gd = _game->goods[i];
		if (gd.type == sim::ptype::kOil) continue;
		const float d = simd_distance(g, simd_make_float2(float(gd.x), float(gd.y)));
		if (d < distance && resource_visible(*_game, gd, me)) best = i, distance = d;
	}
	if (best == _game->goods.size()) return false;
	const auto& gd = _game->goods[best];
	id = 0x10000000 | int(best);
	tip.title = "{" + typeName(gd.type) + "}";
	if (_hud.verbosity() >= 2) {
		// Income for one collector, before crowding. Use the same territory test as calc_gather.
		const auto& w = _game->world;
		const int wx = sim::wcoord_of(gd.x), wy = sim::wcoord_of(gd.y);
		const bool allied = w.in_w(wx, wy) && sim::is_ally(*_game, me, w.w(wx, wy).who);
		int32_t income[6];
		sim::calc_rare(*_game, me, gd.type, income, allied);
		for (int k = 0; k < 6; ++k) {
			if (income[k] > 0) tip.lines.push_back(strf("#ICON%d +%d ", k + 1, (income[k] + 8) / 16) + typeName(k));
		}
	}
	return true;
}

// MouseOver::describe_border_info @7d2420: on a seen land wcoord (BordersOut::no_border: not open water), the owners
// (WData +0xf) of the 8 half-wcoord neighbours that differ from the cell's own, each if the viewer can see its borders,
// listed from the viewer + 1 on: "{National border}" (0xcd8c), then ": " name (0xcda0) / " and " name (0xcdb4) for
// the others; the viewer alone (when nobody else) gives the title only. Help: BORDER (verbosity >= 2).
// LeaderData::can_see_borders(who, 0) @6d5f60 for the viewer `me` (the game-over / tournament clause is left out).
static bool can_see_borders(const ron::sim::Game& g, int me, int who) {
	namespace sim = ron::sim;
	if (who >= 0 && sim::has_tribe_bonus(g, who, 0x13)) return who == me || sim::is_ally(g, me, who) || sim::has_tribe_bonus(g, me, 0x13);
	if (who == me || who < 0) return true;
	if (sim::is_ally(g, me, who) || g.info.map_style == 16 || g.info.map_style == 17) return true;
	return (g.leaders[size_t(me)].treaty(who) & 1) && sim::has_preq(g, me, 689);  // SEE_ENEMY_BORDERS
}

bool MapRenderer::borderTip(simd_float2 g, hud::Tip& tip) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0) return false;
	const sim::World& w = _game->world;
	// terrain_x / terrain_y are half-wcoords (x / 384); the cell is >> 1 of them, neighbours (t + 2 d) >> 2 of 2t.
	const int32_t hx = int32_t(g.x) / 384, hy = int32_t(g.y) / 384;
	const int32_t wx = hx >> 1, wy = hy >> 1;
	if (!w.in_w(wx, wy)) return false;
	auto open_water = [&](const sim::WData& d) { return !(d.flags & 0x100) && (d.land == 1 || d.land == 2); };
	if (open_water(w.w(wx, wy))) return false;
	if (!sim::was_seen(*_game, hx, hy, me)) return false;
	const int own = w.w(wx, wy).who;
	uint8_t marked = 0;
	for (int dx = -1; dx < 2; dx++) {
		for (int dy = -1; dy < 2; dy++) {
			if (dx == 0 && dy == 0) continue;
			const int32_t nx = (hx * 2 + dx * 2) >> 2, ny = (hy * 2 + dy * 2) >> 2;
			if (nx < 0 || ny < 0 || !w.in_w(nx, ny)) continue;
			const sim::WData& d = w.w(nx, ny);
			if (open_water(d)) continue;
			const int other = d.who;
			if (other == own) continue;
			if (own >= 0 && own < 8 && can_see_borders(*_game, me, own)) marked |= uint8_t(1u << own);
			if (other >= 0 && other < 8 && can_see_borders(*_game, me, other)) marked |= uint8_t(1u << other);
		}
	}
	const ron::StringTables& loc = locStrings();
	std::string t;
	int flags = 0;
	for (int k = 0; k < 8; k++) {
		const int l = (me + 1 + k) & 7;
		if (!(_game->leaders[size_t(l)].flags & 1) || !(marked & (1u << l))) continue;
		if (l == me) {
			if (flags) continue;
			t += loc.translated_at_offset(0xcd8c);
			flags |= 2;
			continue;
		}
		if (!flags) t += loc.translated_at_offset(0xcd8c);
		t += loc.translated_at_offset(flags ? 0xcdb4 : 0xcda0) + _game->leaders[size_t(l)].name;
		flags |= 1;
	}
	if (!flags) return false;
	tip.title = t;
	if (_hud.verbosity() >= 2) _hud.help_key("BORDER", tip, nullptr);
	return true;
}

// Console::on_mouse_move @7cef20 -> MouseOver::set_land, shown by MouseOver::describe as OPTION_LAND on a seen point:
// a mountain tile (tmask & 3 == 2) is land 5, a WData flag 0x40 cell 8, else get_land(w, 1) (a river tile, tmask
// 0x800, turns it into 9 "River"); land 7 (oil) without OIL available reads as 6, land 1 as 2; land 0 shows nothing.
// Title: the land's localised rules name (Lands +0x108), 9+ "River" (0xe614). Help (verbosity >= 2): LANDS/LANDn, + "A"
// for 5 / 8 while METAL is not available, or for 7 over the ocean.
bool MapRenderer::landTip(simd_float2 g, hud::Tip& tip) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0) return false;
	const sim::World& w = _game->world;
	const int32_t x = int32_t(g.x), y = int32_t(g.y);
	const int32_t tx = x / 0xc0, ty = y / 0xc0, wx = x / 0x300, wy = y / 0x300;
	if (!w.in_t(tx, ty) || !w.in_w(wx, wy) || !sim::was_seen(*_game, x / 384, y / 384, me)) return false;
	int land;
	bool river = false;
	if ((w.t(tx, ty) & 3) == 2) land = 5;
	else if (w.w(wx, wy).flags & 0x40) land = 8;
	else land = w.gather_land(wx, wy), river = (w.t(tx, ty) & 0x800) != 0;
	if (land == 7 && sim::type_avail(*_game, me, sim::ptype::kOil, 1) == 0) land = 6;
	if (land == 0) return false;
	if (land == 1) land = 2;
	else if (river) land = 9;
	const ron::StringTables& loc = locStrings();
	static const char* names[9] = {"Land", "Sandy", "Ocean", "Coast", "Forest", "Mountains", "Rocks", "Oil", "Cliffs"};
	tip.title = "{" + (land < 9 ? loc.lookup_any(names[land]) : loc.translated_at_offset(0xe614)) + "}";
	if (_hud.verbosity() >= 2) {
		std::string key = "LAND" + std::to_string(land);
		if ((land == 5 || land == 8) && sim::type_avail(*_game, me, sim::ptype::kMetal, 1) == 0) key += "A";
		if (land == 7 && w.is_ocean(wx, wy)) key += "A";
		_hud.help_key(key, tip, nullptr);
	}
	return true;
}

// Console::execute_at_cursor with buildings selected and an object under the cursor (find_target): an own active
// University while the selection holds a city (COUNT_TYPE 414) -> "To gain Knowledge you must build Scholars at your
// University" (0x35e8, RED, S_INVALID_ORDER), no order. A building of the selection itself without the Advanced Menu
// or One Click Garrison prefs (player_profile.prefs 2 / 0x200) -> "Right-Clicking to garrison inside same building
// only works if you turn on Advanced Options." (0x35fc), no order. Otherwise the rally point goes on the object
// (issue_gather_point at its position, action 2 on an enemy, else 1; Shift / Ctrl add a waypoint) with a GREEN ping.
bool MapRenderer::rallyOnObjectAt(Pt p, uint32_t m) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0) return false;
	const std::vector<int32_t> objs = ownSelectedBuilds();
	if (objs.empty()) return false;
	int32_t tw = -1, to = -1, tt = -1;
	if (!pickAt_who_o_type(p, tw, to, tt)) return false;
	const sim::Object* t = _game->object(tw, to);
	if (!t || !t->alive()) return false;
	if (tw == me && !t->is_unit && sim::type_is(*t->ptype, sim::ptype::kUniversity) && (t->flags & sim::objflag::kActive)) {
		bool city = false;
		for (int32_t o : objs)
			if (const sim::Build* b = _game->build(me, o)) city = city || sim::type_is(*b->ptype, sim::ptype::kVillage);
		if (city) {
			orderFeedback(0x35e8);
			if (_sviewOn) _sview.add_event(float(t->x), float(t->y), 0xFFFF0000, scriptEnv());
			return true;
		}
	}
	const bool member = tw == me && std::find(objs.begin(), objs.end(), to) != objs.end();
	if (member && !_advancedMenu && opt::get("one_click_garrison") == 0) {
		orderFeedback(0x35fc);
		if (_sviewOn) _sview.add_event(float(t->x), float(t->y), 0xFFFF0000, scriptEnv());
		return true;
	}
	const int32_t action = sim::is_enemy(*_game, me, tw) ? 2 : 1;
	const bool add = (m & (NSEventModifierFlagShift | NSEventModifierFlagControl)) != 0;
	issueAs_block(me, [&]() -> bool { return _cm.issue_gather_point(*_game, objs, t->x, t->y, action, add); });
	if (_sviewOn) _sview.add_event(float(t->x), float(t->y), 0xFF00FF00, scriptEnv());
	return true;
}

// ---------------------------------------------------------------- selection (docs/ui-spec.md 4.1)

Pt MapRenderer::toDrawable(Pt p) {
	return Pt(p.x * _uiScale, p.y * _uiScale);
}

// A drawn unit's pick point in UI pixels (its middle rather than its feet).
simd_float2 MapRenderer::uiPointOfUnit(const SimUnitDrawn& d) {
	const simd_float3 base = simd_make_float3(d.x, d.y, std::max(0.0f, _terrain.sample_height(d.x, d.y)));
	return screenOf(base + simd_make_float3(0, 0, 60)) / _uiScale;
}

simd_float2 MapRenderer::uiPointOfBuilding(const PlacedBuilding& b) {
	return screenOf(simd_make_float3(b.x, b.y, std::max(0.0f, _terrain.sample_height(b.x, b.y)))) / _uiScale;
}

bool MapRenderer::buildingVisible(const PlacedBuilding& b) {
	return b.who >= 0 && (!_game || !_fogOn || ron::sim::build_seen_by(*_game, _game->local_play, b.who, b.o));
}

bool MapRenderer::selectWho_objects_buildings(int who, const std::vector<int32_t>& objs, bool builds) {
	_selected.clear(), _selectedBuilds.clear();
	for (int32_t o : objs) (builds ? _selectedBuilds : _selected).push_back({who, o});
	selectionChanged();
	return !objs.empty();
}

void MapRenderer::setBuildPage(int page) {
	_buildPage = page;
}

void MapRenderer::queueWho_building_type_count(int who, int o, int type, int n) {
	std::vector<int32_t> objs{o};
	issueAs_block(who, [&]() -> bool { return _cm.issue_queue(*_game, objs, type, std::max(1, n)); });
}

// The viewing seat (console.play): seat-local, never feeds the simulation.
void MapRenderer::setLocalPlayer(int who) {
	if (_game && who >= 0 && who < 8) _game->local_play = who;
}

// The object under a UI point: the nearest drawn unit within 20 px, else a seen building whose footprint is near the
// ground point. Returns 1 unit, 2 building, 0 nothing.
int MapRenderer::pickAt_who_o_type(Pt p, int32_t& who, int32_t& o, int32_t& type) {
	float best = 20;
	int kind = 0;
	for (const SimUnitDrawn& d : _drawnUnits) {
		const float dist = simd_distance(uiPointOfUnit(d), simd_make_float2(float(p.x), float(p.y)));
		if (dist < best) best = dist, who = d.who, o = d.o, type = d.type, kind = 1;
	}
	if (kind) return kind;
	const simd_float2 g = groundAt(toDrawable(p));
	float bestw = 1e9f;
	for (const PlacedBuilding& b : _placed) {
		if (!buildingVisible(b)) continue;
		const ron::sim::BuildView* v = buildView_o(b.who, b.o);
		const int32_t t = v ? v->type : -1;
		const float r = t >= 0 ? float(std::max(_game->type(t).x_size, _game->type(t).y_size)) * 96.0f + 96.0f : 400.0f;
		const float dist = simd_distance(g, simd_make_float2(b.x, b.y));
		if (dist < r && dist < bestw) bestw = dist, who = b.who, o = b.o, type = t, kind = 2;
	}
	return kind;
}

// Console::left_click: no modifier selects only the object, Shift adds, Ctrl toggles; a double click selects every
// on-screen object of the same owner and type (Shift keeps the old selection). Units and buildings never mix.
void MapRenderer::clickSelectAt_modifiers_double(Pt p, uint32_t m, bool dbl) {
	int32_t who = -1, o = -1, type = -1;
	const int kind = pickAt_who_o_type(p, who, o, type);
	const bool shift = (m & NSEventModifierFlagShift) != 0, ctrl = (m & (NSEventModifierFlagControl | NSEventModifierFlagCommand)) != 0;
	if (!kind) {
		if (!shift && !ctrl) _selected.clear(), _selectedBuilds.clear();
		selectionChanged();
		return;
	}
	auto& list = kind == 1 ? _selected : _selectedBuilds;
	auto& other = kind == 1 ? _selectedBuilds : _selected;
	other.clear();
	const auto key = std::make_pair(who, o);
	if (dbl) {
		if (!shift) list.clear();
		const float bottom = float(_hud.bar_top());
		auto on_screen = [&](simd_float2 sp) { return sp.x >= 0 && sp.y >= 0 && sp.x < _uiW && sp.y < (_hudOn ? bottom : _uiH); };
		if (kind == 1) {
			for (const SimUnitDrawn& d : _drawnUnits) {
				if (d.who == who && d.type == type && on_screen(uiPointOfUnit(d)) && std::find(list.begin(), list.end(), std::make_pair(d.who, d.o)) == list.end())
					list.push_back({d.who, d.o});
			}
		} else {
			for (const PlacedBuilding& b : _placed) {
				const ron::sim::BuildView* v = buildingVisible(b) ? buildView_o(b.who, b.o) : nullptr;
				if (v && v->who == who && v->type == type && on_screen(uiPointOfBuilding(b))) list.push_back({b.who, b.o});
			}
		}
	} else if (ctrl) {
		auto it = std::find(list.begin(), list.end(), key);
		if (it != list.end()) list.erase(it);
		else list.push_back(key);
	} else if (shift) {
		if (std::find(list.begin(), list.end(), key) == list.end()) list.push_back(key);
	} else {
		list.assign(1, key);
	}
	if (list.size() > 128) list.resize(128);
	selectionChanged();
}

// Console::on_left_up box select: units first, buildings only when no unit is boxed; the viewer's own objects win, other
// players' only if none of his are boxed; one owner, at most 128 (SelectGroup::add). Shift adds within the category.
void MapRenderer::boxSelect_modifiers(UiRect r, uint32_t m) {
	const bool shift = (m & NSEventModifierFlagShift) != 0;
	const int me = localPlayer();
	std::map<int32_t, std::vector<std::pair<int32_t, int32_t>>> units, builds;
	for (const SimUnitDrawn& d : _drawnUnits) {
		const simd_float2 sp = uiPointOfUnit(d);
		if (CGRectContainsPoint(r, Pt(sp.x, sp.y))) units[d.who].push_back({d.who, d.o});
	}
	if (units.empty()) {
		for (const PlacedBuilding& b : _placed) {
			if (!buildingVisible(b)) continue;
			const simd_float2 sp = uiPointOfBuilding(b);
			if (CGRectContainsPoint(r, Pt(sp.x, sp.y))) builds[b.who].push_back({b.who, b.o});
		}
	}
	auto pick = [&](auto& by_owner) -> std::vector<std::pair<int32_t, int32_t>> {
		if (by_owner.empty()) return {};
		auto it = by_owner.find(me);
		return it != by_owner.end() ? it->second : by_owner.begin()->second;
	};
	const bool is_units = !units.empty();
	std::vector<std::pair<int32_t, int32_t>> found = is_units ? pick(units) : pick(builds);
	if (found.empty()) {
		if (!shift) _selected.clear(), _selectedBuilds.clear();
		selectionChanged();
		return;
	}
	auto& list = is_units ? _selected : _selectedBuilds;
	(is_units ? _selectedBuilds : _selected).clear();
	if (!shift || (!list.empty() && list.front().first != found.front().first)) list.clear();
	for (const auto& k : found) {
		if (list.size() >= 128) break;
		if (std::find(list.begin(), list.end(), k) == list.end()) list.push_back(k);
	}
	selectionChanged();
}

// ---------------------------------------------------------------- mouse

void MapRenderer::uiMouseDown_right_modifiers_clicks(Pt p, bool right, uint32_t m, long clicks) {
	_mouse = p;
	_mouseInside = true;
	if (_gameMenu == 3) {
		if (_opts) _opts->mouseDown(int(p.x), int(p.y), right);
		return;
	}
	if (_gameMenu) {
		_gmPress = right ? -1 : gameMenuAt(p);
		return;
	}
	if (_diploOn) {
		_diploPress = right ? -1 : diploAt(p, nullptr);
		return;
	}
	if (_editor && (_edAsk || editorMouseDown(p, right, m))) return;
	if (g_ctw && !right && _ctwWin.mouse(int(p.x), int(p.y), false)) return;
	if (g_ctw && _ctwWin.modal()) return;
	if (_sviewOn && modalMouse_up(p, false)) return;
	_playerSpeed[kClicks]++;  // Achieve player speed: every click in the game, the minimap ones and the main map ones apart
	if (hudVisible() && _hud.captures(int(p.x), int(p.y))) {
		_hudPress = true;
		const hud::Action a = _hud.mouse_down(int(p.x), int(p.y), right, _hudState);
		if (a.kind == hud::ActionKind::MinimapLook || a.kind == hud::ActionKind::MinimapOrder) _playerSpeed[kMinimapClicks]++;
		handleHudAction_modifiers(a, m);
		return;
	}
	_playerSpeed[kMainmapClicks]++;
	if (_pingPick) {  // Options::picked_spot: PING at the released point, or a ping path when dragged (right cancels)
		if (right) {
			_pingPick = false, _pingPath.clear();
			if (_sviewOn) _sview.set_instructions(""), _sview.set_ping_preview({}, 0);
			return;
		}
		_pingPath.clear();
		pingPathAdd(p);
		return;
	}
	_hudPress = false;
	_press = p;
	if (right) {
		_rightPress = true, _rightDragged = false;
		return;
	}
	_pressing = true, _boxing = false, _pressMs = _timeMs, _pressMods = m;
	_pressClicks = clicks;
}

void MapRenderer::uiMouseDragged_right_delta(Pt p, bool right, Pt d) {
	_mouse = p;
	if (_editor && !_gameMenu && _edPainting) {
		editorMouseDragged(p);
		return;
	}
	if (_gameMenu == 3) {
		if (_opts) _opts->mouseMoved(int(p.x), int(p.y));
		return;
	}
	if (_gameMenu) {
		_gmHover = gameMenuAt(p);
		return;
	}
	if (_diploOn) return;
	if (_hudPress) {
		handleHudAction_modifiers(_hud.mouse_drag(int(p.x), int(p.y), _hudState), 0);
		return;
	}
	if (_pingPick && !right && !_pingPath.empty()) {
		pingPathAdd(p);
		return;
	}
	const float dist = float(std::hypot(p.x - _press.x, p.y - _press.y));
	if (right) {
		// Click vs drag: 6 px for the right button. A right drag scrolls the map (the formation drag is not ported).
		if (_rightPress && dist > 6) _rightDragged = true;
		if (_rightDragged) scrollByPixelsX_y(float(-d.x * _uiScale), float(d.y * _uiScale));
		return;
	}
	// Left: 20 px once held more than 7 graphic ticks (462 ms), else 64 px (Console::init / on_mouse_move).
	const float threshold = _timeMs - _pressMs > 7 * 66.0 ? 20 : 64;
	if (_pressing && !_boxing && dist > threshold && _placeType < 0 && _targeting < 0) _boxing = true;
}

void MapRenderer::uiMouseUp_right_modifiers(Pt p, bool right, uint32_t m) {
	_mouse = p;
	if (_editor && !_gameMenu && _edPainting) {
		editorMouseUp(p);
		return;
	}
	if (_gameMenu == 3) {
		if (_opts) _opts->mouseUp(int(p.x), int(p.y));
		return;
	}
	if (_gameMenu) {
		const int i = gameMenuAt(p);
		const int pressed = _gmPress;
		_gmPress = -1;
		if (!right && i >= 0 && i == pressed) gameMenuChoose(i);
		return;
	}
	if (_diploOn) {
		int who = -1;
		const int i = diploAt(p, &who), pressed = _diploPress;
		_diploPress = -1;
		if (!right && i >= 0 && i == pressed) diploClick(i, who, m);
		return;
	}
	if (g_ctw && !right && _ctwWin.mouse(int(p.x), int(p.y), true)) return;
	if (g_ctw && _ctwWin.modal()) return;
	if (_sviewOn && (_sview.modal()) && modalMouse_up(p, true)) return;
	if (_pingPick && !right && !_pingPath.empty()) {
		// Options::picked_spot: fewer than 3 control points -> PING at the point; else the last coordinate and
		// PingSplineGenerator::issue_spline (a SPLINE command: every allied seat draws the arrow).
		pingPathAdd(p);
		_pingPick = false;
		if (_sviewOn) _sview.set_instructions(""), _sview.set_ping_preview({}, 0);
		const std::vector<std::array<int32_t, 2>> path = _pingPath;
		_pingPath.clear();
		if (_game) {
			// LeaderOut::issue_ping and issue_spline (which asks twice) skip silently when flooded.
			if (path.size() < 3) {
				if (!chatFlooded()) issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_ping(path.back()[0], path.back()[1]); });
			} else if (!chatFlooded() && !chatFlooded()) {
				issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_spline(path); });
			}
		}
		return;
	}
	if (_hudPress) {
		_hudPress = false;
		handleHudAction_modifiers(_hud.mouse_up(int(p.x), int(p.y), right, _hudState), m);
		return;
	}
	if (right) {
		if (_rightPress && !_rightDragged) {
			if (_placeType >= 0 || _targeting >= 0) {
				_placeType = -1, _targeting = -1;  // a right click cancels a pending placement or target
				if (_sviewOn) _sview.set_instructions("");
			} else if (!_selected.empty()) {
				commandMoveAt(toDrawable(p), m);
			} else if (!_selectedBuilds.empty()) {
				if (rallyOnObjectAt(p, m)) return;
				const simd_float2 g = groundAt(toDrawable(p));
				orderAtWorldX_y_modifiers(g.x, g.y, m);
			}
		}
		_rightPress = false;
		return;
	}
	if (!_pressing) return;
	_pressing = false;
	if (_placeType >= 0) {
		placeAt_modifiers(p, m);
	} else if (_targeting >= 0) {
		const simd_float2 g = groundAt(toDrawable(p));
		if (_targeting == hud::kOptMoveTo) orderAtWorldX_y_modifiers(g.x, g.y, m);
		if (_targeting == hud::kOptAttackTo && !commandAttackAt(toDrawable(p))) orderAtWorldX_y_modifiers(g.x, g.y, m, 2);
		if (_targeting == hud::kOptPatrol) orderAtWorldX_y_modifiers(g.x, g.y, m, 0);
		if (_targeting == hud::kOptRepair) commandRepairAt(toDrawable(p), m, true);
		if (_targeting == hud::kOptGuard) commandGuardAt(p, m);
		if (_targeting == hud::kOptDisembark) commandDisembarkAt(p, m);
		if (_targeting == hud::kOptAttackGround) commandAttackGroundAt(g.x, g.y, m);
		if (_targeting == hud::kOptGarrison) commandGarrisonAt(toDrawable(p), true);
		if (_targeting == hud::kOptAirstrike) commandAirstrikeAt(toDrawable(p));
		if (_targeting == hud::kOptAirPatrol) commandAirPatrolAt(toDrawable(p));
		if (_targeting == cmdcard::kOptSpell) commandSpellAt(toDrawable(p));
		_targeting = -1;
	} else if (pres() && pres()->mouse_selection_disabled) {
		_boxing = false;  // mouse_selection_disable: clicks and boxes select nothing
	} else if (_boxing) {
		_boxing = false;
		boxSelect_modifiers(UiRect(std::min(_press.x, p.x), std::min(_press.y, p.y), std::fabs(p.x - _press.x), std::fabs(p.y - _press.y)), m);
	} else {
		clickSelectAt_modifiers_double(p, m, _pressClicks >= 2);
	}
}

void MapRenderer::uiMouseMoved(Pt p) {
	_mouse = p;
	_mouseInside = true;
	if (_gameMenu == 3) {
		if (_opts) _opts->mouseMoved(int(p.x), int(p.y));
		return;
	}
	if (_gameMenu) {
		const int i = gameMenuAt(p);
		if (i >= 0) _gmHover = i;
		return;
	}
	_hud.mouse_move(int(p.x), int(p.y));
	if (_sviewOn && _sview.popup_open()) _sview.popup().hover = _sview.popup_button_at(int(p.x), int(p.y));
	if (_placeType >= 0 && !(hudVisible() && _hud.captures(int(p.x), int(p.y)))) {
		const simd_float2 g = groundAt(toDrawable(p));
		previewPlacementAtWorldX_y(g.x, g.y);
	}
}

// Camera::zoom_in(x, y) / zoom_out: one level per step, toward the cursor; in to 6, out to 4.
void MapRenderer::zoomBy_toward(int d, Pt p) {
	if (pres() && (pres()->zoom_lock_flags & 1)) return;  // zooming_lock
	const int z = std::clamp(_zoom + d, d < 0 ? std::min(_zoom, 4) : 0, 6);
	if (z == _zoom) return;
	const Pt dp = toDrawable(p);
	const simd_float2 before = groundAt(dp);
	_zoom = z;
	if (pres() && (pres()->scroll_lock_flags & 1)) {  // Camera::zoom_in: no pan toward the cursor while locked
		updateTitle();
		return;
	}
	const simd_float2 after = groundAt(dp);
	_lookAt.x = std::clamp(_lookAt.x + before.x - after.x, 0.0f, _mesh.width);
	_lookAt.y = std::clamp(_lookAt.y + before.y - after.y, 0.0f, _mesh.height);
	updateTitle();
}

// A mouse wheel notch zooms (ZOOM_IN3 / ZOOM_OUT3); trackpad scrolling pans the map.
void MapRenderer::uiScrollWheel_at(const ScrollEvent& e, Pt p) {
	if (_gameMenu == 3 && _opts) _opts->scroll(int(p.x), int(p.y), e.precise ? e.dy / 24.0 : e.dy);
	if (_gameMenu) return;
	if (!e.precise) {
		if (e.dy != 0) zoomBy_toward((e.dy > 0 ? 1 : -1), p);
		return;
	}
	scrollByPixelsX_y(float(-e.dx * _uiScale), float(e.dy * _uiScale));
}

void MapRenderer::uiMagnify_at(float amount, Pt p) {
	if (_gameMenu) return;
	_magnify += amount;
	if (std::fabs(_magnify) >= 0.15f) {
		zoomBy_toward((_magnify > 0 ? 1 : -1), p);
		_magnify = 0;
	}
}

// Camera::check_scroll @008440f0: a 2 px edge band; the left and right edges only above the HUD top - 40 px. Step
// min(1, dt / 67 * 0.5) * 63.9936 * speed (1.0) * scroll_speeds[zoom] world units along the camera axes.
void MapRenderer::edgeScroll(double dtMs) {
	if (_gameMenu) return;
	Pt mouse;
	Sz win;
	if (!host || !host->focused_mouse(mouse, win) || _hudPress || _rightDragged) return;
	mouse = Pt(mouse.x * _ptToUi, mouse.y * _ptToUi), win = Sz(win.width * _ptToUi, win.height * _ptToUi);
	if (pres() && (pres()->scroll_lock_flags & 1)) return;  // scrolling_lock (Camera::check_scroll)
	if (_inPopup || (_sviewOn && _sview.modal())) return;
	const float x = float(mouse.x), y = float(mouse.y), W = float(win.width), H = float(win.height);
	static const float speeds[7] = {48, 32, 24, 16, 12, 9, 8};
	const float step = float(std::min(1.0, dtMs / 67.0 * 0.5) * 63.9936) * speeds[std::clamp(_zoom, 0, 6)] * (float(std::max(1, opt::get("scroll_speed"))) / 6.0f) * (_boxing ? 0.25f : 1.0f);
	const bool sides = !hudVisible() || y < float(_hud.bar_top() - 40) || _boxing;
	float dx = 0, dy = 0;
	if (x < 2 && sides) dx = -1;
	if (x >= W - 2 && sides) dx = 1;
	if (y < 2) dy = 1;
	if (y >= H - 2) dy = -1;
	if (dx == 0 && dy == 0) return;
	const simd_float3 ground_up = simd_normalize(simd_make_float3(kUp.x, kUp.y, 0));
	const simd_float3 right = simd_normalize(simd_make_float3(kRight.x, kRight.y, 0));
	_lookAt += (right * dx + ground_up * dy) * step;
	_lookAt.x = std::clamp(_lookAt.x, 0.0f, _mesh.width);
	_lookAt.y = std::clamp(_lookAt.y, 0.0f, _mesh.height);
}

// ---------------------------------------------------------------- control groups (docs/ui-spec.md 4.3)

// Ctrl+N stores the selection (or, with nothing selected, bookmarks the camera); Ctrl+Shift+N erases; N recalls (a
// second press within 500 ms centres the camera on the group); Shift+N adds the group. Seat-local for now.
bool MapRenderer::handleGroupKey(const KeyEvent& e) {
	static const unsigned short codes[10] = {29, 18, 19, 20, 21, 23, 22, 26, 28, 25};  // kVK_ANSI_0..9
	int n = -1;
	for (int i = 0; i < 10; i++) {
		if (e.keyCode == codes[i]) n = i;
	}
	if (n < 0) return false;
	const uint32_t m = e.modifierFlags;
	const bool ctrl = (m & (NSEventModifierFlagControl | NSEventModifierFlagCommand)) != 0, shift = (m & NSEventModifierFlagShift) != 0;
	ControlGroup& g = _groups[n];
	if (ctrl && shift) {
		g = ControlGroup{};
	} else if (ctrl) {
		g = ControlGroup{};
		_playerSpeed[kGroupsFormed]++;
		if (_selected.empty() && _selectedBuilds.empty()) g.bookmark = true, g.at = _lookAt, g.zoom = _zoom;
		else g.units = _selected, g.builds = _selectedBuilds;
	} else if (pres() && pres()->hotkey_selection_disabled) {
		// hotkey_selection_disable: control groups do not recall
	} else if (g.bookmark) {
		_lookAt = g.at, _zoom = g.zoom;
	} else if (!g.units.empty() || !g.builds.empty()) {
		_playerSpeed[kGroupsActivated]++;
		auto alive_units = [&] {
			std::vector<std::pair<int32_t, int32_t>> v;
			for (const auto& k : g.units) {
				const ron::sim::UnitView* u = unitView_o(k.first, k.second);
				if (u && u->alive) v.push_back(k);
			}
			return v;
		};
		g.units = alive_units();
		if (shift) {
			for (const auto& k : g.units) {
				if (std::find(_selected.begin(), _selected.end(), k) == _selected.end()) _selected.push_back(k);
			}
		} else {
			if (_lastGroupKey == n && _timeMs - _lastGroupMs < 500) {
				float sx = 0, sy = 0, c = 0;
				for (const auto& k : g.units) {
					if (const ron::sim::UnitView* u = unitView_o(k.first, k.second)) sx += float(u->x), sy += float(u->y), c++;
				}
				for (const auto& k : g.builds) {
					if (const ron::sim::BuildView* b = buildView_o(k.first, k.second)) sx += float(b->x), sy += float(b->y), c++;
				}
				if (c > 0) lookAtX_y(sx / c, sy / c);
			}
			_selected = g.units, _selectedBuilds = g.builds;
			syncSimBuildings();
		}
		selectionChanged();
	}
	_lastGroupKey = n, _lastGroupMs = _timeMs;
	return true;
}

// ---------------------------------------------------------------- hotkeys (KeyMap defaults, re/tools/keymap.mjs)

double MapRenderer::simFrameMs() const {
	static const double timings[4] = {200, 125, 67, 50};  // timings[speed] @afc4a4 (frame-spec 1)
	return timings[std::clamp(_speed, 0, 3)];
}

// Console::exec_keymap: an entry bound to the key in the current mode (1 = the build menu is open). An entry that
// names a command card option runs that button when the card shows it enabled (the card already encodes the
// selection context the entry's type stands for); the others are global options.
bool MapRenderer::handleHotkey(const KeyEvent& e) {
	if (!_game || e.repeat && e.keyCode != 116 && e.keyCode != 121) return false;
	const int32_t w = keymap::word(e);
	if (w < 0) return false;
	const int mode = _buildPage >= 0 ? 1 : 0;
	if (hudVisible()) _hudState = makeHudState();
	for (const keymap::Entry& k : keymap::active()) {
		if (k.key != w || k.mouse != 0 || k.mode != mode) continue;
		int opt = k.option, obj = k.param;
		if (opt == 4) opt = cmdcard::kOptSpell;                                  // OPTION_SPELL / param
		else if (mode == 1 && (opt == 0 || opt == 1) && obj >= 0) opt = cmdcard::kOptPlaceBuild;  // BUILD / type
		for (const hud::Option& o : _hudState.options) {
			if (o.option != opt || !o.enabled) continue;
			if (obj >= 0 && o.object != obj) {
				// TRAIN / RESEARCH name a unit line (its first type); the card shows the current upgrade.
				const bool line = (opt == hud::kOptTrain || opt == hud::kOptResearch || opt == cmdcard::kOptPlaceBuild) &&
				                  o.object >= 0 && ron::sim::type_is(_game->type(o.object), obj);
				if (!line) continue;
			}
			runOption_object_modifiers(o.option, o.object, 0);
			return true;
		}
		if (k.type == -1 && mode == 0 && runGlobalOption_param(k.option, k.param)) return true;
		if (k.type == 436 && (k.option == hud::kOptBuy || k.option == hud::kOptSell)) {  // a market selected
			bool market = false;
			for (const auto& [who, o] : _selectedBuilds) {
				const ron::sim::BuildView* b = buildView_o(who, o);
				market = market || (b && who == localPlayer() && ron::sim::type_is(_game->type(b->type), ron::sim::ptype::kMarket));
			}
			if (market) {
				runOption_object_modifiers(k.option, k.param, 0);
				return true;
			}
		}
	}
	// The build menu keeps the standard global keys it does not rebind (pause, speed, zoom, menus...).
	if (mode == 1) {
		for (const keymap::Entry& k : keymap::active()) {
			if (k.key == w && k.mouse == 0 && k.mode == 0 && k.type == -1 && runGlobalOption_param(k.option, k.param)) return true;
		}
	}
	return false;
}

// Options::exec for the options a key reaches outside the command card.
bool MapRenderer::runGlobalOption_param(int option, int param) {
	const ron::sim::ScriptPresentation* sp = pres();
	const bool zoom_locked = sp && (sp->zoom_lock_flags & 1);
	switch (option) {
		case 82: case 83: case 84: case 85:  // OPTION_CHAT / _ALL / _ALLIES / _ENEMIES (ChatBox::exec 0..3)
			if (_chatOpen) _chatOpen = false;
			else openChat(option - 82);
			return true;
		case 86:  // OPTION_PING (Options::do_ping): pick a spot, loc 0xe9c0 as the instructions
			if (!_game) return false;
			_pingPick = true;
			if (_sviewOn) _sview.set_instructions(locStrings().translated_at_offset(0xe9c0));
			return true;
		case 21: case 22: {  // OPTION_LEFT / OPTION_RIGHT (Options::do_rotate @71dfd0): turn the formation 60 degrees
			if (!_game) return false;
			const std::vector<int32_t> objs = ownSelectedUnits();
			if (objs.empty()) return true;
			// Alt 45, Shift 30, Ctrl 20, else 60 degrees (binary angles).
			const bool alt = _keyMods & NSEventModifierFlagOption, shift = _keyMods & NSEventModifierFlagShift,
			           ctrl = _keyMods & NSEventModifierFlagControl;
			const int32_t step = alt ? 0x20000000 : shift ? 0x15555555 : ctrl ? 0x038e38e3 : 0x0aaaaaaa;
			const int32_t a = option == 21 ? -step : step;
			issueAs_block(localPlayer(), [&]() -> bool { return _cm.issue_form(*_game, objs, ron::sim::kFormSame, a); });
			return true;
		}
		case 89: if (!_inPopup) openGameMenu(1); return true;  // OPTION_MENU (F10)
		case 90: if (!_inPopup) openOptions(); return true;    // OPTION_OPTIONS (F11)
		case 93:                                                         // OPTION_OBJECTIVES: ConquestStartWin in CtW
			if (_inPopup) return true;
			if (g_ctw) _ctwWin.open(*g_ctw, true);
			else if (_sviewOn) _sview.open_goal_dialog();
			return true;
		case 153:                                                        // OPTION_PAUSE
			if (!(sp && sp->pause_disabled) && !g_lan) _paused = !_paused;
			return true;
		case 91: case 92: {  // OPTION_SLOWER / OPTION_FASTER (single player)
			if (g_lan) return true;
			const int ns = option == 91 ? std::max(0, _speed - 1) : std::min(3, _speed + 1);
			if (ns == _speed) return true;
			_speed = ns;
			speedChanged();
			return true;
		}
		case hud::kOptCannonTime: {  // OPTION_CANNON_TIME: CommandManager::issue_cannon_time @941260
			const int me = localPlayer();
			if (!g_lan) {
				// Single player: 0x166c in a RED feedback line (S_INVALID_ORDER).
				const scriptview::Env env = scriptEnv();
				if (_sviewOn) _sview.set_feedback(locStrings().translated_at_offset(0x166c), env), _sview.play_global("INVALID_ORDER", scriptCallbacks());
				return true;
			}
			if (me >= 0 && _game->leaders[size_t(me)].cannon_times != 0) issueAs_block(me, [&]() -> bool { return _cm.issue_cannon_time(); });
			return true;
		}
		case 148: if (!zoom_locked) _zoom = std::min(_zoom + 1, 6); return true;  // OPTION_ZOOM_IN
		case 149: if (!zoom_locked) _zoom = std::max(_zoom - 1, 0); return true;  // OPTION_ZOOM_OUT
		case 317: runOption_object_modifiers(hud::kOptToggleIfaceMain, -1, 0); return true;  // Alt+I: streamlined HUD
		case hud::kOptToggleResources: case hud::kOptToggleMarket: case hud::kOptToggleInfra:
		case hud::kOptToggleAdvanced: case hud::kOptDiplo:
			runOption_object_modifiers(option, -1, 0);
			return true;
		case hud::kOptCancel:                                                  // Esc
			if (_placeType >= 0 || _targeting >= 0 || _buildPage >= 0) {
				_placeType = -1, _targeting = -1, _buildPage = -1;
				return true;
			}
			return false;  // the plain Esc path (clear the selection, else the menu)
		case 16: runOption_object_modifiers(hud::kOptDisband, -1, 0); return true;  // OPTION_DISBAND_ALL
		case 130:  // OPTION_TOGGLE_FF_COLORS: pref 0x100, relation colours on the minimap
			_relationColors = !_relationColors;
			prefs::set_int("RelationColors", _relationColors ? 1 : 0);
			updateMinimapTerritory();
			return true;
		case 123: case 124: case 135: case 136: case 137: case 138: case 139: case 140: case 141: case 142: case 143:
		case 144: {
			// Options::exec: NEXT_DATA (F12) shows the panel on tab 0, then cycles and hides back at 0; PREV_DATA
			// goes the other way; STAT_* pick a tab (normal, economy, market, military, library ... wonders); OFF hides.
			static const int tabs[9] = {0, 2, 3, 1, 4, 5, 6, 7, 8};
			if (option == 123) {
				if (!_statShown) _statShown = true, _statMode = 0;
				else if ((_statMode = (_statMode + 1) % 9) == 0) _statShown = false;
			} else if (option == 124) {
				if (!_statShown) _statShown = true, _statMode = 8;
				else if (_statMode == 0) _statMode = 8, _statShown = false;
				else _statMode--;
			} else if (option == 144) {
				_statShown = false;
			} else {
				_statMode = tabs[option - 135], _statShown = true;
			}
			prefs::set_int("StatShown", _statShown ? 1 : 0), prefs::set_int("StatMode", _statMode);
			updateMinimapTerritory();
			return true;
		}
		case 166: {  // OPTION_QUEUE key (Options::exec 0xa6): drop the last queued item of the selected buildings, stop units' spells
			if (!_game) return false;
			const int me = localPlayer();
			int32_t n = param;
			if (n >= 0) n = -1;
			if (n == -1 && (_keyMods & NSEventModifierFlagShift)) n = -5;
			else if (n == -1 && (_keyMods & NSEventModifierFlagControl)) n = -10;
			for (const auto& [who, o] : _selectedBuilds) {
				if (who == me) issueAs_block(me, [&]() -> bool { return _cm.issue_unqueue(*_game, o, n); });
			}
			const std::vector<int32_t> units = ownSelectedUnits();
			if (_selectedBuilds.empty() && !units.empty()) issueAs_block(me, [&]() -> bool { return _cm.issue_stop_spell(*_game, units); });
			return true;
		}
		case 325: cycleSelect_how(8, 0); return true;  // OPTION_CYCLE_PATRIOT
		case 326: cycleSelect_how(8, 1); return true;  // OPTION_CYCLE_PATRIOT_NOZOOM
		case 95: cycleSelect_how(0, 0); return true;
		case 110: cycleSelect_how(0, 1); return true;
		case 103: cycleSelect_how(0, 2); return true;
		case 97: cycleSelect_how(1, 0); return true;
		case 112: cycleSelect_how(1, 1); return true;
		case 105: cycleSelect_how(1, 2); return true;
		case 98: cycleSelect_how(2, 0); return true;
		case 113: cycleSelect_how(2, 1); return true;
		case 106: cycleSelect_how(2, 2); return true;
		case 96: cycleSelect_how(3, 0); return true;
		case 111: cycleSelect_how(3, 1); return true;
		case 104: cycleSelect_how(3, 2); return true;
		case 99: cycleSelect_how(4, 0); return true;
		case 114: cycleSelect_how(4, 1); return true;
		case 107: cycleSelect_how(4, 2); return true;
		case 117: cycleSelect_how(6, 0); return true;
		case 119: cycleSelect_how(6, 1); return true;
		case 118: cycleSelect_how(6, 2); return true;
		case 101: if (param >= 0) cycleSelect_how(100 + param, 0); return true;  // OPTION_CYCLE_BUILDING / type
		case 116: if (param >= 0) cycleSelect_how(100 + param, 1); return true;  // OPTION_NOZOOM_BUILDING
		case 109: if (param >= 0) cycleSelect_how(100 + param, 2); return true;  // OPTION_ALL_BUILDING
		case 102: cycleSelect_how(7, 0); return true;                           // OPTION_CYCLE_RESEARCH
		case 120: {  // OPTION_ALL_CURRENT: every own unit of the selected units' types
			const int me = localPlayer();
			std::vector<int32_t> types;
			for (const auto& [who, o] : _selected) {
				if (const ron::sim::UnitView* u = unitView_o(who, o)) types.push_back(u->type);
			}
			if (types.empty()) return true;
			_selected.clear();
			for (const ron::sim::UnitView& u : _curView.units) {
				if (u.alive && u.on_map && u.who == me && std::find(types.begin(), types.end(), u.type) != types.end())
					_selected.push_back({u.who, u.o});
			}
			selectionChanged();
			return true;
		}
		case 327: case 328: case 329: {  // SELECT_DAMAGED (own damaged units), FILTER_DAMAGED / FILTER_ONSCREEN
			const int me = localPlayer();
			const Sz size = drawSize();
			auto damaged = [](const ron::sim::UnitView& u) { return u.hit_points < u.max_hit_points; };
			auto onscreen = [&](const ron::sim::UnitView& u) {
				const simd_float2 p = screenOf(simd_make_float3(float(u.x), float(u.y), float(u.z)));
				return p.x >= 0 && p.y >= 0 && p.x < size.width && p.y < size.height;
			};
			std::vector<std::pair<int32_t, int32_t>> out;
			if (option == 327) {
				for (const ron::sim::UnitView& u : _curView.units) {
					if (u.alive && u.on_map && u.who == me && damaged(u)) out.push_back({u.who, u.o});
				}
			} else {
				for (const auto& k : _selected) {
					const ron::sim::UnitView* u = unitView_o(k.first, k.second);
					if (u && (option == 328 ? damaged(*u) : onscreen(*u))) out.push_back(k);
				}
			}
			_selected = out, _selectedBuilds.clear();
			selectionChanged();
			return true;
		}
		default: return false;
	}
}

void MapRenderer::cycleSelect_how(int kind, int how) {
	namespace pt = ron::sim::ptype;
	const int me = localPlayer();
	if (!_game || me < 0) return;
	auto is = [&](int t, int base) { return ron::sim::type_is(_game->type(t), base); };
	auto civilian = [&](int t) {
		return is(t, pt::kPeasants) || is(t, pt::kPeasantsKorean) || is(t, pt::kScholars) || is(t, pt::kScholarsKorean) ||
		       is(t, pt::kGeneral) || is(t, pt::kSpy) || is(t, pt::kScout) || is(t, pt::kCara) || is(t, pt::kMerchant) ||
		       is(t, pt::kMerchantDutch);
	};
	struct Hit { int32_t who, o, x, y; bool build; };
	std::vector<Hit> hits;
	if (kind >= 100 || kind == 7) {
		for (const ron::sim::BuildView& b : _curView.builds) {
			if (!b.alive || b.who != me) continue;
			const bool ok = kind == 7 ? !b.queue.empty() && b.queue.front().type >= 0 &&
			                                ron::sim::kind_of(b.queue.front().type) == ron::sim::Kind::Tech
			                          : is(b.type, kind - 100);
			if (ok) hits.push_back({b.who, b.o, b.x, b.y, true});
		}
	} else {
		for (const ron::sim::UnitView& u : _curView.units) {
			if (!u.alive || !u.on_map || u.who != me) continue;
			const int t = u.type;
			const bool citizen = is(t, pt::kPeasants) || is(t, pt::kPeasantsKorean);
			const bool idle = u.order == 0;
			bool ok = false;
			switch (kind) {
				case 0: ok = citizen && idle; break;
				case 1: ok = idle && !civilian(t) && _game->type(t).attack > 0; break;
				case 2: ok = is(t, pt::kGeneral); break;
				case 3: ok = is(t, pt::kScout); break;
				case 4: ok = is(t, pt::kSpy); break;
				case 6: ok = citizen && !idle; break;
				case 8: ok = ron::sim::is_gov_hero_type(t); break;  // OPTION_CYCLE_PATRIOT: the government heroes
				default: break;
			}
			if (ok) hits.push_back({u.who, u.o, u.x, u.y, false});
		}
	}
	if (hits.empty()) return;
	_selected.clear(), _selectedBuilds.clear();
	if (how == 2) {
		for (const Hit& h : hits) (h.build ? _selectedBuilds : _selected).push_back({h.who, h.o});
	} else {
		const Hit& h = hits[size_t(_cycleIdx++ % int(hits.size()))];
		(h.build ? _selectedBuilds : _selected).push_back({h.who, h.o});
		if (how == 0) lookAtX_y(float(h.x), float(h.y));
	}
	syncSimBuildings();
	selectionChanged();
}

// ---------------------------------------------------------------- scenario scripts (docs/ui-port.md "Script UI")

const ron::sim::ScriptPresentation* MapRenderer::pres() {
	return _game ? ron::sim::script_presentation(*_game) : nullptr;
}

// The interface is drawn and takes the mouse unless the user turned it off (H) or a script hid it (ui_hide).
bool MapRenderer::hudVisible() {
	const ron::sim::ScriptPresentation* p = pres();
	return _hudOn && !(p && p->ui_hidden);
}

void MapRenderer::setUiWidth_height_scale(int w, int h, float scale) {
	_uiScale = scale > 0 ? scale : 1;
	_uiW = int(std::lround(w / _uiScale));
	_uiH = int(std::lround(h / _uiScale));
	_drawW = double(w), _drawH = double(h);
	if (_hudOn) _hud.layout(_uiW, _uiH);
}

void MapRenderer::setScriptLog(bool on) {
	_scriptLog = on;
}

void MapRenderer::setMouseInside(bool inside) {
	_mouseInside = inside;
}

// Debugging aid (RON_POPUP_TEST="text"): a two-button popup left open for a snapshot of its look.
void MapRenderer::testPopup(const char* text) {
	ron::sim::ScriptEvent e;
	e.text = text, e.text2 = "Yes", e.text3 = "No", e.a = 2;
	if (_sviewOn) _sview.open_popup(e);
}

// Headless: the mouse over a world point (ground level), as if the player pointed there.
void MapRenderer::setCursorWorldX_y(float x, float y) {
	const float z = std::max(0.0f, _terrain.sample_height(x, y));
	const simd_float2 sp = screenOf(simd_make_float3(x, y, z)) / (_uiScale > 0 ? _uiScale : 1);
	_mouse = Pt(sp.x, sp.y);
	_mouseInside = true;
}

void MapRenderer::runCardOption_object(int option, int object) {
	runOption_object_modifiers(option, object, 0);
}

// The window is up: real time drives the graphic clock, sounds and music play (Data/sound.xml TRACKS).
void MapRenderer::startInteractive() {
	_headless = false;
	_drawW = _drawH = 0;
	_audio = std::make_unique<ron::audio::Audio>();
	try {
		std::map<std::string, std::vector<std::string>> moods;
		std::string win, lose;
		const ron::XmlElement doc = ron::parse_xml(ron::read_localised(*_files, "sound.xml", ron::current_language()));
		auto file_of = [&](const ron::XmlElement& snd) { return _files->resolve(ron::normalize_game_path(snd.get("file"))); };
		ron::for_each_element(doc, "TRACKS", [&](const ron::XmlElement& tracks) {
			if (!moods.empty()) return;
			for (const ron::XmlElement& c : tracks.children) {
				if (c.name == "WIN" && !c.children.empty()) win = file_of(c.children.front());
				if (c.name == "LOSE" && !c.children.empty()) lose = file_of(c.children.front());
				if (c.name != "TRIBE" || ron::to_lower(c.get("tribe")) != "default") continue;
				for (const ron::XmlElement& age : c.children) {
					for (const ron::XmlElement& mood : age.children) {
						if (mood.name != "MOOD") continue;
						// JukeBox MoodIndex by name: BATTLE_VICTORY = winning, BATTLE_DEFEAT = losing, ECONOMIC = economic.
						const std::string m = mood.get("mood");
						const std::string key = m == "BATTLE_VICTORY" ? "winning" : m == "BATTLE_DEFEAT" ? "losing" : m == "ECONOMIC" ? "economic" : "";
						if (key.empty()) continue;
						for (const ron::XmlElement& snd : mood.children) {
							const std::string f = file_of(snd);
							if (!f.empty()) moods[key].push_back(f);
						}
					}
				}
			}
		});
		_audio->set_music(moods, win, lose);
		_audio->update(_timeMs);
		if (opt::on("allow_in_game_music")) _audio->music_start();
	} catch (const std::exception& e) {
		std::fprintf(stderr, "music unavailable: %s\n", e.what());
	}
	applyOptions();
	sendLeaderOptions();
	if (opt::on("start_paused") && !g_lan && _game) _paused = true;
}

// AppKit key codes -> Windows virtual keys for Game::keystate (key_down reads VkKeyScan of a character).
static int vk_of(const KeyEvent& e) {
	switch (e.keyCode) {
		case 123: return 0x25;  // left
		case 124: return 0x27;  // right
		case 125: return 0x28;  // down
		case 126: return 0x26;  // up
		case 36: return 0x0D;   // return
		case 53: return 0x1B;   // escape
		case 48: return 0x09;   // tab
		case 49: return 0x20;   // space
		case 51: return 0x08;   // backspace
		default: break;
	}
	uint32_t ch = e.ch;
	if (ch == 0) return -1;
	if (ch >= 'a' && ch <= 'z') ch = ch - 32;
	return ch < 256 ? int(ch) : -1;
}

void MapRenderer::scriptKey_down(const KeyEvent& e, bool down) {
	const int vk = vk_of(e);
	if (vk >= 0) _keys[size_t(vk)] = down ? 0x80 : 0;
}

void MapRenderer::scriptFlags(uint32_t m) {
	_keys[0x10] = (m & NSEventModifierFlagShift) ? 0x80 : 0;
	_keys[0x11] = (m & NSEventModifierFlagControl) ? 0x80 : 0;
	_keys[0x12] = (m & NSEventModifierFlagOption) ? 0x80 : 0;
}

// The type's build menu page (0 civic, 1 military, 2 wonders) for the armed BUILD option.
int MapRenderer::pageOfType(int t) {
	if (!_game || t < 0) return 0;
	const int cat = _game->type(t).cat;
	return cat >= 0 && cat <= 2 ? cat : 0;
}

// ScriptInput (sim/script_ui.hpp) from ronmap's state, written between frames. Single player: the builtins keep the
// original's multiplayer guards themselves (semaphore byte0 & 4), so the input is filled the same way either way.
void MapRenderer::fillScriptInput() {
	if (!_game) return;
	ron::sim::ScriptInput* in = ron::sim::script_input(*_game);
	if (!in) return;
	in->attached = true;
	// console.play's SelectGroup: the owner and the captains of the selection.
	in->select_who = -1;
	in->selected.clear();
	const auto& sel = !_selected.empty() ? _selected : _selectedBuilds;
	if (!sel.empty()) {
		in->select_who = sel.front().first;
		for (const auto& [who, o] : sel) {
			if (who == in->select_who) in->selected.push_back(o);
		}
	}
	// Options: the armed command and the build options panel.
	in->option = -1, in->option_object = -1, in->mode_data = 0, in->selecting_spot = false, in->build_options = false;
	if (_targeting >= 0) in->option = _targeting, in->selecting_spot = true;
	if (_buildPage >= 0) in->build_options = true, in->mode_data = _buildPage, in->option = _buildPage;
	if (_placeType >= 0) {
		const int page = _buildPage >= 0 ? _buildPage : pageOfType(_placeType);
		in->option = page, in->option_object = _placeType, in->selecting_spot = true, in->build_options = true, in->mode_data = page;
	}
	// Screen, interface rectangles (get_button_*), the objectives box (get_objectives_*).
	in->screen_w = _uiW, in->screen_h = _uiH;
	in->iface_rects.clear();
	if (_hudOn) {
		_hud.layout(_uiW, _uiH);
		for (const auto& [name, r] : _hud.named_rects()) in->iface_rects[name] = ron::sim::ScriptRect{r.l, r.r, r.t, r.b};
	}
	if (_headless && _sviewOn) layoutScriptView();  // no frames are drawn: lay the objectives box out anyway
	in->objectives_rect = _sview.objectives_rect();
	// Console: the tile under the cursor and whether it is over the interface.
	in->cursor_tx = in->cursor_ty = -1;
	in->cursor_over_iface = false;
	if (_mouseInside && _uiW > 0) {
		const simd_float2 g = groundAt(toDrawable(_mouse));
		if (g.x >= 0 && g.y >= 0 && g.x < _mesh.width && g.y < _mesh.height) in->cursor_tx = int(g.x / 192), in->cursor_ty = int(g.y / 192);
		in->cursor_over_iface = hudVisible() && _mouse.y > _hud.bar_top();
	}
	// Camera.
	in->camera_x = _lookAt.x, in->camera_y = _lookAt.y;
	in->zoom_level = _zoom;
	in->camera_panning = _pan.panning != 0;
	MapRenderer* weakSelf = this;
	in->on_screen = [weakSelf](int32_t x, int32_t y) {
		MapRenderer* me = weakSelf;
		if (!me) return false;
		const Sz size = me->drawSize();
		const float z = std::max(0.0f, me->_terrain.sample_height(float(x), float(y)));
		const simd_float2 sp = me->screenOf(simd_make_float3(float(x), float(y), z));
		const bool v = sp.x >= 0 && sp.y >= 0 && sp.x < float(size.width) && sp.y < float(size.height);
		me->_lookLog.push_back({me->_game ? me->_game->frame : 0, uint8_t(v)});
		return v;
	};
	in->keystate = _keys;
	// ScenarioData::sound: "still playing" while our player plays it; otherwise the WAV-length model decides, so a sound
	// the script starts within a frame is never reported finished before it was heard.
	in->sound_state = (_audio && _audio->voice_playing()) ? 0 : -1;
	in->graphic_clock = int32_t(_timeMs);
	in->player_profile_name = prefs::get("PlayerName", "Player");  // PlayerProfile current name (get_player_profile_name)
	// Saves: what the scripts will read this frame, by change.
	std::vector<uint8_t> state = savegame::encode_input(*in, _pendingWarnings), change;
	if (savegame::diff_input(_inputState, state, change)) _inputLog.push_back({_game->frame, std::move(change)});
	_inputState = std::move(state);
	in->user_warnings |= _pendingWarnings;
	_pendingWarnings = 0;
}

// While resuming: the interface the scripts saw at this frame when the game was played (recorded by
// fillScriptInput), and their is_on_screen answers in call order. Saves without them get the idle interface.
void MapRenderer::replayScriptInput() {
	ron::sim::ScriptInput* in = ron::sim::script_input(*_game);
	if (!in || !_replaySave || _replaySave->inputs.empty()) {
		fillScriptInput();
		return;
	}
	const auto& inputs = _replaySave->inputs;
	bool applied = false;
	while (_replayInputNext < inputs.size() && inputs[_replayInputNext].frame <= _game->frame)
		savegame::apply_input(_inputState, inputs[_replayInputNext++].change, *in), applied = true;
	if (!applied) savegame::apply_input(_inputState, {}, *in);  // unchanged since the last frame
	MapRenderer* weakSelf = this;
	in->on_screen = [weakSelf](int32_t, int32_t) {
		MapRenderer* me = weakSelf;
		const auto* save = me->_replaySave;
		const bool v = save && me->_replayLookNext < save->looks.size() && save->looks[me->_replayLookNext++].value != 0;
		me->_lookLog.push_back({me->_game->frame, uint8_t(v)});
		return v;
	};
}

scriptview::Env MapRenderer::scriptEnv() {
	scriptview::Env env;
	env.ui_w = _uiW, env.ui_h = _uiH;
	env.tick = int(_timeMs / 66.0);
	env.ms = _timeMs;
	env.local = localPlayer();
	env.game = _game.get();
	env.hud = _hudOn ? &_hud : nullptr;
	env.hud_visible = hudVisible();
	MapRenderer* weakSelf = this;
	env.project = [weakSelf](float wx, float wy, float& x, float& y) {
		MapRenderer* me = weakSelf;
		if (!me) return false;
		const float z = std::max(0.0f, me->_terrain.sample_height(std::clamp(wx, 0.0f, me->_mesh.width), std::clamp(wy, 0.0f, me->_mesh.height)));
		const simd_float2 sp = me->screenOf(simd_make_float3(wx, wy, z)) / me->_uiScale;
		x = sp.x, y = sp.y;
		return true;
	};
	return env;
}

scriptview::Callbacks MapRenderer::scriptCallbacks() {
	scriptview::Callbacks cb;
	MapRenderer* weakSelf = this;
	cb.play_voice = [weakSelf](const std::string& path) {
		MapRenderer* me = weakSelf;
		if (me && me->_audio) me->_audio->play_voice(path);
	};
	cb.stop_voice = [weakSelf]() {
		MapRenderer* me = weakSelf;
		if (me && me->_audio) me->_audio->stop_voice();
	};
	cb.music_mood = [weakSelf](const std::string& mood) {
		MapRenderer* me = weakSelf;
		if (me && me->_audio) me->_audio->set_music_mood(mood);
	};
	cb.play_effect = [weakSelf](const std::string& path) {
		MapRenderer* me = weakSelf;
		if (me && me->_audio) me->_audio->play_effect(path);
	};
	cb.camera = [weakSelf](int kind, int x, int y, int zoom) {
		MapRenderer* me = weakSelf;
		if (me) me->cameraRequest_x_y_zoom(kind, x, y, zoom);
	};
	cb.clear_selection = [weakSelf]() {
		MapRenderer* me = weakSelf;
		if (!me) return;
		me->_selected.clear(), me->_selectedBuilds.clear();
		me->selectionChanged();
	};
	cb.select_objects = [weakSelf](int who, const std::vector<int>& ids) {
		MapRenderer* me = weakSelf;
		if (!me || !me->_game) return;
		me->_selected.clear(), me->_selectedBuilds.clear();
		for (int o : ids) {
			if (o < 0) continue;
			if (o < ron::sim::kUnitLimit) me->_selected.push_back({who, o});
			else me->_selectedBuilds.push_back({who, o});
		}
		if (!me->_selected.empty()) me->_selectedBuilds.clear();  // never mixed
		me->selectionChanged();
	};
	cb.show_score = [weakSelf](bool shown) {
		MapRenderer* me = weakSelf;
		if (!me) return;
		me->_statShown = shown;
		if (shown) me->_statMode = 0;
	};
	cb.pause = [weakSelf](bool on) {
		MapRenderer* me = weakSelf;
		if (me && !me->_headless) me->_paused = on;
	};
	cb.highlight_option = [weakSelf](int option) {
		MapRenderer* me = weakSelf;
		if (me) me->_hiliteOverride = option;
	};
	cb.screenshot = [](const std::string& file) { std::printf("script: take_screenshot \"%s\" (not written)\n", file.c_str()); };
	return cb;
}

const ron::StringTables& MapRenderer::locStrings() {
	if (!_loc) {
		try {
			_loc = std::make_unique<ron::StringTables>(*_files, ron::current_language());
		} catch (const std::exception&) {
			_loc = std::make_unique<ron::StringTables>();
		}
	}
	return *_loc;
}

// player_profile.notify_flags (OptionsWinGraphics::do_load / do_save): byte / bit -> the notice_* check box.
static bool notifyOn(int byte, int mask) {
	static const char* const names[3][8] = {
	    {"notice_enemy_new_age", "notice_ally_new_age", "notice_i_new_age", "notice_future_tech_researched",
	     "notice_nukes_researched", "notice_nuke_launched", "notice_city_under_attack", "notice_ally_city_under_attack"},
	    {"notice_we_capture_city", "notice_we_lose_city", "notice_player_starts_wonder", "notice_player_finishes_wonder",
	     "notice_victory_timer", "notice_armageddon", "notice_player_leaves", "notice_reinforcements"},
	    {"notice_capital_under_attack", "notice_capital_moved", "notice_ally_capital_under_attack", "notice_cannon_time_begin",
	     "notice_cannon_time_end", nullptr, nullptr, nullptr}};
	for (int b = 0; b < 8; b++)
		if (mask == (1 << b) && byte >= 0 && byte < 3 && names[byte][b]) return opt::on(names[byte][b]);
	return false;
}

// Build::start / Build::activate: "wonder_" + the first word of the type's NAME in lower case + "_notice" (a wonder
// without such a piece gets no notice: find_tex fails).
static std::string wonderNotice(const ron::sim::Type& T) {
	std::string n = ron::sim::to_utf8(T.name);
	if (const size_t sp = n.find(' '); sp != std::string::npos && sp > 0) n.resize(sp);
	for (char& c : n) c = char(std::tolower(uint8_t(c)));
	return "wonder_" + n + "_notice";
}

// Leader::gain_tech / Build::queue_up: the final technology's notice (MISSILE_SHIELD 579 military, VIRTUAL_REALITY 581
// commerce, NANOTECHNOLOGY 582 science, GLOBAL_GOVERNMENT 580 civic).
static const char* finalNotice(int32_t t) {
	return t == 579 ? "final_military_notice" : t == 581 ? "final_commerce_notice" : t == 582 ? "final_science_notice" : "final_civic_notice";
}

void MapRenderer::speedChanged() {
	std::string sname;
	if (const ron::sim::CategoryList* cl = _game ? _game->rules->category_list("game_speeds") : nullptr)
		if (size_t(_speed) < cl->items.size()) sname = ron::sim::to_utf8(cl->items[size_t(_speed)].name);
	const std::string line = locStrings().translated_at_offset(0x11abc) + locStrings().lookup_any(sname);
	const scriptview::Env env = scriptEnv();
	if (_sviewOn) _sview.game_message(line, 0xFFFF0000, env), _sview.play_global("GAME_SPEED_CHANGE", scriptCallbacks());
	if (_headless) std::printf("frame %d: message: %s\n", _game ? _game->frame : 0, line.c_str());
}

// IFaceMainBase::do_notice for the line just built (AnimNotice, script_view.cpp).
void MapRenderer::showNotice(const std::string& text, const scriptview::Env& env) {
	// do_notice does nothing when IFACEMAINBASE has no such piece (find_tex fails: wonder_hanging_notice, ...).
	if (!_notice.empty() && !(env.hud && !env.hud->base_piece(_notice).valid())) {
		if (_sviewOn) _sview.notice(_notice, text);
		if (_headless) std::printf("frame %d: notice [%s] %s\n", _game ? _game->frame : 0, _notice.c_str(), text.c_str());
	}
	_notice.clear();
}

// Leader::gain_tech @006dcb60 messages for a notified tech (GameEvent kind 8), as the console leader sees them:
// - own tech, not a government: 2295 "$TECHNOLOGY0 research complete." in the leader's neon colour;
// - another leader's age (or final tech): 2298 "$BOZOTHECLOWN0 has researched $TECHNAME1" in RED;
// - government: own 2299 "Government changed to $DEMOCRACY0." (neon), another's 2300 "$LENIN0 has changed government
//   to $SOCIALISM1." (RED).
// TODO(ui): the leader name is get_name (say_full_name with a treaty, "Computer" for hidden teams not modelled), the
// sounds (S_RESEARCH_COMPLETE, S_AGE_ADVANCE_*, S_GOVERNMENT_CHANGE_*) are approximated; do_notice is set below.
std::string MapRenderer::techMessage(const ron::sim::GameEvent& ev, uint32_t& color, const scriptview::Env& env) {
	namespace sim = ron::sim;
	const int me = localPlayer(), t = ev.value;
	if (t < 0 || t >= sim::kNumTypes) return {};
	const ron::StringTables& loc = locStrings();
	const std::string name = sim::to_utf8(_game->type(t).display_name);
	const bool gov = sim::is_gov_type(t), age = (t >= 544 && t <= 550) || (t >= 579 && t <= 582);
	auto subst = [](std::string s, const std::string& key, const std::string& v) {
		const size_t i = s.find(key);
		if (i != std::string::npos) s.replace(i, key.size(), v);
		return s;
	};
	const std::string who = ev.who >= 0 && size_t(ev.who) < _game->leaders.size() ? _game->leaders[size_t(ev.who)].name : std::string();
	static constexpr uint32_t kRed = 0xFFFF0000;
	_msgX = ev.x, _msgY = ev.y;
	// do_notice (notify_flags): a final tech (byte 0 bit 8), a government (reinforcement_notice) or an age
	// ("age_notice" + (t - BASE_ITEMTYPES 543)) by relation (0 enemy, 1 ally, 2 self).
	const int rel = ev.who == me ? 2 : me >= 0 && sim::is_ally(*_game, me, ev.who) ? 1 : 0;
	if (sim::is_final_type(t)) {
		if (notifyOn(0, 8)) _notice = finalNotice(t);
	} else if (gov) {
		if (notifyOn(0, 1 << rel)) _notice = "reinforcement_notice";
	} else if (t >= 544 && t <= 550) {
		if (notifyOn(0, 1 << rel)) _notice = "age_notice" + std::to_string(t - 543);
	}
	if (ev.who == me) {
		color = _sview.leader_neon(env, me);
		// S_RESEARCH_COMPLETE (TODO(spec): the type slots 0x34 / 0xc that pick other keys), S_AGE_ADVANCE_PLAYER,
		// S_GOVERNMENT_CHANGE_PLAYER.
		_msgSound = gov ? "GOVERNMENT_CHANGE_PLAYER" : age ? "AGE_ADVANCE_PLAYER" : "RESEARCH_COMPLETE";
		return gov ? subst(loc.translated_at_offset(0xb39c), "$DEMOCRACY0", name) : subst(loc.translated_at_offset(0xb34c), "$TECHNOLOGY0", name);
	}
	color = kRed;
	_msgX = _msgY = -1;  // the others' lines are not located
	_msgSound = gov ? "GOVERNMENT_CHANGE_OPPONENT" : sim::is_ally(*_game, me, ev.who) ? "AGE_ADVANCE_ALLY" : "AGE_ADVANCE_OPPONENT";
	if (gov) return subst(subst(loc.translated_at_offset(0xb3b0), "$LENIN0", who), "$SOCIALISM1", name);
	if (age) return subst(subst(loc.translated_at_offset(0xb388), "$BOZOTHECLOWN0", who), "$TECHNAME1", name);
	return {};
}

// Cities::capture_city @00733380 and Leader::defeat @006ecb00 messages (GameEvent kinds 1 and 2) for the console leader.
// Capture (standard duration, at the city):
// - captor, no plunder: 275 "City of $CITYNAME0 captured." (neon); one plundered good (the captor's scarcest):
//   274 "City of $CITYNAME0 captured. Plunder: +$NUMBER0 $GOODTYPE1" (neon, duration -7); every good (capital
//   sacked): 270 "$CITYNAME0: Capital Sacked! Plunder: +$NUMBER0 All" (neon, -7);
// - victim: 277 "City of $CITYNAME0 lost." (WHITE), or with salvage 272 "$CITYNAME0: Capital Sacked! Salvage:
//   +$NUMBER0 All" (neon, -7).
// Defeat: add_simple_message(2306 "$PLAYERNAME0 defeated.", -2 duration, ping -5 = blinking) for every leader.
// TODO(ui): the located event (minimap ping, ANNOUNCE_CIRCLE, text bubbles "City Captured!" / "Captured!"), the
// third-party "Captured!" / "City Lost!" events for allies and the sounds are not done (do_notice is).
std::string MapRenderer::eventMessage(const ron::sim::GameEvent& ev, uint32_t& color, int& ticks, bool& blink,
                                      const scriptview::Env& env) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	const ron::StringTables& loc = locStrings();
	auto subst = [](std::string s, const std::string& key, const std::string& v) {
		const size_t i = s.find(key);
		if (i != std::string::npos) s.replace(i, key.size(), v);
		return s;
	};
	const int std_ticks = 5 * 45;  // message_length * 45
	ticks = std_ticks, blink = false;
	if (ev.kind == 2) {
		const std::string who = ev.who >= 0 && size_t(ev.who) < _game->leaders.size() ? _game->leaders[size_t(ev.who)].name : std::string();
		color = 0xFFB4B4B4;  // LIGHT_GREY, add_message's default
		ticks = 3 * std_ticks / 2, blink = true;
		// do_notice unless the game is over (o = semaphore byte0 & 0x40 at the defeat), byte 1 bit 0x40.
		if (ev.o == 0 && notifyOn(1, 0x40)) _notice = "defeat_notice";
		return subst(loc.translated_at_offset(0xb428), "$PLAYERNAME0", who);
	}
	if (ev.kind == 9) {
		// Object::do_damage warnings (2684..2691, WHITE, standard duration): own city / capital / raid lines for the
		// victim; allied lines (2685, 2687) when the victim is another leader allied with the console; the unit lines
		// (2689 raided, 2690 scout, 2691 attacked) only when the attacker is not allied with the victim.
		// TODO(ui): the ping (-10) / ANNOUNCE_CIRCLE and the S_* sounds.
		const int m = ev.value;
		if (m == 2683) {  // CtW: the campaign's hero in danger (the hero's name; do_notice in RED; S_YOUR_CAPITAL_ATTACKED)
			if (ev.who != me) return {};
			std::string text = loc.translated_at_offset(uint32_t(m) * 0x14);
			const sim::Unit* u = _game->unit(ev.who, ev.o2);
			const std::string name = u ? sim::to_utf8(_game->type(u->type).display_name) : std::string();
			if (const size_t i = text.find("$GENERAL0"); i != std::string::npos) text.replace(i, 9, name);
			color = 0xFFFFFFFF;
			_msgX = ev.x, _msgY = ev.y;
			_notice = "capital_under_attack_notice";
			_msgSound = "YOUR_CAPITAL_ATTACKED";
			return text;
		}
		const bool ally_line = m == 2685 || m == 2687, unit_line = m >= 2689;
		if (ally_line ? (ev.who == me || !sim::is_ally(*_game, ev.who, me)) : ev.who != me) return {};
		if (unit_line && sim::is_ally(*_game, ev.other, ev.who)) return {};
		std::string text = loc.translated_at_offset(uint32_t(m) * 0x14);
		std::string city;
		if (ev.city >= 0 && size_t(ev.city) < _game->cities[size_t(ev.who)].size()) city = _game->cities[size_t(ev.who)][size_t(ev.city)].name;
		const std::string att = ev.other >= 0 && size_t(ev.other) < _game->leaders.size() ? _game->leaders[size_t(ev.other)].name : std::string();
		// $UPPERCASE<digit> tokens: CITYNAME0 the city, any other the attacker's name.
		for (size_t i = text.find('$'); i != std::string::npos; i = text.find('$', i)) {
			size_t j = i + 1;
			while (j < text.size() && (std::isupper(uint8_t(text[j])) || std::isdigit(uint8_t(text[j])))) j++;
			const std::string key = text.substr(i, j - i), v = key == "$CITYNAME0" ? city : att;
			text.replace(i, j - i, v);
			i += v.size();
		}
		color = 0xFFFFFFFF;
		_msgX = ev.x, _msgY = ev.y;
		// do_notice (o = the sim's 400-frame throttle): city / raid byte 0 bit 0x40, allied city 0x80 (city notice);
		// capital byte 2 bit 1, allied capital bit 4 (capital notice).
		if (ev.o == 1) {
			if ((m == 2686 || m == 2688) && notifyOn(0, 0x40)) _notice = "city_under_attack_notice";
			if (m == 2687 && notifyOn(0, 0x80)) _notice = "city_under_attack_notice";
			if (m == 2684 && notifyOn(2, 1)) _notice = "capital_under_attack_notice";
			if (m == 2685 && notifyOn(2, 4)) _notice = "capital_under_attack_notice";
		}
		switch (m) {
		case 2684: _msgSound = "YOUR_CAPITAL_ATTACKED"; break;
		case 2685: case 2687: _msgSound = "ALLY_UNDER_ATTACK"; break;
		case 2686: _msgSound = "CITY_BEING_ATTACKED"; break;
		case 2688: case 2689: _msgSound = "RAID_ATTACKED"; break;
		case 2690: _msgSound = "SCOUT_ATTACKED"; break;
		default: {  // S_AIR_RAID when the attacker is a plane (vslot 0xc0); the attacker object is not in the event
			_msgSound = "BEING_ATTACKED";
			break;
		}
		}
		return text;
	}
	if ((ev.kind >= 10 && ev.kind <= 20) || (ev.kind >= 22 && ev.kind <= 25) || ev.kind == 5 || ev.kind == 6)
		return eventMessage2(ev, color, ticks, env);
	if (ev.kind == 26 || ev.kind == 27) {
		// Unit::plunder (26): 0x11ea4 "Plunder: +" (0x11e90 for a hero) + N + " " + good, or the Inca refund list
		// joined by 0x11e7c; Build::plunder (27): 0x898 (own building) / 0x8ac with $NUMBER0 and the good. Neon,
		// located, S_CARAVAN_PLUNDERED / S_BUILDING_PLUNDERED.
		if (ev.who != me) return {};
		auto gname = [&](int k) { return k >= 0 && k < 6 ? sim::to_utf8(_game->type(k).display_name) : std::string(); };
		color = _sview.leader_neon(env, me);
		_msgX = ev.x, _msgY = ev.y;
		_msgSound = ev.kind == 26 ? "CARAVAN_PLUNDERED" : "BUILDING_PLUNDERED";
		if (ev.kind == 26) {
			std::string t = loc.translated_at_offset(ev.other == 1 ? 0x11e90 : 0x11ea4);
			if (ev.value >= 0) return t + std::to_string(ev.value) + loc.translated_at_offset(0x11e40) + gname(ev.o);
			bool first = true;
			for (int k = 0; k < 6; k++) {
				if (ev.goods[size_t(k)] == 0) continue;
				if (!first) t += loc.translated_at_offset(0x11e7c);
				t += std::to_string(ev.goods[size_t(k)]) + loc.translated_at_offset(0x11e40) + gname(k);
				first = false;
			}
			return t;
		}
		std::string t = loc.translated_at_offset(ev.other == 1 ? 0x898 : 0x8ac);
		for (const char* key : {"$NUMBER0", "$NUMBER1", "$NUMBER2"}) t = subst(t, key, std::to_string(ev.value));
		for (const char* key : {"$GOODNAME0", "$GOODNAME1", "$GOODTYPE0", "$GOODTYPE1", "$RESOURCENAME0", "$RESOURCENAME1"})
			t = subst(t, key, gname(ev.o));
		return t;
	}
	if (ev.kind != 1 || (ev.who != me && ev.other != me)) return {};
	std::string city;
	if (ev.who >= 0 && ev.who < 8 && ev.value >= 0 && size_t(ev.value) < _game->cities[size_t(ev.who)].size())
		city = _game->cities[size_t(ev.who)][size_t(ev.value)].name;
	const auto& goods = ev.who == me ? ev.goods : ev.goods2;
	int n = 0, k1 = -1, amount = 0;
	for (int k = 0; k < 6; k++) {
		if (goods[size_t(k)] > 0) n++, k1 = k, amount = std::max(amount, goods[size_t(k)]);
	}
	color = _sview.leader_neon(env, me);
	if (ev.who >= 0 && ev.who < 8 && ev.value >= 0 && size_t(ev.value) < _game->cities[size_t(ev.who)].size()) {
		const ron::sim::City& c = _game->cities[size_t(ev.who)][size_t(ev.value)];
		_msgX = c.x, _msgY = c.y;
	}
	_msgSound = ev.who == me ? "YOU_CAPTURED_CITY" : "YOUR_CITY_CAPTURED";
	if (ev.who == me) {
		if (n == 0) {
			if (notifyOn(1, 2)) _notice = "city_captured_notice";  // (byte 1 bit 2 for both lines, as the original)
			return subst(loc.translated_at_offset(0x157c), "$CITYNAME0", city);
		}
		ticks = 4 * std_ticks;  // (1 - (-7)) / 2
		if (n == 1)
			return subst(subst(subst(loc.translated_at_offset(0x1568), "$CITYNAME0", city), "$NUMBER0", std::to_string(amount)),
			             "$GOODTYPE1", sim::to_utf8(_game->type(k1).display_name));
		return subst(subst(loc.translated_at_offset(0x1518), "$CITYNAME0", city), "$NUMBER0", std::to_string(amount));
	}
	if (n == 0) {
		color = 0xFFFFFFFF;
		if (notifyOn(1, 2)) _notice = "city_lost_notice";
		return subst(loc.translated_at_offset(0x15a4), "$CITYNAME0", city);
	}
	ticks = 4 * std_ticks;
	return subst(subst(loc.translated_at_offset(0x1540), "$CITYNAME0", city), "$NUMBER0", std::to_string(amount));
}

// GameEvents 10..18 (sim/game.hpp) as the console's MessageWin lines:
// - 10 LeaderOut::say_meet: 2283 "You have encountered $LEADERNAME0!" in the met leader's neon (meeter = console);
// - 11 Leader::set_diplo between two others the console has met: 2337..2340 "$DUBYA0 and $SADDAM1 have gone to war /
//   broken their alliance / made peace / made an alliance." in DARK_ORANGE (S_OTHER_NATION_DIPLO);
// - 12 Leader::ally_diplo for the console: 2341 "War declared with $KINGGEORGE0!" / 2342 "Alliance cancelled with
//   $YOURDADDY0!" in the other leader's text colour (S_THEY_DECLARE_WAR);
// - 13 Unit::explore_goody: 3672 "EXPLORATION: +$NUMBER0 $RESOURCENAME0" (neon, located);
// - 14 Unit::suffer_attrition: 3697 (3696 in Russian land) WHITE, then 3698 / 3699 "Build Supply Wagons at a
//   (Siege) Factory..." RED (S_ATTRITION_WARNING);
// - 15 Unit::check_fuel: 3689 "Your planes are crashing..." WHITE (S_PLANE_OUT_OF_FUEL);
// - 16 City::assimilate: 283 "City of $CITYNAME0 assimilated!" (neon, S_CITY_ASSIMILATED);
// - 17 City::check_upgrade: 282 "$PARIS0 is now a $LARGECITY1." (neon, S_CITY_UPGRADED);
// - 18 City::new_caravan: 285 "Caravan arrives at $CITYNAME0: +$NUMBER0 $GOODNAME1" (neon, S_FIRST_CARAVAN).
// - 5 / 6 Leader::lost_capital / recapture_capital (capital elimination only): 2308 / 2310 for the console, 2309 /
//   2311 for its allies, RED (S_YOUR / ALLY_CAPITAL_TAKEN / RECOVERED);
// - 22 Build::activate: 99 "City of $CITYNAME0 founded." (RED, S_RESEARCH_COMPLETE); 101 / 100 the capital moved
//   (console, S_YOUR_CAPITAL_MOVE) or 103 / 102 "$LEADERNAME0: ..." (others, S_OTHER_CAPITAL_MOVE), RED; 107 / 106
//   "$WONDERNAME0 finished / captured!" (console, WHITE) or 109 / 108 "$PRESIDENTCLINTON0 has finished / captured a
//   wonder: $WONDERNAME1!" (S_WONDER_FINISHED / CAPTURED); 104 "Wonder construction abandoned" (WHITE, duration -8,
//   S_WONDER_ASSED_OFF);
// - 23 Build::train: 125 "$UNITTYPE0(s) created." (neon, located);
// - 24 Build::do_queue (add_feedback, RED): 129 / 130 population limit (S_POP_LIMIT), 132 caravan limit;
// - 25 Build::do_queue: 135 "$CAPTAINKIRK0 is developing NUCLEAR WEAPONS!" for the others (RED, S_ALLY / ENEMY_NUKE_RESEARCH).
// TODO(ui): "Population limit!" every 220 frames, say_full_name (titles), the unit's own S_CREATED sound,
// the airbase limit bubble.
std::string MapRenderer::eventMessage2(const ron::sim::GameEvent& ev, uint32_t& color, int& ticks, const scriptview::Env& env) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	const ron::StringTables& loc = locStrings();
	auto subst = [](std::string s, const std::string& key, const std::string& v) {
		const size_t i = s.find(key);
		if (i != std::string::npos) s.replace(i, key.size(), v);
		return s;
	};
	auto name = [&](int who) {
		return who >= 0 && size_t(who) < _game->leaders.size() ? _game->leaders[size_t(who)].name : std::string();
	};
	auto city_name = [&](int who, int c) {
		return who >= 0 && who < 8 && c >= 0 && size_t(c) < _game->cities[size_t(who)].size() ? _game->cities[size_t(who)][size_t(c)].name
		                                                                                     : std::string();
	};
	auto good = [&](int t) { return t >= 0 && t < sim::kNumTypes ? sim::to_utf8(_game->type(t).display_name) : std::string(); };
	// The short map labels are separate translations from the located messages in the console.
	auto bubble = [&](const std::string& text) {
		if (text.empty() || ev.x < 0 || ev.y < 0) return;
		if (_sviewOn) _sview.add_bubble(text, float(ev.x), float(ev.y), me, env);
		if (_headless) std::printf("frame %d: bubble: %s\n", _game->frame, text.c_str());
	};
	ticks = 5 * 45;
	switch (ev.kind) {
		case 10:
			if (ev.who != me) return {};
			color = _sview.leader_neon(env, ev.other);
			return subst(loc.translated_at_offset(0xb248), "$LEADERNAME0", name(ev.other));
		case 11: {
			if (ev.who == me || ev.other == me || me < 0) return {};
			const sim::Leader& L = _game->leaders[size_t(me)];
			if (!(L.treaty(ev.who) & 1) || !(L.treaty(ev.other) & 1)) return {};
			const uint32_t off = ev.value == 0 ? 0xb694 : ev.value == 1 ? (ev.o == 2 ? 0xb6a8 : 0xb6bc) : 0xb6d0;
			color = 0xFFFF8C00;  // DARK_ORANGE (value assumed)
			_msgSound = "OTHER_NATION_DIPLO";
			return subst(subst(loc.translated_at_offset(off), "$DUBYA0", name(ev.who)), "$SADDAM1", name(ev.other));
		}
		case 12:
			if (ev.who != me) return {};
			color = _sview.leader_text(env, ev.other);
			_msgSound = "THEY_DECLARE_WAR";
			return ev.value == 0 ? subst(loc.translated_at_offset(0xb6e4), "$KINGGEORGE0", name(ev.other))
			                     : subst(loc.translated_at_offset(0xb6f8), "$YOURDADDY0", name(ev.other));
		case 13:
			if (ev.who != me) return {};
			color = _sview.leader_neon(env, me);
			_msgX = ev.x, _msgY = ev.y;
			bubble(subst(subst(loc.translated_at_offset(0x11ecc), "$NUMBER0", std::to_string(ev.o)), "$RESOURCENAME0", good(ev.value)));
			return subst(subst(loc.translated_at_offset(0x11ee0), "$NUMBER0", std::to_string(ev.o)), "$RESOURCENAME0", good(ev.value));
		case 14: {
			if (ev.who != me) return {};
			_msgX = ev.x, _msgY = ev.y;
			_msgSound = "ATTRITION_WARNING";
			// the second line (RED) goes out right after this one
			_pendingLine = loc.translated_at_offset(ev.o2 ? 0x120e8 : 0x120fc);
			_pendingColor = 0xFFFF0000;
			color = 0xFFFFFFFF;
			return loc.translated_at_offset(ev.o ? 0x120c0 : 0x120d4);
		}
		case 15:
			if (ev.who != me) return {};
			color = 0xFFFFFFFF;
			_msgX = ev.x, _msgY = ev.y;
			_msgSound = "PLANE_OUT_OF_FUEL";
			return loc.translated_at_offset(0x12020);
		case 16:
			if (ev.who != me) return {};
			color = _sview.leader_neon(env, me);
			_msgX = ev.x, _msgY = ev.y;
			_msgSound = "CITY_ASSIMILATED";
			bubble(loc.translated_at_offset(0x1630));
			return subst(loc.translated_at_offset(0x161c), "$CITYNAME0", city_name(ev.who, ev.value));
		case 17:
			if (ev.who != me) return {};
			color = _sview.leader_neon(env, me);
			_msgX = ev.x, _msgY = ev.y;
			_msgSound = "CITY_UPGRADED";
			return subst(subst(loc.translated_at_offset(0x1608), "$PARIS0", city_name(ev.who, ev.value)), "$LARGECITY1", good(ev.o));
		case 18:
			if (ev.who != me) return {};
			color = _sview.leader_neon(env, me);
			_msgX = ev.x, _msgY = ev.y;
			_msgSound = "FIRST_CARAVAN";
			bubble(subst(subst(loc.translated_at_offset(0x1658), "$NUMBER0", std::to_string(ev.o)), "$GOODNAME0", good(ev.o2)));
			return subst(subst(subst(loc.translated_at_offset(0x1644), "$CITYNAME0", city_name(ev.other, ev.value)), "$NUMBER0",
			                   std::to_string(ev.o)),
			             "$GOODNAME1", good(ev.o2));
		case 19:
			// Order feedback (MessageWin::add_feedback in RED, S_INVALID_ORDER).
			if (ev.who != me) return {};
			color = 0xFFFF0000;
			_msgSound = "INVALID_ORDER";
			return loc.translated_at_offset(uint32_t(ev.value));
		case 20:
			// Build::do_missile_launch: S_MISSILE_LAUNCHED (no line) / 0x8e8 "nuke launched" + S_NUKE_LAUNCHED for the
			// owner; 0x8fc "missile detected" + S_MISSILE_DETECTED / 0x8d4 "nuke detected" + S_NUKE_DETECTED for the others.
			color = 0xFFFFFFFF;
			_msgX = ev.x, _msgY = ev.y;
			if (ev.who == me) {
				_msgSound = ev.value ? "NUKE_LAUNCHED" : "MISSILE_LAUNCHED";
				return ev.value ? loc.translated_at_offset(0x8e8) : std::string();
			}
			_msgSound = ev.value ? "NUKE_DETECTED" : "MISSILE_DETECTED";
			if (ev.value && notifyOn(0, 0x20)) _notice = "launch_notice";
			return loc.translated_at_offset(ev.value ? 0x8d4 : 0x8fc);
		case 5: case 6: {
			if (_game->info.elimination != 1 || me < 0) return {};
			const bool own = ev.who == me;
			if (!own && !sim::is_ally(*_game, ev.who, me)) return {};
			color = 0xFFFF0000;
			if (ev.kind == 5) {
				_msgSound = own ? "YOUR_CAPITAL_TAKEN" : "ALLY_CAPITAL_TAKEN";
				return loc.translated_at_offset(own ? 0xb450 : 0xb464);
			}
			_msgSound = own ? "YOUR_CAPITAL_RECOVERED" : "ALLY_CAPITAL_RECOVERED";
			return loc.translated_at_offset(own ? 0xb478 : 0xb48c);
		}
		case 22: {
			const bool own = ev.who == me;
			_msgX = ev.x, _msgY = ev.y;
			switch (ev.value) {
				case 1:
					if (!own) return {};
					color = 0xFFFF0000;
					_msgSound = "RESEARCH_COMPLETE";
					return subst(loc.translated_at_offset(0x7bc), "$CITYNAME0", city_name(ev.who, ev.city));
				case 2:
					color = 0xFFFF0000;
					if (own) {
						if (notifyOn(2, 2)) _notice = "capital_moved";
						_msgSound = "YOUR_CAPITAL_MOVE";
						return subst(loc.translated_at_offset(ev.o ? 0x7d0 : 0x7e4), "$CITYNAME0", city_name(ev.who, ev.city));
					}
					if (notifyOn(2, 1)) _notice = "capital_notice";  // (byte 2 bit 1, as the original)
					_msgSound = "OTHER_CAPITAL_MOVE";
					return subst(subst(loc.translated_at_offset(ev.o ? 0x7f8 : 0x80c), "$LEADERNAME0", name(ev.who)), "$CITYNAME1",
					             city_name(ev.who, ev.city));
				case 3: case 4: {
					const bool fin = ev.value == 3;
					_msgSound = fin ? "WONDER_FINISHED" : "WONDER_CAPTURED";
					if (fin && ev.o >= 0 && ev.o < sim::kNumTypes && notifyOn(1, 8)) _notice = wonderNotice(_game->type(ev.o));
					if (own) {
						color = 0xFFFFFFFF;
						return subst(loc.translated_at_offset(fin ? 0x85c : 0x848), "$WONDERNAME0", good(ev.o));
					}
					color = _sview.leader_text(env, ev.who);
					return subst(subst(loc.translated_at_offset(fin ? 0x884 : 0x870), "$PRESIDENTCLINTON0", name(ev.who)), "$WONDERNAME1",
					             good(ev.o));
				}
				case 5:
					if (!own) return {};
					color = 0xFFFFFFFF;
					ticks = 9 * ticks / 2;  // duration -8: (1 + 8) / 2 lengths
					_msgSound = "WONDER_ASSED_OFF";
					return subst(loc.translated_at_offset(0x820), "$WONDERNAME0", good(ev.o));
				default: return {};
			}
		}
		case 23:
			if (ev.who != me) return {};
			color = _sview.leader_neon(env, me);
			_msgX = ev.x, _msgY = ev.y;
			return subst(loc.translated_at_offset(0x9c4), "$UNITTYPE0", good(ev.value));
		case 24:
			if (ev.who != me) return {};
			color = 0xFFFF0000;
			if (ev.value == 0) {
				_msgSound = "POP_LIMIT";
				return loc.translated_at_offset(ev.o ? 0xa28 : 0xa14);
			}
			return loc.translated_at_offset(0xa50);
		case 25:
			if (ev.who == me || me < 0) return {};
			color = 0xFFFF0000;
			_msgSound = sim::is_ally(*_game, ev.who, me) ? "ALLY_NUKE_RESEARCH" : "ENEMY_NUKE_RESEARCH";
			if (notifyOn(0, 0x10)) _notice = "nuke_research_notice";
			return subst(loc.translated_at_offset(0xa8c), "$CAPTAINKIRK0", name(ev.who));
		default: return {};
	}
}

// BuildTypeOut::say_blocked @635c50: the reason appended to "Invalid location: " (sim::block codes; the farm,
// wonder and colonize cases with their counts are not reproduced and use the generic line 0xe60).
static uint32_t blockedReason(int32_t r) {
	namespace b = ron::sim::block;
	switch (r) {
		case b::kBuilding: return 0xaa0;
		case b::kMountain: return 0xab4;
		case b::kRock: return 0xac8;
		case b::kRuins: return 0xadc;
		case b::kNoOil: return 0xaf0;
		case b::kForest: return 0xb04;
		case b::kRare: return 0xb18;
		case b::kNoResources: return 0xb2c;
		case b::kNoForest: return 0xb40;
		case b::kForestTaken: return 0xb54;
		case b::kNoMountain: return 0xb68;
		case b::kMountainTaken: return 0xb7c;
		case b::kWater: return 0xb90;
		case b::kLand: case b::kDockWater: return 0xba4;
		case b::kDockLand: return 3000;
		case b::kDockTerr: return 0xbcc;
		case 19: return 0xbe0;  // BLOCKED_CITY_RADIUS
		case b::kCityDistance: return 0xbf4;
		case b::kFortDistance: return 0xc08;
		case b::kFortCityDistance: return 0xc1c;
		case b::kTerritory: return 0xc30;
		case b::kEnemyTerritory: return 0xc44;
		case b::kEnemyTerritory2: return 0xc58;
		case b::kNeutralTerritory: return 0xc6c;
		case 27: return 0xc80;  // BLOCKED_PEACEFUL_TERRITORY
		case b::kPortCity: return 0xca8;
		case b::kPortFort: return 0xcbc;
		case b::kOutsideTown: return 0xd0c;
		case b::kRazingTown: return 0xcf8;
		case b::kOffMap: return 0xd20;
		case b::kUnseen: return 0xd34;
		case b::kSeen: return 0xd48;
		case b::kOne: return 0xd84;
		case b::kOneOther: return 0xdac;
		default: return 0xe60;
	}
}

// GameEvent 29 (sim::game_message: the MessageWin lines of the simulation, see engine/sim/game.hpp) and 7 (Build::
// check_capture: 95 "$BUILDTYPE0 captured!" RED, located, S_YOUR_CITY_CAPTURED for the loser / S_YOU_CAPTURED_CITY
// for the captor). Per string offset the parameters (other / o2 / city) fill the $TOKENS; the colour codes are
// sim::kMsg*; style 1 replaces the feedback line, 2 shows a text bubble only, 3 a line and its bubble.
void MapRenderer::gameMessage(const ron::sim::GameEvent& ev, const scriptview::Env& env, const scriptview::Callbacks& cb) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	_notice.clear();
	if (me < 0 || !_game) return;
	const ron::StringTables& loc = locStrings();
	auto L = [&](uint32_t off) { return loc.translated_at_offset(off); };
	auto subst = [](std::string s, const std::string& key, const std::string& v) {
		const size_t i = s.find(key);
		if (i != std::string::npos) s.replace(i, key.size(), v);
		return s;
	};
	auto name = [&](int who) {
		return who >= 0 && size_t(who) < _game->leaders.size() ? _game->leaders[size_t(who)].name : std::string();
	};
	auto tname = [&](int t) { return t >= 0 && t < sim::kNumTypes ? sim::to_utf8(_game->type(t).display_name) : std::string(); };
	const int std_ticks = 5 * 45;
	int ticks = ev.duration < -1 ? ((1 - ev.duration) * std_ticks) / 2 : std_ticks;
	int style = ev.style;
	std::string text, bubble;
	uint32_t color = 0xFFFF0000;
	std::string sound = ev.text;
	int x = ev.x, y = ev.y, who_color = ev.who;
	if (ev.kind == 7) {
		if (ev.who != me && ev.other != me) return;
		const sim::Object* b = _game->object(ev.who, ev.o2);
		text = subst(L(0x76c), "$BUILDTYPE0", b ? tname(b->type) : std::string());
		if (b) x = b->x, y = b->y;
		sound = ev.other == me ? "YOUR_CITY_CAPTURED" : "YOU_CAPTURED_CITY";
	} else {
		if (ev.who != me && ev.who != -1) return;
		const int p1 = ev.other, p2 = ev.o2, p3 = ev.city;
		switch (ev.value) {
			case -1:  // a located ping only (MessageWin::add_event)
				if (_sviewOn && x >= 0) _sview.add_event(float(x), float(y), uint32_t(ev.o), env);
				return;
			case sim::kMsgSayNoWar: text = sayNoWar(); break;
			case sim::kMsgTellNoWar:  // Console::tell_no_war (S_INVALID_ORDER)
				if (!sim::war_allowed(*_game)) {
					text = sayNoWar();
				} else {
					const std::string hk = keymap::hotkey_for(163);  // OPTION_DIPLO
					text = hk.empty() ? L(0x35c0) : subst(L(0x35ac), "$HOTKEY0", hk);
				}
				break;
			case -2:  // LeaderOut::warn_resources for type p1
				warnResources(p1, -1);
				return;
			case 0x123a4: text = tname(p1) + L(0x12390) + L(0x123a4); break;
			case 0x123b8: text = subst(L(0x123b8), "$BUILDINGNAME0", tname(p1)); break;
			case 0x123e0: text = L(0x123e0) + tname(p1); break;
			case 0x15f4: text = subst(L(0x15f4), "$BUILDTYPE0", tname(p1)); break;
			case 0x794:
				text = subst(subst(subst(L(0x794), "$BUILDINGNAME0", tname(p1)), "$NUMBER0", std::to_string(p3)), "$GOODNAME1",
				             tname(p2));
				break;
			case 0x780:  // Build::start of a wonder, for every player
				who_color = p1;
				text = subst(subst(L(0x780), "$KINGTUT0", name(p1)), "$WONDERNAME1", tname(p2));
				if (p2 >= 0 && p2 < sim::kNumTypes && notifyOn(1, 4)) _notice = wonderNotice(_game->type(p2));
				break;
			case 0x910:  // a final technology researched by another player
				if (p1 == me) return;
				who_color = p1;
				text = subst(subst(L(0x910), "$GOVERNORVENTURA0", name(p1)), "$INFORMATIONAGE1", tname(p2));
				if (notifyOn(0, 8)) _notice = finalNotice(p2);
				break;
			case 0x8340: text = subst(L(0x8340), "$TECHNOLOGY0", tname(p1)); break;
			case 0x832c: text = L(0x832c) + L(blockedReason(p1)); break;
			case 0xb720: text = subst(L(0xb720), "$GOODTYPE0", tname(p1)); break;
			case 0xc60c: {
				const std::string hk = keymap::hotkey_for(163);  // OPTION_DIPLO
				text = hk.empty() ? L(0xc620) : subst(L(0xc60c), "$HOTKEY0", hk);
				break;
			}
			case 0x11f44:  // "Scout is idle." unless the scout is selected here
				for (const auto& [w, o] : _selected)
					if (w == ev.who && o == p1) return;
				text = L(0x11f44);
				break;
			case 0xd124: {  // salvage: "Salvage: +n Good" then ", +n Good"; the bubble without the prefix
				for (int k = 0; k < 6; k++) {
					const int v = ev.goods[size_t(k)];
					if (v == 0) continue;
					const std::string part = subst(subst(L(0xd138), "$NUMBER0", std::to_string(v)), "$GOODNAME1", tname(k));
					if (text.empty()) {
						text = subst(subst(L(0xd124), "$NUMBER0", std::to_string(v)), "$GOODNAME1", tname(k));
						bubble = part;
					} else {
						text += L(0xd14c) + part;
						bubble += L(0xd14c) + part;
					}
				}
				break;
			}
			// GameDaemon::process_victory (who -1): p1 the leader, p2 the number, p3 = 1 with team mates.
			case 0x68d8:
				text = subst(subst(L(p3 ? 0x68c4 : 0x68d8), "$PRESIDENTRICHARDNIXON0", name(p1)), "$NUMBER0", std::to_string(p2));
				if (!sim::is_ally(*_game, p1, me)) _pendingLine = L(0x68ec), _pendingColor = 0xFFFF0000;
				break;
			case 0x6914:
				if (sim::is_ally(*_game, p1, me)) return;
				text = subst(subst(L(p3 ? 0x6900 : 0x6914), "$PRESIDENTRICHARDNIXON0", name(p1)), "$NUMBER0", std::to_string(p2));
				_pendingLine = L(0x68ec), _pendingColor = 0xFFFF0000;
				break;
			case 0x693c:
				text = subst(subst(L(p3 ? 0x6928 : 0x693c), "$THEARTISTFORMERLYKNOWNASPRINCE0", name(p1)), "$NUMBER0",
				             std::to_string(p2));
				break;
			case 0x6964: {
				const bool other = p1 != me && !sim::is_team(*_game, p1, me);
				if (sound == "POP_VICTORY_WARNING" && !other) return;
				text = subst(subst(L(p3 ? 0x6950 : 0x6964), "$VICEPRESIDENTDANQUAYLE0", name(p1)), "$NUMBER0", std::to_string(p2));
				if (other) _pendingLine = L(0x6978), _pendingColor = 0xFFFF0000;
				break;
			}
			case 0xf104: case 0xf0f0:  // Player::resign / drop: the others read the line, the player hears S_YOU_RESIGN
				if (p1 == me) {
					const char* own = ev.value == 0xf0f0 ? "YOU_QUIT" : "YOU_RESIGN";
					if (_sviewOn) _sview.play_global(own, cb);
					if (_headless) std::printf("frame %d: sound %s\n", _game->frame, own);
					return;
				}
				text = subst(L(uint32_t(ev.value)), "$PLAYERNAME0", name(p1));
				if (ev.value == 0xf0f0) {
					// Player::drop: drop_notice (notify byte 1 bit 0x40, not in a finished game), S_ALLY_RESIGNED for
					// the team / a mutual ally, else S_ENEMY_RESIGNED.
					if (!_game->game_over && notifyOn(1, 0x40)) _notice = "drop_notice";
					sound = sim::is_team(*_game, p1, me) || (sim::is_ally(*_game, me, p1) && sim::is_ally(*_game, p1, me))
					            ? "ALLY_RESIGNED" : "ENEMY_RESIGNED";
				}
				break;
			case 0x698c: case 0x69a0: case 0x69b4:
				text = L(uint32_t(ev.value));
				if (p1 == 1) _pendingLine = L(_game->info.team[size_t(me & 7)] == 0 ? 0x69c8 : 0x69dc), _pendingColor = 0xFFFF0000;
				break;
			default:
				text = L(uint32_t(ev.value));
				if (!ev.arg.empty()) {  // the string's first $NAME0 (CtW reinforcements: the territory)
					const size_t i = text.find('$');
					size_t j = i == std::string::npos ? i : i + 1;
					while (j != std::string::npos && j < text.size() && (std::isupper(uint8_t(text[j])) || text[j] == '_')) ++j;
					if (j != std::string::npos && j < text.size() && std::isdigit(uint8_t(text[j]))) text.replace(i, j + 1 - i, ev.arg);
				}
				break;
		}
		const uint32_t c = uint32_t(ev.o);
		color = c == sim::kMsgFeedback ? 0xFFFF0000
		        : c == sim::kMsgNeon   ? _sview.leader_neon(env, who_color < 0 ? me : who_color)
		        : c == sim::kMsgText   ? _sview.leader_text(env, p1)
		                               : c;
	}
	if (text.empty()) return;
	if (bubble.empty()) bubble = text;
	if (style == 2 || style == 3) {
		if (_sviewOn && x >= 0) _sview.add_bubble(bubble, float(x), float(y), ev.who >= 0 ? ev.who : me, env);
		if (_headless) std::printf("frame %d: bubble: %s\n", _game->frame, bubble.c_str());
		if (style == 2) return;
	}
	_msgSound = sound, _msgX = x, _msgY = y;
	if (style == 1) {
		if (_sviewOn) _sview.set_feedback(text, env, color);
		if (_headless) std::printf("frame %d: feedback: %s\n", _game->frame, text.c_str());
		_msgX = _msgY = -1;
	} else {
		if (_sviewOn) _sview.game_message(text, color, env, ticks, false);
		if (_headless) std::printf("frame %d: message: %s\n", _game->frame, text.c_str());
	}
	showNotice(text, env);
	messageExtras(color, env, cb);
	if (!_pendingLine.empty()) {
		if (_sviewOn) _sview.game_message(_pendingLine, _pendingColor, env, ticks, false);
		if (_headless) std::printf("frame %d: message: %s\n", _game->frame, _pendingLine.c_str());
		_pendingLine.clear();
	}
	_msgSound.clear(), _msgX = _msgY = -1;
}

// The located event (MessageWin::add_event: minimap ping in the message colour, ANNOUNCE_CIRCLE) and the
// SoundGlobal one-shot of the message just added.
void MapRenderer::messageExtras(uint32_t color, const scriptview::Env& env, const scriptview::Callbacks& cb) {
	if (_sviewOn && _msgX >= 0 && _msgY >= 0) _sview.add_event(float(_msgX), float(_msgY), color, env);
	if (!_msgSound.empty() && _sviewOn) _sview.play_global(_msgSound, cb);
	if (_headless && !_msgSound.empty()) std::printf("frame %d: sound %s\n", _game->frame, _msgSound.c_str());
}

savegame::Save MapRenderer::makeSave(bool snapshot) {
	savegame::Save s;
	s.setup = g_lan ? g_lan->setup() : g_setup;  // LAN: the seats and players as the host sent them
	s.setup.resume.clear();
	s.setup.scenario = _scenarioArg;
	s.setup.seed = _simSeed;
	s.setup.difficulty = g_difficulty;
	s.local_play = localPlayer();
	s.frame = _game->frame;
	s.commands = _cm.recorded;
	s.popups = _popupLog;
	// Playback reads the recording directly. A save made while watching needs just the
	// input changes already consumed, so replay can reconstruct the same script state.
	if (_playback && !_playback->inputs.empty())
		s.inputs.assign(_playback->inputs.begin(), _playback->inputs.begin() + _replayInputNext);
	else
		s.inputs = _inputLog;
	s.looks = _lookLog;
	if (snapshot) {
		s.snapshot = ron::sim::snapshot_save(*_game);
		s.snapshot_layout = ron::sim::snapshot_layout();
	}
	std::string name = _scenarioArg;
	if (const size_t k = name.find_last_of("/\\"); k != std::string::npos) name = name.substr(k + 1);
	if (const size_t k = name.rfind('.'); k != std::string::npos && name.rfind("random:", 0) != 0) name = name.substr(0, k);
	const int secs = s.frame / 15;
	char t[64];
	std::snprintf(t, sizeof t, " (%d:%02d:%02d)", secs / 3600, secs / 60 % 60, secs % 60);
	s.title = name + t;
	return s;
}

bool MapRenderer::saveGame(const std::string& path, std::string* error) {
	if (!_game) {
		if (error) *error = "no game";
		return false;
	}
	return savegame::write(path, makeSave(true), error);
}

// RecordGame::init_record @9537a0: <record dir>[\Multi]\ + "Playback - " (loc 0xf12c) + String::time_stamp(-1, ".",
// "'") + ".rcx" (loc 0xf140). The original writes the stream as the game runs and gzips it in finalize; the commands
// are kept in memory here (CommandManager::recorded) and written once.
std::string MapRenderer::writeRecording(std::string* error) {
	if (!playbackAvailable() || (_game->frame < 75 && !_playbackAfterQuit)) return {};
	const std::time_t now = std::time(nullptr);
	char stamp[64];
	std::strftime(stamp, sizeof stamp, "%Y.%m.%d %H'%M'%S", std::localtime(&now));
	const std::string path = savegame::records_folder(g_lan != nullptr) + "/" +
	                         locStrings().translated_at_offset(0xf12c) + stamp + ".rcx";
	if (!savegame::write(path, makeSave(false), error)) return {};
	return path;
}

bool MapRenderer::playbackAvailable() const {
	return _game && !_playback && !g_ctw && opt::on("record_games");
}

void MapRenderer::startPlayback(std::unique_ptr<savegame::Save> s) {
	_playback = std::move(s);
	_playbackNext = 0, _playbackEnded = false;
	if (!g_lan) _game->local_play = _playback->local_play;
	_cm.sink = [](int32_t, std::vector<ron::sim::Command>&&) {};  // the viewer's own orders go nowhere
	_replayPopups = _playback->popups, _replayPopupNext = 0;
	_replaySave = _playback.get(), _replayInputNext = _replayLookNext = 0;
	_inputState.clear();
}

// With a state snapshot this build can read, applies it at once (the logs go on from the save's). Otherwise executes
// the save's commands and popup answers frame by frame as stepSimulation would (commands of frame f, then
// Game::do_frame), without presentation, then drops the messages and script events of the replayed frames.
// Scripts that read the interface (tutorials) get back what they read when the game was played (replayScriptInput).
bool MapRenderer::resumeFrom(const savegame::Save& s, std::string* error) {
	if (!_game) {
		if (error) *error = "no game";
		return false;
	}
	if (!g_lan) _game->local_play = s.local_play;  // LAN: the seat this peer was given
	if (!s.snapshot.empty() && s.snapshot_layout == ron::sim::snapshot_layout()) {
		const int32_t local = _game->local_play;
		std::string e;
		if (!ron::sim::snapshot_load(*_game, s.snapshot, &e)) {
			// The walk stops at the first field that does not fit, so the game is half loaded: nothing to go on with.
			if (error) *error = "damaged state snapshot: " + e;
			return false;
		}
		_game->local_play = local;
		_cm.recorded = s.commands;
		_popupLog = s.popups, _replayPopups.clear(), _replayPopupNext = 0;
		_inputLog = s.inputs, _lookLog = s.looks;
		_inputState.clear();  // the next record is a full state
		finishResume();
		return true;
	}
	_replayPopups = s.popups, _replayPopupNext = 0;
	_replaySave = &s, _replayInputNext = _replayLookNext = 0;
	_inputState.clear();
	_inputLog = s.inputs;  // the recording goes on from the saved frame
	_lookLog.clear();
	_replaying = true;
	size_t k = 0;
	const size_t n = s.commands.size();
	auto run_cmds = [&]() {
		while (k < n && s.commands[k].frame <= _game->frame) _cm.replay(*_game, s.commands[k++]);
	};
	while (_game->frame < s.frame) {
		run_cmds();
		replayScriptInput();
		const int32_t before = _game->frame;
		_game->do_frame();
		if (_game->frame == before) {
			_replaying = false;
			_replaySave = nullptr;
			if (error) *error = "saved game replay ended before the saved frame";
			return false;
		}
	}
	run_cmds();
	_replaying = false;
	_replaySave = nullptr;
	finishResume();
	if (k != n && error) *error = "some commands were after the saved frame";
	return true;
}

// After a resume: the LAN lockstep and the presentation start again at the saved frame.
void MapRenderer::finishResume() {
	if (g_lan) {  // the lockstep starts again at the saved frame on every peer
		g_lan->begin(_game->frame);
		_netSent = _game->frame - 1;
	}
	_gameEventsSeen = _game->events.size();
	if (_game->heights.h != _terrain.heights) refreshTerrainHeights();  // a save made after terraforming
	if (const ron::sim::ScriptPresentation* p = pres()) _sview.skip_events(*p);
	_curView = ron::sim::make_view(*_game);
	_damageFlashes.clear();
	_prevView = _curView;
	indexPrevView();
	syncSimBuildings();
}

// After each Game::do_frame: the presentation queue, the local game-over, and --script-log output.
void MapRenderer::consumeScript() {
	if (!_game) return;
	const ron::sim::ScriptPresentation* p = pres();
	const scriptview::Env env = scriptEnv();
	const scriptview::Callbacks cb = scriptCallbacks();
	if (p && _scriptLog) logScript(*p);
	if (p && _sviewOn) _sview.consume(*p, env, cb);
	if (p && !p->highlight_active) _hiliteOverride = -1;
	for (; _gameEventsSeen < _game->events.size(); _gameEventsSeen++) {
		const ron::sim::GameEvent& ev = _game->events[_gameEventsSeen];
		const int me = localPlayer();
		if (ev.kind == 8) {
			uint32_t color = 0;
			_msgSound.clear(), _msgX = _msgY = -1;
			_notice.clear();
			const std::string text = techMessage(ev, color, env);
			if (!text.empty() && _sviewOn) _sview.game_message(text, color, env);
			if (!text.empty()) messageExtras(color, env, cb);
			if (!text.empty() && _headless) std::printf("frame %d: message: %s\n", _game->frame, text.c_str());
			if (!text.empty()) showNotice(text, env);
			_notice.clear();
			if (ev.value == 315 && me >= 0) {
				// Leader::gain_tech, t == NUCLEARMISSILE: 0xb360 (own) / 0xb374 "$...0" (another leader) in RED,
				// S_NUKES_DISCOVERED / S_ALLY / ENEMY_NUKES_DISCOVERED, nuke_research_notice (byte 0 bit 0x10).
				const ron::StringTables& loc = locStrings();
				std::string line = loc.translated_at_offset(ev.who == me ? 0xb360 : 0xb374);
				if (ev.who != me) {
					const size_t i = line.find('$');
					size_t j = i == std::string::npos ? i : i + 1;
					while (j != std::string::npos && j < line.size() && (std::isupper(uint8_t(line[j])) || std::isdigit(uint8_t(line[j])))) j++;
					if (i != std::string::npos)
						line.replace(i, j - i, ev.who >= 0 && size_t(ev.who) < _game->leaders.size() ? _game->leaders[size_t(ev.who)].name : std::string());
				}
				_msgSound = ev.who == me ? "NUKES_DISCOVERED" : ron::sim::is_ally(*_game, me, ev.who) ? "ALLY_NUKES_DISCOVERED" : "ENEMY_NUKES_DISCOVERED";
				_msgX = _msgY = -1;
				if (_sviewOn) _sview.game_message(line, 0xFFFF0000, env);
				messageExtras(0xFFFF0000, env, cb);
				if (_headless) std::printf("frame %d: message: %s\n", _game->frame, line.c_str());
				if (notifyOn(0, 0x10)) _notice = "nuke_research_notice", showNotice(line, env);
			}
			continue;
		}
		if (ev.kind == 42) {  // SPLINE: the ping path, for the pinger and allies (PingSplineGenerator::add_arrow)
			const bool show = ev.who == me || (me >= 0 && ev.who >= 0 && ron::sim::is_ally(*_game, me, ev.who));
			if (!show || (ev.who >= 0 && ev.who < 8 && ev.who != me && _chatState[ev.who] == 2)) continue;
			std::vector<std::array<float, 2>> pts;
			for (size_t i = 0; i + 8 <= ev.text.size(); i += 8) {
				int32_t v[2];
				for (int k = 0; k < 2; k++) {
					uint32_t u = 0;
					for (int b = 0; b < 4; b++) u |= uint32_t(uint8_t(ev.text[i + size_t(k) * 4 + size_t(b)])) << (8 * b);
					v[k] = int32_t(u);
				}
				pts.push_back({float(v[0]), float(v[1])});
			}
			const uint32_t color = _sviewOn ? _sview.leader_neon(env, ev.who) : 0xFFFFFFFF;
			if (_sviewOn) _sview.add_ping_arc(pts, color, env), _sview.play_global("PING", cb);
			if (_headless) std::printf("frame %d: ping path by %d, %zu point(s)\n", _game->frame, ev.who, pts.size());
			continue;
		}
		if (ev.kind == 40 || ev.kind == 41) {  // PING / CHAT (Leader::action_ping, CommandPackage::process_chat)
			const bool mine = ev.who == me, ally = me >= 0 && ev.who >= 0 && ron::sim::is_ally(*_game, me, ev.who);
			if (!mine && ev.who >= 0 && ev.who < 8 && _chatState[ev.who] == 2) continue;  // ignored (chat state 2)
			const uint32_t color = _sviewOn ? _sview.leader_neon(env, ev.who) : 0xFFFFFFFF;
			if (ev.kind == 40) {
				if (!mine && !ally) continue;
				if (_sviewOn) _sview.add_event(float(ev.x), float(ev.y), color, env), _sview.play_global("PING", cb);
				if (_headless) std::printf("frame %d: ping by %d at %d,%d\n", _game->frame, ev.who, ev.x, ev.y);
				continue;
			}
			const bool show = mine || ev.value == 1 || (ev.value == 4 ? ((ev.o >> me) & 1) != 0 : ev.value == 3 ? !ally : ally);
			if (!show) continue;
			const std::string who = ev.who >= 0 && size_t(ev.who) < _game->leaders.size() ? _game->leaders[size_t(ev.who)].name : std::string();
			const std::string line = who + ": " + ev.text;
			if (_sviewOn) _sview.game_message(line, color, env), _sview.play_global(mine ? "MY_OWN_CHAT" : "INCOMING_CHAT", cb);
			if (ev.x != 0) playTaunt(ev.x);  // process_chat: Taunts::play(taunt_num) for the console recipient
			_chatLog.push_back({line, color});
			if (_chatLog.size() > 64) _chatLog.erase(_chatLog.begin());
			if (_headless) std::printf("frame %d: chat: %s\n", _game->frame, line.c_str());
			continue;
		}
		if (ev.kind == 48) {  // Leader::process_taunt -> chat_to_local: a computer ally answers the console's taunt
			if (ev.other != me) continue;
			const ron::StringTables& loc = locStrings();
			std::string text;
			int sound = 0;
			auto put = [&](const std::string& k, const std::string& v) {
				const size_t i = text.find(k);
				if (i != std::string::npos) text.replace(i, k.size(), v);
			};
			const std::string who = ev.who >= 0 && size_t(ev.who) < _game->leaders.size() ? _game->leaders[size_t(ev.who)].name : std::string();
			if (ev.style == 0) {
				text = loc.translated_at_offset(uint32_t(ev.value));
				if (ev.o >= 0) put("$RESOURCE0", ron::sim::to_utf8(_game->type(ev.o).display_name));
			} else if (ev.style == 1) {
				const TauntEntry* e = taunt(ev.x);
				text = loc.translated_at_offset(0xb284) + (e ? e->text : std::string());
				sound = ev.x;
			} else {
				// internal_random 0..11: ": Gotcha covered." .. ": Groovy." (taunts 0x50..0x59), 8 names the leader,
				// 11 says nothing.
				static const uint32_t kAck[11] = {0xc79c, 0xc7b0, 0xc7c4, 0xc7d8, 0xc7ec, 0xc800,
				                                  0xc814, 0xc828, 0xc83c, 0xc850, 0xc864};
				static const int kAckSound[11] = {0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0, 0x58, 0x59};
				const int k = std::rand() % 12;
				if (k == 11) continue;
				text = loc.translated_at_offset(kAck[k]);
				put("$LEADERNAME0", who);
				sound = kAckSound[k];
			}
			if (text.empty()) continue;
			const std::string line = who + (text[0] == ':' ? "" : ": ") + text;
			const uint32_t color = _sviewOn ? _sview.leader_neon(env, ev.who) : 0xFFFFFFFF;
			if (_sviewOn) _sview.game_message(line, color, env), _sview.play_global("INCOMING_CHAT", cb);
			if (sound != 0) playTaunt(sound);
			_chatLog.push_back({line, color});
			if (_chatLog.size() > 64) _chatLog.erase(_chatLog.begin());
			if (_headless) std::printf("frame %d: chat: %s\n", _game->frame, line.c_str());
			continue;
		}
		if (ev.kind == 29 || ev.kind == 7) {
			gameMessage(ev, env, cb);
			continue;
		}
		if (ev.kind == 19) {  // order feedback: MessageWin::add_feedback replaces the feedback line (RED, S_INVALID_ORDER)
			ron::sim::GameEvent f = ev;
			f.kind = 29, f.o = int32_t(ron::sim::kMsgFeedback), f.style = 1, f.text = "INVALID_ORDER";
			f.other = f.o2 = f.city = -1;
			gameMessage(f, env, cb);
			continue;
		}
		if (ev.kind == 28) {  // city alarm / all clear (Group::action_alarm)
			if (ev.who != me) continue;
			const char* snd = ev.value ? "SOUND_ALARM" : "ALL_CLEAR";
			if (_sviewOn) _sview.play_global(snd, cb);
			if (_headless) std::printf("frame %d: sound %s\n", _game->frame, snd);
			continue;
		}
		if (ev.kind == 43 || ev.kind == 44) {
			// TurnControl::start_cannon_time @956500 (43) / check_cannon_time @9579e0 + end_cannon_time @956470 (44).
			const ron::StringTables& loc = locStrings();
			std::string line;
			if (ev.kind == 43) {
				const std::string who = ev.who >= 0 && size_t(ev.who) < _game->leaders.size() ? _game->leaders[size_t(ev.who)].name : std::string();
				line = ev.who == me ? loc.translated_at_offset(0x11a94) : loc.translated_at_offset(0x11aa8);
				if (ev.who != me) {
					const size_t i = line.find('$');
					size_t j = i == std::string::npos ? i : i + 1;
					while (j != std::string::npos && j < line.size() && (std::isupper(uint8_t(line[j])) || std::isdigit(uint8_t(line[j])))) j++;
					if (i != std::string::npos) line.replace(i, j - i, who);
				}
			} else {
				line = loc.translated_at_offset(0x11a58);
			}
			if (_sviewOn) _sview.game_message(line, 0xFFFF0000, env);
			if (_headless) std::printf("frame %d: message: %s\n", _game->frame, line.c_str());
			if (ev.kind == 43) {
				if (ev.who != me && notifyOn(2, 8)) _notice = "cannon_time_notice", showNotice(line, env);
				if (_sviewOn) _sview.play_global("CANNON_TIME_ACTIVATED", cb);
				_cannonSavedSpeed = _speed;
				if (_speed != 0) _speed = 0, speedChanged();
			} else {
				const int saved = _cannonSavedSpeed;
				_cannonSavedSpeed = 0;
				if (_speed != saved) _speed = saved, speedChanged();
				if (_sviewOn) _sview.play_global("CANNON_TIME_DEACTIVATED", cb);
				if (notifyOn(2, 0x10)) _notice = "cannon_time_notice", showNotice(line, env);
			}
			continue;
		}
		if (ev.kind == 46) {  // Unit::close in CtW: the campaign's hero is out of the battle (a popup for its owner)
			if (ev.who == me && ev.value >= 0 && ev.value < ron::sim::kNumTypes) {
				std::string text = locStrings().translated_at_offset(0x11e68);
				if (const size_t i = text.find("$GENERAL0"); i != std::string::npos)
					text.replace(i, 9, ron::sim::to_utf8(_game->type(ev.value).display_name));
				if (_sviewOn) _sview.play_global("YOUR_CAPITAL_ATTACKED", cb);
				ron::sim::ScriptEvent pe;  // Popup::init(0) with its OK button, run modally (BasePop::exec)
				pe.text = text, pe.a = 1;
				runPopupLive(pe);
			}
			continue;
		}
		if (ev.kind == 45) {  // Leader::gain_tech in CtW: the campaign's wonders act (do_notice for the console leader)
			if (ev.who == me) {
				const std::string line = locStrings().translated_at_offset(0xb338);
				_notice = "wonder_notice", showNotice(line, env);
			}
			continue;
		}
		if (ev.kind == 21) {  // a nuke went off (NukeOut)
			_nukeImpacts.push_back({ev.frame, float(ev.x), float(ev.y), float(ev.value)});
			continue;
		}
		if (ev.kind == 1 || ev.kind == 2 || ev.kind == 5 || ev.kind == 6 || ev.kind == 9 || (ev.kind >= 10 && ev.kind <= 20) ||
		    (ev.kind >= 22 && ev.kind <= 27)) {
			uint32_t color = 0;
			int ticks = 0;
			bool blink = false;
			_msgSound.clear(), _msgX = _msgY = -1, _notice.clear();
			const std::string text = eventMessage(ev, color, ticks, blink, env);
			if (!text.empty() && _sviewOn) _sview.game_message(text, color, env, ticks, blink);
			if (!text.empty() || (ev.kind == 20 && !_msgSound.empty())) messageExtras(color, env, cb);
			if (!text.empty() && _headless) std::printf("frame %d: message: %s\n", _game->frame, text.c_str());
			if (!text.empty()) showNotice(text, env);
			_notice.clear();
			if (!_pendingLine.empty()) {
				if (_sviewOn) _sview.game_message(_pendingLine, _pendingColor, env, ticks, false);
				if (_headless) std::printf("frame %d: message: %s\n", _game->frame, _pendingLine.c_str());
				_pendingLine.clear();
			}
		}
		const bool won = ev.kind == 3 && ev.who == me, lost = ev.kind == 2 && ev.who == me;
		if (!won && !lost) continue;
		const std::string msg = p ? (won ? p->victory_message : p->defeat_message) : std::string();
		std::printf("frame %d: %s%s%s\n", _game->frame, won ? "victory" : "defeat", msg.empty() ? "" : ": ", msg.c_str());
		// PlayerProfile::scenario_won: a won campaign scenario (TutorialWin's last_campaign / last_scenario) gets its
		// check mark in Learn to Play.
		if (won && !_headless) {
			const std::string file = prefs::get("LastScenarioFile");
			const std::string arg = ron::normalize_game_path(_scenarioArg);
			if (!file.empty() && arg.size() >= file.size() && arg.compare(arg.size() - file.size(), file.size(), file) == 0)
				prefs::set_int(TutorialWin::wonKey(prefs::get("LastCampaign"), prefs::get("LastScenario")), 1);
		}
		if (_sviewOn) _sview.game_over(won, msg, env, cb);
		if (_audio) {
			if (won) _audio->music_win();
			else _audio->music_lose();
		}
	}
}

void MapRenderer::logScript(const ron::sim::ScriptPresentation& p) {
	static const char* names[] = {"game message", "message", "instruction", "feedback", "chat", "notice", "bubble",
	                              "popup", "sound", "stop sound", "music mood", "ping", "clear pings", "camera",
	                              "clear messages", "goal dialog", "screenshot", "pause", "results"};
	for (const ron::sim::ScriptEvent& e : p.events) {
		if (e.seq <= _logSeq) continue;
		_logSeq = e.seq;
		std::printf("  f%-5d SCRIPT %s", e.frame, names[std::min<int>(e.kind, 18)]);
		if (!e.text.empty()) std::printf(" \"%s\"", e.text.c_str());
		if (!e.text2.empty()) std::printf(" [%s]", e.text2.c_str());
		if (e.kind == ron::sim::ScriptEvent::kPing || e.kind == ron::sim::ScriptEvent::kCamera) std::printf(" at (%d, %d)", e.x, e.y);
		std::printf("\n");
	}
	for (size_t k = _logObjectives; k < p.objectives.size(); k++)
		std::printf("  f%-5d SCRIPT objective added '%s': \"%s\"\n", p.objectives[k].frame, p.objectives[k].id.c_str(), p.objectives[k].text.c_str());
	_logObjectives = p.objectives.size();
	for (const ron::sim::ScriptObjective& o : p.objectives) {
		if (!o.completed) continue;
		bool known = false;
		for (const auto& d : _logDone) known = known || (d.first == o.id && d.second == o.frame);
		if (known) continue;
		_logDone.push_back({o.id, o.frame});
		std::printf("  f%-5d SCRIPT objective complete '%s'\n", o.completed, o.id.c_str());
	}
}

// A headless layout pass of the script layers (fonts need a UI frame): fills the objectives box for get_objectives_*.
void MapRenderer::layoutScriptView() {
	if (_uiW <= 0) return;
	_ui.begin(_uiW, _uiH, _uiScale > 0 ? _uiScale : 1);
	_sview.draw(_ui, pres(), scriptEnv());
}

// Camera moves from the scripts: pan_to (panning = 1), set_loc (jump), to_zoom_level (one level per check_zoom).
void MapRenderer::cameraRequest_x_y_zoom(int kind, int x, int y, int zoom) {
	using CR = ron::sim::CameraRequest;
	if ((kind == CR::kPan || kind == CR::kPanZoom) && x >= 0) {
		_pan.panning = 1, _pan.to_x = x, _pan.to_y = y, _pan.from_x = int(_lookAt.x), _pan.from_y = int(_lookAt.y);
	}
	if (kind == CR::kJump && x >= 0) {
		_pan.panning = 0;
		lookAtX_y(float(x), float(y));
	}
	if ((kind == CR::kZoom || kind == CR::kPanZoom) && zoom >= 0) _pan.zooming = true, _pan.to_zoom = std::clamp(zoom, 0, 6);
}

// Camera::check_zoom @00843c30, run every 33 ms of the graphic clock: zoom one level toward to_zoom_level; pan by
// max(0x300, distance / 2) per axis toward the target, snapping once within 0x300 on both axes (scroll_lock_flags & 8
// blocks the moves).
void MapRenderer::cameraStep(double dtMs) {
	_camAccumMs += dtMs;
	const ron::sim::ScriptPresentation* p = pres();
	const bool locked = p && (p->scroll_lock_flags & 8);
	while (_camAccumMs >= 33.0) {
		_camAccumMs -= 33.0;
		if (_pan.zooming) {
			if (_zoom < _pan.to_zoom) _zoom++;
			else if (_zoom > _pan.to_zoom) _zoom--;
			else _pan.zooming = false;
		}
		if (_pan.panning) {
			const int lx = int(_lookAt.x), ly = int(_lookAt.y);
			const int dx = _pan.to_x - lx, dy = _pan.to_y - ly;
			if (std::abs(dx) < 0x300 && std::abs(dy) < 0x300) {
				if (!locked) lookAtX_y(float(_pan.to_x), float(_pan.to_y));
				_pan.panning = 0;
				continue;
			}
			const int sx = std::max(0x300, std::abs(dx) / 2), sy = std::max(0x300, std::abs(dy) / 2);
			const int nx = std::abs(dx) < 0x300 ? lx : lx + (dx > 0 ? sx : -sx);
			const int ny = std::abs(dy) < 0x300 ? ly : ly + (dy > 0 ? sy : -sy);
			if (!locked) lookAtX_y(float(std::clamp(nx, 0, int(_mesh.width))), float(std::clamp(ny, 0, int(_mesh.height))));
		}
	}
}

// popup_dialog / popup_choice: in a window, a nested event loop draws the popup and waits for a button (the script is
// suspended inside Game::do_frame, as in BasePop::exec); headless runs answer button 0.
int MapRenderer::runPopup(const ron::sim::ScriptEvent& e) {
	if (_replaying || _playback) {  // resuming a save or playing a recording: the recorded answer, in order
		const int b = _replayPopupNext < _replayPopups.size() ? _replayPopups[_replayPopupNext++].button : 0;
		_popupLog.push_back({_game ? _game->frame : 0, b});
		return b;
	}
	const int b = runPopupLive(e);
	_popupLog.push_back({_game ? _game->frame : 0, b});
	return b;
}

int MapRenderer::runPopupLive(const ron::sim::ScriptEvent& e) {
	std::printf("script popup: \"%s\"\n", e.text.c_str());
	if (_headless && _sviewOn && getenv("RON_POPUP_KEEP")) _sview.open_popup(e);  // snapshot check of the popup's look
	if (!_sviewOn || _headless || !host || !g_pump_frame) return 0;
	_sview.open_popup(e);
	_inPopup = true;
	_popupResult = -1;
	while (_popupResult < 0) {
		if (!g_pump_frame()) break;  // the app's event loop: input to this view, one drawn frame
	}
	_inPopup = false;
	_sview.close_popup();
	return std::max(0, _popupResult);
}

// Mouse on the modal windows (popup buttons, the goal dialog's OK). Returns true when consumed.
bool MapRenderer::modalMouse_up(Pt p, bool up) {
	if (_sview.popup_open()) {
		const int b = _sview.popup_button_at(int(p.x), int(p.y));
		if (!up) _sview.popup().pressed = b;
		else if (b >= 0 && b == _sview.popup().pressed) _popupResult = b;
		if (up) _sview.popup().pressed = -1;
		return true;
	}
	if (_sview.goal_dialog_open()) {
		if (up && _sview.goal_dialog_close_at(int(p.x), int(p.y))) _sview.close_goal_dialog();
		return true;
	}
	return false;
}

// ScenarioData::draw_components @00997920: each add_flag is the ScenarioFlag piece (first_flag_piece + 2) at the tile
// centre on the terrain, scale (3, -3, 3), angle 45, leader 0's colour, its "Banner Wave" clock offset by the position
// ((frame + y * 17 + x * 13) % frames) * 67 ms. The banner is single-sided: with this matrix (the units' mirrored
// basis) it faces the camera only with the cull mode left unflipped (checked by snapshot), as the units and projectiles.
void MapRenderer::encodeFlags(rg::Encoder& enc) {
	const ron::sim::ScriptPresentation* p = pres();
	if (!p || p->flags.empty()) return;
	const int team = _game && !_game->leaders.empty() ? std::clamp(_game->leaders[0].color, 0, 8) : 0;
	const uint8_t* tc = kUnitTeamColors[team];
	const simd_float4 tint = simd_make_float4(tc[0], tc[1], tc[2], 255) / 255.0f;
	const float s = 3, a = 45 * float(M_PI) / 180.0f, c = std::cos(a), sn = std::sin(a);
	const char* piece = "ScenarioFlag";
	for (const auto& f : p->flags) {
		const float x = float(f[0] * 192 + 96), y = float(f[1] * 192 + 96);
		const float z = std::max(0.0f, _terrain.sample_height(x, y));
		const simd_float4x4 world = simd_matrix(simd_make_float4(c * s, sn * s, 0, 0), simd_make_float4(sn * s, -c * s, 0, 0),
		                                        simd_make_float4(0, 0, s, 0), simd_make_float4(x, y, z, 1));
		const double ms = double((_game ? _game->frame : 0) + int(y) * 17 + int(x) * 13) * 67.0;
		if (!_units.draw_ammo(enc, piece, ms, world, false, tint)) {
			static bool warned = false;
			if (!warned) std::fprintf(stderr, "flag: the ScenarioFlag piece has no model\n"), warned = true;
		}
	}
}

// MessageWin::add_event's ANNOUNCE_CIRCLE: a TRANSPARENT_WHITE ring on the terrain shrinking over 8 ticks.
void MapRenderer::encodeAnnounce(rg::Encoder& enc) {
	if (!_sviewOn || _sview.announces().empty()) return;
	static const ron::RenderState& circle_rs = *ron::find_render_state("Circle Blend");
	std::vector<ron::ColorVertex> verts;
	std::vector<uint32_t> idx;
	const int kSeg = 48, tick = int(_timeMs / 66.0);
	for (const scriptview::View::Announce& an : _sview.announces()) {
		const float r1 = 192.0f * float(8 - std::clamp(tick - an.tick, 0, 7)), r0 = r1 - 40;
		const uint32_t base = uint32_t(verts.size());
		for (int k = 0; k <= kSeg; k++) {
			const float a = float(k) / kSeg * 2 * float(M_PI), c = std::cos(a), s = std::sin(a);
			for (float r : {std::max(0.0f, r0), r1}) {
				const float x = an.x + c * r, y = an.y + s * r;
				verts.push_back({x, y, std::max(0.0f, _terrain.sample_height(x, y)) + 4, 0, 0, 1, 0, 0, 255, 255, 255, 64});
			}
		}
		for (uint32_t k = 0; k < uint32_t(kSeg); k++) {
			const uint32_t a = base + k * 2;
			idx.insert(idx.end(), {a, a + 1, a + 2, a + 2, a + 1, a + 3});
		}
	}
	rg::DrawUniforms du = rg::draw_uniforms(circle_rs, matrix_identity_float4x4);
	enc.bind(circle_rs, rg::VertexKind::Colored);
	enc.no_cull();
	rg::BufRef vb = rg::make_buffer(verts.data(), verts.size() * sizeof(ron::ColorVertex));
	rg::BufRef ib = rg::make_buffer(idx.data(), idx.size() * 4);
	enc.vertex_buffer(vb, 0);
	enc.draw_uniforms(du);
	(void)0;
	enc.texture(0, _white);
	enc.draw_indexed(rg::kTriangles, int(idx.size()), ib, 0, rg::kIndexU32);
}

// ---------------------------------------------------------------- cursors (docs/ui-spec.md 7)

// The context cursor (Console::execute_at_cursor preview): Move To while targeting, Attack over an enemy with own units
// selected, else Main.
void* MapRenderer::cursorAt(Pt p) {
	int cid = ron::kCursorMain;
	if (!(hudVisible() && _hud.captures(int(p.x), int(p.y))) && _game) {
		if (_targeting == hud::kOptMoveTo) {
			cid = ron::kCursorMoveTo;
		} else if (_targeting == hud::kOptPatrol) {
			cid = ron::kCursorPatrol;
		} else if (_targeting == hud::kOptGuard) {
			cid = ron::kCursorGuard;
		} else if (_targeting == hud::kOptDisembark) {
			cid = ron::kCursorDisembark;
		} else if (_targeting == hud::kOptAttackGround) {
			cid = ron::kCursorAttackGround;
		} else if (_targeting == hud::kOptAttackTo) {
			cid = ron::kCursorAttackTo;
		} else if (_targeting == hud::kOptRepair) {
			cid = ron::kCursorRepair;
		} else if (_targeting == cmdcard::kOptSpell) {
			// Options::do_spell cursor per spell: bribe 0x1f, pilfer 0x20, counterintel 0x21, double agent 0x3b,
			// sabotage 0xc, sniper (and the default) 4.
			namespace sp = ron::sim::spell;
			cid = _targetSpell == sp::kBribe ? 0x1f : _targetSpell == sp::kPilfer ? 0x20
			    : _targetSpell == sp::kCounterintel ? 0x21 : _targetSpell == sp::kInformer ? 0x3b
			    : _targetSpell == sp::kSabotage ? 0xc : 4;
		} else if (!_selected.empty() && _placeType < 0) {
			int32_t who = -1, o = -1, type = -1;
			const int me = localPlayer();
			if (pickAt_who_o_type(p, who, o, type) && who != me && ron::sim::is_enemy(*_game, me, who)) cid = ron::kCursorAttack;
		}
	}
	return host ? host->game_cursor(cid) : nullptr;
}

