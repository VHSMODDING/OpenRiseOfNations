// The diplomacy window (IFaceDiplo, interface.xml DIPLOWIN "diplowin", 800 x 675, centred: IFaceDiploBase::init
// @00800fe0). One row per other active leader (IFaceDiplo::update_visibility @008004f0): the status button (status
// texture 0 allied, 1 peace, 2 war), the contact button (button_up_32 / button_down_32 expander, the flag in the
// leader's team colour, the name; "Computer" for an AI not yet met: on_button_redraw @007ffb50), the declare button
// (shown while allied or at peace), the nation ("Not Encountered" until met: draw_player_nation @007ff700) and the age
// icon (draw_player_age @007ff5c0). Status and declare both run Options::do_declare_war, which here issues DECLARE
// straight away (Leader::action_declare checks and pays the cost).
// The contact button opens the negotiation window (IFaceDiploNeg, DIPLOWIN/NEGOTIATE), drawn by drawDiploNeg.
// Chat: drawDiploChat (the STRINGBOX, the EDITBOX, Chat / Chat Ally / Chat All) and the chat_state column.
// The nubs: drawMiscPoints (GraphicWinXML::draw_points, achieve.cpp), on the main window and on the negotiation one.
#include "game.hpp"

#include "../shared/command_card.hpp"
#include "assets/strings.hpp"
#include "sim/ai.hpp"
#include "sim/production.hpp"
#include "platform.hpp"

namespace {

// An IFACETEX of the window, following ref="name" to the piece defined under that name.
ron::IfacePiece piece_of(const ron::XmlElement& win, const ron::XmlElement& e) {
	const std::string ref = ron::iface_attr(e, "ref");
	if (!ref.empty()) return ron::iface_find_piece(win, ref);
	return ron::iface_piece(e);
}

const ron::XmlElement* diplo_window(const ron::IfaceLayout& layout, const char* tag = "MAIN") {
	for (const ron::XmlElement& c : layout.root().children) {
		if (!ron::iface_tag_is(c, "DIPLOWIN")) continue;
		for (const ron::XmlElement& m : c.children) {
			if (ron::iface_tag_is(m, tag)) return &m;
		}
	}
	return nullptr;
}

// draw_basics of a DIPLOWIN window: back tiled, the misc borders, the misc_tile rules, the banner sprites.
void draw_frame(rg::UiRenderer& ui, const ron::XmlElement& w, int W, int H, int x0, int y0) {
	auto R = [&](const char* tag, const std::string& name, int nth = 0) {
		ron::IfaceRect r;
		ron::iface_find_rect(w, tag, name, W, H, r, nth);
		return r.offset(x0, y0);
	};
	ui.tile(ron::iface_find_piece(w, "back"), R("IFACERECT", "back"), 0xFFFFFFFF, rg::UiType::Normal);
	ui.next_layer();
	ron::IfaceBorder thin = ron::iface_find_border(w, "thin");
	for (const ron::XmlElement& c : w.children) {  // NEGOTIATE defines it inside its POSITIONING block
		if (ron::iface_tag_is(c, "POSITIONING") && !thin.slot[0].valid()) thin = ron::iface_find_border(c, "thin");
	}
	for (int i = 0; ; i++) {
		ron::IfaceRect r;
		if (!ron::iface_find_rect(w, "IFACERECT", "misc_border", W, H, r, i)) break;
		r.b = std::min(r.b, H), r.r = std::min(r.r, W);  // the chat box border, shifted by POSITIONING y=100, stays inside
		ui.border(thin, r.offset(x0, y0));
	}
	ui.next_layer();
	std::vector<ron::IfacePiece> tiles;
	for (const ron::XmlElement* e : ron::iface_children(w, "IFACETEX", "misc_tile")) tiles.push_back(piece_of(w, *e));
	for (const ron::XmlElement& c : w.children) {
		if (!ron::iface_tag_is(c, "POSITIONING")) continue;
		for (const ron::XmlElement* e : ron::iface_children(c, "IFACETEX", "misc_tile")) tiles.push_back(piece_of(w, *e));
	}
	for (size_t i = 0; i < tiles.size(); i++) {
		ron::IfaceRect r;
		if (!ron::iface_find_rect(w, "IFACERECT", "misc_tile", W, H, r, int(i))) break;
		ui.tile(tiles[i], r.offset(x0, y0));
	}
	for (const ron::XmlElement& c : w.children) {
		if (!ron::iface_tag_is(c, "IFACESPRITE")) continue;
		for (const ron::XmlElement& t : c.children) {
			if (ron::iface_tag_is(t, "IFACETEX")) ui.add(piece_of(w, t), float(x0 + c.get_int("x")), float(y0 + c.get_int("y")));
		}
	}
	ui.next_layer();
}

}  // namespace

bool MapRenderer::diploRowShown(int who) {
	const int me = localPlayer();
	if (!_game || who == me || who < 0 || who >= 8 || size_t(who) >= _game->leaders.size()) return false;
	return (_game->leaders[size_t(who)].flags & 1) != 0;
}

void MapRenderer::openDiplo() {
	if (!_uiReady || !_layout || !diplo_window(*_layout)) return;
	_diploOn = true;
	_diploPress = -1;
	_pressing = _boxing = _hudPress = _rightPress = false;
}

void MapRenderer::drawDiplo() {
	_diploHits.clear();
	if (_diploPending && _uiReady) {
		_diploPending = false;
		openDiplo();
		if (const char* t = std::getenv("RON_DIPLO_WHOM")) _diploWhom = std::atoi(t);  // test: open the negotiation
		// test (snapshots only, outside the command stream): RON_DIPLO_DEAL=GOOD:N,... puts N of GOOD on the table
		// (N < 0 a demand), T:n the treaty, A:who a joint attack, Y / Z our / their agree flag.
		if (const char* t = std::getenv("RON_DIPLO_DEAL"); t && _diploWhom >= 0 && _diploWhom < 8) {
			const int me = localPlayer();
			auto& d = _game->leaders[size_t(me)].dip[size_t(_diploWhom)];
			for (const char* c = t; *c;) {
				int a = 0, n = 0;
				if (*c == 'T' && std::sscanf(c, "T:%d", &n) == 1) d.treaty = n;
				else if (*c == 'A' && std::sscanf(c, "A:%d", &n) == 1 && n >= 0 && n < 8) d.attacks[size_t(n)] = 1;
				else if (*c == 'Y') d.agree = 1;
				else if (*c == 'Z') _game->leaders[size_t(_diploWhom)].dip[size_t(me)].agree = 1;
				else if (std::sscanf(c, "%d:%d", &a, &n) == 2 && a >= 0 && a < 6) d.offers[size_t(a)] = n;
				while (*c && *c != ',') c++;
				if (*c == ',') c++;
			}
		}
	}
	if (!_diploOn || !_layout || !_game) return;
	const int W = 800, H = 675;
	const int x0 = (_uiW - W) / 2, y0 = std::max(0, (_uiH - H) / 2);
	if (_diploWhom >= 0) {
		const ron::XmlElement* np = diplo_window(*_layout, "NEGOTIATE");
		if (!np || !diploRowShown(_diploWhom)) {
			_diploWhom = -1;
		} else {
			_ui.next_window();
			_ui.fill(0, 0, float(_uiW), float(_uiH), rg::argb(90, 0, 0, 0), rg::UiType::ColorBlend);
			_ui.next_layer();
			draw_frame(_ui, *np, W, H, x0, y0);
			_ui.next_layer();
			drawMiscPoints(*np, x0, y0, W, H);
			drawDiploNeg(*np, x0, y0);
			return;
		}
	}
	const ron::XmlElement* wp = diplo_window(*_layout);
	if (!wp) return;
	const ron::XmlElement& w = *wp;
	auto R = [&](const char* tag, const std::string& name, int nth = 0) {
		ron::IfaceRect r;
		ron::iface_find_rect(w, tag, name, W, H, r, nth);
		return r.offset(x0, y0);
	};
	_ui.next_window();
	_ui.fill(0, 0, float(_uiW), float(_uiH), rg::argb(90, 0, 0, 0), rg::UiType::ColorBlend);
	_ui.next_layer();
	// draw_basics: back tiled, the misc borders, the banner sprites, the misc_tile rules.
	_ui.tile(ron::iface_find_piece(w, "back"), R("IFACERECT", "back"), 0xFFFFFFFF, rg::UiType::Normal);
	_ui.fill(float(R("IFACERECT", "player_title").l), float(R("IFACERECT", "player_title").t), float(R("IFACERECT", "player_title").w()),
	         float(R("IFACERECT", "player_title").h()), 0xFF000000, rg::UiType::Normal);  // on_redraw: player_title in BLACK
	_ui.next_layer();
	{
		const ron::IfaceBorder thin = ron::iface_find_border(w, "thin");
		for (int i = 0; i < 3; i++) _ui.border(thin, R("IFACERECT", "misc_border", i));
	}
	_ui.next_layer();
	{
		std::vector<ron::IfacePiece> tiles;
		for (const ron::XmlElement* e : ron::iface_children(w, "IFACETEX", "misc_tile")) tiles.push_back(piece_of(w, *e));
		for (const ron::XmlElement& c : w.children) {  // the ones inside the POSITIONING block
			if (!ron::iface_tag_is(c, "POSITIONING")) continue;
			for (const ron::XmlElement* e : ron::iface_children(c, "IFACETEX", "misc_tile")) tiles.push_back(piece_of(w, *e));
		}
		for (size_t i = 0; i < tiles.size(); i++) {
			ron::IfaceRect r;
			if (!ron::iface_find_rect(w, "IFACERECT", "misc_tile", W, H, r, int(i))) break;
			_ui.tile(tiles[i], r.offset(x0, y0));
		}
	}
	for (const ron::XmlElement& c : w.children) {
		if (!ron::iface_tag_is(c, "IFACESPRITE")) continue;
		for (const ron::XmlElement& t : c.children) {
			if (ron::iface_tag_is(t, "IFACETEX")) _ui.add(piece_of(w, t), float(x0 + c.get_int("x")), float(y0 + c.get_int("y")));
		}
	}
	_ui.next_layer();
	drawMiscPoints(w, x0, y0, W, H);
	_ui.next_layer();
	const ron::StringTables& loc = locStrings();
	const int f14 = _ui.font(14, -1);
	const uint32_t titleCol = rg::argb(255, 220, 220, 220);
	const std::pair<const char*, uint32_t> titles[5] = {{"status_title", 0x8958}, {"contact_title", 0x896c}, {"declare_title", 0x8980},
	                                                    {"nation_title", 0x8994}, {"age_title", 0x89a8}};
	for (const auto& [name, off] : titles) _ui.text_centered(f14, loc.translated_at_offset(off), R("IFACERECT", name), titleCol, 0xFF000000);

	const int me = localPlayer();
	const ron::sim::Leader& M = _game->leaders[size_t(me)];
	int row = 0;
	for (int who = 0; who < 8 && row < 7; who++) {
		if (!diploRowShown(who)) continue;
		const ron::sim::Leader& L = _game->leaders[size_t(who)];
		const bool met = (M.treaty(who) & 1) != 0 && (M.treaty(who) & 4) == 0;
		const bool ally = ron::sim::is_ally(*_game, me, who), war = ron::sim::is_enemy(*_game, me, who);
		const int status = ally ? 0 : war ? 2 : 1;
		const bool out = (L.flags & 2) == 0;  // flag 2 = alive (va); a defeated leader is shown greyed, without buttons
		_ui.next_layer();
		// Status.
		const ron::IfaceRect rs = R("BUTTON", "status", row);
		const bool statusOn = met && !out;
		const uint32_t dim = statusOn ? 0xFFFFFFFF : rg::argb(255, 128, 128, 128);
		_ui.add(ron::iface_find_piece(w, "status", status), float(rs.l), float(rs.t), float(rs.w()), float(rs.h()), dim);
		if (statusOn) _diploHits.push_back({rs, row * 4 + 0, who});
		// Contact.
		const ron::IfaceRect rw = R("BUTTON", "who", row);
		const bool down = _diploPress == row * 4 + 1;
		const char* exp = down ? "button_down_32" : "button_up_32";
		_ui.expander(ron::iface_find_piece(w, exp, 0), ron::iface_find_piece(w, exp, 1), ron::iface_find_piece(w, exp, 2), rw);
		_ui.next_layer();
		const uint8_t* tc = kUnitTeamColors[std::clamp(L.color, 0, 8)];
		uint32_t team = rg::argb(255, tc[0], tc[1], tc[2]);
		if (!met || out) team = rg::argb(255, uint8_t(tc[0] * 0.4f), uint8_t(tc[1] * 0.4f), uint8_t(tc[2] * 0.4f));
		const ron::IfacePiece flag = ron::iface_find_piece(w, "flag");
		const int sh = down ? 1 : 0;
		_ui.add(flag, float(rw.l + 10 + sh), float(rw.t + (rw.h() - flag.height) / 2 + sh), 0, 0, team);
		std::string name = L.name;
		if (!met && (L.flags & 0x10) != 0) name = loc.translated_at_offset(0x8944);  // "Computer"
		_ui.text_centered(f14, name, rw.offset(sh, sh), met && !out ? 0xFFFFFFFF : rg::argb(255, 160, 160, 160), 0xFF000000);
		if (met && !out) _diploHits.push_back({rw, row * 4 + 1, who});  // IFaceDiplo: "who" -> DIPLO_NEGOTIATE_OPTIONS
		// Declare (allied or at peace).
		if (met && !out && !war) {
			const ron::IfaceRect rd = R("BUTTON", "declare", row);
			_ui.add(ron::iface_find_piece(w, "declare"), float(rd.l), float(rd.t), float(rd.w()), float(rd.h()),
			        _diploPress == row * 4 + 2 ? rg::argb(255, 180, 180, 180) : 0xFFFFFFFF);
			_diploHits.push_back({rd, row * 4 + 2, who});
		}
		// Chat state (IFaceDiplo::update_visibility: chat_state texture 0 / 1 / 2, clicking cycles it: issue_chat_set).
		{
			const ron::IfaceRect rcs = R("BUTTON", "chat", row);
			_ui.add(ron::iface_find_piece(w, "chat_state", std::clamp(_chatState[who], 0, 2)), float(rcs.l), float(rcs.t),
			        float(rcs.w()), float(rcs.h()), out ? rg::argb(255, 128, 128, 128) : 0xFFFFFFFF);
			if (!out) _diploHits.push_back({rcs, row * 4 + 3, who});
		}
		// Nation and age.
		std::string nation = loc.translated_at_offset(0x89bc);  // "Not Encountered"
		if (met && _simRules && L.tribe >= 0 && size_t(L.tribe) < _simRules->tribes.size())
			nation = ron::sim::to_utf8(_simRules->tribes[size_t(L.tribe)].name);
		_ui.text_centered(f14, nation, R("IFACERECT", "nation", row), 0xFFFFFFFF, 0xFF000000);
		const ron::IfaceRect ra = R("IFACERECT", "age", row);
		if (L.age <= 0) {
			_ui.add(ron::iface_find_piece(w, "ancient_age"), float(ra.l), float(ra.t), float(ra.w()), float(ra.h()));
		} else if (L.age <= 7 && _game->type(543 + L.age).loaded) {
			hud::Option o;
			cmdcard::type_icon(_game->type(543 + L.age), o);
			ron::IfacePiece p;
			p.texture = o.tex_id;
			p.left = o.tex_x >= 0 && o.tex_y >= 0 ? o.tex_x : o.tex_col * 62;
			p.top = o.tex_x >= 0 && o.tex_y >= 0 ? o.tex_y : o.tex_row * 40;
			p.width = 61, p.height = 31;
			_ui.add(p, float(ra.l), float(ra.t), float(ra.w()), float(ra.h()), 0xFFFFFFFF, rg::UiType::Highlight);
		}
		row++;
	}
	drawDiploChat(w, x0, y0, 0x89d0);
}

// IFaceDiploBase: the caption (draw_caption_area: loc 0x89d0 "Diplomacy" / 0x89e4 in the negotiation, font 22, WHITE on
// BLACK, in "title"), the chat STRINGBOX (the received lines in their sender's colour, newest at the bottom), the chat
// EDITBOX (128 characters, font 14) and the bottom buttons: send ("Chat": the custom audience, or the negotiated
// leader), send_ally, send_all (on_button_clicked @008014e0 -> LeaderOut::issue_chat 0 / 2 / 1), close.
void MapRenderer::drawDiploChat(const ron::XmlElement& w, int x0, int y0, uint32_t caption) {
	const int W = 800, H = 675;
	auto R = [&](const char* tag, const std::string& name, int nth = 0) {
		ron::IfaceRect r;
		if (!ron::iface_find_rect(w, tag, name, W, H, r, nth)) return ron::IfaceRect{0, 0, 0, 0};
		return r.offset(x0, y0);
	};
	const ron::StringTables& loc = locStrings();
	_ui.next_layer();
	const ron::IfaceRect rt = R("IFACERECT", "title");
	if (rt.w() > 0) _ui.text_centered(_ui.font(22, -1), loc.translated_at_offset(caption), rt, 0xFFFFFFFF, 0xFF000000);
	const int f14 = _ui.font(14, -1);
	const ron::FontMetrics* fm = _ui.font_metrics(f14);
	const int lh = fm ? fm->line_height : 16;
	const ron::IfaceRect rb = R("STRINGBOX", "chat");
	if (rb.w() > 0) {
		_ui.fill(float(rb.l), float(rb.t), float(rb.w()), float(rb.h()), 0xC0000000, rg::UiType::Normal);
		_ui.next_layer();
		const int rows = std::max(1, (rb.h() - 4) / lh);
		const size_t first = _chatLog.size() > size_t(rows) ? _chatLog.size() - size_t(rows) : 0;
		int y = rb.t + 2;
		for (size_t i = first; i < _chatLog.size(); i++, y += lh) _ui.text(f14, _chatLog[i].text, float(rb.l + 4), float(y), _chatLog[i].color, 0xFF000000);
	}
	const ron::IfaceRect re = R("EDITBOX", "chat");
	if (re.w() > 0) {
		_ui.next_layer();
		_ui.fill(float(re.l), float(re.t), float(re.w()), float(re.h()), 0xFF101010, rg::UiType::Normal);
		_ui.frame(float(re.l), float(re.t), float(re.w()), float(re.h()), rg::argb(255, 120, 120, 120));
		_ui.next_layer();
		const std::string caret = (int(_timeMs / 500) % 2) ? "_" : "";
		_ui.text(f14, _chatText + caret, float(re.l + 4), float(re.t + (re.h() - lh) / 2), 0xFFFFFFFF, 0xFF000000);
	}
	struct Btn {
		const char* name;
		int id;
	};
	const bool neg = _diploWhom >= 0;
	std::vector<Btn> btns = {{"send", 101}};  // the negotiation draws its own back / close
	if (!neg) btns.insert(btns.end(), {{"send_ally", 102}, {"send_all", 103}, {"close", 100}});
	for (const Btn& b : btns) {
		const ron::IfaceRect r = R("BUTTON", b.name);
		if (r.w() <= 0) continue;
		std::string title = b.name;
		for (const ron::XmlElement* e : ron::iface_children(w, "BUTTON", b.name)) title = e->get("title");
		for (const ron::XmlElement& c : w.children) {
			if (!ron::iface_tag_is(c, "POSITIONING")) continue;
			for (const ron::XmlElement* e : ron::iface_children(c, "BUTTON", b.name)) title = e->get("title");
		}
		_ui.next_layer();
		const char* exp = _diploPress == b.id ? "button_down_32" : "button_up_32";
		_ui.expander(ron::iface_find_piece(w, exp, 0), ron::iface_find_piece(w, exp, 1), ron::iface_find_piece(w, exp, 2), r);
		_ui.next_layer();
		_ui.text_centered(f14, loc.lookup_any(title), r, 0xFFFFFFFF, 0xFF000000);
		_diploHits.push_back({r, b.id, -1});
	}
}

int MapRenderer::diploAt(Pt p, int* who) {
	for (const DiploHit& h : _diploHits) {
		if (h.rect.contains(int(p.x), int(p.y))) {
			if (who) *who = h.who;
			return h.id;
		}
	}
	return -1;
}

// IFaceDiplo::on_button_clicked @00800160 / IFaceDiploBase::on_button_clicked @008014e0.
void MapRenderer::diploClick(int id, int who, uint32_t mods) {
	if (id == 100) {
		_diploOn = false;  // Options::exec(OPTION_CANCEL)
		_diploWhom = -1;
		return;
	}
	if (id >= 101 && id <= 103) {  // send / send_ally / send_all
		if (!_chatText.empty()) sendChat(id == 101 ? (_diploWhom >= 0 ? 4 : 0) : id == 102 ? 2 : 1);
		return;
	}
	if (!_game) return;
	const int me = localPlayer();
	if (id >= 200) {  // the negotiation window (IFaceDiploNeg::on_button_clicked @00804320 / on_check_clicked @00803bd0)
		const int whom = _diploWhom;
		if (whom < 0) return;
		const bool shift = (mods & NSEventModifierFlagShift) != 0, alt = (mods & NSEventModifierFlagOption) != 0;
		const ron::sim::Leader::Deal& d = _game->leaders[size_t(me)].dip[size_t(whom)];
		if (id < 220) {  // 200 + k demand, 210 + k offer (k = row; who carries the good)
			const bool offer = id >= 210;
			const int good = who;
			// Offer: 100, Shift 500, Alt the whole stock; demand: 100, Shift 500, Alt 1000.
			int32_t n = shift ? 500 : 100;
			if (alt) n = offer ? _game->leaders[size_t(me)].bucket[size_t(good)] : 1000;
			if (n > 0) issueAs_block(me, [&]() -> bool { return _cm.issue_tribute(whom, good, n, !offer); });
		} else if (id == 220 || id == 221) {  // propose_peace / propose_ally: toggle the proposed treaty
			const int t = id == 220 ? 1 : 2;
			issueAs_block(me, [&]() -> bool { return _cm.issue_treaty(whom, d.treaty == t ? -1 : t, false); });
		} else if (id >= 230 && id < 238) {  // mutual_attack on leader `who`
			const int whose = who;
			const int32_t on = d.attacks[size_t(whose)] == 0 ? 1 : 0;
			issueAs_block(me, [&]() -> bool { return _cm.issue_propose_attack(whom, whose, on); });
		} else if (id == 240) {  // status: Options::do_declare_war
			confirmDeclare(whom);
		} else if (id == 241) {  // clear: reject a proposal made to us, else clear everything
			if (_diploReject) issueAs_block(me, [&]() -> bool { return _cm.issue_respond(whom, false); });
			else issueAs_block(me, [&]() -> bool { return _cm.issue_clear_all(whom); });
		} else if (id == 242) {
			issueAs_block(me, [&]() -> bool { return _cm.issue_respond(whom, true); });
		} else if (id == 243) {
			_diploWhom = -1;  // back: OPTION_DIPLO
		}
		return;
	}
	if (who < 0) return;
	const int kind = id % 4;
	if (kind == 1) {
		_diploWhom = who;
		return;
	}
	if (kind == 3) {  // chat state: 0 -> 1 -> 2 -> 0
		_chatState[who] = (_chatState[who] + 1) % 3;
		return;
	}
	if (kind == 0 || kind == 2) confirmDeclare(who);
}

// Options::do_declare_war @007216b0: allied -> "Cancel alliance with X? The cost is ..." (title 0xe754, body 0xe768,
// then treaty 1), at peace -> "Declare war on X? The cost is ..." (0xe77c / 0xe790, treaty 0), at war: nothing. The
// cost is the DOW type 0x29c + whom (+8 for an alliance), each available good as "n Good" joined by ", ". Cannot pay:
// warn_resources. Within ally_to_war_delay of a broken alliance: the feedback 0xe72c (RED, S_INVALID_ORDER).
// Before that: a scenario's diplomacy_block_war (war_blocked) does nothing; locked teams (team_style not 0 / 8 / 11;
// style 7 lets a team-8 player through) refuse with 0xe740 unless `whom` is neutral; declaring war while
// Game::war_allowed is false says Game::say_no_war.
void MapRenderer::confirmDeclare(int whom) {
	namespace sim = ron::sim;
	const int me = localPlayer();
	if (!_game || me < 0 || whom < 0 || whom >= 8 || whom == me) return;
	const bool ally = sim::is_ally(*_game, me, whom) && sim::is_ally(*_game, whom, me);
	const ron::StringTables& loc = locStrings();
	auto feedback = [&](uint32_t off) {
		if (_sviewOn) {
			_sview.set_feedback(loc.translated_at_offset(off), scriptEnv());
			_sview.play_global("INVALID_ORDER", scriptCallbacks());
		}
	};
	if (_game->scen.war_blocked[size_t(me)][size_t(whom)]) return;
	const uint8_t style = _game->info.team_style;
	if (style != 0 && style != 8 && style != 11 && !(style == 7 && _game->info.team[size_t(me)] == 8) && !sim::is_neutral(*_game, whom)) {
		feedback(0xe740);
		return;
	}
	if (!ally && !sim::war_allowed(*_game)) {
		if (_sviewOn) {  // Game::say_no_war (Options::do_declare_war)
			_sview.set_feedback(sayNoWar(), scriptEnv());
			_sview.play_global("INVALID_ORDER", scriptCallbacks());
		}
		return;
	}
	if (!ally) {
		const sim::Leader& A = _game->leaders[size_t(me)];
		const sim::Leader& B = _game->leaders[size_t(whom)];
		if (A.diplo[size_t(whom)] == 0 || B.diplo[size_t(me)] == 0) return;  // already at war
		const int32_t broke = std::max(A.broke_alliance[size_t(whom)], B.broke_alliance[size_t(me)]);
		if (broke != 0 && _game->frame - broke < [&] { const int off = sim::constant_offset("ally_to_war_delay"); return off < 0 ? 0 : _game->rules->constants.at(uint32_t(off)); }()) {
			feedback(0xe72c);
			return;
		}
	}
	const int32_t type = 0x29c + whom + (ally ? 8 : 0);
	std::string cost;
	bool afford = true;
	for (int k = 0; k < 6; k++) {
		if (sim::type_avail(*_game, me, k, 1) == 0) continue;
		const int32_t c = sim::get_cost(*_game, type, k, me, -1, -1, 0, 1, -1);
		if (c <= 0) continue;
		if (!cost.empty()) cost += loc.translated_at_offset(0xd55c);
		cost += std::to_string(c) + loc.translated_at_offset(0xd50c) + sim::to_utf8(_game->type(k).display_name);
		afford = afford && _game->leaders[size_t(me)].bucket[size_t(k)] >= c;
	}
	if (!afford) {
		warnResources(type, -1);
		return;
	}
	std::string body = loc.translated_at_offset(ally ? 0xe768 : 0xe790);
	auto subst = [&](const std::string& key, const std::string& v) {
		const size_t i = body.find(key);
		if (i != std::string::npos) body.replace(i, key.size(), v);
	};
	subst("$EMPERORAUGUSTUSCAESAR0", _game->leaders[size_t(whom)].name);
	subst(ally ? "$SEVENTYZILLIONDOOBERS1" : "$ONEHUNDREDDINARS1", cost.empty() ? "0" : cost);
	ron::sim::ScriptEvent e;
	e.text = body, e.text2 = "Yes", e.text3 = "No", e.a = 2;
	_diploOn = false;  // the popup is modal over the game view
	const int b = runPopupLive(e);
	_diploOn = true;
	if (b != 0) return;
	issueAs_block(me, [&]() -> bool { return _cm.issue_treaty(whom, ally ? 1 : 0, true); });
}

// IFaceDiploNeg (DIPLOWIN/NEGOTIATE): tribute and demand per good, the peace / alliance proposals, mutual attacks, the
// summary of the deal, and the accept / clear pair whose captions follow update_visibility @00804890:
// nothing proposed: PROPOSE (disabled) / CLEAR; they proposed: ACCEPT / REJECT, or PAY TRIBUTE / REFUSE for a bare
// demand; we proposed: CANCEL PROPOSAL (or CANCEL DEMAND) / CLEAR; else SEND GIFT, DEMAND TRIBUTE or PROPOSE / CLEAR.
// TODO(spec): draw_summary @00801e30 (here a plain list), draw_current_resources @00802e10 (here our stock), the
// headings' art, the goods actually available to both (LeaderData::type_avail), the chat, the click stamps.
void MapRenderer::drawDiploNeg(const ron::XmlElement& w, int x0, int y0) {
	const int W = 800, H = 675;
	auto R = [&](const char* tag, const std::string& name, int nth = 0) {
		ron::IfaceRect r;
		ron::iface_find_rect(w, tag, name, W, H, r, nth);
		return r.offset(x0, y0);
	};
	const ron::StringTables& loc = locStrings();
	const int me = localPlayer(), whom = _diploWhom;
	const ron::sim::Leader& M = _game->leaders[size_t(me)];
	const ron::sim::Leader& T = _game->leaders[size_t(whom)];
	const ron::sim::Leader::Deal& d = M.dip[size_t(whom)];
	const ron::sim::Leader::Deal& theirs = T.dip[size_t(me)];
	const int f14 = _ui.font(14, -1), f12 = _ui.font(12, -1);
	const uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000, kGrey = rg::argb(255, 128, 128, 128);
	for (int i = 0; i < 4; i++) {
		const ron::IfaceRect r = R("IFACERECT", "back_fill", i);
		_ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), kBlack, rg::UiType::Normal);
	}
	_ui.next_layer();
	auto button = [&](const ron::IfaceRect& r, int id, const std::string& text, bool enabled) {
		const char* exp = _diploPress == id ? "button_down_32" : "button_up_32";
		_ui.expander(ron::iface_find_piece(w, exp, 0), ron::iface_find_piece(w, exp, 1), ron::iface_find_piece(w, exp, 2), r,
		             enabled ? kWhite : kGrey);
		_ui.next_layer();
		_ui.text_centered(f14, text, r, enabled ? kWhite : kGrey, kBlack);
		if (enabled) _diploHits.push_back({r, id, -1});
	};
	// Title: our flag, "<us> - <them>", their flag.
	{
		auto flag = [&](const ron::sim::Leader& L, const ron::IfaceRect& r) {
			const uint8_t* tc = kUnitTeamColors[std::clamp(L.color, 0, 8)];
			_ui.add(ron::iface_find_piece(w, "flag"), float(r.l), float(r.t), float(r.w()), float(r.h()), rg::argb(255, tc[0], tc[1], tc[2]));
		};
		flag(M, R("IFACERECT", "who_flag"));
		flag(T, R("IFACERECT", "whom_flag"));
		_ui.text_centered(f14, M.name + "  -  " + T.name, R("IFACERECT", "player_title"), kWhite, kBlack);
	}
	{
		// draw_titles @00803160: "Demand" (0x8ae8) on the left, "Tribute" (0x8afc) right-aligned, vertically centred.
		const ron::IfaceRect rt = R("IFACERECT", "tribute_and_demand_title");
		const ron::FontMetrics* fm = _ui.font_metrics(f14);
		const float ty = float(rt.t + (rt.h() - (fm ? fm->line_height : 16)) / 2);
		const std::string dem = loc.translated_at_offset(0x8ae8), tri = loc.translated_at_offset(0x8afc);
		const ron::IfaceRect wf = R("IFACERECT", "who_flag"), tf = R("IFACERECT", "whom_flag");  // clear of the flags
		_ui.text(f14, dem, float(std::max(rt.l, wf.r) + 4), ty, kWhite, kBlack);
		_ui.text(f14, tri, float(std::min(rt.r, tf.l) - 4 - _ui.text_width(f14, tri)), ty, kWhite, kBlack);
	}
	_ui.next_layer();
	// Goods rows: demand button, the good with our stock and the amount on the table, offer button.
	static const int kGoods[5] = {0, 1, 2, 4, 5};  // food, timber, wealth, metal, oil (knowledge is not traded)
	// draw_current_resources @00802e10: the goods both leaders can have (type_avail; the list stops at the first one
	// that is not), and our stock less what we offer while our side has not agreed.
	for (int k = 0; k < 5; k++) {
		const int good = kGoods[k];
		if (!ron::sim::type_avail(*_game, me, good, 1) || !ron::sim::type_avail(*_game, whom, good, 1)) break;
		const ron::IfaceRect rd = R("BUTTON", "demand", k), ro = R("BUTTON", "offer", k), rr = R("IFACERECT", "resource", k);
		const int32_t on = d.offers[size_t(good)];
		int32_t stock = M.bucket[size_t(good)];
		if (d.agree != 1) stock = std::max<int32_t>(0, stock - std::max<int32_t>(0, on));
		// on_button_redraw @00803760: each button shows the amount on the table on its side (demanded / offered).
		button(rd, 200 + k, std::to_string(on < 0 ? -on : 0), true);
		_diploHits.back().who = good;
		button(ro, 210 + k, std::to_string(on > 0 ? on : 0), stock > 0);
		if (_diploHits.back().id == 210 + k) _diploHits.back().who = good;
		const ron::IfacePiece icon = ron::iface_find_piece(w, "resource", good);
		_ui.add(icon, float(rr.l + 1), float(rr.t + 1), float(icon.width), float(icon.height));
		_ui.write_digits(std::to_string(stock), float(rr.l + 1 + icon.width + 9), float(rr.t + 1 + (rr.h() - 2 - _ui.digits_height(0)) / 2), kWhite, 0);
	}
	_ui.next_layer();
	// Proposals: peace / alliance check boxes, status (declare war) button.
	const bool ally = ron::sim::is_ally(*_game, me, whom), war = ron::sim::is_enemy(*_game, me, whom);
	_ui.text(f14, loc.translated_at_offset(0x8b24), float(R("IFACERECT", "propose_title").l), float(R("IFACERECT", "propose_title").t + 2), kWhite, kBlack);
	auto check = [&](const char* name, int nth, int id, const std::string& label, bool on, bool enabled, int who) {
		ron::IfaceRect r;
		if (!ron::iface_find_rect(w, "CHECKBOX", name, W, H, r, nth)) return;
		r = r.offset(x0, y0);
		const ron::IfacePiece box = ron::iface_find_piece(w, on ? "check_on" : "check_off");
		_ui.add(box, float(r.l), float(r.t), float(box.width), float(box.height), enabled ? kWhite : kGrey);
		// The label stops before the next box on its row (the attack boxes are 84 px apart).
		std::string text = label;
		const int maxw = who >= 0 ? 84 - box.width - 6 : 200;
		while (text.size() > 1 && _ui.text_width(f12, text) > maxw) {
			size_t n = text.size() - 1;
			while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) n--;
			text.resize(n);
		}
		if (text != label) text += ".";
		_ui.text(f12, text, float(r.l + box.width + 4), float(r.t + 3), enabled ? kWhite : kGrey, kBlack);
		if (enabled) _diploHits.push_back({r, id, who});
	};
	// on_check_redraw: peace while at war, alliance unless already allied.
	check("propose_peace", 0, 220, loc.lookup_any("Peace"), d.treaty == 1, war, -1);
	check("propose_ally", 0, 221, loc.lookup_any("Ally"), d.treaty == 2, !ally, -1);
	{
		// Buffer::wrap_cent of 0x8b38 "Mutual Attack:" in mutual_title.
		const ron::IfaceRect mr = R("IFACERECT", "mutual_title");
		const ron::FontMetrics* fm = _ui.font_metrics(f14);
		const int lh = fm ? fm->line_height : 16;
		std::vector<std::string> lines{loc.translated_at_offset(0x8b38)};
		while (_ui.text_width(f14, lines.back()) > mr.w() - 4) {
			const size_t sp = lines.back().rfind(' ', lines.back().size() - 2);
			if (sp == std::string::npos || sp == 0) break;
			std::string rest = lines.back().substr(sp + 1);
			lines.back().resize(sp);
			lines.push_back(rest);
		}
		int y = mr.t + (mr.h() - lh * int(lines.size())) / 2;
		for (const std::string& l : lines) {
			_ui.text_centered(f14, l, {mr.l, mr.r, y, y + lh}, kWhite, kBlack);
			y += lh;
		}
	}
	{
		int box = 0;
		for (int k = 0; k < 8 && box < 6; k++) {
			if (k == me || k == whom || !diploRowShown(k)) continue;
			check("mutual_attack", box, 230 + box, _game->leaders[size_t(k)].name, d.attacks[size_t(k)] != 0, true, k);
			box++;
		}
	}
	_ui.next_layer();
	{
		const ron::IfaceRect rs = R("BUTTON", "status");
		_ui.add(ron::iface_find_piece(w, war ? "propose_war" : ally ? "propose_ally" : "propose_peace"), float(rs.l), float(rs.t),
		        float(rs.w()), float(rs.h()), war ? kGrey : kWhite);
		if (!war) _diploHits.push_back({rs, 240, -1});
	}
	// The deal summary: IFaceDiploNeg::draw_summary @00801e30. Font 12, grey (188,188,188) without shadow; a heading
	// centred one line below the rect's top, a blank line, one line per good on the table (knowledge skipped) with the
	// giver's corruption, one per joint attack, then the footer at max(bottom - 2 lines, after the list). Headings
	// and footers in state 1 / 2 blink between RED / GREEN and WHITE every 8 graphic ticks (click_stamp is never set:
	// update_click_stamp @00803520 is empty).
	{
		const ron::IfaceRect r = R("IFACERECT", "summary");
		const auto* fm = _ui.font_metrics(f12);
		const int lh = fm && fm->line_height > 0 ? fm->line_height : 14;
		bool gives = false, demands = false, attacks = false;
		for (int k = 0; k < 6; k++) {
			if (k == 3) continue;
			gives |= d.offers[size_t(k)] > 0, demands |= d.offers[size_t(k)] < 0;
		}
		for (int k = 0; k < 8; k++) attacks |= d.attacks[size_t(k)] != 0;
		const bool goods = gives || demands;
		const bool mine = d.agree == 1, their = theirs.agree == 1;
		uint32_t head = 0, foot = 0;
		int state = 0;  // local_18: 0 grey, 1 red, 2 green
		if (!goods && !attacks && d.treaty == -1) {
			head = 0x8b4c;  // - NO PROPOSAL -
		} else if (!gives && demands && !attacks && d.treaty == -1) {
			if (!mine) head = 0x8bb0, foot = 0x8bc4;            // You are DEMANDING TRIBUTE
			else head = 0x8bd8, foot = 0x8bec, state = 2;       // You have DEMANDED TRIBUTE / AWAITING RESPONSE
		} else if (gives && !demands && !attacks && d.treaty == -1) {
			if (!their) head = 0x8b60, foot = 0x8b74;           // You are OFFERING A GIFT
			else head = 0x8b88, foot = 0x8b9c, state = 1;       // THEY have demanded TRIBUTE
		} else if (!mine && !their) {
			head = d.treaty == 1 ? 0x8c00 : d.treaty == 2 ? 0x8c14 : 0x8c28, foot = 0x8c3c;
		} else if (!mine) {
			head = d.treaty == -1 ? 0x8c78 : d.treaty == 1 ? 0x8c50 : 0x8c64, foot = 0x8c8c, state = 1;
		} else if (!their) {
			head = d.treaty == -1 ? 0x8cc8 : d.treaty == 1 ? 0x8ca0 : 0x8cb4, foot = 0x8bec, state = 2;
		}
		const uint32_t kGreyText = rg::argb(255, 188, 188, 188);
		const uint32_t blink = state == 0 ? kGreyText
		                       : (_hudState.graphic_tick & 8) ? kWhite
		                       : state == 2              ? rg::argb(255, 0, 255, 0)
		                                                 : rg::argb(255, 255, 0, 0);
		auto centred = [&](const std::string& t, int y, uint32_t c) {
			_ui.text(f12, t, float(r.l + (r.w() - _ui.text_width(f12, t)) / 2), float(y), c);
		};
		auto subst = [](std::string t, const char* key, const std::string& v) {
			for (size_t k = t.find(key); k != std::string::npos; k = t.find(key, k + v.size())) t.replace(k, std::strlen(key), v);
			return t;
		};
		// LeaderData::scale_tribute's percentage on the giver, shown as corruption 100 - clamp(p, 1, 100).
		auto corruption = [&](int giver) {
			auto K = [&](const char* n) {
				const int off = ron::sim::constant_offset(n);
				return off < 0 ? -1 : _game->rules->constants.at(uint32_t(off));
			};
			const int32_t p = _game->leaders[size_t(giver)].epoch[2] * K("commerce_tribute") + K("base_tribute");
			return 100 - std::clamp<int32_t>(p, 1, 100);
		};
		int y = r.t + lh;
		if (head) centred(loc.translated_at_offset(head), y, blink);
		y += 2 * lh;
		if (goods) {
			for (int k = 0; k < 6; k++) {
				const int32_t v = d.offers[size_t(k)];
				if (k == 3 || v == 0) continue;
				std::string t = loc.translated_at_offset(v > 0 ? 0x8d18 : 0x8d68);
				t = subst(t, "$GOODNAME0", typeName(k));
				t = subst(t, "$NUMBER0", std::to_string(v > 0 ? v : -v));
				t = subst(t, "$NUMBER1", std::to_string(corruption(v > 0 ? me : whom)));
				centred(t, y, kGreyText);
				y += lh;
			}
		}
		for (int k = 0; attacks && k < 8; k++) {
			if (!d.attacks[size_t(k)]) continue;
			centred(subst(loc.translated_at_offset(0x8d7c), "$EMPERORPANTSPANTS0", _game->leaders[size_t(k)].name), y, kGreyText);
			y += lh;
		}
		if (foot) centred(loc.translated_at_offset(foot), std::max(r.b - 2 * lh, y + lh), blink);
	}
	_ui.next_layer();
	// Accept / clear captions (update_visibility).
	bool gift = false, demand = false, attacks = false;
	for (int k = 0; k < 6; k++) gift |= d.offers[size_t(k)] > 0, demand |= d.offers[size_t(k)] < 0;
	for (int k = 0; k < 8; k++) attacks |= d.attacks[size_t(k)] != 0;
	const bool none = d.treaty == -1 && !attacks;
	uint32_t acceptOff = 0x8a34, clearOff = 0x8a48;  // PROPOSE / CLEAR
	bool acceptOn = true;
	_diploReject = false;
	if (!gift && !demand && none) {
		acceptOn = false;
	} else if (d.agree == 1 || theirs.agree == 1) {
		if (theirs.agree == 1) {
			_diploReject = true;
			if (gift && !demand && none) acceptOff = 0x8a84, clearOff = 0x8a20;  // PAY TRIBUTE / REFUSE
			else acceptOff = 0x8a98, clearOff = 0x8aac;                         // ACCEPT / REJECT
		} else {
			acceptOff = demand && !gift && none ? 0x8ac0 : 0x8ad4;  // CANCEL DEMAND / CANCEL PROPOSAL
		}
	} else if (!gift) {
		if (demand && none) acceptOff = 0x8a70;  // DEMAND TRIBUTE
	} else if (!demand && none) {
		acceptOff = 0x8a5c;  // SEND GIFT
	}
	button(R("BUTTON", "accept"), 242, loc.translated_at_offset(acceptOff), acceptOn);
	button(R("BUTTON", "clear"), 241, loc.translated_at_offset(clearOff), true);
	button(R("BUTTON", "back"), 243, loc.lookup_any("Back"), true);
	button(R("BUTTON", "close"), 100, loc.lookup_any("Close"), true);
	drawDiploChat(w, x0, y0, 0x89e4);
}
