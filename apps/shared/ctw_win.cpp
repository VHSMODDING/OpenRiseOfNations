// Conquer the World: the campaign's window (ctw_win.hpp).
#include "ctw_win.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>

#include "assets/strings.hpp"
#include "assets/xml.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>

#include "frontend.hpp"
#include "savegame.hpp"
#include "sim/ctw_internal.hpp"
#include "sim/ctw_tactical.hpp"
#include "sim/rules_xml.hpp"
#include "stb/stb_image.h"

extern std::function<bool()> g_pump_frame;  // game.cpp: one frame of the app's event loop (modal popups)

namespace {

using namespace ron::sim;

constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
constexpr int kPanelW = 300;

uint32_t argb(int a, int r, int g, int b) {
	return uint32_t(a) << 24 | uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b);
}

// Splits `text` into lines no wider than `w` pixels in font `f` (newlines kept).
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

CtwOp op_of(CtwOpKind k, int32_t a = 0) {
	CtwOp op;
	op.kind = k, op.a = a;
	return op;
}

const char* kDifficulty[6] = {"Easiest", "Easy", "Moderate", "Hard", "Tough", "Toughest"};

}  // namespace

// ---------------------------------------------------------------- the session

bool CtwSession::load(const std::string& dir, std::string* err) {
	try {
		if (!files) files = std::make_unique<ron::GameFiles>(dir);
		const std::string lang = ron::language_suffix(ron::current_language());
		if (!rules) {
			LoadOptions lo;
			lo.lang_suffix = lang;
			rules = std::make_unique<Rules>(load_rules(*files, lo));
		}
		if (!crules) crules = std::make_unique<CtwRules>(load_ctw_rules(*files, lang));
	} catch (const std::exception& e) {
		if (err) *err = e.what();
		return false;
	}
	return true;
}

void CtwSession::autosave() {
	if (save_path.empty() || !game) return;
	journal.round = game->cur_round;
	journal.help_pointers_shown = game->help_pointers_shown;
	std::string error;
	if (!savegame::write_atomic(save_path, ctw_journal_write(journal), &error))
		std::fprintf(stderr, "ctw: autosave: %s\n", error.c_str());
}

// ---------------------------------------------------------------- set up

bool CtwWin::init(FrontEnd& fe, ron::gfx::UiRenderer& ui, CtwSession& s) {
	fe_ = &fe;
	ui_ = &ui;
	s_ = &s;
	loadHelpPointers();
	if (s.game) {  // back from a battle: ConquestWin::exec(1) clears begin_turn
		s.game->ui = this;
		mode_ = Mode::Map;
		if (!loadMap()) return false;
	} else {
		mode_ = Mode::Pick;
		loadCampaigns();
	}
	return true;
}

void CtwWin::loadCampaigns() {
	entries_.clear();
	saves_.clear();
	std::error_code ec;
	for (const auto& d : std::filesystem::directory_iterator(savegame::folder(), ec)) {
		if (d.path().extension() != ".ronctw") continue;
		std::ifstream in(d.path());
		std::stringstream ss;
		ss << in.rdbuf();
		CtwJournal j;
		if (ctw_journal_read(ss.str(), j, nullptr))
			saves_.push_back({d.path().string(), j.title + ", round " + std::to_string(j.round)});
	}
	std::sort(saves_.begin(), saves_.end(), [](const SaveEntry& a, const SaveEntry& b) { return a.title < b.title; });
	for (const std::string& f : list_ctw_campaigns(*s_->files)) {
		try {
			const CtwCampaign c = load_ctw_campaign(*s_->files, f);
			Entry e;
			e.file = f, e.name = c.name.empty() ? f : c.name, e.desc = c.desc;
			e.nations.push_back({-1, "Random"});
			for (const std::string& v : c.valid_nations) {
				for (size_t k = 0; k < s_->rules->tribes.size(); ++k)
					if (ron::to_lower(ron::sim::to_utf8(s_->rules->tribes[k].eng_name)) == ron::to_lower(v))
						e.nations.push_back({int(k), v});
			}
			entries_.push_back(std::move(e));
		} catch (const std::exception& ex) {
			std::fprintf(stderr, "ctw: %s: %s\n", f.c_str(), ex.what());
		}
	}
}

void CtwWin::startCampaign() {
	if (entries_.empty()) return;
	const Entry& e = entries_[size_t(std::clamp(entry_, 0, int(entries_.size()) - 1))];
	try {
		s_->campaign = load_ctw_campaign(*s_->files, e.file);
		auto g = std::make_unique<CtwGame>();
		CtwSetupOptions o;
		o.player_tribe = e.nations.empty() ? -1 : e.nations[size_t(std::clamp(nation_, 0, int(e.nations.size()) - 1))].first;
		o.difficulty = difficulty_;
		o.seed = uint32_t(now_seconds() * 1000.0);
		o.player_name = prefs::get("PlayerName", "Player");
		ctw_setup_game(*g, *s_->files, *s_->rules, *s_->crules, s_->campaign, o);
		g->ui = this;
		s_->journal = CtwJournal();
		s_->journal.map_file = e.file;
		s_->journal.opts = o;
		s_->game = std::move(g);
		s_->save_path.clear();
	} catch (const std::exception& ex) {
		modal(std::string("This campaign could not be started: ") + ex.what(), {"OK"});
		return;
	}
	mode_ = Mode::Map;
	news_.clear();
	logSeen_ = 0;
	sel_ = link_ = -1;
	if (!loadMap()) {
		modal("The campaign's map image could not be read.", {"OK"});
		s_->game.reset();
		mode_ = Mode::Pick;
		return;
	}
	helpCheckPending_ = true;  // ConquestWin::clear: begin_turn
	const CtwGame& g = *s_->game;
	std::string intro = s_->campaign.intro;
	if (!g.victory_conditions.empty()) intro += "\n\n" + g.victory_conditions;
	if (!intro.empty()) modal(s_->campaign.name + "\n\n" + intro, {"OK"});
}

void CtwWin::testStart(int entry) {
	entry_ = std::clamp(entry, 0, std::max(0, int(entries_.size()) - 1));
	testing_ = true;
	startCampaign();
	for (int i = 0; i < 20000 && s_->game && ctw_waiting(*s_->game) == CtwWait::Ai; ++i) {
		aiPause_ = 0;
		tick();
	}
	tick();  // the player's turn: its help pointers (begin_turn)
	// RON_CTW_TEST: a window to check in the snapshot ("negotiate": with the first nation offered; "army": an army
	// picked up; "card": the first strategic card being played; "attack": an army sent to attack; "battle": that attack
	// launched, App::snapshot then draws the battle's first frame).
	const char* t = std::getenv("RON_CTW_TEST");
	if (t && s_->game && ctw_waiting(*s_->game) == CtwWait::PlayerTurn) {
		CtwGame& g = *s_->game;
		const std::string what = t;
		if (what == "negotiate") {
			setMode(kCtwPickNegotiate);
			for (size_t n = 0; n < g.nodes.size(); ++n)
				if (g.nodes[n].card_target > 0) {
					clickNode(int(n));
					break;
				}
		} else if (what == "army") {
			const std::vector<CtwPiece>& mine = g.pieces[size_t(g.player_tribe)];
			if (!mine.empty()) clickNode(mine[0].node);
		} else if (what == "attack" || what.rfind("battle", 0) == 0) {  // turns end until an attack is open, then the army takes it (HELP_START); "battle" launches it
			for (int turn = 0; turn < 12 && g.available_links.empty() && !g.game_end; ++turn) {
				endTurn();
				for (int i = 0; i < 20000 && ctw_waiting(g) != CtwWait::PlayerTurn && !g.game_end; ++i) {
					aiPause_ = 0;
					if (g.win.picking_node == 1 || g.win.picking_node == 7)  // armies to place or disband: the first node
						for (size_t n = 0; n < g.nodes.size() && (g.win.picking_node == 1 || g.win.picking_node == 7); ++n)
							clickNode(int(n));
					tick();
				}
				tick();
			}
			hideHelpPointer(-1);
			if (!g.available_links.empty()) {
				clickNode(g.available_links[0].first);
				clickNode(g.alink(0).to);
				if (what.rfind("battle", 0) == 0) attack();
			}
		} else if (what == "card") {
			const CtwLeader& L = g.leaders[size_t(g.player_tribe)];
			for (size_t i = 0; i < L.bonus_cards.size(); ++i)
				if (g.crules->bonus_cards.items[size_t(L.bonus_cards[i].type)].data[0] != 0) {
					setMode(kCtwPickCard, int(i));
					break;
				}
			if (g.win.picking_node < 0) setMode(kCtwPickWar);
		}
	}
	testing_ = false;
}

// The country-pick texture: <map>.png next to the map's XML, each country drawn in its own colour.
bool CtwWin::loadMap() {
	const CtwGame& g = *s_->game;
	std::string png = g.map_file;
	const size_t dot = png.rfind('.');
	if (dot != std::string::npos) png = png.substr(0, dot);
	png += ".png";
	const std::string path = s_->files->resolve(png);
	if (path.empty()) return false;
	int w = 0, h = 0, n = 0;
	unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
	if (!px) return false;
	std::unordered_map<uint32_t, int16_t> byColor;
	for (size_t k = 0; k < s_->campaign.countries.size(); ++k) {
		const CtwCountry& c = s_->campaign.countries[k];
		byColor[uint32_t(c.red) << 16 | uint32_t(c.green) << 8 | uint32_t(c.blue)] = int16_t(k);
	}
	maskW_ = w, maskH_ = h;
	pick_.assign(size_t(w) * size_t(h), -1);
	for (size_t i = 0; i < pick_.size(); ++i) {
		if (px[i * 4 + 3] < 128) continue;
		auto it = byColor.find(uint32_t(px[i * 4]) << 16 | uint32_t(px[i * 4 + 1]) << 8 | uint32_t(px[i * 4 + 2]));
		if (it != byColor.end()) pick_[i] = it->second;
	}
	stbi_image_free(px);
	texKey_ = ~0ull;
	texReady_ = false;
	return true;
}

uint64_t CtwWin::ownershipKey() const {
	const CtwGame& g = *s_->game;
	uint64_t k = 1469598103934665603ull;
	for (size_t n = 0; n < g.nodes.size(); ++n) k = (k ^ uint64_t(g.node_master(int(n)) + 2)) * 1099511628211ull;
	return k;
}

// Every country in its owner's colour (the master's, for a vassal), darker at the borders; the sea and the land
// outside the campaign in two neutral tones.
void CtwWin::rebuildMapTexture() {
	const CtwGame& g = *s_->game;
	const int step = std::max(1, (maskW_ + 1023) / 1024);
	texW_ = maskW_ / step, texH_ = maskH_ / step;
	std::vector<uint8_t> rgba(size_t(texW_) * size_t(texH_) * 4);
	std::vector<uint32_t> owner(s_->campaign.countries.size());
	for (size_t k = 0; k < owner.size(); ++k) {
		const int node = g.find_node(s_->campaign.countries[k].id);
		const int m = node >= 0 ? g.node_master(node) : -1;
		owner[k] = m >= 0 ? tribeColor(m) : argb(255, 150, 140, 118);
	}
	auto id = [&](int x, int y) -> int {
		x = std::clamp(x, 0, texW_ - 1), y = std::clamp(y, 0, texH_ - 1);
		return pick_[size_t(y * step) * size_t(maskW_) + size_t(x * step)];
	};
	for (int y = 0; y < texH_; ++y)
		for (int x = 0; x < texW_; ++x) {
			const int c = id(x, y);
			uint32_t col = c >= 0 ? owner[size_t(c)] : argb(255, 46, 74, 104);
			if (c >= 0 && (id(x + 1, y) != c || id(x, y + 1) != c || id(x - 1, y) != c || id(x, y - 1) != c)) {
				const uint32_t r = (col >> 16 & 255) * 45 / 100, gg = (col >> 8 & 255) * 45 / 100, b = (col & 255) * 45 / 100;
				col = argb(255, int(r), int(gg), int(b));
			}
			uint8_t* p = &rgba[(size_t(y) * size_t(texW_) + size_t(x)) * 4];
			p[0] = uint8_t(col >> 16), p[1] = uint8_t(col >> 8), p[2] = uint8_t(col), p[3] = 255;
		}
	ui_->set_texture("ctw:map", ron::gfx::make_rgba(texW_, texH_, rgba.data(), false), texW_, texH_);
	texReady_ = true;
}

// ---------------------------------------------------------------- text

std::string CtwWin::tribeName(int t) const {
	const CtwGame& g = *s_->game;
	if (t < 0 || size_t(t) >= g.tribes.size()) return "?";
	return g.tribes[size_t(t)].name.empty() ? g.tribes[size_t(t)].key : g.tribes[size_t(t)].name;
}

std::string CtwWin::nodeName(int n) const {
	const CtwGame& g = *s_->game;
	return n >= 0 && size_t(n) < g.nodes.size() ? g.nodes[size_t(n)].name : "?";
}

uint32_t CtwWin::tribeColor(int t) const {
	static const uint8_t kPal[24][3] = {
	    {200, 40, 40},  {40, 90, 210},  {230, 200, 40}, {40, 160, 60},  {150, 60, 190}, {240, 130, 30},
	    {40, 190, 200}, {220, 90, 160}, {120, 80, 40},  {130, 200, 80}, {90, 90, 160},  {200, 160, 120},
	    {160, 30, 90},  {30, 120, 120}, {180, 180, 60}, {100, 140, 220}, {210, 110, 90}, {80, 60, 120},
	    {60, 140, 80},  {230, 170, 200}, {140, 110, 30}, {70, 170, 160}, {190, 70, 50},  {120, 150, 150}};
	const CtwGame& g = *s_->game;
	if (t == g.player_tribe) return argb(255, 245, 245, 245);
	const uint8_t* c = kPal[size_t(std::max(0, t)) % 24];
	return argb(255, c[0], c[1], c[2]);
}

// The popup's localized text: loc_str_array entry `loc` (else the literal text), $NAME<n> replaced by argument n.
std::string CtwWin::popupText(const CtwPopup& p) const {
	std::string t = p.loc >= 0 ? fe_->locString(uint32_t(p.loc), std::string()) : p.text;
	if (t.empty()) t = !p.text.empty() ? p.text : p.kind;
	std::string out;
	for (size_t i = 0; i < t.size();) {
		if (t[i] == '$') {
			size_t j = i + 1;
			while (j < t.size() && std::isupper(uint8_t(t[j]))) ++j;
			size_t k = j;
			while (k < t.size() && std::isdigit(uint8_t(t[k]))) ++k;
			if (k > j && j > i + 1) {
				const size_t a = size_t(std::atoi(t.substr(j, k - j).c_str()));
				out += a < p.args.size() ? p.args[a] : t.substr(i, k - i);
				i = k;
				continue;
			}
		}
		out += t[i++];
	}
	if (p.loc < 0 && !p.args.empty() && t == p.kind)
		for (const std::string& a : p.args) out += " " + a;
	return out;
}

void CtwWin::message(const std::string& s) {
	news_.push_back(s);
	if (news_.size() > 60) news_.erase(news_.begin());
}

// BasePop::exec: a dialog of the front end, its frames run by the app's event loop until a button closes it.
int CtwWin::modal(const std::string& text, const std::vector<std::string>& buttons) {
	if (testing_) {
		std::fprintf(stderr, "ctw modal: %s\n", text.c_str());
		return 0;
	}
	int result = -1;
	bool done = false;
	fe_->openDialog(text, buttons, [&](int b, const std::string&) {
		result = b;
		done = true;
	});
	while (!done && fe_->dialogOpen()) {
		if (!g_pump_frame || !g_pump_frame()) break;
	}
	if (!done && fe_->dialogOpen()) fe_->closeDialog();
	return result;
}

int CtwWin::popup(CtwGame&, const CtwPopup& p) {
	const std::string text = popupText(p);
	message(text);
	int r = 0;
	if (!p.buttons.empty()) {
		std::vector<std::string> labels;
		for (int32_t loc : p.buttons) labels.push_back(fe_->locString(uint32_t(loc), std::string()));
		const int b = modal(text, labels);
		r = b >= 0 && b < int(labels.size()) ? b + 1 : 0;
	} else if (p.yes_no) {
		r = modal(text, {"Yes", "No"}) == 0 ? 0 : -1;
	} else {
		modal(text, {"OK"});
	}
	CtwOp op;
	op.kind = CtwOpKind::Popup, op.a = r;
	s_->journal.ops.push_back(op);
	return r;
}

// ConquestPickCardWin: the player picks one card of several.
int CtwWin::pick_card(CtwGame& g, const std::vector<CtwCard>& cards) {
	if (cards.empty()) return 0;
	std::vector<std::string> b;
	for (const CtwCard& c : cards) b.push_back(g.card_name(c, true));
	const int r = std::clamp(modal("Choose a bonus card.", b), 0, int(cards.size()) - 1);
	CtwOp op;
	op.kind = CtwOpKind::PickCard, op.a = r;
	s_->journal.ops.push_back(op);
	return r;
}

// ---------------------------------------------------------------- the campaign's steps

// ConquestWonderWin: the wonder a wonder card builds.
int CtwWin::pick_wonder(CtwGame& g, const std::vector<int32_t>& wonders) {
	std::vector<std::string> b;
	for (int32_t w : wonders)
		b.push_back(w >= 0 && size_t(w) < g.rules->types.size() ? to_utf8(g.rules->types[size_t(w)].name) : std::to_string(w));
	b.push_back("Cancel");
	int r = modal("Choose the wonder to build.", b);
	if (r < 0 || r >= int(wonders.size())) r = -1;
	CtwOp op;
	op.kind = CtwOpKind::PickWonder, op.a = r;
	s_->journal.ops.push_back(op);
	return r;
}

void CtwWin::tick() {
	if (s_->in_battle || s_->battle_pending) helpVisible_ = false;  // ConquestWin::close: PointerWin::clear
	if (busy_ || mode_ != Mode::Map || !s_->game || s_->in_battle || s_->battle_pending) return;
	busy_ = true;
	CtwGame& g = *s_->game;
	g.ui = this;
	drainErrors();
	// ConquestWin::post_turn_processing: begin_turn (a new turn, or a campaign started or loaded) checks the turn's
	// help pointers once the player's turn is up; the arrows' pointers (draw_links) come with every frame.
	if (g.ret_from_scen < 0 && !g.game_end) {
		if (helpCheckPending_ || g.win.begin_turn) {
			helpCheckPending_ = false;
			g.win.begin_turn = 0;
			checkHelpPointers();
		}
		helpOnArrows();
	}
	if (g.ret_from_scen >= 0 || g.win.picking_node >= 0) piece_ = -1;
	if (g.win.negotiate_with >= 0 && offerWith_ != g.win.negotiate_with) resetOffer(g.win.negotiate_with);
	if (g.game_end) {
		if (!g.win.end_screen_shown) {
			g.win.end_screen_shown = 1;
			std::string t = g.end_game_title.empty() ? std::string("The campaign is over.") : g.end_game_title;
			if (!g.end_game_text.empty()) t += "\n\n" + g.end_game_text;
			message(t);
			modal(t, {"OK"});
		}
	} else if (g.win.negotiate_from >= 0) {
		const CtwDiploOffer& o = g.offer;
		std::string t = "Message from the " + tribeName(g.win.negotiate_from) + ": we propose ";
		t += o.offer_type.empty() ? std::string("an exchange") : o.offer_type;
		t += ".";
		auto list = [&](const std::string& who, int trib, const std::vector<std::string>& terr,
		                const std::vector<std::string>& cards) {
			std::string s;
			if (trib > 0) s += " " + std::to_string(trib) + " tribute;";
			for (const std::string& n : terr) {
				const int k = g.find_node(n);
				s += " " + (k >= 0 ? nodeName(k) : n) + ";";
			}
			for (const std::string& c : cards) s += " " + c + ";";
			return s.empty() ? std::string() : "\n" + who + s;
		};
		t += list("You give:", o.tribe_trib, o.tribe_terr, o.tribe_cards);
		t += list("They give:", o.tribe2_trib, o.tribe2_terr, o.tribe2_cards);
		if (!o.response.empty()) t += "\n\n" + o.response;
		const bool yes = modal(t, {"Accept", "Decline"}) == 0;
		message(t + (yes ? " (accepted)" : " (declined)"));
		CtwOp op;
		op.kind = CtwOpKind::Offer, op.a = yes;
		act(op);
		drainErrors();
	} else if (g.win.picking_node == 1 || g.win.picking_node == 7 || g.win.picking_node == 10) {
		// The player clicks the map (clickNode).
	} else if (g.win.nuke_effect) {
		modal("Nuclear missiles strike their targets.", {"OK"});
		act(op_of(CtwOpKind::FinishNuke));
	} else if (g.win.invade) {
		const CtwNodeLink& lk = g.alink(g.link);
		const std::string t = "The " + tribeName(g.node_master(lk.from)) + " are invading " + nodeName(lk.to) + " from " +
		                      nodeName(lk.from) + ".";
		int b = modal(t, {"Fight", "Offer tribute", "Withdraw"});
		if (b == 1) {
			if (act(op_of(CtwOpKind::Bribe)) == 1) {
				message(t + " They accepted the tribute.");
				b = -2;
			} else {
				b = modal("The invaders refused the tribute.", {"Fight", "Withdraw"});
				if (b == 1) b = 2;
			}
		}
		if (b == 0) {
			act(op_of(CtwOpKind::Fight));
			s_->battle_pending = true;
			if (onBattle) onBattle();
		} else if (b == 2 || b < 0) {
			if (b != -2) {
				message(t + " You withdrew.");
				act(op_of(CtwOpKind::Skip));
			}
		}
	} else if (g.ret_from_scen < 0) {
		// The player's turn.
	} else if (aiPause_-- <= 0) {
		ctw_run_ai_phase(g, 1);
		aiPause_ = 2;
		if (g.ret_from_scen < 0) {
			sel_ = link_ = -1;
			cardSel_.assign(g.leaders[size_t(g.player_tribe)].bonus_cards.size(), 0);
		}
	}
	busy_ = false;
}

void CtwWin::clickNode(int node) {
	CtwGame& g = *s_->game;
	if (busy_ || g.win.negotiate_with >= 0 || g.win.negotiate_from >= 0) return;
	busy_ = true;
	const int32_t mode = g.win.picking_node;
	if (node < 0) {
	} else if (mode == 1) {
		act(op_of(CtwOpKind::PlaceArmy, node));
	} else if (mode == 7) {
		act(op_of(CtwOpKind::RemoveArmy, node));
	} else if (mode == 10) {
		act(op_of(CtwOpKind::NukeTarget, node));
	} else if (g.ret_from_scen < 0 && !g.game_end && !g.win.invade) {
		if (mode >= 0) {
			act(op_of(CtwOpKind::Click, node));  // a card, a purchase, a proposal (ConquestWin::on_left_click)
			if (g.win.negotiate_with >= 0) resetOffer(g.win.negotiate_with);
		} else if (piece_ >= 0) {
			CtwOp op = op_of(CtwOpKind::Drop, piece_);
			op.v = {node};
			const int dropped = piece_;
			piece_ = -1;
			act(op);
			helpAfterOrder(dropped);
			if (g.win.cur_link >= 0) cardSel_.assign(g.leaders[size_t(g.player_tribe)].bonus_cards.size(), 0);
		} else {
			// pick up one of the player's armies there: one without orders first
			const std::vector<CtwPiece>& mine = g.pieces[size_t(g.player_tribe)];
			int best = -1;
			for (size_t i = 0; i < mine.size(); ++i)
				if (mine[i].node == node &&
				    (best < 0 || (mine[size_t(best)].move_node >= 0 || mine[size_t(best)].attack_node >= 0)))
					best = int(i);
			if (best >= 0 && !ctw_piece_can_move(g, best)) {
				const bool overrun =
				    std::find(g.overrun_armies.begin(), g.overrun_armies.end(), best) != g.overrun_armies.end();
				CtwPopup p;
				p.loc = overrun ? 0x319c : 0x31b0;
				error_ = popupText(p), errorFrames_ = 240;
			} else {
				if (best >= 0 && best == g.attacking_piece) hideHelpPointer(-1);  // its attack is taken back
				piece_ = best;
			}
		}
	}
	busy_ = false;
}

void CtwWin::setMode(int mode, int card) {
	CtwGame& g = *s_->game;
	if (busy_) return;
	piece_ = -1;
	const int32_t was = g.win.picking_node;
	CtwOp op = op_of(CtwOpKind::Mode, mode);
	if (card >= 0) op.v = {card};
	act(op);
	if (mode >= 0 && mode != was && g.win.picking_node != mode) error_ = "Nothing can be chosen for this now.", errorFrames_ = 180;
}

void CtwWin::cancelPicking() {
	piece_ = -1;
	CtwGame& g = *s_->game;
	const int32_t m = g.win.picking_node;
	if (m >= 0 && m != 1 && m != 7 && m != 10) act(op_of(CtwOpKind::Mode, -1));
}

void CtwWin::drainErrors() {
	CtwGame& g = *s_->game;
	for (const CtwPopup& p : g.win.errors) {
		error_ = popupText(p);
		errorFrames_ = 240;
		message(error_);
	}
	g.win.errors.clear();
}

void CtwWin::attack() {
	CtwGame& g = *s_->game;
	const int cl = g.win.cur_link;
	if (cl < 0 || size_t(cl) >= g.available_links.size() || g.ret_from_scen >= 0 || busy_) return;
	busy_ = true;
	piece_ = -1;
	CtwOp op;
	op.kind = CtwOpKind::Attack, op.a = cl;
	for (uint8_t c : cardSel_) op.v.push_back(c);
	const CtwNodeLink lk = g.alink(cl);
	const int r = act(op);
	link_ = sel_ = -1;
	busy_ = false;
	if (r == 2) {
		s_->battle_pending = true;
		if (onBattle) onBattle();
	} else if (r == 0) {
		message("The " + tribeName(g.node_master(lk.to)) + " paid tribute rather than fight for " + nodeName(lk.to) + ".");
	} else {
		message(nodeName(lk.to) + " was overrun.");
	}
}

void CtwWin::endTurn() {
	CtwGame& g = *s_->game;
	if (g.ret_from_scen >= 0 || busy_) return;
	cancelPicking();
	busy_ = true;
	if (act(op_of(CtwOpKind::EndTurn)) != 0) link_ = sel_ = -1;
	busy_ = false;
}

int CtwWin::act(CtwOp op) {
	s_->journal.ops.push_back(op);
	return ctw_apply_op(*s_->game, op);
}

// The journal to <saves>/<campaign> - <nation>.ronctw (ConquestSaveGame; ctw_journal.hpp).
void CtwWin::saveCampaign(bool quiet) {
	const CtwGame& g = *s_->game;
	CtwJournal& j = s_->journal;
	j.title = s_->campaign.name + " - " + tribeName(g.player_tribe);
	j.round = g.cur_round;
	j.help_pointers_shown = g.help_pointers_shown;
	if (s_->save_path.empty()) {
		std::string name = g.map_id + " - " + tribeName(g.player_tribe);
		for (char& c : name)
			if (c == '/' || c == '\\' || c == ':') c = '_';
		s_->save_path = (std::filesystem::path(savegame::folder()) / (name + ".ronctw")).string();
	}
	const bool ok = savegame::write_atomic(s_->save_path, ctw_journal_write(j));
	if (!quiet || !ok) modal(ok ? "The campaign is saved." : "The campaign could not be saved to " + s_->save_path, {"OK"});
}

// ConquestLoadGame: the campaign rebuilt from its journal.
void CtwWin::loadCampaign(const std::string& path) {
	std::ifstream in(path, std::ios::binary);
	std::stringstream ss;
	ss << in.rdbuf();
	CtwJournal j;
	std::string err;
	if (!ctw_journal_read(ss.str(), j, &err)) {
		modal("This save could not be read: " + err, {"OK"});
		return;
	}
	auto g = std::make_unique<CtwGame>();
	try {
		s_->campaign = load_ctw_campaign(*s_->files, j.map_file);
		if (!ctw_replay(*g, *s_->files, *s_->rules, *s_->crules, s_->campaign, j, &err)) {
			modal("This save does not match the install's campaign: " + err, {"OK"});
			return;
		}
	} catch (const std::exception& e) {
		modal(std::string("This save could not be loaded: ") + e.what(), {"OK"});
		return;
	}
	g->ui = this;
	s_->game = std::move(g);
	s_->journal = std::move(j);
	s_->save_path = path;
	mode_ = Mode::Map;
	news_.clear();
	sel_ = link_ = -1;
	helpCheckPending_ = true;
	if (!loadMap()) {
		modal("The campaign's map image could not be read.", {"OK"});
		s_->game.reset();
		mode_ = Mode::Pick;
	}
}

// ---------------------------------------------------------------- drawing

void CtwWin::button(const Btn& b, bool hot) {
	const IfaceRect R = b.r.offset(-fe_->originX(), -fe_->originY());
	fe_->popupButton_label_state_font(R, b.label, !b.enabled ? 0 : hot ? 1 : 0, ui_->font(14, -1));
	if (!b.enabled) {
		ui_->next_layer();
		ui_->fill(float(b.r.l), float(b.r.t), float(b.r.w()), float(b.r.h()), argb(140, 0, 0, 0));
	}
}

void CtwWin::draw(int ui_w, int ui_h) {
	ui_w_ = ui_w, ui_h_ = ui_h;
	btns_.clear();
	ui_->next_window();
	ui_->fill(0, 0, float(ui_w), float(ui_h), argb(255, 18, 20, 24));
	ui_->next_layer();
	if (mode_ == Mode::Pick) drawPick(ui_w, ui_h);
	else drawMap(ui_w, ui_h);
	for (size_t i = 0; i < btns_.size(); ++i) {
		ui_->next_layer();
		button(btns_[i], int(i) == hot_);
	}
	if (mode_ == Mode::Map) drawHelpPointer(ui_w, ui_h);
}

void CtwWin::layoutPick(int ui_w, int ui_h) {
	listRect_ = {40, ui_w / 2 - 20, 90, ui_h - 120};
	nationRect_ = {ui_w / 2 + 20, ui_w - 40, 250, ui_h - 200};
}

void CtwWin::drawPick(int ui_w, int ui_h) {
	layoutPick(ui_w, ui_h);
	const int f = ui_->font(14, -1), fb = ui_->font(22, -1);
	ui_->text_centered(fb, "Conquer the World", {0, ui_w, 20, 70}, kWhite, kBlack);
	// The campaigns.
	ui_->fill(float(listRect_.l), float(listRect_.t), float(listRect_.w()), float(listRect_.h()), argb(200, 30, 34, 40));
	ui_->frame(float(listRect_.l), float(listRect_.t), float(listRect_.w()), float(listRect_.h()), argb(255, 120, 110, 80));
	ui_->next_layer();
	const int rowH = 26;
	for (size_t i = 0; i < entries_.size(); ++i) {
		const int y = listRect_.t + 6 + int(i) * rowH;
		if (y + rowH > listRect_.b) break;
		if (int(i) == entry_) ui_->fill(float(listRect_.l + 2), float(y), float(listRect_.w() - 4), float(rowH), argb(255, 90, 80, 40));
		ui_->text(f, entries_[i].name, float(listRect_.l + 10), float(y + 5), kWhite, kBlack);
	}
	if (entries_.empty()) {
		ui_->text(f, "No campaign found in the install's conquest folder.", float(listRect_.l + 10), float(listRect_.t + 10),
		          kWhite, kBlack);
		btns_.push_back({{ui_w / 2 - 80, ui_w / 2 + 80, ui_h - 90, ui_h - 60}, "Back", [this]() {
			                 if (onClose) onClose();
		                 }});
		return;
	}
	if (!saves_.empty()) {
		int sy = listRect_.t + 12 + int(entries_.size()) * rowH;
		ui_->text(f, "Saved campaigns:", float(listRect_.l + 10), float(sy), argb(255, 230, 210, 150), kBlack);
		sy += 24;
		for (const SaveEntry& se : saves_) {
			if (sy + 30 > listRect_.b) break;
			const std::string path = se.path;
			btns_.push_back({{listRect_.l + 10, listRect_.r - 10, sy, sy + 26}, "Load: " + se.title,
			                 [this, path]() { loadCampaign(path); }});
			sy += 30;
		}
	}
	const Entry& e = entries_[size_t(std::clamp(entry_, 0, int(entries_.size()) - 1))];
	// The description, the nations and the difficulty.
	int y = listRect_.t;
	for (const std::string& line : wrap(*ui_, f, e.desc, nationRect_.w())) {
		ui_->text(f, line, float(nationRect_.l), float(y), kWhite, kBlack);
		y += 18;
	}
	nationRect_.t = std::max(nationRect_.t, y + 40);
	ui_->text(f, "Nation:", float(nationRect_.l), float(nationRect_.t - 24), argb(255, 230, 210, 150), kBlack);
	for (size_t i = 0; i < e.nations.size(); ++i) {
		const int ny = nationRect_.t + int(i) * 22;
		if (ny + 22 > nationRect_.b) break;
		if (int(i) == nation_) ui_->fill(float(nationRect_.l), float(ny), float(nationRect_.w()), 22, argb(255, 90, 80, 40));
		ui_->text(f, e.nations[i].second, float(nationRect_.l + 8), float(ny + 3), kWhite, kBlack);
	}
	const int dy = ui_h - 170;
	ui_->text(f, std::string("Difficulty: ") + kDifficulty[difficulty_], float(nationRect_.l), float(dy), kWhite, kBlack);
	btns_.push_back({{nationRect_.l + 200, nationRect_.l + 240, dy - 6, dy + 20}, "<", [this]() {
		                 difficulty_ = std::max(0, difficulty_ - 1);
	                 }});
	btns_.push_back({{nationRect_.l + 250, nationRect_.l + 290, dy - 6, dy + 20}, ">", [this]() {
		                 difficulty_ = std::min(5, difficulty_ + 1);
	                 }});
	btns_.push_back({{ui_w / 2 - 180, ui_w / 2 - 20, ui_h - 90, ui_h - 60}, "Back", [this]() {
		                 if (onClose) onClose();
	                 }});
	btns_.push_back({{ui_w / 2 + 20, ui_w / 2 + 180, ui_h - 90, ui_h - 60}, "Start", [this]() { startCampaign(); }});
}

void CtwWin::layoutMap(int ui_w, int ui_h) {
	panelRect_ = {ui_w - kPanelW, ui_w, 0, ui_h};
	newsRect_ = {0, ui_w - kPanelW, ui_h - 130, ui_h};
	const IfaceRect area{0, ui_w - kPanelW, 0, ui_h - 130};
	const float sc = std::min(float(area.w()) / float(std::max(1, maskW_)), float(area.h()) / float(std::max(1, maskH_)));
	const int w = int(float(maskW_) * sc), h = int(float(maskH_) * sc);
	mapRect_ = {area.l + (area.w() - w) / 2, area.l + (area.w() - w) / 2 + w, area.t + (area.h() - h) / 2,
	            area.t + (area.h() - h) / 2 + h};
}

bool CtwWin::nodeScreen(int node, float* x, float* y) const {
	const CtwGame& g = *s_->game;
	if (node < 0 || size_t(node) >= g.nodes.size()) return false;
	const int k = s_->campaign.find_country(g.nodes[size_t(node)].id);
	if (k < 0 || maskW_ <= 0) return false;
	const CtwCountry& c = s_->campaign.countries[size_t(k)];
	const float sc = float(mapRect_.w()) / float(maskW_);
	*x = float(mapRect_.l) + float(c.x) * sc;
	*y = float(mapRect_.t) + float(c.y) * sc;
	return true;
}

int CtwWin::nodeAt(int x, int y) const {
	if (!mapRect_.contains(x, y) || maskW_ <= 0) return -1;
	const int mx = (x - mapRect_.l) * maskW_ / std::max(1, mapRect_.w());
	const int my = (y - mapRect_.t) * maskH_ / std::max(1, mapRect_.h());
	if (mx < 0 || my < 0 || mx >= maskW_ || my >= maskH_) return -1;
	const int k = pick_[size_t(my) * size_t(maskW_) + size_t(mx)];
	return k < 0 ? -1 : s_->game->find_node(s_->campaign.countries[size_t(k)].id);
}

void CtwWin::drawMap(int ui_w, int ui_h) {
	CtwGame& g = *s_->game;
	layoutMap(ui_w, ui_h);
	const uint64_t key = ownershipKey();
	if (!texReady_ || key != texKey_) {
		rebuildMapTexture();
		texKey_ = key;
	}
	const int f = ui_->font(12, -1), fm = ui_->font(14, -1), fb = ui_->font(18, -1);
	// The map.
	{
		const float l = float(mapRect_.l), t = float(mapRect_.t), r = float(mapRect_.r), b = float(mapRect_.b);
		const float xy[8] = {l, t, r, t, r, b, l, b};
		const float uv[8] = {0, 0, float(texW_), 0, float(texW_), float(texH_), 0, float(texH_)};
		ui_->add_quad("ctw:map", xy, uv, kWhite, ron::gfx::UiType::Normal);
	}
	ui_->next_layer();
	auto dots = [&](float x0, float y0, float x1, float y1, uint32_t c) {
		const float d = std::hypot(x1 - x0, y1 - y0);
		for (float s = 0; s < d; s += 5) {
			const float u = s / std::max(1.0f, d);
			ui_->fill(x0 + (x1 - x0) * u - 1.5f, y0 + (y1 - y0) * u - 1.5f, 3, 3, c);
		}
	};
	const int P0 = g.player_tribe;
	const bool myTurn = g.ret_from_scen < 0 && !g.game_end && g.win.picking_node < 0 && !g.win.invade;
	// The player's orders: moves (green) and the attack (red); the army picked up shows where it may go.
	if (P0 >= 0) {
		const std::vector<CtwPiece>& mine = g.pieces[size_t(P0)];
		for (const CtwPiece& p : mine) {
			float x0, y0, x1, y1;
			if (p.move_node >= 0 && nodeScreen(p.node, &x0, &y0) && nodeScreen(p.move_node, &x1, &y1))
				dots(x0, y0, x1, y1, argb(230, 90, 230, 110));
			if (p.attack_node >= 0 && nodeScreen(p.node, &x0, &y0) && nodeScreen(p.attack_node, &x1, &y1))
				dots(x0, y0, x1, y1, argb(255, 255, 60, 40));
		}
		if (myTurn && piece_ >= 0 && size_t(piece_) < mine.size()) {
			const int at = mine[size_t(piece_)].node;
			float x0, y0;
			if (nodeScreen(at, &x0, &y0))
				for (const CtwNodeLink& lk : g.nodes[size_t(at)].links) {
					float x1, y1;
					if (nodeScreen(lk.to, &x1, &y1)) dots(x0, y0, x1, y1, argb(160, 255, 220, 120));
				}
		}
	}
	if (link_ >= 0 && size_t(link_) < g.available_links.size() && g.win.invade) {
		float x0, y0, x1, y1;
		if (nodeScreen(g.available_links[size_t(link_)].first, &x0, &y0) && nodeScreen(g.alink(link_).to, &x1, &y1))
			dots(x0, y0, x1, y1, argb(255, 255, 60, 40));
	}
	ui_->next_layer();
	// Armies, capitals and names.
	std::vector<int> armies(g.nodes.size(), 0);
	for (const auto& list : g.pieces)
		for (const CtwPiece& p : list)
			if (p.node >= 0 && size_t(p.node) < armies.size()) armies[size_t(p.node)]++;
	for (size_t n = 0; n < g.nodes.size(); ++n) {
		float x, y;
		if (!nodeScreen(int(n), &x, &y)) continue;
		const CtwNode& node = g.nodes[n];
		const bool picked = P0 >= 0 && piece_ >= 0 && size_t(piece_) < g.pieces[size_t(P0)].size() &&
		                    g.pieces[size_t(P0)][size_t(piece_)].node == int(n);
		if (node.is_capital()) ui_->frame(x - 9, y - 9, 18, 18, argb(255, 255, 215, 0));
		if (picked) ui_->frame(x - 12, y - 12, 24, 24, argb(255, 255, 230, 80));
		if (node.card_target > 0 && g.win.picking_node >= 0) {
			ui_->frame(x - 14, y - 14, 28, 28, argb(255, 80, 220, 255));
			ui_->frame(x - 13, y - 13, 26, 26, argb(255, 80, 220, 255));
		}
		if (node.level > 0 && g.win.picking_node == kCtwPickInfra) {  // infrastructure, shown while building
			const std::string lv = "+" + std::to_string(node.level);
			ui_->text(f, lv, x + 10, y - 22, argb(255, 200, 230, 255), kBlack);
		}
		if (node.wonder >= 0) ui_->text(f, "W", x - 18, y - 22, argb(255, 255, 215, 0), kBlack);
		if (node.nukes > 0) ui_->text(f, "N" + std::to_string(node.nukes), x + 10, y + 22, argb(255, 255, 90, 90), kBlack);
		if (armies[n] > 0) {
			const std::string a = std::to_string(armies[n]);
			const int w = ui_->text_width(fm, a) + 8;
			ui_->fill(x - float(w) / 2, y - 8, float(w), 16, argb(220, 0, 0, 0));
			ui_->text_centered(fm, a, {int(x) - w / 2, int(x) + w / 2, int(y) - 8, int(y) + 8}, kWhite, kBlack);
		}
		const int tw = ui_->text_width(f, node.name);
		ui_->text(f, node.name, x - float(tw) / 2, y + 10, kWhite, kBlack);
	}
	// The news.
	ui_->fill(float(newsRect_.l), float(newsRect_.t), float(newsRect_.w()), float(newsRect_.h()), argb(235, 24, 26, 30));
	ui_->next_layer();
	{
		std::vector<std::string> lines;
		for (auto it = news_.rbegin(); it != news_.rend() && lines.size() < 7; ++it)
			for (const std::string& l : wrap(*ui_, f, *it, newsRect_.w() - 20)) {
				if (lines.size() >= 7) break;
				lines.push_back(l);
			}
		int y = newsRect_.t + 8;
		for (const std::string& l : lines) {
			ui_->text(f, l, float(newsRect_.l + 10), float(y), argb(255, 220, 220, 210), kBlack);
			y += 16;
		}
	}
	// The panel.
	ui_->fill(float(panelRect_.l), 0, float(panelRect_.w()), float(ui_h), argb(255, 34, 30, 26));
	ui_->fill(float(panelRect_.l), 0, 2, float(ui_h), argb(255, 120, 100, 60));
	ui_->next_layer();
	const int px = panelRect_.l + 14, pw = panelRect_.w() - 28;
	int y = 14;
	auto line = [&](int font, const std::string& s, uint32_t c = kWhite) {
		for (const std::string& l : wrap(*ui_, font, s, pw)) {
			ui_->text(font, l, float(px), float(y), c, kBlack);
			y += font == fb ? 24 : 18;
		}
	};
	line(fb, s_->campaign.name, argb(255, 240, 215, 140));
	const int P = g.player_tribe;
	line(fm, "Round " + std::to_string(g.cur_round) + ", age " + std::to_string(g.cur_age + 1));
	if (P >= 0) {
		const CtwLeader& L = g.leaders[size_t(P)];
		line(fm, tribeName(P) + " (" + L.name + ")", tribeColor(P));
		line(f, "Tribute " + std::to_string(L.tribute) + "   Armies " + std::to_string(g.num_armies(P)) + "   Territories " +
		             std::to_string(g.nodes_controlled(P, false)));
	}
	y += 8;
	const int32_t mode = g.win.picking_node;
	std::string status;
	if (g.game_end) status = "The campaign is over.";
	else if (mode == 1) status = "Place an army: click one of your territories.";
	else if (mode == 7) status = "Disband an army: click one of your territories.";
	else if (mode == 10) status = "Choose the targets of your nuclear missiles.";
	else if (g.ret_from_scen >= 0) status = "The other nations are moving...";
	else if (g.win.negotiate_with >= 0) status = "Negotiating with the " + tribeName(g.win.negotiate_with) + ".";
	else if (mode == kCtwPickCard) {
		const CtwLeader& L = g.leaders[size_t(P)];
		const int c = g.win.selected_card;
		status = (c >= 0 && size_t(c) < L.bonus_cards.size() ? g.card_name(L.bonus_cards[size_t(c)], true) : std::string("Card")) +
		         ": click a highlighted territory.";
	} else if (mode == kCtwPickInfra) status = "Build infrastructure: click one of your territories.";
	else if (mode == kCtwPickTerritory) status = "Buy a territory: click a highlighted territory.";
	else if (mode == kCtwPickVassal) status = "Make a nation your vassal: click its highlighted capital.";
	else if (mode == kCtwPickPeace) status = "Propose peace or an alliance: click a highlighted nation.";
	else if (mode == kCtwPickWar) status = "Declare war: click a highlighted nation.";
	else if (mode == kCtwPickNegotiate) status = "Negotiate: click the highlighted capital of a nation.";
	else if (mode == kCtwPickNuke) status = "Build a nuclear missile: click one of your territories.";
	else if (piece_ >= 0) status = "Click where this army goes: a territory of yours to move, an enemy's to attack, its own to stay.";
	else status = "Your turn: click one of your armies to move it or to attack.";
	line(f, status, argb(255, 230, 210, 150));
	y += 6;
	const int bw = pw, bh = 26;
	auto addBtn = [&](const std::string& label, std::function<void()> act, bool enabled = true) {
		btns_.push_back({{px, px + bw, y, y + bh}, label, std::move(act), enabled});
		y += bh + 5;
	};
	// two buttons side by side
	auto addPair = [&](const std::string& l1, std::function<void()> a1, bool e1, const std::string& l2,
	                   std::function<void()> a2, bool e2) {
		const int hw = (bw - 6) / 2;
		btns_.push_back({{px, px + hw, y, y + bh}, l1, std::move(a1), e1});
		if (!l2.empty()) btns_.push_back({{px + hw + 6, px + bw, y, y + bh}, l2, std::move(a2), e2});
		y += bh + 5;
	};
	const bool turn = g.ret_from_scen < 0 && !g.game_end && !g.win.invade && mode != 1 && mode != 7 && mode != 10 &&
	                  !g.win.nuke_effect && g.win.negotiate_with < 0 && g.win.negotiate_from < 0;
	if (turn && mode >= 0) addBtn("Cancel", [this]() { setMode(-1); });
	const int cl = g.win.cur_link;
	if (turn && cl >= 0 && size_t(cl) < g.available_links.size()) {
		const CtwNodeLink& lk = g.alink(cl);
		const int def = g.node_master(lk.to);
		line(fm, "Attack " + nodeName(lk.to) + (def >= 0 ? " (" + tribeName(def) + ")" : std::string(" (unclaimed)")) +
		             " from " + nodeName(g.available_links[size_t(cl)].first),
		     argb(255, 255, 120, 90));
		if (!g.battle_info_text.empty()) line(f, g.battle_info_text);
		// The tactical cards to play (ConquestCardWin).
		const CtwLeader& L = g.leaders[size_t(P)];
		if (cardSel_.size() != L.bonus_cards.size()) cardSel_.assign(L.bonus_cards.size(), 0);
		bool any = false;
		for (size_t i = 0; i < L.bonus_cards.size(); ++i) {
			const CtwCard& c = L.bonus_cards[i];
			if (c.type < 0 || size_t(c.type) >= g.crules->bonus_cards.items.size() ||
			    g.crules->bonus_cards.items[size_t(c.type)].data[0] != 0)
				continue;  // strategic
			if (!any) line(f, "Bonus cards for this battle:", argb(255, 230, 210, 150));
			any = true;
			const std::string label = std::string(cardSel_[i] ? "[x] " : "[ ] ") + g.card_name(c, true);
			btns_.push_back({{px, px + bw, y, y + 22}, label, [this, i]() {
				                 CtwGame& gg = *s_->game;
				                 const CtwLeader& LL = gg.leaders[size_t(gg.player_tribe)];
				                 if (i >= cardSel_.size()) return;
				                 if (!cardSel_[i])
					                 for (size_t j = 0; j < cardSel_.size(); ++j)  // one of each card that does not stack
						                 if (j != i && cardSel_[j] && LL.bonus_cards[j].type == LL.bonus_cards[i].type &&
						                     gg.crules->bonus_cards.items[size_t(LL.bonus_cards[i].type)].data[4] == 0)
							                 return;
				                 cardSel_[i] = !cardSel_[i];
			                 }});
			btns_.back().card = int(i);
			y += 26;
		}
		addBtn("Attack!", [this]() { attack(); });
	}
	if (turn) addBtn(cl >= 0 ? "End Turn (no attack)" : "End Turn", [this]() { endTurn(); });
	if (turn) {
		y += 4;
		line(f, "Actions", argb(255, 230, 210, 150));
		const CtwLeader& L = g.leaders[size_t(P)];
		const int cost = ctw_card_cost(g, P);
		addPair("Buy a card (" + std::to_string(cost) + ")", [this]() {
			        cancelPicking();
			        act(op_of(CtwOpKind::BuyCard));
		        }, cost <= L.tribute, "Build up", [this]() { setMode(kCtwPickInfra); }, true);
		for (size_t i = 0; i < L.bonus_cards.size(); ++i) {
			const CtwCard& c = L.bonus_cards[i];
			if (c.type < 0 || size_t(c.type) >= g.crules->bonus_cards.items.size() ||
			    g.crules->bonus_cards.items[size_t(c.type)].data[0] == 0)
				continue;  // tactical
			addBtn("Play: " + g.card_name(c, true), [this, i]() { setMode(kCtwPickCard, int(i)); },
			       g.no_negotiation_text.empty());
			btns_.back().card = int(i);
		}
		y += 4;
		line(f, "Diplomacy", argb(255, 230, 210, 150));
		const bool talks = g.no_negotiation_text.empty();
		addPair("Negotiate", [this]() { setMode(kCtwPickNegotiate); }, talks, "Peace / alliance",
		        [this]() { setMode(kCtwPickPeace); }, true);
		addPair("Buy territory", [this]() { setMode(kCtwPickTerritory); }, true, "Declare war",
		        [this]() { setMode(kCtwPickWar); }, true);
		if (g.allow_vassals) addBtn(g.client_state ? "Buy a client state" : "Buy a vassal", [this]() { setMode(kCtwPickVassal); });
		if (!talks) line(f, g.no_negotiation_text);
		if (g.strategic_nukes) {
			y += 4;
			line(f, "Nuclear arsenal  (DEFCON " + std::to_string(g.defcon_level) + ")", argb(255, 230, 210, 150));
			addPair(g.win.nuke_key_on ? "Key turned" : "Nuclear key", [this]() {
				        cancelPicking();
				        act(op_of(CtwOpKind::NukeKey));
			        }, ctw_nuke_key_enabled(g), "LAUNCH", [this]() {
				        cancelPicking();
				        if (modal("Launch every nuclear missile you have?", {"Launch", "Cancel"}) == 0) act(op_of(CtwOpKind::NukeLaunch));
			        }, ctw_nuke_launch_enabled(g));
			addPair("Build a nuke", [this]() { setMode(kCtwPickNuke); }, ctw_buy_nuke_enabled(g), "Espionage",
			        [this]() {
				        cancelPicking();
				        if (act(op_of(CtwOpKind::Espionage)) == 2) {
					        s_->battle_pending = true;
					        if (onBattle) onBattle();
				        }
			        }, ctw_espionage_enabled(g));
		}
	}
	y = ui_h - 88;
	btns_.push_back({{px, px + bw, y, y + bh}, "Save Campaign", [this]() { saveCampaign(false); }});
	y = ui_h - 50;
	btns_.push_back({{px, px + bw, y, y + bh}, "Main Menu", [this]() {
		                 if (modal("Leave the campaign? It goes on where you left it until you quit the game.",
		                           {"Leave", "Cancel"}) == 0 &&
		                     onClose)
			                 onClose();
	                 }});
	// ConquestWin::draw_errors
	if (errorFrames_ > 0 && !error_.empty()) {
		errorFrames_--;
		ui_->next_layer();
		const int w = std::min(mapRect_.w() - 20, ui_->text_width(fm, error_) + 24);
		const float ex = float(mapRect_.l + (mapRect_.w() - w) / 2), ey = float(std::max(8, mapRect_.t + 8));
		ui_->fill(ex, ey, float(w), 26, argb(230, 90, 20, 16));
		ui_->text_centered(fm, error_, {int(ex), int(ex) + w, int(ey), int(ey) + 26}, kWhite, kBlack);
	}
	drawNegotiation(ui_w, ui_h);
	// The territory under the mouse.
	const int over = g.win.negotiate_with >= 0 ? -1 : nodeAt(mx_, my_);
	if (over >= 0) {
		const CtwNode& n = g.nodes[size_t(over)];
		const int m = g.node_master(over);
		std::string t = n.name + (m >= 0 ? " - " + tribeName(m) : std::string(" - unclaimed"));
		if (n.is_capital() && !n.capital_name.empty()) t += ", capital " + n.capital_name;
		if (n.bonus_card.type >= 0) t += ", card: " + g.card_name(n.bonus_card, true);
		ui_->next_layer();
		const int w = ui_->text_width(f, t) + 12;
		const float tx = float(std::min(mx_ + 16, mapRect_.r - w)), ty = float(my_ + 18);
		ui_->fill(tx, ty, float(w), 20, argb(230, 0, 0, 0));
		ui_->text(f, t, tx + 6, ty + 3, kWhite, kBlack);
	}
}

// ---------------------------------------------------------------- ConquestNegotiateWin (the player's)

void CtwWin::resetOffer(int other) {
	CtwGame& g = *s_->game;
	offer_ = CtwDiploOffer();
	offerWith_ = other;
	negScroll_[0] = negScroll_[1] = 0;
	const std::vector<std::string> types = ctw_offer_types(g, other);
	offer_.offer_type = std::find(types.begin(), types.end(), "exchange") != types.end() || types.empty() ? "exchange" : types[0];
	g.win.negotiate_reply.clear();
}

void CtwWin::propose() {
	CtwGame& g = *s_->game;
	if (g.win.negotiate_with < 0 || busy_) return;
	busy_ = true;
	CtwOp op = ctw_propose_op(offer_);
	s_->journal.ops.push_back(op);
	const int r = ctw_apply_op(g, op);
	busy_ = false;
	const std::string who = tribeName(offerWith_);
	if (r == 1) {
		message("The " + who + " accepted: " + g.win.negotiate_reply);
		modal("The " + who + " accept your offer.\n\n" + g.win.negotiate_reply, {"OK"});
		offerWith_ = -1;
	} else if (r == 0) {
		message("The " + who + " refused: " + g.win.negotiate_reply);
	}
}

void CtwWin::drawNegotiation(int ui_w, int ui_h) {
	CtwGame& g = *s_->game;
	const int other = g.win.negotiate_with;
	if (other < 0) return;
	if (offerWith_ != other) resetOffer(other);
	const int P = g.player_tribe;
	const int W = std::min(820, ui_w - kPanelW - 40), H = std::min(600, ui_h - 60);
	negRect_ = {(ui_w - kPanelW - W) / 2, (ui_w - kPanelW - W) / 2 + W, (ui_h - H) / 2, (ui_h - H) / 2 + H};
	const IfaceRect& R = negRect_;
	ui_->next_layer();
	ui_->fill(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(245, 28, 26, 24));
	ui_->frame(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(255, 160, 130, 70));
	ui_->next_layer();
	const int f = ui_->font(12, -1), fm = ui_->font(14, -1), fb = ui_->font(18, -1);
	static const char* const kStance[] = {"at war", "at peace", "allied", "your vassal"};
	const int st = g.leaders[size_t(P)].stances[size_t(other)];
	ui_->text(fb, "Negotiate with the " + tribeName(other), float(R.l + 16), float(R.t + 12), argb(255, 240, 215, 140), kBlack);
	ui_->text(f, std::string("You are ") + (st >= 0 && st < 4 ? kStance[st] : "?") + ".  Their tribute: " +
	                 std::to_string(g.leaders[size_t(other)].tribute) + ", yours: " + std::to_string(g.leaders[size_t(P)].tribute),
	          float(R.l + 16), float(R.t + 40), kWhite, kBlack);
	// The kind of deal.
	int x = R.l + 16, y = R.t + 62;
	static const std::pair<const char*, const char*> kTypes[] = {
	    {"peace", "Peace"}, {"ally", "Alliance"}, {"vassal", "Vassal"}, {"exchange", "Exchange"}};
	for (const std::string& t : ctw_offer_types(g, other)) {
		std::string label = t;
		for (const auto& k : kTypes)
			if (t == k.first) label = k.second;
		if (t == "vassal" && g.client_state) label = "Client state";
		if (t == offer_.offer_type) label = "> " + label + " <";
		const int w = std::max(110, ui_->text_width(fm, label) + 24);
		btns_.push_back({{x, x + w, y, y + 26}, label, [this, t]() { offer_.offer_type = t; }});
		x += w + 8;
	}
	y += 36;
	// What each side gives: tribute, territories, colonies, cards (fill_offer's lists).
	const int colW = (R.w() - 48) / 2;
	const int listTop = y, listBottom = R.b - 110;
	for (int side = 0; side < 2; ++side) {
		const int tribe = side == 0 ? P : other;
		const int cx = R.l + 16 + side * (colW + 16);
		negCols_[side] = {cx, cx + colW, listTop, listBottom};
		int cy = listTop;
		ui_->text(fm, side == 0 ? "You give" : "You ask for", float(cx), float(cy), argb(255, 230, 210, 150), kBlack);
		cy += 22;
		int& trib = side == 0 ? offer_.tribe_trib : offer_.tribe2_trib;
		const int have = std::max(0, g.leaders[size_t(tribe)].tribute);
		ui_->text(f, "Tribute: " + std::to_string(trib), float(cx), float(cy + 5), kWhite, kBlack);
		int bx = cx + 110;
		for (int d : {-50, -10, 10, 50}) {
			const std::string l = (d > 0 ? "+" : "") + std::to_string(d);
			btns_.push_back({{bx, bx + 46, cy, cy + 22}, l, [&trib, d, have]() { trib = std::clamp(trib + d, 0, have); }});
			bx += 50;
		}
		cy += 30;
		// the toggles, scrolled
		struct Row {
			std::string label;
			std::vector<std::string>* list;
			std::string key;
			bool header;
		};
		std::vector<Row> rows;
		std::vector<std::string>& terr = side == 0 ? offer_.tribe_terr : offer_.tribe2_terr;
		std::vector<std::string>& cols = side == 0 ? offer_.tribe_col : offer_.tribe2_col;
		std::vector<std::string>& cards = side == 0 ? offer_.tribe_cards : offer_.tribe2_cards;
		rows.push_back({"Territories (3 at most)", nullptr, "", true});
		for (const CtwNode& n : g.nodes)
			if (n.owner == tribe && !n.is_capital()) rows.push_back({n.name, &terr, n.id, false});
		bool anyCol = false;
		for (const CtwColonyState& c : g.colonies)
			if (c.owner == tribe) {
				if (!anyCol) rows.push_back({"Colonies (3 at most)", nullptr, "", true});
				anyCol = true;
				rows.push_back({c.name, &cols, c.id, false});
			}
		const CtwLeader& L = g.leaders[size_t(tribe)];
		if (!L.bonus_cards.empty()) rows.push_back({"Bonus cards", nullptr, "", true});
		for (const CtwCard& c : L.bonus_cards) rows.push_back({g.card_name(c, true), &cards, g.card_name(c, false), false});
		const int rowH = 22, visible = std::max(1, (listBottom - cy) / rowH);
		negScroll_[side] = std::clamp(negScroll_[side], 0, std::max(0, int(rows.size()) - visible));
		for (int i = negScroll_[side]; i < int(rows.size()) && cy + rowH <= listBottom; ++i) {
			const Row& r = rows[size_t(i)];
			if (r.header) {
				ui_->text(f, r.label, float(cx), float(cy + 4), argb(255, 200, 190, 160), kBlack);
			} else {
				std::vector<std::string>& l = *r.list;
				const bool on = std::find(l.begin(), l.end(), r.key) != l.end();
				const bool capped = !on && &l != &cards && l.size() >= 3;
				const std::string key = r.key;
				std::vector<std::string>* lp = r.list;
				btns_.push_back({{cx + 8, cx + colW, cy, cy + rowH - 2}, std::string(on ? "[x] " : "[ ] ") + r.label,
				                 [lp, key]() {
					                 auto it = std::find(lp->begin(), lp->end(), key);
					                 if (it != lp->end()) lp->erase(it);
					                 else lp->push_back(key);
				                 },
				                 !capped});
			}
			cy += rowH;
		}
		if (int(rows.size()) > visible)
			ui_->text(f, "(scroll for more)", float(cx + colW - 110), float(listTop + 2), argb(255, 160, 150, 130), kBlack);
	}
	// Their answer, then the buttons.
	int ty = R.b - 100;
	if (!g.win.negotiate_reply.empty())
		for (const std::string& l : wrap(*ui_, fm, "\"" + g.win.negotiate_reply + "\"", R.w() - 32)) {
			ui_->text(fm, l, float(R.l + 16), float(ty), argb(255, 255, 230, 170), kBlack);
			ty += 18;
		}
	const int by = R.b - 40;
	btns_.push_back({{R.l + 16, R.l + 196, by, by + 28}, "Propose", [this]() { propose(); }});
	btns_.push_back({{R.r - 196, R.r - 16, by, by + 28}, "Close", [this]() {
		                 offerWith_ = -1;
		                 act(op_of(CtwOpKind::CloseNegotiation));
	                 }});
}

// ---------------------------------------------------------------- input

bool CtwWin::mouseDown(int x, int y, bool right) {
	mx_ = x, my_ = y;
	if (right) {
		link_ = sel_ = -1;
		if (mode_ == Mode::Map && s_->game && !busy_) cancelPicking();
		return true;
	}
	if (mode_ == Mode::Map && helpMouseDown(x, y)) return true;
	for (Btn& b : btns_)
		if (b.r.contains(x, y)) {
			if (b.enabled && b.act) {
				if (mode_ == Mode::Map) hideHelpPointer(-1);
				fe_->click();
				const auto act = b.act;  // the action may rebuild btns_
				act();
			}
			return true;
		}
	if (mode_ == Mode::Pick) {
		const int rowH = 26;
		if (listRect_.contains(x, y)) {
			const int i = (y - listRect_.t - 6) / rowH;  // (the saves below are buttons)
			if (i >= 0 && i < int(entries_.size()) && i != entry_) entry_ = i, nation_ = 0;
		} else if (nationRect_.contains(x, y) && !entries_.empty()) {
			const int i = (y - nationRect_.t) / 22;
			if (i >= 0 && i < int(entries_[size_t(entry_)].nations.size())) nation_ = i;
		}
		return true;
	}
	if (s_->game) clickNode(nodeAt(x, y));
	return true;
}

void CtwWin::mouseMoved(int x, int y) {
	mx_ = x, my_ = y;
	const int was = hot_;
	hot_ = -1;
	for (size_t i = 0; i < btns_.size(); ++i)
		if (btns_[i].r.contains(x, y)) hot_ = int(i);
	if (hot_ >= 0 && hot_ != was && btns_[size_t(hot_)].card >= 0 && mode_ == Mode::Map && s_->game)
		helpOnCard(btns_[size_t(hot_)].card);
}

void CtwWin::scroll(int x, int y, double notches) {
	if (mode_ != Mode::Map || !s_->game || s_->game->win.negotiate_with < 0) return;
	for (int side = 0; side < 2; ++side)
		if (negCols_[side].contains(x, y)) negScroll_[side] += notches > 0 ? -2 : 2;
}

bool CtwWin::key(const KeyEvent& e) {
	if (!e.down) return false;
	if (e.ch == 27 || e.keyCode == 53) {
		if (mode_ == Mode::Pick) {
			if (onClose) onClose();
		} else {
			link_ = sel_ = -1;
			if (s_->game && !busy_) cancelPicking();
		}
		return true;
	}
	if ((e.ch == '\r' || e.ch == '\n') && mode_ == Mode::Pick) {
		startCampaign();
		return true;
	}
	return false;
}

// ---------------------------------------------------------------- the help pointers (PointerWin)

// conquest.xml CONQUESTWIN: the CONQUESTHELPPOINTER list (name, round, lock), in the order of help.xml's
// CONQUESTHELPPOINTERS entries and of help_pointers_shown's bits.
void CtwWin::loadHelpPointers() {
	helpEntries_.clear();
	try {
		ron::for_each_element(ron::parse_xml(s_->files->read_text("Data/conquest.xml")), "CONQUESTHELPPOINTER",
		                      [&](const ron::XmlElement& e) { helpEntries_.push_back({e.get("name"), e.get_int("round", -1)}); });
	} catch (const std::exception& e) {
		std::fprintf(stderr, "ctw: help pointers: %s\n", e.what());
	}
}

bool CtwWin::nodeXY(int node, int* x, int* y) const {
	const CtwGame& g = *s_->game;
	if (node < 0 || size_t(node) >= g.nodes.size()) return false;
	const int k = s_->campaign.find_country(g.nodes[size_t(node)].id);
	if (k < 0) return false;
	*x = int(s_->campaign.countries[size_t(k)].x), *y = int(s_->campaign.countries[size_t(k)].y);
	return true;
}

// ConquestWin::show_help_pointer: the entry's text ($TRIBE0 / $NUM0 from `arg`), its bit set in help_pointers_shown
// (even with the hints off: PointerWin::exec then shows nothing), unless a pointer is already up.
void CtwWin::showHelpPointer(int index, const HelpTarget& t, const std::string& arg) {
	if (helpVisible_ || index < 0 || size_t(index) >= helpEntries_.size()) return;
	CtwGame& g = *s_->game;
	std::string text = fe_->helpFor(helpEntries_[size_t(index)].name);
	if (!arg.empty())
		for (const char* tag : {"$TRIBE0", "$NUM0"})
			for (size_t p; (p = text.find(tag)) != std::string::npos;) text.replace(p, std::strlen(tag), arg);
	g.help_pointers_shown |= 1u << index;
	helpIndex_ = index;
	if (!prefs::get_int("opt.show_hints", 1) || text.empty()) return;  // player_profile.prefs 0x8000000 "Show Hints"
	helpVisible_ = true;
	helpTarget_ = t;
	helpText_ = text;
}

void CtwWin::hideHelpPointer(int index) {
	if ((helpVisible_ && helpIndex_ == index) || index < 0) helpVisible_ = false;
}

// ConquestWin::check_help_pointers @76d2d0: the pointers of this turn (CONQUESTHELPPOINTER round == num_turns), in
// the original's order. Only the first one shows (show_help_pointer does nothing while one is up). The original
// measures in world coordinates from the player's capital; here the map's (the same nearest node in practice).
void CtwWin::checkHelpPointers() {
	CtwGame& g = *s_->game;
	const int P = g.player_tribe;
	if (P < 0 || helpEntries_.empty()) return;
	const int turn = g.num_turns;
	auto due = [&](int i) { return size_t(i) < helpEntries_.size() && helpEntries_[size_t(i)].round == turn; };
	auto shown = [&](int i) { return ((g.help_pointers_shown >> i) & 1u) != 0; };
	int ox = 0, oy = 0;
	const bool origin = nodeXY(g.leaders[size_t(P)].capital, &ox, &oy);
	auto dist = [&](int node) {
		int x = 0, y = 0;
		if (!origin || !nodeXY(node, &x, &y)) return -1;
		const double dx = double(x - ox), dy = double(y - oy);
		return int(std::sqrt(dx * dx + dy * dy));
	};
	auto nearest_tribe = [&](auto pred) {
		int best = -1, bd = -1;
		for (int k = 0; k < kCtwTribes; ++k) {
			const CtwLeader& L = g.leaders[size_t(k)];
			if (!L.valid || !L.active || !pred(k)) continue;
			const int d = dist(L.capital);
			if (d >= 0 && (best < 0 || d < bd)) best = k, bd = d;
		}
		return best;
	};
	auto nearest_node = [&](auto pred) {
		int best = -1, bd = -1;
		for (size_t n = 0; n < g.nodes.size(); ++n) {
			if (!pred(g.nodes[n], int(n))) continue;
			const int d = dist(int(n));
			if (d >= 0 && (best < 0 || d < bd)) best = int(n), bd = d;
		}
		return best;
	};
	HelpTarget t;
	bool vassal = false;
	if (due(19) && !shown(19) && !shown(20)) {  // HELP_STARTING_VASSAL (_PLURAL for the Soviets' Warsaw Pact)
		const int k = nearest_tribe([&](int k) { return g.leaders[size_t(k)].vassal_of == P; });
		if (k >= 0) {
			t.node = g.leaders[size_t(k)].capital;
			showHelpPointer(g.strategic_nukes && P == 13 && k == 12 ? 20 : 19, t, tribeName(k));
			vassal = true;
		}
	}
	if (!vassal) {
		int ally = -1;
		if (due(17) && !shown(17)) ally = nearest_tribe([&](int k) { return g.leaders[size_t(P)].stances[size_t(k)] == 2; });
		if (ally >= 0) {
			t.node = g.leaders[size_t(ally)].capital;
			showHelpPointer(17, t, tribeName(ally));  // HELP_STARTING_ALLY
		} else if (due(0) && !shown(0) && !g.pieces[size_t(P)].empty()) {
			t.node = g.pieces[size_t(P)][0].node;
			showHelpPointer(0, t);  // HELP_ARMY
		}
	}
	bool spy = false;
	if (g.strategic_nukes && due(21) && !shown(21)) {
		showHelpPointer(21, {-1, -1, "Espionage"});  // HELP_ESPIONAGE
		spy = true;
	}
	if (!g.hide_supply_depots && !spy && due(2) && !shown(2)) {  // HELP_SUPPLY
		const int n = nearest_node([](const CtwNode& c, int) { return (c.flags & kCtwNodeSupplyDepot) != 0; });
		if (n >= 0) showHelpPointer(2, {n, -1, {}});
	}
	if (due(14) && !shown(14)) {  // HELP_RARE_RES
		const int n = nearest_node([](const CtwNode& c, int) { return c.rare_resource >= 0; });
		if (n >= 0) showHelpPointer(14, {n, -1, {}});
	}
	if (due(3) && !shown(3)) {  // HELP_CAPITAL: an enemy's
		const int n = nearest_node([&](const CtwNode& c, int i) { return g.node_master(i) != P && (c.flags & kCtwNodeCapital); });
		if (n >= 0) showHelpPointer(3, {n, -1, {}});
	}
	if (g.no_negotiation_text.empty() && due(4) && !shown(4)) showHelpPointer(4, {-1, -1, "Negotiate"});  // HELP_DIPLO
	if (due(5) && !shown(5)) showHelpPointer(5, {-1, -1, "Buy a card"});                                    // HELP_CARD
	if (due(6) && !shown(6)) showHelpPointer(6, {g.leaders[size_t(P)].capital, -1, {}});                    // HELP_INFRA
	if (due(7) && !shown(7)) showHelpPointer(7, {-1, -1, "Build up"});                                      // HELP_BUY_INFRA
}

// ConquestWin::on_left_click, an army dropped: with an attack, HELP_START at the start button the first time, then
// HELP_BARBARIAN once for an attack on an unclaimed (barbarian) territory.
void CtwWin::helpAfterOrder(int piece) {
	CtwGame& g = *s_->game;
	const int P = g.player_tribe;
	if (P < 0 || piece < 0 || size_t(piece) >= g.pieces[size_t(P)].size()) return;
	const int at = g.pieces[size_t(P)][size_t(piece)].attack_node;
	if (at < 0) return;
	if (!(g.help_pointers_shown & 2u)) showHelpPointer(1, {-1, -1, "Attack!"});
	else if (!(g.help_pointers_shown & (1u << 10)) && g.nodes[size_t(at)].owner < 0) showHelpPointer(10, {-1, -1, "Attack!"});
}

// ConquestWin::draw_links: an army of the player with a move (not the one picked up) shows HELP_MOVE at the middle
// of its arrow; during an attack, an army of the player that can support it (no orders, linked to the target)
// shows HELP_SUPPORT at the middle of its support arrow.
void CtwWin::helpOnArrows() {
	CtwGame& g = *s_->game;
	const int P = g.player_tribe;
	if (P < 0) return;
	const std::vector<CtwPiece>& mine = g.pieces[size_t(P)];
	for (size_t i = 0; i < mine.size(); ++i) {
		const CtwPiece& p = mine[i];
		if ((int(i) != piece_ || g.win.picking_node == 1) && p.move_node >= 0 && !(g.help_pointers_shown & (1u << 13))) {
			showHelpPointer(13, {p.node, p.move_node, {}});
			return;
		}
	}
	if (g.attacking_piece < 0 || size_t(g.attacking_piece) >= mine.size() || (g.help_pointers_shown & (1u << 12))) return;
	const int target = mine[size_t(g.attacking_piece)].attack_node;
	if (target < 0) return;
	for (size_t i = 0; i < mine.size(); ++i) {
		const CtwPiece& p = mine[i];
		if (int(i) == g.attacking_piece || p.moved || p.move_node >= 0 || p.attack_node >= 0 || p.node < 0) continue;
		const auto& links = g.nodes[size_t(p.node)].links;
		if (std::any_of(links.begin(), links.end(), [&](const CtwNodeLink& l) { return l.to == target; })) {
			showHelpPointer(12, {p.node, target, {}});
			return;
		}
	}
}

// ConquestIFace::on_mouse_move over a card: a Wonder of the World card (type 1) shows HELP_WONDER_CARD with
// ctw_wonder_min_civics, another strategic card (data[0]) HELP_STRATEGIC_CARD, a tactical one (data[1])
// HELP_TACTIC_CARD, each once.
void CtwWin::helpOnCard(int card) {
	CtwGame& g = *s_->game;
	const int P = g.player_tribe;
	if (P < 0 || card < 0 || size_t(card) >= g.leaders[size_t(P)].bonus_cards.size()) return;
	const int type = g.leaders[size_t(P)].bonus_cards[size_t(card)].type;
	if (type < 0 || size_t(type) >= g.crules->bonus_cards.items.size()) return;
	const auto& d = g.crules->bonus_cards.items[size_t(type)].data;
	const uint32_t s = g.help_pointers_shown;
	HelpTarget t;
	for (const Btn& b : btns_)
		if (b.card == card) t.button = b.label;
	if (type == 1 && !(s & (1u << 15)))
		showHelpPointer(15, t, std::to_string(ron::sim::ctw::K(g, "ctw_wonder_min_civics")));
	else if (d[0] != 0 && type != 1 && !(s & (1u << 9)))
		showHelpPointer(9, t);
	else if (d[1] != 0 && !(s & (1u << 8)))
		showHelpPointer(8, t);
}

// PointerWin: the hint's text (font 14, text_rect 220 wide), its close button and the "Show Hints" check box, with
// an arrow to what it points at.
void CtwWin::drawHelpPointer(int ui_w, int ui_h) {
	if (!helpVisible_ || mode_ != Mode::Map) return;
	float tx = -1, ty = -1;
	if (!helpTarget_.button.empty()) {
		for (const Btn& b : btns_)
			if (b.label.compare(0, helpTarget_.button.size(), helpTarget_.button) == 0) {
				tx = float(b.r.l), ty = float(b.r.t + b.r.h() / 2);
				break;
			}
	} else {
		float x0, y0;
		if (nodeScreen(helpTarget_.node, &x0, &y0)) {
			float x1, y1;
			if (helpTarget_.node2 >= 0 && nodeScreen(helpTarget_.node2, &x1, &y1)) tx = (x0 + x1) / 2, ty = (y0 + y1) / 2;
			else tx = x0, ty = y0;
		}
	}
	const int f = ui_->font(14, -1), fs = ui_->font(10, -1);
	const ron::FontMetrics* m = ui_->font_metrics(f);
	const int lh = m ? m->line_height : 16;
	const int w = 310, pad = 13;
	const std::vector<std::string> lines = wrap(*ui_, f, helpText_, w - 2 * pad - 20);
	const int h = pad * 2 + int(lines.size()) * lh + 22;
	// Beside the target, away from it by the arrow's length (bg_offset 46, 47), kept on the screen.
	int x = tx < 0 ? (ui_w - kPanelW - w) / 2 : int(tx) + 46, y = ty < 0 ? ui_h / 3 : int(ty) - h - 47;
	if (tx >= 0 && x + w > ui_w - 4) x = int(tx) - 46 - w;
	if (y < 4) y = ty < 0 ? 4 : int(ty) + 47;
	x = std::clamp(x, 4, std::max(4, ui_w - w - 4)), y = std::clamp(y, 4, std::max(4, ui_h - h - 4));
	ui_->next_window();
	if (tx >= 0) {
		const float ax = float(std::clamp(int(tx), x, x + w)), ay = float(std::clamp(int(ty), y, y + h));
		const float d = std::hypot(tx - ax, ty - ay);
		for (float s = 0; s < d; s += 3) {
			const float u = s / std::max(1.0f, d);
			ui_->fill(ax + (tx - ax) * u - 2, ay + (ty - ay) * u - 2, 4, 4, argb(255, 255, 230, 120));
		}
		ui_->fill(tx - 5, ty - 5, 10, 10, argb(255, 255, 230, 120));
	}
	ui_->fill(float(x), float(y), float(w), float(h), argb(240, 44, 38, 30));
	ui_->frame(float(x), float(y), float(w), float(h), argb(255, 200, 170, 100));
	ui_->next_layer();
	helpRect_ = {x, x + w, y, y + h};
	int ly = y + pad;
	for (const std::string& l : lines) {
		ui_->text(f, l, float(x + pad), float(ly), kWhite, kBlack);
		ly += lh;
	}
	helpClose_ = {x + w - 5 - 18, x + w - 5, y + 5, y + 5 + 18};  // but_offset 5, 5; okay 18 x 18
	ui_->fill(float(helpClose_.l), float(helpClose_.t), 18, 18, argb(255, 90, 70, 40));
	ui_->text_centered(f, "x", helpClose_, kWhite, kBlack);
	helpCheck_ = {x + pad, x + pad + 150, y + h - pad - 12, y + h - pad};
	const bool on = prefs::get_int("opt.show_hints", 1) != 0;
	ui_->frame(float(helpCheck_.l), float(helpCheck_.t + 1), 10, 9, kWhite);
	if (on) ui_->fill(float(helpCheck_.l + 2), float(helpCheck_.t + 3), 6, 5, kWhite);
	ui_->text(fs, fe_->tr("Show Hints"), float(helpCheck_.l + 16), float(helpCheck_.t), kWhite, kBlack);
	ui_->next_layer();
}

// PointerWin's clicks: okay closes it, the check box flips "Show Hints" (PointerWin::on_check_clicked); a click
// elsewhere on it is taken.
bool CtwWin::helpMouseDown(int x, int y) {
	if (!helpVisible_ || !helpRect_.contains(x, y)) return false;
	if (helpClose_.contains(x, y)) {
		fe_->click();
		helpVisible_ = false;
	} else if (helpCheck_.contains(x, y)) {
		fe_->click();
		prefs::set_int("opt.show_hints", prefs::get_int("opt.show_hints", 1) ? 0 : 1);
	}
	return true;
}
