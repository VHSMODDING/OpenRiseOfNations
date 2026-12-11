// Conquer the World: the campaign's windows over one of its battles (ctw_battle_win.hpp).
#include "ctw_battle_win.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "sim/game.hpp"
#include "sim/objects.hpp"

namespace {

using namespace ron::sim;

constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;

uint32_t argb(int a, int r, int g, int b) {
	return uint32_t(a) << 24 | uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b);
}

std::vector<std::string> wrap(ron::gfx::UiRenderer& ui, int f, const std::string& text, int w) {
	std::vector<std::string> out;
	size_t p = 0;
	while (p <= text.size()) {
		const size_t nl = text.find('\n', p);
		const std::string para = text.substr(p, nl == std::string::npos ? std::string::npos : nl - p);
		std::string line;
		size_t q = 0;
		while (q < para.size()) {
			size_t sp = para.find(' ', q);
			if (sp == std::string::npos) sp = para.size();
			const std::string word = para.substr(q, sp - q);
			const std::string cand = line.empty() ? word : line + " " + word;
			if (!line.empty() && ui.text_width(f, cand) > w) {
				out.push_back(line);
				line = word;
			} else {
				line = cand;
			}
			q = sp + 1;
		}
		out.push_back(line);
		if (nl == std::string::npos) break;
		p = nl + 1;
	}
	return out;
}

std::string tribe_name(const CtwGame& g, int t) {
	if (t < 0 || size_t(t) >= g.tribes.size()) return std::string();
	return g.tribes[size_t(t)].name.empty() ? g.tribes[size_t(t)].key : g.tribes[size_t(t)].name;
}

void replace_all(std::string& s, const char* tag, const std::string& v) {
	for (size_t p = 0; (p = s.find(tag, p)) != std::string::npos; p += v.size()) s.replace(p, std::strlen(tag), v);
}

void button(ron::gfx::UiRenderer& ui, int f, const ron::IfaceRect& r, const std::string& label, bool down) {
	ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), down ? argb(255, 50, 60, 120) : argb(255, 30, 40, 110));
	ui.frame(float(r.l), float(r.t), float(r.w()), float(r.h()), argb(255, 200, 170, 100));
	ui.next_layer();
	ui.text_centered(f, label, r, kWhite, kBlack);
}

}  // namespace

// ConquestStartWin::exec @785610.
void CtwBattleWin::open(const CtwGame& g, bool reopened) {
	reopened_ = reopened;
	infoText_ = 0, pressed_ = -1;
	const CtwBattle& b = g.battle;
	// The allies' tribute (paid by ctw_battle_start_tribute when the battle was set up): the notice at the start only.
	notice_.clear();
	const size_t punks = b.allied_punks.size();
	if (!reopened && b.ally_tribute > 0 && (punks == 1 || punks == 2)) {
		notice_ = loc ? loc(punks == 1 ? 0x3048 : 0x305c, std::string()) : std::string();
		if (notice_.empty())
			notice_ = punks == 1 ? "Your allies, the $TRIBE0, have elected to send $NUM0 tribute instead of military aid."
			                     : "Your allies, the $TRIBE0 and the $TRIBE1, have elected to send $NUM0 tribute each instead of "
			                       "military aid.";
		replace_all(notice_, "$TRIBE0", tribe_name(g, b.allied_punks[0]));
		if (punks == 2) replace_all(notice_, "$TRIBE1", tribe_name(g, b.allied_punks[1]));
		replace_all(notice_, "$NUM0", std::to_string(b.ally_tribute));
	}
	// The sides: the player, and the first opponent slot (or the style's enemy_override leader, whose cards, allies and
	// reinforcements stay hidden).
	const CtwBattleStyle* st = ctw_battle_style(g);
	int override_slot = -1;
	if (st && st->enemy_override >= 1 && st->enemy_override <= 7 && size_t(st->enemy_override) < b.players.size())
		override_slot = st->enemy_override;
	const int opp_slot = override_slot >= 0 ? override_slot : 1;
	const int P = g.player_tribe;
	const int O = size_t(opp_slot) < b.players.size() ? b.players[size_t(opp_slot)].tribe : -1;
	showOpp_ = override_slot < 0;
	auto side = [&](Side& s, int t, const CtwBattlePlayer* q) {
		s = Side();
		if (q && q->barbarian) s.name = tribe_name(g, t);
		else if (t >= 0) s.name = tribe_name(g, t) + " (" + g.leaders[size_t(t)].name + ")";
		if (t < 0) return;
		const CtwLeader& L = g.leaders[size_t(t)];
		for (size_t i = 0; i < L.bonus_cards.size() && i < L.bonus_cards_selected.size(); ++i)
			if (L.bonus_cards_selected[i]) s.cards.push_back(g.card_name(L.bonus_cards[i], true));
	};
	side(player_, P, b.players.empty() ? nullptr : &b.players[0]);
	side(opp_, O, size_t(opp_slot) < b.players.size() ? &b.players[size_t(opp_slot)] : nullptr);
	if (!showOpp_) opp_.cards.clear();
	// The allies, unless the opponent is a barbarian: the other slots on the player's team, and (without an override)
	// those on the opponent's.
	const bool barbarian_opp = size_t(opp_slot) < b.players.size() && b.players[size_t(opp_slot)].barbarian;
	if (!barbarian_opp)
		for (size_t k = 1; k < b.players.size(); ++k) {
			const CtwBattlePlayer& q = b.players[k];
			if (q.barbarian) continue;
			if (q.team == b.players[0].team) player_.allies.push_back(tribe_name(g, q.tribe));
			else if (k > 1 && showOpp_ && b.players.size() > 1 && q.team == b.players[1].team && int(k) != opp_slot)
				opp_.allies.push_back(tribe_name(g, q.tribe));
		}
	// The reinforcements: each army by the side of its leader.
	for (const CtwReinforcement& r : g.reinforcements) {
		const int t = r.who >= 0 && size_t(r.who) < b.players.size() ? b.players[size_t(r.who)].tribe : -1;
		if (t == P) player_.reinforcements++;
		else if (showOpp_) opp_.reinforcements++;
	}
	// init @785470: the small window (CONQUESTSTARTWINSM) when there is nothing for the sides.
	small_ = player_.cards.empty() && opp_.cards.empty() && player_.reinforcements == 0 && opp_.reinforcements == 0 &&
	         player_.allies.empty() && opp_.allies.empty();
	title_ = st ? st->title : std::string();
	description_ = st ? st->description : std::string();
	info_ = g.battle_info_text;
	open_ = true;
}

// Game::run @584590, after ConquestStartWin.
void CtwBattleWin::showBattlePointer(CtwGame& g, const Game& game, int local) {
	if (local < 0 || local >= kNumLeaders) return;
	const ObjectList& list = game.objects[size_t(local)];
	auto find = [&](auto pred) -> const Unit* {
		for (int32_t o = 0; o < list.unit_mark; ++o) {
			const Unit* u = game.unit(local, o);
			if (u && u->alive() && pred(*u)) return u;
		}
		return nullptr;
	};
	const Unit* u = nullptr;
	std::string text;
	if (!(g.help_pointers_shown & (1u << 18))) {
		u = g.hero_type >= 0 ? find([&](const Unit& x) { return x.type == g.hero_type; }) : nullptr;
		if (!u) return;
		g.help_pointers_shown |= 1u << 18;
		text = loc ? loc(0x689c, std::string()) : std::string();
		const std::string name = u->ptype ? ron::sim::to_utf8(u->ptype->display_name) : std::string();
		replace_all(text, "$COMMANDER0", name);
	} else if (!(g.help_pointers_shown & (1u << 16))) {
		// The special generals of the bonus cards (Parmenio 0x168 ... Porus 0x16f, 0x173, 0x174, 0x177).
		static const int32_t kGenerals[] = {0x168, 0x169, 0x16a, 0x16b, 0x16c, 0x16d, 0x16f, 0x173, 0x174, 0x177};
		u = find([&](const Unit& x) {
			return std::any_of(std::begin(kGenerals), std::end(kGenerals), [&](int32_t t) { return unit_is(game, x, t, true); });
		});
		if (!u) return;
		g.help_pointers_shown |= 1u << 16;
		text = loc ? loc(0x68b0, std::string()) : std::string();
	} else {
		return;
	}
	if (!prefs::get_int("opt.show_hints", 1) || text.empty()) return;  // PointerWin::exec: "Show Hints"
	pointer_ = true;
	pointerText_ = text;
	pointerWho_ = local, pointerO_ = u->o;
	pointerX_ = float(u->x), pointerY_ = float(u->y);
	game_ = &game;
}

void CtwBattleWin::drawSide(ron::gfx::UiRenderer& ui, const Side& s, const std::string& cards_title, int x, int y, int w) {
	const int f = ui.font(14, -1), fb = ui.font(18, -1), fs = ui.font(12, -1);
	for (const std::string& l : wrap(ui, fb, s.name, w)) {  // a long leader's name on two lines
		ui.text(fb, l, float(x), float(y), argb(255, 240, 215, 140), kBlack);
		y += 22;
	}
	y += 12;
	const std::string reinf = loc ? loc(0x3084, "Reinforcements: $NUM0") : "Reinforcements: $NUM0";
	std::string r = reinf;
	replace_all(r, "$NUM0", std::to_string(s.reinforcements));
	ui.text(f, r, float(x), float(y), kWhite, kBlack);
	y += 26;
	std::string a = loc ? loc(0x3098, "Allies: $NUM0") : "Allies: $NUM0";
	replace_all(a, "$NUM0", std::to_string(s.allies.size()));
	ui.text(f, a, float(x), float(y), kWhite, kBlack);
	y += 20;
	for (const std::string& n : s.allies) {
		ui.text(fs, "  " + n, float(x), float(y), argb(255, 220, 220, 210), kBlack);
		y += 16;
	}
	y = std::max(y + 14, y);
	ui.text(f, cards_title, float(x), float(y), argb(255, 230, 210, 150), kBlack);
	y += 22;
	for (const std::string& c : s.cards) {
		for (const std::string& l : wrap(ui, fs, c, w)) {
			ui.text(fs, l, float(x + 8), float(y), kWhite, kBlack);
			y += 16;
		}
	}
}

void CtwBattleWin::drawObjectives(ron::gfx::UiRenderer& ui, int ui_w, int ui_h) {
	const int f = ui.font(14, -1), fb = ui.font(18, -1), fs = ui.font(12, -1);
	const ron::FontMetrics* m = ui.font_metrics(f);
	const int lh = m ? m->line_height : 16;
	ui.next_window();
	ui.fill(0, 0, float(ui_w), float(ui_h), argb(140, 0, 0, 0));
	ui.next_layer();
	if (!notice_.empty()) {  // the allies' tribute (a Popup before the window)
		const int w = 460;
		const std::vector<std::string> lines = wrap(ui, f, notice_, w - 40);
		const int h = 40 + int(lines.size()) * lh + 60;
		const int x = (ui_w - w) / 2, y = (ui_h - h) / 2;
		ui.fill(float(x), float(y), float(w), float(h), argb(245, 44, 38, 30));
		ui.frame(float(x), float(y), float(w), float(h), argb(255, 200, 170, 100));
		ui.next_layer();
		int ty = y + 20;
		for (const std::string& l : lines) {
			ui.text(f, l, float(x + 20), float(ty), kWhite, kBlack);
			ty += lh;
		}
		noticeBtn_ = {x + w / 2 - 60, x + w / 2 + 60, y + h - 44, y + h - 14};
		button(ui, f, noticeBtn_, "OK", pressed_ == 2);
		ui.next_layer();
		return;
	}
	// CONQUESTSTARTWIN 945 x 678 (CONQUESTSTARTWINSM 500 x 500), kept on the screen.
	const int w = std::min(small_ ? 500 : 945, ui_w - 20), h = std::min(small_ ? 500 : 678, ui_h - 20);
	const int x = (ui_w - w) / 2, y = (ui_h - h) / 2;
	ui.fill(float(x), float(y), float(w), float(h), argb(248, 34, 30, 26));
	ui.frame(float(x), float(y), float(w), float(h), argb(255, 200, 170, 100));
	ui.frame(float(x + 3), float(y + 3), float(w - 6), float(h - 6), argb(255, 120, 100, 60));
	ui.next_layer();
	const std::string head = tr ? tr("Battle Objectives") : "Battle Objectives";
	ui.text_centered(fb, head, {x, x + w, y + 12, y + 40}, argb(255, 240, 215, 140), kBlack);
	// The description box in the middle (desc 341 wide): the style's title and description, or the advice.
	const int dw = small_ ? w - 80 : 341;
	const int dx = x + (w - dw) / 2, dy = y + 55, dh = small_ ? h - 160 : 351;
	ui.fill(float(dx), float(dy), float(dw), float(dh), argb(255, 24, 22, 20));
	ui.frame(float(dx), float(dy), float(dw), float(dh), argb(255, 120, 100, 60));
	ui.next_layer();
	int ty = dy + 12;
	if (infoText_ == 0) {
		if (!title_.empty()) {
			ui.text_centered(f, title_, {dx, dx + dw, ty, ty + lh}, argb(255, 240, 215, 140), kBlack);
			ty += lh * 3 / 2;
		}
		for (const std::string& l : wrap(ui, f, description_, dw - 24)) {
			if (ty > dy + dh - lh) break;
			ui.text(f, l, float(dx + 12), float(ty), kWhite, kBlack);
			ty += lh;
		}
	} else {
		for (const std::string& l : wrap(ui, f, info_, dw - 24)) {
			if (ty > dy + dh - lh) break;
			ui.text(f, l, float(dx + 12), float(ty), kWhite, kBlack);
			ty += lh;
		}
	}
	// More Info / Introduction (the advice exists only with a battle script's battle_override).
	infoBtn_ = {0, 0, 0, 0};
	if (!info_.empty()) {
		infoBtn_ = {dx + dw / 2 - 78, dx + dw / 2 + 77, dy + dh + 8, dy + dh + 32};
		const std::string l = infoText_ == 0 ? (tr ? tr("More Info") : "More Info") : (tr ? tr("Introduction") : "Introduction");
		button(ui, fs, infoBtn_, l, pressed_ == 1);
	}
	if (!small_) {
		const int sw = 237;
		drawSide(ui, player_, loc ? loc(0x30c0, "Your Bonus Cards Played") : "Your Bonus Cards Played", x + 53, y + 79, sw);
		if (showOpp_)
			drawSide(ui, opp_, loc ? loc(0x30d4, "Enemy's Bonus Cards Played") : "Enemy's Bonus Cards Played",
			         x + w - 53 - sw, y + 79, sw);
		if (player_.cards.empty() && opp_.cards.empty()) {
			const std::string hint = loc ? loc(0x30ac, std::string()) : std::string();
			int hy = y + h - 130;
			for (const std::string& l : wrap(ui, fs, hint, w - 120)) {
				ui.text_centered(fs, l, {x, x + w, hy, hy + 16}, argb(255, 220, 220, 210), kBlack);
				hy += 16;
			}
		}
	}
	ui.next_layer();
	// close: "Begin" at the start, "Close" (0x3070) when reopened; 215 x 32, 50 from the bottom.
	closeBtn_ = {x + w / 2 - 107, x + w / 2 + 108, y + h - 50 - 32, y + h - 50};
	const std::string label = reopened_ ? (loc ? loc(0x3070, "Close") : "Close") : (tr ? tr("Begin") : "Begin");
	button(ui, f, closeBtn_, label, pressed_ == 0);
	ui.next_layer();
}

// PointerWin over the battle map: the bubble beside the unit, an arrow to it; the unit is followed while it lives.
void CtwBattleWin::drawPointer(ron::gfx::UiRenderer& ui, int ui_w, int ui_h,
                               const std::function<bool(float wx, float wy, float& x, float& y)>& project) {
	if (game_) {
		const Unit* u = game_->unit(pointerWho_, pointerO_);
		if (u && u->alive()) pointerX_ = float(u->x), pointerY_ = float(u->y);
	}
	float tx = -1, ty = -1;
	if (!project || !project(pointerX_, pointerY_, tx, ty)) tx = ty = -1;
	const int f = ui.font(14, -1), fs = ui.font(10, -1);
	const ron::FontMetrics* m = ui.font_metrics(f);
	const int lh = m ? m->line_height : 16;
	const int w = 310, pad = 13;
	const std::vector<std::string> lines = wrap(ui, f, pointerText_, w - 2 * pad - 20);
	const int h = pad * 2 + int(lines.size()) * lh + 22;
	int x = tx < 0 ? (ui_w - w) / 2 : int(tx) + 46, y = ty < 0 ? ui_h / 3 : int(ty) - h - 47;
	if (tx >= 0 && x + w > ui_w - 4) x = int(tx) - 46 - w;
	if (y < 4) y = ty < 0 ? 4 : int(ty) + 47;
	x = std::clamp(x, 4, std::max(4, ui_w - w - 4)), y = std::clamp(y, 4, std::max(4, ui_h - h - 4));
	ui.next_window();
	if (tx >= 0) {
		const float ax = float(std::clamp(int(tx), x, x + w)), ay = float(std::clamp(int(ty), y, y + h));
		const float d = std::hypot(tx - ax, ty - ay);
		for (float s = 0; s < d; s += 3) {
			const float k = s / std::max(1.0f, d);
			ui.fill(ax + (tx - ax) * k - 2, ay + (ty - ay) * k - 2, 4, 4, argb(255, 255, 230, 120));
		}
	}
	ui.fill(float(x), float(y), float(w), float(h), argb(240, 44, 38, 30));
	ui.frame(float(x), float(y), float(w), float(h), argb(255, 200, 170, 100));
	ui.next_layer();
	pointerRect_ = {x, x + w, y, y + h};
	int ly = y + pad;
	for (const std::string& l : lines) {
		ui.text(f, l, float(x + pad), float(ly), kWhite, kBlack);
		ly += lh;
	}
	pointerClose_ = {x + w - 23, x + w - 5, y + 5, y + 23};
	ui.fill(float(pointerClose_.l), float(pointerClose_.t), 18, 18, argb(255, 90, 70, 40));
	ui.text_centered(f, "x", pointerClose_, kWhite, kBlack);
	pointerCheck_ = {x + pad, x + pad + 150, y + h - pad - 12, y + h - pad};
	ui.frame(float(pointerCheck_.l), float(pointerCheck_.t + 1), 10, 9, kWhite);
	if (prefs::get_int("opt.show_hints", 1)) ui.fill(float(pointerCheck_.l + 2), float(pointerCheck_.t + 3), 6, 5, kWhite);
	ui.text(fs, tr ? tr("Show Hints") : "Show Hints", float(pointerCheck_.l + 16), float(pointerCheck_.t), kWhite, kBlack);
	ui.next_layer();
}

void CtwBattleWin::draw(ron::gfx::UiRenderer& ui, int ui_w, int ui_h,
                        const std::function<bool(float wx, float wy, float& x, float& y)>& project) {
	if (open_) drawObjectives(ui, ui_w, ui_h);
	else if (pointer_) drawPointer(ui, ui_w, ui_h, project);
}

bool CtwBattleWin::mouse(int x, int y, bool up) {
	if (open_) {
		int hit = -1;
		if (!notice_.empty()) hit = noticeBtn_.contains(x, y) ? 2 : -1;
		else if (closeBtn_.contains(x, y)) hit = 0;
		else if (infoBtn_.w() > 0 && infoBtn_.contains(x, y)) hit = 1;
		if (!up) {
			pressed_ = hit;
		} else {
			if (hit >= 0 && hit == pressed_) {
				if (hit == 2) notice_.clear();
				else if (hit == 1) infoText_ = infoText_ ? 0 : 1;
				else open_ = false;
			}
			pressed_ = -1;
		}
		return true;
	}
	if (pointer_ && pointerRect_.contains(x, y)) {
		if (up && pointerClose_.contains(x, y)) pointer_ = false;
		else if (up && pointerCheck_.contains(x, y)) prefs::set_int("opt.show_hints", prefs::get_int("opt.show_hints", 1) ? 0 : 1);
		return true;
	}
	return false;
}

bool CtwBattleWin::key(int keyCode) {
	if (!open_ || (keyCode != 36 && keyCode != 53)) return false;  // Return / Esc
	if (!notice_.empty()) notice_.clear();
	else open_ = false;
	return true;
}
