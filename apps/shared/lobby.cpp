// The LAN setup lobby. See lobby.hpp.
#include "lobby.hpp"

#include <algorithm>

namespace {

enum : uint8_t { kState = 'S', kChange = 'C', kChat = 'T', kReady = 'R' };
constexpr size_t kChatLines = 60;

struct W {
	std::vector<uint8_t> b;
	void u8(uint8_t v) { b.push_back(v); }
	void i32(int32_t v) {
		for (int k = 0; k < 4; k++) b.push_back(uint8_t(uint32_t(v) >> (8 * k)));
	}
	void str(const std::string& s) {
		i32(int32_t(s.size()));
		b.insert(b.end(), s.begin(), s.end());
	}
	void strs(const std::vector<std::string>& v) {
		i32(int32_t(v.size()));
		for (const auto& s : v) str(s);
	}
	void ints(const std::vector<int>& v) {
		i32(int32_t(v.size()));
		for (int x : v) i32(x);
	}
	void bools(const std::vector<bool>& v) {
		i32(int32_t(v.size()));
		for (bool x : v) u8(x ? 1 : 0);
	}
};

struct R {
	const std::vector<uint8_t>& b;
	size_t i = 0;
	bool ok = true;
	bool need(size_t k) {
		if (i + k > b.size()) ok = false;
		return ok;
	}
	uint8_t u8() { return need(1) ? b[i++] : 0; }
	int32_t i32() {
		if (!need(4)) return 0;
		uint32_t v = 0;
		for (int k = 0; k < 4; k++) v |= uint32_t(b[i++]) << (8 * k);
		return int32_t(v);
	}
	size_t count() {
		const int32_t n = i32();
		if (n < 0 || n > 4096) ok = false;
		return ok ? size_t(n) : 0;
	}
	std::string str() {
		const size_t n = count();
		if (!need(n)) return {};
		std::string s(b.begin() + long(i), b.begin() + long(i + n));
		i += n;
		return s;
	}
	std::vector<std::string> strs() {
		std::vector<std::string> v(count());
		for (auto& s : v) s = str();
		return v;
	}
	std::vector<int> ints() {
		std::vector<int> v(count());
		for (auto& x : v) x = i32();
		return v;
	}
	std::vector<bool> bools() {
		std::vector<bool> v(count());
		for (size_t k = 0; k < v.size(); k++) v[k] = u8() != 0;
		return v;
	}
};

void write_row(W& w, const SetupRow& r) {
	w.str(r.label);
	w.i32(int32_t(r.cells.size()));
	for (const auto& c : r.cells) w.strs(c);
	w.ints(r.sel);
	w.i32(r.swatch);
	w.i32(r.rule);
	w.ints(r.values);
	w.u8(r.visible), w.u8(r.enabled);
	w.bools(r.cell_enabled);
	w.bools(r.item_hidden);
}

SetupRow read_row(R& r) {
	SetupRow s;
	s.label = r.str();
	s.cells.resize(r.count());
	for (auto& c : s.cells) c = r.strs();
	s.sel = r.ints();
	s.swatch = r.i32();
	s.rule = r.i32();
	s.values = r.ints();
	s.visible = r.u8() != 0, s.enabled = r.u8() != 0;
	s.cell_enabled = r.bools();
	s.item_hidden = r.bools();
	s.sel.resize(s.cells.size(), 0);
	for (size_t k = 0; k < s.cells.size(); k++) s.sel[k] = std::clamp(s.sel[k], 0, std::max(0, int(s.cells[k].size()) - 1));
	return s;
}

}  // namespace

std::string Lobby::name_of(int id) const {
	if (id == 0) return host_name_;
	auto it = names_.find(id);
	return it != names_.end() && !it->second.empty() ? it->second : tx_.human + " " + std::to_string(id + 1);
}

void Lobby::init_host(std::vector<SetupRow> rows, const setup_screen::Texts& tx, const std::string& host_name) {
	rows_ = std::move(rows);
	tx_ = tx;
	host_name_ = host_name;
	my_id_ = 0;
	owner_.clear();
	for (const SetupRow& r : rows_)
		if (r.rule < 0) owner_.push_back(owner_.empty() ? 0 : owner_.size() == 1 ? kComputer : kClosed);
	refresh_names();
	setup_screen::update(rows_);
}

// The player cells: items {Closed, Computer, the host, the clients in index order}, the selection from the owner.
void Lobby::refresh_names() {
	std::vector<std::string> items = {tx_.closed, tx_.computer, host_name_};
	std::vector<int> ids;
	for (const auto& [id, n] : names_) ids.push_back(id);
	for (int id : ids) items.push_back(name_of(id));
	size_t k = 0;
	for (SetupRow& r : rows_) {
		if (r.rule >= 0 || k >= owner_.size()) continue;
		const int o = owner_[k++];
		r.cells[0] = items;
		int sel = o == kClosed ? 0 : o == kComputer ? 1 : 2;
		for (size_t i = 0; i < ids.size(); i++)
			if (ids[i] == o) sel = 3 + int(i);
		r.sel[0] = sel;
	}
}

void Lobby::add_chat(const std::string& line) {
	chat_.push_back(line);
	if (chat_.size() > kChatLines) chat_.erase(chat_.begin(), chat_.begin() + long(chat_.size() - kChatLines));
}

bool Lobby::sync_peers(const std::vector<ron::net::Lan::Peer>& peers) {
	bool changed = false;
	std::map<int, std::string> now;
	for (const auto& p : peers) now[p.id] = p.name;
	// Leavers: their slot plays as a computer.
	for (auto it = names_.begin(); it != names_.end();) {
		if (now.count(it->first)) {
			++it;
			continue;
		}
		add_chat(name_of(it->first) + " -");
		for (int& o : owner_)
			if (o == it->first) o = kComputer;
		ready_.erase(it->first);
		it = names_.erase(it);
		changed = true;
	}
	// Newcomers and renamed: the first computer slot after the host's, else the first closed one.
	for (const auto& [id, name] : now) {
		auto it = names_.find(id);
		if (it != names_.end()) {
			if (it->second != name) it->second = name, changed = true;
			continue;
		}
		names_[id] = name;
		ready_[id] = false;
		int slot = -1;
		for (size_t k = 1; k < owner_.size() && slot < 0; k++)
			if (owner_[k] == kComputer) slot = int(k);
		for (size_t k = 1; k < owner_.size() && slot < 0; k++)
			if (owner_[k] == kClosed) slot = int(k);
		if (slot >= 0) owner_[size_t(slot)] = id;
		add_chat(name_of(id) + " +");
		changed = true;
	}
	if (changed) {
		refresh_names();
		setup_screen::update(rows_);
	}
	return changed;
}

bool Lobby::apply(int from, const std::vector<uint8_t>& msg) {
	if (msg.empty()) return false;
	R r{msg};
	r.i = 1;
	switch (msg[0]) {
	case kChange: {
		const int row = r.i32(), cell = r.i32(), sel = r.i32();
		if (!r.ok || row < 0 || size_t(row) >= rows_.size() || cell < 0 || size_t(cell) >= rows_[size_t(row)].cells.size()) return false;
		SetupRow& sr = rows_[size_t(row)];
		if (sel < 0 || sel >= int(sr.cells[size_t(cell)].size())) return false;
		const bool player = sr.rule < 0;
		size_t slot = 0;
		for (size_t k = 0; k < size_t(row); k++) slot += rows_[k].rule < 0;
		if (from != 0) {
			// A client: its own slot's nation, colour and team only.
			if (!player || slot >= owner_.size() || owner_[slot] != from) return false;
			if (cell != 1 && cell != 2 && cell != 4) return false;
			if (!sr.cell_on(size_t(cell))) return false;
			sr.sel[size_t(cell)] = sel;
		} else if (player && cell == 0) {
			// The host: who plays the slot (a seated human moving here leaves his old slot to a computer).
			std::vector<int> ids;
			for (const auto& [id, n] : names_) ids.push_back(id);
			int o = kComputer;
			if (sel == 0) o = kClosed;
			else if (sel == 2) o = 0;
			else if (sel >= 3 && size_t(sel - 3) < ids.size()) o = ids[size_t(sel - 3)];
			if (o >= 0)
				for (size_t k = 0; k < owner_.size(); k++)
					if (owner_[k] == o && k != slot) owner_[k] = kComputer;
			owner_[slot] = o;
			refresh_names();
		} else {
			if (player && slot < owner_.size() && owner_[slot] > 0 && cell != 4) return false;  // another human's choices
			sr.sel[size_t(cell)] = sel;
		}
		setup_screen::changed(rows_, size_t(row));
		if (from == 0 && !player)
			for (auto& [id, rd] : ready_) rd = false;  // the host changed the game: everyone confirms again
		return true;
	}
	case kChat: {
		const std::string text = r.str();
		if (!r.ok || text.empty()) return false;
		add_chat(name_of(from) + ": " + text.substr(0, 200));
		return true;
	}
	case kReady: {
		const bool rd = r.u8() != 0;
		if (!r.ok || from == 0 || !ready_.count(from)) return false;
		ready_[from] = rd;
		return true;
	}
	default: return false;
	}
}

std::vector<uint8_t> Lobby::state(int to_id) const {
	W w;
	w.u8(kState);
	w.i32(to_id);
	w.str(host_name_);
	w.i32(int32_t(rows_.size()));
	for (const SetupRow& r : rows_) write_row(w, r);
	w.ints(owner_);
	w.i32(int32_t(names_.size()));
	for (const auto& [id, n] : names_) {
		w.i32(id), w.str(n);
		auto it = ready_.find(id);
		w.u8(it != ready_.end() && it->second);
	}
	w.strs(chat_);
	w.strs({tx_.closed, tx_.computer, tx_.human});
	return w.b;
}

bool Lobby::load_state(const std::vector<uint8_t>& msg) {
	if (msg.empty() || msg[0] != kState) return false;
	R r{msg};
	r.i = 1;
	const int me = r.i32();
	const std::string host = r.str();
	std::vector<SetupRow> rows(r.count());
	for (SetupRow& s : rows) s = read_row(r);
	std::vector<int> owner = r.ints();
	std::map<int, std::string> names;
	std::map<int, bool> ready;
	const size_t n = r.count();
	for (size_t k = 0; k < n && r.ok; k++) {
		const int id = r.i32();
		names[id] = r.str();
		ready[id] = r.u8() != 0;
	}
	std::vector<std::string> chat = r.strs();
	std::vector<std::string> words = r.strs();
	if (!r.ok) return false;
	my_id_ = me, host_name_ = host, rows_ = std::move(rows), owner_ = std::move(owner), names_ = std::move(names);
	ready_ = std::move(ready), chat_ = std::move(chat);
	if (words.size() == 3) tx_.closed = words[0], tx_.computer = words[1], tx_.human = words[2];
	return true;
}

// What this screen may change: the host everything but the other humans' nation / colour / difficulty; a client
// its own slot's nation, colour and team (when Custom Teams lets teams be set).
std::vector<SetupRow> Lobby::view() const {
	std::vector<SetupRow> v = rows_;
	size_t slot = 0;
	for (SetupRow& r : v) {
		if (r.rule >= 0) {
			if (!is_host()) r.enabled = false;
			continue;
		}
		const int o = slot < owner_.size() ? owner_[slot] : kClosed;
		slot++;
		if (r.cell_enabled.size() < r.cells.size()) r.cell_enabled.resize(r.cells.size(), true);
		const bool team = r.cell_enabled.size() > 4 && r.cell_enabled[4];
		const bool human = o >= 0;
		if (is_host()) {
			if (o > 0) r.cell_enabled[1] = r.cell_enabled[2] = false;
			r.cell_enabled[3] = o == kComputer;  // the difficulty is a computer's
			if (o == kClosed) r.cell_enabled[1] = r.cell_enabled[2] = r.cell_enabled[4] = false;
		} else {
			const bool mine = o == my_id_;
			for (size_t k = 0; k < r.cell_enabled.size(); k++) r.cell_enabled[k] = false;
			if (mine) {
				r.cell_enabled[1] = r.cell_enabled[2] = true;
				if (r.cell_enabled.size() > 4) r.cell_enabled[4] = team;
			}
		}
		(void)human;
	}
	return v;
}

std::vector<uint8_t> Lobby::msg_change(int row, int cell, int sel) {
	W w;
	w.u8(kChange), w.i32(row), w.i32(cell), w.i32(sel);
	return w.b;
}

std::vector<uint8_t> Lobby::msg_chat(const std::string& text) {
	W w;
	w.u8(kChat), w.str(text);
	return w.b;
}

std::vector<uint8_t> Lobby::msg_ready(bool ready) {
	W w;
	w.u8(kReady), w.u8(ready ? 1 : 0);
	return w.b;
}

static size_t slot_of_row(const std::vector<SetupRow>& rows, size_t row) {
	size_t slot = 0;
	for (size_t k = 0; k < row; k++) slot += rows[k].rule < 0;
	return slot;
}

bool Lobby::ready_of_row(size_t row) const {
	const size_t slot = slot_of_row(rows_, row);
	if (row >= rows_.size() || rows_[row].rule >= 0 || slot >= owner_.size()) return false;
	const int o = owner_[slot];
	if (o <= 0) return o == 0;
	auto it = ready_.find(o);
	return it != ready_.end() && it->second;
}

bool Lobby::row_is_mine(size_t row) const {
	const size_t slot = slot_of_row(rows_, row);
	return row < rows_.size() && rows_[row].rule < 0 && slot < owner_.size() && owner_[slot] == my_id_;
}

bool Lobby::row_is_human(size_t row) const {
	const size_t slot = slot_of_row(rows_, row);
	return row < rows_.size() && rows_[row].rule < 0 && slot < owner_.size() && owner_[slot] >= 0;
}

bool Lobby::all_ready() const {
	for (int o : owner_)
		if (o > 0) {
			auto it = ready_.find(o);
			if (it == ready_.end() || !it->second) return false;
		}
	return true;
}

std::vector<SetupRow> Lobby::rows_for_start(const std::vector<ron::net::Lan::Peer>& peers) const {
	std::vector<SetupRow> v = rows_;
	size_t slot = 0;
	for (SetupRow& r : v) {
		if (r.rule >= 0) continue;
		const int o = slot < owner_.size() ? owner_[slot] : kClosed;
		slot++;
		int sel = o == kClosed ? 0 : o == kComputer ? 1 : o == 0 ? 2 : 0;
		for (size_t i = 0; i < peers.size(); i++)
			if (peers[i].id == o) sel = 3 + int(i);
		if (o > 0 && sel == 0) sel = 1;  // a client gone since: a computer
		r.sel[0] = sel;
	}
	return v;
}
