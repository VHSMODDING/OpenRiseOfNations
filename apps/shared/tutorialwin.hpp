// "Learn to Play" (TutorialWin, tutorialwin.cpp in the original; re/decomp/frontwins): interface.xml TUTORIALWIN over
// the menu background, filled from scenario/tutorial.xml. The title ribbon (the campaign's name), the scenario ribbon
// ("#n title (year)"), the scenario buttons with their age medals and check marks, the bullet box (title - subtitle,
// context, concepts), the difficulty brackets and labels, the year timeline (the "timeline" slider) and Back.
// Hovering a scenario selects it; a click starts it.
#pragma once
#include <functional>
#include <string>
#include <vector>
#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "assets/strings.hpp"
#include "platform.hpp"
#include "ui.hpp"

class TutorialWin {
public:
	using IfaceRect = ron::IfaceRect;
	// `win` is interface.xml's TUTORIALWIN; `loc` gives translated_strings.xml entries by byte offset.
	bool init(const ron::GameFiles& files, ron::gfx::UiRenderer& ui, const ron::XmlElement* win,
	          std::function<std::string(uint32_t, const std::string&)> loc);
	// Draws the window with its top left at (ox, oy) (UI pixels).
	void draw(int ox, int oy);
	// Input in window pixels.
	void mouseMoved(int x, int y);
	void mouseDown(int x, int y);
	void mouseUp(int x, int y);
	void key(const KeyEvent& e);
	std::function<void(const std::string& scenario)> onStart;  // the scenario's .scx (install-relative)
	std::function<void()> onCancel;
	std::function<void(const char* key)> onSound;  // a soundglobals.xml key
	std::function<std::string(const std::string&)> translate;  // String::lookup (the Back button's title)
	// PlayerProfile::scenario_won: the preference that records a won campaign scenario.
	static std::string wonKey(const std::string& campaign, const std::string& scenario);

private:
	struct Scen {
		std::string title, subtitle, id, file, context;
		std::vector<std::string> concepts;
		int index = -1, age = 0, difficulty = -1, year = 999999;
		bool completed = false;
	};
	ron::gfx::UiRenderer* ui_ = nullptr;
	const ron::XmlElement* win_ = nullptr;
	std::function<std::string(uint32_t, const std::string&)> loc_;
	std::string title_, campaign_;
	std::vector<Scen> scen_;
	std::vector<int> yearList_;  // scenario_index_list: the scenarios with a year (the timeline's ticks)
	std::vector<IfaceRect> buttons_;  // the scenario buttons (window pixels)
	IfaceRect cancel_, slider_;
	int cur_ = 0, prev_ = -1;
	int sliderValue_ = -1;
	int hover_ = -2, pressed_ = -2;  // -1 Back, >= 0 a scenario
	bool dragSlider_ = false;
	int ox_ = 0, oy_ = 0;

	ron::IfacePiece piece(const std::string& name) const;
	IfaceRect rect(const std::string& name) const;
	int caretPos(int value) const;  // Slider::get_caret_pos (slider pixels)
	void setCur(int i);
	void sliderAt(int y);
	void drawVertExpander(const ron::IfacePiece p[3], const IfaceRect& r, int dx, int dy);
	void draw2dExpander(const std::string& prefix, const IfaceRect& r, int dy);
	void wrapCentred(int font, const std::string& text, const IfaceRect& r, uint32_t color);
	int hit(int x, int y) const;
};
