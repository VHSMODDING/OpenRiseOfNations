// Multiplayer > Game Browser on the LAN: NetSearchWin (re/decomp/netsearch, interface.xml NETSEARCHWIN) over the
// menu background. The sessions list box (one entry per game the hosts advertise, "name (players)", refreshed by the
// window's timer), and the button bar: Join (the selected game), Join IP (an address typed in), Create (host a game),
// Observe / Observe IP (no observers in OpenRiseOfNations: disabled) and Back.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "assets/iface_layout.hpp"
#include "net/lan.hpp"
#include "platform.hpp"
#include "ui.hpp"

class NetSearchWin {
public:
	using IfaceRect = ron::IfaceRect;
	// `win` is interface.xml's NETSEARCHWIN; `loc` gives translated_strings.xml entries by byte offset.
	bool init(ron::gfx::UiRenderer& ui, const ron::XmlElement* win, std::function<std::string(uint32_t, const std::string&)> loc);
	void tick();                // NetSearchWin::on_timer: the session list from the adverts heard
	void draw(int ox, int oy);  // the window's top left at (ox, oy) (UI pixels)
	void mouseMoved(int x, int y);
	void mouseDown(int x, int y, int clicks);
	void mouseUp(int x, int y);
	void key(const KeyEvent& e);
	std::function<void(const std::string& address)> onJoin;
	std::function<void()> onJoinIp, onCreate, onCancel;
	std::function<void(const char* key)> onSound;               // a soundglobals.xml key
	std::function<std::string(const std::string&)> translate;  // String::lookup (button titles)
	// Snapshot hook: sessions shown without the network.
	void addTestSession(const std::string& address, const std::string& info);

	// The advert a host sends: its name, the players in the lobby, the map (tab separated).
	static std::string advert(const std::string& name, int players, const std::string& map);

private:
	struct Session {
		std::string address, name, map;
		int players = 0;
	};
	struct Button {
		std::string name, title;
		IfaceRect r;
		bool enabled = true;
	};
	ron::gfx::UiRenderer* ui_ = nullptr;
	const ron::XmlElement* win_ = nullptr;
	std::function<std::string(uint32_t, const std::string&)> loc_;
	std::unique_ptr<ron::net::LanBrowser> browser_;
	std::vector<Session> sessions_, test_;
	std::vector<Button> buttons_;
	IfaceRect window_, border_, back_, list_, stretch_;
	int sel_ = -1, hover_ = kNone, pressed_ = kNone;
	enum { kNone = -100, kEntry = 1000 };

	ron::IfacePiece piece(const std::string& name) const;
	int hit(int x, int y) const;
	void activate(int h);
	int rowH() const { return 20; }
};
