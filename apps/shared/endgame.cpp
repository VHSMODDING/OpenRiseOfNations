// The game-over window (EndGameWin, interface.xml ENDGAMEWIN "endgamewin" 248 x 308, ENDGAMEWINRANKED for ranked
// games; endgamewin.cpp). EndGameWin::exec @83bcc0 picks the mode once: 0 victory (the local leader not defeated:
// its victory_type / instant flag, and the defeat type of the losers), 1 defeat (its defeat_type / instant flag and
// the winners' victory type), 2 Armageddon (the nukes used reached Game::get_armageddon). on_redraw @83b160: the
// scroll behind the window, banner + trophy + title ("VICTORY!" / "DEFEAT!" / "ARMAGEDDON!", font 18), the message
// (get_type_string @83a420, font 14, wrapped and centred in message_*), then "Game Time: " and "Your Score: " boxes
// (black, small_border). Buttons (on_button_clicked @83ac70, on_key_click @83ac10): examine_map (Esc) closes the
// window, achievements opens the game statistics (AchieveWin), view_playback (update_visibility @83abb0: enabled with the record_games pref, outside a
// campaign battle and a playback; CommandManager::issue_quit(play, 1) ends the game and plays its recording back), quit (Enter) logs 0xd0ac "EndGameWin ended via quit button." and leaves the game.
#include "game.hpp"

#include "assets/strings.hpp"
#include "sim/ai.hpp"
#include "sim/objects.hpp"

namespace {

const ron::XmlElement* endgame_window(const ron::IfaceLayout& layout, bool ranked) {
	for (const ron::XmlElement& c : layout.root().children) {
		if (ron::iface_tag_is(c, ranked ? "ENDGAMEWINRANKED" : "ENDGAMEWIN")) return &c;
	}
	return nullptr;
}

const char* const kEndButtons[4] = {"examine_map", "achievements", "view_playback", "quit"};

}  // namespace

// EndGameWin::exec: the mode and the victory / defeat types, read once when the window opens.
void MapRenderer::openEndGame() {
	namespace sim = ron::sim;
	_egMode = 2, _egVictory = 0, _egDefeat = -1, _egInstantV = _egInstantD = false, _egTeam = false;
	const int me = localPlayer();
	if (_game && me >= 0 && me < 8) {
		const sim::Game& g = *_game;
		if (g.armageddon < sim::get_armageddon(g)) {
			const sim::Leader& L = g.leaders[size_t(me)];
			if (!(L.flags & sim::leaderflag::kDefeated)) {
				_egMode = 0;
				_egVictory = L.victory_type;
				_egInstantV = (L.flags2 & sim::leaderflag2::kVictoryFlag) != 0;
				_egTeam = sim::num_team_members(g, me, 0) > 1;
				// The defeat type of the losers (resign / disconnect 6 / 7 only if no other type was seen).
				int t = -1;
				for (int i = 0; i < 8; i++) {
					const sim::Leader& D = g.leaders[size_t(i)];
					if ((D.flags & 0x41) != 0x41) continue;
					if ((D.defeat_type == 6 || D.defeat_type == 7) && t != -1) continue;
					if (D.flags2 & sim::leaderflag2::kDefeatFlag) _egInstantD = true;
					if (t != -1 && t != 6 && t != 7) {
						_egDefeat = 0;
						break;
					}
					t = D.defeat_type;
					_egDefeat = t;
				}
			} else {
				_egMode = 1;
				_egDefeat = L.defeat_type;
				_egInstantD = (L.flags2 & sim::leaderflag2::kDefeatFlag) != 0;
				for (int i = 0; i < 8; i++) {
					const sim::Leader& V = g.leaders[size_t(i)];
					if ((V.flags & 0x21) != 0x21) continue;
					_egVictory = V.victory_type;
					_egInstantV = (V.flags2 & sim::leaderflag2::kVictoryFlag) != 0;
					_egTeam = sim::num_team_members(g, i, 0) > 1;
				}
			}
		}
	}
	_gameMenu = 2;
	_gmHover = -1, _gmPress = -1;
	_pressing = _boxing = _hudPress = _rightPress = false;
}

// EndGameWin::get_type_string @83a420 (loc_str_array offsets).
std::string MapRenderer::endGameText() {
	const ron::StringTables& L = locStrings();
	auto s = [&](uint32_t off) { return L.translated_at_offset(off); };
	const bool ctw = _game && _game->ctw;
	const bool scripted = _game && (_game->scripted_rules || _game->ctw);
	if (scripted && !(ctw && _egDefeat == 10)) {
		if (const ron::sim::ScriptPresentation* p = pres()) {
			if (_egMode == 0 && !p->victory_message.empty()) return p->victory_message;
			if (_egMode == 1 && !p->defeat_message.empty()) return p->defeat_message;
		}
	}
	const int teams = _game ? _game->info.num_sides : 2;
	const int players = _game ? _game->info.num_players : 2;
	const bool time_defend = _game && _game->info.team_style == 3;
	const int v = _egVictory, d = _egDefeat;
	if (!_egTeam) {
		if (_egMode == 0) {
			switch (v) {
				case 0:
					switch (d) {
						case 0: return s(0x5aa0);
						case 1: case 2: return s(_egInstantD ? 0x5ab4 : 0x5ac8);
						case 3: return s(0x5adc);
						case 4: return s(0x5af0);
						case 6: return s(players == 2 ? 0x5b04 : 0x5794);
						case 7: return s(players == 2 ? 0x5b18 : 0x5b2c);
						default: return s(0x5b40);
					}
				case 1: return s(_egInstantV ? 0x5b54 : 0x5b68);
				case 2: return s(_egInstantV ? 0x5b7c : 0x5b90);
				case 3: return s(0x5ba4);
				case 4: return s(0x5bb8);
				case 5: return s(0x5bcc);
				case 6: return s(time_defend ? 0x585c : 0x5be0);
				default: return {};
			}
		}
		if (_egMode == 1) {
			if (ctw) return s(d == 10 ? 0x5924 : 0x5884);
			switch (v) {
				case 0:
					switch (d) {
						case 0: return s(0x5898);
						case 1: case 2: return s(_egInstantD ? 0x58ac : 0x58c0);
						case 3: return s(0x58d4);
						case 4: return s(0x5bf4);
						case 6: return s(0x58fc);
						case 9: return s(0x5c08);
						default: return s(0x5938);
					}
				case 1: return s(_egInstantV ? 0x5c1c : 0x5c30);
				case 2: return s(_egInstantV ? 0x5c44 : 0x5c58);
				case 3: return s(0x5c6c);
				case 4: return s(0x5c80);
				case 5: return s(0x5c94);
				case 6: return s(time_defend ? 0x5a64 : 0x5ca8);
				default: return {};
			}
		}
	} else {
		if (_egMode == 0) {
			switch (v) {
				case 0:
					switch (d) {
						case 0: return s(0x5730);
						case 1: case 2: return s(_egInstantD ? 0x5744 : 0x5758);
						case 3: return s(0x576c);
						case 4: return s(0x5780);
						case 6: return s(0x5794);
						case 7: return s(0x57a8);
						default: return s(0x57bc);
					}
				case 1: return s(_egInstantV ? 0x57d0 : 0x57e4);
				case 2: return s(_egInstantV ? 0x57f8 : 0x580c);
				case 3: return s(0x5820);
				case 4: return s(0x5834);
				case 5: return s(0x5848);
				case 6: return s(time_defend ? 0x585c : 0x5870);
				default: return {};
			}
		}
		if (_egMode == 1) {
			if (ctw) return s(0x5884);
			const bool two = teams < 3;
			switch (v) {
				case 0:
					switch (d) {
						case 0: return s(0x5898);
						case 1: case 2: return s(_egInstantD ? 0x58ac : 0x58c0);
						case 3: return s(0x58d4);
						case 4: return s(0x58e8);
						case 6: case 7: return s(0x58fc);
						case 9: return s(0x5910);
						case 10: return s(0x5924);
						default: return s(0x5938);
					}
				case 1: return s(two ? (_egInstantV ? 0x5974 : 0x5988) : (_egInstantV ? 0x594c : 0x5960));
				case 2: return s(two ? (_egInstantV ? 0x59c4 : 0x59d8) : (_egInstantV ? 0x599c : 0x59b0));
				case 3: return s(two ? 0x5a00 : 0x59ec);
				case 4: return s(two ? 0x5a28 : 0x5a14);
				case 5: return s(two ? 0x5a50 : 0x5a3c);
				case 6: return s(time_defend ? 0x5a64 : 0x5a78);
				default: return {};
			}
		}
	}
	return s(0x5a8c);  // "All players lose!"
}

// EndGameWin::on_redraw + on_button_redraw.
void MapRenderer::drawEndGame() {
	const ron::XmlElement* w = _layout ? endgame_window(*_layout, false) : nullptr;
	if (!w) return;
	const ron::StringTables& L = locStrings();
	const int W = w->get_int("width"), H = w->get_int("height");
	const int x0 = (_uiW - W) / 2, y0 = (_uiH - H) / 2;
	auto R = [&](const char* tag, const std::string& name) {
		ron::IfaceRect r;
		ron::iface_find_rect(*w, tag, name, W, H, r);
		return r.offset(x0, y0);
	};
	_ui.next_window();
	if (const ron::XmlElement* rm = _layout->find("IFACERENDERMANAGER"))
		_ui.scroll(*rm, {x0 - 8, x0 + W + 8, y0 - 4, y0 + H + 4}, 0xFF000000);  // scroll_pad 8 / 4
	_ui.next_layer();
	const int tf = _ui.font(18, 1), mf = _ui.font(14, 1);
	auto piece = [&](const std::string& tex, const char* rect) {
		const ron::IfacePiece p = ron::iface_find_piece(*w, tex);
		const ron::IfaceRect r = R("IFACERECT", rect);
		if (p.valid()) _ui.add(p, float(r.l), float(r.t), float(r.w()), float(r.h()));
	};
	static const char* const kind[3] = {"victory", "defeat", "arma"};
	const std::string k = kind[std::clamp(_egMode, 0, 2)];
	piece(_egMode == 0 ? "banner_victory" : "banner_defeat", "banner");
	piece("trophy_" + k, ("trophy_" + k).c_str());
	_ui.next_layer();
	static const uint32_t titles[3] = {0x5cbc, 0x5cd0, 0x5ce4};
	_ui.text_centered(tf, L.translated_at_offset(titles[std::clamp(_egMode, 0, 2)]), R("IFACERECT", "title_" + k), 0xFFFFFFFF, 0xFF000000);
	if (_egMode != 2) {
		// Buffer::wrap_cent: word-wrapped, each line centred, the block centred vertically.
		const ron::IfaceRect mr = R("IFACERECT", "message_" + k);
		const ron::FontMetrics* fm = _ui.font_metrics(mf);
		const int lh = fm ? fm->line_height : 16;
		std::vector<std::string> lines;
		std::string line, word;
		const std::string text = endGameText();
		auto flush = [&]() {
			if (word.empty()) return;
			const std::string cand = line.empty() ? word : line + " " + word;
			if (!line.empty() && _ui.text_width(mf, cand) > mr.w()) lines.push_back(line), line = word;
			else line = cand;
			word.clear();
		};
		for (char ch : text) {
			if (ch == ' ') flush();
			else word += ch;
		}
		flush();
		if (!line.empty()) lines.push_back(line);
		int y = mr.t + (mr.h() - int(lines.size()) * lh) / 2;
		for (const std::string& l : lines) {
			_ui.text_centered(mf, l, {mr.l, mr.r, y, y + lh}, 0xFFFFFFFF, 0xFF000000);
			y += lh;
		}
	}
	_ui.next_layer();
	const ron::IfaceBorder small = ron::iface_find_border(*w, "small_border");
	auto box = [&](const char* rect, const std::string& label, const std::string& value) {
		const ron::IfaceRect r = R("IFACERECT", rect);
		_ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), 0xFF000000);
		_ui.next_layer();
		_ui.border(small, r);
		_ui.next_layer();
		_ui.text_centered(mf, value, r, 0xFFFFFFFF, 0xFF000000);
		const int lw = _ui.text_width(mf, label);
		_ui.text_centered(mf, label, {r.l - lw, r.l, r.t, r.b}, 0xFFFFFFFF, 0xFF000000);  // write_right ending at r.l
	};
	const int frames = _game ? _game->frame : 0, secs = frames / 15;
	char clock[32];
	std::snprintf(clock, sizeof clock, "%d:%02d:%02d", secs / 3600, (secs / 60) % 60, secs % 60);
	const int me = localPlayer();
	const int score = _game && me >= 0 && me < 8 ? _game->leaders[size_t(me)].score : 0;
	box("time", L.translated_at_offset(0x5d34), clock);
	box("score", L.translated_at_offset(0x5d48), std::to_string(score));
	// The buttons (expanders butnormal / buthighlight / butdown, font 14; pressed text shifted by 2).
	const std::vector<GmItem> items = gameMenuItems();
	for (size_t i = 0; i < items.size() && i < 4; i++) {
		const ron::IfaceRect r = R("BUTTON", kEndButtons[i]);
		_gmRects.push_back(r);
		const bool enabled = items[i].id != 25 || playbackAvailable();
		const char* st = !enabled || _gmPress == int(i) ? "butdown" : _gmHover == int(i) ? "buthighlight" : "butnormal";
		ron::IfacePiece p[3];
		for (int j = 0; j < 3; j++) p[j] = ron::iface_find_piece(*w, std::string(st) + std::to_string(j));
		_ui.next_layer();
		if (p[0].valid()) _ui.expander(p[0], p[1], p[2], r);
		_ui.next_layer();
		const int d = _gmPress == int(i) ? 2 : 0;
		_ui.text_centered(mf, items[i].label, {r.l + d, r.r + d, r.t + d, r.b + d}, enabled ? 0xFFFFFFFF : 0xFF808080, 0xFF000000);
	}
}
