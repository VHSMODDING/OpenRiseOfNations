// Conquer the World: the campaign's journal (ctw_journal.hpp).
#include "sim/ctw_journal.hpp"

#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace ron::sim {

CtwWait ctw_waiting(const CtwGame& g) {
	if (g.game_end) return CtwWait::GameEnd;
	if (g.win.negotiate_from >= 0) return CtwWait::Offer;
	if (g.win.negotiate_with >= 0) return CtwWait::Negotiate;
	if (g.win.picking_node == 1 || g.win.picking_node == 7 || g.win.picking_node == 10) return CtwWait::PickNode;
	if (g.win.nuke_effect) return CtwWait::NukeEffect;
	if (g.win.invade) return CtwWait::Invade;
	if (g.ret_from_scen < 0) return CtwWait::PlayerTurn;
	return CtwWait::Ai;
}

namespace {

// Strings as one token: %XX for bytes outside the printable ASCII range, the space and '%'.
std::string esc(const std::string& s) {
	std::string o;
	for (unsigned char c : s) {
		if (c <= ' ' || c >= 0x7f || c == '%') {
			char b[4];
			std::snprintf(b, sizeof b, "%%%02X", c);
			o += b;
		} else {
			o += char(c);
		}
	}
	return o.empty() ? "%" : o;  // a lone % is the empty string
}

std::string unesc(const std::string& s) {
	if (s == "%") return std::string();
	std::string o;
	for (size_t i = 0; i < s.size(); ++i) {
		if (s[i] == '%' && i + 2 < s.size()) {
			o += char(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
			i += 2;
		} else {
			o += s[i];
		}
	}
	return o;
}

}  // namespace

std::string ctw_journal_write(const CtwJournal& j) {
	std::ostringstream o;
	o << "RONCTW 1\n";
	o << "map " << esc(j.map_file) << "\n";
	o << "opts " << j.opts.player_tribe << " " << j.opts.difficulty << " " << j.opts.seed << " " << int(j.opts.random_nations)
	  << " " << int(j.opts.random_bonuses) << " " << esc(j.opts.player_name) << "\n";
	o << "title " << esc(j.title) << " " << j.round << "\n";
	o << "prefs " << int(j.skip_attack) << " " << j.help_pointers_shown << "\n";
	for (const CtwOp& op : j.ops) {
		if (op.kind == CtwOpKind::Battle) {
			const CtwBattleResult& r = op.result;
			o << "battle " << r.mode << " " << int(r.victory) << " " << r.ticks << " " << int(r.armageddon) << " "
			  << r.player_defeat_type << " " << r.bonus_amt << " " << esc(r.bonus_text) << " " << int(r.rename_cities) << " "
			  << r.wonders_destroyed.size();
			for (int32_t w : r.wonders_destroyed) o << " " << w;
			o << " " << r.cities.size();
			for (const CtwBattleCity& c : r.cities) o << " " << c.player << " " << c.node << " " << esc(c.name);
			o << "\n";
			if (op.has_state) {
				o << "state " << op.random << " " << op.stored_ints.size();
				for (const auto& [k, v] : op.stored_ints) o << " " << esc(k) << " " << v;
				o << " " << op.stored_strs.size();
				for (const auto& [k, v] : op.stored_strs) o << " " << esc(k) << " " << esc(v);
				o << " " << op.selected.size();
				for (const auto& sel : op.selected) {
					o << " " << sel.size();
					for (uint8_t b : sel) o << " " << int(b);
				}
				o << " " << op.city_name_mark.size();
				for (int32_t v : op.city_name_mark) o << " " << v;
				o << "\n";
			}
			continue;
		}
		o << "op " << int(op.kind) << " " << op.a << " " << op.v.size();
		for (int32_t x : op.v) o << " " << x;
		if (!op.s.empty()) {
			o << " " << op.s.size();
			for (const std::string& x : op.s) o << " " << esc(x);
		}
		o << "\n";
	}
	return o.str();
}

bool ctw_journal_read(const std::string& text, CtwJournal& j, std::string* err) {
	j = CtwJournal();
	std::istringstream in(text);
	std::string line;
	if (!std::getline(in, line) || line.rfind("RONCTW 1", 0) != 0) {
		if (err) *err = "not a campaign save";
		return false;
	}
	while (std::getline(in, line)) {
		std::istringstream l(line);
		std::string tag, s;
		if (!(l >> tag)) continue;
		// A legacy record can end before an optional field. Never clear a failure from
		// a required field just because the incomplete read also reached end of line.
		auto more = [&]() {
			if (l.good()) l >> std::ws;
			return l.good();
		};
		if (tag == "map") {
			l >> s;
			j.map_file = unesc(s);
		} else if (tag == "opts") {
			int rn = 0, rb = 0;
			l >> j.opts.player_tribe >> j.opts.difficulty >> j.opts.seed >> rn >> rb >> s;
			j.opts.random_nations = rn != 0, j.opts.random_bonuses = rb != 0;
			j.opts.player_name = unesc(s);
		} else if (tag == "title") {
			l >> s >> j.round;
			j.title = unesc(s);
		} else if (tag == "prefs") {
			int sk = 0;
			l >> sk;
			j.skip_attack = sk != 0;
			uint32_t help = 0;
			if (more() && (l >> help)) j.help_pointers_shown = help;  // absent from the first saves
		} else if (tag == "state") {
			if (j.ops.empty() || j.ops.back().kind != CtwOpKind::Battle) {
				if (err) *err = "a battle state without its battle";
				return false;
			}
			CtwOp& op = j.ops.back();
			op.has_state = true;
			size_t n = 0;
			l >> op.random >> n;
			for (size_t i = 0; i < n && l; ++i) {
				std::string k;
				int32_t v = 0;
				l >> k >> v;
				op.stored_ints.push_back({unesc(k), v});
			}
			l >> n;
			for (size_t i = 0; i < n && l; ++i) {
				std::string k, v;
				l >> k >> v;
				op.stored_strs.push_back({unesc(k), unesc(v)});
			}
			l >> n;
			for (size_t i = 0; i < n && l; ++i) {
				size_t m = 0;
				l >> m;
				std::vector<uint8_t> sel;
				for (size_t q = 0; q < m && l; ++q) {
					int b = 0;
					l >> b;
					sel.push_back(uint8_t(b));
				}
				op.selected.push_back(std::move(sel));
			}
			// (Journals written before 2026-12-11 end here.)
			if (more() && (l >> n))
				for (size_t i = 0; i < n && l; ++i) {
					int32_t v = 0;
					l >> v;
					op.city_name_mark.push_back(v);
				}
		} else if (tag == "op") {
			CtwOp op;
			int k = 0;
			size_t n = 0;
			l >> k >> op.a >> n;
			op.kind = CtwOpKind(k);
			for (size_t i = 0; i < n && l; ++i) {
				int32_t x = 0;
				l >> x;
				op.v.push_back(x);
			}
			size_t ns = 0;
			if (more() && (l >> ns)) {
				for (size_t i = 0; i < ns && l; ++i) {
					l >> s;
					op.s.push_back(unesc(s));
				}
			}
			j.ops.push_back(std::move(op));
		} else if (tag == "battle") {
			CtwOp op;
			op.kind = CtwOpKind::Battle;
			CtwBattleResult& r = op.result;
			int v = 0, a = 0, rc = 0;
			size_t nw = 0, nc = 0;
			l >> r.mode >> v >> r.ticks >> a >> r.player_defeat_type >> r.bonus_amt >> s >> rc >> nw;
			r.victory = v != 0, r.armageddon = a != 0, r.rename_cities = rc != 0;
			r.bonus_text = unesc(s);
			for (size_t i = 0; i < nw && l; ++i) {
				int32_t w = 0;
				l >> w;
				r.wonders_destroyed.push_back(w);
			}
			l >> nc;
			for (size_t i = 0; i < nc && l; ++i) {
				CtwBattleCity c;
				l >> c.player >> c.node >> s;
				c.name = unesc(s);
				r.cities.push_back(c);
			}
			j.ops.push_back(std::move(op));
		}
		if (l.fail()) {
			if (err) *err = "bad line: " + line;
			return false;
		}
	}
	if (j.map_file.empty()) {
		if (err) *err = "the save names no campaign";
		return false;
	}
	return true;
}

int ctw_apply_op(CtwGame& g, const CtwOp& op) {
	switch (op.kind) {
	case CtwOpKind::Attack: {
		CtwLeader& L = g.leaders[size_t(g.player_tribe)];
		L.bonus_cards_selected.assign(L.bonus_cards.size(), 0);
		for (size_t i = 0; i < op.v.size() && i < L.bonus_cards_selected.size(); ++i)
			L.bonus_cards_selected[i] = uint8_t(op.v[i] != 0);
		return ctw_player_attack(g, op.a);
	}
	case CtwOpKind::EndTurn: return ctw_end_turn(g) ? 1 : 0;
	case CtwOpKind::PlaceArmy: return ctw_player_place_army(g, op.a) ? 1 : 0;
	case CtwOpKind::RemoveArmy: return ctw_player_remove_army(g, op.a) ? 1 : 0;
	case CtwOpKind::NukeTarget: return ctw_player_nuke_target(g, op.a) ? 1 : 0;
	case CtwOpKind::FinishNuke: ctw_finish_nuke_effect(g); return 0;
	case CtwOpKind::Fight: ctw_player_fight_invasion(g); return 2;
	case CtwOpKind::Bribe: return ctw_player_bribe_invasion(g) ? 1 : 0;
	case CtwOpKind::Skip:
		g.win.invade = 0;
		ctw_player_skip_invasion(g);
		return 0;
	case CtwOpKind::Offer: ctw_player_answer_offer(g, op.a != 0); return 0;
	case CtwOpKind::Mode: return ctw_player_set_mode(g, op.a, op.v.empty() ? -1 : op.v[0]);
	case CtwOpKind::Click: ctw_player_click(g, op.a); return 0;
	case CtwOpKind::Drop: return ctw_player_drop_army(g, op.a, op.v.empty() ? -1 : op.v[0]);
	case CtwOpKind::BuyCard: return ctw_player_buy_card(g) ? 1 : 0;
	case CtwOpKind::Espionage: return ctw_player_espionage(g) ? 2 : 0;
	case CtwOpKind::NukeKey: ctw_player_nuke_key(g); return 0;
	case CtwOpKind::NukeLaunch: ctw_player_nuke_launch(g); return 0;
	case CtwOpKind::Propose: {
		CtwDiploOffer o = ctw_op_offer(op);
		return ctw_player_propose(g, o);
	}
	case CtwOpKind::CloseNegotiation: ctw_player_close_negotiation(g); return 0;
	case CtwOpKind::Battle:
		if (op.has_state) {
			g.random.reseed(op.random);
			g.stored_ints = op.stored_ints;
			g.stored_strs = op.stored_strs;
			for (size_t t = 0; t < op.selected.size() && t < g.leaders.size(); ++t) g.leaders[t].bonus_cards_selected = op.selected[t];
			for (size_t t = 0; t < op.city_name_mark.size() && t < g.city_name_mark.size(); ++t)
				g.city_name_mark[t] = op.city_name_mark[t];
		}
		ctw_battle_finished(g, op.result);
		return 0;
	default: return 0;
	}
}

CtwOp ctw_battle_op(const CtwGame& g, const CtwBattleResult& r) {
	CtwOp op;
	op.kind = CtwOpKind::Battle;
	op.result = r;
	op.has_state = true;
	op.random = g.random.seed();
	op.stored_ints = g.stored_ints;
	op.stored_strs = g.stored_strs;
	for (const CtwLeader& l : g.leaders) op.selected.push_back(l.bonus_cards_selected);
	op.city_name_mark.assign(g.city_name_mark.begin(), g.city_name_mark.end());
	return op;
}

CtwOp ctw_propose_op(const CtwDiploOffer& o) {
	CtwOp op;
	op.kind = CtwOpKind::Propose;
	op.v = {o.tribe_trib, o.tribe2_trib};
	op.s.push_back(o.offer_type);
	for (const std::vector<std::string>* l : {&o.tribe_terr, &o.tribe2_terr, &o.tribe_col, &o.tribe2_col, &o.tribe_cards, &o.tribe2_cards}) {
		op.s.push_back(std::to_string(l->size()));
		op.s.insert(op.s.end(), l->begin(), l->end());
	}
	return op;
}

CtwDiploOffer ctw_op_offer(const CtwOp& op) {
	CtwDiploOffer o;
	if (op.v.size() >= 2) o.tribe_trib = op.v[0], o.tribe2_trib = op.v[1];
	size_t k = 0;
	if (k < op.s.size()) o.offer_type = op.s[k++];
	for (std::vector<std::string>* l : {&o.tribe_terr, &o.tribe2_terr, &o.tribe_col, &o.tribe2_col, &o.tribe_cards, &o.tribe2_cards}) {
		if (k >= op.s.size()) break;
		const size_t n = size_t(std::strtoul(op.s[k++].c_str(), nullptr, 10));
		for (size_t i = 0; i < n && k < op.s.size(); ++i) l->push_back(op.s[k++]);
	}
	return o;
}

namespace {

// The journal's answers to the campaign's popups during a replay.
struct ReplayUi : CtwUi {
	const CtwJournal* j = nullptr;
	size_t* next = nullptr;
	bool bad = false;
	int take(CtwOpKind k) {
		if (*next < j->ops.size() && j->ops[*next].kind == k) return j->ops[(*next)++].a;
		bad = true;
		return k == CtwOpKind::Popup ? -1 : 0;
	}
	int popup(CtwGame&, const CtwPopup&) override { return take(CtwOpKind::Popup); }
	int pick_card(CtwGame&, const std::vector<CtwCard>&) override { return take(CtwOpKind::PickCard); }
	int pick_wonder(CtwGame&, const std::vector<int32_t>&) override { return take(CtwOpKind::PickWonder); }
	bool skip_attack_pref(CtwGame&) override { return j->skip_attack; }
};

}  // namespace

bool ctw_replay(CtwGame& g, const GameFiles& files, const Rules& rules, const CtwRules& crules, const CtwCampaign& c,
                const CtwJournal& j, std::string* err) {
	ctw_setup_game(g, files, rules, crules, c, j.opts);
	size_t next = 0;
	ReplayUi ui;
	ui.j = &j, ui.next = &next;
	g.ui = &ui;
	int guard = 0;
	auto fail = [&](const std::string& why) {
		g.ui = nullptr;
		if (err) *err = why + " (decision " + std::to_string(next) + " of " + std::to_string(j.ops.size()) + ")";
		return false;
	};
	while (next < j.ops.size()) {
		if (ui.bad) return fail("a popup the journal does not answer");
		const CtwOp& op = j.ops[next];
		if (op.kind != CtwOpKind::Battle && ctw_waiting(g) == CtwWait::Ai) {  // its popups take their answers
			if (++guard > 1000000) return fail("the AI phase does not end");
			ctw_run_ai_phase(g, 1);
			continue;
		}
		if (op.kind == CtwOpKind::Popup || op.kind == CtwOpKind::PickCard || op.kind == CtwOpKind::PickWonder)
			return fail("an answer to no popup");
		++next;
		ctw_apply_op(g, op);
	}
	g.ui = nullptr;
	if (ui.bad) return fail("a popup the journal does not answer");
	g.help_pointers_shown = j.help_pointers_shown;
	return true;
}

}  // namespace ron::sim
