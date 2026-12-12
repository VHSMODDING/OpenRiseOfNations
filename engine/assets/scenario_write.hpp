// Writing scenario files (.scx): the scenario editor's Save (ScenarioEditor::save_file -> ScenarioWrite). The
// layout is docs/scenario-objects-spec.md (chunks 3-11) and docs/terrain-spec.md (chunk 2), the same the reader
// (scenario.hpp) and re/tools/scxdump.mjs decode. The new file is built on the scenario it was opened from: the
// header (103), the terrain chunk (patched in place: heights, per-wcoord land), the script triggers (8), signposts
// (9) and rule overrides (10) are copied; leaders (11), items (3), goods (4), cities (7) and objects (5) are written
// from the edited lists; the editor groups (6) are dropped (they name objects by their old indices). Leaf chunks have
// aux 0, containers aux = their child count; string buffers are zero-filled after the text. The result is gzip.
#pragma once

#include <string>
#include <vector>

#include "assets/scenario.hpp"

namespace ron {

struct ScenarioSave {
	std::vector<ScenarioPlayer> players;
	std::vector<ScenarioUnit> units;
	std::vector<ScenarioBuilding> buildings;  // cities have `city` set
	std::vector<ScenarioGood> goods, items;
	const std::vector<float>* heights = nullptr;        // (4xs+1)(4ys+1) vertex heights, replacing chunk 2/89
	const std::vector<WCoordCell>* wcoords = nullptr;   // xs * ys, replacing chunk 2/88/16
};

// `original` is the scenario file the editor opened (gzip or plain). Throws FormatError when it is not a scenario.
Bytes write_scenario(const Bytes& original, const ScenarioSave& s);

// gzip deflate (the game opens scenarios through File::open(..., gz)).
Bytes gzip_bytes(const Bytes& plain);

}  // namespace ron
