// Conquer the World strategic scripts (docs/ctw-spec.md section 3.6): one BigHugeScript run time holds every
// campaign file (battle, post_turn, links, post_ai, init, strategy, diplo_offer), as the game's global
// script_run_time does; the ScenarioFuncSet builtins the strategic scripts call read and write the CtwGame.
// Sources: ConquestGame::setup_conquest_game @7928c0 (compiling), ConquestLeader::run_strategy_script @79c630,
// ConquestDiploOffer::make_ai_offer @742b20 / transfer @742610 / set_stances @742490, ScenarioFuncSet::ctw_* .
#include <algorithm>
#include <filesystem>

#include "script/bhs_compiler.hpp"
#include "script/bhs_stdlib.hpp"
#include "sim/ctw_internal.hpp"

namespace ron::sim {

struct CtwScripts {
	bhs::Runtime rt;
	Random rand{1};          // game_random of the script utilities (the strategic layer has no game running)
	CtwGame* g = nullptr;    // the game the natives act on (set before every run)
	std::vector<std::string> failed;  // files that did not compile
};

namespace ctw {

using bhs::NativeCall;
using bhs::U16;
using bhs::VP;

namespace {
U16 W(const std::string& s) { return decode_utf8(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
std::string N(const U16& s) { return to_utf8(s); }
VP I(int32_t v) { return bhs::make_int(v); }
VP S(const std::string& s) { return bhs::make_string(W(s)); }

int32_t tribe_of(const CtwGame& g, const U16& s) { return ctw_find_tribe(g, N(s)); }
int32_t node_of(const CtwGame& g, const U16& s) { return g.find_node(N(s)); }
int32_t colony_of(const CtwGame& g, const U16& s) {
	const std::string k = N(s);
	for (size_t i = 0; i < g.colonies.size(); ++i)
		if (iequals(W(g.colonies[i].id), W(k))) return int32_t(i);
	return -1;
}
// ConquestNodes::find is case-insensitive; the builtins that compare ids themselves use String::operator==.
int32_t node_exact(const CtwGame& g, const U16& s) {
	const std::string k = N(s);
	for (size_t i = 0; i < g.nodes.size(); ++i)
		if (g.nodes[i].id == k) return int32_t(i);
	return -1;
}

VP string_array(const std::vector<std::string>& v) {
	auto a = std::make_shared<bhs::Value>();
	a->cls = bhs::Value::Array;
	a->data_type = bhs::TY_STRING_ARRAY;
	auto blank = std::make_shared<bhs::Value>();
	blank->cls = bhs::Value::String;
	blank->data_type = bhs::TY_STRING;
	blank->scope = bhs::SC_VAR;
	a->blank = blank;
	for (const std::string& s : v) {
		VP e = bhs::make_string(W(s), bhs::SC_VAR);
		a->elems.push_back(e);
	}
	return a;
}
void fill_array(const VP& a, const std::vector<std::string>& v) {
	if (!a || a->cls != bhs::Value::Array) return;
	a->elems.clear();
	for (const std::string& s : v) a->elems.push_back(bhs::make_string(W(s), bhs::SC_VAR));
}
std::vector<std::string> read_array(const VP& a) {
	std::vector<std::string> out;
	if (!a || a->cls != bhs::Value::Array) return out;
	for (const VP& e : a->elems) out.push_back(N(bhs::value_string(e.get())));
	return out;
}

// ScriptConquestDiploOffer: the game_structs.bhs struct, members in declaration order.
VP offer_value(const CtwDiploOffer& o) {
	auto v = std::make_shared<bhs::Value>();
	v->cls = bhs::Value::Object;
	v->data_type = bhs::TY_CONQUEST_DIPLO_OFFER;
	v->scope = bhs::SC_VAR;
	auto str = [&](const std::string& s) { v->elems.push_back(bhs::make_string(W(s), bhs::SC_VAR)); };
	auto num = [&](int32_t i) { v->elems.push_back(bhs::make_int(i, bhs::SC_VAR)); };
	auto arr = [&](const std::vector<std::string>& a) {
		VP x = string_array(a);
		x->scope = bhs::SC_VAR;
		v->elems.push_back(x);
	};
	str(o.tribe), str(o.tribe2);
	num(o.accepted), num(o.counter_offer), num(o.tribe_trib), num(o.tribe2_trib), num(o.disable_counter_offer);
	arr(o.tribe_terr), arr(o.tribe2_terr), arr(o.tribe_col), arr(o.tribe2_col), arr(o.tribe_cards), arr(o.tribe2_cards);
	str(o.offer_type), str(o.response), str(o.id);
	return v;
}
void offer_read(const VP& v, CtwDiploOffer& o) {
	if (!v || v->cls != bhs::Value::Object || v->elems.size() < 16) return;
	auto s = [&](int k) { return N(bhs::value_string(v->elems[size_t(k)].get())); };
	auto i = [&](int k) { return bhs::value_int(v->elems[size_t(k)].get()); };
	o.tribe = s(0), o.tribe2 = s(1);
	o.accepted = i(2), o.counter_offer = i(3), o.tribe_trib = i(4), o.tribe2_trib = i(5), o.disable_counter_offer = i(6);
	o.tribe_terr = read_array(v->elems[7]), o.tribe2_terr = read_array(v->elems[8]);
	o.tribe_col = read_array(v->elems[9]), o.tribe2_col = read_array(v->elems[10]);
	o.tribe_cards = read_array(v->elems[11]), o.tribe2_cards = read_array(v->elems[12]);
	o.offer_type = s(13), o.response = s(14), o.id = s(15);
}
void offer_write(const CtwDiploOffer& o, const VP& v) {
	if (!v || v->cls != bhs::Value::Object || v->elems.size() < 16) return;
	const VP n = offer_value(o);
	for (size_t k = 0; k < 16; ++k) {
		if (n->elems[k]->cls == bhs::Value::Array) {
			v->elems[k]->elems = n->elems[k]->elems;
		} else {
			v->elems[k]->i = n->elems[k]->i;
			v->elems[k]->s = n->elems[k]->s;
		}
	}
}

bool compile_file(CtwGame& g, const std::string& path) {
	if (path.empty() || !g.scripts) return false;
	bhs::Runtime& rt = g.scripts->rt;
	const U16 key = bhs::to_u16(path);
	for (const auto& f : rt.files)
		if (f && bhs::ieq(bhs::to_u16(f->source_file), key)) return true;
	if (std::find(g.scripts->failed.begin(), g.scripts->failed.end(), path) != g.scripts->failed.end()) return false;
	bhs::CompileOptions o;
	o.builtins = &rt.registry;
	const GameFiles* files = g.files;
	o.resolve = [files](const std::string& p) -> std::string {
		if (!p.empty() && p[0] == '/' && std::filesystem::exists(p)) return p;
		return files ? files->resolve(p) : std::string();
	};
	bhs::CompileResult r = bhs::compile(path, o);
	if (!r.ok) {
		g.warnings.push_back("ctw: script " + path + ": " + (r.errors.empty() ? std::string("compile failed") : r.errors.front()));
		g.scripts->failed.push_back(path);
		return false;
	}
	for (const bhs::CompiledFile& f : r.files) {
		std::string e;
		if (rt.load_image(f.path, f.image, &e) < 0) {
			g.warnings.push_back("ctw: script " + f.path + ": " + e);
			g.scripts->failed.push_back(path);
			return false;
		}
	}
	return true;
}

void install_natives(CtwScripts& sc);
}  // namespace

// ---------------------------------------------------------------- running
void scripts_init(CtwGame& g) {
	g.scripts = std::make_shared<CtwScripts>();
	g.scripts->g = &g;
	g.scripts->rand.reseed(g.seed);
	bhs::Runtime& rt = g.scripts->rt;
	rt.log = [&g](const std::string& m) {
		if (g.log.size() < 5000) g.log.push_back("script: " + m);
	};
	bhs::StdlibHooks h;
	CtwScripts* sc = g.scripts.get();
	h.rand_get = [sc](int32_t lo, int32_t hi) { return sc->rand.get(lo, hi); };
	h.rand_next = [sc]() { return sc->rand.next(); };
	h.rand_set_seed = [sc](uint32_t s) { sc->rand.reseed(s); };
	h.rand_seed = [sc]() { return sc->rand.seed(); };
	h.debug_print = [](const U16&) {};
	bhs::install_stdlib(rt, h);
	install_natives(*g.scripts);
	if (!compile_file(g, g.battle_script_file)) g.battle_script_file.clear();
	compile_file(g, g.post_turn_script_file);
	compile_file(g, g.links_script_file);
	if (!g.post_ai_script.empty()) compile_file(g, g.post_ai_script);
	if (!g.initialization_script.empty() && compile_file(g, g.initialization_script)) {
		int32_t ret = 0;
		run_script(g, "init_script", {}, &ret);
	}
}

int run_script(CtwGame& g, const std::string& name, const std::vector<std::string>& str_args, int32_t* ret,
               const std::string& compile_first) {
	if (!g.scripts) return bhs::Runtime::kNotFound;
	if (!compile_first.empty() && !compile_file(g, compile_first)) return bhs::Runtime::kError;
	g.scripts->g = &g;
	bhs::Runtime& rt = g.scripts->rt;
	if (!rt.find_script(W(name))) return bhs::Runtime::kNotFound;
	std::vector<VP> args;
	for (const std::string& s : str_args) args.push_back(S(s));
	const int st = rt.run_script(W(name), args);
	if (st == bhs::Runtime::kOk && ret) *ret = rt.ret_int();
	return st;
}

int run_script_int(CtwGame& g, const std::string& name, int32_t arg, int32_t* ret) {
	if (!g.scripts) return bhs::Runtime::kNotFound;
	g.scripts->g = &g;
	bhs::Runtime& rt = g.scripts->rt;
	if (!rt.find_script(W(name))) return bhs::Runtime::kNotFound;
	const int st = rt.run_script(W(name), {I(arg)});
	if (st == bhs::Runtime::kOk && ret) *ret = rt.ret_int();
	return st;
}

int run_strategy_script(CtwGame& g, int who) {
	if (g.strategy_script.empty() || !compile_file(g, g.strategy_script)) return 0;
	ctw_find_available_links(g, who);
	int32_t ret = 0;
	if (run_script(g, "strategy", {ctw_tribe_key(g, who)}, &ret) != bhs::Runtime::kOk) return 0;
	return ret;
}

bool make_ai_offer(CtwGame& g, CtwDiploOffer& o) {
	if (g.diplo_offer_script.empty() || !g.scripts || !compile_file(g, g.diplo_offer_script)) return false;
	g.scripts->g = &g;
	bhs::Runtime& rt = g.scripts->rt;
	VP v = offer_value(o);
	if (rt.run_script(W("diplo_offer"), {v}) != bhs::Runtime::kOk) return false;
	offer_read(v, o);
	return rt.ret_int() != 0;
}

bool make_player_offer(CtwGame& g, CtwDiploOffer& o) {
	if (g.diplo_response_script.empty() || !g.scripts || !compile_file(g, g.diplo_response_script)) return false;
	g.scripts->g = &g;
	bhs::Runtime& rt = g.scripts->rt;
	VP v = offer_value(o);
	if (rt.run_script(W("diplo_response"), {v}) != bhs::Runtime::kOk) {
		g.warnings.push_back("ctw: diplo_response failed");
		return false;
	}
	offer_read(v, o);
	return true;
}

// ConquestLeader::run_diplo_response_script @79b830: no stock script has the five-argument "diplo_response", so the
// run fails and the leaders answer by themselves (1, response and cost unchanged).
int run_diplo_response_script(CtwGame& g, const std::string& offer, int who, int other, std::string* response,
                              int32_t* cost) {
	if (g.diplo_response_script.empty() || !g.scripts || !compile_file(g, g.diplo_response_script)) return 1;
	bhs::Runtime& rt = g.scripts->rt;
	VP r = bhs::make_string(W(*response), bhs::SC_VAR);
	VP c = bhs::make_int(*cost, bhs::SC_VAR);
	const int st = rt.run_script(W("diplo_response"), {S(ctw_tribe_key(g, who)), S(ctw_tribe_key(g, other)), S(offer), c, r});
	if (st != bhs::Runtime::kOk) return 1;
	*cost = bhs::value_int(c.get());
	*response = N(bhs::value_string(r.get()));
	return rt.ret_int();
}

void offer_clear(CtwDiploOffer& o) { o = CtwDiploOffer(); }

int run_battle_override(CtwGame& g, const std::string& from, const std::string& to, const std::string& player,
                        const std::string& enemy, int32_t turn, int32_t age, int32_t terr_str, int32_t reinf,
                        int32_t enemy_reinf, int32_t allies, int32_t enemy_allies, std::string* result) {
	result->clear();
	if (!g.scripts || g.battle_script_file.empty()) return bhs::Runtime::kNotFound;
	g.scripts->g = &g;
	bhs::Runtime& rt = g.scripts->rt;
	if (!rt.find_script(W("battle_override"))) return bhs::Runtime::kNotFound;
	VP info = bhs::make_string(U16(), bhs::SC_VAR), sub1 = bhs::make_string(U16(), bhs::SC_VAR),
	   sub2 = bhs::make_string(U16(), bhs::SC_VAR);
	const int st = rt.run_script(W("battle_override"), {S(from), S(to), S(player), S(enemy), I(turn), I(age), I(terr_str),
	                                                    I(reinf), I(enemy_reinf), I(allies), I(enemy_allies), info, sub1, sub2});
	if (st != bhs::Runtime::kOk) return st;
	if (rt.return_value) *result = N(bhs::value_string(rt.return_value.get()));
	g.battle_info_text = N(bhs::value_string(info.get()));
	return st;
}

void offer_swap_tribes(CtwDiploOffer& o) {
	std::swap(o.tribe, o.tribe2);
	std::swap(o.tribe_trib, o.tribe2_trib);
	std::swap(o.tribe_terr, o.tribe2_terr);
	std::swap(o.tribe_col, o.tribe2_col);
	std::swap(o.tribe_cards, o.tribe2_cards);
}

void offer_transfer(CtwGame& g, CtwDiploOffer& o) {
	const int32_t a = ctw_find_tribe(g, o.tribe), b = ctw_find_tribe(g, o.tribe2);
	if (a < 0 || b < 0) return;
	CtwLeader& la = g.leaders[size_t(a)];
	CtwLeader& lb = g.leaders[size_t(b)];
	o.tribe_trib = (o.tribe_trib < 0 || la.tribute < 0) ? 0 : std::min(o.tribe_trib, la.tribute);
	o.tribe2_trib = (o.tribe2_trib < 0 || lb.tribute < 0) ? 0 : std::min(o.tribe2_trib, lb.tribute);
	lb.tribute += o.tribe_trib - o.tribe2_trib;
	la.tribute += o.tribe2_trib - o.tribe_trib;
	for (const std::string& t : o.tribe_terr) {
		const int32_t n = g.find_node(t);
		if (n >= 0) ctw_transfer_node(g, n, b, -1, true, false), g.win.place_armies_on_exit = 1;
	}
	for (const std::string& t : o.tribe2_terr) {
		const int32_t n = g.find_node(t);
		if (n >= 0) ctw_transfer_node(g, n, a, -1, false, false), g.win.place_armies_on_exit = 1;
	}
	for (const std::string& c : o.tribe_col) {
		const int32_t k = colony_of(g, W(c));
		if (k >= 0) g.colonies[size_t(k)].owner = b;
	}
	for (const std::string& c : o.tribe2_col) {
		const int32_t k = colony_of(g, W(c));
		if (k >= 0) g.colonies[size_t(k)].owner = a;
	}
	auto move_cards = [&](const std::vector<std::string>& names, int from, int to) {
		for (const std::string& name : names) {
			std::vector<CtwCard>& cards = g.leaders[size_t(from)].bonus_cards;
			for (size_t k = 0; k < cards.size(); ++k)
				if (g.card_name(cards[k], false) == name) {
					const CtwCard c = cards[k];
					give_bonus_card(g, to, c);
					cards.erase(cards.begin() + std::ptrdiff_t(k));
					break;
				}
		}
	};
	move_cards(o.tribe_cards, a, b);
	move_cards(o.tribe2_cards, b, a);
}

void offer_set_stances(CtwGame& g, const CtwDiploOffer& o) {
	const int32_t a = ctw_find_tribe(g, o.tribe), b = ctw_find_tribe(g, o.tribe2);
	if (a < 0 || b < 0) return;
	const U16 t = W(o.offer_type);
	if (iequals(t, u"peace")) set_peace(g, a, b, false);
	else if (iequals(t, u"ally")) set_ally(g, a, b, false);
	else if (iequals(t, u"vassal")) set_vassal(g, a, b, false);
	else if (iequals(t, u"war")) set_war(g, a, b, false);
}

// ---------------------------------------------------------------- the builtins
namespace {

// A builtin with an implementation already (the battle host's own).
bool has_native(const bhs::Runtime& rt, const std::string& name, int overload) {
	int k = 0;
	for (const bhs::BuiltinFunc& f : rt.registry.funcs())
		if (f.name8 == name && k++ == overload) return size_t(f.index) < rt.natives.size() && bool(rt.natives[size_t(f.index)]);
	return false;
}

// ScenarioFuncSet's functions on ConquestGame. In a battle (`battle`), the host's own builtins stay, but for its
// campaign stubs (stored values, turn, age, campaign, tribute, times played), which now read the campaign.
void install_natives_into(bhs::Runtime& rt, std::function<CtwGame&()> G, bool battle) {
	static const char* const kStubs[] = {"get_turn", "get_age", "get_ctw_campaign", "get_num_tribute",
	                                     "get_num_times_played", "get_ctw_int", "set_ctw_int", "get_ctw_str",
	                                     "set_ctw_str", "clear_ctw_val"};
	auto def = [&rt, battle](const char* name, bhs::Native fn, int overload = 0) {
		if (battle && has_native(rt, name, overload) &&
		    std::none_of(std::begin(kStubs), std::end(kStubs), [&](const char* k) { return std::string(k) == name; }))
			return;
		rt.set_native(name, std::move(fn), overload);
	};
	auto str = [](NativeCall& c, size_t k) { return c.arg_str(k); };

	// ---- stored values and deals
	def("set_ctw_int", [G](NativeCall& c) {
		CtwGame& g = G();
		const std::string k = N(c.arg_str(0));
		for (auto& e : g.stored_ints)
			if (iequals(W(e.first), W(k))) {
				e.second = c.arg_int(1);
				return VP();
			}
		g.stored_ints.push_back({k, c.arg_int(1)});
		return VP();
	});
	def("get_ctw_int", [G](NativeCall& c) {
		for (const auto& e : G().stored_ints)
			if (iequals(W(e.first), c.arg_str(0))) return I(e.second);
		return I(0);
	});
	def("set_ctw_str", [G](NativeCall& c) {
		CtwGame& g = G();
		const std::string k = N(c.arg_str(0));
		for (auto& e : g.stored_strs)
			if (iequals(W(e.first), W(k))) {
				e.second = N(c.arg_str(1));
				return VP();
			}
		g.stored_strs.push_back({k, N(c.arg_str(1))});
		return VP();
	});
	def("get_ctw_str", [G](NativeCall& c) {
		for (const auto& e : G().stored_strs)
			if (iequals(W(e.first), c.arg_str(0))) return S(e.second);
		return S("");
	});
	def("clear_ctw_val", [G](NativeCall& c) {
		CtwGame& g = G();
		const U16 k = c.arg_str(0);
		g.stored_ints.erase(std::remove_if(g.stored_ints.begin(), g.stored_ints.end(), [&](const auto& e) { return iequals(W(e.first), k); }),
		                    g.stored_ints.end());
		g.stored_strs.erase(std::remove_if(g.stored_strs.begin(), g.stored_strs.end(), [&](const auto& e) { return iequals(W(e.first), k); }),
		                    g.stored_strs.end());
		return VP();
	});
	def("clear_ctw_vals", [G](NativeCall&) {
		G().stored_ints.clear();
		G().stored_strs.clear();
		return VP();
	});
	def("ctw_deal_accepted", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		for (const auto& e : g.diplo_deals)
			if (iequals(W(e.first), c.arg_str(0))) return I(e.second);
		return I(0);
	});
	def("ctw_set_deal_accepted", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		for (auto& e : g.diplo_deals)
			if (iequals(W(e.first), c.arg_str(0))) {
				e.second = c.arg_int(1);
				return I(1);
			}
		g.diplo_deals.push_back({N(c.arg_str(0)), c.arg_int(1)});
		return I(1);
	});

	// ---- game queries
	def("get_turn", [G](NativeCall&) { return I(G().cur_round); });
	def("get_age", [G](NativeCall&) { return I(G().cur_age); });
	def("get_ctw_seed", [G](NativeCall&) { return I(int32_t(G().seed)); });
	def("get_difficulty", [G](NativeCall&) { return I(G().difficulty); });
	def("get_defcon_level", [G](NativeCall&) { return I(G().defcon_level); });
	def("set_defcon_level", [G](NativeCall& c) {
		G().defcon_level = std::clamp(c.arg_int(0), 0, 5);
		return I(1);
	});
	def("get_ctw_campaign", [G](NativeCall&) { return S(G().initialized ? G().map_id : std::string()); });
	def("ctw_get_num_campaign_turns", [G](NativeCall&) {
		const CtwGame& g = G();
		if (!g.initialized) return I(-1);
		return I((g.ending_age - g.starting_age + 1) * g.scen_per_age);
	});
	def("ctw_get_player_nation", [G](NativeCall&) { return S(G().initialized ? ctw_tribe_key(G(), G().player_tribe) : std::string()); });
	def("ctw_last_battle_victory", [G](NativeCall&) { return I(G().initialized ? G().last_battle_victory : -1); });
	def("get_num_active_nations", [G](NativeCall&) {
		const CtwGame& g = G();
		if (!g.initialized) return I(-1);
		int n = 0;
		for (int k = 0; k < kCtwTribes; ++k) n += is_active(g, k);
		return I(n);
	});
	def("ctw_get_active_tribes", [G](NativeCall& c) {
		const CtwGame& g = G();
		std::vector<std::string> v;
		for (int k = 0; k < kCtwTribes; ++k)
			if (is_active(g, k) && g.leaders[size_t(k)].vassal_of < 0) v.push_back(ctw_tribe_key(g, k));
		if (!c.args.empty()) fill_array(c.args[0], v);
		return VP();
	});
	// get_num_times_played @9e6710 (ConquestStyles::get_style_index: category key, style id): the style's
	// times_played, -1 without such a style.
	def("get_num_times_played", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t cat = g.crules->game_cats.find_key(c.arg_str(0));
		if (cat < 0 || size_t(cat) >= g.styles.size()) return I(-1);
		const std::string id = N(c.arg_str(1));
		for (const CtwBattleStyle& s : g.styles[size_t(cat)])
			if (s.id == id) return I(s.times_played);
		return I(-1);
	});

	// ---- nations
	auto two = [G](NativeCall& c, int32_t& a, int32_t& b) {
		a = tribe_of(G(), c.arg_str(0));
		b = tribe_of(G(), c.arg_str(1));
		return a >= 0 && b >= 0;
	};
	def("ctw_is_war", [G, two](NativeCall& c) {
		int32_t a, b;
		if (!G().initialized || !two(c, a, b)) return I(-1);
		return I(G().leaders[size_t(a)].stances[size_t(b)] == 0);
	});
	def("ctw_is_ally", [G, two](NativeCall& c) {
		int32_t a, b;
		if (!G().initialized || !two(c, a, b)) return I(-1);
		return I(G().leaders[size_t(a)].stances[size_t(b)] == 2);
	});
	def("ctw_is_peace", [G, two](NativeCall& c) {
		int32_t a, b;
		if (!G().initialized || !two(c, a, b)) return I(-1);
		const int32_t s = G().leaders[size_t(a)].stances[size_t(b)];
		return I(s == 1 || s == 2);
	});
	def("ctw_is_vassal", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (t < 0) return I(-1);
		return I(G().leaders[size_t(t)].vassal_of >= 0);
	});
	def("ctw_get_master", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (t < 0) return S("");
		const int32_t m = G().leaders[size_t(t)].vassal_of;
		return S(m < 0 ? std::string() : ctw_tribe_key(G(), m));
	});
	def("ctw_is_defeated", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (t < 0) return I(-1);
		return I(!is_active(G(), t));
	});
	auto stance_fn = [G, two](int kind) {
		return [G, two, kind](NativeCall& c) {
			CtwGame& g = G();
			int32_t a, b;
			if (!two(c, a, b) || !is_active(g, a) || !is_active(g, b)) return I(-1);
			set_not_vassal(g, a);
			set_not_vassal(g, b);
			if (kind == 0) set_war(g, a, b, false);
			else if (kind == 1) set_peace(g, a, b, false);
			else set_ally(g, a, b, false);
			return I(1);
		};
	};
	def("ctw_set_war", stance_fn(0));
	def("ctw_set_peace", stance_fn(1));
	def("ctw_set_ally", stance_fn(2));
	def("ctw_set_vassal", [G, two](NativeCall& c) {
		CtwGame& g = G();
		int32_t a, b;
		if (!g.initialized || !two(c, a, b)) return I(-1);
		if (!is_active(g, a) || !is_active(g, b)) return I(-1);
		set_not_vassal(g, a);  // (the game passes a stale leader here; the master stays free in practice)
		set_not_vassal(g, b);
		set_vassal(g, a, b, false);
		return I(1);
	});
	auto buy_fn = [G, two](int kind) {
		return [G, two, kind](NativeCall& c) {
			CtwGame& g = G();
			int32_t a, b;
			if (!g.initialized || !two(c, a, b)) return I(-1);
			bool r = false;
			if (kind == 0) r = buy_war(g, a, b, false);
			else if (kind == 1) r = buy_peace(g, a, b, -1);
			else if (kind == 2) r = buy_ally(g, a, b, -1);
			else r = buy_vassal(g, a, b, -1);
			return I(r ? 1 : 0);
		};
	};
	def("ctw_buy_war", buy_fn(0));
	def("ctw_buy_peace", buy_fn(1));
	def("ctw_buy_ally", buy_fn(2));
	def("ctw_buy_vassal", buy_fn(3));
	def("ctw_get_num_allies", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (!G().initialized || t < 0) return I(-1);
		return I(get_num_allies(G(), t));
	});
	def("get_num_ally", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (!G().initialized || t < 0) return I(-1);
		return I(get_num_allies(G(), t));
	});
	def("ctw_num_adjacent_territories", [G, two](NativeCall& c) {
		int32_t a, b;
		if (!G().initialized || !two(c, a, b)) return I(-1);
		return I(get_num_adjacent(G(), a, b));
	});
	def("ctw_get_nation_capital", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (!g.initialized || !is_active(g, t)) return S("");
		const int32_t cap = g.leaders[size_t(t)].capital >= 0 ? g.leaders[size_t(t)].capital : g.leaders[size_t(t)].capital2;
		return S(cap >= 0 ? g.nodes[size_t(cap)].id : std::string());
	});
	def("ctw_set_leader_name", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (!G().initialized || t < 0) return I(-1);
		G().leaders[size_t(t)].name = N(c.arg_str(1));
		return I(1);
	});
	def("get_num_tribute", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (!G().initialized || t < 0) return I(-1);
		return I(G().leaders[size_t(t)].tribute);
	});
	def("give_ctw_tribute", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (G().initialized && t >= 0) G().leaders[size_t(t)].tribute += c.arg_int(1);
		return I(-1);
	});
	def("give_player_ctw_tribute", [G](NativeCall& c) {
		if (G().initialized && G().player_tribe >= 0) G().leaders[size_t(G().player_tribe)].tribute += c.arg_int(0);
		return I(-1);
	});
	def("get_nation_income", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (!g.initialized || t < 0) return I(-1);
		if (!g.territory_income || g.leaders[size_t(t)].vassal_of >= 0) return I(0);
		int32_t s = 0;
		for (size_t i = 0; i < g.nodes.size(); ++i)
			if (master(g, int(i)) == t) s += node_income(g, int(i));
		return I(s);
	});
	def("get_num_territories", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (!G().initialized || t < 0) return I(-1);
		return I(G().nodes_controlled(t, true));
	});
	def("ctw_reject_bribes", [G](NativeCall&) {
		G().reject_bribe = 1;
		return I(1);
	});
	def("ctw_clear_bribes", [G](NativeCall&) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		for (CtwLeader& a : g.leaders)
			if (a.valid)
				for (int k = 0; k < kCtwTribes; ++k)
					if (g.leaders[size_t(k)].valid) a.no_attack_time[size_t(k)] = 0;
		return I(1);
	});
	def("ctw_ai_no_declare_war", [G, two](NativeCall& c) {
		int32_t a, b;
		if (!two(c, a, b)) return I(-1);
		std::vector<int32_t>& v = G().leaders[size_t(a)].no_declare_war;
		if (std::find(v.begin(), v.end(), b) != v.end()) return I(0);
		v.push_back(b);
		return I(1);
	});
	def("ctw_clear_ai_no_declare_war", [G, two](NativeCall& c) {
		int32_t a, b;
		if (!two(c, a, b)) return I(-1);
		std::vector<int32_t>& v = G().leaders[size_t(a)].no_declare_war;
		v.erase(std::remove(v.begin(), v.end(), b), v.end());
		return I(1);
	});
	def("ctw_enable_gunpowder", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (t < 0) return I(-1);
		G().leaders[size_t(t)].no_gunpowder = 0;
		return I(1);
	});
	def("ctw_disable_gunpowder", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (t < 0) return I(-1);
		G().leaders[size_t(t)].no_gunpowder = 1;
		return I(1);
	});
	def("enable_strategic_rares", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (!G().initialized || t < 0) return I(-1);
		G().leaders[size_t(t)].no_strat_resources = 0;
		return I(1);
	});
	def("disable_strategic_rares", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (!G().initialized || t < 0) return I(-1);
		G().leaders[size_t(t)].no_strat_resources = 1;
		return I(1);
	});

	// ---- cards
	def("give_bonus_card", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (t < 0) return I(-1);
		const CardList list = make_card_list(g, 2, false, true);
		const std::string name = N(c.arg_str(1));
		for (const auto& it : list.items)
			if (g.card_name(it.first, false) == name) {
				give_bonus_card(g, t, it.first);
				return I(1);
			}
		return I(-1);
	});
	def("give_player_bonus_card", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const CardList list = make_card_list(g, 2, false, true);
		const std::string name = N(c.arg_str(0));
		for (const auto& it : list.items)
			if (g.card_name(it.first, false) == name) {
				give_bonus_card(g, g.player_tribe, it.first);
				return I(1);
			}
		return I(-1);
	});
	def("ctw_get_card_value", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const CardList list = make_card_list(g, 2, false, true);
		const std::string name = N(c.arg_str(0));
		for (const auto& it : list.items)
			if (g.card_name(it.first, false) == name) return I(card_data(g, it.first.type, 5));
		return I(-1);
	});
	def("ctw_bonus_card_list", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (!is_active(g, t)) return I(-1);
		std::vector<std::string> v;
		for (const CtwCard& k : g.leaders[size_t(t)].bonus_cards) v.push_back(g.card_name(k, false));
		if (c.args.size() > 1) fill_array(c.args[1], v);
		return I(1);
	});

	// ---- territories and armies
	def("get_territory_owner", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t n = node_exact(g, c.arg_str(0));
		if (n < 0) return S("");
		const int32_t o = g.nodes[size_t(n)].owner;
		return S(o < 0 ? std::string() : ctw_tribe_key(g, o));
	});
	def("get_territory_owner", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t n = node_exact(g, c.arg_str(0));
		if (n < 0) return S("");
		int32_t o = g.nodes[size_t(n)].owner;
		if (c.arg_int(1) != 0 && o >= 0 && g.leaders[size_t(o)].vassal_of >= 0) o = g.leaders[size_t(o)].vassal_of;
		return S(o < 0 ? std::string() : ctw_tribe_key(g, o));
	}, 1);
	def("get_country_owner", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t n = node_exact(g, c.arg_str(0));
		if (n < 0) return S("");
		const int32_t o = g.nodes[size_t(n)].owner;
		return S(o < 0 ? std::string() : ctw_tribe_key(g, o));
	});
	def("get_territory_strength", [G](NativeCall& c) {
		const int32_t n = node_of(G(), c.arg_str(0));
		if (!G().initialized || n < 0) return I(-1);
		return I(G().nodes[size_t(n)].level);
	});
	def("set_territory_strength", [G](NativeCall& c) {
		CtwGame& g = G();
		const int32_t v = c.arg_int(1);
		if (!g.initialized || v < 0 || v >= 9) return I(-1);
		const int32_t n = node_of(g, c.arg_str(0));
		if (n < 0) return I(-1);
		g.nodes[size_t(n)].level = v;
		return I(1);
	});
	def("set_territory_display_name", [G](NativeCall& c) {
		const int32_t n = node_of(G(), c.arg_str(0));
		if (!G().initialized || n < 0) return I(-1);
		G().nodes[size_t(n)].name = N(c.arg_str(1));
		return I(1);
	});
	def("ctw_get_territory_value", [G](NativeCall& c) {
		const int32_t n = node_of(G(), c.arg_str(0));
		if (!G().initialized || n < 0) return I(-1);
		return I(G().nodes[size_t(n)].value);
	});
	def("ctw_territory_list", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (!is_active(g, t)) return I(-1);
		const bool vassals = c.arg_int(2) != 0;
		std::vector<std::string> v;
		for (size_t i = 0; i < g.nodes.size(); ++i) {
			const int32_t o = vassals ? master(g, int(i)) : g.nodes[i].owner;
			if (o == t) v.push_back(g.nodes[i].id);
		}
		if (c.args.size() > 1) fill_array(c.args[1], v);
		return I(1);
	});
	def("ctw_give_territory", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(1));
		const int32_t n = node_of(g, c.arg_str(0));
		if (t < 0 || n < 0) return I(-1);
		ctw_transfer_node(g, n, t, -1, !c.arg_str(2).empty(), false);
		return I(1);
	});
	def("ctw_territory_has_army", [G](NativeCall& c) {
		const int32_t n = node_of(G(), c.arg_str(0));
		if (!G().initialized || n < 0) return I(-1);
		return I(has_army(G(), n));
	});
	def("ctw_give_army", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(0));
		const int32_t n = node_of(g, c.arg_str(1));
		if (t < 0 || n < 0 || has_army(g, n) || master(g, n) != t) return I(-1);
		ctw_add_army(g, n, true);
		g.no_new_armies = 1;
		return I(1);
	});
	def("ctw_remove_army", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(0));
		const int32_t n = node_of(g, c.arg_str(1));
		if (t < 0 || n < 0 || !has_army(g, n) || master(g, n) != t) return I(-1);
		remove_army(g, n);
		g.no_new_armies = 1;
		return I(1);
	});
	def("ctw_remove_all_armies", [G](NativeCall& c) {
		CtwGame& g = G();
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (!g.initialized || t < 0) return I(-1);
		remove_all(g, t);
		g.no_new_armies = 1;
		if (win_visible(g) && g.win.picking_node == 1) g.win.picking_node = -1;
		return I(1);
	});
	def("ctw_add_link", [G](NativeCall& c) {
		CtwGame& g = G();
		const int32_t a = node_exact(g, c.arg_str(0)), b = node_exact(g, c.arg_str(1));
		if (a < 0 || b < 0 || master(g, a) != g.player_tribe || !has_army(g, a)) return I(-1);
		for (size_t k = 0; k < g.nodes[size_t(a)].links.size(); ++k)
			if (g.nodes[size_t(a)].links[k].to == b) {
				g.available_links.push_back({a, int32_t(k)});
				return I(1);
			}
		return I(-1);
	});
	def("ctw_territory_link", [G](NativeCall& c) {
		const int32_t a = node_of(G(), c.arg_str(0)), b = node_of(G(), c.arg_str(1));
		if (a < 0 || b < 0) return I(-1);
		return I(has_link_to(G(), a, b));
	});
	def("ctw_territory_captured", [G](NativeCall& c) {
		const CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t n = node_of(g, c.arg_str(0));
		if (n < 0 && !c.arg_str(0).empty()) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(1));
		if (t < 0) return I(-1);
		for (const CtwNewsItem& it : g.news)
			if (it.type == 0 && it.tribe2 == t && (n < 0 || it.node2 == n)) return I(1);
		return I(0);
	});
	def("ctw_territory_captured", [G](NativeCall& c) {
		const CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t n = node_of(g, c.arg_str(0));
		if (n < 0 && !c.arg_str(0).empty()) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(1)), att = tribe_of(g, c.arg_str(2));
		if (t < 0 || att < 0) return I(-1);
		for (const CtwNewsItem& it : g.news)
			if (it.type == 0 && it.tribe2 == t && it.tribe == att && (n < 0 || it.node2 == n)) return I(1);
		return I(0);
	}, 1);
	auto no_attack_fn = [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (t < 0) return I(-1);
		int32_t r = -1;
		for (size_t i = 0; i < g.nodes.size(); ++i)
			for (size_t k = 1; k < c.args.size(); ++k)
				if (g.nodes[i].id == N(c.arg_str(k))) {
					g.leaders[size_t(t)].no_attack.push_back(int32_t(i));
					r = 1;
					break;
				}
		return I(r);
	};
	for (int k = 0; k < 4; ++k) def("set_no_attack", no_attack_fn, k);
	def("ctw_ai_move_army", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(0));
		const int32_t a = node_of(g, c.arg_str(1)), b = node_of(g, c.arg_str(2));
		if (t < 0 || a < 0 || b < 0) return I(-1);
		if (master(g, a) != t || master(g, b) != t || has_army(g, b) || !has_army(g, a)) return I(0);
		move_army(g, a, b);
		return I(1);
	});
	def("ctw_ai_set_attack", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		const int32_t a = node_of(g, c.arg_str(1)), b = node_of(g, c.arg_str(2));
		if (a < 0 || b < 0) return I(-1);
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (t < 0) return I(-1);
		const int32_t mb = master(g, b);
		if (master(g, a) == t && (mb < 0 || g.leaders[size_t(t)].stances[size_t(mb)] == 0) && has_current_link_to(g, a, b) &&
		    has_available_armies(g, a, true)) {
			const int32_t li = find_link_index(g, a, b);
			int32_t list = t;
			g.attacking_piece = get_army(g, a, &list);
			g.attacking_tribe = list;
			g.leaders[size_t(list)].attack_link = li;
			g.link = li;
			return I(1);
		}
		return I(0);
	});
	def("get_attack_from", [G](NativeCall&) {
		const CtwGame& g = G();
		if (g.link < 0 || size_t(g.link) >= g.available_links.size()) return S("");
		return S(g.nodes[size_t(g.alink(g.link).from)].id);
	});
	def("get_attack_to", [G](NativeCall&) {
		const CtwGame& g = G();
		if (g.link < 0 || size_t(g.link) >= g.available_links.size()) return S("");
		return S(g.nodes[size_t(g.alink(g.link).to)].id);
	});

	// ---- colonies
	def("get_colony_owner", [G](NativeCall& c) {
		const int32_t k = colony_of(G(), c.arg_str(0));
		if (k < 0) return S("");
		const int32_t o = G().colonies[size_t(k)].owner;
		return S(o < 0 ? std::string() : ctw_tribe_key(G(), o));
	});
	def("ctw_give_colony", [G](NativeCall& c) {
		if (!G().initialized) return I(-1);
		const int32_t t = tribe_of(G(), c.arg_str(1));
		const int32_t k = colony_of(G(), c.arg_str(0));
		if (t < 0 || k < 0) return I(-1);
		G().colonies[size_t(k)].owner = t;
		return I(1);
	});
	def("ctw_remove_colony", [G](NativeCall& c) {
		const int32_t k = colony_of(G(), c.arg_str(0));
		if (!G().initialized || k < 0) return I(-1);
		G().colonies[size_t(k)].owner = -1;
		return I(1);
	});
	def("ctw_get_colony_tribute", [G](NativeCall& c) {
		const int32_t k = colony_of(G(), c.arg_str(0));
		if (!G().initialized || k < 0) return I(-1);
		return I(G().colonies[size_t(k)].tribute);
	});
	def("ctw_get_colony_value", [G](NativeCall& c) {
		const int32_t k = colony_of(G(), c.arg_str(0));
		if (!G().initialized || k < 0) return I(-1);
		return I(G().colonies[size_t(k)].value);
	});
	def("ctw_colony_list", [G](NativeCall& c) {
		const CtwGame& g = G();
		const int32_t t = tribe_of(g, c.arg_str(0));
		if (!is_active(g, t)) return I(-1);
		std::vector<std::string> v;
		for (const CtwColonyState& k : g.colonies)
			if (k.owner == t) v.push_back(k.id);
		if (c.args.size() > 1) fill_array(c.args[1], v);
		return I(1);
	});

	// ---- nukes (Cold War)
	def("get_num_nukes", [G](NativeCall& c) {
		const int32_t n = node_of(G(), c.arg_str(0));
		if (n < 0) return I(-1);
		return I(G().nodes[size_t(n)].nukes);
	});
	def("get_total_nukes", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (t < 0) return I(-1);
		return I(get_num_nukes(G(), G().leaders[size_t(t)].tribe));
	});
	def("ctw_get_nuke_cost", [G](NativeCall& c) {
		const int32_t t = tribe_of(G(), c.arg_str(0));
		if (t < 0) return I(-1);
		return I(get_nuke_cost(G(), t));
	});
	def("ctw_remove_nuke", [G](NativeCall& c) {
		const int32_t n = node_of(G(), c.arg_str(0));
		if (n < 0) return I(-1);
		if (G().nodes[size_t(n)].nukes > 0) G().nodes[size_t(n)].nukes--;
		return I(1);
	});
	def("ctw_build_nuke", [G](NativeCall& c) {
		CtwGame& g = G();
		if (g.disable_nuke_buying) return I(0);
		const int32_t n = node_of(g, c.arg_str(0));
		if (n < 0) return I(-1);
		const int32_t m = master(g, n);
		if (m < 0) return I(-1);
		const int32_t cost = c.arg_int(1) ? get_nuke_cost(g, m) : 0;
		if (g.nodes[size_t(n)].nukes < 3 && cost <= g.leaders[size_t(m)].tribute) {
			g.leaders[size_t(m)].tribute -= cost;
			g.nodes[size_t(n)].nukes++;
			news_simple(g, kCtwNewsBuyNuke, m, -1, n, 0x2d3c);
			return I(1);
		}
		return I(0);
	});
	def("ctw_disable_nuke_building", [G](NativeCall&) {
		G().disable_nuke_buying = 1;
		return I(1);
	});
	def("ctw_enable_nuke_building", [G](NativeCall&) {
		G().disable_nuke_buying = 0;
		return I(1);
	});
	def("ctw_disable_espionage", [G](NativeCall&) {
		G().disable_espionage = 1;
		return I(1);
	});
	def("ctw_enable_espionage", [G](NativeCall&) {
		G().disable_espionage = 0;
		return I(1);
	});
	def("ctw_ai_launch_nukes", [G](NativeCall&) {
		// ScenarioFuncSet::ctw_ai_launch_nukes @a01b60: the enemy strikes (shall_we_play_a_game); the player answers
		// with its own nukes (picking_node 10) or not; the interface then shows the strikes (nuke_effect).
		CtwGame& g = G();
		g.nuke_launch_turns = 0;
		const int32_t p1 = g.strategic_nukes ? g.player_tribe : -1, p2 = nuke_enemy(g);
		shall_we_play_a_game(g, p1, p2);
		int32_t own = 0;
		if (p1 >= 0)
			for (const CtwNode& n : g.nodes)
				if (n.owner == g.leaders[size_t(p1)].tribe) own += n.nukes;
		if (own != 0) {
			if (popup_yes_no(g, -1, {p2 >= 0 ? tribe_name(g, p2) : std::string()}, "nuke_retaliate?") < 0) g.win.nuke_effect = 1;
			else g.win.picking_node = 10;
			g.win.ai_nuke = 1;
			g.step_ai = 1;
		} else {
			popup_msg(g, -1, {p2 >= 0 ? tribe_name(g, p2) : std::string()}, "nuke_incoming");
			g.win.nuke_effect = 1;
			g.win.ai_nuke = 1;
		}
		if (p1 >= 0 && p2 >= 0) set_war(g, p1, p2, false);
		g.defcon_level = 5;
		return I(1);
	});

	// ---- the end and the interface
	def("ctw_game_over", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		g.game_end = c.arg_int(0) ? 10 : 11;
		g.end_game_title = N(c.arg_str(1));
		g.end_game_text = N(c.arg_str(2));
		return I(1);
	});
	def("ctw_game_over", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		g.game_end = (c.arg_int(0) ? 10 : 11) + (c.arg_int(1) ? 2 : 0);
		g.end_game_title = N(c.arg_str(2));
		g.end_game_text = N(c.arg_str(3));
		return I(1);
	}, 1);
	def("ctw_custom_end_screen", [G](NativeCall& c) {
		CtwGame& g = G();
		if (!g.initialized) return I(-1);
		g.end_game_title = N(c.arg_str(0));
		g.end_game_text = N(c.arg_str(1));
		CtwPopup p;
		p.kind = "end_screen";
		p.text = g.end_game_title;
		return I(popup(g, p));
	});
	def("ctw_set_sub_goals", [G](NativeCall& c) {
		G().sub_goal1 = N(c.arg_str(0));
		G().sub_goal2 = N(c.arg_str(1));
		return I(1);
	});
	def("set_player_no_negotiate", [G](NativeCall& c) {
		if (!G().initialized) return I(-1);
		G().no_negotiation_text = N(c.arg_str(0));
		return I(1);
	});
	def("ctw_show_supply_depots", [G](NativeCall&) {
		G().hide_supply_depots = 0;
		return I(1);
	});
	def("ctw_hide_supply_depots", [G](NativeCall&) {
		G().hide_supply_depots = 1;
		return I(1);
	});
	def("ctw_disable_piece_moves", [G](NativeCall&) {
		if (!G().initialized) return I(-1);
		G().moves_disabled = 1;
		return I(1);
	});
	def("ctw_enable_piece_moves", [G](NativeCall&) {
		if (!G().initialized) return I(-1);
		G().moves_disabled = 0;
		return I(1);
	});
	def("ctw_center_camera", [G](NativeCall& c) {
		const int32_t n = node_of(G(), c.arg_str(0));
		if (!G().initialized || n < 0) return I(-1);
		G().return_to_node = n;
		return I(1);
	});
	def("ctw_clear_offer", [](NativeCall& c) {
		if (!c.args.empty()) {
			CtwDiploOffer o;
			offer_write(o, c.args[0]);
		}
		return I(1);
	});
	def("popup_dialog", [G](NativeCall& c) {
		CtwPopup p;
		p.kind = "script_dialog";
		p.text = N(c.arg_str(0));
		popup(G(), p);
		return I(1);
	});
	def("popup_choice", [G](NativeCall& c) {
		CtwPopup p;
		p.kind = "script_choice";
		p.text = N(c.arg_str(0));
		p.yes_no = true;
		p.args = {N(c.arg_str(1)), N(c.arg_str(2))};
		return I(popup(G(), p) == 0 ? 1 : 0);
	});
	def("popup_choice", [G](NativeCall& c) {
		CtwPopup p;
		p.kind = "script_choice3";
		p.text = N(c.arg_str(0));
		p.args = {N(c.arg_str(1)), N(c.arg_str(2)), N(c.arg_str(3))};
		return I(popup(G(), p));  // the button picked, 0..2
	}, 1);
	(void)str;
}

void install_natives(CtwScripts& sc) {
	CtwScripts* p = &sc;
	install_natives_into(sc.rt, [p]() -> CtwGame& { return *p->g; }, false);
}

}  // namespace
}  // namespace ctw

void ctw_install_battle_natives(bhs::Runtime& rt, CtwGame& g) {
	CtwGame* p = &g;
	ctw::install_natives_into(rt, [p]() -> CtwGame& { return *p; }, true);
}

}  // namespace ron::sim
