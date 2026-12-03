// Options & Profiles (OptionsWin, optionswin.cpp in the original; re/decomp/optionswin): the window of Data/optionswin.xml
// with its six panes (Game, Hotkeys, Mouse, Graphics, Sound, Player), laid out from the file and drawn with its own art.
// Shared by the front end (Main Menu > Options & Profiles) and the game (F11 / the game menu's Options).
//
// The settings live in the preferences (platform.hpp prefs) under "opt.<control name>" (the PlayerProfile prefs fields
// of the original, named after their control), plus "Language", "Resolution", "Fullscreen" and "Hotkey.<NAME>".
// Defaults are PlayerProfile::default_game / default_mouse / default_audio / default_video. OK saves, Cancel drops the
// changes, Reset Defaults resets the current pane.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "assets/strings.hpp"
#include "host.hpp"
#include "platform.hpp"
#include "ui.hpp"

namespace opt {
// A setting's saved value (its default when never saved): the game reads these.
int get(const std::string& name);
bool on(const std::string& name);
int default_value(const std::string& name);
}  // namespace opt

class OptionsWin {
public:
	using IfaceRect = ron::IfaceRect;
	// `ui` must outlive the window; its layout is interface.xml (scroll bars, combo boxes). `in_game` greys what the
	// original disables during a game (the Player pane).
	bool init(const ron::GameFiles& files, ron::gfx::UiRenderer& ui, const ron::StringTables* str, Host* host, bool in_game);
	bool isOpen() const { return open_; }
	void show();
	// Draws the window centred on a ui_w x ui_h screen (UI pixels).
	void draw(int ui_w, int ui_h);
	// Input in UI pixels. mouseDown returns true when the window took the click (always, while open: it is modal).
	bool mouseDown(int x, int y, bool right);
	void mouseMoved(int x, int y);
	void mouseUp(int x, int y);
	void scroll(int x, int y, double notches);
	bool key(const KeyEvent& e);  // true when handled
	void text(const std::string& utf8);

	// Called after OK (saved = true) or Cancel / Esc.
	std::function<void(bool saved)> onClose;
	// The display settings changed (resolution, full screen): the app re-applies them.
	std::function<void()> onDisplay;
	// The language changed (the front end reloads its text; a game shows it from the next start).
	std::function<void()> onLanguage;
	// Text entry for the profile / name buttons (the host opens its own input box and calls back with the text).
	std::function<void(const std::string& prompt, const std::string& initial, std::function<void(const std::string&)> done)> askText;

private:
	enum class Kind { Area, Check, Slider, Combo, Button, List, KeyEdit };
	struct Ctl {
		Kind kind = Kind::Area;
		std::string name, title;
		int id = -1;  // CHECKBOX id: a radio group value / render element
		IfaceRect rect;  // window-relative
		int min = 0, max = 0;
		bool small = false;
	};
	struct Pane {
		std::string tag, title;
		IfaceRect rect;
		std::vector<Ctl> ctls;
	};
	struct Choice {
		std::string label, value;
	};

	void load();             // the saved values into vals_
	void save();             // vals_ into the preferences
	void resetPane(int p);
	int value(const std::string& key) const;
	void set(const std::string& key, int v);
	std::string tr(const std::string& english) const;
	std::string loc(uint32_t offset, const char* fallback) const;
	std::vector<Choice> comboChoices(const Ctl& c) const;
	std::string comboValue(const Ctl& c) const;
	void comboSelect(const Ctl& c, const Choice& ch);
	void button(const Ctl& c);
	bool checked(const Ctl& c) const;
	void toggle(const Ctl& c);
	void sliderAt(const Ctl& c, int x);
	void drawCtl(const Ctl& c, int ox, int oy);
	void drawList(const Ctl& c, int ox, int oy);
	void drawButton(const IfaceRect& r, const std::string& label, bool hot, bool down, bool enabled, bool large);
	int hit(int x, int y);  // control index (pane), or the bottom buttons (-2 ok, -3 reset, -4 cancel), tabs (-10 - i)
	bool enabled(const Ctl& c) const;
	// Hotkeys.
	struct Action {
		int entry;  // kDefaults index of the non-dependent entry
		std::string label;
		int group;  // the KeyMap group bit mask
	};
	void buildActions();
	std::vector<int> visibleActions() const;
	int32_t boundKey(int entry) const;
	// Player.
	std::vector<std::string> split(const std::string& s) const;
	std::string join(const std::vector<std::string>& v) const;

	ron::gfx::UiRenderer* ui_ = nullptr;
	const ron::StringTables* str_ = nullptr;
	Host* host_ = nullptr;
	std::unique_ptr<ron::IfaceLayout> xml_;
	bool in_game_ = false, open_ = false;
	std::vector<Pane> panes_;
	int pane_ = 0;
	IfaceRect win_{0, 880, 0, 600}, border_, main_, firstTab_, firstTabText_, bottom_;
	IfaceRect okRect_, resetRect_, cancelRect_;
	ron::IfacePiece check_[2], checkSmall_[2], btn_[3], tab_[2][3], bbar_[3], large_[3];
	ron::IfacePiece combo_[4], sliderH_[3];
	ron::IfaceBorder border_b_, area_;
	uint32_t bg_ = 0xE0272A2E;
	int ox_ = 0, oy_ = 0;  // window origin on screen
	int hover_ = -1000, pressed_ = -1000;
	int dragSlider_ = -1;
	int openCombo_ = -1;  // control index of the open drop-down
	std::vector<Choice> comboList_;
	int comboTop_ = 0;
	std::map<std::string, int> vals_;
	std::map<std::string, std::string> svals_;  // string settings: Language, Resolution, profiles, hotkeys
	std::vector<std::pair<int, int>> modes_;
	std::vector<ron::Language> langs_;
	// Hotkeys pane.
	std::vector<Action> actions_;
	std::vector<std::string> groupNames_;
	int group_ = 0;  // 0 = all
	int keySel_ = 0, keyTop_ = 0, assignedSel_ = -1;
	int32_t editKey_ = 0;
	bool editFocus_ = false;
	// Player pane.
	int profileSel_ = 0, nameSel_ = 0;
	// Lists: first visible row per list control name.
	std::map<std::string, int> listTop_;
};
