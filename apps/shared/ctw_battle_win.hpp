// Conquer the World: the campaign's windows over one of its battles.
// - ConquestStartWin "Battle Objectives" (conquest.xml CONQUESTSTARTWIN / CONQUESTSTARTWINSM), shown when the battle
//   starts (Game::run) and again from the objectives option (Options::exec OPTION_OBJECTIVES): both sides' tribes,
//   reinforcements, allies and bonus cards played, the style's title and description (Introduction) or the battle
//   script's advice (More Info). Before it, the allies that sent tribute instead of troops (popup 0x3048 / 0x305c).
// - The help pointers Game::run shows after it on a unit of the console leader (PointerWin over the map): the
//   campaign's hero (help_pointers_shown bit 18, loc 0x689c), else, once that one was shown, a special general from a
//   bonus card (bit 16, loc 0x68b0).
// The original draws these with its CtW art; this draws them flat, like the campaign window (ctw_win.cpp).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "assets/iface_layout.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include "sim/ctw_game.hpp"
#include "ui.hpp"

namespace ron::sim {
class Game;
}

class CtwBattleWin {
public:
	using IfaceRect = ron::IfaceRect;
	// loc(offset, fallback): a translated_strings.xml entry; tr(english): a menu string translated.
	std::function<std::string(uint32_t, const std::string&)> loc;
	std::function<std::string(const std::string&)> tr;

	// ConquestStartWin::exec(from_obj): `reopened` from the objectives option (the button reads Close, no notice).
	void open(const ron::sim::CtwGame& g, bool reopened);
	// Game::run after the window: the hero's or the special general's pointer, if not shown yet (bits set even with the
	// hints off, as ConquestWin::show_help_pointer does).
	void showBattlePointer(ron::sim::CtwGame& g, const ron::sim::Game& game, int local);
	bool modal() const { return open_; }  // the battle waits while it is up
	void draw(ron::gfx::UiRenderer& ui, int ui_w, int ui_h,
	          const std::function<bool(float wx, float wy, float& x, float& y)>& project);
	// A press / release on the windows; true when taken.
	bool mouse(int x, int y, bool up);
	bool key(int keyCode);  // Return / Esc close the window

private:
	struct Side {
		std::string name;
		std::vector<std::string> cards, allies;
		int reinforcements = 0;
	};
	void drawObjectives(ron::gfx::UiRenderer& ui, int ui_w, int ui_h);
	void drawSide(ron::gfx::UiRenderer& ui, const Side& s, const std::string& cards_title, int x, int y, int w);
	void drawPointer(ron::gfx::UiRenderer& ui, int ui_w, int ui_h,
	                 const std::function<bool(float wx, float wy, float& x, float& y)>& project);

	bool open_ = false, reopened_ = false, small_ = false;
	std::string notice_;  // the allies' tribute, shown first
	Side player_, opp_;
	bool showOpp_ = true;
	std::string title_, description_, info_;
	int infoText_ = 0;  // ConquestStartWin::info_text: 0 Introduction (title + description), 1 More Info (the advice)
	IfaceRect closeBtn_, infoBtn_, noticeBtn_;
	int pressed_ = -1;
	// The pointer (PointerWin over the battle map).
	bool pointer_ = false;
	std::string pointerText_;
	int pointerWho_ = -1, pointerO_ = -1;
	float pointerX_ = 0, pointerY_ = 0;
	IfaceRect pointerRect_, pointerClose_, pointerCheck_;
	const ron::sim::Game* game_ = nullptr;
};
