// "Skill Test" (SkillTestWin, skilltestwin.cpp in the original; re/decomp/skilltest): interface.xml SKILLTESTWIN over
// the menu background, filled from scenario/skilltest.xml. The ribbon, the test list (five rows of number and title
// buttons with the up / down arrows), the help box (the test's DESCRIPTION), the rankings scroll (the ten best
// scores of skilltestresults.xml in the player profile, seeded from the file's SCORE_DATA) and Back. Hovering a test
// selects it; a click starts it. The tests' scripts write the player's scores into the same profile file
// (ce_io_lib.bhs save_results: open_file / file_* / close_file).
#pragma once
#include <functional>
#include <string>
#include <vector>
#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "assets/strings.hpp"
#include "platform.hpp"
#include "ui.hpp"

class SkillTestWin {
public:
	using IfaceRect = ron::IfaceRect;
	// `win` is interface.xml's SKILLTESTWIN; `loc` gives translated_strings.xml entries by byte offset.
	bool init(const ron::GameFiles& files, ron::gfx::UiRenderer& ui, const ron::XmlElement* win,
	          std::function<std::string(uint32_t, const std::string&)> loc);
	void draw(int ox, int oy);  // the window's top left at (ox, oy) (UI pixels)
	void mouseMoved(int x, int y);
	void mouseDown(int x, int y);
	void mouseUp(int x, int y);
	void scroll(int dy);
	void key(const KeyEvent& e);
	std::function<void(const std::string& scenario)> onStart;  // the test's .scx (install-relative)
	std::function<void()> onCancel;
	std::function<void(const char* key)> onSound;               // a soundglobals.xml key
	std::function<std::string(const std::string&)> translate;  // String::lookup (the Back button's title)
	std::string playerName;  // the profile name, highlighted in the rankings

private:
	struct Score {
		std::string name;
		int score = -1;
	};
	struct Test {
		std::string title, file, description, scoreName;
		int scoreType = 0;
		std::vector<Score> scores;  // the high_score_list row (at most ten, sorted)
	};
	ron::gfx::UiRenderer* ui_ = nullptr;
	const ron::XmlElement* win_ = nullptr;
	std::function<std::string(uint32_t, const std::string&)> loc_;
	std::vector<Test> tests_;
	std::vector<IfaceRect> select_, number_;  // the visible rows' buttons (window pixels)
	IfaceRect back_, up_, down_;
	std::string backTitle_ = "Back";
	int cur_ = 0, top_ = 0, rows_ = 5;
	int hover_ = kNone, pressed_ = kNone;
	enum { kNone = -100, kBack = -1, kUp = -2, kDown = -3, kNumber = 1000 };

	ron::IfacePiece piece(const std::string& name) const;
	IfaceRect rect(const std::string& name) const;
	void loadRecords();
	int hit(int x, int y) const;
	void start(int test);
	void draw2dExpander(const std::string& prefix, const IfaceRect& r);
	void wrapCentred(int f, const std::string& text, const IfaceRect& r, uint32_t color);
	static std::string formatScore(const Test& t, int score);
};
