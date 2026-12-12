// "Steam Workshop" (WorkshopWin + PaneModManager, workshopwin.cpp in the original; re/decomp/frontwins): the window of
// Data/workshopwin.xml. One tab ("Mod Manager"), the installed mods list (title + priority, enabled white / disabled
// grey, info.xml mods yellow), Enable/Disable, Priority Up / Down, the selected mod's files and Steam tags, and the
// back button, which reads "Reload Assets" once something changed and then reloads the game files.
//
// Mods come from the install's Workshop folder (subscribed mods) and the "ModsDir" preference (local mods, shown with
// " <LOCAL>" like the original's MYMODS storage point). The state lives in the preferences: "ModsOrder" (every mod id,
// priority 1 first) and "ModsEnabled" (the enabled ids, lowest priority first: the order ron::mods::roots_for layers
// them, so priority 1 wins). Unsubscribe and Publish Mod need Steam and stay disabled.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "assets/mods.hpp"
#include "platform.hpp"
#include "ui.hpp"

class WorkshopWin {
public:
	using IfaceRect = ron::IfaceRect;
	// The interface.xml scroll bar pieces (SCROLLCLASS) the lists use.
	struct ScrollArt {
		ron::IfacePiece up, down, back[3], slider[3];
	};
	bool init(const ron::GameFiles& files, ron::gfx::UiRenderer& ui, const std::string& game_dir, const ScrollArt& scroll,
	          std::function<std::string(uint32_t, const std::string&)> loc);
	// Draws the window centred on the 1024 x 768 canvas whose top left is (ox, oy) (UI pixels).
	void draw(int ox, int oy);
	// Input in canvas pixels.
	void mouseMoved(int x, int y);
	void mouseDown(int x, int y);
	void mouseUp(int x, int y);
	void scroll(int x, int y, double notches);
	void key(const KeyEvent& e);

	// Back without changes (false) or after them (true: the prefs are saved, the game files must be reloaded).
	std::function<void(bool reload)> onClose;
	std::function<void(const char* key)> onSound;               // a soundglobals.xml key
	std::function<std::string(const std::string&)> translate;  // String::lookup (the XML button titles)
	std::function<void(const std::string& folder)> openFolder;  // Open Directory

	// Every installed mod (Workshop folder, then the local folder) in priority order, and the ids enabled, for the
	// overlay (lowest priority first).
	static std::vector<ron::mods::Mod> installed(const std::string& game_dir, std::vector<std::string>* enabled_low_first);

private:
	struct Item {
		ron::mods::Mod mod;
		bool local = false, enabled = false, dropdown = false;
		std::vector<std::string> files;  // ModPackage::getCategoryFileList, categories in order
		std::vector<int> tags;           // ModPackage::calculateSteamTags (SteamWorkshopTags)
	};
	struct List {
		IfaceRect rect;  // window pixels
		int top = 0;     // ListBox2::mark
	};
	ron::gfx::UiRenderer* ui_ = nullptr;
	const ron::XmlElement* win_ = nullptr;
	const ron::XmlElement* pane_ = nullptr;
	std::unique_ptr<ron::IfaceLayout> xml_;
	std::function<std::string(uint32_t, const std::string&)> loc_;
	ScrollArt scroll_;
	std::string gameDir_;
	std::vector<Item> items_;  // priority order (priority = index + 1)
	std::vector<std::string> initOrder_, initEnabled_;
	int sel_ = 0;  // WorkshopWin::mSelectedModPriority - 1
	List mods_, files_, tags_;
	IfaceRect border_, main_, tab_, tabText_, buttonBorder_, back_;
	struct Btn {
		std::string name, title;
		IfaceRect rect;
	};
	std::vector<Btn> buttons_;  // the pane's buttons (window pixels)
	int hover_ = -1, pressed_ = -1;  // button index; 100 = back
	int cx_ = 0, cy_ = 0;          // window origin on the 1024 x 768 canvas (input)
	int ox_ = 0, oy_ = 0;          // window origin in UI pixels (drawing)

	ron::IfacePiece piece(const char* name) const;
	bool dirty() const;
	void save() const;
	void scan();
	void select(int i);
	bool enabled(const Btn& b) const;
	void press(const Btn& b);
	void back();
	int hit(int x, int y) const;
	int rows(const List& l) const;
	void drawArea(const IfaceRect& r);
	void drawList(List& l, const std::vector<std::string>& left, const std::vector<std::string>& right,
	              const std::vector<uint32_t>& colors, int selected, bool greyed);
	void drawButton(const Btn& b, int index);
};
