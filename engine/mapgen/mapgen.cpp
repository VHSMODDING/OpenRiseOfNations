#include "mapgen/mapgen.hpp"

#include "assets/tileset.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>

#include "assets/chunk.hpp"
#include "assets/tga.hpp"
#include "assets/xml.hpp"
#include "sim/mountains.hpp"

namespace ron::mapgen {

namespace {

// ---------------------------------------------------------------- platform-independent maths
// LAN peers generate the same map independently, so the generator avoids libm functions whose last bit differs
// between C libraries (sin, cos, atan2, hypot): only + - * / and sqrt (correctly rounded everywhere).

constexpr double kPi = 3.14159265358979323846;

double dsin(double x) {
	x = x - 2 * kPi * std::floor((x + kPi) / (2 * kPi));  // [-pi, pi)
	if (x > kPi / 2) x = kPi - x;
	else if (x < -kPi / 2) x = -kPi - x;
	const double x2 = x * x;
	return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
}
double dcos(double x) { return dsin(x + kPi / 2); }
double dhypot(double x, double y) { return std::sqrt(x * x + y * y); }
double datan2(double y, double x) {
	if (x == 0 && y == 0) return 0;
	const double ax = std::fabs(x), ay = std::fabs(y);
	const double a = std::min(ax, ay) / std::max(ax, ay), s = a * a;
	double r = ((-0.0464964749 * s + 0.15931422) * s - 0.327622764) * s * a + a;  // |error| < 1e-5 rad
	if (ay > ax) r = kPi / 2 - r;
	if (x < 0) r = kPi - r;
	return y < 0 ? -r : r;
}

// ---------------------------------------------------------------- deterministic randomness

struct Rng {
	uint32_t s;
	explicit Rng(uint32_t seed) : s(seed * 2654435761u + 0x9E3779B9u) {}
	uint32_t next() {
		s ^= s << 13, s ^= s >> 17, s ^= s << 5;
		return s;
	}
	int range(int lo, int hi) { return hi <= lo ? lo : lo + int(next() % uint32_t(hi - lo + 1)); }  // inclusive
	double unit() { return double(next() >> 8) / double(1u << 24); }
	bool chance(int pct) { return range(0, 99) < pct; }
};

// Value noise on a lattice of `cell` wcoords, bilinear, in [0, 1). Integer hashing only (identical everywhere).
struct Noise {
	uint32_t seed;
	double cell;
	static uint32_t hash(uint32_t x, uint32_t y, uint32_t s) {
		uint32_t h = x * 374761393u + y * 668265263u + s * 2246822519u;
		h = (h ^ (h >> 13)) * 1274126177u;
		return h ^ (h >> 16);
	}
	double at(double x, double y) const {
		const double fx = x / cell, fy = y / cell;
		const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
		const double tx = fx - ix, ty = fy - iy;
		auto v = [&](int a, int b) { return double(hash(uint32_t(a), uint32_t(b), seed) & 0xffff) / 65536.0; };
		const double sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
		const double a = v(ix, iy) + (v(ix + 1, iy) - v(ix, iy)) * sx;
		const double b = v(ix, iy + 1) + (v(ix + 1, iy + 1) - v(ix, iy + 1)) * sx;
		return a + (b - a) * sy;
	}
	double fbm(double x, double y) const {
		Noise n2{seed + 1, cell / 2}, n3{seed + 2, cell / 4};
		return (at(x, y) * 4 + n2.at(x, y) * 2 + n3.at(x, y)) / 7.0;
	}
};

// ---------------------------------------------------------------- style XML

std::string lower(std::string s) { return to_lower(std::move(s)); }

const XmlElement* find_child(const XmlElement& e, const std::string& name) {
	for (const XmlElement& c : e.children)
		if (lower(c.name) == lower(name)) return &c;
	return nullptr;
}

// "8 SCALE" -> 8 x size / 70; "6 mindist" -> 6.
double scaled(const std::string& v, int size) {
	const double n = std::atof(v.c_str());
	return v.find("SCALE") != std::string::npos ? n * double(size) / 70.0 : n;
}

struct Group {
	std::string type;  // trees, mountains, rocks, oil, cliffs
	int chance = 100, min_clumps = 1, max_clumps = 1, min_size = 1, max_size = 1;
	bool per_player = true;
	double city_keep_away = 0, city_stay_near = 0, mount_space = 0, coast_space = 0;
};

struct Bonus {
	std::string type;  // Fish, Early, Late, Goody, or a resource name
	int chance = 100, num = 1, group = 0;
	bool per_player = true;
	double keep_away = 0, stay_near = 0, spacing = 4;
};

struct StyleData {
	bool sea = false;
	double avoid_center = 0, avoid_continent = 0, avoid_edge[4] = {0, 0, 0, 0};
	std::vector<std::pair<std::string, int>> tilesets;
	std::vector<Group> groups;
	std::vector<Bonus> bonuses;
	std::vector<std::string> rares;
};

StyleData read_style(const GameFiles& files, const std::string& name, int size) {
	StyleData d;
	auto load = [&](const std::string& n) -> XmlElement {
		const std::string path = files.resolve("mapstyles/" + n + ".xml");
		if (path.empty()) return XmlElement{};
		const Bytes b = read_file(path);
		return parse_xml(std::string(b.begin(), b.end()));
	};
	const XmlElement doc = load(name), def = load("default");
	// Rare resources of base land (default.xml RESOURCES/LAND_0/RARE_RESOURCES), used for Early / Late bonuses.
	for_each_element(def, "RARE", [&](const XmlElement& r) {
		const std::string n = r.get("name");
		if (!n.empty() && std::find(d.rares.begin(), d.rares.end(), n) == d.rares.end()) d.rares.push_back(n);
	});
	for (const XmlElement* src : {&doc, &def}) {
		bool found_map = false;
		for_each_element(*src, "MAP", [&](const XmlElement& m) {
			if (found_map) return;
			found_map = true;
			if (src == &def && !d.groups.empty()) return;
			for (const XmlElement& c : m.children) {
				const std::string n = lower(c.name);
				const std::string v = c.has("scalevalue") ? c.get("scalevalue") : c.get("value");
				if (n == "sea_map") d.sea = std::atoi(v.c_str()) != 0;
				else if (n == "avoid_center") d.avoid_center = scaled(v, size);
				else if (n == "avoid_continent") d.avoid_continent = scaled(v, size);
				else if (n.rfind("avoid_edge_", 0) == 0) d.avoid_edge[std::clamp(n.back() - '0', 0, 3)] = scaled(v, size);
				else if (n == "tileset") {
					for (const XmlElement& t : c.children)
						if (lower(t.name) == "tilechance") d.tilesets.push_back({t.get("type"), t.get_int("chance", 10)});
				}
			}
		});
		if (src == &doc && (d.sea || !d.tilesets.empty())) break;  // the style has its own MAP section
	}
	const XmlElement& gsrc = [&]() -> const XmlElement& {
		bool has = false;
		for_each_element(doc, "GROUPENTRY", [&](const XmlElement&) { has = true; });
		return has ? doc : def;
	}();
	for_each_element(gsrc, "GROUPENTRY", [&](const XmlElement& e) {
		Group g;
		g.type = lower(e.get("type"));
		g.chance = e.get_int("chance", 100);
		g.min_clumps = std::max(0, int(scaled(e.get("min_clumps", "1"), size)));
		g.max_clumps = std::max(g.min_clumps, int(scaled(e.get("max_clumps", "1"), size)));
		g.min_size = std::max(1, int(scaled(e.get("min_size", "1"), size)));
		g.max_size = std::max(g.min_size, int(scaled(e.get("max_size", "1"), size)));
		g.per_player = lower(e.get("pattern", "player")) == "player";
		g.city_keep_away = scaled(e.get("city_keep_away", "0"), size);
		g.city_stay_near = scaled(e.get("city_stay_near", "0"), size);
		g.mount_space = scaled(e.get("mount_space", "0"), size);
		g.coast_space = scaled(e.get("coast_space", "0"), size);
		d.groups.push_back(g);
	});
	auto bonuses = [&](const XmlElement& root) {
		for_each_element(root, "BONUS", [&](const XmlElement& e) {
			Bonus b;
			b.type = e.get("type");
			b.chance = e.get_int("chance", 100);
			b.num = std::max(1, int(std::lround(scaled(e.get("numrare", "1"), size))));
			b.group = e.get_int("group", 0);
			b.per_player = lower(e.get("pattern", "player")) == "player";
			b.keep_away = scaled(e.get("player_keep_away", "0"), size);
			b.stay_near = scaled(e.get("player_stay_near", "0"), size);
			b.spacing = std::max(1.0, scaled(e.get("spacing", "4"), size));
			d.bonuses.push_back(b);
		});
	};
	bonuses(doc);
	bool goodies = false;
	for (const Bonus& b : d.bonuses) goodies |= lower(b.type) == "goody";
	if (!goodies) {  // default.xml GOODIES when the style has none
		for_each_element(def, "GOODIES", [&](const XmlElement& g) { bonuses(g); });
	}
	return d;
}

// ---------------------------------------------------------------- mountain templates (effects_graphics.xml)

struct Template {
	int area = 1;  // 1 small, 2 medium, 3 large
	float height = 0;
	std::string tex;
};

std::vector<Template> read_templates(const GameFiles& files) {
	std::vector<Template> out;
	bool done = false;
	for_each_element(parse_xml(files.read_text("Data/effects_graphics.xml")), "MOUNTAINS", [&](const XmlElement& s) {
		if (done) return;
		done = true;
		for (const XmlElement& m : s.children) {
			if (lower(m.name) != "mountain") continue;
			Template t;
			const std::string a = lower(m.get("area"));
			t.area = a == "med" ? 2 : a == "lg" ? 3 : 1;
			t.height = m.get_float("height", 0);
			if (const XmlElement* c = m.child("TEMPLATE_TEX")) t.tex = normalize_game_path(c->get("file"));
			out.push_back(t);
		}
	});
	return out;
}

}  // namespace

// ---------------------------------------------------------------- public helpers

std::vector<Style> styles(const GameFiles& files) {
	static const std::pair<const char*, const char*> kNames[] = {
	    {"OLDWORLD", "Old World"}, {"SAHARA", "Great Sahara"}, {"AMAZON", "Amazon Rainforest"}, {"HIMALAYAS", "Himalayas"},
	    {"SOUTHWESTMESA", "Southwest Mesa"}, {"AFRICA", "African Watering Hole"}, {"MEDITERRANEAN", "Mediterranean"},
	    {"OUTBACK", "Australian Outback"}, {"GREATLAKES", "Great Lakes"}, {"WARRINGSTATES", "Warring States"},
	    {"NEWWORLD", "New World"}, {"COLONIALPOWERS", "Colonial Powers"}, {"EASTINDIES", "East Indies"},
	    {"EASTWEST", "East Meets West"}, {"SEAPOWER", "Atlantic Sea Power"}, {"NILEDELTA", "Nile Delta"},
	    {"BRITISHISLES", "British Isles"}};
	std::vector<Style> out = {{"Random", "random"}};
	for (const auto& [file, name] : kNames)
		if (!files.resolve(std::string("mapstyles/") + file + ".xml").empty()) out.push_back({name, file});
	return out;
}

std::vector<Size> sizes() {
	return {{"Tiny", 40}, {"Arena", 50}, {"Small (2/3-player)", 60}, {"Standard (4-player)", 70}, {"Large (5/6-player)", 80},
	        {"Huge (7/8-player)", 90}, {"Big Huge", 100}};
}

std::string encode(const Params& p) {
	std::string teams;
	for (int t : p.teams) teams += (teams.empty() ? "" : ",") + std::to_string(t);
	return "random:" + p.style + ":" + std::to_string(p.size) + ":" + std::to_string(p.seed) + ":" + std::to_string(p.players) + ":" +
	       std::to_string(p.start_town) + ":" + teams + (p.tileset.empty() ? std::string() : ":" + p.tileset);
}

bool decode(const std::string& path, Params& p) {
	if (path.rfind("random:", 0) != 0) return false;
	std::vector<std::string> f;
	size_t a = 7;
	while (true) {
		const size_t b = path.find(':', a);
		f.push_back(path.substr(a, b == std::string::npos ? std::string::npos : b - a));
		if (b == std::string::npos) break;
		a = b + 1;
	}
	if (f.size() < 5) return false;
	p.style = f[0];
	p.size = std::clamp(std::atoi(f[1].c_str()), 30, 160);
	p.seed = uint32_t(std::strtoul(f[2].c_str(), nullptr, 10));
	p.players = std::clamp(std::atoi(f[3].c_str()), 1, 8);
	p.start_town = f.size() > 4 ? std::clamp(std::atoi(f[4].c_str()), 0, 3) : 2;
	p.teams.clear();
	if (f.size() > 5) {
		for (size_t i = 0; i < f[5].size();) {
			const size_t j = f[5].find(',', i);
			p.teams.push_back(std::atoi(f[5].substr(i, j == std::string::npos ? std::string::npos : j - i).c_str()));
			if (j == std::string::npos) break;
			i = j + 1;
		}
	}
	p.tileset = f.size() > 6 ? f[6] : std::string();
	return true;
}

Scenario load_scenario(const GameFiles& files, const std::string& path) {
	Params p;
	if (decode(path, p)) return generate(files, p);
	const std::string abs = files.resolve(path);
	return parse_scenario(read_file(abs.empty() ? path : abs));
}

// ---------------------------------------------------------------- the generator

Scenario generate(const GameFiles& files, const Params& in) {
	Params p = in;
	Rng rng(p.seed);
	const std::vector<Style> all = styles(files);
	if (p.style.empty() || lower(p.style) == "random") p.style = all.size() > 1 ? all[size_t(rng.range(1, int(all.size()) - 1))].file : "default";
	const int N = std::clamp(p.size, 30, 160);
	const int P = std::clamp(p.players, 1, 8);
	const StyleData st = read_style(files, p.style, N);

	// The header, players' record layout and game settings of a stock skirmish map.
	const std::string base_path = files.resolve("scenario/Custom/skirmish/skirmish.scx");
	if (base_path.empty()) throw std::runtime_error("scenario/Custom/skirmish/skirmish.scx is missing");
	Scenario sc = parse_scenario(read_file(base_path));
	const ScenarioPlayer player_template = sc.players.empty() ? ScenarioPlayer{} : sc.players.front();
	sc.name = "Random Map";
	sc.players.clear();
	sc.units.clear();
	sc.buildings.clear();
	sc.goods.clear();
	sc.items.clear();
	sc.world_seed = p.seed;
	sc.scenario_flags &= ~1u;  // no LOAD_SCRIPT: a generated map has no scenario script of its own
	sc.has_settings = true;
	sc.start_tech = 0, sc.end_tech = 7, sc.victory = 0, sc.elimination = 1, sc.team_style = 0;
	sc.map_style = 0;
	sc.ai_sea_map = st.sea ? 1 : 0;
	sc.reveal_map = 1;
	sc.camera_x.fill(-1), sc.camera_y.fill(-1);

	// Tileset (the style's chances; tilesets.xml must know it).
	std::string tileset = "Dirty";
	{
		std::set<std::string> known;
		for_each_element(parse_xml(files.read_text("Data/tilesets.xml")), "TILESET", [&](const XmlElement& t) {
			if (t.has("name")) known.insert(lower(t.get("name")));
		});
		std::vector<std::pair<std::string, int>> ch;
		for (const auto& [t, c] : st.tilesets)
			if (known.count(lower(t))) ch.push_back({t, c});
		if (ch.empty())
			for (const char* t : {"Dirty", "Dirty_2", "autumn", "early_autumn", "m_steppe", "Snowy", "jungle", "SW_Desert"})
				if (known.count(lower(t))) ch.push_back({t, 10});
		int total = 0;
		for (const auto& c : ch) total += c.second;
		int roll = total > 0 ? rng.range(0, total - 1) : 0;
		for (const auto& c : ch) {
			if (roll < c.second) {
				tileset = c.first;
				break;
			}
			roll -= c.second;
		}
		if (!p.tileset.empty() && known.count(lower(p.tileset))) tileset = p.tileset;  // (the roll is still drawn)
	}

	// ---- player starts: a ring (teammates next to each other), randomly rotated.
	std::vector<int> order(static_cast<size_t>(P));
	for (int i = 0; i < P; i++) order[size_t(i)] = i;
	std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
		const int ta = size_t(a) < p.teams.size() && p.teams[size_t(a)] >= 0 ? p.teams[size_t(a)] : 100 + a;
		const int tb = size_t(b) < p.teams.size() && p.teams[size_t(b)] >= 0 ? p.teams[size_t(b)] : 100 + b;
		return ta < tb;
	});
	const double c0 = (N - 1) / 2.0;
	const double ring = N * (P == 1 ? 0.0 : st.sea ? 0.31 : 0.33);
	const double rot = rng.unit() * 6.283185307;
	std::vector<std::array<double, 2>> start(static_cast<size_t>(P));
	for (int k = 0; k < P; k++) {
		const double a = rot + 6.283185307 * k / P;
		const double jitter = (rng.unit() - 0.5) * N * 0.04;
		start[size_t(order[size_t(k)])] = {c0 + dcos(a) * (ring + jitter), c0 + dsin(a) * (ring + jitter)};
	}

	// ---- land / water: a continuous margin (wcoord units, > 0 land), sampled per wcoord and per tcoord.
	const Noise shape{p.seed ^ 0x51ed27u, N / 5.0}, coastn{p.seed ^ 0xc0a57u, 2.5}, angn{p.seed ^ 0xa461eu, 1.0};
	auto margin = [&](double x, double y) {
		const double n = shape.fbm(x, y);
		const double rough = (coastn.fbm(x, y) - 0.5) * 3.0 + (n - 0.5) * 4.0;
		double m = 1e9;
		const double edge[4] = {y, N - x, N - y, x};
		for (int e = 0; e < 4; e++)
			if (st.avoid_edge[e] > 0) m = std::min(m, edge[e] - st.avoid_edge[e] + rough);
		const double dc = dhypot(x - c0, y - c0);
		if (st.avoid_center > 0) m = std::min(m, dc - st.avoid_center + rough);
		if (st.sea && P > 1) {
			double best = 1e9, second = 1e9;
			int bi = -1, si = -1;
			for (int i = 0; i < P; i++) {
				const double d = dhypot(x - start[size_t(i)][0], y - start[size_t(i)][1]);
				if (d < best) second = best, si = bi, best = d, bi = i;
				else if (d < second) second = d, si = i;
			}
			// Each continent: a lobed blob around its start (radius modulated by direction and noise).
			const double ang = datan2(y - start[size_t(bi)][1], x - start[size_t(bi)][0]);
			const double lobes = (angn.at(dcos(ang) * 1.6 + bi * 7, dsin(ang) * 1.6) - 0.5) * N * 0.16;
			const double radius = N * (0.15 + 0.10 * n) * std::sqrt(4.0 / std::max(2, P)) + lobes;
			m = std::min(m, radius - best + rough);
			const bool allies = bi >= 0 && si >= 0 && size_t(bi) < p.teams.size() && size_t(si) < p.teams.size() &&
			                    p.teams[size_t(bi)] >= 0 && p.teams[size_t(bi)] == p.teams[size_t(si)];
			if (!allies && st.avoid_continent > 0) m = std::min(m, (second - best) - st.avoid_continent * 0.5 + rough * 0.7);
		} else if (!st.sea) {
			m = std::min(m, (0.80 - n) * 25.0 + (coastn.fbm(x, y) - 0.5) * 2.0);  // a few inland lakes
		}
		// Every start keeps dry land around it.
		for (int i = 0; i < P; i++) m = std::max(m, 6.5 - dhypot(x - start[size_t(i)][0], y - start[size_t(i)][1]));
		return m;
	};
	std::vector<uint8_t> water(size_t(N) * size_t(N), 0);
	auto at = [&](std::vector<uint8_t>& v, int x, int y) -> uint8_t& { return v[size_t(y) * size_t(N) + size_t(x)]; };
	for (int y = 0; y < N; y++)
		for (int x = 0; x < N; x++) at(water, x, y) = margin(x + 0.5, y + 0.5) < 0 ? 1 : 0;
	// Distance to water / land in wcoords (8-connected), for coasts and heights.
	std::vector<int> dist(size_t(N) * size_t(N), 999);
	{
		std::vector<std::pair<int, int>> q;
		for (int y = 0; y < N; y++)
			for (int x = 0; x < N; x++) {
				bool border = false;
				for (int dy = -1; dy <= 1 && !border; dy++)
					for (int dx = -1; dx <= 1; dx++) {
						const int nx = x + dx, ny = y + dy;
						if (nx >= 0 && ny >= 0 && nx < N && ny < N && at(water, nx, ny) != at(water, x, y)) border = true;
					}
				if (border) dist[size_t(y) * size_t(N) + size_t(x)] = 1, q.push_back({x, y});
			}
		for (size_t h = 0; h < q.size(); h++) {
			const auto [x, y] = q[h];
			const int d = dist[size_t(y) * size_t(N) + size_t(x)];
			for (int dy = -1; dy <= 1; dy++)
				for (int dx = -1; dx <= 1; dx++) {
					const int nx = x + dx, ny = y + dy;
					if (nx < 0 || ny < 0 || nx >= N || ny >= N) continue;
					int& nd = dist[size_t(ny) * size_t(N) + size_t(nx)];
					if (at(water, nx, ny) == at(water, x, y) && nd > d + 1) nd = d + 1, q.push_back({nx, ny});
				}
		}
	}
	auto D = [&](int x, int y) { return dist[size_t(std::clamp(y, 0, N - 1)) * size_t(N) + size_t(std::clamp(x, 0, N - 1))]; };
	auto W = [&](int x, int y) { return at(water, std::clamp(x, 0, N - 1), std::clamp(y, 0, N - 1)) != 0; };

	// ---- terrain arrays.
	Terrain& t = sc.terrain;
	t = Terrain{};
	t.tileset = tileset;
	// The shore's land sub must be the tileset's COAST_BASE, or the land / water transitions are not drawn.
	int coast_base = 0;
	try {
		coast_base = load_tileset(files, tileset).coast_base;
	} catch (...) {
	}
	t.xs = t.ys = N;
	t.wcoords.assign(size_t(N) * size_t(N), WCoordCell{});
	t.tcoord_mask.assign(size_t(N * 4) * size_t(N * 4), 0);
	t.heights.assign(size_t(t.vxs()) * size_t(t.vys()), 0.0f);
	const Noise fert{p.seed ^ 0xfe27u, N / 8.0}, hills{p.seed ^ 0x4111u, N / 6.0};
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			WCoordCell& c = t.wcoords[size_t(y) * size_t(N) + size_t(x)];
			if (W(x, y)) {
				// As the shipped maps: shelf near the shore (the first ring flagged half water + coast), deep beyond.
				c.land = D(x, y) <= 3 ? 1 : 2;
				if (D(x, y) == 1) c.flags |= wfile::kHalfWater | wfile::kCoast;
			} else {
				// Shores are ordinary land with the coast flag (the shipped maps never use land 3).
				c.land = 0;
				if (D(x, y) == 1) c.flags |= wfile::kCoast;
				const double f = fert.fbm(x, y);
				c.land_sub = D(x, y) <= 2 ? uint8_t(coast_base) : uint8_t(f < 0.42 ? 0 : f < 0.55 ? 1 : f < 0.68 ? 2 : 3);
			}
		}
	}
	// Heights per vertex from the continuous margin (sea floor -273, shores near 0, rolling land up to ~260).
	for (int vy = 0; vy < t.vys(); vy++) {
		for (int vx = 0; vx < t.vxs(); vx++) {
			const double wx = vx / 4.0, wy = vy / 4.0, s = margin(wx, wy);
			float h;
			if (s < 0) h = float(std::max(-273.0, s * 90.0 - 10.0));
			else h = float(std::min(25.0, s * 14.0) + std::max(0.0, hills.fbm(wx, wy) - 0.45) * 520.0 * std::min(1.0, s / 4.0));
			t.heights[size_t(vy) * size_t(t.vxs()) + size_t(vx)] = h;
		}
	}
	// Per-wcoord terrain flags (chunk 99, eTERRA_COORD_*): WATER 0x1, COASTAL 0x4, OCEAN 0x8. The water sheet covers
	// every wcoord flagged here (TerrainMesh contains_water), shelf included.
	t.coord_flags.assign(size_t(N) * size_t(N), 0);
	for (int y = 0; y < N; y++)
		for (int x = 0; x < N; x++) {
			uint16_t f = 0;
			if (W(x, y)) f = uint16_t(0x1 | (t.cell(x, y).land == 2 ? 0x8 : 0) | (D(x, y) == 1 ? 0x4 : 0));
			else if (D(x, y) == 1) f = 0x4;
			t.coord_flags[size_t(y) * size_t(N) + size_t(x)] = f;
		}
	// Fine water mask per tcoord (0x10), with the coastal band (0x20) on water within ~5 tcoords of land.
	for (int ty = 0; ty < N * 4; ty++) {
		for (int tx = 0; tx < N * 4; tx++) {
			const double s = margin((tx + 0.5) / 4.0, (ty + 0.5) / 4.0);
			if (s >= 0) continue;
			t.tcoord_mask[size_t(ty) * size_t(N * 4) + size_t(tx)] = uint16_t(tfile::kWater | (s > -1.3 ? tfile::kCoastal : 0));
		}
	}

	// ---- occupancy for placement (cities, mountains, forests, objects).
	std::vector<uint8_t> used(size_t(N) * size_t(N), 0);  // 1 city area, 2 mountain, 3 forest, 4 rock, 5 object
	auto U = [&](int x, int y) -> uint8_t& { return at(used, x, y); };
	auto land_ok = [&](int x, int y) { return x >= 1 && y >= 1 && x < N - 1 && y < N - 1 && !W(x, y) && t.cell(x, y).land == 0 && !(t.cell(x, y).flags & wfile::kCoast); };
	std::vector<std::array<int, 2>> cities;
	for (int i = 0; i < P; i++) cities.push_back({int(std::lround(start[size_t(i)][0])), int(std::lround(start[size_t(i)][1]))});
	for (const auto& c : cities)
		for (int y = c[1] - 3; y <= c[1] + 3; y++)
			for (int x = c[0] - 3; x <= c[0] + 3; x++)
				if (x >= 0 && y >= 0 && x < N && y < N) U(x, y) = 1;
	auto nearest_city = [&](int x, int y) {
		double best = 1e9;
		for (const auto& c : cities) best = std::min(best, dhypot(x - c[0], y - c[1]));
		return best;
	};
	// A spot in the ring [keep, near] around (cx, cy) (near 0: anywhere), on free base land, `space` from mountains.
	auto pick_spot = [&](int cx, int cy, double keep, double near, double coast_space, int tries, auto ok) -> std::array<int, 2> {
		for (int k = 0; k < tries; k++) {
			int x, y;
			if (near > 0) {
				const double a = rng.unit() * 6.283185307, r = keep + rng.unit() * std::max(0.5, near - keep);
				x = int(std::lround(cx + dcos(a) * r)), y = int(std::lround(cy + dsin(a) * r));
			} else {
				x = rng.range(1, N - 2), y = rng.range(1, N - 2);
			}
			if (!land_ok(x, y) || U(x, y)) continue;
			if (nearest_city(x, y) < keep) continue;
			if (coast_space > 0 && D(x, y) < coast_space) continue;
			if (!ok(x, y)) continue;
			return {x, y};
		}
		return {-1, -1};
	};

	// ---- mountains (range templates stamped, terrain raised under them as the editor does).
	const std::vector<Template> templates = read_templates(files);
	sim::MountainTemplates sim_templates(files);
	std::map<int, Image> template_images;
	auto stamp_mountain = [&](int area, int wx, int wy) -> bool {
		std::vector<int> candidates;
		for (size_t i = 0; i < templates.size(); i++)
			if (templates[i].area == area && !templates[i].tex.empty() && !files.resolve(templates[i].tex).empty()) candidates.push_back(int(i));
		if (candidates.empty()) return false;
		const int ti = candidates[size_t(rng.range(0, int(candidates.size()) - 1))];
		const sim::MountainRange* r = sim_templates.get(ti);
		if (!r || r->wcoords.empty()) return false;
		for (const sim::Offset& o : r->wcoords) {
			const int x = wx + o[0], y = wy + o[1];
			if (!land_ok(x, y) || U(x, y)) return false;
		}
		if (!template_images.count(ti)) template_images[ti] = parse_tga(read_file(files.resolve(templates[size_t(ti)].tex)));
		const Image& img = template_images[ti];
		const int Wd = img.width, Ht = img.height, ox = (Wd >> 1) % 16, oy = (Ht >> 1) % 16;
		const float hz = templates[size_t(ti)].height * 3.0f;
		for (int y = oy; y < Ht; y += 4) {
			for (int x = ox; x < Wd; x += 4) {
				const uint8_t a = img.rgba[(size_t(y) * size_t(Wd) + size_t(x)) * 4 + 3];
				if (!a) continue;
				const int vx = wx * 4 + int(std::lround((x - (Wd >> 1)) * 0.25)), vy = wy * 4 + int(std::lround((y - (Ht >> 1)) * 0.25));
				if (vx < 0 || vy < 0 || vx >= t.vxs() || vy >= t.vys()) continue;
				const float z = float(img.rgba[(size_t(y) * size_t(Wd) + size_t(x)) * 4 + 2]) * hz / 255.0f;
				float& h = t.heights[size_t(vy) * size_t(t.vxs()) + size_t(vx)];
				h = std::max(h, z);
			}
		}
		for (const sim::Offset& o : r->wcoords) U(wx + o[0], wy + o[1]) = 2;
		MountainStamp s;
		s.wx = uint8_t(wx), s.wy = uint8_t(wy), s.range_index = ti, s.num_coords = uint8_t(r->face_wcoords);
		t.mountains.push_back(s);
		return true;
	};
	auto clump = [&](const Group& g, int wx, int wy) {
		const int size = rng.range(g.min_size, g.max_size);
		if (g.type == "mountains") {
			stamp_mountain(std::clamp(size, 1, 3), wx, wy);
			return;
		}
		// Forests (trees) and rocks: a blob of `size` wcoords grown from (wx, wy).
		std::vector<std::array<int, 2>> blob = {{wx, wy}};
		for (int k = 0; k < size * 3 && int(blob.size()) < size; k++) {
			const auto b = blob[size_t(rng.range(0, int(blob.size()) - 1))];
			static const int d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
			const int x = b[0] + d[k & 3][0] * (rng.range(0, 1) ? 1 : 0), y = b[1] + d[(k + 1) & 3][1];
			if (land_ok(x, y) && !U(x, y) && std::find(blob.begin(), blob.end(), std::array<int, 2>{x, y}) == blob.end()) blob.push_back({x, y});
		}
		for (const auto& b : blob) {
			if (!land_ok(b[0], b[1]) || U(b[0], b[1])) continue;
			WCoordCell& c = t.wcoords[size_t(b[1]) * size_t(N) + size_t(b[0])];
			if (g.type == "trees" || g.type == "jungle") c.flags |= wfile::kForest, U(b[0], b[1]) = 3;
			else if (g.type == "rocks") c.flags |= wfile::kRocks, U(b[0], b[1]) = 4;
		}
	};
	auto mountain_clear = [&](double space) {
		return [&, space](int x, int y) {
			if (space <= 0) return true;
			const int s = int(std::ceil(space));
			for (int dy = -s; dy <= s; dy++)
				for (int dx = -s; dx <= s; dx++) {
					const int nx = x + dx, ny = y + dy;
					if (nx >= 0 && ny >= 0 && nx < N && ny < N && U(nx, ny) == 2 && dhypot(dx, dy) <= space) return false;
				}
			return true;
		};
	};
	// Mountains first (they need room), then forests and rocks.
	for (int pass = 0; pass < 2; pass++) {
		for (const Group& g : st.groups) {
			if ((g.type == "mountains") != (pass == 0)) continue;
			if (g.type != "mountains" && g.type != "trees" && g.type != "rocks" && g.type != "jungle") continue;
			if (!rng.chance(g.chance)) continue;
			const int owners = g.per_player ? P : 1;
			for (int o = 0; o < owners; o++) {
				const int clumps = rng.range(g.min_clumps, g.max_clumps) * (g.per_player ? 1 : std::max(1, P / 2));
				for (int k = 0; k < clumps; k++) {
					const auto s = g.per_player ? pick_spot(cities[size_t(o)][0], cities[size_t(o)][1], g.city_keep_away,
					                                        std::max(g.city_stay_near, g.city_keep_away + 2), g.coast_space, 60,
					                                        mountain_clear(g.type == "mountains" ? g.mount_space : 0))
					                            : pick_spot(0, 0, std::max(4.0, g.city_keep_away), 0, g.coast_space, 60,
					                                        mountain_clear(g.type == "mountains" ? g.mount_space : 0));
					if (s[0] >= 0) clump(g, s[0], s[1]);
				}
			}
		}
	}
	// Every player gets at least one mountain (metal) and one forest nearby, whatever the style says.
	for (int i = 0; i < P; i++) {
		bool m = false, f = false;
		for (int y = cities[size_t(i)][1] - 10; y <= cities[size_t(i)][1] + 10; y++)
			for (int x = cities[size_t(i)][0] - 10; x <= cities[size_t(i)][0] + 10; x++)
				if (x >= 0 && y >= 0 && x < N && y < N) m |= U(x, y) == 2, f |= U(x, y) == 3;
		for (int tries = 0; !m && tries < 40; tries++) {
			const auto s = pick_spot(cities[size_t(i)][0], cities[size_t(i)][1], 4, 9, 2, 20, mountain_clear(0));
			if (s[0] >= 0) m = stamp_mountain(tries < 20 ? 2 : 1, s[0], s[1]);
		}
		if (!f) {
			Group g;
			g.type = "trees", g.min_size = 5, g.max_size = 8;
			const auto s = pick_spot(cities[size_t(i)][0], cities[size_t(i)][1], 3, 6, 1, 60, mountain_clear(0));
			if (s[0] >= 0) clump(g, s[0], s[1]);
		}
	}
	// Re-mark coast sand that mountains or forests did not take (doobers / trees are the renderer's).

	// ---- players.
	static const char* const kCityNames[8] = {"Capital", "Capitol", "Metropolis", "Citadel", "Haven", "Bastion", "Summit", "Harbor"};
	int seq = 0;
	for (int i = 0; i < P; i++) {
		ScenarioPlayer pl = player_template;
		pl.who = i;
		pl.tribe = i % 24;
		pl.color = i % 9;
		pl.is_human = i == 0 ? 4 : 0;
		pl.name = "Player " + std::to_string(i + 1);
		pl.techs.clear();
		pl.types.clear();
		pl.diplomacy.clear();
		pl.has_diplomacy = false;
		pl.difficulty = -1;
		pl.stockpile = {{0, 300}, {1, 300}, {2, 100}, {3, 0}, {4, 100}, {5, 0}};
		std::vector<uint16_t> ord;
		for (uint16_t id : pl.child_order)
			if (id != 41) ord.push_back(id);
		if (std::find(ord.begin(), ord.end(), uint16_t(44)) == ord.end()) ord.push_back(44);
		pl.child_order = ord;
		sc.players.push_back(pl);
		const int cx = cities[size_t(i)][0] * 768 + 384, cy = cities[size_t(i)][1] * 768 + 384;
		sc.camera_x[size_t(i)] = cx, sc.camera_y[size_t(i)] = cy;
		sc.start_locs.push_back({cities[size_t(i)][0], cities[size_t(i)][1]});  // World::add_starting_location
		if (p.start_town >= 1) {
			ScenarioBuilding b;
			b.who = i, b.o = 2000, b.type = p.start_town == 3 ? "Large City" : "Small City", b.cx = cx, b.cy = cy;
			b.city = true, b.city_name = kCityNames[i], b.city_flags = 1, b.founder = i, b.seq = seq++;
			b.gather_x = cx, b.gather_y = cy;
			sc.buildings.push_back(b);
		}
		// Starting units around the city (nomads: a camp of citizens).
		const int citizens = p.start_town == 0 ? 7 : p.start_town == 1 ? 3 : p.start_town == 2 ? 5 : 7;
		for (int k = 0; k <= citizens; k++) {
			ScenarioUnit u;
			u.who = i, u.o = k;
			u.type = k == citizens ? "Scout" : "Citizen";
			const double a = 6.283185307 * k / (citizens + 1);
			u.cx = cx + int(dcos(a) * 1500), u.cy = cy + int(dsin(a) * 1500);
			u.angle = uint32_t(rng.next());
			u.form = 9, u.seq = seq++;
			sc.units.push_back(u);
		}
	}

	// ---- resources: fish, rare resources, goody boxes.
	auto free_water = [&](int x, int y) { return W(x, y) && t.cell(x, y).land == 1 && !U(x, y); };
	auto rare_name = [&](const std::string& kind) -> std::string {
		static const std::set<std::string> late = {"Aluminum", "Uranium", "Titanium", "Coal", "Rubber", "Sulphur", "Oil"};
		std::vector<std::string> pool;
		for (const std::string& r : st.rares)
			if ((lower(kind) == "late") == (late.count(r) != 0)) pool.push_back(r);
		if (pool.empty()) pool = st.rares;
		return pool.empty() ? std::string("Horses") : pool[size_t(rng.range(0, int(pool.size()) - 1))];
	};
	for (const Bonus& b : st.bonuses) {
		if (!rng.chance(b.chance)) continue;
		const bool fish = lower(b.type) == "fish", goody = lower(b.type) == "goody";
		const int owners = b.per_player ? P : 1;
		for (int o = 0; o < owners; o++) {
			const int n = b.per_player ? b.num : std::max(1, b.num);
			for (int k = 0; k < n; k++) {
				for (int tries = 0; tries < 80; tries++) {
					int x, y;
					if (b.per_player && b.stay_near > 0) {
						const double a = rng.unit() * 6.283185307, r = b.keep_away + rng.unit() * std::max(1.0, b.stay_near - b.keep_away);
						x = int(std::lround(cities[size_t(o)][0] + dcos(a) * r)), y = int(std::lround(cities[size_t(o)][1] + dsin(a) * r));
					} else {
						x = rng.range(1, N - 2), y = rng.range(1, N - 2);
					}
					if (x < 1 || y < 1 || x >= N - 1 || y >= N - 1) continue;
					if (nearest_city(x, y) < std::max(3.0, b.keep_away)) continue;
					if (fish ? !free_water(x, y) : (!land_ok(x, y) || U(x, y))) continue;
					U(x, y) = 5;
					const int gx = x * 768 + 384, gy = y * 768 + 384;
					if (goody) sc.items.push_back({"Goody Box", gx, gy});
					else sc.goods.push_back({fish ? "Fish" : (lower(b.type) == "early" || lower(b.type) == "late") ? rare_name(b.type) : b.type, gx, gy});
					break;
				}
			}
		}
	}
	// Oil under some open land (the industrial age's oil wells), whales in deep water.
	for (int k = 0; k < N / 3; k++) {
		const int x = rng.range(2, N - 3), y = rng.range(2, N - 3);
		if (land_ok(x, y) && !U(x, y) && nearest_city(x, y) > 8) sc.goods.push_back({"Oil", x * 768 + 384, y * 768 + 384}), U(x, y) = 5;
	}
	if (st.sea) {
		for (int k = 0; k < P; k++) {
			const int x = rng.range(2, N - 3), y = rng.range(2, N - 3);
			if (W(x, y) && t.cell(x, y).land == 2 && !U(x, y)) sc.goods.push_back({"Whales", x * 768 + 384, y * 768 + 384}), U(x, y) = 5;
		}
	}
	return sc;
}

}  // namespace ron::mapgen
