// Conquer the World: the campaign's window (ConquestWin and its popups in the original), drawn by the front end.
// The original shows the campaign on a 3D world map; this window draws the map's country-pick texture (each
// country one colour) recoloured by owner, with the armies, capitals and the player's attack links on it.
//
// Flow (the AI phase, the player's turn, the battles) follows ConquestWin::exec / post_turn_processing through the
// sim/ctw_game.hpp API; the campaign's synchronous popups are modal dialogs run in a nested event loop
// (BasePop::exec). A battle is played by the app as a normal game built from net::ctw_battle_setup; its outcome
// comes back through ctw_read_battle and ctw_battle_finished (docs/ctw-spec.md section 5).
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include "sim/ctw_campaign.hpp"
#include "sim/ctw_game.hpp"
#include "sim/ctw_journal.hpp"
#include "sim/rules.hpp"
#include "ui.hpp"

class FrontEnd;

// The campaign in progress. The app owns it: it outlives the menus and the battles.
struct CtwSession {
	std::unique_ptr<ron::GameFiles> files;
	std::unique_ptr<ron::sim::Rules> rules;
	std::unique_ptr<ron::sim::CtwRules> crules;
	ron::sim::CtwCampaign campaign;
	std::unique_ptr<ron::sim::CtwGame> game;  // null until a campaign starts
	bool battle_pending = false;  // g.battle is set up: the app starts the battle after the frame
	bool in_battle = false;       // the battle is being played
	std::string save_path;        // the campaign's save file (empty: not saved yet)
	ron::sim::CtwJournal journal; // the campaign's setup and the player's decisions (its save)
	// Loads the rules once (the campaign keeps pointers to them).
	bool load(const std::string& dir, std::string* err);
	void autosave();  // the journal to save_path, when the campaign has been saved once
};

class CtwWin : public ron::sim::CtwUi {
public:
	using IfaceRect = ron::IfaceRect;
	bool init(FrontEnd& fe, ron::gfx::UiRenderer& ui, CtwSession& s);
	// Draws on a ui_w x ui_h screen (UI pixels).
	void draw(int ui_w, int ui_h);
	// One step of the campaign between frames (never while drawing): the AI phase and the requests it leaves.
	void tick();
	bool mouseDown(int x, int y, bool right);
	void mouseMoved(int x, int y);
	void scroll(int x, int y, double notches);
	bool key(const KeyEvent& e);
	// Snapshot checks: starts campaign `entry` and runs it to the player's first turn.
	void testStart(int entry);
	std::function<void()> onClose;   // back to the main menu
	std::function<void()> onBattle;  // a battle is set up (battle_pending)

	// CtwUi: the campaign's popups.
	int popup(ron::sim::CtwGame& g, const ron::sim::CtwPopup& p) override;
	int pick_card(ron::sim::CtwGame& g, const std::vector<ron::sim::CtwCard>& cards) override;
	int pick_wonder(ron::sim::CtwGame& g, const std::vector<int32_t>& wonders) override;

private:
	enum class Mode { Pick, Map };
	struct Btn {
		IfaceRect r;
		std::string label;
		std::function<void()> act;
		bool enabled = true;
		int card = -1;  // a bonus card's button (leaders[player].bonus_cards index): the mouse over it may show a hint
	};
	// The campaign list (Pick mode).
	struct Entry {
		std::string file, name, desc;
		std::vector<std::pair<int, std::string>> nations;  // campaign tribe index, name (index -1: random)
	};
	void loadCampaigns();
	void startCampaign();
	void layoutPick(int ui_w, int ui_h);
	void drawPick(int ui_w, int ui_h);
	// The map.
	bool loadMap();
	void rebuildMapTexture();
	uint64_t ownershipKey() const;
	void layoutMap(int ui_w, int ui_h);
	void drawMap(int ui_w, int ui_h);
	int nodeAt(int x, int y) const;  // the node under a screen point, or -1
	bool nodeScreen(int node, float* x, float* y) const;
	void clickNode(int node);
	void attack();
	void endTurn();
	void setMode(int mode, int card = -1);  // a picking mode of the player (ctw_player_set_mode), journaled
	void cancelPicking();                   // a click on the panel ends a mode and drops the army picked up
	void drainErrors();                     // win.errors to the news and the banner
	void drawPanel(int ui_w, int ui_h);
	void drawNegotiation(int ui_w, int ui_h);
	void propose();
	void resetOffer(int other);
	int act(ron::sim::CtwOp op);  // a decision: journaled, then applied
	void saveCampaign(bool quiet);
	void loadCampaign(const std::string& path);
	int modal(const std::string& text, const std::vector<std::string>& buttons);
	std::string popupText(const ron::sim::CtwPopup& p) const;
	std::string tribeName(int t) const;
	std::string nodeName(int n) const;
	uint32_t tribeColor(int t) const;
	void message(const std::string& s);
	void button(const Btn& b, bool hot);
	// The help pointers (ctw_help.cpp): ConquestWin::check_help_pointers / show_help_pointer / hide_help_pointer and
	// the PointerWin they open. A pointer aims at a node, the middle of two nodes (an arrow) or a panel button.
	struct HelpTarget {
		int node = -1, node2 = -1;
		std::string button;  // a panel button's label (its start)
	};
	struct HelpEntry {
		std::string name;  // conquest.xml CONQUESTWIN/CONQUESTHELPPOINTER, its help.xml CONQUESTHELPPOINTERS entry
		int round = -1;    // the turn (num_turns) check_help_pointers shows it at, -1 for an event
	};
	void loadHelpPointers();
	void checkHelpPointers();  // at the start of the player's turn (ConquestWin::begin_turn)
	void showHelpPointer(int index, const HelpTarget& t, const std::string& arg = std::string());
	void hideHelpPointer(int index);  // -1: any
	void helpAfterOrder(int piece);  // ConquestWin::on_left_click: an army given an attack (START / BARBARIAN)
	void helpOnArrows();             // ConquestWin::draw_links: a move or a supporting army's arrow (MOVE / SUPPORT)
	void helpOnCard(int card);       // ConquestIFace::on_mouse_move: the mouse over a card
	bool nodeXY(int node, int* x, int* y) const;  // the node's map coordinates (the country's centre)
	void drawHelpPointer(int ui_w, int ui_h);
	bool helpMouseDown(int x, int y);

	FrontEnd* fe_ = nullptr;
	ron::gfx::UiRenderer* ui_ = nullptr;
	CtwSession* s_ = nullptr;
	Mode mode_ = Mode::Pick;
	int ui_w_ = 1024, ui_h_ = 768;
	int mx_ = -1, my_ = -1;
	std::vector<Btn> btns_;
	int hot_ = -1;
	bool busy_ = false;  // inside tick (a popup's nested frames must not step the campaign again)
	// Pick mode.
	std::vector<Entry> entries_;
	int entry_ = 0, nation_ = 0, difficulty_ = 2;
	IfaceRect listRect_, nationRect_;
	struct SaveEntry {
		std::string path, title;
	};
	std::vector<SaveEntry> saves_;
	// Map mode.
	int texW_ = 0, texH_ = 0, maskW_ = 0, maskH_ = 0;
	std::vector<int16_t> pick_;  // country index per mask texel (-1 sea / none), maskW_ x maskH_
	std::vector<uint32_t> countryColor_;
	uint64_t texKey_ = ~0ull;
	bool texReady_ = false;
	IfaceRect mapRect_, panelRect_, newsRect_;
	int sel_ = -1, link_ = -1;  // the player's selected node, the chosen available link (invasions, previews)
	int piece_ = -1;            // the player's army picked up (pieces index), dropped by the next click
	std::string error_;         // ConquestWin::add_error: the last message, shown for a while
	int errorFrames_ = 0;
	// ConquestNegotiateWin opened by the player: the offer being built.
	ron::sim::CtwDiploOffer offer_;
	int offerWith_ = -1;
	int negScroll_[2] = {0, 0};
	IfaceRect negRect_, negCols_[2];
	std::vector<uint8_t> cardSel_;  // the tactical cards chosen for the next attack (bonus_cards index)
	std::vector<std::string> news_;
	size_t logSeen_ = 0;
	int aiPause_ = 0;
	bool testing_ = false;  // testStart: modals take their first button at once (snapshots have no input)
	// The help pointer (PointerWin pointer_popup).
	std::vector<HelpEntry> helpEntries_;
	int helpIndex_ = -1;  // ConquestWin::last_help_index
	bool helpVisible_ = false;
	HelpTarget helpTarget_;
	std::string helpText_;
	IfaceRect helpRect_, helpClose_, helpCheck_;
	bool helpCheckPending_ = false;  // ConquestWin::clear's begin_turn: a campaign started or loaded
};
