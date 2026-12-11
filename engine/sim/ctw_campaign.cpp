#include "sim/ctw_campaign.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>

#include "sim/rules_xml.hpp"

namespace ron::sim {

namespace {

std::string u8(const ustr& s) { return to_utf8(s); }
ustr U(const char* s) { return from_ascii(s); }

std::string attr(const XNode* e, const char* name, const char* def = "") { return u8(xml::get_attrib(e, U(name), U(def))); }
int32_t attr_num(const XNode* e, const char* name, int32_t def) { return xml::get_attrib_num(e, U(name), def); }
float attr_float(const XNode* e, const char* name) {
	const std::string s = attr(e, name);
	return s.empty() ? 0.0f : std::strtof(s.c_str(), nullptr);
}
bool attr_flag(const XNode* e, const char* name) { return attr_num(e, name, 0) != 0; }

std::map<std::string, std::string> all_attrs(const XNode* e) {
	std::map<std::string, std::string> m;
	for (const auto& [k, v] : e->attrs) m[u8(k)] = u8(v);
	return m;
}

}  // namespace

int CtwCampaign::find_country(const std::string& id) const {
	const std::string l = ron::to_lower(id);
	for (size_t i = 0; i < countries.size(); i++)
		if (ron::to_lower(countries[i].id) == l) return int(i);
	return -1;
}

CtwCampaign load_ctw_campaign(const GameFiles& files, const std::string& file) {
	const XDoc doc = read_game_xml(files, file);
	const XNode* r = doc.root;
	if (!r) throw std::runtime_error("empty campaign map " + file);
	CtwCampaign c;
	c.file = file;
	c.root_attrs = all_attrs(r);
	c.name = attr(r, "name"), c.desc = attr(r, "desc"), c.intro = attr(r, "intro"), c.intro_image = attr(r, "intro_image");
	c.victory_conditions = attr(r, "victory_conditions"), c.voiceover = attr(r, "voiceover"), c.disclaimer = attr(r, "disclaimer");
	c.minimap_continents = attr(r, "minimap_continents"), c.camera_loc = attr(r, "camera_loc");
	c.battle_script_file = attr(r, "battle_script_file"), c.post_turn_script_file = attr(r, "post_turn_script_file");
	c.links_script_file = attr(r, "links_script_file"), c.diplo_response_script_file = attr(r, "diplo_response_script_file");
	c.diplo_offer_script_file = attr(r, "diplo_offer_script_file");
	c.initialization_script_file = attr(r, "initialization_script_file"), c.strategy_script_file = attr(r, "strategy_script_file");
	c.post_ai_script_file = attr(r, "post_ai_script_file"), c.hero_unit = attr(r, "hero_unit");
	// setup_conquest_game: starting_age 0, ending_age 7, starting_round 0 and the flags 0 when absent.
	c.starting_age = attr_num(r, "starting_age", 0), c.ending_age = attr_num(r, "ending_age", 7);
	c.starting_round = attr_num(r, "starting_round", 0), c.turns_per_age = attr_num(r, "turns_per_age", 0);
	c.allow_vassals = attr_num(r, "allow_vassals", 0), c.allow_continue = attr_num(r, "allow_continue", 0);
	c.allow_wrap = attr_num(r, "allow_wrap", 0), c.client_state = attr_num(r, "client_state", 0);
	c.strategic_nukes = attr_num(r, "strategic_nukes", 0), c.ally_move = attr_num(r, "ally_move", 0);
	c.free_move = attr_num(r, "free_move", 0), c.no_patriot = attr_num(r, "no_patriot", 0);
	c.territory_income = attr_num(r, "territory_income", 0), c.no_oath_cards = attr_num(r, "no_oath_cards", 0);
	c.allow_random_nations = attr_num(r, "allow_random_nations", 0), c.allow_random_bonuses = attr_num(r, "allow_random_bonuses", 0);
	c.tex_width = attr_float(r, "tex_width"), c.tex_height = attr_float(r, "tex_height");
	c.map_width = attr_float(r, "map_width"), c.map_height = attr_float(r, "map_height"), c.map_scale = attr_float(r, "map_scale");

	if (const XNode* cs = xml::child(r, U("CONTINENTS"))) {
		for (const XNode* e : xml::children(cs, U("CONTINENT")))
			c.continents.push_back({attr(e, "id"), attr(e, "name"), attr(e, "barbarian_file"), attr(e, "image_file")});
	}
	for (const XNode* e : xml::children(r, U("COUNTRY"))) {
		CtwCountry k;
		k.id = attr(e, "id"), k.name = attr(e, "name"), k.tileset = attr(e, "tileset"), k.continent = attr(e, "continent");
		k.card = attr(e, "card"), k.rare = attr(e, "rare"), k.wonder = attr(e, "wonder"), k.capital = attr(e, "capital");
		k.owner = attr(e, "owner");
		k.red = attr_num(e, "red", 0), k.green = attr_num(e, "green", 0), k.blue = attr_num(e, "blue", 0);
		k.value = std::max(0, attr_num(e, "value", 0)), k.tribute = attr_num(e, "tribute", 0), k.size = attr_num(e, "size", 0);
		k.nukes = attr_num(e, "nukes", 0);
		k.left = attr_num(e, "left", 0), k.right = attr_num(e, "right", 0), k.top = attr_num(e, "top", 0);
		k.bottom = attr_num(e, "bottom", 0), k.x = attr_num(e, "x", 0), k.y = attr_num(e, "y", 0);
		k.supply_depot = attr_flag(e, "supply_depot"), k.priority_target = attr_flag(e, "priority_target");
		// Links are one-way as written (load_country_data adds each LINK to its own country only; the World map has
		// East Scandanavia -> Germany and Germany -> France without the way back).
		for (const XNode* l : xml::children(e, U("LINK"))) k.links.push_back({attr(l, "to"), attr_flag(l, "sea")});
		c.countries.push_back(std::move(k));
	}
	for (const XNode* e : xml::children(r, U("COLONY"))) {
		CtwColony k;
		k.id = attr(e, "id"), k.name = attr(e, "name"), k.owner = attr(e, "owner"), k.wonder = attr(e, "wonder");
		k.tribute = attr_num(e, "tribute", -1), k.value = attr_num(e, "value", 0);
		for (const XNode* x : xml::children(e, U("RARE"))) k.rares.push_back(attr(x, "type"));
		c.colonies.push_back(std::move(k));
	}
	if (const XNode* ts = xml::child(r, U("TRIBES"))) {
		for (const XNode* e : xml::children(ts, U("TRIBE"))) {
			CtwTribe t;
			t.file = u8(xml::get_text(e, U("FILE"))), t.key = u8(xml::get_text(e, U("KEY")));
			// "./tribes//MAYA.XML" (World map): the Windows file API reads a doubled separator as one.
			for (size_t k; (k = t.file.find("//")) != std::string::npos;) t.file.erase(k, 1);
			t.intro = attr(e, "intro"), t.intro_image = attr(e, "intro_image");
			t.victory_conditions = attr(e, "victory_conditions"), t.voiceover = attr(e, "voiceover");
			t.no_standard_uu = attr_flag(e, "no_standard_uu");
			t.skill = xml::get_text_num(e, U("SKILL"), -1), t.base_armies = xml::get_text_num(e, U("BASE_ARMIES"), -1);
			t.no_propose_ally = xml::get_text_num(e, U("NO_PROPOSE_ALLY"), 0) != 0;
			t.no_eliminating = xml::get_text_num(e, U("NO_ELIMINATING"), 0) != 0;
			if (const XNode* bc = xml::child(e, U("BONUS_CARDS")))
				for (const XNode* k : xml::children(bc, U("CARD"))) t.bonus_cards.push_back(u8(xml::text(k)));
			for (const XNode* k : xml::children(e, U("UNIQUE_UNIT"))) t.unique_units.push_back(u8(xml::text(k)));
			if (const XNode* eg = xml::child(e, U("END_GAME_IMAGES"))) t.end_game_images = all_attrs(eg);
			c.tribes.push_back(std::move(t));
		}
	}
	if (const XNode* st = xml::child(r, U("CONQUESTSTYLES"))) {
		for (const auto& g : st->children) {
			if (g->is_text) continue;
			for (const XNode* s : xml::children(g.get(), U("STYLE"))) c.styles.push_back({u8(g->tag), all_attrs(s)});
		}
	}
	for (const XNode* e : xml::children(r, U("BONUSCARDDECK"))) c.bonus_card_deck.push_back(attr(e, "name"));
	for (const XNode* e : xml::children(r, U("VALID_NATION"))) c.valid_nations.push_back(attr(e, "owner"));
	if (const XNode* eg = xml::child(r, U("END_GAME_IMAGES"))) c.end_game_images = all_attrs(eg);
	return c;
}

std::vector<std::string> list_ctw_campaigns(const GameFiles& files) {
	std::vector<std::string> out;
	for (const std::string& f : files.list_dir("conquest")) {
		const size_t s = f.rfind('/');
		const std::string base = s == std::string::npos ? f : f.substr(s + 1);
		if (base.rfind("ctw_", 0) != 0 || base.size() < 8 || base.compare(base.size() - 4, 4, ".xml") != 0) continue;
		if (base.find("_info_text") != std::string::npos || base.find("_strings") != std::string::npos) continue;
		out.push_back(f);
	}
	std::sort(out.begin(), out.end());
	return out;
}

}  // namespace ron::sim
