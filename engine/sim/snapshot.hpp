// A snapshot of the whole simulation state, so a saved game loads at once instead of replaying every command.
//
// The snapshot is applied onto a Game freshly started from the same Setup (Game::load + script_host_load): the static
// data (rules as loaded, art, compiled scripts) comes from there; everything the simulation changes is in the
// snapshot, including the rules tables when scripts rewrote them (own_rules), the scripts' static variables and
// trigger bits, and the pathfinder's time-sliced searches. Not kept: Game::events (a tool log), local_play (seat-local)
// and the scripts' tool statistics.
//
// Encoding: a field walk (Ar). Trivially copyable values are copied as bytes, containers recurse, the other structs
// list their fields in snapshot.cpp. The bytes depend on the build's struct layouts: a snapshot is only read by the
// build that wrote it (kSnapshotLayout, a hash of the layouts, is checked), and the save file keeps the commands as a
// fallback.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ron::sim {

class Game;

// The whole state as bytes.
std::vector<uint8_t> snapshot_save(const Game& g);
// Applies a snapshot onto a Game started from the same Setup. False (with `error`) when the bytes do not fit this
// build or this game; the game is then in an undefined state and must be started again.
bool snapshot_load(Game& g, const std::vector<uint8_t>& bytes, std::string* error);
// A fingerprint combining an explicit schema revision and the walked types' layout sizes.
uint32_t snapshot_layout();

namespace snap {

struct Ar {
	bool loading = false;
	std::vector<uint8_t>* out = nullptr;
	const uint8_t* in = nullptr;
	size_t size = 0, pos = 0;
	bool ok = true;
	// Shared objects (script values, profile XML nodes) keep their sharing: each is written once, then by index.
	std::map<const void*, uint32_t> shared_ids;
	std::vector<std::shared_ptr<void>> shared_loaded;

	void raw(void* p, size_t n) {
		if (!loading) {
			const uint8_t* b = static_cast<const uint8_t*>(p);
			out->insert(out->end(), b, b + n);
			return;
		}
		if (!ok || pos + n > size) {
			ok = false;
			std::memset(p, 0, n);
			return;
		}
		std::memcpy(p, in + pos, n);
		pos += n;
	}
	uint32_t count(size_t n) {  // a container size
		uint32_t v = uint32_t(n);
		raw(&v, 4);
		if (loading && v > size) ok = false, v = 0;
		return v;
	}
};

template <class T>
struct is_vector : std::false_type {};
template <class T, class A>
struct is_vector<std::vector<T, A>> : std::true_type {};

template <class T>
void field(Ar& a, T& v);

template <class... T>
void fields(Ar& a, T&... v) {
	(field(a, v), ...);
}

template <class C, class Tr, class A>
void io(Ar& a, std::basic_string<C, Tr, A>& s) {
	const uint32_t n = a.count(s.size());
	if (a.loading) s.assign(n, C());
	if (n) a.raw(s.data(), n * sizeof(C));
}
template <class T, class A>
void io(Ar& a, std::vector<T, A>& v) {
	const uint32_t n = a.count(v.size());
	if (a.loading) v.clear(), v.resize(n);
	static_assert(!std::is_pointer_v<T>, "containers of pointers are written by hand");
	if constexpr (std::is_trivially_copyable_v<T>) {
		if (n) a.raw(v.data(), n * sizeof(T));
	} else {
		for (auto& e : v) field(a, e);
	}
}
template <class A>
void io(Ar& a, std::vector<bool, A>& v) {
	const uint32_t n = a.count(v.size());
	if (a.loading) v.assign(n, false);
	for (uint32_t k = 0; k < n; k++) {
		uint8_t b = v[k];
		a.raw(&b, 1);
		v[k] = b != 0;
	}
}
template <class T, class A>
void io(Ar& a, std::deque<T, A>& v) {
	const uint32_t n = a.count(v.size());
	if (a.loading) v.clear(), v.resize(n);
	for (auto& e : v) field(a, e);
}
template <class T, size_t N>
void io(Ar& a, std::array<T, N>& v) {
	for (auto& e : v) field(a, e);
}
template <class K, class V>
void io(Ar& a, std::pair<K, V>& p) {
	field(a, p.first);
	field(a, p.second);
}
template <class K, class V, class C, class A>
void io(Ar& a, std::map<K, V, C, A>& m) {
	const uint32_t n = a.count(m.size());
	if (!a.loading) {
		for (auto& [k, v] : m) {
			K key = k;
			field(a, key);
			field(a, v);
		}
		return;
	}
	m.clear();
	for (uint32_t i = 0; i < n && a.ok; i++) {
		K key{};
		field(a, key);
		field(a, m[key]);
	}
}
template <class T, class D>
void io(Ar& a, std::unique_ptr<T, D>& p) {
	uint8_t has = p != nullptr;
	a.raw(&has, 1);
	if (a.loading) p.reset(has ? new T() : nullptr);
	if (has && p) field(a, *p);
}

template <class T>
void io(Ar& a, std::shared_ptr<T>& p) {
	uint32_t id = 0;  // 0 null, else 1 + index; a new object is followed by its fields
	if (!a.loading) {
		if (p) {
			const auto it = a.shared_ids.find(p.get());
			if (it != a.shared_ids.end()) {
				id = it->second;
				a.raw(&id, 4);
				return;
			}
			id = uint32_t(a.shared_ids.size() + 1);
			a.shared_ids[p.get()] = id;
		}
		a.raw(&id, 4);
		if (p) field(a, *p);
		return;
	}
	a.raw(&id, 4);
	if (id == 0) {
		p.reset();
	} else if (id <= a.shared_loaded.size()) {
		p = std::static_pointer_cast<T>(a.shared_loaded[id - 1]);
	} else if (id == a.shared_loaded.size() + 1) {
		p = std::make_shared<T>();
		a.shared_loaded.push_back(p);
		field(a, *p);
	} else {
		a.ok = false, p.reset();
	}
}

// A struct as its bytes, except the listed non-trivial members, which are walked after. Every member that is not
// trivially copyable must be listed (a std::string or container copied as bytes would corrupt memory).
template <class S, class... M>
void blob(Ar& a, S& s, M&... m) {
	constexpr size_t n = sizeof...(M);
	std::array<std::pair<size_t, size_t>, n + 1> r{};
	size_t k = 0;
	((r[k++] = {size_t(reinterpret_cast<uint8_t*>(&m) - reinterpret_cast<uint8_t*>(&s)), sizeof(M)}), ...);
	r[n] = {sizeof(S), 0};
	std::sort(r.begin(), r.end());
	size_t at = 0;
	for (const auto& [off, len] : r) {
		if (off > at) a.raw(reinterpret_cast<uint8_t*>(&s) + at, off - at);
		at = off + len > at ? off + len : at;
	}
	(field(a, m), ...);
}

template <class T>
void field(Ar& a, T& v) {
	if constexpr (std::is_pointer_v<T>)
		return;  // a pointer is not written: blob lists it to leave it out, the loader rebuilds it
	else if constexpr (std::is_trivially_copyable_v<T>)
		a.raw(&v, sizeof(T));
	else
		io(a, v);
}

}  // namespace snap
}  // namespace ron::sim
