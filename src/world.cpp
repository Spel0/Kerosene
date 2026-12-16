// Kerosene - World controls, Time & Weather, Mission.
#include "kerosene.h"

namespace world {
namespace {
// ---- world ----
bool g_freeze = false, g_riot = false, g_riotPlayer = false, g_flee = false, g_noCops = false, g_keepClear = false;
bool g_spareMission = true;
int g_traffic = 4, g_peds = 4, g_gravity = 0, g_clearR = 1, g_clearWhat = 0;
const float kDensity[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
const char* const kDensityNames[] = {"None", "x0.25", "x0.5", "x0.75", "Normal", "x1.5", "x2"};
const float kClearR[] = {25.f, 50.f, 100.f, 250.f};
const char* const kClearNames[] = {"25 m", "50 m", "100 m", "250 m"};
const char* const kClearWhatNames[] = {"Everything", "Peds", "Vehicles"};
const char* const kGravity[] = {"Normal", "Low", "Very Low", "None"};
// CLEAR_AREA takes (position, radius, flags) as in RDR2, whose known flag names include PROJECTILES 0x1,
// BROADCAST 0x80000 and AMBIENT_POPULATION 0x100000. Up to 0.9.0 Kerosene passed 0, and Clear Area did nothing
// visible in game. 0x0B5C0583 is the value gta6master (MIT) passes, taken from a reference trainer; it carries
// the ambient population and projectile bits. Not yet confirmed in game here: the sweep below does the work
// either way, with the deletion Kerosene's spawner already uses (tested).
constexpr int kClearAreaFlags = 0x0B5C0583;
std::vector<Entity> g_frozen;
std::vector<Ped> g_rioters;
double g_nextFreeze = 0, g_nextRiot = 0, g_nextKeepClear = 0;
bool g_noTrains = false;  // Traffic Density None switched the game's random trains and boats off (#52)

// ---- what is around you ----
// GTA VI's nearby lists are short (yours holds about 16 entries), so a wide area is found the way Visuals finds it:
// your list, then the lists of up to `hops` peds found, then the people in the vehicles found. Every entry is
// checked to exist and to be within r of you.
struct Area {
    std::vector<Ped> peds;
    std::vector<Vehicle> vehs;
};

template <typename T>
void addOnce(std::vector<T>& v, const T& e, size_t cap) {
    if (!e.valid() || v.size() >= cap) return;
    for (const T& o : v)
        if (o == e) return;
    v.push_back(e);
}

int hopsFor(float r) { return r <= 30.f ? 4 : r <= 60.f ? 10 : r <= 120.f ? 20 : 40; }

Area gather(float r, size_t cap, int hops) {
    Area a;
    const Ped me = game::me();
    if (!game::exists(me)) return a;
    const Vector3 c = game::coords(me);
    const Vehicle mine = game::vehicle();
    auto within = [&](const Entity& e) { return game::exists(e) && game::dist(game::coords(e), c) <= r; };
    auto addPed = [&](const Ped& p) {
        if (p.valid() && p != me && within(p) && !PED::IS_PED_A_PLAYER(p)) addOnce(a.peds, p, cap);
    };
    auto addVeh = [&](const Vehicle& v) {
        if (v.valid() && v != mine && within(v)) addOnce(a.vehs, v, cap);
    };
    for (const Ped& p : game::nearbyPeds(r, int(cap))) addOnce(a.peds, p, cap);
    for (const Vehicle& v : game::nearbyVehicles(r, int(cap))) addOnce(a.vehs, v, cap);
    for (size_t i = 0; i < a.peds.size() && hops > 0 && a.peds.size() < cap; ++i, --hops) {
        const Ped src = a.peds[i];
        if (!game::exists(src)) continue;
        for (const Ped& p : game::pedsNear(src, 64)) addPed(p);
        for (const Vehicle& v : game::vehiclesNear(src, 32)) addVeh(v);
    }
    // Drivers and passengers: the nearby lists don't always carry the people in vehicles (seats -1..2, as Visuals).
    for (const Vehicle& v : a.vehs)
        for (int seat = -1; seat < 3; ++seat) addPed(VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, seat));
    return a;
}

bool inVehicle(const Ped& p, const Vehicle& v) {
    if (!p.valid() || !game::exists(v)) return false;
    for (int seat = -1; seat < 3; ++seat)
        if (Entity(VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, seat)) == p) return true;
    return false;
}

// Left alone by Clear Area, Freeze and Riot: you, your story character while you are another ped (hidden under
// you), your bodyguards and anyone riding with you.
bool yours(const Ped& p, const Vehicle& mine) {
    return p == game::me() || p == game::basePed() || PED::IS_PED_A_PLAYER(p) || bodyguards::isBodyguard(p) ||
           (mine.valid() && inVehicle(p, mine));
}

// A story mission's own character or vehicle. IS_ENTITY_A_MISSION_ENTITY can't tell: in game (2026-12-06) it was
// true for all 18 ordinary peds and vehicles around you, so GTA VI's ambient population is script-owned, and the
// game's CLEAR_AREA spared them all too. The population type tells: GTA V's ePopulationType has 7 = mission and
// 1-5 = the random kinds (permanent, parked, patrol, scenario, ambient). What Kerosene spawned is never one.
constexpr uint32_t kPopMission = 7;
bool storyMission(const Entity& e) {
    return g_spareMission && !game::spawnedByKerosene(e) && ENTITY::GET_ENTITY_POPULATION_TYPE(e) == kPopMission;
}

// For the log: how many of each population type, and how many say "mission entity" (one line per Clear Area).
std::string census(const std::vector<Entity>& all) {
    int types[16] = {}, other = 0, mission = 0, ours = 0;
    for (const Entity& e : all) {
        if (!game::exists(e)) continue;
        const uint32_t t = ENTITY::GET_ENTITY_POPULATION_TYPE(e);
        if (t < 16) ++types[t]; else ++other;
        mission += ENTITY::IS_ENTITY_A_MISSION_ENTITY(e) ? 1 : 0;
        ours += game::spawnedByKerosene(e) ? 1 : 0;
    }
    std::string s = "population types";
    for (int t = 0; t < 16; ++t)
        if (types[t]) s += util::fmt(" %d:%d", t, types[t]);
    if (other) s += util::fmt(" other:%d", other);
    return s + util::fmt(", mission-entity flag %d, Kerosene's %d", mission, ours);
}

// ---- Clear Area ----
// Kept: you and yours (above), your current and last vehicle and, with Spare Story Missions on, a story mission's
// own peds and vehicles (storyMission). What you spawned with Kerosene goes too. A vehicle carrying a kept ped is
// kept with it.
struct Cleared {
    int peds = 0, vehs = 0, kept = 0;
};

// sweep (Density None, below; 0.11.1, from akarakalp's pull request #111): what Kerosene spawned stays too, so None never
// takes your cars; the game's own CLEAR_AREA isn't used; and when only people are swept, the drivers and passengers of
// traffic stay (a car left without its driver would stand in the road).
Cleared clearArea(float r, int what, int hops, bool log = false, bool sweep = false) {
    Cleared out;
    const Ped me = game::me();
    if (!game::exists(me)) return out;
    const Vector3 c = game::coords(me);
    const Vehicle mine = game::vehicle();
    const Vehicle last = PLAYER::GET_PLAYERS_LAST_VEHICLE();
    const bool peds = what != 2, vehs = what != 1;
    // Found before the game's own clear, so what it removes is counted too.
    Area a = gather(r, 400, hops);
    if (log) {
        std::vector<Entity> all(a.peds.begin(), a.peds.end());
        all.insert(all.end(), a.vehs.begin(), a.vehs.end());
        util::log("world: clear %.0f m found %d peds, %d vehicles; %s", r, int(a.peds.size()), int(a.vehs.size()), census(all).c_str());
    }

    if (what == 0 && ui::settings.experimental && !sweep) {
        MISC::CLEAR_AREA(c, r, kClearAreaFlags);
        FIRE::STOP_FIRE_IN_RANGE(c, r);
        GRAPHICS::REMOVE_DECALS_IN_RANGE(c, r);
    }

    auto keptPed = [&](const Ped& p) { return yours(p, mine) || storyMission(p) || (sweep && game::spawnedByKerosene(p)); };
    std::vector<Vehicle> keptVehs;
    for (Vehicle v : a.vehs) {
        if (!game::exists(v)) continue;
        bool keep = v == mine || v == last || storyMission(v) || (sweep && (game::spawnedByKerosene(v) || !vehs));
        for (int seat = -1; seat < 3 && !keep; ++seat) {
            const Ped occ = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, seat);
            keep = occ.valid() && game::exists(occ) && keptPed(occ);
        }
        if (keep) keptVehs.push_back(v);
    }
    auto inKeptVehicle = [&](const Ped& p) {
        for (const Vehicle& v : keptVehs)
            if (inVehicle(p, v)) return true;
        return false;
    };

    if (peds)
        for (Ped p : a.peds) {
            if (!game::exists(p)) { ++out.peds; continue; }  // the game's clear took it
            if (keptPed(p) || inKeptVehicle(p)) { ++out.kept; continue; }
            if (game::deleteEntity(p)) ++out.peds;
        }
    if (vehs)
        for (Vehicle v : a.vehs) {
            if (!game::exists(v)) { ++out.vehs; continue; }
            if (std::find(keptVehs.begin(), keptVehs.end(), v) != keptVehs.end()) { ++out.kept; continue; }
            // Its driver and passengers go with it (none of them is kept, or the vehicle would be), so nobody is
            // left standing in the road.
            for (int seat = -1; seat < 3; ++seat) {
                Ped occ = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, seat);
                if (occ.valid() && game::exists(occ) && !PED::IS_PED_A_PLAYER(occ)) game::deleteEntity(occ);
            }
            if (game::deleteEntity(v)) ++out.vehs;
        }
    g_frozen.erase(std::remove_if(g_frozen.begin(), g_frozen.end(), [](const Entity& e) { return !game::exists(e); }), g_frozen.end());
    g_rioters.erase(std::remove_if(g_rioters.begin(), g_rioters.end(), [](const Ped& e) { return !game::exists(e); }), g_rioters.end());
    return out;
}

void clearNow() {
    const Cleared c = clearArea(kClearR[g_clearR], g_clearWhat, hopsFor(kClearR[g_clearR]), true);
    std::string kept = c.kept ? util::fmt(", kept %d (yours or story mission)", c.kept) : std::string();
    if (g_clearWhat == 1) util::notify("Cleared %s: %d peds%s", i18n::tr(kClearNames[g_clearR]).c_str(), c.peds, kept.c_str());
    else if (g_clearWhat == 2) util::notify("Cleared %s: %d vehicles%s", i18n::tr(kClearNames[g_clearR]).c_str(), c.vehs, kept.c_str());
    else util::notify("Cleared %s: %d peds, %d vehicles%s", i18n::tr(kClearNames[g_clearR]).c_str(), c.peds, c.vehs, kept.c_str());
    if (c.peds + c.vehs == 0 && c.kept > 0 && g_spareMission)
        util::notify("Everything here counts as a story mission's: switch off Spare Story Missions to clear it");
    util::log("world: clear %s (%s): %d peds, %d vehicles removed, %d kept, game clear %s", kClearNames[g_clearR],
              kClearWhatNames[g_clearWhat], c.peds, c.vehs, c.kept,
              g_clearWhat == 0 && ui::settings.experimental ? "on" : "off");
}

// ---- reveal map (0.10.1, Kyuhl, pull request #48) ----
// SET_MINIMAP_FOW_REVEAL_COORDINATE(point, map) looks `map` up in the fog manager's table and does nothing for a hash
// that isn't there, which is why every name tried up to 0.10.0 did nothing. Read from the running game (1.0.2.1), the
// table holds a single fog map, 0x36548962 (its name isn't known). Reveals on it clear the pause map's fog (checked in
// game, points 20-25 m apart, then the whole map). The cleared fog is kept in the save; the game's only way back,
// RESET_MINIMAP_FOW, fogs the whole map again, explored parts included: so the row asks for a second press.
// Every kFowStep metres over the map's extent, on the worker fiber, a few milliseconds of calls a frame (about 420,000
// points: a time budget instead of #48's fixed 500 a frame, so it's as quick as the frame rate allows without a stutter).
constexpr uint32_t kFogMap = 0x36548962u;
constexpr float kFowStep = 25.f;
// The map's extent: the 1,414 places in locations.txt span x -9832..3147, y -8000..8929; with a margin.
constexpr float kMapX0 = -10500.f, kMapX1 = 3800.f, kMapY0 = -8700.f, kMapY1 = 9600.f;
constexpr double kFrameBudget = 0.004, kConfirmWithin = 4.0;
bool g_revealing = false;
double g_revealAsked = -100;

void revealMap() {
    if (!game::nativeOk(0xA99134918CCB7BFDull)) return util::notify("Reveal Map: this game build doesn't have the native it needs");
    if (g_revealing) return util::notify("Already revealing the map: give it a few seconds");
    const double t = util::now();
    if (t - g_revealAsked > kConfirmWithin) {
        g_revealAsked = t;
        return util::notify("Press Reveal Map again to clear the fog from the whole map. It can't be undone");
    }
    g_revealAsked = -100;
    g_revealing = true;
    util::notify("Revealing the map...");
    jobs::post("Revealing the map", [] {
        const double started = util::now();
        int sent = 0, frames = 0;
        double sliceEnd = util::now() + kFrameBudget;
        for (float y = kMapY0; y <= kMapY1; y += kFowStep)
            for (float x = kMapX0; x <= kMapX1; x += kFowStep) {
                HUD::SET_MINIMAP_FOW_REVEAL_COORDINATE(game::vec(x, y, 0.f), kFogMap);
                if ((++sent & 63) == 0 && util::now() >= sliceEnd) {  // the clock is read every 64 calls
                    WAIT(0);
                    ++frames;
                    sliceEnd = util::now() + kFrameBudget;
                }
            }
        MAP::_SET_MINIMAP_FOW_SHOULD_UPDATE(TRUE, kFogMap);
        util::log("world: reveal map: %d points over %.0f x %.0f m in %.1f s (%d frames)", sent, kMapX1 - kMapX0, kMapY1 - kMapY0,
                  util::now() - started, frames);
        util::notify("Map revealed: open the pause map");
        g_revealing = false;
    });
}

// ---- time & weather ----
float g_speed = 1.0f;
int g_speedPreset = 0;
const float kSpeeds[] = {1.0f, 0.5f, 0.25f, 0.1f};
const char* const kSpeedNames[] = {"1.0x (normal)", "0.5x", "0.25x", "0.1x"};
int g_hour = 12, g_minute = 0;
bool g_clockFrozen = false;
// Weather: weather.cpp (0.9.2).

// ---- mission ----
double g_failArmed = 0;

void unfreezeAll() {
    for (Entity& e : g_frozen)
        if (game::exists(e)) ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    g_frozen.clear();
}

void stopRiot() {
    for (Ped& p : g_rioters)
        if (game::exists(p)) {
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, FALSE);
            TASK::CLEAR_PED_TASKS(p, FALSE, FALSE);
        }
    g_rioters.clear();
}

template <typename T>
std::vector<std::string> names(const T& arr) { return std::vector<std::string>(std::begin(arr), std::end(arr)); }
}  // namespace

void reset() {
    unfreezeAll();
    stopRiot();
    g_freeze = g_riot = g_flee = g_keepClear = false;
    g_traffic = g_peds = 4;  // the density natives are per frame: not calling them hands density back to the game
    if (g_noTrains) { VEHICLE::SET_RANDOM_TRAINS(TRUE); VEHICLE::SET_RANDOM_BOATS(TRUE); g_noTrains = false; }  // Unload too
    if (g_noCops) { g_noCops = false; PED::SET_CREATE_RANDOM_COPS(TRUE); }
    if (g_gravity != 0) { g_gravity = 0; MISC::SET_GRAVITY_LEVEL(0); }
    if (std::fabs(g_speed - 1.f) > 0.001f) { g_speed = 1.f; MISC::SET_TIME_SCALE(1.0f); }
    weather::reset();
}

// 0.11.0: World holds Time & Weather (on the main menu before), and its own rows are grouped: Clear Area with its
// settings on one page, the population on another (their remembered values stay under "world").
int buildWorld(int timeM) {
    int id = ui::create("World", "world");
    const int clearM = ui::create("Clear Area", "world_clear");
    const int popM = ui::create("Traffic & Peds", "world_population");
    ui::get(clearM).rememberAs = "world";
    ui::get(popM).rememberAs = "world";
    ui::get(clearM)
        .action("Clear Area",
                "Removes the peds and vehicles around you, also the ones you spawned with Kerosene. Keeps you, your "
                "bodyguards, anyone riding with you and your current and last vehicle. The notification says how many "
                "went. New ones keep arriving: set the densities to None to keep it empty.",
                [] { clearNow(); })
        .list("Clear Radius", &g_clearR, names(kClearNames), "How far around you Clear Area and Keep Area Clear reach.")
        .list("Clear What", &g_clearWhat, names(kClearWhatNames),
              "Everything: peds, vehicles, and (with Experimental Options on) the game's own area clear for fires, "
              "projectiles and debris. Peds: people only. Vehicles: vehicles and the people in them.")
        .toggle("Keep Area Clear", &g_keepClear,
                "Clears the area again every 1.5 s while you move (same radius and keeps as Clear Area), silently.")
        .noSave()  // it keeps deleting the people and cars around you: never on by itself at a start (Remember Options)
        .toggle("Spare Story Missions", &g_spareMission,
                "Leaves a story mission's own characters and vehicles alone, so Clear Area can't break a mission. If "
                "Clear Area keeps everything, switch this off (and tell us: ViceHook.log has a 'world: clear' line).")
        .exp();
    ui::get(popM)
        .list("Traffic Density", &g_traffic, names(kDensityNames),
              "How many new cars the game creates (moving and parked), held every frame. Cars already there stay: use "
              "Clear Area. None goes further: no trains or boats, and every second the traffic within 100 m is removed "
              "(never your cars or anything Kerosene spawned). Above Normal the game may cap it.")
        .exp()
        .list("Pedestrian Density", &g_peds, names(kDensityNames),
              "How many new people the game creates (walking, ambient and scenario), held every frame. People already "
              "there stay: use Clear Area. None goes further: every second the people within 100 m are removed (never "
              "people in cars, your bodyguards, story characters or anyone Kerosene spawned). Above Normal the game may cap it.")
        .exp()
        .toggle("Peds Flee From You", &g_flee, "Every ambient ped runs from you (held every frame).")
        .exp()
        .toggle("No Random Police", &g_noCops,
                "No ambient police are created (patrols). Police sent after a wanted level still come.",
                [] { PED::SET_CREATE_RANDOM_COPS(g_noCops ? FALSE : TRUE); })
        .exp();
    ui::get(id)
        .link("Time & Weather", timeM, "Slow motion, the time of day, every weather type of the game, rain, wind and snow.")
        .link("Clear Area", clearM, "Remove the peds and vehicles around you, how far and which, or keep the area clear.")
        .toggle("Freeze Traffic & Peds", &g_freeze,
                "Freezes every ped and vehicle around you (rescanned every second, 80 m). Switching it off unfreezes them all. "
                "Not your bodyguards or anyone in your vehicle.",
                [] { if (!g_freeze) unfreezeAll(); })
        .noSave()  // Freeze Traffic and Riot Mode never start by themselves (Remember Options)
        .toggle("Riot Mode", &g_riot,
                "Arms the peds around you and sets them on each other (not your bodyguards). Off: they calm down (tasks cleared).",
                [] { if (!g_riot) stopRiot(); })
        .noSave()
        .toggle("Riot Includes You", &g_riotPlayer, "Rioters may target you too.")
        .link("Traffic & Peds", popM, "How many cars and people the game creates, peds fleeing from you, no random police.")
        .list("Gravity", &g_gravity, names(kGravity), "World gravity level. Turn Everything Off sets it back to Normal.",
              [] { MISC::SET_GRAVITY_LEVEL(g_gravity); })
        .exp()
        .action("Reveal Map",
                "Clears the fog from the whole pause map, in a few seconds. Press it twice: this can't be undone. It's saved with "
                "your game, and the game can only bring the fog back for the entire map at once, places you explored yourself "
                "included.",
                [] { revealMap(); });
    return id;
}

// Lab: `area R [FLAGS]` runs only the game's CLEAR_AREA with those flags (default Kerosene's) and logs how many of
// the peds and vehicles within R it removed, to settle which flags do what in game.
void labArea(float r, uint32_t flags) {
    const Ped me = game::me();
    if (!game::exists(me)) return util::log("lab: area: no player");
    Area a = gather(r, 400, hopsFor(r));
    std::vector<Entity> all(a.peds.begin(), a.peds.end());
    all.insert(all.end(), a.vehs.begin(), a.vehs.end());
    util::log("lab: area %.0f: %s", r, census(all).c_str());
    MISC::CLEAR_AREA(game::coords(me), r, int(flags));
    int peds = 0, vehs = 0;
    for (const Ped& p : a.peds) peds += !game::exists(p);
    for (const Vehicle& v : a.vehs) vehs += !game::exists(v);
    util::log("lab: area %.0f flags 0x%08X: %d of %d peds, %d of %d vehicles gone", r, flags, peds, int(a.peds.size()), vehs,
              int(a.vehs.size()));
}

int buildTime() {
    int id = ui::create("Time & Weather", "time_weather");
    ui::get(id)
        .list("Slow Motion Preset", &g_speedPreset, names(kSpeedNames), "Game speed presets.", [] { g_speed = kSpeeds[g_speedPreset]; })
        .noSave()  // the game speed and the clock always start as the game has them (Remember Options)
        .real("Game Speed", &g_speed, 0.1f, 1.0f, 0.05f, "%.2fx", "Fine control of game speed (MISC::SET_TIME_SCALE, held every frame).")
        .noSave()
        .integer("Time of Day", &g_hour, 0, 23, 1, "%02d:00", "Scrub the clock: the game follows as you scroll.",
                 [] { CLOCK::SET_CLOCK_TIME(g_hour, g_minute, 0, FALSE); })
        .noSave()
        .integer("Minute", &g_minute, 0, 55, 5, ":%02d", "Fine-tune the minute.", [] { CLOCK::SET_CLOCK_TIME(g_hour, g_minute, 0, FALSE); })
        .noSave()
        .action("Morning 07:00", "", [] { g_hour = 7; g_minute = 0; CLOCK::SET_CLOCK_TIME(7, 0, 0, FALSE); })
        .action("Noon 12:00", "", [] { g_hour = 12; g_minute = 0; CLOCK::SET_CLOCK_TIME(12, 0, 0, FALSE); })
        .action("Sunset 19:00", "", [] { g_hour = 19; g_minute = 0; CLOCK::SET_CLOCK_TIME(19, 0, 0, FALSE); })
        .action("Midnight 00:00", "", [] { g_hour = 0; g_minute = 0; CLOCK::SET_CLOCK_TIME(0, 0, 0, FALSE); })
        .toggle("Freeze Clock", &g_clockFrozen, "Stops time from passing.", [] { CLOCK::PAUSE_CLOCK(g_clockFrozen ? TRUE : FALSE, FALSE); })
        .noSave();
    weather::addItems(id);
    return id;
}

int buildMission() {
    int id = ui::create("Mission", "mission");
    const int launcher = mission::buildMenu();
    ui::get(id)
        .action("Force Mission Fail (Wasted)",
                "GTA VI has no mission-abort native, so this fails the active mission the way the game does: you get "
                "wasted (God Mode is switched off first) and the game's fail screen offers its retry / skip options. "
                "Press twice to confirm.",
                [] {
                    double t = util::now();
                    if (t > g_failArmed) {
                        g_failArmed = t + 3.0;
                        return util::notify("Press Force Mission Fail again within 3 s to confirm");
                    }
                    g_failArmed = 0;
                    player::State before = player::state();
                    player::state().god = false;
                    player::applyOffs(before);
                    ENTITY::SET_ENTITY_HEALTH(game::me(), 0, Entity{}, FALSE, FALSE);
                }).exp()
        .link("Mission Launcher", launcher,
              "Browse the story mission catalog (Kerosene\\missions.txt), filter by chapter or search, launch/replay any "
              "mission through the game's MissionReplayService, skip/restart stages, abort to free roam, and see live status. "
              "Out-of-order missions can break story progress: back up your saves first.")
        .exp()
        .action("Abort Mission Directly",
                "Quits the active mission or Replay Sandbox through the game's Pause-menu Quit Mission event (same as "
                "Mission Launcher > Abort).", [] { mission::abort(); }).exp()
        .action("Skip to Next Checkpoint",
                "Sends the game's Pause-menu Skip Stage event (same as Mission Launcher > Skip Current Mission Stage).",
                [] { mission::pauseAction(0); }).exp();
    return id;
}

void tick(double now) {
    Ped me = game::me();
    if (!me.valid()) return;
    // Every frame. SET_TIME_SCALE is held while slowed (as ViceMenu does) and set back to 1.0 once.
    static bool s_slowed = false;
    if (std::fabs(g_speed - 1.f) > 0.001f) { MISC::SET_TIME_SCALE(g_speed); s_slowed = true; }
    else if (s_slowed) { MISC::SET_TIME_SCALE(1.0f); s_slowed = false; }

    if (g_traffic != 4) {
        VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[g_traffic]);
        VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[g_traffic]);
        VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[g_traffic]);
    }
    if (g_peds != 4) {
        PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[g_peds]);
        PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[g_peds]);
        PED::_SET_AMBIENT_PED_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[g_peds]);  // as gta6master holds it too
    }
    if (g_flee) PLAYER::SET_ALL_RANDOM_PEDS_FLEE_THIS_FRAME(me);
    static double s_nextCops = 0;  // a switch, not a per-frame native: held every 0.75 s in case a script turns it back
    if (g_noCops && now >= s_nextCops) { s_nextCops = now + 0.75; PED::SET_CREATE_RANDOM_COPS(FALSE); }
    if (g_keepClear && now >= g_nextKeepClear) {
        g_nextKeepClear = now + 1.5;
        clearArea(kClearR[g_clearR], g_clearWhat, std::max(2, hopsFor(kClearR[g_clearR]) / 2));  // lighter: it repeats
    }

    // Density None (#52; 0.11.1, from akarakalp's pull request #111): the multipliers above only hold for the frame they're
    // called in, and plugin scripts run on about a third of the game's frames (20 ticks a second at 60 fps), so the game
    // kept creating traffic and people on the others. None also switches off the game's random trains and boats, shrinks
    // the range ambient cars are made in, and every second removes the traffic or people that still appeared within 100 m
    // (never you, your cars, bodyguards, story-mission characters or anything Kerosene spawned). One sweep for both, and
    // none while Keep Area Clear does the same.
    const bool noTraffic = g_traffic == 0;
    if (noTraffic != g_noTrains) {
        VEHICLE::SET_RANDOM_TRAINS(noTraffic ? FALSE : TRUE);
        VEHICLE::SET_RANDOM_BOATS(noTraffic ? FALSE : TRUE);
        g_noTrains = noTraffic;
    }
    if (noTraffic) VEHICLE::SET_AMBIENT_VEHICLE_RANGE_MULTIPLIER_THIS_FRAME(0.f);
    static double s_nextSweep = 0;
    if ((g_traffic == 0 || g_peds == 0) && !g_keepClear && now >= s_nextSweep) {
        s_nextSweep = now + 1.0;
        clearArea(100.f, g_traffic == 0 && g_peds == 0 ? 0 : g_traffic == 0 ? 2 : 1, 2, false, true);
    }

    weather::tick(now);

    // Freeze traffic & peds: once a second, freeze whatever is new around you.
    if (g_freeze && now >= g_nextFreeze) {
        g_nextFreeze = now + 1.0;
        auto add = [](const Entity& e) {
            for (const Entity& f : g_frozen) if (f == e) return;
            ENTITY::FREEZE_ENTITY_POSITION(e, TRUE);
            g_frozen.push_back(e);
        };
        const Area a = gather(80.f, 96, 8);
        const Vehicle mine = game::vehicle();
        for (const Ped& p : a.peds)
            if (!yours(p, mine) && !PED::IS_PED_IN_ANY_VEHICLE(p, FALSE, FALSE, FALSE)) add(p);
        for (const Vehicle& v : a.vehs) {
            bool carriesYours = false;
            for (int seat = -1; seat < 3 && !carriesYours; ++seat) {
                const Ped occ = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, seat);
                carriesYours = occ.valid() && game::exists(occ) && yours(occ, mine);
            }
            if (!carriesYours) add(v);
        }
        g_frozen.erase(std::remove_if(g_frozen.begin(), g_frozen.end(), [](const Entity& e) { return !game::exists(e); }), g_frozen.end());
    }
    // Riot: every 2 s, arm new peds and point each idle one at a random neighbour.
    if (g_riot && now >= g_nextRiot) {
        g_nextRiot = now + 2.0;
        std::vector<Ped> crowd;
        const Vehicle mine = game::vehicle();
        for (const Ped& p : gather(60.f, 32, 6).peds)
            if (crowd.size() < 24 && !yours(p, mine)) crowd.push_back(p);
        for (size_t i = 0; i < crowd.size(); ++i) {
            Ped p = crowd[i];
            if (PED::IS_PED_DEAD_OR_DYING(p, TRUE)) continue;
            bool known = false;
            for (const Ped& r : g_rioters) known = known || r == p;
            if (!known) {
                game::giveWeaponSet(p, int(i % 3));
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
                g_rioters.push_back(p);
            }
            Ped target;
            if (g_riotPlayer && rand() % 4 == 0) target = me;
            else if (crowd.size() > 1) target = crowd[(i + 1 + size_t(rand()) % (crowd.size() - 1)) % crowd.size()];
            if (target.valid() && target != p && !PED::IS_PED_IN_COMBAT(p, target)) TASK::TASK_COMBAT_PED(p, target, 0, 0, 0, 0);
        }
        g_rioters.erase(std::remove_if(g_rioters.begin(), g_rioters.end(), [](const Ped& e) { return !game::exists(e); }), g_rioters.end());
    }
}

}  // namespace world
