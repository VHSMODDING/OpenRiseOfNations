// Integration regressions. Requires the user's original game data; never modifies it.
#include <algorithm>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include "../shared/setup_screen.hpp"
#include "assets/chunk.hpp"
#include "assets/files.hpp"
#include "assets/scenario.hpp"
#include "assets/scenario_write.hpp"
#include "mapgen/mapgen.hpp"
#include "net/setup.hpp"
#include "sim/movement.hpp"
#include "sim/heroes.hpp"
#include "sim/taunts.hpp"
#include "sim/ai.hpp"
#include "sim/air.hpp"
#include "sim/anim_assets.hpp"
#include "sim/attrition.hpp"
#include "sim/view.hpp"
#include "sim/capture.hpp"
#include "sim/checksum.hpp"
#include "sim/combat.hpp"
#include "sim/ctw_journal.hpp"
#include "sim/economy.hpp"
#include "sim/garrison.hpp"
#include "sim/orders.hpp"
#include "sim/production.hpp"
#include "sim/script_host.hpp"
#include "script/bhs_vm.hpp"
#include "sim/snapshot.hpp"
#include "sim/spline.hpp"
#include "sim/rules_xml.hpp"
#include "sim/guys.hpp"
#include "sim/trig.hpp"

using namespace ron;
using namespace ron::sim;
namespace {
int tests = 0;
void check(bool ok, const char* message) {
 if (!ok) throw std::runtime_error(message);
 ++tests; std::printf("OK %s\n", message);
}
bhs::VP call(ScriptHost& h, const char* name, std::initializer_list<int> values) {
 const auto* f = h.rt.registry.find(bhs::to_u16(name));
 if (!f || !h.rt.natives[size_t(f->index)]) throw std::runtime_error(name);
 std::vector<bhs::VP> args; for (int v : values) args.push_back(bhs::make_int(v));
 bhs::NativeCall c{h.rt, *f, args}; return h.rt.natives[size_t(f->index)](c);
}
}
int main(int argc, char** argv) {
 std::setvbuf(stdout, nullptr, _IONBF, 0);
 try {
  if (argc != 2) throw std::runtime_error("usage: ron-regression <game directory>");
  GameFiles files(argv[1]); Rules rules = load_rules(files); start_game(rules, GameSetup());
  auto art = load_anim_source(files, rules);
  Scenario base = parse_scenario(read_file(files.resolve("scenario/Tutorial5_Trial/tut5.scx")));
  base.has_settings = true; base.game_rules = 0; base.victory = 0;
  auto make = [&](net::Setup setup = {}, bool multiplayer = false) {
   auto g = std::make_unique<Game>(); g->anims = art.get();
   Scenario sc = base;
   net::apply_setup(sc, setup, 1); net::apply_game_options(*g, setup, multiplayer);
   g->load(files, sc, rules, 12345);
   return g;
  };
  net::Setup setup; setup.difficulty = 2;
  for (const auto& p : base.players) {
   net::Setup::Player c; c.who = p.who; c.peer = p.who == 0 ? 0 : -1;
   c.difficulty = p.who == 1 ? 5 : 2; c.team = 0; setup.players.push_back(c);
  }
  { // A high-bit scenario seed used to produce a negative index when naming the second city.
    auto town = make();
    const int tribe = town->leaders[0].tribe;
    const auto& names = rules.tribes.at(size_t(tribe)).cities;
    for (int i = 1; i < 8; ++i)
      if (town->leaders[i].tribe == tribe) town->leaders[i].tribe = tribe == 0 ? 1 : 0;
    town->leaders[0].city_name = 1;
    town->world_seed = -3 - tribe;
    const int o = init_build_site(*town, 0, ptype::kVillage, 12000, 12000, true, -1);
    Build* site = o >= 0 ? town->build(0, o) : nullptr;
    if (!site) throw std::runtime_error("city site missing");
    build_activate_full(*town, *site, false, false, true);
    const auto& name = town->cities[0].at(size_t(site->city)).name;
    check(town->leaders[0].city_name == 2 && !name.empty() &&
          std::any_of(names.begin(), names.end(), [&](const auto& n) { return to_utf8(n) == name; }),
          "second city uses a name from its nation with a high-bit world seed");
  }
  auto configured = make(setup);
  check(get_diff(*configured, 1) == 5, "individual difficulty overrides global difficulty");
  check(get_gather_handicap(*configured, 1) == 50, "economic difficulty uses the same setting");
  check(configured->info.team[0] == 0 && configured->info.team[1] == 0 && configured->info.num_sides == 1,
        "team IDs and side count match the lobby");
  configured->info.team_style = 12;
  configured->leaders[0].score = 100; configured->leaders[1].score = 300;
  check(get_team_score(*configured, 0) == 200, "team score averages teammates");
  auto multi = make(setup, true);
  check(multi->multiplayer && get_diff(*multi, 1) == 5, "multiplayer mode is applied before loading");
  { // Campaign journals may omit older optional fields, but declared entries must be complete.
    CtwJournal j, loaded;
    j.map_file = "test.xml";
    CtwOp battle;
    battle.kind = CtwOpKind::Battle;
    battle.has_state = true;
    battle.stored_ints = {{"turn counter", 9}};
    battle.stored_strs = {{"city", "New York"}};
    j.ops.push_back(battle);
    const std::string save = ctw_journal_write(j);
    std::string err;
    check(ctw_journal_read(save, loaded, &err) && loaded.ops.size() == 1 &&
          loaded.ops[0].stored_ints == battle.stored_ints && loaded.ops[0].stored_strs == battle.stored_strs,
          "battle script values survive a campaign save");
    const std::string prefix = save.substr(0, save.find("state "));
    check(ctw_journal_read(prefix + "state 15 0 0 0 \r\nprefs 0\r\nop 1 0 0", loaded, &err),
          "older campaign records without optional fields still load");
    for (const char* record : {"state 15 1 counter", "state 15 0 1 city", "state 15 0 0 1 2 1",
                               "state 15 0 0 0 2 6", "op 2 1 3 7", "battle 0 1 98",
                               "prefs", "opts 1 2 3 0 0"})
      check(!ctw_journal_read(prefix + record, loaded, &err),
            (std::string("reject incomplete campaign record: ") + record).c_str());
  }
  auto g = make();
  g->leaders[2].flags = 3;
  g->info.start_order = {0, 2, 1, 3, 4, 5, 6, 7};
  check(get_target(*g, 0) == 2, "target follows starting positions");
  g->leaders[2].flags = 0; g->info.start_order = {0, 1, 2, 3, 4, 5, 6, 7};
  check(g->info.num_nations == 2 && g->info.num_players == 2, "participant counts are loaded");
  auto checksum = [&] { return net::state_checksum(*g, make_view(*g)); };
  auto before = checksum(); g->info.difficulty++;
  check(checksum() != before, "checksum detects game settings");
  before = checksum(); g->leaders[1].bucket[0] += 1000;
  check(checksum() != before, "checksum detects resources");
  Unit* u = nullptr;
  for (auto& p : g->objects[0].units) if (p && p->alive() && p->on_map()) { u = p.get(); break; }
  check(u != nullptr, "test citizen exists");
  before = checksum(); u->damage++;
  check(checksum() != before, "checksum detects damage");
  before = checksum(); g->leaders[1].tech[70] ^= 1;
  check(checksum() != before, "checksum detects technologies");
  before = checksum(); g->armies[1][0].target_who++;
  check(checksum() != before, "checksum detects army targets");
  g->cannon_time_who = 1; g->cannon_time_stamp = 123;
  const auto snapshot = snapshot_save(*g); const auto digest = state_digest(*g);
  g->cannon_time_who = -1; g->cannon_time_stamp = 0;
  std::string error;
  check(snapshot_load(*g, snapshot, &error), "snapshot round trip");
  check(g->cannon_time_who == 1 && g->cannon_time_stamp == 123 && state_digest(*g) == digest,
        "snapshot preserves temporary state and digest");
  auto broken = snapshot; broken[4] ^= 1;
  check(!snapshot_load(*g, broken, &error), "incompatible snapshot rejected before loading");
  g = make();
  int unit = -1;
  for (const auto& p : g->objects[0].units) if (p && p->alive() && p->on_map()) { unit = p->o; break; }
  ScriptHost host(*g);
  g->scen.ignore_orders = 1; g->scen.objects_ignoring_orders[0].push_back(unit);
  check(bhs::value_int(call(host, "unit_patrol_order", {1, unit, 5, 5}).get()) == 1 &&
        !g->unit(0, unit)->orders.empty(), "script patrol creates an order even for script-controlled units");
  check(g->scen.ignore_orders == 1 && host.todo_calls.empty(), "script control restored without stub calls");
  auto file = std::make_unique<bhs::RtFile>(); file->scripts.emplace_back();
  file->scripts[0].static_vars.push_back(bhs::make_int(1));
  g->scripts = std::make_unique<ScriptHost>(*g); g->scripts->rt.files.push_back(std::move(file));
  before = checksum(); g->scripts->rt.files[0]->scripts[0].static_vars[0]->i = 2;
  check(checksum() != before, "checksum detects script variables");
  {
    ScriptHost& sh = *g->scripts;
    auto I = [&](const char* n, std::initializer_list<int> v) { return bhs::value_int(call(sh, n, v).get()); };
    const Leader& l0 = g->leaders[0];
    check(I("at_least_pop", {1, l0.control}) == 1 && I("less_than_pop", {1, l0.control}) == 0 &&
          I("at_least_age", {9, 0}) == -1 && I("get_current_age", {1}) == l0.age + 1,
          "threshold and age builtins read the leader");
    check(I("num_human_players", {}) + I("num_ai_players", {}) > 0, "player counts");
    call(sh, "set_msg_time", {5}); call(sh, "scrolling_lock_manual", {}); call(sh, "zooming_lock_shortcuts", {});
    check(g->scen.msg_time == 100 && (sh.pres.scroll_lock_flags & 1) && (sh.pres.zoom_lock_flags & 2),
          "message time and camera lock builtins");
    call(sh, "start_screen_arrow", {10, 10}); call(sh, "add_arrow_point", {50, 40});
    const size_t arrows = sh.pres.arrows.size();
    check(I("draw_arrow_curve", {0}) == 0 && sh.pres.arrows.size() == arrows + 1 && sh.pres.arrows.back().pts.size() == 2,
          "curved arrow builtins");
    check(I("was_attacked", {1, 2, 0}) == 0 && I("get_percent_explored", {1}) >= 0, "attack stamps and exploration");
  }
  {  // taunts: a computer ally sends a third of its food 60 frames after "I need food" (Leader::process_taunt)
    auto t = make();
    t->leaders[0].diplo.fill(2); t->leaders[1].diplo.fill(2);
    t->leaders[1].flags &= ~leaderflag::kHuman;
    t->leaders[1].bucket[0] = 3000;
    t->frame = 100;
    leader_receive_taunt(*t, 1, taunt_request_of("NEED_FOOD"), 0);
    t->frame = 160;
    leader_process_taunts(*t, 1);
    check(t->leaders[1].taunt_last[0] == 1 && t->leaders[1].taunt_last_frame[0] == 160 &&
          t->leaders[1].bucket[0] < 3000, "taunt resource requests reach computer allies");
    leader_receive_taunt(*t, 1, taunt_request_of("BUILD_NAVY"), 0);
    t->frame = 220;
    leader_process_taunts(*t, 1);
    check(t->leaders[1].sea_mod > 0x100 && t->leaders[1].ground_mod < 0x100, "taunt build requests shift the AI emphasis");
  }
  g = make();
  leader_set_diplo(*g, 0, 1, 2);
  check(g->game_over, "last alliance triggers victory");
  { // One city each. Only the ally can trade abroad. Picking its city would fail
    // at route start and immediately queue the same order again.
    auto t = make();
    t->leaders[0].diplo[1] = t->leaders[1].diplo[0] = 2;
    t->leaders[0].ally_mask = t->leaders[1].ally_mask = 3;
    const int trade = t->type(etype::kForeignTrade).preq[0];
    t->leaders[0].set_tech_bit(trade, false);
    t->leaders[1].set_tech_bit(trade, true);
    const City& home = t->cities[0][0];
    const int id = init_unit(*t, 0, 59, home.x + 384, home.y);
    Unit* van = t->unit(0, id);
    check(van && van->cara >= 0, "trade test caravan created");
    check(!think_caravan(*t, *van, true) && van->orders.empty(), "caravan cannot use an ally's trade technology");
    t->leaders[0].set_tech_bit(trade, true);
    t->leaders[0].ally_mask = 1;
    check(!think_caravan(*t, *van, true), "caravan ignores an unseen allied city");
    add_trade_order(*t, *van, home.o, 0, -1, -1, kQueueNew, false);
    do_trade(*t, *van, van->orders.front());
    check(van->orders.empty(), "automatic partner selection also skips unseen cities");
    t->leaders[0].ally_mask = 3;
    check(think_caravan(*t, *van, true) && !van->orders.empty() && van->orders.front().whom == 0,
          "caravan picks the nearer visible city");
    do_trade(*t, *van, van->orders.front());
    const Order* route = get_action(*van);
    check(route && route->type == kTradeRoute && route->started && route->whose == 1,
          "caravan starts a valid foreign route");
  }
  g = make(); g->info.victory = 8; g->info.econwin = 0;
  g->leaders[0].income.fill(16000);
  check(get_economic(*g, 0) >= 100, "economic score uses income");
  game_daemon_process_victory(*g);
  check((g->leaders[0].flags & leaderflag::kVictory) && g->leaders[0].victory_type == 5,
        "economic victory triggers at the income goal");
  g = make(); g->info.victory = 5; g->info.chairs = 0;
  g->leaders[0].score = 100; g->leaders[1].score = 100; g->frame = 100000;
  game_daemon_process_victory(*g);
  check(!(g->leaders[0].flags & leaderflag::kDefeated) && !(g->leaders[1].flags & leaderflag::kDefeated),
        "musical chairs preserves tied leaders");
  g->leaders[1].score = 1; g->frame += 100000;
  game_daemon_process_victory(*g);
  check(g->leaders[1].flags & leaderflag::kDefeated, "musical chairs eliminates the lowest score");
  g = make();
  const City& city = g->cities[0][0]; Build* b = g->build(0, city.o);
  check(b != nullptr, "test city exists");
  const int arrows = get_garrison_arrows(*g, *b);
  int infantry = -1;
  for (int t = 50; t < 402; t++) if (g->type(t).loaded && g->type(t).attack > 100 &&
      (uint32_t(g->type(t).obj_masks) & objmask::kFoot) && !(g->type(t).unit_flags & 0x20000) &&
      type_can_garrison(*g, g->type(t), b->type)) { infantry = t; break; }
  check(infantry >= 0, "garrison test infantry exists");
  const int soldier = init_unit(*g, 0, infantry, b->x, b->y);
  check(soldier >= 0, "garrison test infantry created");
  unit_go_inside(*g, *g->unit(0, soldier), b->o, 0);
  check(get_garrison_arrows(*g, *b) > arrows, "garrison occupants increase fire rate");
  // Defence weapons must emit the projectile events from their own model.
  g = make();
  check(find_free(*g, 0, kBuildBase, kBuildLimit, 1) < 0, "invalid forced building slot rejected");
  const int aa = init_build_site(*g, 0, 523, 12000, 12000, true, -1);
  const int plane = init_unit(*g, 1, 287, 12300, 12300);
  check(aa >= 0 && plane >= 0, "anti-air test objects created");
  b = g->build(0, aa); Unit* target = g->unit(1, plane);
  target->x = b->x + 300; target->y = b->y + 300; target->visible = -1;
  b->flags |= objflag::kActive; b->near_o = int16_t(plane); b->near_who = 1;
  b->attack_ox = int16_t(plane); b->attack_whom = 1; b->build_masks |= 4;
  const int counter = g->ammo_counter;
  for (int i = 0; i < 100; i++) wall_inc_time(*g, *b);
  check(g->ammo_counter > counter, "anti-air animation emits projectiles");
  {  // carriers: the "build aircraft" command queues a paid fighter-bomber, unqueue refunds, Unit::process trains it
    auto cg = make();
    Leader& l0 = cg->leaders[0];
    for (int32_t t : {int32_t(ptype::kCarrier), int32_t(ptype::kFighterBomber), 0x295}) l0.set_tech_bit(t, true);
    for (int k = 0; k < 6; k++) l0.bucket[size_t(k)] = 100000;
    const int co = init_unit(*cg, 0, ptype::kCarrier, 12000, 12000);
    Unit* carrier = co >= 0 ? cg->unit(0, co) : nullptr;
    check(carrier != nullptr && num_aircraft_here(*cg, *carrier) == 0, "carrier test unit created empty");
    Group gr; gr.who = 0; gr.num = 1; gr.list[0] = int16_t(co);
    const int fb = current_upgrade(*cg, 0, ptype::kFighterBomber);
    std::array<int32_t, 6> start{};
    for (int k = 0; k < 6; k++) start[size_t(k)] = l0.bucket[size_t(k)];
    carrier_queue_aircraft(*cg, gr);
    carrier_queue_aircraft(*cg, gr);
    bool paid = false;
    for (int k = 0; k < 6; k++) paid = paid || l0.bucket[size_t(k)] < start[size_t(k)];
    check(carrier->num_queued == 2 && l0.num_queued[size_t(fb)] == 2 && paid, "carrier queues two paid fighter-bombers");
    std::array<int32_t, 6> two{};
    for (int k = 0; k < 6; k++) two[size_t(k)] = l0.bucket[size_t(k)];
    unit_action_unqueue(*cg, *carrier, true);
    bool refunded = false;
    for (int k = 0; k < 6; k++) refunded = refunded || l0.bucket[size_t(k)] > two[size_t(k)];
    check(carrier->num_queued == 1 && l0.num_queued[size_t(fb)] == 1 && refunded, "unqueueing a carrier plane refunds it");
    l0.pop_cap = 1000;
    for (int i = 0; i < 20000 && carrier->num_queued != 0; i++) carrier_process_queue(*cg, *carrier);
    check(carrier->num_queued == 0 && num_aircraft_here(*cg, *carrier) == 1 && l0.num_queued[size_t(fb)] == 0,
          "the carrier trains the queued fighter-bomber aboard");
  }
  {  // squad regeneration: healing overflow re-creates a dead uber member (Unit::repair_damage)
    auto r = make();
    int ut = -1;
    for (int t = 50; t < 402 && ut < 0; t++)
      if (r->type(t).loaded && r->type(t).uber_size >= 2 && r->type(t).domain == 0 && r->type(t).attack > 0) ut = t;
    const City& c0 = r->cities[0][0]; const Build* cb = r->build(0, c0.o);
    const int cap = ut >= 0 ? init_unit(*r, 0, ut, cb->x + 1500, cb->y + 1500) : -1;
    Unit* cu = cap >= 0 ? r->unit(0, cap) : nullptr;
    const int before = cu ? unit_curr_uber_size(*r, *cu) : 0;
    Unit* last = cu;
    while (last && last->o_down >= 0) last = r->unit(0, last->o_down);
    if (last && last != cu) unit_close(*r, *last, 0, -1, 0.f);
    const int dead = cu ? unit_curr_uber_size(*r, *cu) : 0;
    if (cu) unit_repair_damage(*r, *cu, 100000);
    check(cu && before >= 2 && dead == before - 1 && unit_curr_uber_size(*r, *cu) == before,
          "healing regenerates dead squad members");
    // A single attrition tick can be less than a whole hit point for a squad.
    UnitView v;
    unit_view(*r, 0, cap, v, false);
    const int hp = v.hit_points;
    unit_suffer_attrition(*r, *cu);
    ++r->frame;
    check(unit_view(*r, 0, cap, v, false) && v.attrition_hit && v.hit_points == hp && cu->damage_frac > 0,
          "fractional attrition is visible without a whole hit point change");
    ++r->frame;
    check(unit_view(*r, 0, cap, v, false) && !v.attrition_hit, "attrition hit is reported for one frame");
  }
  {  // pushers: a general (hero) shoves an idle friendly soldier out of its circles (Unit::detect_boat_collision)
    auto p = make();
    const City& c0 = p->cities[0][0]; const Build* cb = p->build(0, c0.o);
    const int gen = init_unit(*p, 0, 54, cb->x + 900, cb->y + 900);
    const int sol = init_unit(*p, 0, infantry, cb->x + 940, cb->y + 900);
    Unit* gu = gen >= 0 ? p->unit(0, gen) : nullptr; Unit* su = sol >= 0 ? p->unit(0, sol) : nullptr;
    check(gu && su && gu->ptype->push_size > 0, "pusher test units created");
    const int sx = su->x, sy = su->y;
    detect_boat_collision(*p, *gu, gu->x, gu->y, true);
    check(su->x != sx || su->y != sy, "pushers shove friendly units aside");
  }
  {  // radar jamming: an enemy special forces unit near an anti-air building (ObjectData::is_jammed)
    auto j = make();
    int sf = -1;
    for (int t = 50; t < 402 && sf < 0; t++)
      if (j->type(t).loaded && (j->type(t).unit_flags2 & 0x10) && type_is(j->type(t), 0x4b)) sf = t;
    const int site = init_build_site(*j, 0, 523, 12000, 12000, true, -1);
    const int jammer = sf >= 0 ? init_unit(*j, 1, sf, 12200, 12200) : -1;
    check(site >= 0 && jammer >= 0 && j->unit(1, jammer)->special >= 0 && (j->leaders[1].flags & 0x20000u),
          "special forces register as specials");
    j->leaders[0].diplo[1] = 0; j->leaders[1].diplo[0] = 0;
    j->leaders[0].flags |= 0x40000u;
    int jw = -1;
    check(is_jammed(*j, *j->build(0, site), &jw) == jammer && jw == 1, "special forces jam nearby anti-air");
  }
  {  // missile splines (Spline::calc_from_dir + generate_bspline) and the homing impact of Ammo::inc_time
    std::vector<float> pts;
    spline_calc_from_dir(pts, SplineV{0, 0, 0}, SplineV{0, -1000, 0}, SplineV{3000, 0, 0}, SplineV{}, 300.f);
    const size_t n = pts.size() / 3;  // polyline 4162 / 300 = 13 segments, capped at 4 x 3 points
    check(n == 13 && pts[0] == 0.f && pts[3 * (n - 1)] > 2999.9f && pts[3 * (n - 1) + 1] > -0.01f && pts[3 * 6 + 1] == -500.f,
          "missile splines: segment cap and end point");
    spline_calc_nuke(pts, SplineV{1000, 1000, 0}, SplineV{31000, 1000, 0}, false, [](int, int) { return 0; });
    float top = 0; for (size_t i = 2; i < pts.size(); i += 3) top = std::max(top, pts[i]);
    check(pts.size() / 3 == 121 && top > 19000.f && pts[pts.size() - 3] == 31000.f,
          "nuclear missile spline: 120 segments over a 20000 arc");
    spline_calc_nuke(pts, SplineV{1000, 1000, 0}, SplineV{31000, 1000, 0}, true, [](int, int) { return 250; });
    check(pts.size() / 3 > 300 && std::abs(pts[3 * (pts.size() / 6) + 2] - 250.f) < 0.5f, "cruise missile spline follows the terrain");
    auto m = make();
    const City& c0 = m->cities[0][0]; const Build* cb = m->build(0, c0.o);
    const int tgt = init_unit(*m, 1, infantry, cb->x + 2000, cb->y + 2000);
    Unit* tu = tgt >= 0 ? m->unit(1, tgt) : nullptr;
    check(tu != nullptr, "homing test target created");
    const float tz = float(tu->guys.empty() ? tu->z : tu->guys[0].z);
    Ammo a;
    a.flags = ammobits::kFlying; a.who = 0; a.o = -1; a.whom = 1; a.ox = tgt; a.traj = 2;
    a.sx = tu->x - 3000; a.sy = tu->y; a.sz = int(tz); a.ex = tu->x + 3000; a.ey = tu->y; a.ez = int(tz);
    spline_calc_from_dir(a.path, SplineV{float(a.sx), float(a.sy), tz}, SplineV{float(tu->x), float(tu->y), tz},
                         SplineV{float(a.ex), float(a.ey), tz}, SplineV{}, 500.f);
    a.total_time = uint32_t(a.path.size() / 3);
    const uint32_t full = a.total_time;
    tu->x = int(a.path[3 * 5]); tu->y = int(a.path[3 * 5 + 1]);  // the target stands on the 6th point
    m->ammo.assign(1, a);
    int frames = 0;
    while (m->ammo[0].in_use() && frames < 40) { ammo_inc_time_all(*m); frames++; }
    check(!m->ammo[0].in_use() && frames < int(full) && std::abs(m->ammo[0].ex - tu->x) < tu->ptype->target_size,
          "spline projectiles hit a target on their path early");
  }
  {  // turrets (combat-spec 4.17): pivot restrictions, Guy::set_all_pivots and the muzzle offset
    auto m = make();
    int ds = -1;
    for (int t = 50; t < 402 && ds < 0; t++)
      if (m->type(t).loaded && to_utf8(m->type(t).graph_name) == "DESTROYER") ds = t;
    int mn = 0, mx = 0;
    check(ds >= 0 && art->pivot_count(ds) == 3 && art->pivot_limits(ds, 6, &mn, &mx) && mn == 50 && mx == -50,
          "turrets: destroyer pivot restrictions");
    const City& c0 = m->cities[0][0]; const Build* cb = m->build(0, c0.o);
    const int sh = init_unit(*m, 0, ds, cb->x + 3000, cb->y);
    Unit* su = sh >= 0 ? m->unit(0, sh) : nullptr;
    check(su && (su->guys[0].guy_flags & 0x100) && su->guys[0].turret_angles[2] == int32_t(0x80000000u) &&
          su->guys[0].turret_angles[0] == 0, "turrets: guys start with the pivots at the middle of their arcs");
    Guy& gy = su->guys[0];
    // A target straight ahead: the two bow turrets reach it, the stern turret (arc beyond +-50 degrees) does not.
    const int tx = su->x + sin_a(gy.angle, 3000), ty = su->y - cos_a(gy.angle, 3000);
    const int tgt = init_unit(*m, 1, infantry, tx, ty);
    check(tgt >= 0 && set_attack(*m, *su, tgt, 1) == 0 && gy.des_node_flags == 3 && gy.node_flags == 3,
          "turrets: set_all_pivots aims the pivots that can reach the target");
    // The stern muzzle: posed at its release frame, about its pivot (behind the hull centre), turned by the pivot.
    float pv[3], mz[3], mz2[3];
    const float facing = float(fast_angle_degrees(gy.angle));
    float piv[4] = {0, 0, 0, 0};
    const auto* ev = art->release_events(gy.gpiece);
    const ReleaseEvent* e2 = nullptr;
    if (ev) for (const auto& e : *ev) if (e.node == 2 && !e2) e2 = &e;
    check(e2 && piece_position(*m, gy.gpiece, 6, e2->anim, e2->frame, facing, nullptr, 0, pv) &&
              piece_position(*m, gy.gpiece, 2, e2->anim, e2->frame, facing, piv, 3, mz),
          "turrets: muzzle positions exist for the release frames");
    piv[2] = 180.f;
    piece_position(*m, gy.gpiece, 2, e2->anim, e2->frame, facing, piv, 3, mz2);
    const float d1x = mz[0] - pv[0], d1y = mz[1] - pv[1], d2x = mz2[0] - pv[0], d2y = mz2[1] - pv[1];
    check(std::abs(d1x + d2x) < 0.01f && std::abs(d1y + d2y) < 0.01f && std::abs(d1x) + std::abs(d1y) > 10.f,
          "turrets: a pivot turn swings the muzzle about the pivot node");
  }
  {  // the scripts' profile XML files (open_file .. close_file) persist in the profile directory, as the skill tests need
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "ron-regression-profile";
    fs::remove_all(dir); fs::create_directories(dir);
    set_script_profile_dir(dir.string() + "/");
    auto px = make();
    ScriptHost ph(*px);
    auto callv = [&](const char* name, std::vector<bhs::VP> args) {
      const auto* f = ph.rt.registry.find(bhs::to_u16(name));
      if (!f || !ph.rt.natives[size_t(f->index)]) throw std::runtime_error(name);
      bhs::NativeCall c{ph.rt, *f, args}; return ph.rt.natives[size_t(f->index)](c);
    };
    auto S = [](const char* v) { return bhs::make_string(bhs::to_u16(v)); };
    callv("open_file", {S("skilltestresults.xml")});
    callv("file_set_category", {S("ceaging1"), bhs::make_int(1)});
    callv("file_set_category", {S("SCORE_DATA"), bhs::make_int(0)});
    callv("file_write_attrib", {S("name"), S("Tester")});
    callv("file_write_attrib", {S("score"), S("99")});
    callv("close_file", {});
    auto doc = read_profile_xml("skilltestresults.xml");
    const bool saved = doc && !doc->children.empty() && doc->children[0]->name == "ceaging1" &&
                       !doc->children[0]->children.empty() && doc->children[0]->children[0]->attribs.size() == 2;
    callv("open_file", {S("skilltestresults.xml")});
    callv("file_set_category", {S("ceaging1"), bhs::make_int(1)});
    callv("file_sort_entries", {S("SCORE_DATA"), S("score"), bhs::make_int(1)});
    const std::string back = bhs::to_utf8(bhs::value_string(callv("file_read_attrib", {S("name"), S("--")}).get()));
    callv("close_file", {});
    set_script_profile_dir("");
    fs::remove_all(dir);
    check(saved && back == "Tester", "script profile files are written and read back from the profile directory");
  }
  {  // scenario editor Save: europe.scx re-written from its decoded lists reads back the same
    const Bytes orig = read_file(files.resolve("scenario/Custom/europe/europe.scx"));
    const Scenario a = parse_scenario(orig);
    ScenarioSave sv;
    sv.players = a.players, sv.units = a.units, sv.buildings = a.buildings, sv.goods = a.goods, sv.items = a.items;
    std::vector<float> h = a.terrain.heights;
    h[100] += 96.0f;
    sv.heights = &h;
    const Scenario b = parse_scenario(write_scenario(orig, sv));
    bool same = b.players.size() == a.players.size() && b.units.size() == a.units.size() && b.buildings.size() == a.buildings.size() &&
                b.goods.size() == a.goods.size() && b.items.size() == a.items.size() && b.terrain.heights == h && b.name == a.name;
    for (size_t i = 0; same && i < a.units.size(); i++)
      same = a.units[i].type == b.units[i].type && a.units[i].cx == b.units[i].cx && a.units[i].cy == b.units[i].cy && a.units[i].angle == b.units[i].angle &&
             a.units[i].who == b.units[i].who;
    for (size_t i = 0; same && i < a.buildings.size(); i++) {
      // Cities come first in both (chunk 7 before 5).
      same = a.buildings[i].type == b.buildings[i].type && a.buildings[i].cx == b.buildings[i].cx && a.buildings[i].city == b.buildings[i].city &&
             a.buildings[i].city_name == b.buildings[i].city_name;
    }
    for (size_t i = 0; same && i < a.players.size(); i++)
      same = a.players[i].name == b.players[i].name && a.players[i].tribe == b.players[i].tribe && a.players[i].techs == b.players[i].techs &&
             a.players[i].types == b.players[i].types && a.players[i].color == b.players[i].color;
    check(same, "a scenario written by the editor reads back with the same players, objects and edited heights");
  }
  { // Custom skirmish: keep the last age edited, including single-age games.
    std::vector<int32_t> whos;
    auto rows = setup_screen::build_random(files, setup_screen::nation_names(rules), &rules, {}, 1, 2, whos);
    auto choose = [&](int rule, int value) {
      const SetupRow* r = setup_screen::find_rule(rows, rule);
      if (!r) throw std::runtime_error("missing skirmish rule");
      setup_screen::set_value(rows, rule, value);
      setup_screen::changed(rows, size_t(r - rows.data()));
    };
    choose(6, 1);  // Custom rules
    choose(16, 7); choose(18, 0);
    check(setup_screen::value_of(rows, 16) == 1 && setup_screen::value_of(rows, 18) == 0,
          "lowering the end to Classical also lowers an Information start");
    choose(16, 7);
    check(setup_screen::value_of(rows, 18) == 6, "raising the start to Information raises an earlier end");
    choose(18, 7); choose(16, 6);
    check(setup_screen::value_of(rows, 18) == 7, "a compatible start preserves the Early Info limit");
  }
  {  // AI builders: a random map where a builder used to stand on its unstarted site (find_nearby_spot did not refuse
     // the target building's footprint) and the leader never researched anything
    Scenario sc = mapgen::load_scenario(files, "random:default:70:7:4:2:");
    for (ScenarioPlayer& p : sc.players) p.is_human = 0;
    auto rg = std::make_unique<Game>(); rg->anims = art.get();
    rg->load(files, sc, rules, 12345);
    while (rg->frame < 3000) rg->do_frame();
    bool all = true;
    for (int32_t who = 0; who < 4; who++) {
      int32_t techs = 0;
      for (int32_t t = kAges; t < 629; t++) techs += has_tech(*rg, who, t) ? 1 : 0;
      all = all && techs > 0;
    }
    check(all, "every AI of a 4-player random map researches within 3000 frames (builders leave unstarted sites)");
  }
  // Quick Battle. The generated town has a city but no library. With the wrong opening the AI
  // waits for research, leaving every citizen idle. Run the real production script with an idle opponent.
  for (int town : {2, 3}) {
    mapgen::Params params;
    params.style = "SAHARA"; params.seed = 42; params.start_town = town;
    net::Setup st;
    st.scenario = mapgen::encode(params); st.seed = params.seed; st.difficulty = 2;
    st.options.resources = 1; st.options.victory = 0;
    for (int who = 0; who < 2; ++who) {
      net::Setup::Player player;
      player.who = who; player.team = who; player.peer = who == 0 ? 0 : -1;
      st.players.push_back(player);
    }
    Scenario sc = mapgen::load_scenario(files, st.scenario);
    net::apply_setup(sc, st, 1);
    auto match = std::make_unique<Game>();
    match->anims = art.get();
    net::apply_game_options(*match, st);
    match->load(files, sc, rules, st.seed);
    const auto report = script_host_load(*match, files, st.scenario, sc);
    check(report.errors.empty() && !report.production_scripts.empty(), "generated map loads the computer's production script");
    for (int frame = 0; frame < 2000 && !match->game_over; ++frame) match->do_frame();
    check(get_first_library(*match, 1) >= 0 && match->leaders[1].gatherers > 0,
          town == 2 ? "Small Town AI builds a library and gathers" : "Large Town AI builds a library and gathers");
  }
  std::printf("%d regressions passed\n", tests);
  return 0;
 } catch (const std::exception& e) { std::fprintf(stderr, "FAIL %s\n", e.what()); return 1; }
}
