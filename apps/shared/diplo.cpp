// The diplomacy window (IFaceDiplo, interface.xml DIPLOWIN "diplowin", 800 x 675, centred: IFaceDiploBase::init
// @00800fe0). One row per other active leader (IFaceDiplo::update_visibility @008004f0): the status button (status
// texture 0 allied, 1 peace, 2 war), the contact button (button_up_32 / button_down_32 expander, the flag in the
// leader's team colour, the name; "Computer" for an AI not yet met: on_button_redraw @007ffb50), the declare button
// (shown while allied or at peace), the nation ("Not Encountered" until met: draw_player_nation @007ff700) and the age
// icon (draw_player_age @007ff5c0). Status and declare both run Options::do_declare_war, which here issues DECLARE
// straight away (Leader::action_declare checks and pays the cost).
// TODO(spec): do_declare_war's confirmation popup (the cost list), the chat box and the Chat / Chat Ally / Chat All
// buttons, the chat_state column, the caption area, the nubs (misc_point), and the negotiation window (IFaceDiploNeg,
// opened by the contact button) are not ported.
#include "game.hpp"

#include "../shared/command_card.hpp"
#include "assets/strings.hpp"
#include "sim/ai.hpp"

namespace {

// An IFACETEX of the window, following ref="name" to the piece defined under that name.
ron::IfacePiece piece_of(const ron::XmlElement& win, const ron::XmlElement& e) {
	const std::string ref = ron::iface_attr(e, "ref");
	if (!ref.empty()) return ron::iface_find_piece(win, ref);
	return ron::iface_piece(e);
}

const ron::XmlElement* diplo_window(const ron::IfaceLayout& layout) {
	for (const ron::XmlElement& c : layout.root().children) {
		if (!ron::iface_tag_is(c, "DIPLOWIN")) continue;
		for (const ron::XmlElement& m : c.children) {
			if (ron::iface_tag_is(m, "MAIN")) return &m;
		}
	}
	return nullptr;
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
	if (_diploPending && _uiReady) _diploPending = false, openDiplo();
	if (!_diploOn || !_layout || !_game) return;
	const ron::XmlElement* wp = diplo_window(*_layout);
	if (!wp) return;
	const ron::XmlElement& w = *wp;
	const int W = 800, H = 675;
	const int x0 = (_uiW - W) / 2, y0 = std::max(0, (_uiH - H) / 2);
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
		const bool out = (L.flags & 2) != 0;  // defeated: shown greyed, no buttons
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
		// Declare (allied or at peace).
		if (met && !out && !war) {
			const ron::IfaceRect rd = R("BUTTON", "declare", row);
			_ui.add(ron::iface_find_piece(w, "declare"), float(rd.l), float(rd.t), float(rd.w()), float(rd.h()),
			        _diploPress == row * 4 + 2 ? rg::argb(255, 180, 180, 180) : 0xFFFFFFFF);
			_diploHits.push_back({rd, row * 4 + 2, who});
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
	// Close.
	_ui.next_layer();
	const ron::IfaceRect rc = R("BUTTON", "close");
	const char* exp = _diploPress == 100 ? "button_down_32" : "button_up_32";
	_ui.expander(ron::iface_find_piece(w, exp, 0), ron::iface_find_piece(w, exp, 1), ron::iface_find_piece(w, exp, 2), rc);
	_ui.next_layer();
	_ui.text_centered(f14, std::string("Close"), rc, 0xFFFFFFFF, 0xFF000000);
	_diploHits.push_back({rc, 100, -1});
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
void MapRenderer::diploClick(int id, int who) {
	if (id == 100) {
		_diploOn = false;  // Options::exec(OPTION_CANCEL)
		return;
	}
	if (who < 0 || !_game) return;
	const int kind = id % 4;
	if (kind == 0 || kind == 2) {
		// Options::do_declare_war: allied -> break the alliance (treaty 1, peace), else declare war (treaty 0).
		const int me = localPlayer();
		const int treaty = ron::sim::is_ally(*_game, me, who) ? 1 : 0;
		issueAs_block(me, [&]() -> bool { return _cm.issue_treaty(who, treaty, true); });
	}
}
