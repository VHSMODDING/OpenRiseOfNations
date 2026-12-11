// Random maps: an OpenRiseOfNations generator driven by the install's map styles (mapstyles/*.xml: sea or land map, the
// edge / centre / continent water, the tileset chances, the forest / mountain / rock groups around each player and
// across the world, fish, rare resources, goody boxes) and its art (tilesets, mountain range templates, resources).
// It does not reproduce the original ScenarioEditor::generate_map: the same style gives a map of the same character,
// not the same map. Deterministic: the same parameters give the same scenario on every machine (LAN games).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/scenario.hpp"

namespace ron::mapgen {

struct Style {
	std::string name;  // shown in the setup screen
	std::string file;  // mapstyles/<file>.xml
};

// The styles the install offers (the lobby's list), Random first.
std::vector<Style> styles(const GameFiles& files);

// rules.xml mapsizes: name and side length in wcoords.
struct Size {
	std::string name;
	int wcoords = 70;
};
std::vector<Size> sizes();

struct Params {
	std::string style = "default";  // mapstyles file name without .xml ("" or "random": one picked by the seed)
	int size = 70;                  // side in wcoords
	uint32_t seed = 1;
	int players = 2;                // 1..8
	std::vector<int> teams;         // per player, -1 none (teammates start next to each other)
	int start_town = 2;             // startingtowns: 0 Nomad, 1 City Center Only, 2 Small Town, 3 Large Town
	std::string tileset;            // a tilesets.xml name imposed on the style's chances ("" none; CtW battles)
};

// Builds the scenario (header settings from a stock skirmish map, terrain, mountains, forests, players with their
// starting towns, resources, goody boxes). Throws std::runtime_error when the install lacks what it needs.
Scenario generate(const GameFiles& files, const Params& p);

// A pseudo path naming a generated map in net::Setup::scenario
// ("random:<style>:<size>:<seed>:<players>:<town>:<teams>[:<tileset>]").
std::string encode(const Params& p);
bool decode(const std::string& path, Params& p);

// A scenario by path: a generated map for "random:..." (encode), else the .scx file (absolute or install-relative).
Scenario load_scenario(const GameFiles& files, const std::string& path);

}  // namespace ron::mapgen
