// The renderer side of the scenario scripts (docs/ui-port.md "Script UI"): ronmap's consumer of
// sim::script_presentation (engine/sim/script_ui.hpp). It keeps the MessageWin / AnimNotice / Scene-ping state the
// original's presentation calls build up (messages, chat, feedback / instructions / scenario message, text bubbles,
// notices, pings, objective check boxes, popups, the goal dialog, the game-over line) and draws it through the UI layer
// with the original's fonts, plates, positions, colours and durations (ui-spec 6.6, 6.7; the MessageWin decompiles in
// re/decomp/ui_hud, ScreenArrowSpline / TextBubble / Scene::add_ping in re/decomp/scriptui_render). It never touches the
// simulation: sounds, music, camera moves, selection clears and pauses go back to main.mm through callbacks.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "hud.hpp"
#include "sim/script_ui.hpp"
#include "ui_backend.hpp"

namespace ron::sim {
class Game;
}

namespace scriptview {

// What the view needs from the renderer each frame.
struct Env {
	int ui_w = 0, ui_h = 0;
	int tick = 0;        // Game::graphic_tick: 66 ms wall-clock ticks (durations, blinks)
	double ms = 0;       // wall clock in ms (AnimNotice uses timeGetTime)
	int local = 0;       // the console leader
	const ron::sim::Game* game = nullptr;
	const hud::Hud* hud = nullptr;
	bool hud_visible = true;
	// World point (x, y; ground height added by the callee) -> UI pixels; false when it is behind the camera.
	std::function<bool(float wx, float wy, float& x, float& y)> project;
};

struct Callbacks {
	std::function<void(const std::string& abs_path)> play_voice;  // ScenarioData::sound
	std::function<void()> stop_voice;
	std::function<void(const std::string& mood)> music_mood;
	std::function<void(const std::string& abs_path)> play_effect;  // SoundGlobal one-shots (S_PING ...)
	std::function<void(int kind, int x, int y, int zoom)> camera;   // CameraRequest kinds
	std::function<void()> clear_selection;
	// select_object / select_group (single player): the selection becomes these objects of leader `who`.
	std::function<void(int who, const std::vector<int>& ids)> select_objects;
	std::function<void(bool shown)> show_score;  // ui_show_score / ui_hide_score (stat_win)
	std::function<void(bool on)> pause;
	std::function<void(int option)> highlight_option;  // highlight_option(name): the OptionIndex, -1 unknown
	std::function<void(const std::string& file)> screenshot;
};

class View {
public:
	bool init(const ron::GameFiles& files, const ron::IfaceLayout& layout, std::string& error);

	// Consumes the events posted since the last call (ScriptEvent::seq cursor).
	void consume(const ron::sim::ScriptPresentation& p, const Env& env, const Callbacks& cb);
	// Marks every event posted so far as seen (a resumed save: the replayed frames' events are not shown).
	void skip_events(const ron::sim::ScriptPresentation& p) { last_seq_ = p.next_seq - 1; }
	// Game over from the simulation's event log (victory / defeat of the local leader): the AnimNotice, YOU_WIN /
	// YOU_LOSE and the game-over line.
	// IFaceMainBase::do_notice: queues the AnimNotice of the IFACEMAINBASE piece `image` (TEX_ALERTS) with `text`
	// (empty: icon only). Notices play one at a time.
	void notice(const std::string& image, const std::string& text) { notices_.push_back({image, text}); }
	// A game message (MessageWin::add_message, duration -1 = message_length * 45) from the simulation's event log.
	void game_message(const std::string& text, uint32_t color, const Env& env, int ticks = -1, bool blink = false);
	// MessageWin::add_instructions / add_feedback from the console (empty clears the instructions).
	void set_instructions(const std::string& text) { instructions_ = text; }
	// (feedback_duration: message_length * 45; the colour is MessageWin::feedback_color, RED for most callers)
	void set_feedback(const std::string& text, const Env& env, uint32_t color = 0xFFFF0000) {
		feedback_ = text, feedback_start_ = env.tick, feedback_color_ = color;
	}
	// A TextBubble over a world point (Recycler<TextBubble>::pop + MessageWin::add_message's bubble): `who` colours it.
	void add_bubble(const std::string& text, float x, float y, int who, const Env& env) {
		bubbles_.push_back({text, x, y, env.tick, who});
	}
	// MessageWin::add_event @007e9b70 for a located message: a minimap ping in its colour (ping_times: the
	// profile default, 180 ticks taken as for script pings) and the ANNOUNCE_CIRCLE; the older pings stay.
	void add_event(float x, float y, uint32_t color, const Env& env, bool attack = false);
	// PingSplineGenerator::add_arrow @910100: a ping path (world points, >= 2) drawn as an arrow strip in `color` for
	// `duration` graphic ticks (180), with the add_event of its end point. `preview` replaces the local drag preview.
	void add_ping_arc(const std::vector<std::array<float, 2>>& pts, uint32_t color, const Env& env);
	void set_ping_preview(const std::vector<std::array<float, 2>>& pts, uint32_t color) { preview_ = {pts, color, 0}; }
	// SoundGlobal::play(key) through cb.play_effect.
	void play_global(const std::string& key, const Callbacks& cb);
	uint32_t leader_neon(const Env& env, int who) const { return neon(env, who); }
	uint32_t leader_text(const Env& env, int who) const { return text_color(env, who); }
	void game_over(bool won, const std::string& message, const Env& env, const Callbacks& cb);

	// Screen layers drawn after the HUD (MessageWin::on_redraw, AnimNotice::process_all, ScreenArrowSpline::draw_arrows,
	// the modal windows). `p` may be null (a scenario without scripts: only game-over and pings).
	void draw(ron::backend::UiRenderer& ui, const ron::sim::ScriptPresentation* p, const Env& env);

	// MessageWin::scenario_message_rect of the last draw (get_objectives_*): all zero when no objectives are shown.
	ron::sim::ScriptRect objectives_rect() const { return objectives_rect_; }
	const std::vector<hud::AttackPhase>& attack_phases() const { return attack_phases_; }
	const std::vector<hud::Ping>& pings() const { return pings_; }
	struct Announce {  // MessageWin::add_event's shrinking ANNOUNCE_CIRCLE (8 ticks) on the terrain
		float x = 0, y = 0;
		int tick = 0;
	};
	const std::vector<Announce>& announces() const { return announces_; }

	// Modal windows. The popup is answered by main (a nested event loop while the script waits in BasePop::exec).
	struct Popup {
		std::string text;
		std::vector<std::string> buttons;  // "OK" when the script gave none
		int hover = -1, pressed = -1;
	};
	bool popup_open() const { return popup_open_; }
	void open_popup(const ron::sim::ScriptEvent& e);
	void close_popup() { popup_open_ = false; }
	Popup& popup() { return popup_; }
	int popup_button_at(int x, int y) const;  // after a draw
	bool goal_dialog_open() const { return goals_open_; }
	void close_goal_dialog() { goals_open_ = false; }
	void open_goal_dialog() { goals_open_ = true; }  // OPTION_OBJECTIVES
	bool goal_dialog_close_at(int x, int y) const;
	bool modal() const { return popup_open_ || goals_open_; }
	bool game_is_over() const { return over_; }

private:
	struct Message {
		std::string text, prefix;  // prefix: chat "Name (Nation): " in the sender's text colour
		uint32_t color = 0xFFB4B4B4, prefix_color = 0xFFFFFFFF;
		int start = 0, end = 0;
		bool blink = false;  // ping -5 (Leader::defeat): shown while graphic_tick & 8
	};
	struct Bubble {
		std::string text;
		float x = 0, y = 0;
		int start = 0;
		int color_leader = 0;
	};
	struct Notice {
		std::string image, text;
		double start_ms = -1;  // set when the notice reaches the head of the queue
	};
	struct ObjectiveMark {
		std::string id, text;
		int frame = 0, done_tick = -1;
	};
	void add_message(const std::string& text, uint32_t color, int ticks, const Env& env, const std::string& prefix = {},
	                 uint32_t prefix_color = 0);
	std::vector<std::string> wrap(ron::backend::UiRenderer& ui, int font, const std::string& text, int width) const;
	void scroll_plate(ron::backend::UiRenderer& ui, ron::IfaceRect r, uint32_t tint) const;
	int draw_objectives(ron::backend::UiRenderer& ui, const ron::sim::ScriptPresentation& p, const Env& env, int x, int y);
	void draw_messages(ron::backend::UiRenderer& ui, const Env& env, int x, int y);
	void draw_top_centre(ron::backend::UiRenderer& ui, const ron::sim::ScriptPresentation* p, const Env& env);
	void draw_bubbles(ron::backend::UiRenderer& ui, const ron::sim::ScriptPresentation* p, const Env& env);
	void draw_notices(ron::backend::UiRenderer& ui, const Env& env);
	void draw_arrows(ron::backend::UiRenderer& ui, const ron::sim::ScriptPresentation& p, const Env& env);
	void draw_popup(ron::backend::UiRenderer& ui, const Env& env);
	void draw_goal_dialog(ron::backend::UiRenderer& ui, const Env& env);
	void draw_game_over(ron::backend::UiRenderer& ui, const Env& env);
	std::string sound_file(const std::string& key);  // soundglobals.xml KEY -> soundfiles.xml file (absolute)
	uint32_t neon(const Env& env, int who) const;
	uint32_t text_color(const Env& env, int who) const;

	const ron::GameFiles* files_ = nullptr;
	const ron::IfaceLayout* layout_ = nullptr;
	const ron::XmlElement *rm_el_ = nullptr, *msg_el_ = nullptr, *popup_el_ = nullptr;
	std::string arrow_tex_;
	std::vector<hud::AttackPhase> attack_phases_;
	int arrow_head_px_ = 18;
	uint64_t last_seq_ = 0;
	std::vector<Message> messages_;
	std::string instructions_, feedback_;
	int feedback_start_ = -1000000;
	uint32_t feedback_color_ = 0xFFFF0000;
	int scen_msg_start_ = -1;  // graphic tick print_msg was seen (MessageWin::scenario_clock)
	uint64_t scen_msg_seq_ = 0;
	std::vector<Bubble> bubbles_;
	std::vector<Notice> notices_;
	std::vector<hud::Ping> pings_;
	std::vector<Announce> announces_;
	struct PingArc {
		std::vector<std::array<float, 2>> pts;
		uint32_t color = 0;
		int tick = 0;
	};
	std::vector<PingArc> arcs_;
	PingArc preview_;
	void draw_ping_arcs(ron::backend::UiRenderer& ui, const Env& env);
	void draw_ping_arc(ron::backend::UiRenderer& ui, const PingArc& a, uint32_t color, const Env& env);
	std::vector<ObjectiveMark> marks_;
	ron::sim::ScriptRect objectives_rect_{0, 0, 0, 0};
	bool popup_open_ = false;
	Popup popup_;
	std::vector<ron::IfaceRect> popup_buttons_;
	bool goals_open_ = false;
	ron::IfaceRect goals_ok_;
	bool over_ = false, won_ = false;
	std::string over_text_;
	std::vector<std::pair<std::string, std::vector<std::string>>> globals_;  // soundglobals KEY -> sound tags
	std::vector<std::pair<std::string, std::string>> sound_files_;           // soundfiles tag -> file
	unsigned rng_ = 1;
};

}  // namespace scriptview
