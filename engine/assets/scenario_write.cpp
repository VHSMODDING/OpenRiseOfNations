// Scenario files out (see scenario_write.hpp).
#include "assets/scenario_write.hpp"

#include <zlib.h>

#include <cstring>
#include <map>

namespace ron {
namespace {

struct Node {
	uint16_t id = 0;
	Bytes payload;            // a leaf
	std::vector<Node> kids;   // a container (when `container`)
	bool container = false;
};

Node leaf(uint16_t id, Bytes p) {
	Node n;
	n.id = id, n.payload = std::move(p);
	return n;
}
Node box(uint16_t id, std::vector<Node> kids) {
	Node n;
	n.id = id, n.kids = std::move(kids), n.container = true;
	return n;
}
Node raw(const Bytes& b, const Chunk& c) {
	// A copied chunk keeps its bytes and aux (wrapped as a leaf with the original header).
	Node n;
	n.id = c.id;
	n.payload.assign(b.begin() + long(c.start), b.begin() + long(c.end));
	n.container = false;
	return n;
}

void put(Bytes& out, const Node& n, uint16_t rawAux = 0) {
	const size_t at = out.size();
	out.resize(at + 8);
	uint16_t aux = rawAux;
	if (n.container) {
		for (const Node& k : n.kids) put(out, k);
		aux = uint16_t(n.kids.size());
	} else out.insert(out.end(), n.payload.begin(), n.payload.end());
	const uint32_t size = uint32_t(out.size() - at);
	std::memcpy(out.data() + at, &size, 4);
	std::memcpy(out.data() + at + 4, &n.id, 2);
	std::memcpy(out.data() + at + 6, &aux, 2);
}

struct W {
	Bytes b;
	explicit W(size_t n) : b(n, 0) {}
	void i32(size_t at, int32_t v) { std::memcpy(b.data() + at, &v, 4); }
	void u32(size_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
	void i16(size_t at, int16_t v) { std::memcpy(b.data() + at, &v, 2); }
	void u8(size_t at, uint8_t v) { b[at] = v; }
	// wchar[n] from UTF-8 (BMP), zero-filled.
	void wstr(size_t at, const std::string& s, size_t n) {
		size_t k = 0;
		for (size_t i = 0; i < s.size() && k + 1 < n;) {
			uint32_t cp = static_cast<unsigned char>(s[i]);
			int len = 1;
			if (cp >= 0xF0) cp &= 7, len = 4;
			else if (cp >= 0xE0) cp &= 15, len = 3;
			else if (cp >= 0xC0) cp &= 31, len = 2;
			for (int j = 1; j < len && i + size_t(j) < s.size(); j++) cp = cp << 6 | (static_cast<unsigned char>(s[i + size_t(j)]) & 63);
			i += size_t(len);
			const uint16_t u = cp > 0xFFFF ? uint16_t('?') : uint16_t(cp);
			std::memcpy(b.data() + at + 2 * k++, &u, 2);
		}
	}
};

Bytes i32s(std::initializer_list<int32_t> v) {
	Bytes b(v.size() * 4);
	size_t i = 0;
	for (int32_t x : v) std::memcpy(b.data() + 4 * i++, &x, 4);
	return b;
}

// A counted list: {hdr {i32 count}} {data count x record}.
Node counted(uint16_t id, uint16_t hdr, uint16_t data, int32_t count, Bytes records) {
	return box(id, {leaf(hdr, i32s({count})), leaf(data, std::move(records))});
}

Node names(uint16_t id, uint16_t hdr, uint16_t data, const std::vector<std::string>& list) {
	Bytes recs(list.size() * 512, 0);
	for (size_t i = 0; i < list.size(); i++) {
		W w(512);
		w.wstr(0, list[i], 256);
		std::memcpy(recs.data() + i * 512, w.b.data(), 512);
	}
	return counted(id, hdr, data, int32_t(list.size()), std::move(recs));
}

// Chunk 85: {33 {i32 count, i32 first_in_progress}} {35 count x wchar[256]}.
Node queue(const ScenarioBuilding& g) {
	Bytes recs(g.queue.size() * 512, 0);
	for (size_t i = 0; i < g.queue.size(); i++) {
		W w(512);
		w.wstr(0, g.queue[i], 256);
		std::memcpy(recs.data() + i * 512, w.b.data(), 512);
	}
	return box(85, {leaf(33, i32s({int32_t(g.queue.size()), g.first_in_progress})), leaf(35, std::move(recs))});
}

Node placed(uint16_t id, uint16_t hdr, uint16_t data, const std::vector<ScenarioGood>& list) {
	Bytes recs;
	for (const ScenarioGood& g : list) {
		W w(0x208);
		w.wstr(0, g.type, 256);
		w.i32(0x200, g.cx);
		w.i32(0x204, g.cy);
		recs.insert(recs.end(), w.b.begin(), w.b.end());
	}
	return counted(id, hdr, data, int32_t(list.size()), std::move(recs));
}

std::vector<Chunk> kids(const Bytes& b, const Chunk& c) { return read_chunks(b, c.start, c.end); }

}  // namespace

Bytes gzip_bytes(const Bytes& plain) {
	z_stream z{};
	if (deflateInit2(&z, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) throw FormatError("deflateInit failed");
	Bytes out(deflateBound(&z, uLong(plain.size())) + 64);
	z.next_in = const_cast<Bytef*>(plain.data());
	z.avail_in = uInt(plain.size());
	z.next_out = out.data();
	z.avail_out = uInt(out.size());
	const int rc = deflate(&z, Z_FINISH);
	deflateEnd(&z);
	if (rc != Z_STREAM_END) throw FormatError("deflate failed");
	out.resize(z.total_out);
	return out;
}

Bytes write_scenario(const Bytes& original, const ScenarioSave& s) {
	const Bytes b = original.size() > 2 && original[0] == 0x1f && original[1] == 0x8b ? gunzip(original) : original;
	const std::vector<Chunk> roots = read_chunks(b);
	if (roots.size() != 1 || roots[0].id != 0) throw FormatError("not a scenario file");
	const std::vector<Chunk> top = kids(b, roots[0]);

	// City name indices of the old leader records (not edited).
	std::map<int32_t, int32_t> cityNameIndex;
	for (const Chunk& t : top) {
		if (t.id != 11) continue;
		for (const Chunk& pc : kids(b, t)) {
			if (pc.id != 36) continue;
			for (const Chunk& r : kids(b, pc))
				if ((r.id == 107 || r.id == 87) && r.end - r.start >= 0x14) cityNameIndex[int32_t(read_u32(b, r.start))] = int32_t(read_u32(b, r.start + 0x10));
		}
	}

	Node root = box(0, {});
	std::vector<uint16_t> rawAux;  // per top child: the aux of a copied chunk
	for (const Chunk& t : top) {
		switch (t.id) {
			case 11: {  // leaders: 36 {107 LeaderPropertiesChunk3} {38 techs} {76 types} {44 stockpile} {41 diplomacy}
				std::vector<Node> ps;
				for (const ScenarioPlayer& p : s.players) {
					W w(0xEC);
					w.i32(0, p.who);
					w.i32(4, p.tribe);
					w.u32(8, p.leader_flags);
					w.i32(0xC, p.gov);
					auto it = cityNameIndex.find(p.who);
					w.i32(0x10, it != cityNameIndex.end() ? it->second : 0);
					w.wstr(0x14, p.name, 100);
					w.i32(0xDC, p.is_human);
					w.i32(0xE0, p.handicap);
					w.u8(0xE4, uint8_t(p.color));
					w.i32(0xE8, p.difficulty);
					std::vector<Node> k{leaf(107, w.b)};
					k.push_back(names(38, 39, 86, p.techs));
					k.push_back(names(76, 77, 78, p.types));
					Bytes stock;
					for (const auto& st : p.stockpile) {
						const Bytes r = i32s({st.good, st.amount});
						stock.insert(stock.end(), r.begin(), r.end());
					}
					k.push_back(counted(44, 45, 46, int32_t(p.stockpile.size()), stock));
					Bytes dip;
					for (const auto& d : p.diplomacy) {
						const Bytes r = i32s({d.who, d.diplo, d.treaty});
						dip.insert(dip.end(), r.begin(), r.end());
					}
					k.push_back(counted(41, 42, 43, int32_t(p.diplomacy.size()), dip));
					ps.push_back(box(36, std::move(k)));
				}
				root.kids.push_back(box(11, std::move(ps)));
				rawAux.push_back(0);
				break;
			}
			case 2: {  // terrain: copied, heights / wcoords patched in place when the sizes match
				Bytes copy(b.begin() + long(t.start), b.begin() + long(t.end));
				for (const Chunk& c : kids(b, t)) {
					if (c.id == 89 && s.heights && s.heights->size() * 4 == c.end - c.start)
						std::memcpy(copy.data() + (c.start - t.start), s.heights->data(), c.end - c.start);
					if (c.id == 88 && s.wcoords) {
						for (const Chunk& d : kids(b, c)) {
							if (d.id != 16 || d.end - d.start < s.wcoords->size() * 4) continue;
							for (size_t i = 0; i < s.wcoords->size(); i++) {
								const WCoordCell& w = (*s.wcoords)[i];
								uint8_t* p = copy.data() + (d.start - t.start) + i * 4;
								std::memcpy(p, &w.flags, 2);
								p[2] = w.land, p[3] = w.land_sub;
							}
						}
					}
				}
				Node n = leaf(2, std::move(copy));
				root.kids.push_back(n);
				rawAux.push_back(t.aux);
				break;
			}
			case 3:
				root.kids.push_back(placed(3, 21, 22, s.items));
				rawAux.push_back(0);
				break;
			case 4:
				root.kids.push_back(placed(4, 23, 24, s.goods));
				rawAux.push_back(0);
				break;
			case 7: {  // cities: 27 {30 CityPropertiesChunk} {85 queue}
				std::vector<Node> cs;
				for (const ScenarioBuilding& g : s.buildings) {
					if (!g.city) continue;
					W w(0x2F0);
					w.i32(0, g.who), w.i32(4, g.o), w.i32(8, g.damage), w.i32(0xC, g.gather_x), w.i32(0x10, g.gather_y);
					w.i32(0x14, g.cx), w.i32(0x18, g.cy), w.u32(0x1C, g.city_flags), w.i32(0x20, g.founder);
					w.wstr(0x24, g.city_name, 100);
					w.wstr(0xEC, g.type, 256);
					w.i32(0x2EC, g.active ? 1 : 0);
					cs.push_back(box(27, {leaf(30, w.b), queue(g)}));
				}
				root.kids.push_back(box(7, std::move(cs)));
				rawAux.push_back(0);
				break;
			}
			case 5: {  // objects: 25 {83 UnitPropertiesChunk4} | 26 {84 BuildPropertiesChunk2} {85 queue}
				std::vector<Node> os;
				for (const ScenarioUnit& u : s.units) {
					W w(0x244);
					w.i32(0, u.who), w.i32(4, u.o), w.i32(8, u.o_up), w.i32(0xC, u.o_down);
					w.u32(0x10, u.angle), w.u32(0x14, u.dest_angle), w.i32(0x18, u.tolerance), w.u32(0x1C, u.masks);
					w.i16(0x20, u.mana_burn), w.u8(0x22, uint8_t(u.form)), w.u8(0x23, uint8_t(u.stance));
					w.wstr(0x26, u.type, 256);
					w.i32(0x228, u.cx), w.i32(0x22C, u.cy), w.i32(0x230, u.damage), w.i32(0x234, u.inside), w.i32(0x238, u.inside_who);
					w.i32(0x23C, -1), w.i32(0x240, 0);
					os.push_back(box(25, {leaf(83, w.b)}));
				}
				for (const ScenarioBuilding& g : s.buildings) {
					if (g.city) continue;
					W w(0x224);
					w.i32(0, g.who), w.i32(4, g.o), w.i32(8, g.damage), w.i32(0xC, g.gather_x), w.i32(0x10, g.gather_y);
					w.i32(0x14, g.cx), w.i32(0x18, g.cy);
					w.wstr(0x1C, g.type, 256);
					w.i32(0x21C, g.active ? 1 : 0);
					w.u8(0x220, g.ever_seen);
					os.push_back(box(26, {leaf(84, w.b), queue(g)}));
				}
				root.kids.push_back(box(5, std::move(os)));
				rawAux.push_back(0);
				break;
			}
			case 6:  // editor groups: dropped (they refer to objects by their old indices)
				root.kids.push_back(box(6, {}));
				rawAux.push_back(0);
				break;
			default:
				root.kids.push_back(raw(b, t));
				rawAux.push_back(t.aux);
				break;
		}
	}
	Bytes out;
	out.resize(8);
	for (size_t i = 0; i < root.kids.size(); i++) put(out, root.kids[i], rawAux[i]);
	const uint32_t size = uint32_t(out.size());
	const uint16_t id = 0, aux = uint16_t(root.kids.size());
	std::memcpy(out.data(), &size, 4);
	std::memcpy(out.data() + 4, &id, 2);
	std::memcpy(out.data() + 6, &aux, 2);
	return gzip_bytes(out);
}

}  // namespace ron
