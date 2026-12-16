#include <sstream>
#include "version.h"
// Kerosene simulator: runs the real plugin source against a fake GTA VI + ViceHook on Linux.
// Fibers are ucontext coroutines scheduled once per frame like ViceHook's tick; keys arrive through
// the registered keyboard handler; every native call is checked against the NativeDB cell count.
#include <filesystem>
#include <chrono>
#include <ucontext.h>
#include <cstdlib>
#include <cstdarg>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <functional>
#include <algorithm>
#include <array>
#include "windows.h"
#include "main.h"
#include "native_db.inc"

double g_simTime = 100.0;
static std::string g_root = getenv("KEROSENE_SIM_ROOT") ? getenv("KEROSENE_SIM_ROOT") : "run/";
static std::string util_hex8(uint32_t v) { char b[12]; snprintf(b, sizeof b, "%08X", v); return b; }
std::string simPath(const wchar_t* w) {
    std::string s;
    for (; *w; ++w) s += (*w == L'\\') ? '/' : char(*w);
    return s;
}
// The game's program (module 0) is larp.exe when KEROSENE_SIM_LAYER is set (larp hotkeys, issue #5), MiniXS.exe when
// it is minixs or minixs-migrate (a fork of larp, beside the game's files), Nerr's runtime\bin\larp.exe when it is nerr
// or nerr-migrate (in the run folder, so "Nerr Launcher.exe" two folders up can be found); Kerosene's own module (the
// handle DllMain gets) is the plugin in the mods folder.
DWORD GetModuleFileNameW(HMODULE m, wchar_t* b, DWORD) {
    const char* layerEnv = getenv("KEROSENE_SIM_LAYER");
    std::string p = !m && layerEnv ? (strncmp(layerEnv, "minixs", 6) == 0 ? std::string("C:\\Games\\GTA6\\MiniXS.exe")
                                      : strncmp(layerEnv, "nerr", 4) == 0 ? g_root + "nerr\\runtime\\bin\\larp.exe"
                                                                          : std::string("C:\\larp\\bin\\larp.exe"))
                                   : g_root + "mods/Kerosene.asi";
    for (size_t i = 0; i <= p.size(); ++i) b[i] = wchar_t(i < p.size() ? p[i] : 0);
    return DWORD(p.size());
}

// ------------------------------------------------------------------ checks
static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do { if (cond) { ++g_pass; printf("  PASS  "); } else { ++g_fail; printf("  FAIL  "); } printf(__VA_ARGS__); printf("\n"); } while (0)

// ------------------------------------------------------------------ murmur (same as plugin)
static uint64_t rotl64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static uint64_t fmix64(uint64_t k) { k ^= k >> 33; k *= 0xff51afd7ed558ccdULL; k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ULL; k ^= k >> 33; return k; }
static uint64_t mkey(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
    const uint8_t* d = (const uint8_t*)s.data(); size_t len = s.size(), nb = len / 16; uint64_t h1 = 0, h2 = 0;
    const uint64_t c1 = 0x87c37b91114253d5ULL, c2 = 0x4cf5ad432745937fULL;
    for (size_t i = 0; i < nb; ++i) { uint64_t k1, k2; memcpy(&k1, d + i * 16, 8); memcpy(&k2, d + i * 16 + 8, 8);
        k1 *= c1; k1 = rotl64(k1, 31); k1 *= c2; h1 ^= k1; h1 = rotl64(h1, 27); h1 += h2; h1 = h1 * 5 + 0x52dce729;
        k2 *= c2; k2 = rotl64(k2, 33); k2 *= c1; h2 ^= k2; h2 = rotl64(h2, 31); h2 += h1; h2 = h2 * 5 + 0x38495ab5; }
    const uint8_t* t = d + nb * 16; uint64_t k1 = 0, k2 = 0;
    for (int i = int(len & 15) - 1; i >= 8; --i) k2 ^= uint64_t(t[i]) << ((i - 8) * 8);
    if ((len & 15) > 8) { k2 *= c2; k2 = rotl64(k2, 33); k2 *= c1; h2 ^= k2; }
    for (int i = std::min(int(len & 15), 8) - 1; i >= 0; --i) k1 ^= uint64_t(t[i]) << (i * 8);
    if ((len & 15) > 0) { k1 *= c1; k1 = rotl64(k1, 31); k1 *= c2; h1 ^= k1; }
    h1 ^= len; h2 ^= len; h1 += h2; h2 += h1; h1 = fmix64(h1); h2 = fmix64(h2); h1 += h2; return h1;
}
static uint32_t joaat(const char* s) { uint32_t h = 0; for (; *s; ++s) { char c = *s; if (c >= 'A' && c <= 'Z') c += 32; h += uint8_t(c); h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; h += h << 15; return h; }

// ------------------------------------------------------------------ fake world
struct Ent { int kind = 0; uint64_t model = 0; float x = 0, y = 0, z = 0, h = 0, rx = 0, ry = 0; bool frozen = false, visible = true, deleted = false, mission = false, collision = true; uint32_t pop = 0; };
static std::map<uint64_t, Ent> W;
static uint64_t g_nextId = 0x3000;
static const uint64_t PLAYER = 0x1000, PLAYER_KEY = 0x6B13B6B43F959856ull;
static std::set<uint64_t> g_vehKeys, g_pedOk, g_boats;
static std::set<uint64_t> g_objKeys;   // Spawn by Hash (0.12.0): object models the game has (empty: none, as before)
static std::set<uint32_t> g_weaponOk;  // and weapons IS_WEAPON_VALID accepts (empty: the default answer, as before)
static std::map<uint32_t, uint32_t> g_simWeaponGroup;  // GET_WEAPONTYPE_GROUP's answers (the ammo run)
static std::map<uint32_t, int> g_simMaxAmmo;           // GET_MAX_AMMO's answers (the ammo run; none: the default 0)
static uint32_t g_simCurrentWeapon = 0;                // GET_CURRENT_PED_WEAPON's answer (the ammo run)
static std::set<uint64_t> g_lazyPeds, g_requested;  // peds the game knows only once they've been requested (REQUEST_MODEL)
static uint64_t newEnt(int kind, uint64_t model, float x, float y, float z, float h) { uint64_t id = g_nextId++; Ent e; e.kind = kind; e.model = model; e.x = x; e.y = y; e.z = z; e.h = h; W[id] = e; return id; }
static bool alive(uint64_t a) { auto it = W.find(a); return it != W.end() && !it->second.deleted; }
static uint64_t g_playerVeh = 0;
static std::map<uint64_t, uint64_t> g_simDrivers;  // an ambient vehicle's driver (0.11.1: Density None spares people in cars)
static bool g_simRefuseOccupied = false;  // the game won't delete a vehicle you still sit in (0.11.1, #112)
static int g_simLateExit = 0, g_simExitIn = 0;  // CLEAR_PED_TASKS_IMMEDIATELY gets you out this many frames later (#112)
static uint64_t g_playerPed = 0x1000;  // CHANGE_PLAYER_PED moves this
static std::map<uint64_t, uint32_t> g_brawl;          // brawling style per ped (0.11.0)
static std::map<std::pair<uint64_t, int>, bool> g_pflags;  // ped config flags set by Kerosene
static std::set<uint64_t> g_simHuman;  // peds IS_PED_HUMAN says yes to (0.11.0: Play as Nearest NPC)
static bool g_simRefuseSwitch = false;
static bool g_simOtherLead = true, g_simLeadReady = true, g_simLuciaSpawns = false, g_simJasonInCar = false;  // _IS_OTHER_PROTAGONIST_AVAILABLE, _IS_PROTAGONIST_PED_READY_FOR_SWITCH (Match Body)  // CHANGE_PLAYER_PED does nothing (issue #41: a restore that fails)
static bool g_simPhone = false;         // the phone is up: IS_PED_RUNNING_MOBILE_PHONE_TASK on the ped you control (#41)
Ent& playerPos() { return alive(g_playerVeh) ? W[g_playerVeh] : W[0x1000]; }  // a seated player moves with the car
// ped AI, just enough for the bodyguards (issue #10): who fights whom, who hurt whom, who is shooting, sides
static std::set<std::pair<uint64_t, uint64_t>> g_combat;  // (ped, target): IS_PED_IN_COMBAT; a new task replaces it
static std::map<uint64_t, std::set<uint64_t>> g_hurtBy;    // victim -> attackers since CLEAR_ENTITY_LAST_DAMAGE_ENTITY
static std::set<uint64_t> g_shooting;
static std::map<uint64_t, uint32_t> g_rel;                 // relationship group; the player's is PLAYER, others CIVMALE
static std::map<uint64_t, uint32_t> g_relHome, g_shield;    // the group it goes back to; the group that can't hurt it
static uint64_t g_copModel = 0;                            // peds of this model are made in the COP group (a SWAT stand-in)
static std::map<uint64_t, int> g_law;                      // law flags (police / SWAT models start with some)
static std::map<uint64_t, uint64_t> g_lawTarget;           // a police model's law response: who it chases (not "combat")
static std::set<std::pair<uint64_t, uint64_t>> g_facing;   // (ped, other): IS_PED_FACING_PED
static std::map<uint64_t, uint64_t> g_target;              // GET_CURRENT_TARGET_FOR_PED: set by its combat task
static uint32_t relOf(uint64_t p);
// The game's answer to a hit: the victim (and its whole relationship group nearby) fights the attacker, unless the
// victim can't be hurt by the attacker's group. A police model with its law flags goes after you on any hit.
static void hit(uint64_t victim, uint64_t attacker) {
    if (g_shield.count(victim) && g_shield[victim] == relOf(attacker)) return;
    g_hurtBy[victim].insert(attacker);
    const uint32_t grp = relOf(victim);
    for (auto& [id, e] : W) if (e.kind == 0 && !e.deleted && id != attacker && relOf(id) == grp && std::hypot(e.x - W[victim].x, e.y - W[victim].y) < 30.f) { for (auto it = g_combat.begin(); it != g_combat.end();) it = it->first == id ? g_combat.erase(it) : std::next(it); g_combat.insert({id, attacker}); }
}
static uint32_t relOf(uint64_t p) { return g_rel.count(p) ? g_rel[p] : joaat(p == g_playerPed ? "PLAYER" : "CIVMALE"); }
static void dropCombat(uint64_t p) { g_target.erase(p); g_shooting.erase(p);  // a new task or a clear: it stops firing
    for (auto it = g_combat.begin(); it != g_combat.end();) it = it->first == p ? g_combat.erase(it) : std::next(it); }

// camera
static float g_camYaw = 30.f, g_camPitch = -8.f;  // gameplay cam, degrees
static std::map<int, uint32_t> g_cams; static int g_nextCam = 3, g_activeCam = -1; static bool g_renderScript = false;
static float g_camPos[3] = {0, 0, 0};
static float g_camRot[3] = {0, 0, 0};  // 0.12.0: the script camera's pitch and heading (SET_CAM_ROT)
static int g_groundCalls = 0;
static float g_simGround = NAN;  // a run's own ground height (the Super Jump run's Explosive Landing); NAN: as before
static std::map<uint64_t, uint32_t> g_applied;  // vehicle -> the preset applied to it
// Trackers (0.9.2): a part from the factory preset. The tracked models below come out with integrated_tracker; a
// preset with a tracker in its parts fits one, a tracker-free preset takes it off. The remove-part native takes it
// off when g_removeWorks (the game may ignore it from a plugin: then Kerosene must fall back to a clean preset).
static std::map<uint64_t, uint32_t> g_tracker;  // vehicle -> the tracker item fitted
static bool g_removeWorks = true;
static int g_removeCalls = 0;
static const uint32_t kIntegratedTracker = 0x3A402C7Eu;
namespace game { bool setPlayerModel(uint64_t key); bool restoreOriginal(std::string* why = nullptr); Ped me(); bool playAsNpc(const Ped& p); }
namespace asplayer { bool* enabled(); std::string compare(); }
namespace failsafe { void testReset(); void restore(int w, bool golden); }  // failsafe.cpp (0.12.0)
namespace game { int lead(); int swappedFrom(); }
namespace peds { void testBecome(uint64_t key, const std::string& label, int look); bool testIsAnimal(uint64_t key); void testRestore(); }
namespace player { void testSwap(); void reset(); }  // Swap Character, as the row does (0.12.0)
namespace wearlook { int* mode(); bool* keep(); bool* match(); char bodyOf(uint64_t model); int start(uint64_t model, int index, std::string* why); std::string status(); void revert(); void again(); void testReset(); uint64_t model(); bool active(); }
namespace animals { bool controlling(); void becameAnimal(const Ped& me); }
namespace vmods {  // the simulator's mod component (vehmods.cpp)
void simReset(bool on, uint32_t kit); void simSlot(uint32_t slot, const std::vector<uint32_t>& parts); bool simListed(uint32_t item);
void simCatalogItem(uint32_t hash, uint32_t slot); void simHooks(void (*add)(uint64_t, uint32_t), std::vector<uint32_t> (*fitted)(uint64_t));
}
namespace models {  // as in core.h (models.cpp)
struct Model { std::string name; std::string category; uint64_t key = 0; int8_t state = 0; std::string setup; std::string title; };
enum Kind { VEHICLES, PEDS };
void load();
std::vector<Model>& list(Kind k);
}  // namespace models
namespace wardrobe { void testWear(uint32_t id); void testRemove(uint32_t id); void testPedWear(const Ped& p, uint32_t id); void testPedTakeOff(const Ped& p, uint32_t id);
                     void testPedStrip(const Ped& p); void testPedRestore(const Ped& p); void testPedKeep(const Ped& p, bool on); bool testPedSaveOutfit(const Ped& p, int slot);
                     void testPedWearOutfit(const Ped& p, int slot); void testDressLikeMe(const Ped& p); int testPedState(const Ped& p, int what);
                     void testPedLook(const Ped& p, int index); int testPedLastLook(const Ped& p);
                     std::string testPedOutfitValue(const Ped& p, int slot); void testSelfWearOutfit(int slot); std::string testStoryOutfit(); void testApplyStoryList(const std::string& list); void testRestoreStoryOutfit(); void testStoryLiveOff(uint32_t item); bool testLayers(std::vector<std::string>* rows, const std::string& select); int testLayersReads(); int testReloadLayers();
                     bool testListed(uint32_t id, bool both); std::string testRowName(uint32_t id, bool both); bool testPedListed(uint32_t id, bool male, int key); int testWhoMale(); void testTakeAll(); void testPutBack(); std::string testCatTitle(uint32_t id, bool male); int testBehaviourCat(uint32_t id);
                     int testExtraCount(int kind); uint32_t testExtraPick(int kind, int gender, uint32_t* pack); void testWearExtraStory(uint32_t item, uint32_t pack); void testPhoneCase(uint32_t id);
                     bool testExtraRows(const std::string& group, bool both, std::vector<std::string>* rows, const std::string& select);
                     int testExtraScans(); void testExtraFilter(const std::string& f);
                     std::vector<std::pair<uint32_t, std::string>> findItems(const std::string& text, size_t most);
                     void testStoryLook(int index); int testStoryLastLook(); bool testOpenWardrobePage(int i, uint32_t catItem);
                     int testSlotCount(const std::string& which); void testAddSlots(const std::string& which);
                     int savedNpcSlots(); void addSavedNpcSlots();
                     bool saveNpc(const Ped& p, int slot, std::string* what); uint64_t savedNpcModel(int slot); std::string savedNpcSummary(int slot);
                     std::string savedNpcLabel(int slot); bool clearSavedNpc(int slot); int testSavedNpcReads(); }
namespace looks {  // looks.cpp, simulator build only (Character Looks, pull request #26)
extern bool simOn; extern std::map<uint64_t, int> simLooks; extern double simLoadSeconds; extern int simRefuseAsks, simRefusals; extern uint64_t simLastDonor;
extern int simDresses, simAsks, simDressCalls;
extern std::set<uint64_t> simPinned; extern std::function<void(uint64_t)> simPin;  // kit pins (0.12.0)
}
namespace wardrobe { int testPins(uint64_t model); }  // kit pins: how many are kept (+1000 when `model` is one)
namespace looks {
extern std::function<void(const Ped&, int)> simDress;
}
namespace npc { void select(const Ped& p); }
namespace ui { void open(); void close(); void pop(); void refresh(); bool isOpen(); }
namespace util {  // util.cpp (Reset Kerosene's tests, 0.12.0; the Spooner's, 0.12.0)
std::string trim(const std::string& s); uint64_t modelKey(const std::string& name);
std::wstring dataDir(); bool writeFile(const std::wstring& path, const std::string& text); void writeFileSoon(const std::wstring& path, const std::string& text);
bool fileExists(const std::wstring& p); std::vector<std::string> readLines(const std::wstring& path); void holdFiles(const std::vector<std::wstring>& paths, double seconds);
}
namespace resetkero { void testArmReset(); }
namespace spooner { bool active(); bool browserShown(); }
namespace pads { extern int g_simCamKeep; extern bool g_simCamRight; }
namespace sandbox { void recoverAfterReload(); }
namespace remember { void forget(); }
namespace ui { extern const int kChristmasAccent; int themeCount(); }  // ui.cpp (the holiday theme)
namespace simcat {  // the wardrobe catalog, to pick real pieces by category
struct CatCategory { const char* name; int group; const char* male; const char* female; };
struct CatItem { uint32_t id; uint16_t cat; uint16_t name, variant; uint8_t gender, flags; uint16_t parts; };
struct ExtraItem { uint32_t item, pack; int16_t cat; uint16_t name, variant; uint8_t gender, kind; };
struct ThemeItem { uint32_t item, pack; uint8_t theme, extra; };
struct KitAlt { uint32_t item, pack, alt; };
struct KitPin { uint32_t item; uint64_t model; };
struct KitWith { uint32_t item, pack, with, withPack; };
#include "wardrobe_catalog.inc"
static uint32_t pick(const char* cat, int nth = 0) {
    for (const CatItem& c : kItems) if (std::string(kCats[c.cat].name) == cat && c.gender != 2 && nth-- == 0) return c.id;
    return 0;
}
}
namespace vtrackers { bool presetHasTracker(uint32_t preset); void watch(const Vehicle& v, bool fixedVersion, const std::string& label, bool loud); }
namespace vpresets { bool bodyless(uint32_t preset); }
namespace metaped {  // as in kerosene.h (metaped.cpp)
struct StripResult {
    bool ok = false, base = false, baseKept = true, bodyAssumed = false;
    std::vector<uint32_t> seen, requested, removed, returned, leftOn;
    std::string why;
};
StripResult plan(const std::vector<uint32_t>& categories, bool bodyKnown = false);
extern bool simOn; extern std::vector<uint32_t> simLook; extern int simRemoves;  // metaped.cpp, simulator build only
extern std::vector<uint64_t> simDefs; extern std::function<void(const std::vector<uint32_t>&)> simDress;
struct Component { uint32_t cat = 0; uint64_t def = 0; };
extern std::function<bool(const Ped&, std::vector<Component>*)> simLookOf;  // a hidden ped's own look (the way back)
bool removeItem(const Ped& p, uint32_t item, std::string* why);
extern int simLoadRequests; extern std::map<uint32_t, int> simRequests; extern std::set<uint32_t> simNoKey; extern int simGender; extern std::set<uint32_t> simKeyless; extern std::set<uint32_t> simUnregistered; extern std::set<uint32_t> simNoLoad; extern std::set<uint32_t> simDefaultPackOnly;  // one piece onto any ped (0.10.0)
std::string name(uint32_t category);
std::string list(const std::vector<uint32_t>& categories);
}

// Wardrobe (0.9.2): a story character's inventory (root > character > wardrobe > pieces) and the equip native that
// flips a piece's worn flag; the game's dressing is modelled in the test (metaped::simDress).
struct InvRec { uint64_t id; uint32_t item, slot; uint64_t parent; bool worn; std::vector<uint64_t> kids; };
static std::map<uint64_t, InvRec> g_inv;  // empty: no wardrobe (the natives say no)
static std::map<uint32_t, uint32_t> g_pieceCat;  // item -> MetaPed category the dress call puts on
static void invAdd(uint64_t id, uint64_t parent, uint32_t item, bool worn) {
    g_inv[id] = {id, item, 0x1000u + uint32_t(id), parent, worn, {}};
    if (parent) g_inv[parent].kids.push_back(id);
}
static void invWrite(const InvRec& r, uint64_t out) {
    uint8_t* b = (uint8_t*)out;
    memset(b, 0, 0x40);
    uint64_t g[2] = {r.id, 0x5151}, pg[2] = {r.parent, r.parent ? 0x5151u : 0u};
    memcpy(b, g, 16); memcpy(b + 0x10, &r.item, 4); memcpy(b + 0x14, pg, 16); memcpy(b + 0x24, &r.slot, 4);
    b[0x28] = r.worn; uint32_t k = uint32_t(r.kids.size()); memcpy(b + 0x38, &k, 4);
}

// ------------------------------------------------------------------ terrain and collision streaming (KEROSENE_SIM_TP)
// A pessimistic model of the game's collision streaming, for the teleport landing (0.9.2): collision streams in only
// around the player, for map tiles whose height range (ground -5 .. +30 m) is within 150 m of the player's height,
// after 0.3 s there, and goes when the player is 900 m away. From 800 m up nothing loads (what put people under the
// hills). REQUEST_COLLISION_AT_COORD streams nothing here (unknown in game), unless g_reqStreams.
static bool g_tpWorld = false, g_reqStreams = false, g_collReports = true, g_flakyNext = false;
static double g_flakyUntil = 0;  // the mover isn't held up by the ground until then (collision "loaded" but not solid yet)
static std::vector<std::array<float, 3>> g_reqs;
static bool tpVoid(float x, float);
static bool tpOcean(float x, float y) { return !tpVoid(x, y) && (x > 2800.f || x < -9000.f || y < -7000.f); }
static bool tpVoid(float x, float) { return std::fabs(x - 20000.f) < 600.f; }
static bool tpRiver(float x, float y) { return std::hypot(x - 257.2f, y - 4140.5f) < 80.f; }
static float tpT(float x, float y) {
    if (tpOcean(x, y)) return -25.f;
    if (tpRiver(x, y)) return 1.f;
    if (x > -6500.f && x < -2000.f && y > 2000.f && y < 7500.f) return 12.f + 100.f * (1.f + std::sin(x / 700.f) * std::cos(y / 900.f));
    return 12.f;
}
static bool tpWaterAt(float x, float y, float* h) {
    if (tpOcean(x, y)) { *h = 0.f; return true; }
    if (tpRiver(x, y)) { *h = 4.f; return true; }
    return false;
}
struct Tile { float zmin = 0, zmax = 0; double loadedFor = 0; bool loaded = false; };
static std::map<std::pair<int, int>, Tile> g_tiles;
static std::pair<int, int> tileKey(float x, float y) { return {int(std::floor(x / 200.f)), int(std::floor(y / 200.f))}; }
static Tile& tileOf(std::pair<int, int> k) {
    auto it = g_tiles.find(k);
    if (it != g_tiles.end()) return it->second;
    Tile t; float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i <= 4; ++i) for (int j = 0; j <= 4; ++j) { float z = tpT(k.first * 200.f + i * 50.f, k.second * 200.f + j * 50.f); lo = std::min(lo, z); hi = std::max(hi, z); }
    t.zmin = lo - 5.f; t.zmax = hi + 30.f;
    return g_tiles[k] = t;
}
static bool tpLoaded(float x, float y) { return !tpVoid(x, y) && tileOf(tileKey(x, y)).loaded; }
static void tpStream(float x, float y, float z, double dt) {
    auto k = tileKey(x, y);
    for (int i = -1; i <= 1; ++i) for (int j = -1; j <= 1; ++j) {
        Tile& t = tileOf({k.first + i, k.second + j});
        if (z >= t.zmin - 150.f && z <= t.zmax + 150.f) { t.loadedFor += dt; if (t.loadedFor >= 0.3) t.loaded = true; }
    }
}

static bool g_wasFrozen = false;
static void tpWorldTick() {
    const double dt = 1.0 / 60.0;
    Ent& m = playerPos();
    tpStream(m.x, m.y, m.z, dt);
    if (g_reqStreams) for (auto& r : g_reqs) tpStream(r[0], r[1], r[2], dt);
    g_reqs.clear();
    for (auto& [k, t] : g_tiles) if (std::hypot(k.first * 200.f + 100.f - m.x, k.second * 200.f + 100.f - m.y) > 900.f) { t.loaded = false; t.loadedFor = 0; }
    if (g_wasFrozen && !m.frozen && g_flakyNext) { g_flakyNext = false; g_flakyUntil = g_simTime + 0.5; }
    g_wasFrozen = m.frozen;
    if (m.frozen) return;
    const float lift = 1.0f;  // a ped's root, a car's origin, above the surface
    const float T = tpT(m.x, m.y);
    float w;
    if (tpWaterAt(m.x, m.y, &w) && m.z <= w + 0.6f && m.z > T) { m.z = w + 0.5f; return; }  // floats / swims
    const bool solid = tpLoaded(m.x, m.y) && g_simTime >= g_flakyUntil;
    if (solid && m.z >= T - 0.3f) m.z = std::max(T + lift, m.z - 0.4f);  // falls onto the ground, stands on it
    else if (m.z > -400.f) m.z -= 0.4f;                                    // no ground under it (or it's under the ground): falls
}
static bool tpNative(const std::string& n, const std::vector<uint64_t>& c, uint64_t* ret) {
    auto F = [&](size_t i, int hi) { float f; uint32_t u = uint32_t(c.size() > i ? (hi ? c[i] >> 32 : c[i]) : 0); memcpy(&f, &u, 4); return f; };
    auto put = [](uint64_t ptr, float v) { memcpy((void*)ptr, &v, 4); };
    if (n == "GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD") {
        const float x = F(0, 0), y = F(0, 1);
        if (tpLoaded(x, y)) { put(c[2], tpT(x, y)); ret[0] = 1; }
        return true;
    }
    if (n == "GET_WATER_HEIGHT_NO_WAVES" || n == "GET_WATER_HEIGHT") {
        float h; if (tpWaterAt(F(0, 0), F(0, 1), &h)) { put(c[2], h); ret[0] = 1; }
        return true;
    }
    if (n == "REQUEST_COLLISION_AT_COORD") { g_reqs.push_back({F(0, 0), F(0, 1), F(1, 0)}); return true; }
    if (n == "HAS_COLLISION_LOADED_AROUND_ENTITY") {
        auto it = W.find(c[0]); if (it == W.end()) return true;
        const Ent& e = (c[0] == PLAYER && alive(g_playerVeh)) ? W[g_playerVeh] : it->second;
        ret[0] = g_collReports && tpLoaded(e.x, e.y);
        return true;
    }
    return false;
}

// logs
struct Call { std::string name; std::vector<uint64_t> cells; double t; };
static std::vector<Call> g_calls;
static std::map<std::string, std::pair<int, int>> g_argMismatch;  // name -> (pushed, expected)
static std::map<uint64_t, const NDB*> g_ndb;
static std::vector<std::string> g_notes, g_logs;
static uint32_t g_simHeld = 0, g_simHeldOnSpawn = 0;  // the outfit the game holds for Jason (_GET/_SET_PERSCHAR_OUTFIT); set again on each respawn
static int g_camsMade = 0;                     // script cameras made (the view held during a rebuild, 0.11.0)
static bool g_simRebuild = false;              // the way back (0.11.0): Jason's despawn and spawn build him afresh
static std::function<void()> g_simOnRespawn;   // what the fresh build wears (simLook)
namespace metaped { bool bodyPart(uint32_t category); }
static float g_timeScale = 1.f; static int g_timeScaleCalls = 0;
// Weather (0.9.2): the game's previous / next weather and its freeze flag, as SET_WEATHER_TYPE's handler sets them.
static uint32_t g_wPrev = 0x12345678, g_wNext = 0x12345678; static bool g_wFrozen = false; static float g_wRain = -0.01f;
static uint32_t g_tcMod = 0; static int g_tcIdx = -1;  // the script timecycle modifier

static int countCalls(const std::string& n, double since = 0) { int c = 0; for (auto& k : g_calls) if (k.name == n && k.t >= since) ++c; return c; }
static const Call* lastCall(const std::string& n) { for (auto it = g_calls.rbegin(); it != g_calls.rend(); ++it) if (it->name == n) return &*it; return nullptr; }

// ------------------------------------------------------------------ fibers
struct Script { void (*main)(); ucontext_t ctx; std::vector<char> stack; double wakeAt = 0; bool started = false, done = false; };
static std::vector<Script*> g_scripts; static ucontext_t g_mainCtx; static Script* g_cur = nullptr;
static void trampoline() { g_cur->main(); g_cur->done = true; }  // a script that returns ends (as in ViceHook)
static std::vector<KeyboardHandler> g_handlers;

// ------------------------------------------------------------------ draw recording
static FILE* g_drawOut = nullptr; static int g_drawCount = 0; static std::vector<std::string> g_texPaths;

extern "C" {
void scriptRegister(HMODULE, void (*main)()) { auto* s = new Script; s->main = main; s->stack.resize(1 << 20); g_scripts.push_back(s); }
void scriptUnregister(HMODULE) {}
void scriptWait(DWORD ms) { Script* s = g_cur; s->wakeAt = g_simTime + ms / 1000.0; swapcontext(&s->ctx, &g_mainCtx); }
static uint64_t g_nid; static std::vector<uint64_t> g_cells; static uint64_t g_ret[16];
// Health and the six vitals, kept per ped only in the health test (KEROSENE_SIM_HEALTH): the other runs see 200 / 0 as before.
static bool g_healthModel = false;
// Aim Assist (KEROSENE_SIM_AIM, 0.12.1): a real projection from the gameplay camera (a 50-degree view), the line-of-sight
// probe answered (a ped in g_simBehindWall is hidden from the camera), IS_ENTITY_DEAD from the health model, and bullets
// that hurt the ped they cross when g_simBulletsHit.
static bool g_simAim = false, g_simBulletsHit = false;
static std::set<uint64_t> g_simBehindWall;
static float g_simProbe[6];
static int g_simInventory = -1;
static bool g_simProfileArmour = false;  // the health test: the armour profile native gives vital 1 a max  // the health test: an inventory id for the player (a story character), -1 as before
static std::map<uint64_t, int> g_hp;
static std::map<std::pair<uint64_t, int>, float> g_vital, g_vitalMax;
// Character attributes (Training Levels, 0.12.0): a lead's id from its character hash, then base ranks per id, and the
// player ped's own ranks once something sets one (unset ped ranks read 0, as before).
static std::map<std::pair<uint32_t, int>, int> g_charAttr;
static std::map<std::pair<uint64_t, int>, int> g_pedAttr;
static int charAttrDefault(int which) { return which == 30 || which == 31 ? 100 : which == 29 || which == 14 ? 40 : 0; }
int simCharAttr(uint32_t id, int which) { auto f = g_charAttr.find({id, which}); return f != g_charAttr.end() ? f->second : charAttrDefault(which); }
void simSetCharAttr(uint32_t id, int which, int v) { g_charAttr[{id, which}] = v; }
int simPedAttr(int which);
void nativeInit(uint64_t id) { g_nid = id; g_cells.clear(); }
void nativePush64(uint64_t c) { g_cells.push_back(c); }
BOOL nativeExists(uint64_t id) { return g_ndb.count(id) ? TRUE : FALSE; }
void keyboardHandlerRegister(KeyboardHandler h) { g_handlers.push_back(h); }
void keyboardHandlerUnregister(KeyboardHandler) {}
static uint32_t g_block = 0;
void blockGameInput(uint32_t w) { g_block |= w; }
static int g_lingerPx = 0;  // wine.cpp: the alpha-1 pixel drawn under Gamescope (0.12.1)
static int g_aimRingPx = 0;  // aimassist.cpp: the FOV circle's dots (either colour, 0.12.1)
void drawRect(float x, float y, float w, float h, uint32_t c) { ++g_drawCount; if (c == 0x00000001u) ++g_lingerPx; if (c == 0xE1E8EF68u || c == 0x91DDC695u) ++g_aimRingPx; if (g_drawOut) fprintf(g_drawOut, "R %f %f %f %f %08x\n", x, y, w, h, c); }
void drawText(const char* s, float x, float y, float sz, uint32_t c, int a) { ++g_drawCount; if (g_drawOut) fprintf(g_drawOut, "T %f %f %f %08x %d %s\n", x, y, sz, c, a, s); }
int createTexture(const char* p) { std::string s(p); for (char& ch : s) if (ch == 0x5C) ch = 0x2F; FILE* f = fopen(s.c_str(), "rb"); if (!f) return -1; fclose(f); g_texPaths.push_back(s); return int(g_texPaths.size() - 1); }
void drawImage(int t, float x, float y, float w, float h, float o) { ++g_drawCount; if (g_drawOut) fprintf(g_drawOut, "I %s %f %f %f %f %f\n", g_texPaths[size_t(t)].c_str(), x, y, w, h, o); }
static std::vector<double> g_noteT, g_logT;
void showNotification(const char* s) { g_notes.push_back(s); g_noteT.push_back(g_simTime); printf("    [notify] %s\n", s); }
BOOL spawnObject(uint64_t key, Vector3 p, Object* out) {
    scriptWait(0);
    if (!g_objKeys.count(key)) return FALSE;
    out->a = newEnt(2, key, p.x, p.y, p.z, 0.f); out->b = 0xBEEF;
    g_calls.push_back({"<spawnObject>", {key}, g_simTime});
    return TRUE;
}
static bool g_sinkNext = false;  // the next vehicle falls through the ground (a test of the spawner's check)
BOOL spawnVehicle(uint64_t key, Vector3 p, float h, Vehicle* out) {
    scriptWait(0); scriptWait(0);
    if (!g_vehKeys.count(key)) return FALSE;
    out->a = newEnt(1, key, p.x, p.y, g_sinkNext ? -50.f : p.z, h); out->b = 0xBEEF;
    g_sinkNext = false;
    if (key == mkey("emerus") || key == mkey("banshee") || key == mkey("cavalcade3")) g_tracker[out->a] = kIntegratedTracker;
    g_calls.push_back({"<spawnVehicle>", {key}, g_simTime});
    return TRUE;
}
BOOL spawnPed(uint64_t key, Vector3 p, float h, Ped* out) {
    scriptWait(0);
    if (!g_pedOk.count(key) && !(g_lazyPeds.count(key) && g_requested.count(key))) return FALSE;  // a lazy ped once requested, as IS_MODEL_A_PED
    out->a = newEnt(0, key, p.x, p.y, p.z, h); out->b = 0xBEEF;
    if (key == g_copModel) { g_rel[out->a] = joaat("COP"); g_relHome[out->a] = joaat("COP"); }  // a police model comes from COP
    g_calls.push_back({"<spawnPed>", {key}, g_simTime});
    return TRUE;
}
uint32_t getGameVersion() { return 1794606036u; }
uint32_t getHookVersion() { return 0x000300; }
void logLine(const char* s) { g_logs.push_back(s); g_logT.push_back(g_simTime); if (getenv("KEROSENE_SIM_LOG") && strstr(s, getenv("KEROSENE_SIM_LOG"))) printf("    [log] %s\n", s); }
void* getGameBase() { return nullptr; }

// ------------------------------------------------------------------ native dispatcher
static float fcell(uint64_t c, int hi = 0) { float f; uint32_t u = uint32_t(hi ? c >> 32 : c); memcpy(&f, &u, 4); return f; }
static uint64_t pack2(float a, float b) { uint32_t ua, ub; memcpy(&ua, &a, 4); memcpy(&ub, &b, 4); return uint64_t(ua) | (uint64_t(ub) << 32); }
static void retVec(float x, float y, float z) { g_ret[0] = pack2(x, y); g_ret[1] = pack2(z, 0); }
static void retEnt(uint64_t a) { g_ret[0] = a; g_ret[1] = a ? 0xBEEF : 0; }
static void writeFloat(uint64_t ptr, float v) { memcpy((void*)ptr, &v, 4); }

static bool g_simInAir = false;  // IS_ENTITY_IN_AIR for the player (No Ragdoll checks)
static bool g_simJumping = false;  // IS_PED_JUMPING for the player (Super Jump)
// Auto Drive (KEROSENE_SIM_DRIVE): the player in the driver's seat of g_playerVeh, the car's speed, the waypoint.
static bool g_simSeat = false, g_simWaypoint = true;
static bool g_simOnBike = false;   // IS_PED_ON_ANY_BIKE for the player (No Vehicle Ejection, 0.12.1)
static int g_simRiderSeat = -1;    // the seat the player is in (-1 the driver's)
static float g_simCarSpeed = 0.f, g_simWpX = 500.f, g_simWpY = 600.f;
static BYTE g_simPadRT = 0, g_simPadLT = 0;
// Mod Shop, Saved Vehicles, Brake Power (KEROSENE_SIM_SHOP, 0.11.1): each car's part in each slot, the game's slot of each
// part, the car's ground speed, its health.
static bool g_simShop = false, g_simCarMove = false;
static std::map<uint64_t, std::map<uint32_t, uint32_t>> g_simFitted;
static std::map<uint32_t, uint32_t> g_simItemSlot;
static float g_simCarVx = 0.f, g_simCarVy = 0.f, g_simCarHealth = 1000.f;
// Grip (KEROSENE_SIM_GRIP): the car's own state, and a game timer that stands while paused.
static bool g_simCarAir = false, g_simCarWater = false, g_simPaused = false;
static float g_simUpright = 1.f;
static double g_simStep = 1.0 / 60.0, g_simGameMs = 500000.0;
// Vehicle Jump (KEROSENE_SIM_VJUMP): the car's height and vertical speed; an upward kick lands in the next frame, and the
// game takes only part of it (g_simKickTake; #71/#72 read 2.0 m/s from a kick of 3 on a standing Gauntlet).
static bool g_simCarPhys = false;
static float g_simCarVz = 0.f, g_simCarPend = 0.f, g_simKickTake = 0.67f, g_simCarGround = 30.f;
// Run Speed: a small model of on-foot movement. On the ground the animation sets the velocity every frame (gait speed
// along g_simDir) and a type-1 push adds g_simPerUnit m/s per unit for that frame only; in the air nothing resets it,
// so pushes add up. g_simPhysAir is the physics; g_simInAir is what the game reports (it can lag a frame).
static int g_simGait = 0;                  // 0 still, 1 walk, 2 run, 3 sprint
static float g_simGaitSpeed = 0.f;         // what the animation gives (m/s); a wall: less than the gait's normal speed
static float g_simDirX = 0.f, g_simDirY = 1.f;  // world direction the animation moves the player
static float g_simPerUnit = 0.8f;
static bool g_simPhysAir = false;
static bool g_simWall = false;             // running into a wall: you move at the gait speed, a push does nothing
static float g_simVx = 0, g_simVy = 0, g_simVz = 0, g_simPushX = 0, g_simPushY = 0;
static bool g_simCarry = false;  // the animals: the player's ped moves with its velocity (in the air: a pounce)
static double g_simLandAt = 0;   // and a leap (3 m/s up or more) keeps it in the air until it lands
static void simMove() {
    if (!g_simPhysAir) { g_simVx = g_simDirX * g_simGaitSpeed; g_simVy = g_simDirY * g_simGaitSpeed; }
    if (!g_simWall) { g_simVx += g_simPushX * g_simPerUnit; g_simVy += g_simPushY * g_simPerUnit; }
    g_simPushX = g_simPushY = 0;
}

// The wanted level (0.12.1, Clear Wanted Level, #85), only when a test turns it on (g_simWanted): a chase keeps the crime
// (g_wCrime), so a level cleared comes back while the cap is above 0, as in game mid-chase (research/wanted/NOTES.md);
// the police drop it once the cap has been 0 for half a second (Never Wanted on and off got to 0), unless g_wStubborn.
static bool g_simWanted = false, g_wDisabled = false, g_wStubborn = false;
static int g_wLevel = 0, g_wCrime = 0, g_wMax = 5;
static double g_wZeroSince = -1;
static bool simWantedNative(const std::string& n, const std::vector<uint64_t>& c) {
    auto E = [&](size_t i) { return c.size() > i ? c[i] : 0; };
    if (n == "GET_PLAYER_WANTED_LEVEL") {
        if (g_wLevel == 0 && g_wCrime > 0 && g_wMax > 0 && !g_wDisabled) g_wLevel = std::min(g_wCrime, g_wMax);  // the police come back
        g_ret[0] = uint64_t(g_wLevel);
    } else if (n == "GET_MAX_WANTED_LEVEL") g_ret[0] = uint64_t(g_wMax);
    else if (n == "SET_MAX_WANTED_LEVEL") {
        g_wMax = int(E(0));
        g_wZeroSince = g_wMax == 0 ? (g_wZeroSince < 0 ? g_simTime : g_wZeroSince) : -1;
        g_wLevel = std::min(g_wLevel, g_wMax);
    } else if (n == "CLEAR_PLAYER_WANTED_LEVEL") {
        g_wLevel = 0;
        if (g_wMax == 0 && g_wZeroSince >= 0 && g_simTime - g_wZeroSince >= 0.5 && !g_wStubborn) g_wCrime = 0;
    } else if (n == "_SET_DISABLE_PLAYER_WANTED_LEVEL") g_wDisabled = E(2) != 0;  // a ped is two cells
    else if (n == "VI_RAISE_PLAYER_WANTED_LEVEL") g_wLevel = std::max(g_wLevel, std::min(int(E(2)), g_wMax));
    else return false;
    return true;
}

uint64_t* nativeCall() {
    memset(g_ret, 0, sizeof(g_ret));
    auto it = g_ndb.find(g_nid);
    std::string n = it == g_ndb.end() ? "<unknown>" : it->second->name;
    // Natives Kerosene sends on purpose with the player's index as well as the entity the NativeDB lists (0.12.1, #207:
    // GTA V's PLAYER natives take the index): one cell less is expected for these.
    static const std::set<std::string> kBothForms = {"SET_EVERYONE_IGNORE_PLAYER", "SET_POLICE_IGNORE_PLAYER"};
    const bool bothForms = it != g_ndb.end() && kBothForms.count(n) && int(g_cells.size()) == it->second->args - 1;
    if (it != g_ndb.end() && int(g_cells.size()) != it->second->args && !bothForms && !g_argMismatch.count(n)) g_argMismatch[n] = {int(g_cells.size()), it->second->args};
    g_calls.push_back({n, g_cells, g_simTime});
    auto& c = g_cells;
    auto E = [&](size_t i) { return c.size() > i ? c[i] : 0; };
    auto ent = [&](size_t i) -> Ent* { auto f = W.find(E(i)); return f == W.end() ? nullptr : &f->second; };
    if (g_tpWorld && tpNative(n, c, g_ret)) return g_ret;
    if (g_simWanted && simWantedNative(n, c)) return g_ret;
    if (n == "PLAYER_PED_ID") retEnt(g_playerPed);
    else if (n == "_GET_PERSCHAR_OUTFIT") g_ret[0] = E(0) == joaat("player_jason") ? g_simHeld : 0;
    else if (n == "_SET_PERSCHAR_OUTFIT") { if (E(0) == joaat("player_jason")) g_simHeld = uint32_t(E(1)); }
    else if (n == "_0x0AB768C90340657C") { if (!g_simRefuseSwitch && alive(E(1)) && W[E(1)].kind == 0) { g_playerPed = E(1); g_ret[0] = 1; } }
    else if (n == "IS_PED_RUNNING_MOBILE_PHONE_TASK") g_ret[0] = g_simPhone && E(0) == g_playerPed;
    else if (n == "GET_PLAYER_INDEX") g_ret[0] = 0;
    else if (n == "GET_VEHICLE_PED_IS_USING") retEnt(E(0) == PLAYER && alive(g_playerVeh) ? g_playerVeh : 0);
    else if (n == "DOES_ENTITY_EXIST") g_ret[0] = alive(E(0));
    else if (n == "IS_ENTITY_A_PED") g_ret[0] = alive(E(0)) && W[E(0)].kind == 0;
    else if (n == "IS_ENTITY_A_VEHICLE") g_ret[0] = alive(E(0)) && W[E(0)].kind == 1;
    else if (n == "IS_PED_A_PLAYER") g_ret[0] = E(0) == PLAYER;
    else if (n == "IS_PED_HUMAN") g_ret[0] = g_simHuman.count(E(0));
    // fighting as another ped (0.11.0): your story character's brawling style, an ambient model's bs_ai, and a ped the
    // game made with DisableMelee (25) set
    else if (n == "_GET_PED_BRAWLING_STYLE") g_ret[0] = g_brawl.count(E(0)) ? g_brawl[E(0)] : E(0) == PLAYER ? 0x5EEDB0B0u : 0x802C604Du;
    else if (n == "_SET_PED_BRAWLING_STYLE") g_brawl[E(0)] = uint32_t(E(2));
    else if (n == "GET_PED_CONFIG_FLAG") g_ret[0] = g_pflags.count({E(0), int(E(2))}) ? g_pflags[{E(0), int(E(2))}] : (E(2) == 25 && E(0) != PLAYER);
    else if (n == "SET_PED_CONFIG_FLAG") g_pflags[{E(0), int(E(2))}] = E(3) != 0;
    else if (n == "GET_ENTITY_COORDS") { Ent* e = ent(0); if (E(0) == PLAYER && alive(g_playerVeh)) e = &W[g_playerVeh]; if (e) retVec(e->x, e->y, e->z); }
    else if (n == "GET_ENTITY_HEADING") { Ent* e = ent(0); if (e) { float h = e->h; memcpy(&g_ret[0], &h, 4); } }
    else if (n == "GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS") { Ent* e = ent(0); if (e) { float ox = fcell(c[2]), oy = fcell(c[2], 1), oz = fcell(c[3]);
        float s = std::sin(e->h), co = std::cos(e->h); retVec(e->x + ox * co - oy * s, e->y + ox * s + oy * co, e->z + oz); } }
    else if (n == "SET_ENTITY_COORDS") { Ent* e = ent(0); if (e) { e->x = fcell(c[2]); e->y = fcell(c[2], 1); e->z = fcell(c[3]); } }
    else if (n == "SET_ENTITY_HEADING") { Ent* e = ent(0); if (e) e->h = fcell(c[2]); }
    else if (n == "SET_ENTITY_ROTATION") { Ent* e = ent(0); if (e) { e->rx = fcell(c[2]); e->ry = fcell(c[2], 1); e->h = fcell(c[3]); } }  // 0.12.0
    else if (n == "GET_ENTITY_ROTATION") { Ent* e = ent(0); if (e) retVec(e->rx, e->ry, e->h); else retVec(0, 0, 0); }
    else if (n == "GET_ENTITY_MODEL") { Ent* e = ent(0); g_ret[0] = e ? e->model : 0; }
    else if (n == "IS_MODEL_A_VEHICLE") g_ret[0] = g_vehKeys.count(E(0));
    else if (n == "IS_MODEL_A_PED") g_ret[0] = g_pedOk.count(E(0)) || (g_lazyPeds.count(E(0)) && g_requested.count(E(0)));
    else if (n == "IS_THIS_MODEL_A_BOAT") g_ret[0] = g_boats.count(E(0));
    else if (n == "IS_MODEL_VALID") g_ret[0] = g_vehKeys.count(E(0)) || g_pedOk.count(E(0)) || g_objKeys.count(E(0)) ||
                                              (g_lazyPeds.count(E(0)) && g_requested.count(E(0)));
    else if (n == "REQUEST_MODEL") g_requested.insert(E(0));
    else if (n == "IS_WEAPON_VALID" && !g_weaponOk.empty()) g_ret[0] = g_weaponOk.count(uint32_t(E(0)));
    else if (n == "GET_WEAPONTYPE_GROUP" && g_simWeaponGroup.count(uint32_t(E(0)))) g_ret[0] = g_simWeaponGroup[uint32_t(E(0))];
    else if (n == "GET_MAX_AMMO" && g_simMaxAmmo.count(uint32_t(E(3)))) { int v = g_simMaxAmmo[uint32_t(E(3))]; memcpy((void*)E(2), &v, 4); g_ret[0] = 1; }
    else if (n == "GET_CURRENT_PED_WEAPON" && g_simCurrentWeapon) { uint32_t v = g_simCurrentWeapon; memcpy((void*)E(2), &v, 4); g_ret[0] = 1; }
    else if (n == "HAS_MODEL_LOADED") g_ret[0] = countCalls("REQUEST_MODEL") > 0;
    else if (n == "SET_PLAYER_MODEL") { if (g_pedOk.count(E(1))) W[PLAYER].model = E(1); }
    else if (n == "SET_PED_INTO_VEHICLE") { if (E(0) == PLAYER) g_playerVeh = E(2); }
    else if (n == "IS_PED_IN_COMBAT") g_ret[0] = g_combat.count({E(0), E(2)});
    else if (n == "TASK_COMBAT_PED") { dropCombat(E(0)); g_combat.insert({E(0), E(2)}); g_target[E(0)] = E(2); }
    else if (n == "TASK_FOLLOW_TO_OFFSET_OF_ENTITY" || n == "CLEAR_PED_TASKS" || n == "TASK_STAND_STILL") dropCombat(E(0));
    else if (n == "HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED") g_ret[0] = g_hurtBy.count(E(0)) && !g_hurtBy[E(0)].empty();
    else if (n == "HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY") g_ret[0] = g_hurtBy.count(E(0)) && g_hurtBy[E(0)].count(E(2));
    else if (n == "CLEAR_ENTITY_LAST_DAMAGE_ENTITY") g_hurtBy.erase(E(0));
    else if (n == "IS_PED_SHOOTING") g_ret[0] = g_shooting.count(E(0));
    else if (n == "GET_PED_RELATIONSHIP_GROUP_HASH") g_ret[0] = g_rel.count(E(0)) ? g_rel[E(0)] : joaat(E(0) == g_playerPed ? "PLAYER" : "CIVMALE");
    else if (n == "SET_PED_RELATIONSHIP_GROUP_HASH") g_rel[E(0)] = uint32_t(E(2));
    else if (n == "SET_PED_RELATIONSHIP_GROUP_DEFAULT_HASH") g_relHome[E(0)] = uint32_t(E(2));
    else if (n == "GET_PED_RELATIONSHIP_GROUP_DEFAULT_HASH") g_ret[0] = g_relHome.count(E(0)) ? g_relHome[E(0)] : 0;
    else if (n == "SET_ENTITY_CAN_BE_DAMAGED_BY_RELATIONSHIP_GROUP") { if (!E(2)) g_shield[E(0)] = uint32_t(E(3)); else g_shield.erase(E(0)); }
    else if (n == "_SET_PED_LAW_BEHAVIOUR") g_law[E(0)] = int(E(2));
    else if (n == "GET_CURRENT_TARGET_FOR_PED") retEnt(g_lawTarget.count(E(0)) ? g_lawTarget[E(0)] : g_target.count(E(0)) ? g_target[E(0)] : 0);
    else if (n == "_REMOVE_TARGET") { if (g_lawTarget.count(E(0)) && g_lawTarget[E(0)] == E(2)) g_lawTarget.erase(E(0)); }
    else if (n == "IS_PED_FACING_PED") g_ret[0] = g_facing.count({E(0), E(2)});
    else if (n == "IS_ENTITY_IN_AIR") g_ret[0] = (E(0) == g_playerPed && g_simInAir) || (E(0) == g_playerVeh && g_simCarAir);
    else if (n == "IS_ENTITY_IN_WATER") g_ret[0] = E(0) == g_playerVeh && g_simCarWater;
    else if (n == "GET_ENTITY_UPRIGHT_VALUE") { float u = E(0) == g_playerVeh ? g_simUpright : 1.f; memcpy(&g_ret[0], &u, 4); }
    else if (n == "GET_GAME_TIMER") g_ret[0] = uint64_t(uint32_t(int(g_simGameMs)));
    else if (n == "IS_PED_JUMPING") g_ret[0] = E(0) == g_playerPed && g_simJumping;
    else if (n == "_0x33E80177B03DA5B6") {  // put a loaded piece on: ped (2 cells), key bytes 0-7, key bytes 8-11, flag
        const uint32_t item = uint32_t(E(2));
        const bool ok = alive(E(0)) && metaped::simOn && W[E(0)].kind == 0;
        if (ok && g_pieceCat.count(item)) { metaped::simLook.push_back(g_pieceCat[item]); metaped::simDefs.resize(metaped::simLook.size() - 1); metaped::simDefs.push_back(item); }
        g_ret[0] = ok; }
    else if (n == "_0xD91AA37E72B91618") {  // take an item off: ped (2 cells), item
        const uint32_t item = uint32_t(E(2));
        for (size_t i = metaped::simDefs.size(); i-- > 0;)
            if (metaped::simDefs[i] == item) { metaped::simDefs.erase(metaped::simDefs.begin() + i); if (i < metaped::simLook.size()) metaped::simLook.erase(metaped::simLook.begin() + i); } }
    else if (n == "IS_PED_SPRINTING") g_ret[0] = E(0) == g_playerPed && g_simGait == 3;
    else if (n == "IS_PED_RUNNING") g_ret[0] = E(0) == g_playerPed && g_simGait == 2;
    else if (n == "IS_PED_WALKING") g_ret[0] = E(0) == g_playerPed && g_simGait == 1;
    else if (n == "GET_ENTITY_SPEED_VECTOR") { if (E(0) == g_playerPed) retVec(g_simVx, g_simVy, g_simVz); else if (g_simCarPhys && E(0) == g_playerVeh) retVec(0, 0, g_simCarVz);
        else if (g_simCarMove && E(0) == g_playerVeh) retVec(g_simCarVx, g_simCarVy, 0.f); }
    else if (n == "SET_ENTITY_VELOCITY" && g_simCarMove && E(0) == g_playerVeh) { g_simCarVx = fcell(c[2]); g_simCarVy = fcell(c[2], 1); }
    else if (g_simShop && (n == "GET_VEHICLE_ENGINE_HEALTH" || n == "GET_VEHICLE_BODY_HEALTH" || n == "GET_VEHICLE_PETROL_TANK_HEALTH")) memcpy(&g_ret[0], &g_simCarHealth, 4);
    else if (g_simShop && n == "_0x5F92584040AFFA8B") { auto& f = g_simFitted[E(0)]; const uint32_t s = uint32_t(E(2));
        g_ret[0] = f.count(s) ? f[s] : 0; }
    else if (g_simShop && n == "_0xF8D9720AB9633C40") { const uint32_t it = uint32_t(E(2));  // the fit: only a part the car's kit lists
        if (vmods::simListed(it) && g_simItemSlot.count(it)) g_simFitted[E(0)][g_simItemSlot[it]] = it; }
    else if (g_simShop && n == "_0xBAF45734DD937C4E") { for (auto& [s, it] : g_simFitted[E(0)]) if (it == uint32_t(E(2))) it = 0; }
    else if ((g_simShop || !g_simItemSlot.empty()) && n == "_0xAC7E989CA0303B7A") g_ret[0] = g_simItemSlot.count(uint32_t(E(0))) ? g_simItemSlot[uint32_t(E(0))] : 0;
    else if (n == "APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS" && g_simCarPhys && E(0) == g_playerVeh && c.size() >= 9 && c[2] == 1 && c[6] == 0 && c[7] != 0)
        g_simCarPend += fcell(c[4]) * g_simKickTake;  // world directions, relative to the mass
    else if (n == "GET_ENTITY_FORWARD_VECTOR") { Ent* e = ent(0); if (e) retVec(-std::sin(e->h), std::cos(e->h), 0.f); }
    else if (n == "SET_ENTITY_VELOCITY" && E(0) == g_playerPed) { g_simVx = fcell(c[2]); g_simVy = fcell(c[2], 1); g_simVz = fcell(c[3]);
        if (g_simCarry && g_simVz > 2.f && !g_simPhysAir) { g_simPhysAir = g_simInAir = true; g_simLandAt = g_simTime + 2.0 * g_simVz / 9.8; } }
    else if (n == "APPLY_FORCE_TO_ENTITY" && E(0) == g_playerPed && c.size() > 4 && c[2] == 1) {  // cells: ped (2), type, force xy, z, ...
        Ent* e = ent(0); const float lx = fcell(c[3]), ly = fcell(c[3], 1), h = e ? e->h : 0.f;
        g_simPushX += lx * std::cos(h) - ly * std::sin(h); g_simPushY += lx * std::sin(h) + ly * std::cos(h); }
    else if (n == "IS_PED_ON_FOOT") g_ret[0] = E(0) == g_playerPed && !alive(g_playerVeh);
    else if (n == "IS_PED_ON_ANY_BIKE") g_ret[0] = E(0) == g_playerPed && g_simOnBike;
    else if (n == "CLEAR_PED_TASKS_IMMEDIATELY") { dropCombat(E(0)); if (E(0) == PLAYER && alive(g_playerVeh)) {
        if (g_simLateExit > 0) { if (!g_simExitIn) g_simExitIn = g_simLateExit; }
        else { Ent& v = W[g_playerVeh]; W[PLAYER].x = v.x + 2.f; W[PLAYER].y = v.y; W[PLAYER].z = v.z; g_playerVeh = 0; } } }
    else if (n == "GET_ENTITY_SPEED") { float sp = g_simSeat && E(0) == g_playerVeh ? g_simCarSpeed : 0.f; memcpy(&g_ret[0], &sp, 4); }
    else if (n == "SET_ENTITY_AS_MISSION_ENTITY") { Ent* e = ent(0); if (e) e->mission = true; }
    else if (n == "IS_ENTITY_A_MISSION_ENTITY") g_ret[0] = 1;  // as in game: GTA VI says yes for ambient peds too
    else if (n == "GET_ENTITY_POPULATION_TYPE") { Ent* e = ent(0); g_ret[0] = e && e->pop ? e->pop : 5; }  // 5: random ambient
    else if (n == "DELETE_PED" || n == "DELETE_VEHICLE" || n == "DELETE_ENTITY") {
        uint64_t* ref = (uint64_t*)E(0); if (ref && alive(ref[0]) && ref[0] != PLAYER && !(g_simRefuseOccupied && ref[0] == g_playerVeh)) { W[ref[0]].deleted = true; ref[0] = ref[1] = 0; } }
    else if (n == "FREEZE_ENTITY_POSITION") { Ent* e = ent(0); if (e) e->frozen = E(2) != 0; }
    else if (n == "SET_ENTITY_VISIBLE") { Ent* e = ent(0); if (e) e->visible = E(2) != 0; }
    else if (n == "SET_ENTITY_COLLISION") { Ent* e = ent(0); if (e) e->collision = E(2) != 0; }
    else if (n == "GET_PED_NEARBY_PEDS" || n == "GET_PED_NEARBY_VEHICLES") {
        // As in game: a pointer to the game's managed array goes into the first cell; references from qword 5.
        static uint64_t arr[2][5 + 2 * 64];
        int kind = n == "GET_PED_NEARBY_PEDS" ? 0 : 1;
        uint64_t* a = arr[kind]; memset(a, 0, sizeof(arr[kind])); int k = 0;
        for (auto& [id, e] : W) if (e.kind == kind && id != g_playerPed && id != g_playerVeh && !e.deleted && k < 64) { a[5 + k * 2] = id; a[6 + k * 2] = 0xBEEF; ++k; }
        a[0] = 0x7FFB10294750ull; a[2] = uint64_t(k);
        ((uint64_t*)E(n == "GET_PED_NEARBY_PEDS" ? 2 : 2))[0] = (uint64_t)a; }
    else if (n == "GET_SCREEN_COORD_FROM_WORLD_COORD" && g_simAim) {
        const float k = 0.0174533f, wx = fcell(c[0]), wy = fcell(c[0], 1), wz = fcell(c[1]);
        const float fx = -std::sin(g_camYaw * k) * std::cos(g_camPitch * k), fy = std::cos(g_camYaw * k) * std::cos(g_camPitch * k), fz = std::sin(g_camPitch * k);
        const Ent& p = W[PLAYER];
        const float cx = p.x - fx * 4.f, cy = p.y - fy * 4.f, cz = p.z + 0.4f - fz * 4.f;  // as GET_GAMEPLAY_CAM_COORD
        const float dx = wx - cx, dy = wy - cy, dz = wz - cz;
        const float rx = std::cos(g_camYaw * k), ry = std::sin(g_camYaw * k);  // right; up = right x forward
        const float ux = ry * fz, uy = -rx * fz, uz = rx * fy - ry * fx;
        const float depth = dx * fx + dy * fy + dz * fz, tanHalf = 0.4663f, aspect = 16.f / 9.f;
        const float sx = depth > 0.1f ? 0.5f + (dx * rx + dy * ry) / depth / (2.f * tanHalf * aspect) : -1.f;
        const float sy = depth > 0.1f ? 0.5f - (dx * ux + dy * uy + dz * uz) / depth / (2.f * tanHalf) : -1.f;
        writeFloat(E(2), sx); writeFloat(E(3), sy);
        g_ret[0] = sx >= 0.f && sx <= 1.f && sy >= 0.f && sy <= 1.f; }
    else if (n == "GET_SCREEN_COORD_FROM_WORLD_COORD") { writeFloat(E(2), 0.52f); writeFloat(E(3), 0.41f); g_ret[0] = 1; }
    else if (n == "START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE" && g_simAim) {
        g_simProbe[0] = fcell(c[0]); g_simProbe[1] = fcell(c[0], 1); g_simProbe[2] = fcell(c[1]);
        g_simProbe[3] = fcell(c[2]); g_simProbe[4] = fcell(c[2], 1); g_simProbe[5] = fcell(c[3]); g_ret[0] = 7; }
    else if (n == "GET_SHAPE_TEST_RESULT" && g_simAim) {
        uint64_t wall = 0;  // a ped behind a wall whose aim point is where the line ends
        for (uint64_t id : g_simBehindWall) if (alive(id) && std::hypot(W[id].x - g_simProbe[3], W[id].y - g_simProbe[4]) < 0.5f) wall = id;
        if (wall) {  // the wall: two metres before the end
            const float lx = g_simProbe[3] - g_simProbe[0], ly = g_simProbe[4] - g_simProbe[1], lz = g_simProbe[5] - g_simProbe[2];
            const float l = std::max(0.01f, std::sqrt(lx * lx + ly * ly + lz * lz)), s = (l - 2.f) / l;
            ((uint64_t*)E(1))[0] = 1;
            writeFloat(E(2), g_simProbe[0] + lx * s); writeFloat(E(2) + 4, g_simProbe[1] + ly * s); writeFloat(E(2) + 8, g_simProbe[2] + lz * s);
        }
        g_ret[0] = 2; }
    else if (n == "IS_ENTITY_DEAD" && g_simAim) g_ret[0] = g_hp.count(E(0)) && g_hp[E(0)] <= 0;
    else if (n == "SHOOT_SINGLE_BULLET_BETWEEN_COORDS" && g_simAim && g_simBulletsHit) {
        const float tx = fcell(c[2]), ty = fcell(c[2], 1);
        for (auto& [id, e] : W) if (e.kind == 0 && id != PLAYER && !e.deleted && std::hypot(e.x - tx, e.y - ty) < 2.f) {
            const int hp = g_hp.count(id) ? g_hp[id] : 200; g_hp[id] = std::max(0, hp - int(c[4])); break; } }
    else if (n == "GET_ENTITY_PLAYER_IS_FREE_AIMING_AT") { uint64_t* o = (uint64_t*)E(1); for (auto& [id, e] : W) if (e.kind == 0 && id != PLAYER && !e.deleted) { o[0] = id; o[1] = 0xBEEF; g_ret[0] = 1; break; } }
    else if (n == "GET_GAMEPLAY_CAM_ROT") retVec(g_camPitch, 0, g_camYaw);
    else if (n == "GET_GAMEPLAY_CAM_COORD") { Ent& p = W[PLAYER]; float k = 0.0174533f; float fx = -std::sin(g_camYaw * k) * std::cos(g_camPitch * k), fy = std::cos(g_camYaw * k) * std::cos(g_camPitch * k), fz = std::sin(g_camPitch * k);
        retVec(p.x + 0.4f * 0 - fx * 4.f, p.y - fy * 4.f, p.z + 0.4f - fz * 4.f); }
    else if (n == "IS_GAMEPLAY_CAM_RENDERING") g_ret[0] = !g_renderScript;
    else if (n == "CREATE_CAMERA") { ++g_camsMade; int h = g_nextCam++; g_cams[h] = uint32_t(E(0)); g_ret[0] = uint64_t(h); }
    else if (n == "SET_CAM_ACTIVE") { if (E(1)) g_activeCam = int(E(0)); }
    else if (n == "SET_CAM_COORD") { g_camPos[0] = fcell(c[1]); g_camPos[1] = fcell(c[1], 1); g_camPos[2] = fcell(c[2]); }
    else if (n == "SET_CAM_ROT") { g_camRot[0] = fcell(c[1]); g_camRot[2] = fcell(c[2]); }
    else if (n == "RENDER_SCRIPT_CAMS") g_renderScript = E(0) && g_activeCam >= 0 && g_cams[g_activeCam] == joaat("DEFAULT_SCRIPTED_FLY_CAMERA");
    else if (n == "IS_CAM_RENDERING") g_ret[0] = g_renderScript && int(E(0)) == g_activeCam;
    else if (n == "DESTROY_CAM") { if (int(E(0)) == g_activeCam) { g_activeCam = -1; } g_cams.erase(int(E(0))); }
    else if (n == "GET_FINAL_RENDERED_CAM_COORD") { if (g_renderScript) retVec(g_camPos[0], g_camPos[1], g_camPos[2]); else retVec(0, 0, 0); }
    else if (n == "GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD") {
        if (!std::isnan(g_simGround)) { writeFloat(E(2), g_simGround); g_ret[0] = 1; }
        else if (++g_groundCalls >= 3) { writeFloat(E(2), 12.f); g_ret[0] = 1; }
    }
    else if (n == "IS_WAYPOINT_ACTIVE") g_ret[0] = g_simWaypoint;
    else if (n == "_GET_WAYPOINT_COORDS") retVec(g_simWpX, g_simWpY, 0);
    else if (n == "GET_PED_IN_VEHICLE_SEAT" && (g_simSeat || g_simDrivers.count(E(0))))
        retEnt(g_simSeat && E(0) == g_playerVeh && alive(g_playerVeh) && int(c[2]) == g_simRiderSeat ? g_playerPed
               : int(c[2]) == -1 && g_simDrivers.count(E(0)) && alive(g_simDrivers[E(0)]) ? g_simDrivers[E(0)] : 0);
    else if (n == "SET_TIME_SCALE") { g_timeScale = fcell(E(0)); ++g_timeScaleCalls; }
    else if (n == "SET_WEATHER_TYPE") { if (uint32_t(c[1]) && uint32_t(c[2])) g_wPrev = g_wNext = uint32_t(c[0]); }
    else if (n == "GET_PREV_WEATHER_TYPE_HASH_NAME") g_ret[0] = g_wPrev;
    else if (n == "GET_NEXT_WEATHER_TYPE_HASH_NAME") g_ret[0] = g_wNext;
    else if (n == "_SET_WEATHER_TYPE_FROZEN") g_wFrozen = uint32_t(c[0]) != 0;
    else if (n == "SET_RAIN") g_wRain = fcell(c[0]);
    else if (n == "SET_TRANSITION_TIMECYCLE_MODIFIER") { g_tcMod = uint32_t(c[0]); g_tcIdx = int(g_tcMod % 200); }
    else if (n == "CLEAR_TIMECYCLE_MODIFIER") { g_tcMod = 0; g_tcIdx = -1; }
    else if (n == "GET_TIMECYCLE_MODIFIER_INDEX") g_ret[0] = uint64_t(int64_t(g_tcIdx));
    else if (n == "GET_ENTITY_MAX_HEALTH") g_ret[0] = 200;
    else if (n == "GET_ENTITY_HEALTH") g_ret[0] = g_healthModel && g_hp.count(E(0)) ? uint64_t(g_hp[E(0)]) : 200;
    else if (n == "SET_ENTITY_HEALTH" && g_healthModel) g_hp[E(0)] = int(c[2]);
    else if (n == "VI_GET_PED_VITAL_MAX") { const float v = g_vitalMax[{E(0), int(c[2])}]; memcpy(&g_ret[0], &v, 4); }
    else if (n == "VI_GET_PED_VITAL") { const float v = g_vital[{E(0), int(c[2])}]; memcpy(&g_ret[0], &v, 4); }
    else if (n == "VI_SET_PED_VITAL") g_vital[{E(0), int(c[3])}] = fcell(c[2]);
    else if (n == "_0x3A50383585BB93AA" && g_simProfileArmour) g_vitalMax[{E(0), 1}] = 100.f;
    else if (n == "_CREATE_PERSISTENT_CHARACTER") retEnt(0x9000 + (E(0) & 0xFF));
    else if (n == "_IS_PERSISTENT_CHARACTER_VALID") g_ret[0] = E(0) == 0x9000 + (joaat("player_jason") & 0xFF) || (g_simLuciaSpawns && E(0) == 0x9000 + (joaat("player_lucia") & 0xFF));
    else if (n == "_FORCE_SPAWN_PERSCHAR" && E(0) == 0x9000 + (joaat("player_lucia") & 0xFF)) {  // Lucia, parked by the game (Match Body)
        if (g_simLuciaSpawns && !alive(0x8899)) { Ent e; e.kind = 0; e.model = mkey("player_story000_00"); e.x = 1500; e.y = -700; e.visible = false; W[0x8899] = e; }
    }
    else if (n == "IS_PED_IN_ANY_VEHICLE" && E(0) == 0x8888 && g_simJasonInCar) g_ret[0] = 1;
    else if (n == "_FORCE_DESPAWN_PERSCHAR" && g_simRebuild && E(0) == 0x9000 + (joaat("player_jason") & 0xFF)) { if (g_playerPed != 0x8888 && alive(0x8888)) W[0x8888].deleted = true; }
    else if (n == "_FORCE_SPAWN_PERSCHAR" && g_simRebuild && E(0) == 0x9000 + (joaat("player_jason") & 0xFF) && !alive(0x8888)) {
        Ent e; e.kind = 0; e.model = mkey("cs_jason_test"); e.x = 900; e.y = 900; W[0x8888] = e;
        if (g_simHeldOnSpawn) g_simHeld = g_simHeldOnSpawn;  // the game gives the new ped the outfit it made for the look
        if (g_simOnRespawn) g_simOnRespawn();
    }
    else if (n == "_FORCE_SPAWN_PERSCHAR") { if (!alive(0x8888)) { Ent e; e.kind = 0; e.model = mkey("cs_jason_test"); e.x = 900; e.y = 900; W[0x8888] = e; g_pedOk.insert(e.model);
 } }
    else if (n == "IS_PED_READY_TO_RENDER") g_ret[0] = 1;
    else if (n == "VI_GET_PERSISTENT_CHARACTER") retEnt(0x9000 + (E(0) & 0xFF));
    else if (n == "_GET_PERSCHAR_PED_INDEX") {  // Jason's (0x8888), and Lucia's (0x8899) once a test made her
        if (alive(0x8899) && E(0) == 0x9000 + (joaat("player_lucia") & 0xFF)) retEnt(0x8899);
        else retEnt(alive(0x8888) && (E(0) == 0 || E(0) == 0x9000 + (joaat("player_jason") & 0xFF)) ? 0x8888 : 0);
    }
    else if (n == "_0x11826210DD9800F0") g_ret[0] = g_simOtherLead;
    else if (n == "_0x317FC19343F91A7B") g_ret[0] = g_simLeadReady && alive(E(0));
    else if (n == "_0x0CDE8ACB5D22736D") g_ret[0] = uint32_t(E(0)) == joaat("player_jason") ? 0x257E5BACu : uint32_t(E(0)) == joaat("player_lucia") ? 0x2FE5AF54u : uint64_t(-1);
    else if (n == "_0x5BEA2E0B99571F5A") g_ret[0] = uint64_t(int64_t(simCharAttr(uint32_t(E(0)), int(E(1)))));
    else if (n == "_0xC9441974E6FA0BD7") simSetCharAttr(uint32_t(E(0)), int(E(1)), int(E(2)));
    else if (n == "GET_ATTRIBUTE_RANK") { auto f = g_pedAttr.find({E(0), int(E(2))}); g_ret[0] = f != g_pedAttr.end() ? uint64_t(int64_t(f->second)) : 0; }
    else if (n == "SET_ATTRIBUTE_BASE_RANK") g_pedAttr[{E(0), int(E(2))}] = int(E(3));
    else if (n == "VI_GET_PLAYER_CHARACTER_HASH") g_ret[0] = g_playerPed == 0x8899 ? joaat("player_lucia") : joaat("player_jason");
    else if (n == "IS_ENTITY_VISIBLE") g_ret[0] = alive(E(0)) && W[E(0)].visible;
    else if (n == "GET_CLOCK_HOURS") g_ret[0] = 9;
    else if (n == "_INVENTORY_GET_INVENTORY_ID_FROM_PED") g_ret[0] = g_simInventory >= 0 ? uint64_t(g_simInventory) : g_inv.empty() ? uint64_t(-1) : 7;
    else if (n == "INVENTORY_GET_GUID_FROM_ITEMID") { for (auto& [id, r] : g_inv) if (r.item == uint32_t(E(2))) { uint64_t* o = (uint64_t*)E(4); o[0] = id; o[1] = 0x5151; g_ret[0] = 1; break; } }
    else if (n == "INVENTORY_GET_INVENTORY_ITEM") { auto f = g_inv.find(((uint64_t*)E(1))[0]); if (f != g_inv.end()) { invWrite(f->second, E(2)); g_ret[0] = 1; } }
    else if (n == "_INVENTORY_GET_INVENTORY_ITEM_CHILD") { auto f = g_inv.find(((uint64_t*)E(1))[0]); size_t i = size_t(E(2));
        if (f != g_inv.end() && i < f->second.kids.size()) { invWrite(g_inv[f->second.kids[i]], E(3)); g_ret[0] = 1; } }
    else if (n == "_INVENTORY_EQUIP_ITEM_WITH_GUID") { auto f = g_inv.find(((uint64_t*)E(1))[0]); if (f != g_inv.end()) { f->second.worn = E(2) != 0; g_ret[0] = 1; } }
    // vehicle presets (0.9.2): applying one puts it on the car; the car's presets and parts are the game's managed arrays
    else if (n == "_0x6641A3E95C5A9BCF") { g_applied[E(0)] = uint32_t(E(2));
        if (vtrackers::presetHasTracker(uint32_t(E(2)))) g_tracker[E(0)] = kIntegratedTracker; else g_tracker.erase(E(0)); }
    else if (n == "_0xBAF45734DD937C4E") { ++g_removeCalls; if (g_removeWorks && g_tracker.count(E(0)) && g_tracker[E(0)] == uint32_t(E(2))) g_tracker.erase(E(0)); }
    else if (n == "_0xC16C62D9131B10A7" || n == "_0xA94B764BC661FD57") {
        static uint64_t arr[2][16]; uint64_t* a = arr[n == "_0xC16C62D9131B10A7" ? 0 : 1];
        memset(a, 0, sizeof(arr[0])); a[0] = 0x7FFB10294750ull; a[2] = 2; uint32_t* d = (uint32_t*)&a[5];
        if (n == "_0xC16C62D9131B10A7") { d[0] = 0x06540D01; d[1] = 0x1A465A63; } else { d[0] = 0x964A9DD9; d[1] = g_applied.count(E(0)) ? g_applied[E(0)] : 0x8B1EA617;
            if (g_tracker.count(E(0))) { d[2] = g_tracker[E(0)]; a[2] = 3; } }
        ((uint64_t*)E(2))[0] = (uint64_t)a; }
    return g_ret;
}
}  // extern "C"

// ------------------------------------------------------------------ the plugin's entry (main.cpp)
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID);
namespace vehicles { std::string placementProbe(const std::string& model); }  // vehicles.cpp (lab vplace)
namespace bodyguards { void spawnSquad(int n); }  // bodyguards.cpp (lab bg spawn)
namespace noclip { void setActive(bool on); }  // noclip.cpp (Grip: nothing pushed in Noclip)

// ------------------------------------------------------------------ driving
static std::vector<std::pair<int, bool>> g_pending;  // key events for the next frame
static std::function<void()> g_simFrameHook;  // a test's own fake game, run once a frame (#75: the game's late look build)
static void frame() {
    g_simTime += g_simStep;
    if (g_simFrameHook) g_simFrameHook();
    if (g_simExitIn > 0 && --g_simExitIn == 0 && alive(g_playerVeh)) {  // the late exit (#112)
        Ent& v = W[g_playerVeh]; W[PLAYER].x = v.x + 2.f; W[PLAYER].y = v.y; W[PLAYER].z = v.z; g_playerVeh = 0; }
    if (!g_simPaused) g_simGameMs += g_simStep * 1000.0;
    if (g_simCarPhys && alive(g_playerVeh)) {
        Ent& car = W[g_playerVeh];
        g_simCarVz += g_simCarPend; g_simCarPend = 0.f;
        if (car.z > g_simCarGround + 1e-3f || g_simCarVz > 0.f) {
            car.z += g_simCarVz * float(g_simStep); g_simCarVz -= 9.81f * float(g_simStep);
            if (car.z <= g_simCarGround) { car.z = g_simCarGround; g_simCarVz = 0.f; }
        }
        g_simCarAir = car.z > g_simCarGround + 0.05f;
    }
    if (g_simCarry && W.count(g_playerPed)) { W[g_playerPed].x += g_simVx / 60.f; W[g_playerPed].y += g_simVy / 60.f; }
    if (g_simCarry && g_simPhysAir && g_simTime >= g_simLandAt) { g_simPhysAir = g_simInAir = false; g_simVz = 0.f; }
    g_block = 0;
    simMove();
    if (g_tpWorld) tpWorldTick();
    for (auto& [vk, down] : g_pending) for (auto h : g_handlers) h(DWORD(vk), 1, 0, FALSE, FALSE, down ? FALSE : TRUE, down ? FALSE : TRUE);
    g_pending.clear();
    for (Script* s : g_scripts) {
        if (!s->started) { getcontext(&s->ctx); s->ctx.uc_stack.ss_sp = s->stack.data(); s->ctx.uc_stack.ss_size = s->stack.size(); s->ctx.uc_link = &g_mainCtx; makecontext(&s->ctx, trampoline, 0); s->started = true; }
        if (!s->done && g_simTime >= s->wakeAt) { g_cur = s; swapcontext(&g_mainCtx, &s->ctx); g_cur = nullptr; }
    }
}
static void frames(int n) { for (int i = 0; i < n; ++i) frame(); }
static void tap(int vk) { g_pending.push_back({vk, true}); frame(); g_pending.push_back({vk, false}); frame(); }
static void hold(int vk, double secs) { g_pending.push_back({vk, true}); frames(int(secs * 60)); g_pending.push_back({vk, false}); frame(); }
static void type(const char* s) { for (; *s; ++s) { int vk = (*s >= 'a' && *s <= 'z') ? *s - 32 : *s == ' ' ? VK_SPACE : *s; tap(vk); } }
static void shot(const std::string& name) { g_drawOut = fopen((g_root + name + ".txt").c_str(), "w"); frame(); fclose(g_drawOut); g_drawOut = nullptr; }
static int drawsThisFrame() { g_drawCount = 0; frame(); return g_drawCount; }

// Navigate: select the row whose label starts with `label` in the current menu by scanning recorded text.
static bool selectRow(const std::string& label, int maxSteps = 400) {
    for (int i = 0; i < maxSteps; ++i) {
        std::string tmp = g_root + "_probe.txt";
        g_drawOut = fopen(tmp.c_str(), "w"); frame(); fclose(g_drawOut); g_drawOut = nullptr;
        // the selected row is drawn in pure white (0xFFFFFFFF) at row text size 0.018
        FILE* f = fopen(tmp.c_str(), "r"); char line[2048]; bool found = false;
        while (fgets(line, sizeof line, f)) {
            float x, y, sz; unsigned col; int al; char txt[1024] = {0};
            if (sscanf(line, "T %f %f %f %x %d %1023[^\n]", &x, &y, &sz, &col, &al, txt) == 6 && std::fabs(sz - 0.018f) < 1e-4 && col == 0xFFFFFFFFu && al == 0)
                if (std::string(txt).rfind(label, 0) == 0) found = true;
        }
        fclose(f);
        if (found) return true;
        tap(VK_DOWN);
    }
    return false;
}
static bool open(const std::string& label) { if (!selectRow(label)) return false; tap(VK_RETURN); frames(3); return true; }

// ------------------------------------------------------------------ 0.10.2: the pad works the menu (KEROSENE_SIM_PAD=1)
// The pad reaches Kerosene only through ViceHook's getPadState here (no keyboard-handler events), as it does for a pad
// the handler doesn't pass on: it must open the menu, move in it, enter a page, go back and close it, while the menu
// keeps the d-pad, A and B from the game (blockGameInput).
static WORD g_simPadButtons = 0;
static SHORT g_simPadLX = 0, g_simPadLY = 0, g_simPadRX = 0, g_simPadRY = 0;  // 0.12.0: the sticks
struct SimPad { WORD buttons; BYTE leftTrigger, rightTrigger; SHORT lx, ly, rx, ry; };  // util::Pad's layout
static BOOL simGetPadStateFn(SimPad* out) {
    *out = SimPad{};
    out->buttons = g_simPadButtons;
    out->rightTrigger = g_simPadRT;
    out->leftTrigger = g_simPadLT;
    out->lx = g_simPadLX, out->ly = g_simPadLY, out->rx = g_simPadRX, out->ry = g_simPadRY;
    return TRUE;
}
static void padTap(WORD bits, WORD held = 0) {
    g_simPadButtons = WORD(held | bits); frames(3);
    g_simPadButtons = held; frames(3);
}
static std::string selectedRow() {
    std::string tmp = g_root + "_probe.txt", found;
    g_drawOut = fopen(tmp.c_str(), "w"); frame(); fclose(g_drawOut); g_drawOut = nullptr;
    FILE* f = fopen(tmp.c_str(), "r"); char line[2048];
    while (fgets(line, sizeof line, f)) {
        float x, y, sz; unsigned col; int al; char txt[1024] = {0};
        if (sscanf(line, "T %f %f %f %x %d %1023[^\n]", &x, &y, &sz, &col, &al, txt) == 6 && std::fabs(sz - 0.018f) < 1e-4 &&
            col == 0xFFFFFFFFu && al == 0)
            found = txt;
    }
    fclose(f);
    return found;
}
static int padRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; W[PLAYER] = pl;
    simGetPadState() = reinterpret_cast<FARPROC>(&simGetPadStateFn);
    printf("== 0.10.2: a pad works the menu (through getPadState only)\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(10);
    const WORD kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kA = 0x1000, kB = 0x2000, kRB = 0x0200;
    g_simPadButtons = kRB; frames(3);
    padTap(kLeft, kRB);
    g_simPadButtons = 0; frames(3);
    CHECK((g_block & VH_BLOCK_PAD_NAV) && (g_block & VH_BLOCK_KEYBOARD), "RB + d-pad left opens the menu (d-pad, A, B kept from the game)");
    const std::string first = selectedRow();
    padTap(kDown);
    const std::string second = selectedRow();
    CHECK(!first.empty() && !second.empty() && first != second, "d-pad down moves the selection (%s -> %s)", first.c_str(), second.c_str());
    padTap(kUp);
    CHECK(selectedRow() == first, "d-pad up moves it back (%s)", first.c_str());
    padTap(kDown);
    padTap(kA);
    const std::string inside = selectedRow();
    CHECK(!inside.empty() && inside != second, "A opens the page (%s -> %s)", second.c_str(), inside.c_str());
    padTap(kB);
    CHECK(selectedRow() == second, "B goes back to it (%s)", second.c_str());
    // Held: the selection repeats, as with the keyboard.
    g_simPadButtons = kDown; frames(60); g_simPadButtons = 0; frames(3);
    const std::string after = selectedRow();
    CHECK(after != second, "holding d-pad down keeps moving (%s)", after.c_str());
    CHECK(g_block & VH_BLOCK_PAD_NAV, "still kept from the game while the menu is open");
    g_simPadButtons = kRB; frames(3);
    padTap(kLeft, kRB);
    g_simPadButtons = 0; frames(5);
    CHECK(!(g_block & VH_BLOCK_PAD_NAV), "RB + d-pad left closes it, and the game gets the pad back");

    printf("== 0.12.0: Spooner Mode on a pad\n");
    {
        const WORD kX = 0x4000, kY = 0x8000, kLB = 0x0100;
        { FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "a");  // the camera the freecam would have found
          fprintf(f, "\nfreecam_cam_hash=0x%08X\n", joaat("DEFAULT_SCRIPTED_FLY_CAMERA")); fclose(f); }
        tap(VK_F6); frames(60);
        CHECK(spooner::active(), "Spooner Mode on (F6)");
        const float x0 = g_camPos[0], y0 = g_camPos[1], z0 = g_camPos[2], h0 = g_camRot[2];
        g_simPadLY = 32767; frames(60); g_simPadLY = 0; frames(30);
        const float flown = std::hypot(g_camPos[0] - x0, g_camPos[1] - y0);
        CHECK(flown > 5.f && flown < 20.f, "the left stick flies the camera (%.1f m in 1 s at 10 m/s, eased)", flown);
        g_simPadRT = 255; frames(30); g_simPadRT = 0; frames(20);
        CHECK(g_camPos[2] > z0 + 2.f, "RT flies up (%.1f m)", g_camPos[2] - z0);
        g_simPadRX = 32767; frames(30); g_simPadRX = 0; frames(3);
        CHECK(std::fabs(g_camRot[2] - h0) > 0.5f, "the right stick turns the camera (heading %.2f -> %.2f)", h0, g_camRot[2]);
        const float hx = g_camRot[2];
        g_simPadRX = 3000; frames(30); g_simPadRX = 0; frames(3);
        CHECK(std::fabs(g_camRot[2] - hx) < 0.01f, "inside the dead zone it doesn't drift");
        // Y opens the object browser; d-pad and A spawn from it; B goes back; Y closes
        for (const std::string& l : util::readLines(util::dataDir() + L"objects.txt")) {  // the game has every listed object
            const size_t bar = l.find('|');
            if (!l.empty() && l[0] != '#' && bar != std::string::npos) g_objKeys.insert(util::modelKey(util::trim(l.substr(bar + 1))));
        }
        padTap(kY);
        CHECK(spooner::browserShown(), "Y opens the object browser");
        padTap(kA);  // Objects > the first category
        for (int i = 0; i < 9; ++i) padTap(kDown);
        padTap(kB);  // back to the categories, the same row
        padTap(kA);  // in again
        const int made0 = countCalls("<spawnObject>");
        padTap(kA);  // the first object of the category
        frames(60);
        CHECK(countCalls("<spawnObject>") == made0 + 1 && spooner::browserShown(), "A on an object spawns it, the browser stays open");
        g_simPadButtons = kLB; frames(3); g_simPadButtons = 0; frames(3);  // LB: tab to the left (Recent)
        padTap(kY);
        CHECK(!spooner::browserShown() && spooner::active(), "Y closes it; still in Spooner Mode");
        // Rotating what's selected (the one just spawned): LB held + the right stick turns it, the camera stays
        uint64_t obj = 0; for (auto& kv : W) if (kv.second.kind == 2 && !kv.second.deleted) obj = kv.first;
        const float r0 = obj ? W[obj].h : 0.f, cam0 = g_camRot[2];
        g_simPadButtons = kLB; frames(2); g_simPadRX = 32767; frames(30); g_simPadRX = 0; frames(2); g_simPadButtons = 0; frames(3);
        CHECK(obj && std::fabs(W[obj].h - r0) > 0.3f && std::fabs(g_camRot[2] - cam0) < 0.01f,
              "LB + right stick rotates the selection, not the camera (%.2f -> %.2f)", r0, obj ? W[obj].h : 0.f);
        const float r1 = W[obj].h;
        padTap(kLB);  // a tap: one Turn Step
        CHECK(std::fabs(W[obj].h - r1) > 0.01f, "a tap of LB turns it one step (%.2f -> %.2f)", r1, W[obj].h);
        const float p0 = W[obj].rx;
        g_simPadButtons = kLB; frames(2); g_simPadRY = 32767; frames(30); g_simPadRY = 0; frames(2); g_simPadButtons = 0; frames(3);
        CHECK(std::fabs(W[obj].rx - p0) > 0.3f, "LB + right stick up / down tips it (pitch %.2f -> %.2f)", p0, W[obj].rx);
        const float q0 = W[obj].ry;
        g_simPadButtons = 0x0200; frames(2); g_simPadRX = 32767; frames(30); g_simPadRX = 0; frames(2); g_simPadButtons = 0; frames(3);
        CHECK(std::fabs(W[obj].ry - q0) > 0.3f, "RB + right stick rolls it (roll %.2f -> %.2f)", q0, W[obj].ry);
        padTap(kX);  // place on ground with nothing selected: just a notification, nothing breaks
        tap(VK_F6); frames(10);
        CHECK(!spooner::active(), "F6: off");
    }
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// Under MiniXS (KEROSENE_SIM_LAYER=minixs, or minixs-migrate with the menu saved on F1): named "MiniXS (larp)", menu on
// F4, and MiniXS's own keys (F1 / F10 menu, F3 panel, F5 force on-foot, F6 mouse, F7 first person, F8 auto-center, F12
// screenshot) can't be hotkeys.
static int miniXSRun(const std::string& mode) {
    printf("== MiniXS: hotkeys (%s)\n", mode.c_str());
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(10);
    std::string ready; for (auto& l : g_logs) if (l.find(" ready (game ") != std::string::npos) ready = l;
    CHECK(ready.find("MiniXS (larp)") != std::string::npos && ready.find("F4 opens the menu") != std::string::npos,
          "the start line: %s", ready.c_str());
    if (mode == "minixs-migrate") {
        bool logged = false; for (auto& l : g_logs) logged = logged || l.find("menu_key = F1 is MiniXS's settings menu; using F4 instead") != std::string::npos;
        bool f5 = false; for (auto& l : g_logs) f5 = f5 || l.find("clean_key = F5 is MiniXS's force on-foot toggle") != std::string::npos;
        CHECK(logged && f5, "a saved F1 menu key and an F5 clean key go back to automatic (F4, F2), said in the log");
    }
    for (int vk : {VK_F1, VK_F3, VK_F5, VK_F7, VK_F8, VK_F10, VK_F12}) {
        tap(vk); frames(5);
        CHECK(!(g_block & VH_BLOCK_KEYBOARD), "F%d (MiniXS's own) doesn't open the menu", vk - VK_F1 + 1);
    }
    tap(VK_F4); frames(5);
    CHECK(g_block & VH_BLOCK_KEYBOARD, "F4 opens it");
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// Under Nerr (KEROSENE_SIM_LAYER=nerr, or nerr-migrate with Ghost Observer saved on F4): larp.exe in runtime\bin with
// "Nerr Launcher.exe" two folders up, named "Nerr (larp)": menu F5, clean F8, Ghost Observer Home, and Nerr's own
// F1-F4 (settings, FPS advisor, panels), F7 (Menyoo) and F9 (mouse) can't be hotkeys.
static int nerrRun(const std::string& mode) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; W[PLAYER] = pl;
    std::filesystem::create_directories(g_root + "nerr/runtime/bin");
    { FILE* f = fopen((g_root + "nerr/Nerr Launcher.exe").c_str(), "w"); fclose(f); }
    if (mode == "nerr-migrate") {
        FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "w");
        fprintf(f, "ghost_key=F4\n");
        fclose(f);
    }
    printf("== Nerr: hotkeys of its own (%s)\n", mode.c_str());
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(10);
    std::string ready; for (auto& l : g_logs) if (l.find(" ready (game ") != std::string::npos) ready = l;
    CHECK(ready.find("Nerr (larp)") != std::string::npos && ready.find("F5 opens the menu") != std::string::npos,
          "the start line: %s", ready.c_str());
    if (mode == "nerr-migrate") {
        bool logged = false; for (auto& l : g_logs) logged = logged || l.find("ghost_key = F4 is Nerr's pipeline panel; using Home instead") != std::string::npos;
        CHECK(logged, "a Ghost Observer key saved on F4 (Nerr's pipeline panel) goes to Home, said in the log");
    }
    for (int vk : {VK_F1, VK_F2, VK_F3, VK_F4, VK_F7, VK_F9}) {
        tap(vk); frames(5);
        CHECK(!(g_block & VH_BLOCK_KEYBOARD), "F%d (Nerr's own) doesn't open the menu", vk - VK_F1 + 1);
    }
    tap(VK_F5); frames(5);
    CHECK(g_block & VH_BLOCK_KEYBOARD, "F5 opens it");
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// Under larp (KEROSENE_SIM_LAYER=larp, or larp-migrate with an old settings.ini): the automatic keys (F4 menu, F3 clean,
// F1 Ghost Observer) stay off larp's own (F5 force on-foot, F6 mouse, F7 first person, F8 auto-center, F9 panel, F10
// settings), and a saved key that is one of larp's goes back to automatic. PR #49 (Marek-Codex), issues #43 and #39.
static int larpRun(const std::string& mode) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; W[PLAYER] = pl;
    const bool miniXS = mode.compare(0, 6, "minixs") == 0;
    if (mode == "larp-migrate") {  // 0.10.1's keys saved (F5 menu, F8 clean: #43), and an F7 menu key from before 0.9.1 (#5)
        FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "w");
        fprintf(f, "menu_key=F5\nclean_key=F8\nghost_key=F7\n");
        fclose(f);
    }
    if (mode == "minixs-migrate") {  // a menu key saved on F1, MiniXS's own menu, and F5, its force on-foot
        FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "w");
        fprintf(f, "menu_key=F1\nclean_key=F5\n");
        fclose(f);
    }
    if (miniXS) return miniXSRun(mode);
    if (mode.compare(0, 4, "nerr") == 0) return nerrRun(mode);
    printf("== issues #5, #43, #39 (PR #49): hotkeys under larp (%s)\n", mode.c_str());
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(10);
    const bool migrate = mode == "larp-migrate";
    std::string ready; for (auto& l : g_logs) if (l.find(" ready (game ") != std::string::npos) ready = l;
    CHECK(ready.find("larp (CNF)") != std::string::npos && ready.find("F4 opens the menu") != std::string::npos,
          "the start line: %s", ready.c_str());
    if (migrate) {
        auto logged = [](const char* s) { for (auto& l : g_logs) if (l.find(s) != std::string::npos) return true; return false; };
        bool told = false; for (auto& n : g_notes) told = told || n.find("F5 is larp's force on-foot toggle, so it's F4 now") != std::string::npos;
        CHECK(logged("menu_key = F5 is larp's force on-foot toggle; using F4 instead") && told,
              "a saved F5 menu key goes back to automatic (F4), said in the log and a notification");
        CHECK(logged("clean_key = F8 is larp's vehicle camera auto-center; using F3 instead"), "a saved F8 clean key goes to F3");
        CHECK(logged("ghost_key = F7 is larp's first-person view; using F1 instead"), "a saved F7 key goes back too (F1)");
    }
    for (int vk : {VK_F5, VK_F7, VK_F8}) {
        tap(vk); frames(5);
        CHECK(!(g_block & VH_BLOCK_KEYBOARD), "F%d (larp's own) doesn't open the menu", vk - VK_F1 + 1);
    }
    tap(VK_F4); frames(5);
    CHECK(g_block & VH_BLOCK_KEYBOARD, "F4 opens it");
    FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char line[256]; std::string menuLine;
    if (f) { while (fgets(line, sizeof line, f)) if (strncmp(line, "menu_key=", 9) == 0) menuLine = line; fclose(f); }
    (void)menuLine;
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.9.2: teleports land on the ground (KEROSENE_SIM_TP=1)
namespace locations { bool teleportTo(const std::string& idOrName); std::string check(const std::string& category, int first, int count); }
namespace teleport { bool busy(); }
namespace bookmarks { void undo(); }
namespace jobs { bool post(const char* label, std::function<void()> fn); bool busy(); size_t queued(); }
static double tpWait(double maxSecs) { const double t0 = g_simTime; frames(2); while ((teleport::busy() || jobs::busy()) && g_simTime - t0 < maxSecs) frame(); return g_simTime - t0; }
static bool notedSince(const std::string& s, size_t from) { for (size_t i = from; i < g_notes.size(); ++i) if (g_notes[i].find(s) != std::string::npos) return true; return false; }
static int loggedSince(const std::string& s, double t0) { int n = 0; for (size_t i = 0; i < g_logs.size(); ++i) if (g_logT[i] >= t0 && g_logs[i].find(s) != std::string::npos) ++n; return n; }
static int tpRun() {
    g_tpWorld = true;
    g_vehKeys.insert(mkey("banshee"));
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 13; W[PLAYER] = pl;
    { FILE* f = fopen((g_root + "mods/Kerosene/locations.txt").c_str(), "a");
      fprintf(f, "LTVOID|20000|20000|0|Other|Test|Test||Off The Map|\nLTEXACT|-4000|5000|0|Other|Test|Test||Exact Test|\n"); fclose(f);
      f = fopen((g_root + "mods/Kerosene/locations_fixes.txt").c_str(), "w");
      fprintf(f, "LTEXACT|-4000.00|5000.00|%.2f\n", tpT(-4000.f, 5000.f) + 1.f); fclose(f); }
    printf("== 0.9.2: teleports land on the ground (simulated terrain and collision streaming)\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto go = [](const char* id) { const size_t n = g_notes.size(); const double t0 = g_simTime; locations::teleportTo(id); const double t = tpWait(30); (void)t0; return std::make_pair(n, t); };

    { auto [n, t] = go("L529"); const float T = tpT(-4476.2f, 5312.8f); const float z = playerPos().z;
      CHECK(std::fabs(z - (T + 1.f)) < 0.6f && !W[PLAYER].frozen && notedSince("Mount Mountain", n),
            "a hill (Mount Mountain, ground %.0f m): on top at z %.1f in %.1f s, free to move", T, z, t);
      CHECK(t < 3.0, "no long hover: %.1f s (the old way: 5 s at 800 m, then z 5, under the hill)", t);
      frames(180); CHECK(std::fabs(playerPos().z - (T + 1.f)) < 0.6f, "still standing on it 3 s later (z %.1f)", playerPos().z); }

    { auto [n, t] = go("L1557"); const float z = playerPos().z;
      CHECK(std::fabs(z - 0.5f) < 0.3f && notedSince("Teleported to Atlantic Ocean (in the water)", n), "the open sea (Atlantic Ocean): on the surface at z %.1f in %.1f s", z, t);
      frames(180); CHECK(playerPos().z > -2.f, "and stays there, swimming (z %.1f)", playerPos().z); }

    { auto [n, t] = go("L3751"); const float z = playerPos().z;
      CHECK(std::fabs(z - 4.5f) < 0.3f && notedSince("(in the water)", n), "a river (Leith River, bed 1 m, water 4 m): on the water at z %.1f, not on the bed (%.1f s)", z, t); }

    { const Ent before = playerPos(); auto [n, t] = go("LTVOID"); const Ent& now = playerPos();
      CHECK(std::hypot(now.x - before.x, now.y - before.y) < 0.5f && std::fabs(now.z - before.z) < 0.6f && !now.frozen && notedSince("back where you were", n),
            "off the map (nothing ever loads): back where you started after %.1f s, never dropped (z %.1f)", t, now.z);
      frames(120); CHECK(std::fabs(playerPos().z - before.z) < 0.6f, "and standing there (z %.1f)", playerPos().z); }

    { const Ent at = playerPos(); g_playerVeh = newEnt(1, mkey("banshee"), at.x + 3.f, at.y, at.z, 0.f); frames(5);
      auto [n, t] = go("L1340"); const float T = tpT(-5298.0f, 6315.9f); const Ent& v = W[g_playerVeh];
      CHECK(v.z > T + 0.9f && v.z < T + 1.6f && !v.frozen && alive(g_playerVeh) && notedSince("Maple Syrup Hill", n),
            "in a car (Maple Syrup Hill, ground %.0f m): the car is on top at z %.1f, in %.1f s", T, v.z, t);
      frames(120); CHECK(std::fabs(W[g_playerVeh].z - (T + 1.f)) < 0.7f, "the car stays on the ground (z %.1f)", W[g_playerVeh].z);
      W[PLAYER].x = v.x + 2.f; W[PLAYER].y = v.y; W[PLAYER].z = v.z; g_playerVeh = 0; frames(5); }

    { auto [n, t] = go("LTEXACT"); const float T = tpT(-4000.f, 5000.f); const Ent& p = playerPos();
      CHECK(std::fabs(p.x + 4000.f) < 0.1f && std::fabs(p.y - 5000.f) < 0.1f && std::fabs(p.z - (T + 1.f)) < 0.3f && !p.frozen,
            "a checked (fixed) spot: exactly there (z %.1f), held until loaded (%.1f s)", p.z, t); }

    { frames(5); g_flakyNext = true; const double t0 = g_simTime; auto [n, t] = go("L1851"); frames(240); const float T = tpT(-4315.8f, 3220.5f);
      CHECK(loggedSince("sank to", t0) >= 1 && std::fabs(playerPos().z - (T + 1.f)) < 0.6f && !W[PLAYER].frozen,
            "the ground gives way just after landing (collision not solid yet): caught, put back on top (z %.1f, ground %.0f)", playerPos().z, T); }

    { g_collReports = false; auto [n, t] = go("L532"); const float T = tpT(-5691.9f, 3966.9f);
      CHECK(std::fabs(playerPos().z - (T + 1.f)) < 0.6f && t < 3.0, "the game never says \"collision loaded\": the ground probe decides (z %.1f, %.1f s)", playerPos().z, t);
      g_collReports = true; }

    { const Ent before = playerPos(); go("L1922"); const size_t n = g_notes.size(); bookmarks::undo(); tpWait(10); const Ent& p = playerPos();
      CHECK(std::hypot(p.x - before.x, p.y - before.y) < 0.5f && std::fabs(p.z - before.z) < 0.6f && notedSince("Back where you were", n), "Undo Last Teleport: back on the hill you left (z %.1f)", p.z); }

    { go("L529"); const size_t n = g_notes.size(); locations::teleportTo("L528"); locations::teleportTo("L1926"); tpWait(20);
      CHECK(notedSince("Still teleporting", n), "a second teleport while one runs is refused, not queued"); }

    if (!getenv("KEROSENE_SIM_TP_QUICK")) for (const char* cat : {"nature", "all"}) {
        static bool done; static std::string summary; done = false;
        const double t0 = g_simTime;
        const std::string c = cat == std::string("all") ? std::string() : std::string(cat);
        jobs::post("check", [c] { summary = locations::check(c, 0, 100000); done = true; });
        while (!done && g_simTime - t0 < 20000) frame();
        int ok = 0, bad = 0; std::string firstBad;
        for (size_t i = 0; i < g_logs.size(); ++i) if (g_logT[i] > t0 && g_logs[i].find("tpcheck: ") != std::string::npos) {
            const bool good = g_logs[i].find("): ok") != std::string::npos;
            ok += good; bad += !good; if (!good && firstBad.empty()) firstBad = g_logs[i]; }
        printf("    %s\n", summary.c_str());
        const int expectBad = c.empty() ? 1 : 0;  // "all" includes the off-the-map test place
        CHECK(done && bad == expectBad, "every %s place lands and holds: %d ok, %d not%s%s", cat, ok, bad, bad > expectBad ? ": " : "", bad > expectBad ? firstBad.c_str() : "");
    }

    printf("== native argument counts vs NativeDB\n");
    if (g_argMismatch.empty()) CHECK(true, "every native call pushed the cell count the NativeDB lists");
    for (auto& [nm, pe] : g_argMismatch) CHECK(false, "%s pushed %d cells, NativeDB says %d", nm.c_str(), pe.first, pe.second);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

void addonsTest(int& pass, int& fail, void (*frames)(int), const std::vector<std::string>& logs, const std::vector<std::string>& notes);  // addons_test.cpp
void bodyshapeTest(int& pass, int& fail, void (*frames)(int));  // bodyshape_test.cpp
void simTap(int vk) { tap(vk); }                // for addons_test.cpp
void simType(const char* s) { type(s); }

// ------------------------------------------------------------------ 0.11.0: Remember Options (KEROSENE_SIM_REMEMBER=1, then =2)
// Two runs on one Kerosene folder, as two game sessions. Run 1 switches Remember Options on and sets a few rows: through
// the menu, and one from outside the menu (as a hotkey or another feature would). Run 2 starts on the settings.ini run 1
// left and checks what comes back, and when: a list by its option's text, a dynamic page's rows, never a noSave row.
namespace remember { bool& enabled(); int count(); }
namespace vfuel { bool& infinite(); }
static std::map<std::string, std::string> simRemembered() {
    std::map<std::string, std::string> kv;
    FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r");
    if (!f) return kv;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        const size_t eq = l.find('=');
        if (eq != std::string::npos && l[0] != '#') kv[l.substr(0, eq)] = l.substr(eq + 1);
    }
    fclose(f);
    return kv;
}
static int simRememberedCount() { int n = 0; for (auto& kv : simRemembered()) n += kv.first.rfind("remember.", 0) == 0; return n; }
static bool simCalledWith(const std::string& name, uint64_t a0, uint64_t a1, double since) {
    for (auto& c : g_calls) if (c.name == name && c.t >= since && c.cells.size() >= 2 && c.cells[0] == a0 && (c.cells.back() & 0xFF) == a1) return true;  // the entity first, the switch last
    return false;
}
// ------------------------------------------------------------------ 0.12.1: No Vehicle Ejection (KEROSENE_SIM_EJECTION=1, then =2)
// TRYINGTHINGSYO's #161 (his checks): on a bike as rider or passenger held every frame, given back once when you get off,
// a car left alone, a bicycle by its model, a character switch, Remember Options across a restart, switching it off on
// a bike. Added on merge: Turn Everything Off while riding.
static int ejectionRun(int phase) {
    const char* setter = "SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE";
    const char* key = "remember.player.No Vehicle Ejection";
    printf("== 0.12.1 No Vehicle Ejection (#161), session %d\n", phase);
    W[PLAYER].model = PLAYER_KEY;
    g_pedOk.insert(PLAYER_KEY);
    g_playerVeh = newEnt(1, mkey("sanchez"), 0, 0, 0, 0);
    g_simSeat = true;
    g_simOnBike = true;
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(420);
    tap(VK_F7); frames(10);
    CHECK(open("Player") && open("Health & Abilities") && selectRow("No Ragdoll", 60), "found No Ragdoll");
    tap(VK_DOWN);
    CHECK(selectRow("No Vehicle Ejection", 1), "No Vehicle Ejection directly below No Ragdoll");
    if (phase == 1) {
        CHECK(!countCalls(setter), "off by default");
        tap(VK_RETURN); frames(90);
        CHECK(simRemembered()[key] == "1", "saved in settings.ini");
        const double t = g_simTime + g_simStep;  // countCalls includes the starting timestamp
        frames(20);
        CHECK(countCalls(setter, t) == 20 && simCalledWith(setter, PLAYER, 1, t), "motorcycle driver protected every frame");
        g_simRiderSeat = 0;
        g_simDrivers[g_playerVeh] = newEnt(0, PLAYER_KEY, 0, 0, 0, 0);
        const double passenger = g_simTime + g_simStep;
        frames(10);
        CHECK(countCalls(setter, passenger) == 10 && simCalledWith(setter, PLAYER, 1, passenger), "motorcycle passenger protected");
        CHECK(!countCalls("SET_PED_CAN_RAGDOLL"), "does not need No Ragdoll");
        const uint64_t other = newEnt(0, PLAYER_KEY, 0, 0, 0, 0);
        g_playerPed = other; frames(3);
        CHECK(simCalledWith(setter, PLAYER, 0, t) && simCalledWith(setter, other, 1, t), "switch restores previous rider");
        g_playerPed = PLAYER; frames(3);
        CHECK(simCalledWith(setter, other, 0, t), "switch back restores the other rider");
        g_simOnBike = false; g_playerVeh = 0;
        const double exitTime = g_simTime + g_simStep;
        frames(10);
        CHECK(countCalls(setter, exitTime) == 1 && simCalledWith(setter, PLAYER, 0, exitTime), "voluntary exit resets once");
        g_playerVeh = newEnt(1, mkey("buffalo"), 0, 0, 0, 0);
        frames(3);
        CHECK(countCalls(setter, exitTime) == 1, "car left alone");
        g_playerVeh = newEnt(1, mkey("bmx"), 0, 0, 0, 0);
        const double bicycle = g_simTime + g_simStep;
        frames(10);
        CHECK(countCalls(setter, bicycle) == 10 && simCalledWith(setter, PLAYER, 1, bicycle), "bicycle model fallback without driver seat");
        g_simRiderSeat = -1;
        const double pedalling = g_simTime + g_simStep;
        frames(10);
        CHECK(countCalls(setter, pedalling) == 10 && simCalledWith(setter, PLAYER, 1, pedalling), "bicycle driver protected");
        CHECK(!countCalls("SET_PED_INTO_VEHICLE") && !countCalls("SET_ENTITY_COORDS") &&
              !countCalls("CLEAR_PED_TASKS_IMMEDIATELY") && !countCalls("SET_ENTITY_VELOCITY"), "no reseating, teleport, task or velocity changes");
        // 0.12.1: Turn Everything Off while riding gives the default back at once, and holds nothing after it.
        for (int i = 0; i < 4; ++i) { tap(VK_BACK); frames(2); }
        tap(VK_F7); frames(10);
        CHECK(open("Settings") && selectRow("Turn Everything Off", 80), "Settings > Turn Everything Off");
        const double off = g_simTime;
        tap(VK_RETURN);
        frames(10);
        { int resets = 0; bool heldAfter = false;
          for (auto& k : g_calls) if (k.t >= off && k.name == setter) { if ((k.cells.back() & 0xFF) == 0) ++resets; else if (resets) heldAfter = true; }
          CHECK(resets == 1 && !heldAfter, "Turn Everything Off on a bike: the default back once, nothing held after it (%d)", resets); }
    } else {
        CHECK(simCalledWith(setter, PLAYER, 1, 0), "remembered protection active on restart");
        const double t = g_simTime + g_simStep;
        tap(VK_RETURN); frames(90);
        CHECK(countCalls(setter, t) == 1 && simCalledWith(setter, PLAYER, 0, t), "disabled while mounted restores default once");
        CHECK(!simRemembered().count(key), "default removed from settings.ini");
    }
    CHECK(g_argMismatch.empty(), "native cell counts match NativeDB");
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

static int rememberRun(int phase) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.5f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    auto back = [] { tap(VK_BACK); frames(3); };
    auto flip = [](const char* label) { bool ok = selectRow(label, 60); tap(VK_RETURN); frames(3); return ok; };
    if (phase == 1) {
        printf("== 0.11.0 Remember Options, session 1: on by default, set options\n");
        DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
        frames(60);
        CHECK(remember::enabled() && simRememberedCount() == 0, "on by default (no settings.ini yet), nothing remembered");
        frames(360);
        CHECK(remember::enabled() && simRememberedCount() == 0 && simRemembered().count("remember_options") == 0, "after the start: nothing written while nothing changed (no key needed: on is the default)");
        CHECK(!notedSince("from last time", 0), "nothing restored, so no notification");
        tap(VK_F7); frames(10);
        CHECK(open("Player") && flip("God Mode"), "Player > God Mode on");
        CHECK(open("Movement") && selectRow("Run Speed", 60), "Player > Movement > Run Speed found");
        tap(VK_RIGHT); tap(VK_RIGHT); frames(3);
        CHECK(flip("Freeze Player"), "Freeze Player on (never remembered)");
        back(); back();
        CHECK(open("Spawner") && open("Vehicle Spawner") && selectRow("Placement", 60), "Spawner > Vehicle Spawner > Placement found (a dynamic page)");
        tap(VK_RIGHT); frames(3);
        back();
        tap(VK_F7); frames(10);
        vfuel::infinite() = true;  // changed outside the menu (a hotkey, another feature): found by the poll (every 3 s, 0.11.1)
        frames(210);
        auto kv = simRemembered();
        CHECK(kv["remember.player.God Mode"] == "1", "God Mode remembered (%s)", kv["remember.player.God Mode"].c_str());
        CHECK(kv["remember.player.Run Speed"] == "1.5000", "Run Speed remembered as 1.5x (%s)", kv["remember.player.Run Speed"].c_str());
        CHECK(kv.count("remember.player.Freeze Player") == 0, "Freeze Player not remembered");
        CHECK(kv["remember.vehicle_spawner.Placement"] == "1|On the Road", "a list keeps its option's text (%s)", kv["remember.vehicle_spawner.Placement"].c_str());
        CHECK(kv["remember.vehicle_options.Infinite Fuel"] == "1", "a value changed outside the menu is remembered too (%s)", kv["remember.vehicle_options.Infinite Fuel"].c_str());
        CHECK(simRememberedCount() == 4, "only what differs from the defaults is stored: %d rows", simRememberedCount());
        CHECK(kv.count("menu_x") && kv.count("menu_key"), "the menu's own settings are kept beside them");
        FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char first[128] = {0}; if (f) { fgets(first, sizeof first, f); fclose(f); }
        CHECK(std::string(first).rfind("# Kerosene settings", 0) == 0, "settings.ini keeps its header");
        // The next session's list has the option at another place: it must still be found by its text.
        std::string all; f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char line[2048];
        while (f && fgets(line, sizeof line, f)) { std::string l(line); if (l.rfind("remember.vehicle_spawner.Placement=", 0) == 0) l = "remember.vehicle_spawner.Placement=0|On the Road\n"; all += l; }
        if (f) fclose(f);
        f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "w"); fputs(all.c_str(), f); fclose(f);
    } else if (phase == 3) {
        printf("== 0.11.0 Remember Options, session 3: switched off last time\n");
        DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
        frames(420);
        CHECK(!remember::enabled(), "still off after a restart");
        CHECK(!notedSince("from last time", 0) && simRemembered()["remember_options"] == "0", "nothing restored, and it stays off");
        tap(VK_F7); frames(10);
        CHECK(open("Player") && flip("God Mode"), "God Mode on while it's off");
        frames(90);
        CHECK(simRememberedCount() == 0, "not remembered while it's off");
    } else {
        printf("== 0.11.0 Remember Options, session 2: what comes back\n");
        DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
        frames(60);
        CHECK(remember::enabled() && remember::count() == 4, "on, 4 remembered options read (%d)", remember::count());
        CHECK(!vfuel::infinite() && countCalls("SET_ENTITY_INVINCIBLE") == 0, "nothing restored in the first second: it waits for the player to be in control");
        const double t0 = g_simTime;
        frames(360);
        CHECK(notedSince("Restored 4 options from last time (Settings > Remember Options)", 0), "4 options restored, notified with where to change it");
        { int logged = 0; for (auto& l : g_logs) logged += l.find("remember: player.God Mode = 1") != std::string::npos; CHECK(logged == 1, "each restored option is logged"); }
        CHECK(simCalledWith("SET_ENTITY_INVINCIBLE", PLAYER, 1, t0), "God Mode is on again (its change code ran)");
        CHECK(vfuel::infinite(), "Infinite Fuel is on again");
        CHECK(!simCalledWith("FREEZE_ENTITY_POSITION", PLAYER, 1, 0), "Freeze Player didn't come back");
        frames(90);
        auto kv = simRemembered();
        CHECK(kv["remember.vehicle_spawner.Placement"] == "1|On the Road", "the list option was found by its text, not its old index (%s)", kv["remember.vehicle_spawner.Placement"].c_str());
        CHECK(kv["remember.player.Run Speed"] == "1.5000", "Run Speed still 1.5x");
        tap(VK_F7); frames(10);
        CHECK(open("Player") && flip("God Mode"), "God Mode switched off in the menu");
        back();
        frames(90);
        kv = simRemembered();
        CHECK(kv.count("remember.player.God Mode") == 0 && simRememberedCount() == 3, "back at its default, it leaves settings.ini (%d left)", simRememberedCount());
        CHECK(open("Settings") && selectRow("Forget Remembered Options", 60), "Settings > Forget Remembered Options found");
        tap(VK_RETURN); frames(90);
        kv = simRemembered();
        CHECK(simRememberedCount() == 0 && remember::count() == 0 && kv["remember_options"] == "1", "forgotten: nothing remembered, still on");
        CHECK(vfuel::infinite(), "what's on now stays on until the game closes");
        CHECK(flip("Remember Options"), "Remember Options switched off");
        frames(10);
        CHECK(!remember::enabled() && simRemembered()["remember_options"] == "0", "off is kept in settings.ini (remember_options=0)");
        back(); tap(VK_F7); frames(10);
        vfuel::infinite() = false; frames(90);
        vfuel::infinite() = true; frames(90);
        CHECK(simRememberedCount() == 0, "a row set back to what it was when forgotten isn't stored");
    }
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.11.0: Heat (KEROSENE_SIM_HEAT=1)
// Fake police records in memory, laid out as #62 found them in game (research/heat/NOTES.md), searched by heat.cpp
// through the test memory it's handed. Clear Identification, the icon switches (at once, no new search), a record whose
// heat ended (never written again), Clear Heat, no heat, and the page left out of Remember Options.
namespace heat { void setTestMemory(const void* p, size_t n); bool* outfitIcon(); bool* faceIcon(); bool* carIcon(); std::string levelText(); }
static uint32_t& simAt(uint8_t* rec, size_t off) { return *reinterpret_cast<uint32_t*>(rec + off); }
static void simRecord(uint8_t* r, bool car) {
    memset(r, 0, 0xE0);
    simAt(r, 0x00) = 1; simAt(r, 0x04) = 1;                        // head: a count, then 1
    simAt(r, 0x10) = 0xAE3D0233; simAt(r, 0x14) = 0xBD527351;      // hair, face
    simAt(r, 0x18) = 0xC8C19DB6; simAt(r, 0x20) = 0x4ACC38EE;      // cap, aviators
    simAt(r, 0x30) = 0x2A7DE5DD; simAt(r, 0x38) = 0xD7476291;      // shirt, trousers
    simAt(r, 0x3C) = 0xA00FC1E4;                                   // weapon group (not touched)
    if (car) { simAt(r, 0x70) = 0xB2380F78; simAt(r, 0x74) = 0x01A1AE9A; }
    simAt(r, 0xC0) = 6; simAt(r, 0xC4) = 6;                        // a count, and a second one up to it (6 / 6 in the heat)
    simAt(r, 0xD0) = 0x79899614; simAt(r, 0xD4) = 0x6B1418B5;      // heat tier 3, and its tag
}
static int heatRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.5f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    printf("== 0.11.0 Heat: the police records in memory\n");
    const size_t kSize = 1 << 20;
    uint8_t* mem = static_cast<uint8_t*>(aligned_alloc(4096, kSize));
    memset(mem, 0, kSize);
    heat::setTestMemory(mem, kSize);
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto flip = [](const char* label) { bool ok = selectRow(label, 40); tap(VK_RETURN); frames(3); return ok; };
    tap(VK_F7); frames(10);
    CHECK(open("Player") && open("Wanted Level") && open("Heat"), "Player > Wanted Level > Heat");
    CHECK(heat::levelText() == "-", "Heat Level: - before any option");

    size_t n0 = g_notes.size();
    CHECK(flip("Clear Heat"), "Clear Heat with no heat");
    frames(30);
    CHECK(notedSince("No heat to clear", n0), "no heat: says so");
    n0 = g_notes.size();
    CHECK(flip("Clothing Icon"), "Clothing Icon off with no heat");
    frames(30);
    CHECK(notedSince("No heat: the icons only show while the police are searching", n0) && *heat::outfitIcon(), "no heat: says so, and the switch is back on");

    // Two records of one heat (one seen in a car), and two look-alikes that aren't records.
    uint8_t* a = mem + 0x1000; uint8_t* b = mem + 0x40000; uint8_t* d1 = mem + 0x80000; uint8_t* d2 = mem + 0x90000;
    simRecord(a, true); simRecord(b, false); simAt(b, 0xC4) = 1;     // b: 6 / 1, as while the stars are still on (#113)
    simRecord(d1, false); simAt(d1, 0x04) = 7;                     // wrong head
    simRecord(d2, false); simAt(d2, 0xC4) = 7;                     // the second count above the first
    n0 = g_notes.size();
    CHECK(flip("Clear Identification"), "Clear Identification");
    frames(30);
    CHECK(notedSince("Clothing icon off, appearance icon off, vehicle icon off (2 police records)", n0), "found the 2 records, not the look-alikes");
    CHECK(simAt(a, 0x10) == 0 && simAt(a, 0x20) == 0 && simAt(a, 0x30) == 0 && simAt(a, 0x38) == 0 && simAt(a, 0x70) == 0 && simAt(a, 0x74) == 0 &&
          simAt(b, 0x10) == 0 && simAt(b, 0x38) == 0, "appearance, clothing and vehicle erased in both");
    CHECK(simAt(a, 0x3C) == 0xA00FC1E4 && simAt(a, 0xD0) == 0x79899614 && simAt(d1, 0x30) == 0x2A7DE5DD && simAt(d2, 0x30) == 0x2A7DE5DD,
          "the weapon group, the tier and the look-alikes untouched");
    CHECK(!*heat::outfitIcon() && !*heat::faceIcon() && !*heat::carIcon() && heat::levelText() == "3", "the switches are off, Heat Level 3");

    const size_t jobs0 = g_logs.size();
    n0 = g_notes.size();
    CHECK(flip("Clothing Icon"), "Clothing Icon back on");
    CHECK(simAt(a, 0x30) == 0x2A7DE5DD && simAt(a, 0x38) == 0xD7476291 && simAt(b, 0x30) == 0x2A7DE5DD && simAt(a, 0x10) == 0,
          "the clothing is written back at once (the appearance stays erased)");
    { int searches = 0; for (size_t i = jobs0; i < g_logs.size(); ++i) searches += g_logs[i].find("heat: searched") != std::string::npos;
      CHECK(searches == 0 && notedSince("Clothing icon on, appearance icon off, vehicle icon off (2 police records)", n0), "no new search: the records were known"); }

    // Record b's heat ends and the game reuses its memory: switching an icon on must not write there.
    simAt(b, 0xD0) = 0; simAt(b, 0x10) = 0;
    CHECK(flip("Appearance Icon"), "Appearance Icon back on after one record's heat ended");
    CHECK(simAt(a, 0x10) == 0xAE3D0233 && simAt(a, 0x20) == 0x4ACC38EE, "written back in the record that still has a heat");
    CHECK(simAt(b, 0x10) == 0 && simAt(b, 0x14) == 0, "never written in the one whose heat ended (its memory may be reused)");

    n0 = g_notes.size();
    CHECK(flip("Clear Heat"), "Clear Heat");
    frames(30);
    CHECK(simAt(a, 0xD0) == 0 && notedSince("Heat cleared (1 police record, heat level 3)", n0), "the tier set to 0: heat cleared");
    CHECK(heat::levelText() == "-" && *heat::outfitIcon() && *heat::faceIcon() && *heat::carIcon(), "Heat Level - again, every switch back on");
    CHECK(simAt(a, 0x70) == 0, "the vehicle stays erased (its heat is over: nothing to give back)");

    // A new heat: one flip finds it again; a second flip right after it is applied too.
    simRecord(a, true);
    n0 = g_notes.size();
    selectRow("Vehicle Icon", 40); tap(VK_RETURN);               // starts the search
    selectRow("Clothing Icon", 40); tap(VK_RETURN);              // and another one
    frames(30);
    CHECK(simAt(a, 0x70) == 0 && simAt(a, 0x30) == 0 && simAt(a, 0x10) == 0xAE3D0233, "both flips applied: vehicle and clothing erased, appearance kept");
    CHECK(!*heat::carIcon() && !*heat::outfitIcon() && *heat::faceIcon(), "and the switches say so");
    frames(120);
    { auto kv = simRemembered(); int heatKeys = 0; for (auto& k : kv) heatKeys += k.first.rfind("remember.heat.", 0) == 0;
      CHECK(heatKeys == 0, "the Heat page isn't remembered (Remember Options)"); }

    // 0.12.1 (Syarx's #85): Clear Wanted Level ends the chase and the heat in one press, so the police don't come back.
    printf("== 0.12.1 Clear Wanted Level: the stars and the heat (#85)\n");
    g_simWanted = true;
    tap(VK_BACK); frames(5);
    CHECK(selectRow("Clear Wanted Level", 40), "Player > Wanted Level > Clear Wanted Level");
    auto press = [] { selectRow("Clear Wanted Level", 40); tap(VK_RETURN); frames(3); };
    // a chase at 4 stars with its heat: a plain clear comes back, the press doesn't
    simRecord(a, true);
    g_wLevel = g_wCrime = 4; g_wMax = 5;
    n0 = g_notes.size();
    press(); frames(360);
    CHECK(g_wLevel == 0 && g_wCrime == 0 && simAt(a, 0xD0) == 0 && notedSince("Wanted level and heat cleared (1 police record, heat level 3)", n0),
          "a 4-star chase: the stars held at 0 until the police dropped the crime, the heat cleared, one notification (stars %d, crime %d)", g_wLevel, g_wCrime);
    frames(300);
    { int lv = 0; for (int i = 0; i < 3; ++i) { frames(20); lv = std::max(lv, g_wLevel); }
      CHECK(lv == 0 && g_wMax == 5 && !g_wDisabled, "5 s later: still 0 stars, the 5-star cap back and the wanted level working again (cap %d)", g_wMax); }
    CHECK(simAt(a, 0x30) == 0x2A7DE5DD && simAt(a, 0x10) == 0xAE3D0233, "the description isn't touched (only the heat level)");
    // stars and no heat; then nothing at all
    g_wLevel = 2; g_wCrime = 0;
    n0 = g_notes.size();
    press(); frames(420);
    CHECK(g_wLevel == 0 && notedSince("Wanted level cleared", n0) && !notedSince("heat cleared", n0), "2 stars, no heat: \"Wanted level cleared\"");
    n0 = g_notes.size();
    press(); frames(360);
    CHECK(notedSince("No wanted level or heat to clear", n0), "nothing to clear: says so");
    // heat only (the stars already gone): the heat is cleared
    simRecord(a, false);
    n0 = g_notes.size();
    press(); frames(360);
    CHECK(simAt(a, 0xD0) == 0 && notedSince("Heat cleared (1 police record, heat level 3)", n0) && !notedSince("Wanted level", n0),
          "heat with no stars left: the heat goes, in the Heat page's words");
    // 6 stars: the 5-star cap comes back
    g_wMax = 6; g_wLevel = 6; g_wCrime = 6;
    press(); frames(420);
    CHECK(g_wLevel == 0 && g_wMax == 5, "6 stars: cleared, and the cap is 5 again (cap %d)", g_wMax);
    // police that never drop the crime: held twice, then said, and the cap still goes back
    g_wLevel = g_wCrime = 3; g_wStubborn = true;
    n0 = g_notes.size();
    press(); frames(480);
    CHECK(notedSince("The stars came back at 3", n0) && g_wMax == 5 && !g_wDisabled, "a crime the police keep: said, never claimed cleared; the cap back (cap %d)", g_wMax);
    g_wStubborn = false; g_wCrime = 0;
    // Turn Everything Off during the hold: the cap goes back at once
    g_wLevel = g_wCrime = 2;
    press(); frames(15);
    CHECK(g_wMax == 0, "during the hold the cap is 0");
    player::reset(); frames(1);
    CHECK(g_wMax == 5 && !g_wDisabled, "Turn Everything Off mid-hold: the cap is 5 again at once (cap %d)", g_wMax);
    frames(420);
    CHECK(g_wMax == 5, "and the press finishing afterwards leaves it at 5");
    g_simWanted = false;
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.11.0: Fast Health Regeneration, Armour Vest (KEROSENE_SIM_HEALTH=1)
// Health and the vitals kept per ped (above). Regeneration: waits after a hit, then 1/25 of max health a half second,
// never while dead, stops at max. Armour Vest: wearing one already (a refill), the vest going on (a wait, then a fill),
// and no vest at all (it says so after 15 s). Every native's cell count is checked at the end, as in the main run.
static float& simVital(uint64_t e, int i) { return g_vital[{e, i}]; }
static float& simVitalMax(uint64_t e, int i) { return g_vitalMax[{e, i}]; }
static int healthRun() {
    g_healthModel = true;
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.5f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    printf("== 0.11.0 Fast Health Regeneration and Armour Vest\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto flip = [](const char* label) { bool ok = selectRow(label, 60); tap(VK_RETURN); frames(3); return ok; };
    tap(VK_F7); frames(10);
    CHECK(open("Player") && open("Health & Abilities"), "Player > Health & Abilities");
    g_hp[PLAYER] = 200;
    CHECK(flip("Fast Health Regeneration"), "Fast Health Regeneration on");
    frames(30);
    g_hp[PLAYER] = 100;                                            // hit
    frames(60);                                                    // 1 s: still within the 1.5 s wait
    CHECK(g_hp[PLAYER] == 100, "waits after a hit (health %d after 1 s)", g_hp[PLAYER]);
    frames(90);                                                    // 2.5 s after the hit
    CHECK(g_hp[PLAYER] > 100 && g_hp[PLAYER] < 200, "then refills step by step (%d after 2.5 s)", g_hp[PLAYER]);
    frames(60 * 15);
    CHECK(g_hp[PLAYER] == 200, "full again, and no further (%d)", g_hp[PLAYER]);
    { int sets = countCalls("SET_ENTITY_HEALTH", g_simTime - 3.0); CHECK(sets == 0, "nothing written at full health (%d writes in 3 s)", sets); }
    g_hp[PLAYER] = 0; frames(120);
    CHECK(g_hp[PLAYER] == 0, "never brings back the dead (health %d)", g_hp[PLAYER]);
    g_hp[PLAYER] = 150;
    CHECK(flip("Fast Health Regeneration"), "Fast Health Regeneration off");
    frames(240);
    CHECK(g_hp[PLAYER] == 150, "off: health left alone (%d)", g_hp[PLAYER]);

    // Armour Vest, step 1: the armour profile alone gives armour (any ped): on at once, no vest worn.
    size_t n0 = g_notes.size();
    g_simProfileArmour = true;
    CHECK(flip("Armour Vest"), "Armour Vest, the profile giving armour");
    frames(30);
    CHECK(simVital(PLAYER, 1) == 100.f && notedSince("Armour on: 100 / 100", n0) && !notedSince("Wardrobe", n0) && !notedSince("Dressing", n0),
          "armour on within half a second, filled, no vest worn (%.0f)", simVital(PLAYER, 1));
    { int logged = 0; for (auto& l : g_logs) logged += l.find("armour: the profile gave armour, vitals 0:") != std::string::npos; CHECK(logged == 1, "the vitals are logged"); }
    simVital(PLAYER, 1) = 30.f;
    n0 = g_notes.size();
    CHECK(flip("Armour Vest"), "Armour Vest while armoured");
    CHECK(simVital(PLAYER, 1) == 100.f && notedSince("Armour refilled: 100 / 100", n0), "refilled at once");
    // Step 2 for a character who isn't Jason or Lucia (no wardrobe): never "Jason or Lucia only" (0.11.0's first build said
    // that to Jason too); the vest goes on their live look, and once the game gives armour it's filled.
    g_simProfileArmour = false; simVitalMax(PLAYER, 1) = 0.f; simVital(PLAYER, 1) = 0.f;
    n0 = g_notes.size();
    CHECK(flip("Armour Vest"), "Armour Vest, the profile not enough, not Jason or Lucia");
    frames(90);
    CHECK(!notedSince("Jason or Lucia only", n0) && !notedSince("no wardrobe", n0), "no \"Jason or Lucia only\": a vest is tried on whoever you are");
    { int tried = 0; for (size_t i = 0; i < g_logs.size(); ++i) tried += g_logs[i].find("armour: after the profile") != std::string::npos; CHECK(tried == 1, "the vest step ran after the profile"); }
    simVitalMax(PLAYER, 1) = 100.f; simVitalMax(PLAYER, 0) = 50.f;
    frames(30);
    CHECK(simVital(PLAYER, 1) == 100.f && simVital(PLAYER, 0) == 50.f && notedSince("Armour on: 100 / 100", n0), "the vest gave armour: filled (%.0f)", simVital(PLAYER, 1));
    // No armour at all: after 15 s it says so, with the vitals in the log.
    simVitalMax(PLAYER, 1) = 0.f; simVital(PLAYER, 1) = 0.f;
    n0 = g_notes.size();
    CHECK(flip("Armour Vest"), "Armour Vest, nothing giving armour");
    frames(60 * 17);
    CHECK(notedSince("No armour: the vest didn't give any within 15 s", n0), "says so after 15 s");
    { int logged = 0; for (auto& l : g_logs) logged += l.find("armour: no armour after the vest, vitals") != std::string::npos; CHECK(logged == 1, "and logs the vitals"); }
    printf("== native argument counts vs NativeDB\n");
    CHECK(g_argMismatch.empty(), "every native call pushed the cell count the NativeDB lists");
    for (auto& [name, pe] : g_argMismatch) printf("    %s: pushed %d, expected %d\n", name.c_str(), pe.first, pe.second);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.11.0: Super Jump (KEROSENE_SIM_JUMP=1)
// The game's own jump, shaped: the take-off speed for the height asked (and 45 degrees forward), the push in flight,
// protection from the take-off to a second after landing, the high landing put on its feet. And what #67 left out: a
// jump ends when Noclip takes over mid-air, a bounce after the touchdown pushes nothing, a jump right after a landing is
// a super jump too, and nothing at all while it's off.
static int jumpRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    printf("== 0.11.0 Super Jump\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto mine = [](const char* name, double t) {
        int k = 0;
        for (auto& c : g_calls) if (c.t >= t && c.name == name && !c.cells.empty() && c.cells[0] == PLAYER) ++k;
        return k; };
    auto firstVel = [](double t, float* x, float* y, float* z) {  // the first velocity set on the player since t
        for (auto& k : g_calls) if (k.t >= t && k.name == "SET_ENTITY_VELOCITY" && k.cells[0] == PLAYER) {
            *x = fcell(k.cells[2]); *y = fcell(k.cells[2], 1); *z = fcell(k.cells[3]); return true; }
        return false; };
    Ent& me = W[PLAYER];
    // A jump: IS_PED_JUMPING on the ground, then in the air (up to `top`, back to `land`), then a couple of frames landed.
    auto jump = [&](float top, float land, int airFrames) {
        g_simJumping = true; frame();
        g_simInAir = true;
        for (int i = 0; i < airFrames; ++i) { me.z = land + (top - land) * (i < airFrames / 2 ? float(i) / (airFrames / 2) : float(airFrames - i) / (airFrames / 2)); frame(); }
        me.z = land; g_simInAir = false; frame(); g_simJumping = false; frames(2); };

    tap(VK_F7); frames(10);
    CHECK(open("Player") && open("Movement"), "Player > Movement");
    double t = g_simTime;
    jump(31.f, 30.f, 40);
    CHECK(mine("SET_ENTITY_VELOCITY", t) == 0 && mine("APPLY_FORCE_TO_ENTITY", t) == 0, "off: a jump is left to the game");
    CHECK(selectRow("Super Jump", 60), "Super Jump row");
    tap(VK_RETURN); frames(3);
    CHECK(selectRow("Jump Height", 10), "Jump Height row");
    for (int i = 0; i < 5; ++i) tap(VK_RIGHT);                     // 5 m -> 10 m
    frames(3);

    t = g_simTime;
    jump(40.f, 30.f, 120);
    { float x = 0, y = 0, z = 0; const bool got = firstVel(t, &x, &y, &z); const float want = std::sqrt(2.f * 9.81f * 10.f);
      CHECK(got && std::fabs(z - want) < 0.05f, "take-off: %.1f m/s up for 10 m (sqrt(2 g h) = %.1f)", z, want); }
    CHECK(simCalledWith("SET_ENTITY_INVINCIBLE", PLAYER, 1, t), "can't be hurt from the take-off");
    { int pushes = mine("APPLY_FORCE_TO_ENTITY", t); CHECK(pushes > 30, "the flight is pushed every frame (%d pushes)", pushes); }
    CHECK(mine("CLEAR_PED_TASKS_IMMEDIATELY", t) == 1, "landed from 10 m up: on its feet (the high-fall tasks cleared once)");
    double tb = g_simTime; g_simInAir = true; frames(6); g_simInAir = false; frame();
    CHECK(mine("APPLY_FORCE_TO_ENTITY", tb) == 0, "a bounce after the touchdown: no push");
    CHECK(!simCalledWith("SET_ENTITY_INVINCIBLE", PLAYER, 0, tb), "and still protected");
    frames(70);
    CHECK(simCalledWith("SET_ENTITY_INVINCIBLE", PLAYER, 0, tb), "a second on the ground: protection off again (God Mode is off)");

    // Jumping again right after a landing (inside its protected second): a new super jump, not a plain one.
    jump(40.f, 30.f, 120);
    frames(10);
    double t2 = g_simTime;
    jump(40.f, 30.f, 120);
    { float x = 0, y = 0, z = 0; const bool got = firstVel(t2, &x, &y, &z);
      CHECK(got && z > 13.f, "a jump 0.2 s after landing is a super jump too (%.1f m/s up)", z); }
    frames(70);

    // Noclip mid-air: the jump ends at once, nothing pushes after it.
    t = g_simTime;
    g_simJumping = true; frame(); g_simInAir = true; me.z = 32.f; frames(20);
    CHECK(mine("APPLY_FORCE_TO_ENTITY", t) > 0, "a jump, in the air");
    CHECK(selectRow("Noclip", 60), "Noclip row");
    tap(VK_RETURN); frames(3);
    double tn = g_simTime; frames(30);
    CHECK(mine("APPLY_FORCE_TO_ENTITY", tn) == 0, "Noclip on mid-air: the jump stops pushing");
    g_simInAir = false; g_simJumping = false; me.z = 30.f;
    selectRow("Noclip", 60); tap(VK_RETURN); frames(70);

    // Jump Forward: as fast forward as up, the way you face.
    CHECK(selectRow("Jump Forward", 60), "Jump Forward row");
    tap(VK_RETURN); frames(3);
    t = g_simTime;
    jump(40.f, 30.f, 120);
    { float x = 0, y = 0, z = 0; const bool got = firstVel(t, &x, &y, &z);
      CHECK(got && std::fabs(std::hypot(x, y) - z) < 0.05f && z > 13.f, "Jump Forward: %.1f m/s along the ground, %.1f up (45 degrees)", std::hypot(x, y), z); }
    frames(70);
    selectRow("Jump Forward", 60); tap(VK_RETURN); frames(3);

    // 0.12.1, Explosive Landing (Gamen0ut's #138): a blast at your feet on a super jump's landing, bigger with the Jump
    // Height, a ring of them from 8 m; never for a hop, never twice for one landing, and at your feet under a roof.
    struct Boom { float x, y, z, size, shake; int audible; };
    auto booms = [](double since) {
        std::vector<Boom> v;
        for (auto& k : g_calls) if (k.t >= since && k.name == "ADD_EXPLOSION" && k.cells.size() >= 7)
            v.push_back({fcell(k.cells[0]), fcell(k.cells[0], 1), fcell(k.cells[1]), fcell(k.cells[3]), fcell(k.cells[6]), int(k.cells[4] & 0xFF)});
        return v; };
    CHECK(booms(0).empty(), "Explosive Landing off: no blast on any landing so far");
    CHECK(selectRow("Explosive Landing", 60), "Explosive Landing row (under Jump Forward)");
    tap(VK_RETURN); frames(3);
    g_simGround = 29.f;  // the ground under your feet (you stand at 30)
    t = g_simTime;
    jump(40.f, 30.f, 120);
    frames(10);
    { const std::vector<Boom> b = booms(t);
      CHECK(b.size() == 5, "10 m: the blast and a ring of 4 around it (%zu)", b.size());
      CHECK(!b.empty() && std::fabs(b[0].x - me.x) < 0.01f && std::fabs(b[0].y - me.y) < 0.01f && std::fabs(b[0].z - 29.f) < 0.01f &&
            std::fabs(b[0].size - 1.5f) < 0.01f && b[0].audible == 1 && std::fabs(b[0].shake - 1.f) < 0.01f,
            "the main blast: at your feet, size 1.5, heard, a camera shake (%.1f %.1f %.1f, %.2f)", b.empty() ? 0.f : b[0].x, b.empty() ? 0.f : b[0].y,
            b.empty() ? 0.f : b[0].z, b.empty() ? 0.f : b[0].size);
      bool ring = b.size() == 5;
      for (size_t i = 1; i < b.size(); ++i)
          ring = ring && std::fabs(std::hypot(b[i].x - me.x, b[i].y - me.y) - 2.7f) < 0.05f && std::fabs(b[i].z - 29.f) < 0.01f &&
                 std::fabs(b[i].size - 0.9f) < 0.01f && b[i].audible == 0 && b[i].shake == 0.f;
      CHECK(ring, "the ring: 2.7 m out on the ground, 60%% the size, silent, no shake"); }
    CHECK(simCalledWith("SET_ENTITY_INVINCIBLE", PLAYER, 1, t) && !simCalledWith("SET_ENTITY_INVINCIBLE", PLAYER, 0, t),
          "you're protected through the blast (the jump's protection still on)");
    t = g_simTime;
    g_simInAir = true; frames(6); g_simInAir = false; frames(70);
    CHECK(booms(t).empty(), "a bounce after it, and the rest of the landing: no second blast");
    t = g_simTime;
    jump(31.f, 30.f, 40);
    frames(70);
    CHECK(booms(t).empty(), "a hop that comes down less than 1.5 m: no blast");
    // Under a roof: the game's ground (looked for from 1 km up) is the roof 15 m over you. #138 set the blast off up there.
    g_simGround = 45.f;
    t = g_simTime;
    jump(40.f, 30.f, 120);
    frames(70);
    { const std::vector<Boom> b = booms(t); bool feet = b.size() == 5;
      for (const Boom& x : b) feet = feet && std::fabs(x.z - 29.f) < 0.01f;
      CHECK(feet, "under a roof: every blast at your feet's height, none on the roof (%zu, main at %.1f)", b.size(), b.empty() ? 0.f : b[0].z); }
    g_simGround = 29.f;
    CHECK(selectRow("Jump Height", 60), "Jump Height row");
    for (int i = 0; i < 20; ++i) tap(VK_RIGHT);  // 10 m -> 30 m
    frames(3);
    t = g_simTime;
    jump(60.f, 30.f, 160);
    frames(70);
    { const std::vector<Boom> b = booms(t);
      CHECK(b.size() == 7 && std::fabs(b[0].size - 3.5f) < 0.01f && std::fabs(b[0].shake - 2.f) < 0.01f &&
            std::fabs(std::hypot(b[1].x - me.x, b[1].y - me.y) - 5.1f) < 0.05f,
            "30 m: a size 3.5 blast and a ring of 6 at 5.1 m (%zu)", b.size()); }
    CHECK(selectRow("Explosive Landing", 60), "Explosive Landing row");
    tap(VK_RETURN); frames(3);
    t = g_simTime;
    jump(60.f, 30.f, 160);
    frames(70);
    CHECK(booms(t).empty(), "Explosive Landing off again: a super jump lands quietly");
    g_simGround = NAN;
    CHECK(selectRow("Super Jump", 60), "Super Jump row again");
    tap(VK_RETURN); frames(3);
    t = g_simTime;
    jump(31.f, 30.f, 40);
    CHECK(mine("SET_ENTITY_VELOCITY", t) == 0 && mine("APPLY_FORCE_TO_ENTITY", t) == 0, "off again: a jump is the game's");
    printf("== native argument counts vs NativeDB\n");
    CHECK(g_argMismatch.empty(), "every native call pushed the cell count the NativeDB lists");
    for (auto& [name, pe] : g_argMismatch) printf("    %s: pushed %d, expected %d\n", name.c_str(), pe.first, pe.second);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.12.1: Remove All Ammo through the ammo records (KEROSENE_SIM_AMMO=1)
// Gamen0ut's #120 (#115): the game's weapon pool and ammo records, laid out as research/ammo/NOTES.md found them, in test
// memory: a stray pistol-class object of an NPC's first (#120's search stopped at it), then the pool: your rifle (the
// other class), pistol, a grenade, a record that doesn't look like ammo, an NPC's pistol, a gap, your SMG.
namespace ammo { void setTestMemory(const std::vector<std::pair<const void*, size_t>>& parts); }
static int ammoRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    printf("== 0.12.1 Remove All Ammo (#120)\n");
    constexpr size_t kImg = 0x0B06D000, kStr = 0x11D0, kHeap = 0x80000;
    uint8_t* img = static_cast<uint8_t*>(calloc(1, kImg));
    uint8_t* heap = static_cast<uint8_t*>(calloc(1, kHeap));
    const uint64_t base = uint64_t(img), clsA = base + 0x065FB960, clsB = base + 0x06650250, me = 0x2000036B1C8E0Cull, npc = 0x2000036B1D000Cull;
    auto q = [](uint8_t* at, uint64_t v) { memcpy(at, &v, 8); };
    auto d = [](uint8_t* at, uint32_t v) { memcpy(at, &v, 4); };
    q(img + 0x065FB960, base + 0x1000); q(img + 0x06650250, base + 0x2000); q(img + 0x0AB56E38, me);
    uint8_t* owners = heap + 0x70000;  // owner components: owner - 0x70 holds the entity
    q(owners + 0x100 - 0x70, me); q(owners + 0x300 - 0x70, npc);
    uint8_t* recs = heap + 0x60000;
    int nrec = 0;
    auto rec = [&](uint32_t size, uint32_t mag, uint32_t total) {  // a record: rec-0xC size, rec-4 magazine, rec total
        uint8_t* r = recs + 0x40 + 0x40 * nrec++;
        d(r - 0xC, size); d(r - 4, mag); d(r, total);
        return r; };
    auto obj = [&](uint8_t* o, uint64_t cls, uint32_t hash, uint8_t* r, bool mine) {
        q(o, cls); d(o + 0xE90, hash); q(o + 0x11A8, uint64_t(r) - 0x10); q(o + 0x11C8, uint64_t(owners + (mine ? 0x100 : 0x300)));
        d(o + 0x1198, 0x00010001); };
    const uint32_t rifle = 0x298D4E30, pistol = 0x362C337E, gren = 0x93E220BD, smg = 0x2BE6766B, odd = 0x11111111, shotgun = 0x1D073A89;
    for (uint32_t w : {rifle, pistol, gren, smg, odd, shotgun}) g_weaponOk.insert(w);
    g_simWeaponGroup[gren] = joaat("GROUP_THROWN");
    g_simMaxAmmo[rifle] = 300; g_simMaxAmmo[pistol] = 100; g_simMaxAmmo[smg] = 200; g_simMaxAmmo[shotgun] = 60;
    uint8_t* stray = heap + 0x1000;          // an NPC's pistol on its own, lower than the pool: found first
    uint8_t* rStray = rec(15, 15, 100);
    obj(stray, clsA, pistol, rStray, false);
    uint8_t* pool = heap + 0x20000;          // 16-byte aligned, off the stray's stride
    uint8_t* rRifle = rec(30, 25, 295), *rPistol = rec(15, 12, 97), *rGren = rec(1, 1, 5), *rOdd = rec(10, 12, 5),
           *rNpc = rec(15, 15, 100), *rSmg = rec(20, 20, 200), *rShot = rec(8, 8, 60);
    obj(pool + 0 * kStr, clsB, rifle, rRifle, true);
    obj(pool + 1 * kStr, clsA, pistol, rPistol, true);
    obj(pool + 2 * kStr, clsB, gren, rGren, true);
    obj(pool + 3 * kStr, clsA, odd, rOdd, true);
    obj(pool + 4 * kStr, clsA, pistol, rNpc, false);
    obj(pool + 8 * kStr, clsB, smg, rSmg, true);  // 5 to 7 unused: the walk goes on over gaps
    ammo::setTestMemory({{img, kImg}, {heap, kHeap}});
    auto get = [](uint8_t* r) { uint32_t s, m, t; memcpy(&s, r - 0xC, 4); memcpy(&m, r - 4, 4); memcpy(&t, r, 4); char b[48]; snprintf(b, sizeof b, "%u %u/%u", s, m, t); return std::string(b); };
    auto poolAt = [](const void* p) { char b[64]; snprintf(b, sizeof b, "weapon pool at %p", p); return std::string(b); };
    auto logs = [](const char* text) { int n = 0; for (auto& l : g_logs) n += l.find(text) != std::string::npos; return n; };
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    tap(VK_F7); frames(10);
    CHECK(open("Weapons") && open("Ammo"), "Weapons > Ammo");
    auto press = [](const char* label) { const bool ok = selectRow(label, 40); tap(VK_RETURN); frames(3); return ok; };
    // Refill before any Remove: the natives only, no search, no record touched.
    size_t n0 = g_notes.size();
    CHECK(press("Refill All Ammo"), "Refill All Ammo row");
    frames(30);
    CHECK(get(rRifle) == "30 25/295" && logs("ammo: weapon pool") == 0 && !notedSince("looking for your weapons", n0),
          "Refill before any Remove: no search, no record written (rifle %s)", get(rRifle).c_str());
    // Infinite Ammo and No Reload on: Remove turns them off.
    CHECK(press("Infinite Ammo") && press("No Reload"), "Infinite Ammo and No Reload on");
    n0 = g_notes.size();
    CHECK(press("Remove All Ammo"), "Remove All Ammo row");
    const double tOff = g_simTime;
    frames(120);
    CHECK(get(rRifle) == "30 0/0" && get(rPistol) == "15 0/0" && get(rSmg) == "20 0/0", "your rifle, pistol and SMG: 0 / 0 (%s, %s, %s)",
          get(rRifle).c_str(), get(rPistol).c_str(), get(rSmg).c_str());
    { uint32_t c; memcpy(&c, pool + 0x1198, 4); CHECK((c >> 16) == 0 && (c & 0xFFFF) == 1, "the object's copy of the total follows (%08X)", c); }
    CHECK(get(rGren) == "1 1/5" && get(rNpc) == "15 15/100" && get(rStray) == "15 15/100" && get(rOdd) == "10 12/5",
          "the grenade, an NPC's pistols and a record that isn't ammo: untouched");
    CHECK(notedSince("Ammo removed from 3 weapons", n0) && notedSince("looking for your weapons", n0), "says it's looking (the first time), then: 3 weapons");
    CHECK(logs(poolAt(pool).c_str()) == 1 && logs("4 of them yours") == 1,
          "the stray NPC pistol found first doesn't end the search: the pool with yours is found (the rifle class)");
    CHECK(logs("doesn't look like ammo") == 1, "the odd record is logged once");
    CHECK(!simCalledWith("SET_PED_INFINITE_AMMO_CLIP", PLAYER, 1, tOff) && countCalls("GET_CURRENT_PED_WEAPON", tOff) == 0,
          "Infinite Ammo and No Reload are off (no bottomless magazine, nothing refilling the weapon in your hands)");
    // Again: no new search, the pool walked again; nothing left to remove.
    n0 = g_notes.size();
    press("Remove All Ammo"); frames(60);
    CHECK(notedSince("No ammo to remove", n0) && !notedSince("looking for your weapons", n0) && logs("ammo: weapon pool at") == 1 && logs("doesn't look like ammo") == 1,
          "a second Remove: no search, nothing left, the odd record not logged again");
    // Refill: what Remove emptied, through the records (the natives can't).
    n0 = g_notes.size();
    press("Refill All Ammo"); frames(10);
    CHECK(get(rRifle) == "30 30/300" && get(rPistol) == "15 15/100" && get(rSmg) == "20 20/200" && notedSince("Ammo refilled", n0),
          "Refill All Ammo: each to its max and a full magazine (%s, %s, %s)", get(rRifle).c_str(), get(rPistol).c_str(), get(rSmg).c_str());
    CHECK(get(rGren) == "1 1/5" && get(rNpc) == "15 15/100", "and nothing it didn't empty");
    // A weapon picked up since is in the pool's next walk; Infinite Ammo fills an emptied weapon in your hands.
    obj(pool + 6 * kStr, clsA, shotgun, rShot, true);
    press("Remove All Ammo"); frames(60);
    CHECK(get(rShot) == "8 0/0" && get(rRifle) == "30 0/0", "a shotgun picked up since: emptied with the rest");
    g_simCurrentWeapon = pistol;
    press("Infinite Ammo"); frames(30);
    CHECK(get(rPistol) == "15 15/100" && get(rRifle) == "30 0/0", "Infinite Ammo: the emptied pistol in your hands fills again, the rest stays empty");
    press("Infinite Ammo"); frames(3);
    g_simCurrentWeapon = 0;
    // The pool moves (a load): searched for again, once.
    std::vector<uint8_t> old(pool, pool + 9 * kStr);
    memset(pool, 0, 9 * kStr);
    uint8_t* pool2 = heap + 0x40000;
    memcpy(pool2, old.data(), old.size());
    press("Refill All Ammo"); frames(10);
    CHECK(get(rRifle) == "30 0/0", "the pool gone: Refill doesn't search, and can't reach the old slots");
    n0 = g_notes.size();
    press("Remove All Ammo"); frames(120);
    CHECK(logs(poolAt(pool2).c_str()) == 1 && get(rPistol) == "15 0/0" && notedSince("Ammo removed from 1 weapon", n0),
          "Remove after a load: the pool is found again where it is now");
    press("Refill All Ammo"); frames(10);
    CHECK(get(rRifle) == "30 30/300" && get(rShot) == "8 8/60", "and Refill fills them again");
    // Writes: never outside a record that checks out (the NPC's, the grenade's) through the whole run.
    CHECK(get(rNpc) == "15 15/100" && get(rStray) == "15 15/100" && get(rGren) == "1 1/5", "an NPC's weapons and the grenade: never written");
    printf("== native argument counts vs NativeDB\n");
    CHECK(g_argMismatch.empty(), "every native call pushed the cell count the NativeDB lists");
    for (auto& [name, pe] : g_argMismatch) printf("    %s: pushed %d, expected %d\n", name.c_str(), pe.first, pe.second);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.11.0: Auto Drive and the new hotkeys (KEROSENE_SIM_DRIVE=1)
// The drive task with the speed and style asked, the last stretch, the stop; the waypoint cleared by the game on arrival
// (an arrival) or far away (stopped); your keys or a pad trigger take the wheel; Turn Everything Off; Cruise Around; the
// Auto Drive hotkey picked on its page; Teleport to Waypoint and Undo Last Teleport on keys of their own (a letter).
namespace vautodrive { bool active(); }
namespace world { void reset(); }  // Turn Everything Off, Unload (0.11.1: the density sweep's trains back on)
// ------------------------------------------------------------------ 0.11.1: Mod Shop, Saved Vehicles, Brake Power (KEROSENE_SIM_SHOP=1)
static int shopRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    for (const char* m : {"banshee", "elegy", "comet7", "rhode", "verus"}) g_vehKeys.insert(mkey(m));
    simGetPadState() = reinterpret_cast<FARPROC>(&simGetPadStateFn);
    g_simShop = true;
    // The car's slots: engine (four stages, the best not last), spoiler (two wings), rims; a wing only the catalog has.
    const uint32_t kEngine = 0x1324C9DA, kSpoiler = 0x8CB81681, kRims = 0x975AC445;
    const uint32_t s1 = 0x1D07C02C, s2 = 0x1046941C, s3 = 0x04BF7D0E, s4 = 0x05F7B77F, raceWing = 0x07CC070D, dragWing = 0x014E23A9,
                   topWing = 0x017832A4, rim = 0x18A4FBC0;
    vmods::simReset(true, 0x1234);
    vmods::simSlot(kEngine, {s2, s4, s1, s3});
    vmods::simSlot(kSpoiler, {0xDEAD0001u, raceWing, dragWing});  // the first: a part of its own with no name in the game's files
    vmods::simSlot(kRims, {rim});
    for (uint32_t i : {s1, s2, s3, s4}) g_simItemSlot[i] = kEngine;
    for (uint32_t i : {raceWing, dragWing, topWing}) g_simItemSlot[i] = kSpoiler;
    g_simItemSlot[rim] = kRims;
    vmods::simCatalogItem(topWing, kSpoiler); vmods::simCatalogItem(raceWing, kSpoiler); vmods::simCatalogItem(s1, kEngine);
    vmods::simHooks([](uint64_t car, uint32_t item) { if (g_simItemSlot.count(item)) g_simFitted[car][g_simItemSlot[item]] = item; },
                    [](uint64_t car) { std::vector<uint32_t> v; for (auto& [s, it] : g_simFitted[car]) if (it) v.push_back(it); return v; });
    printf("== 0.11.1 Mod Shop\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto back = [] { tap(VK_BACK); frames(3); };
    auto press = [](const char* label) { bool ok = selectRow(label, 120); tap(VK_RETURN); frames(3); return ok; };
    tap(VK_F7); frames(10);
    CHECK(open("Vehicle") && open("Mod Shop"), "Vehicle > Mod Shop");
    CHECK(selectRow("Get in a vehicle", 20), "on foot: get in a vehicle");
    back();
    g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true;
    const uint64_t car = g_playerVeh;
    g_simFitted[car][kEngine] = s1; g_simFitted[car][kSpoiler] = raceWing; g_simFitted[car][kRims] = rim;
    frames(5);
    CHECK(open("Mod Shop"), "in a car: Mod Shop");
    CHECK(selectRow("Performance", 40) && selectRow("Body", 40) && selectRow("Wheels & Tires", 40), "its groups: Performance, Body, Wheels & Tires");
    size_t n0 = g_notes.size();
    CHECK(press("Full Upgrade"), "Full Upgrade");
    frames(60);
    CHECK(g_simFitted[car][kEngine] == s4 && g_simFitted[car][kSpoiler] == raceWing && notedSince("Full Upgrade: 1 of 1 parts on", n0),
          "Full Upgrade: Engine Upgrade Stage 4 by its name (not the last listed), the wing left alone (engine %08X)", g_simFitted[car][kEngine]);
    n0 = g_notes.size();
    CHECK(press("Back to Stock"), "Back to Stock");
    frames(60);
    CHECK(g_simFitted[car][kEngine] == s1 && notedSince("Back to Stock: 1 of 1 parts on", n0), "Back to Stock: Stage 1 back on (%08X)", g_simFitted[car][kEngine]);
    CHECK(open("Body") && open("Spoiler"), "Body > Spoiler");
    CHECK(selectRow("Race Wing", 20) && selectRow("Drag Wing", 20), "the spoiler page names its parts (Race Wing, Drag Wing)");
    CHECK(selectRow("Spoiler 1 (factory)", 20), "a part with no name in the game's files: by its slot and place, after the named ones");
    CHECK(press("Drag Wing"), "Drag Wing");
    frames(40);
    CHECK(g_simFitted[car][kSpoiler] == dragWing, "Drag Wing on (%08X)", g_simFitted[car][kSpoiler]);
    CHECK(open("Every Part in the Game"), "Every Part in the Game");
    frames(5);
    CHECK(press("Top Mounted Wing"), "Top Mounted Wing (a part the car's kit doesn't list)");
    frames(40);
    CHECK(g_simFitted[car][kSpoiler] == topWing, "a part the kit doesn't list goes on with the game's add (%08X)", g_simFitted[car][kSpoiler]);
    back(); back(); back(); back();

    printf("== 0.11.1 Saved Vehicles\n");
    CHECK(open("Saved Vehicles"), "Vehicle > Saved Vehicles");
    n0 = g_notes.size();
    CHECK(press("Save Current Vehicle"), "Save Current Vehicle");
    tap(VK_RETURN); frames(10);  // the name: as offered
    CHECK(notedSince("Saved Banshee in slot 1", n0), "saved in slot 1 under the game's name");
    std::string ini;
    { FILE* f = fopen((g_root + "mods/Kerosene/vehicles_saved.ini").c_str(), "r"); char b[2048]; while (f && fgets(b, sizeof b, f)) ini += b; if (f) fclose(f); }
    CHECK(ini.find("slot.1=Banshee|banshee|") != std::string::npos && ini.find("1324C9DA:1D07C02C") != std::string::npos &&
          ini.find("8CB81681:17832A4") != std::string::npos, "vehicles_saved.ini: the model and every slot's part");
    g_simFitted[car][kEngine] = s3; g_simFitted[car][kSpoiler] = 0;  // changed after saving
    CHECK(selectRow("1. Banshee", 40), "the slot is listed");
    tap(VK_RIGHT); frames(90);
    CHECK(g_simFitted[car][kEngine] == s1 && g_simFitted[car][kSpoiler] == topWing, "Put On This Vehicle: every slot as saved (engine %08X, spoiler %08X)",
          g_simFitted[car][kEngine], g_simFitted[car][kSpoiler]);
    const uint64_t before = g_nextId;
    n0 = g_notes.size();
    CHECK(press("1. Banshee"), "spawn slot 1");
    frames(240);
    uint64_t made = 0;
    for (auto& [id, e] : W) if (id >= before && e.kind == 1 && e.model == mkey("banshee") && !e.deleted) made = id;
    CHECK(made && g_simFitted[made][kEngine] == s1 && g_simFitted[made][kSpoiler] == topWing && g_simFitted[made][kRims] == rim,
          "the spawned Banshee has every saved part (engine %08X, spoiler %08X, rims %08X)", made ? g_simFitted[made][kEngine] : 0,
          made ? g_simFitted[made][kSpoiler] : 0, made ? g_simFitted[made][kRims] : 0);
    CHECK(press("Add More Slots") && selectRow("Slots Used", 60), "Add More Slots");
    ini.clear();
    { FILE* f = fopen((g_root + "mods/Kerosene/vehicles_saved.ini").c_str(), "r"); char b[2048]; while (f && fgets(b, sizeof b, f)) ini += b; if (f) fclose(f); }
    CHECK(ini.find("count=20") != std::string::npos, "20 slots now");
    back();

    printf("== 0.11.1 Brake Power\n");
    if (made) { g_playerVeh = made; }
    CHECK(open("Performance") && selectRow("Brake Power", 40), "Vehicle > Performance > Brake Power");
    tap(VK_RIGHT); tap(VK_RIGHT); tap(VK_RIGHT); frames(3);  // Stock -> 2x -> 3x -> 5x
    tap(VK_F7); frames(5);  // the menu closed: braking keys are the game's
    g_simCarMove = true; W[g_playerVeh].h = 0.f; g_simCarVx = 0.f; g_simCarVy = 20.f;
    frames(30);
    CHECK(std::fabs(g_simCarVy - 20.f) < 0.01f, "not braking: the speed is left alone (%.2f)", g_simCarVy);
    g_simPadLT = 255; frames(30); g_simPadLT = 0;
    CHECK(g_simCarVy > 2.f && g_simCarVy < 6.f, "5x: half a second of braking takes about 16 m/s more (20 -> %.2f)", g_simCarVy);
    g_simCarVy = -5.f; g_simPadLT = 255; frames(30); g_simPadLT = 0;
    CHECK(std::fabs(g_simCarVy + 5.f) < 0.01f, "rolling back: the same input reverses, nothing taken (%.2f)", g_simCarVy);
    tap(VK_F7); frames(5);
    CHECK(selectRow("Brake Power", 40), "Brake Power again");
    tap(VK_RIGHT); tap(VK_RIGHT); frames(3);  // -> 10x -> Instant
    tap(VK_F7); frames(5);
    g_simCarVy = 30.f; g_simPadLT = 255; frames(2); g_simPadLT = 0;
    CHECK(std::fabs(g_simCarVy) < 0.01f, "Instant: a dead stop (%.2f)", g_simCarVy);
    g_simCarMove = false;

    printf("== 0.11.1 Auto Repair (#130)\n");
    tap(VK_F7); frames(5);
    back();
    CHECK(open("Protection & Repair") && press("Auto Repair"), "Auto Repair on");
    double t = g_simTime;
    frames(120);
    CHECK(countCalls("SET_VEHICLE_FIXED", t) == 0, "an undamaged car isn't repaired over and over (turrets stay turned)");
    g_simCarHealth = 600.f; t = g_simTime; frames(60);
    CHECK(countCalls("SET_VEHICLE_FIXED", t) > 0, "a damaged one is");
    // 0.12.1 (#186): a car standing against a step loses a sliver of body health where it touches.
    g_simCarHealth = 990.f; t = g_simTime; frames(120);
    CHECK(countCalls("SET_VEHICLE_FIXED", t) == 0, "a scrape on a car standing still waits (no repair twice a second, #186)");
    { const bool seat = g_simSeat; const float sp = g_simCarSpeed; g_simSeat = true; g_simCarSpeed = 12.f; t = g_simTime; frames(60);
      CHECK(countCalls("SET_VEHICLE_FIXED", t) > 0, "the same scrape is fixed once the car moves");
      g_simSeat = seat; g_simCarSpeed = sp; }
    g_simCarHealth = 960.f; t = g_simTime; frames(60);
    CHECK(countCalls("SET_VEHICLE_FIXED", t) > 0, "real damage on a car standing still is fixed at once");
    g_simCarHealth = 1000.f;
    back(); back();

    printf("== 0.11.1 Every vehicle and every version\n");
    CHECK(open("Spawner") && open("Vehicle Spawner") && open("Sports"), "Spawner > Vehicle Spawner > Sports");
    CHECK(selectRow("Elegy (1990)", 80) && selectRow("Comet S2", 80), "the game's own names (Elegy (1990), Comet S2), not Elegy / Comet7");
    CHECK(selectRow("Elegy (1990)", 80), "Elegy (1990)");
    tap(VK_RIGHT); frames(5);
    CHECK(selectRow("Elegy (1990) 19", 60) && selectRow("Elegy (1990) (as the game makes it)", 60), "Right: its Versions page, all 19 presets of its kit");
    back(); back();
    CHECK(open("Police & Service") && selectRow("Police Rhode", 120) && selectRow("Lifeguard Verus", 120),
          "the kit versions the catalog sells are listed (Police Rhode, Lifeguard Verus)");
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.11.1: Delete Current Vehicle keeps trying (KEROSENE_SIM_DELETE=1)
// From akarakalp's pull request #112: the game won't delete a vehicle you still sit in, and CLEAR_PED_TASKS_IMMEDIATELY
// doesn't always get you out in the same frame ("Couldn't delete" in game). Here the game takes a few frames to let you
// out, and refuses the delete until then.
static int deleteRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    g_vehKeys.insert(mkey("banshee"));
    printf("== 0.11.1 Delete Current Vehicle (#112)\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto press = [](const char* label) { bool ok = selectRow(label, 80); tap(VK_RETURN); frames(3); return ok; };
    tap(VK_F7); frames(10);
    CHECK(open("Vehicle"), "Vehicle page");
    for (int late : {0, 3, 8, 25}) {  // 25: longer than the first wait, so the delete is tried again
        g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true;
        g_simRefuseOccupied = true; g_simLateExit = late;
        const uint64_t car = g_playerVeh;
        frames(5);
        size_t n0 = g_notes.size();
        const double t = g_simTime;
        CHECK(press("Delete Current Vehicle"), "Delete Current Vehicle");
        frames(120);
        CHECK(!alive(car) && g_playerVeh == 0 && alive(PLAYER) && notedSince("Deleted", n0) && !notedSince("Couldn't delete", n0),
              "the game lets you out %d frames late and won't delete the car until then: it's deleted, you're on foot (%d delete calls)",
              late, countCalls("DELETE_VEHICLE", t));
        g_simSeat = false;
    }
    // A car the game never lets go of (a story mission's, say): it says so after a second, and logs why
    g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true; g_simRefuseOccupied = true; g_simLateExit = 100000;
    const uint64_t stuck = g_playerVeh;
    frames(5);
    size_t n0 = g_notes.size();
    double t = g_simTime;
    CHECK(press("Delete Current Vehicle"), "Delete Current Vehicle (a car the game holds)");
    frames(150);
    CHECK(alive(stuck) && notedSince("Couldn't delete", n0) && loggedSince("still exists after 10 tries", t) == 1,
          "a car the game won't delete: \"Couldn't delete\" after 10 tries, and the log says why");
    g_simExitIn = 0; g_simLateExit = 0; g_simRefuseOccupied = false; g_simSeat = false; g_playerVeh = 0;
    frames(5);
    n0 = g_notes.size();
    CHECK(press("Delete Current Vehicle") && !notedSince("Deleted", n0), "on foot: nothing deleted");
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
static int driveRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    g_vehKeys.insert(mkey("banshee"));
    simGetPadState() = reinterpret_cast<FARPROC>(&simGetPadStateFn);
    printf("== 0.11.0 Auto Drive\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto back = [] { tap(VK_BACK); frames(3); };
    auto press = [](const char* label) { bool ok = selectRow(label, 80); tap(VK_RETURN); frames(3); return ok; };
    auto taskSpeed = [](double t) {  // the cruise speed of the last drive task since t (m/s), -1 none
        float v = -1.f;
        for (auto& c : g_calls) if (c.t >= t && c.name == "TASK_VEHICLE_DRIVE_TO_COORD" && c.cells.size() > 6) v = fcell(c.cells[6]);
        return v; };
    tap(VK_F7); frames(10);
    CHECK(open("Vehicle") && open("Auto Drive"), "Vehicle > Auto Drive");
    size_t n0 = g_notes.size();
    CHECK(press("Drive to Waypoint") && notedSince("Get in the driver's seat first", n0), "on foot: get in the driver's seat first");

    // In a car, in the driver's seat.
    g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true; g_simCarSpeed = 20.f;
    frames(5);
    double t = g_simTime; n0 = g_notes.size();
    CHECK(press("Drive to Waypoint"), "Drive to Waypoint");
    CHECK(countCalls("TASK_VEHICLE_DRIVE_TO_COORD", t) == 1 && std::fabs(taskSpeed(t) - 25.f) < 0.1f && notedSince("Auto Drive: on the way", n0),
          "the game's drive task, at 90 km/h (%.1f m/s)", taskSpeed(t));
    CHECK(selectRow("Auto Drive Speed", 40), "Auto Drive Speed row");
    t = g_simTime; tap(VK_RIGHT); frames(3);
    CHECK(std::fabs(taskSpeed(t) - 100.f / 3.6f) < 0.1f, "faster while driving: the task again at 100 km/h (%.1f m/s)", taskSpeed(t));
    tap(VK_LEFT); frames(3);
    // The last stretch, then the game clears the waypoint as you reach it: an arrival, not "removed".
    Ent& car = W[g_playerVeh];
    car.x = 470.f; car.y = 560.f; t = g_simTime; frames(20);
    { bool slow = false; for (auto& c : g_calls) if (c.t >= t && c.name == "SET_DRIVE_TASK_CRUISE_SPEED" && std::fabs(fcell(c.cells[2]) - 40.f / 3.6f) < 0.1f) slow = true;
      CHECK(slow, "the last stretch: slowed to 40 km/h"); }
    n0 = g_notes.size(); g_simWaypoint = false; frames(10); g_simCarSpeed = 0.5f; frames(20);
    CHECK(notedSince("Auto Drive: you've arrived", n0) && !notedSince("the waypoint was removed", n0), "the game cleared the waypoint on arrival: arrived, stopped");
    g_simCarSpeed = 20.f; g_simWaypoint = true;
    // Far away, the waypoint removed: stopped.
    car.x = 100.f; car.y = 200.f; frames(5);
    press("Drive to Waypoint"); n0 = g_notes.size(); g_simWaypoint = false; frames(20);
    CHECK(notedSince("Auto Drive off: the waypoint was removed", n0), "the waypoint removed far away: stopped");
    g_simWaypoint = true;
    // Your keys take the wheel (after the first second), and so does a pad trigger.
    press("Drive to Waypoint"); tap(VK_F7); frames(80);
    n0 = g_notes.size(); t = g_simTime;
    g_pending.push_back({'W', true}); frames(5); g_pending.push_back({'W', false}); frames(3);
    CHECK(notedSince("Auto Drive off: you're driving", n0) && countCalls("CLEAR_PED_TASKS", t) >= 1, "W takes the wheel back (the task cleared)");
    tap(VK_F7); frames(10); press("Drive to Waypoint"); tap(VK_F7); frames(80);
    n0 = g_notes.size(); g_simPadRT = 200; frames(5); g_simPadRT = 0; frames(3);
    CHECK(notedSince("Auto Drive off: you're driving", n0), "a pad's trigger takes the wheel back too");
    // Cruise Around; then Turn Everything Off stops it.
    tap(VK_F7); frames(10);
    t = g_simTime;
    CHECK(press("Cruise Around") && countCalls("TASK_VEHICLE_DRIVE_WANDER", t) == 1 && vautodrive::active(), "Cruise Around: the game's wander task");
    back(); back();
    CHECK(open("Settings") && press("Turn Everything Off"), "Settings > Turn Everything Off");
    t = g_simTime - 0.2; frames(10);
    CHECK(!vautodrive::active() && countCalls("CLEAR_PED_TASKS", t) >= 1, "Turn Everything Off stops Auto Drive (the task cleared)");
    // The new hotkeys: Teleport to Waypoint on a letter (Settings > Hotkeys), Auto Drive on its own page.
    CHECK(open("Hotkeys") && press("Teleport to Waypoint"), "Hotkeys > Teleport to Waypoint");
    tap('J'); frames(5);
    CHECK(notedSince("Teleport to Waypoint: J", 0), "bound to J (a letter)");
    back(); back();
    CHECK(open("Vehicle") && open("Auto Drive") && press("Hotkey"), "Auto Drive > Hotkey");
    tap('K'); frames(5);
    CHECK(notedSince("Auto Drive to Waypoint: K", 0), "Auto Drive bound to K");
    tap(VK_F7); frames(10);
    n0 = g_notes.size(); t = g_simTime;
    tap('K'); frames(10);
    CHECK(countCalls("TASK_VEHICLE_DRIVE_TO_COORD", t) == 1 && notedSince("Auto Drive: on the way", n0), "K starts Auto Drive");
    n0 = g_notes.size(); tap('K'); frames(5);
    CHECK(notedSince("Auto Drive stopped", n0), "K again stops it");
    { FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char line[256]; std::string all, first;
      while (f && fgets(line, sizeof line, f)) { if (first.empty()) first = line; all += line; } if (f) fclose(f);
      CHECK(all.find("waypoint_key=J") != std::string::npos && all.find("auto_drive_key=K") != std::string::npos && all.find("undo_teleport_key=auto") != std::string::npos,
            "settings.ini: waypoint_key=J, auto_drive_key=K, undo_teleport_key=auto");
      CHECK(first.rfind("# Kerosene settings", 0) == 0 && all.find("# Hotkeys (menu_key") != std::string::npos, "settings.ini keeps its header and the hotkey help"); }
    // J teleports to the waypoint (on foot).
    g_simSeat = false; g_playerVeh = 0; frames(5);
    n0 = g_notes.size(); tap('J'); frames(240);
    CHECK(std::fabs(W[PLAYER].x - 500.f) < 2.f && std::fabs(W[PLAYER].y - 600.f) < 2.f, "J: teleported to the waypoint (%.0f, %.0f)", W[PLAYER].x, W[PLAYER].y);
    printf("== native argument counts vs NativeDB\n");
    CHECK(g_argMismatch.empty(), "every native call pushed the cell count the NativeDB lists");
    for (auto& [name, pe] : g_argMismatch) printf("    %s: pushed %d, expected %d\n", name.c_str(), pe.first, pe.second);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.11.0: NEW tags (KEROSENE_SIM_NEW=1, then =2)
// What's drawn: a NEW pill after new rows and the links to new pages, a dot on the pages above, "New in 0.11.0." in the
// description; a row rested on goes quiet, a new page opened too; NEW Tags off hides them; what's seen is kept in
// settings.ini for the next session; Mark All as Seen, pages not built yet included.
static std::vector<std::string> simTexts() {  // every text drawn in one frame
    std::vector<std::string> out;
    std::string tmp = g_root + "_texts.txt";
    g_drawOut = fopen(tmp.c_str(), "w"); frame(); fclose(g_drawOut); g_drawOut = nullptr;
    FILE* f = fopen(tmp.c_str(), "r"); char line[2048];
    while (f && fgets(line, sizeof line, f)) {
        float x, y, sz; unsigned col; int al; char txt[1024] = {0};
        if (sscanf(line, "T %f %f %f %x %d %1023[^\n]", &x, &y, &sz, &col, &al, txt) == 6) out.push_back(txt);
    }
    if (f) fclose(f);
    return out;
}
static int simCount(const std::vector<std::string>& t, const std::string& s) { int n = 0; for (auto& x : t) n += x == s; return n; }
static bool simHasPrefix(const std::vector<std::string>& t, const std::string& s) { for (auto& x : t) if (x.rfind(s, 0) == 0) return true; return false; }
namespace ui { bool testPageDot(int menu); int testPageByTitle(const char* title); std::string testRowValue(int menu, const char* key); }
namespace i18n { bool setLanguage(const std::string& language); }
namespace anims { int testSearchCount(const char* q); }
static int hotkeysPage() { return ui::testPageByTitle("Hotkeys"); }
static int newRun(int phase) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto back = [] { tap(VK_BACK); frames(3); };
    tap(VK_F7); frames(10);
    // 0.12.0: the tags of this release series. Pages new in it (the Spooner, the Sandbox) show NEW on the home rows that
    // link to them; rows new in it (Training Levels, Swap Character on Jason & Lucia) show it on their own page. The 0.11.x
    // tags (Health & Abilities, Heat...) belong to an older series and never show.
    if (phase == 1) {
        printf("== 0.12.0 NEW tags, session 1\n");
        auto home = simTexts();
        CHECK(simCount(home, "NEW") == 2, "home: NEW on the two new pages, the Spooner and the Sandbox (%d)", simCount(home, "NEW"));
        CHECK(open("Player"), "Player page");
        CHECK(simCount(simTexts(), "NEW") == 0, "Player: no NEW pills, its new rows are a page further down (dots)");
        CHECK(open("Health & Abilities") && simCount(simTexts(), "NEW") == 1,
              "Health & Abilities: the 0.11.0 tags don't show in 0.12; one NEW, 0.12.1's No Vehicle Ejection (%d)", simCount(simTexts(), "NEW"));
        back();
        CHECK(open("Jason & Lucia"), "Jason & Lucia page");
        frames(2);
        const int pageNew = simCount(simTexts(), "NEW");
        CHECK(pageNew == 2, "Jason & Lucia: NEW on Training Levels and Swap Character (%d)", pageNew);
        CHECK(selectRow("Swap Character", 60), "rest on Swap Character");
        { auto d = simTexts(); CHECK(simHasPrefix(d, "New in 0.12.0."), "its description says \"New in 0.12.0.\""); }
        const int before = simCount(simTexts(), "NEW");
        frames(45);
        const int after = simCount(simTexts(), "NEW");
        CHECK(after == before - 1, "after a moment it's seen: one NEW fewer (%d -> %d)", before, after);
        back(); back();
        CHECK(selectRow("Sandbox", 60) && simCount(simTexts(), "NEW") == 2, "the Sandbox link: NEW (a new page)");
        tap(VK_RETURN); frames(5); back();
        selectRow("Sandbox", 60);
        CHECK(simCount(simTexts(), "NEW") == 1, "opened once: the Sandbox link is quiet, the Spooner's still NEW");
        // 0.12.1 (#172): Settings > Hotkeys has its dot from its rows, built at start: the 0.12.0 Spooner Mode row
        // unseen, before the page was ever opened (the 0.11.0 stamp it had gave no dot in 0.12, and came back after a restart).
        const int hk = hotkeysPage();
        CHECK(hk >= 0 && ui::testPageDot(hk), "Settings > Hotkeys: the NEW dot before it's ever opened (Spooner Mode's row, 0.12.0)");
        CHECK(open("Settings") && open("Hotkeys") && selectRow("Spooner Mode", 60), "Settings > Hotkeys > Spooner Mode");
        frames(45);
        back(); back();
        CHECK(!ui::testPageDot(hk), "its row seen: no dot on the link any more");
        CHECK(open("Settings") && selectRow("NEW Tags", 60), "Settings > NEW Tags");
        tap(VK_RETURN); frames(3);
        back();
        CHECK(simCount(simTexts(), "NEW") == 0, "NEW Tags off: none on the home page");
        open("Settings"); selectRow("NEW Tags", 60); tap(VK_RETURN); frames(3); back();
        tap(VK_F7); frames(10);  // closing the menu writes what's seen
        std::string seen;
        { FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char line[1024];
          while (f && fgets(line, sizeof line, f)) if (strncmp(line, "new_seen=", 9) == 0) seen = line; if (f) fclose(f); }
        int ids = 0; for (char c : seen) ids += c == ',';
        CHECK(seen.rfind("new_seen=0.12.0:", 0) == 0 && ids >= 1, "settings.ini: new_seen=0.12.0:<ids> (%d+ ids)", ids + 1);
    } else if (phase == 3) {  // pictures only (tests/sim/render.py): not part of run_sim.sh
        shot("new_home");
        open("Player"); frames(1); shot("new_player");
        open("Jason & Lucia"); selectRow("Swap Character", 60); frames(1); shot("new_jason_lucia");
        back(); back(); open("Settings"); selectRow("NEW Tags", 60); frames(1); shot("new_settings");
    } else {
        printf("== 0.12.0 NEW tags, session 2\n");
        CHECK(!ui::testPageDot(hotkeysPage()), "after a restart, Hotkeys not opened: its dot stays away (#172)");
        CHECK(open("Player") && open("Jason & Lucia"), "Player > Jason & Lucia");
        CHECK(simCount(simTexts(), "NEW") == 1, "seen last session: Swap Character stays quiet (1 NEW on screen, not 2)");
        CHECK(selectRow("Training Levels", 60) && simCount(simTexts(), "NEW") == 1, "what wasn't seen still has its NEW");
        back(); back();
        CHECK(simCount(simTexts(), "NEW") == 1, "home: the Sandbox opened last session is still quiet, the Spooner isn't");
        CHECK(open("Settings") && selectRow("Mark All as Seen", 60), "Mark All as Seen");
        tap(VK_RETURN); frames(5);
        CHECK(simCount(simTexts(), "NEW") == 0, "Settings: no NEW left");
        CHECK(open("Hotkeys") && simCount(simTexts(), "NEW") == 0, "Hotkeys (Spooner Mode's row is new, never opened before): none either");
        back(); back(); CHECK(simCount(simTexts(), "NEW") == 0, "home: none");
        CHECK(open("Player") && simCount(simTexts(), "NEW") == 0, "Player: none");
    }
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ Grip (0.11.0, from #71)
static int gripRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    for (const char* m : {"banshee", "dinghy", "maverick", "lazer", "crake", "dodo", "freighttrailer", "bati"}) g_vehKeys.insert(mkey(m));
    g_boats.insert(mkey("dinghy"));
    printf("== 0.11.0 Grip\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    // The pushes since t: how many, and the speed they add up to (m/s, along the car's own down axis).
    struct Push { int n = 0; float dv = 0.f; bool local = true, massRel = true, down = true; };
    auto pushes = [](double t) {
        Push p;
        for (auto& c : g_calls) if (c.t >= t && c.name == "APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS" && c.cells.size() >= 9) {
            ++p.n; const float x = fcell(c.cells[3]), y = fcell(c.cells[3], 1), z = fcell(c.cells[4]);
            p.dv += -z; p.down = p.down && x == 0.f && y == 0.f && z < 0.f && c.cells[2] == 1;
            p.local = p.local && c.cells[6] != 0; p.massRel = p.massRel && c.cells[7] != 0;
        }
        return p; };
    auto oneSecond = [&](const char* what) { double t = g_simTime + 1e-6; frames(int(std::lround(1.0 / g_simStep))); Push p = pushes(t); (void)what; return p; };
    auto inCar = [](const char* model) {
        g_playerVeh = newEnt(1, mkey(model), 100.f, 200.f, 30.f, 0.f); frames(2); };
    tap(VK_F7); frames(10);
    CHECK(open("Vehicle") && open("Performance") && selectRow("Grip", 60), "Vehicle > Performance > Grip");
    { auto t = simTexts(); CHECK(simCount(t, "1.0x") >= 1 && simCount(t, "NEW") >= 1, "Grip: 1.0x and NEW (no EXP: checked in game)"); }
    inCar("banshee"); g_simSeat = true; g_simCarSpeed = 30.f;
    { Push p = oneSecond("1x"); CHECK(p.n == 0, "1x (stock): nothing pushed (%d)", p.n); }
    for (int i = 0; i < 4; ++i) { tap(VK_RIGHT); frames(2); }
    { auto t = simTexts(); CHECK(simCount(t, "3.0x") >= 1, "Right x4: 3.0x"); }
    tap(VK_F7); frames(5);
    { Push p = oneSecond("3x");
      CHECK(p.n >= 58 && std::fabs(p.dv - 2.f * 9.81f) < 0.6f, "3x at 108 km/h: a push every frame (%d), 2 g of extra speed a second (%.2f m/s)", p.n, p.dv);
      CHECK(p.down && p.local && p.massRel, "an impulse along the car's own down axis, relative to its mass"); }
    g_simCarSpeed = 10.f;
    { Push p = oneSecond("36"); CHECK(std::fabs(p.dv - 0.25f * 2.f * 9.81f) < 0.3f, "at 36 km/h a quarter of it (%.2f m/s)", p.dv); }
    g_simCarSpeed = 0.5f;
    { Push p = oneSecond("stand"); CHECK(p.n == 0, "standing (0.5 m/s): nothing, the car doesn't sink (%d)", p.n); }
    g_simCarSpeed = 30.f;
    // 30 fps and 144 fps: the same downforce a second.
    g_simStep = 1.0 / 30.0;
    { Push p = oneSecond("30fps"); CHECK(std::fabs(p.dv - 2.f * 9.81f) < 0.7f, "at 30 fps the same (%.2f m/s)", p.dv); }
    g_simStep = 1.0 / 144.0;
    { Push p = oneSecond("144fps"); CHECK(std::fabs(p.dv - 2.f * 9.81f) < 0.7f, "at 144 fps the same (%.2f m/s)", p.dv); }
    g_simStep = 1.0 / 60.0;
    g_simCarAir = true;
    { Push p = oneSecond("air"); CHECK(p.n == 0, "in the air: nothing (%d)", p.n); }
    g_simCarAir = false; g_simCarWater = true;
    { Push p = oneSecond("water"); CHECK(p.n == 0, "in water: nothing"); }
    g_simCarWater = false; g_simUpright = -1.f;
    { Push p = oneSecond("roof"); CHECK(p.n == 0, "upside down, sliding on its roof: nothing (its down is up)"); }
    g_simUpright = 0.2f;
    { Push p = oneSecond("tipped"); CHECK(p.n == 0, "tipped over past 70 degrees: nothing"); }
    g_simUpright = 0.8f;
    { Push p = oneSecond("banked"); CHECK(p.n >= 58, "a banked turn (37 degrees): pushed into the road"); }
    g_simUpright = 1.f;
    // Paused: the game timer stands, nothing piles up, and the first frame back is not one big push.
    g_simPaused = true;
    { Push p = oneSecond("paused"); CHECK(p.n == 0, "paused (the game's timer stands): nothing (%d)", p.n); }
    g_simPaused = false;
    { double t = g_simTime + 1e-6; frames(2); Push p = pushes(t); CHECK(p.dv < 0.7f, "back from the pause: no pile-up (%.2f m/s in 2 frames)", p.dv); }
    // A passenger: not your car to hold.
    g_simSeat = false;
    { Push p = oneSecond("passenger"); CHECK(p.n == 0, "a passenger: nothing"); }
    g_simSeat = true;
    // Noclip in a car: nothing (it would push the car through the road).
    noclip::setActive(true); frames(5);
    { Push p = oneSecond("noclip"); CHECK(p.n == 0, "in Noclip: nothing"); }
    noclip::setActive(false); frames(5);
    // Not cars: a boat, helicopters, planes (the Lazer and the Crake filed under Emergency & Military), a trailer.
    for (const char* m : {"dinghy", "maverick", "lazer", "crake", "dodo", "freighttrailer"}) {
        inCar(m); Push p = oneSecond(m); CHECK(p.n == 0, "%s: left alone", m); }
    inCar("bati");
    { Push p = oneSecond("bike"); CHECK(p.n >= 58, "a motorbike: held too"); }
    // 5x (and a bad value from settings.ini is held to 5x).
    tap(VK_F7); frames(5);
    for (int i = 0; i < 6; ++i) { tap(VK_RIGHT); frames(2); }
    tap(VK_F7); frames(5);
    { Push p = oneSecond("5x"); CHECK(std::fabs(p.dv - 4.f * 9.81f) < 1.2f, "5x: 4 g extra (%.2f m/s)", p.dv); }
    // On foot: nothing, and the timer starts over.
    g_playerVeh = 0; frames(5);
    { Push p = oneSecond("foot"); CHECK(p.n == 0, "on foot: nothing"); }
    printf("   grip log: %s\n", [] { for (auto& l : g_logs) if (l.find("vehicle lazer") != std::string::npos) return l.c_str(); return "(none)"; }());
    // Police Siren (0.11.0, #70): on Vehicle > Vehicle Modifications, NEW (not EXP: works in game), and here (no game
    // memory) it says why.
    printf("== 0.11.0 Police Siren (the menu row; the parts need the game)\n");
    g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true; frames(5);
    auto menuShown = [] { for (auto& x : simTexts()) if (x.rfind("HOME", 0) == 0) return true; return false; };
    if (!menuShown()) { tap(VK_F7); frames(5); }
    for (int i = 0; i < 8 && menuShown(); ++i) { tap(VK_BACK); frames(2); }  // closes it at the main menu
    tap(VK_F7); frames(5);
    CHECK(open("Vehicle") && open("Vehicle Modifications") && selectRow("Police Siren", 40), "Vehicle > Vehicle Modifications > Police Siren");
    { auto t = simTexts(); CHECK(simCount(t, "NEW") >= 1, "NEW"); }
    { size_t n0 = g_notes.size(); tap(VK_RETURN); frames(5);
      CHECK(notedSince("Police Siren: needs game build 1.0.2.1", n0), "without the game's memory it says so (no crash, no job)"); }
    g_playerVeh = 0; frames(3);
    { size_t n0 = g_notes.size(); tap(VK_RETURN); frames(5); CHECK(notedSince("Get in a vehicle first", n0), "on foot: get in a vehicle first"); }
    for (auto& [nm, ab] : g_argMismatch) { CHECK(false, "%s called with %d cells, NativeDB says %d", nm.c_str(), ab.first, ab.second); }
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ Vehicle Jump (0.11.0, from #72)
// ------------------------------------------------------------------ 0.11.0: the update check (KEROSENE_SIM_UPDATE=mode)
// KEROSENE_SIM_LATEST is what the "servers" answer (updates.cpp's simulator path). Modes: newer, same, older (this build
// is a test build), none (nobody answers), junk (an answer that isn't a version), off (update_check=0).
namespace updates { bool newer(const std::string& a, const std::string& b); bool valid(const std::string& tag); std::string status(); }
static uint32_t versionColour() {  // the colour the banner's version is drawn in (the last one: over its shadow)
    char* buf = nullptr; size_t len = 0;
    g_drawOut = open_memstream(&buf, &len); frame(); fclose(g_drawOut); g_drawOut = nullptr;
    std::string all(buf, len); free(buf);
    uint32_t col = 0; std::istringstream in(all); std::string l;
    while (std::getline(in, l)) {
        float x, y, sz; unsigned c; int al; char txt[256] = {0};
        if (sscanf(l.c_str(), "T %f %f %f %x %d %255[^\n]", &x, &y, &sz, &c, &al, txt) == 6 && std::string(txt) == "v" KEROSENE_VERSION_STRING) col = c;
    }
    return col;
}
static int updateRun(const std::string& mode) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    printf("== 0.11.0 update check: %s\n", mode.c_str());
    if (mode == "off") { FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "w"); fputs("update_check=0\n", f); fclose(f); }
    // the comparison itself
    CHECK(updates::newer("v0.12.0-alpha", "0.11.0-alpha") && updates::newer("0.11.0", "0.11.0-alpha") && updates::newer("0.11.0-beta", "0.11.0-alpha") &&
          updates::newer("v0.11.0-alpha.2", "0.11.0-alpha") && updates::newer("1.0.0", "0.99.9") && !updates::newer("v0.10.2-alpha", "0.11.0-alpha") &&
          !updates::newer("0.11.0-alpha", "0.11.0-alpha") && !updates::newer("v0.11.0-alpha", "0.11.0") && updates::newer("0.10.10", "0.10.9"),
          "versions compare as releases do (0.10.10 after 0.10.9, alpha < beta < release, a test build ahead of the latest)");
    CHECK(!updates::valid("<html>") && !updates::valid("") && !updates::valid("latest") && !updates::valid("v1") && !updates::valid("1.2.x") &&
          updates::valid("v0.10.2-alpha") && updates::valid("0.11"), "only a version is taken for one (a page, an error or a word isn't)");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    tap(VK_F7); frames(10);
    const size_t n0 = g_notes.size();
    CHECK(versionColour() == 0x9F98B3C0 || (versionColour() & 0xFF) == 0xC0, "before the check: the version in its usual colour (%08X)", versionColour());
    frames(60 * 8);  // the check starts 6 s in
    const uint32_t col = versionColour();
    bool told = false; for (size_t i = n0; i < g_notes.size(); ++i) told = told || g_notes[i].find("is out (you have v" KEROSENE_VERSION_STRING ")") != std::string::npos;
    if (mode == "newer") {
        CHECK(col == 0xFF5468FF, "an update is out: the version turns red (%08X)", col);
        CHECK(told, "and a notification says which: %s", g_notes.empty() ? "-" : g_notes.back().c_str());
        CHECK(updates::status().find("v99.0.0-alpha (update out)") == 0, "Settings > Advanced > Latest Release: %s", updates::status().c_str());
        { int n = 0; for (auto& x : g_notes) n += x.find("is out (you have") != std::string::npos; frames(60 * 5);
          int m = 0; for (auto& x : g_notes) m += x.find("is out (you have") != std::string::npos; CHECK(n == 1 && m == 1, "said once (%d)", m); }
    } else if (mode == "same" || mode == "older") {
        CHECK(col == 0x5BE38AFF, "up to date%s: the version turns green (%08X)", mode == "older" ? " (this build is newer)" : "", col);
        CHECK(!told, "and nothing is said");
        CHECK(updates::status().find("(up to date)") != std::string::npos, "Latest Release: %s", updates::status().c_str());
    } else {
        CHECK((col & 0xFF) == 0xC0 && col != 0x5BE38AFF && col != 0xFF5468FF, "%s: the version keeps its usual colour (%08X)", mode.c_str(), col);
        CHECK(!told, "and nothing is said");
        CHECK(updates::status() == (mode == "off" ? "off" : "couldn't check"), "Latest Release: %s", updates::status().c_str());
    }
    { bool logged = false; for (auto& l : g_logs) logged = logged || l.find("updates: ") != std::string::npos;
      CHECK(mode == "off" ? !logged : logged, mode == "off" ? "off: no check at all" : "the log says how it went"); }
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// Linux (0.12.1, wine.cpp): Wine noticed, the log line, Gamescope's UseTakeFocus and its last overlay picture, the
// Wayland tip once. KEROSENE_SIM_WINE_RUN: windows, gamescope, gamescope-set, wayland (twice on one folder), driver.
namespace wine { bool detected(); bool gamescope(); std::string scripts(std::string s); }
namespace aimassist { void testSet(int mode, int part, int filter, int fov, int maxDist, int damage, bool los); uint64_t testLocked(); int testInFlight(); }
// Weapons > Aim Assist (0.12.1, from selebate's #29; aimassist.cpp). KEROSENE_SIM_AIM=1: who is locked (the circle, the
// filters, distance, walls, bodyguards' rule aside), what a shot does in both modes (direct hit, a bullet that lands, one
// that doesn't and its make-up 0.15 s later, three in flight at once), nothing with the menu open or without a gun, the
// cost per frame, Turn Everything Off. =2 (the same folder): Remember Options brings the mode back.
static int aimRun(int phase) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    g_simAim = true; g_healthModel = true; g_camYaw = 0.f; g_camPitch = 0.f;
    const uint32_t pistol = 0x1B06D571u, unarmed = 0x5595784Fu;
    g_simWeaponGroup[pistol] = joaat("GROUP_PISTOL"); g_simWeaponGroup[unarmed] = joaat("GROUP_UNARMED");
    g_simCurrentWeapon = pistol;
    printf("== 0.12.1 Aim Assist (#29), phase %d\n", phase);
    auto ped = [](const char* model, float x, float y) { uint64_t id = newEnt(0, mkey(model), x, y, 30.f, 0.f); g_simHuman.insert(id); return id; };
    const uint64_t foe = ped("a_m_m_aa_corporate_formal_mixed_high_00", 100.f, 224.f);      // straight ahead, fighting you
    const uint64_t civ = ped("a_m_m_aa_touristhigh_mixed_mixed_high_00", 101.5f, 219.f);    // a little right
    const uint64_t cop = ped("ci_up_mmcops_m_00", 98.f, 229.f);                             // a little left: police
    ped("a_m_m_aa_corporate_formal_mixed_high_00", 125.f, 205.f);                          // off screen
    g_combat.insert({foe, PLAYER});
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    auto shoot = [] { g_shooting.insert(PLAYER); frame(); g_shooting.erase(PLAYER); };
    auto lockIs = [](uint64_t id) { return aimassist::testLocked() == id; };
    if (phase == 2) {
        frames(60 * 8);  // Remember Options restores once you've been in control 5 s
        CHECK(lockIs(foe), "the next start: Remember Options brought Direct Hit back, and it locks the one fighting you");
        printf("\n%d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    frames(60);
    { const int ring = g_aimRingPx; const double t = g_simTime; frames(30);
      CHECK(!aimassist::testLocked() && g_aimRingPx == ring && countCalls("START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE", t) == 0,
            "Off (the default): no lock, no circle, no line-of-sight test"); }
    aimassist::testSet(2, 0, 0, 12, 100, 100, false);
    frames(30);
    CHECK(lockIs(foe), "Direct Hit, Hostile Only: the one fighting you is locked, not the closer civilian");
    CHECK(g_aimRingPx > 0, "the FOV circle is drawn");
    { const double t = g_simTime; shoot(); frames(2);
      const Call* c = lastCall("SET_ENTITY_HEALTH");
      CHECK(c && c->t >= t && c->cells[0] == foe && c->cells[2] == 0 && c->cells[3] == PLAYER, "a head shot takes 2 x 100: health 0, your doing (hp %d, by %llX)",
            c ? int(c->cells[2]) : -1, c ? (unsigned long long)c->cells[3] : 0ull);
      CHECK(countCalls("APPLY_FORCE_TO_ENTITY", t) >= 1, "and the body is pushed back");
      CHECK(countCalls("SHOOT_SINGLE_BULLET_BETWEEN_COORDS", t) == 0, "no bullet in Direct Hit"); }
    frames(30);
    CHECK(!aimassist::testLocked(), "the dead aren't locked, and nobody else is hostile");
    { const double t = g_simTime; shoot(); frames(2);
      CHECK(countCalls("SET_ENTITY_HEALTH", t) == 0, "a shot with nobody locked does nothing"); }
    aimassist::testSet(2, 0, 2, 12, 100, 100, false); frames(30);
    CHECK(lockIs(cop), "All Living Peds: the one nearest the crosshair (the police officer, left of centre)");
    aimassist::testSet(2, 0, 1, 12, 100, 100, false); frames(30);
    CHECK(lockIs(cop), "Hostile, Police & Gangs: the police officer, by the ped list's category");
    W[cop].deleted = true; frames(30);
    CHECK(!aimassist::testLocked(), "... but not the civilian");
    aimassist::testSet(2, 0, 2, 3, 100, 100, false); frames(30);
    CHECK(!aimassist::testLocked(), "a 3%% circle: the civilian is outside it");
    aimassist::testSet(2, 0, 2, 12, 100, 100, false); frames(30);
    CHECK(lockIs(civ), "12%%: the civilian");
    aimassist::testSet(2, 0, 2, 12, 20, 100, false); frames(30);
    CHECK(lockIs(civ), "Max Distance 20 m: the civilian 19 m away is in reach");
    W[civ].y = 222.f; frames(30);
    CHECK(!aimassist::testLocked(), "22 m away: out of reach");
    W[civ].y = 219.f;
    // Walls: a second civilian nearer the centre, behind a wall.
    const uint64_t hidden = ped("a_m_m_aa_touristhigh_mixed_mixed_high_00", 100.3f, 240.f);
    g_simBehindWall.insert(hidden);
    aimassist::testSet(2, 0, 2, 12, 100, 100, false); frames(30);
    CHECK(lockIs(hidden), "Line-of-Sight Check off: the one behind the wall (nearest the crosshair)");
    aimassist::testSet(2, 0, 2, 12, 100, 100, true); frames(30);
    CHECK(lockIs(civ), "on: the visible one instead");
    { const double t = g_simTime; frames(60); const int probes = countCalls("START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE", t);
      CHECK(probes <= 3 * 16 && probes >= 15, "at most three line-of-sight tests a look, 15 looks a second (%d in 1 s)", probes); }
    // Bullet mode.
    g_hp.erase(civ);
    aimassist::testSet(1, 1, 2, 12, 100, 100, true); frames(30);
    { const double t = g_simTime; shoot();
      const Call* b = lastCall("SHOOT_SINGLE_BULLET_BETWEEN_COORDS");
      CHECK(b && b->t >= t && uint32_t(b->cells[6]) == pistol && b->cells[7] == PLAYER && int(b->cells[4]) == 100,
            "Bullet: your pistol fires one bullet of 100 (chest) into the target, as your shot");
      CHECK(countCalls("SET_ENTITY_HEALTH", t) == 0 && aimassist::testInFlight() == 1, "nothing else yet: the shot is checked a moment later");
      frames(6); CHECK(countCalls("SET_ENTITY_HEALTH", t) == 0, "not after 0.1 s");
      frames(6); const Call* c = lastCall("SET_ENTITY_HEALTH");
      CHECK(c && c->t >= t && c->cells[0] == civ && int(c->cells[2]) == 100, "a bullet that didn't hurt: 100 taken after 0.15 s (%d)", c ? int(c->cells[2]) : -1);
      CHECK(aimassist::testInFlight() == 0, "and the shot is settled"); }
    g_simBulletsHit = true; g_hp[civ] = 200;
    { const double t = g_simTime; shoot(); frames(20);
      CHECK(g_hp[civ] == 100 && countCalls("SET_ENTITY_HEALTH", t) == 0, "a bullet that lands: nothing made up (health %d)", g_hp[civ]); }
    g_simBulletsHit = false; g_hp[civ] = 200;
    aimassist::testSet(1, 1, 2, 12, 100, 20, true); frames(30);
    { for (int i = 0; i < 3; ++i) { shoot(); frames(2); }
      frames(20);
      CHECK(g_hp[civ] == 140, "three shots in flight that all missed: 3 x 20 made up, not less (health %d)", g_hp[civ]); }
    // The menu open, no gun.
    g_hp[civ] = 200;
    tap(VK_F7); frames(10);
    { const double t = g_simTime; shoot(); frames(20);
      CHECK(countCalls("SHOOT_SINGLE_BULLET_BETWEEN_COORDS", t) == 0, "the menu open: your shots are your own"); }
    tap(VK_F7); frames(20);
    g_simCurrentWeapon = unarmed; frames(30);
    { const int ring = g_aimRingPx; const double t = g_simTime; shoot(); frames(20);
      CHECK(!aimassist::testLocked() && g_aimRingPx == ring && countCalls("SHOOT_SINGLE_BULLET_BETWEEN_COORDS", t) == 0,
            "no gun in your hands: no lock, no circle, no shot"); }
    g_simCurrentWeapon = pistol; frames(30);
    // Cost: 30 more people around.
    for (int i = 0; i < 30; ++i) ped("a_m_m_aa_touristhigh_mixed_mixed_high_00", 80.f + float(i % 10) * 4.f, 230.f + float(i / 10) * 8.f);
    auto perFrame = [&] { frames(30); const size_t n0 = g_calls.size(); frames(60); return double(g_calls.size() - n0) / 60.0; };
    aimassist::testSet(0, 0, 2, 12, 100, 100, true); const double off = perFrame();
    aimassist::testSet(1, 0, 2, 12, 100, 100, true); const double on = perFrame();
    if (getenv("KEROSENE_SIM_AIM_PROFILE")) { std::map<std::string, int> n; const size_t n0 = g_calls.size(); frames(60);
      for (size_t i = n0; i < g_calls.size(); ++i) ++n[g_calls[i].name];
      for (auto& [k, v] : n) if (v >= 60) printf("    %5.1f/frame %s\n", v / 60.0, k.c_str()); }
    CHECK(on - off < 60.0, "34 people around: %.0f natives a frame more with Aim Assist on (%.0f -> %.0f)", on - off, off, on);
    // Remember Options keeps it for phase 2; Turn Everything Off switches it off (checked after the save).
    aimassist::testSet(2, 0, 0, 12, 100, 100, false);
    W[foe].deleted = false; g_hp[foe] = 200; g_combat.insert({foe, PLAYER});
    frames(60 * 3);
    CHECK(lockIs(foe), "Direct Hit again, Hostile Only (kept for the next start)");
    // Everyone Ignores You (0.12.1, #207): someone already fighting you stops, and the flag goes to the player's index too.
    printf("== 0.12.1 Everyone Ignores You (#207)\n");
    { const double t = g_simTime;
      tap(VK_F7); frames(5);
      const bool on = open("Player") && open("Health & Abilities") && selectRow("Everyone Ignores You", 60);
      tap(VK_RETURN); frames(60);
      CHECK(on, "Player > Health & Abilities > Everyone Ignores You on");
      bool index = false; for (auto& c : g_calls) if (c.t >= t && c.name == "SET_EVERYONE_IGNORE_PLAYER" && c.cells.size() >= 2 && c.cells[0] < 32 && c.cells[1] == 1) index = true;
      CHECK(index, "the flag is set with the player's index (GTA V's argument), not only your ped");
      CHECK(!g_combat.count({foe, PLAYER}), "the one fighting you has stopped (its tasks cleared, you off its targets)");
      const double t2 = g_simTime; tap(VK_RETURN); frames(30);
      bool off = false; for (auto& c : g_calls) if (c.t >= t2 && c.name == "SET_EVERYONE_IGNORE_PLAYER" && c.cells.size() >= 2 && c.cells[0] < 32 && c.cells[1] == 0) off = true;
      CHECK(off, "off: given back, in both forms");
      tap(VK_F7); frames(5); }
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
static int wineRun(const std::string& mode) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    printf("== 0.12.1 Linux (Wine): %s\n", mode.c_str());
    for (const char* v : {"GAMESCOPE_WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP", "XDG_SESSION_TYPE", "WAYLAND_DISPLAY",
                          "PROTON_ENABLE_WAYLAND", "KEROSENE_SIM_WINE", "KEROSENE_SIM_WINE_WAYLAND"}) unsetenv(v);
    setenv("DISPLAY", ":0", 1);
    if (mode != "windows") setenv("KEROSENE_SIM_WINE", "9.0 (Staging)", 1);
    if (mode == "gamescope" || mode == "gamescope-set") { setenv("GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0", 1); setenv("XDG_CURRENT_DESKTOP", "gamescope", 1); }
    if (mode == "wayland" || mode == "driver") { setenv("XDG_SESSION_TYPE", "wayland", 1); setenv("WAYLAND_DISPLAY", "wayland-0", 1); setenv("XDG_CURRENT_DESKTOP", "GNOME", 1); }
    if (mode == "driver") setenv("KEROSENE_SIM_WINE_WAYLAND", "1", 1);
    const std::string reg = "Software\\Wine\\X11 Driver\\UseTakeFocus";
    if (mode == "gamescope-set") simRegistry()[reg] = "Y";
    auto noted = [](const char* s) { for (auto& n : g_notes) if (n.find(s) != std::string::npos) return true; return false; };
    auto logged = [](const char* s) { for (auto& l : g_logs) if (l.find(s) != std::string::npos) return true; return false; };
    const std::string sample = "kerosene.gg/download, or update.bat in the Kerosene folder (install.bat too)";
    if (mode == "windows") {
        CHECK(!wine::detected() && !wine::gamescope(), "Windows: no Wine");
        CHECK(wine::scripts(sample) == sample, "Windows: update.bat stays update.bat");
    } else {
        CHECK(wine::detected(), "Wine noticed (ntdll's wine_get_version)");
        CHECK(wine::scripts(sample) == "kerosene.gg/download, or update.sh in the Kerosene folder (install.sh too)",
              "under Wine the notifications name update.sh and install.sh: %s", wine::scripts(sample).c_str());
        CHECK(wine::gamescope() == (mode == "gamescope" || mode == "gamescope-set"), "Gamescope %s", wine::gamescope() ? "noticed" : "not there");
    }
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60 * 6);  // the ready notification and any Linux one, shown and gone (4.9 s) and the pixel after it
    if (mode == "windows") {
        CHECK(!logged("Linux: "), "Windows: no Linux log line");
        CHECK(simRegistry().empty(), "Windows: Wine's settings untouched");
    } else {
        CHECK(logged("Linux: Wine 9.0 (Staging) on Linux 6.12.0-sim"), "the log names Wine and the host");
    }
    if (mode == "gamescope") {
        CHECK(simRegistry().count(reg) && simRegistry()[reg] == "N", "Gamescope: UseTakeFocus=N set (it wasn't set)");
        CHECK(noted("Restart the game once"), "and the player is told to restart once");
    }
    if (mode == "gamescope-set") {
        CHECK(simRegistry()[reg] == "Y", "Gamescope: a UseTakeFocus already set is left alone");
        CHECK(!noted("UseTakeFocus"), "and nothing is said");
        CHECK(logged("UseTakeFocus is set (Y)"), "the log says what it is");
    }
    const bool tip = noted("PROTON_ENABLE_WAYLAND=1");
    if (mode == "wayland") {
        std::string ini; { FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "rb"); if (f) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) ini.append(b, n); fclose(f); } }
        const bool seen = ini.find("linux_wayland_tip=1") != std::string::npos;
        static bool second = getenv("KEROSENE_SIM_WINE_SECOND") != nullptr;
        if (!second) CHECK(tip && seen, "Wayland through XWayland: the borderless / PROTON_ENABLE_WAYLAND tip, once (settings.ini remembers)");
        else CHECK(!tip && seen, "the next start: no tip again");
    } else {
        CHECK(!tip, "%s: no Wayland tip", mode.c_str());
    }
    // The menu opened and closed: under Gamescope a pixel nobody sees for a moment after, so Gamescope shows the empty overlay.
    g_lingerPx = 0;
    tap(VK_F7); frames(60);
    const int open = g_lingerPx;
    tap(VK_F7); frames(60 * 2);
    const int after = g_lingerPx - open;
    const int lateBefore = g_lingerPx; frames(60); const int late = g_lingerPx - lateBefore;
    if (wine::gamescope()) {
        CHECK(open == 0, "Gamescope: no extra pixel while the menu is drawn (%d)", open);
        CHECK(after >= 18 && after <= 40, "the menu closed: the pixel for about 0.4 s after its last frame (%d frames)", after);
        CHECK(late == 0, "then nothing (%d)", late);
    } else {
        CHECK(open + after + late == 0, "%s: never an extra pixel (%d)", mode.c_str(), open + after + late);
    }
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

static int vjumpRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    for (const char* m : {"banshee", "dinghy", "lazer", "bati"}) g_vehKeys.insert(mkey(m));
    g_boats.insert(mkey("dinghy"));
    printf("== 0.11.0 Vehicle Jump\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    auto press = [](const char* label) { bool ok = selectRow(label, 80); tap(VK_RETURN); frames(3); return ok; };
    auto kicks = [](double t) { int k = 0; for (auto& c : g_calls) if (c.t >= t && c.name == "APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS") ++k; return k; };
    auto takeOffs = [](double t) { int k = 0; for (auto& c : g_calls) if (c.t >= t && c.name == "APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS" && c.cells.size() >= 9 && fcell(c.cells[4]) > 12.f) ++k; return k; };  // a 10 m take-off (14 m/s), not a top-up
    auto firstKick = [](double t) { for (auto& c : g_calls) if (c.t >= t && c.name == "APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS") return c.cells; return std::vector<uint64_t>{}; };
    // A hop: the highest the car got above the ground, over 3 s.
    auto hop = [](int vk) { float top = 0.f; if (vk) tap(vk); for (int i = 0; i < 180; ++i) { frame(); top = std::max(top, W[g_playerVeh].z - g_simCarGround); } return top; };
    auto lastLog = [](const char* s) { std::string r; for (auto& l : g_logs) if (l.find(s) != std::string::npos) r = l; return r; };
    g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, g_simCarGround, 0.f); g_simSeat = true; g_simCarPhys = true; frames(5);
    tap(VK_F7); frames(10);
    CHECK(open("Vehicle") && open("Vehicle Jump") && selectRow("Vehicle Jump Key", 80), "Vehicle > Vehicle Jump > Vehicle Jump Key");
    { auto t = simTexts(); CHECK(simCount(t, "-") >= 1 && simCount(t, "NEW") >= 1, "no key until you pick one (-), NEW"); }
    CHECK(selectRow("Vehicle Jump Height", 80), "Vehicle Jump Height");
    { auto t = simTexts(); CHECK(simCount(t, "3.0 m") >= 1, "3.0 m by default"); }
    // From the menu, at 3 m: the kick is sqrt(2 g h) up, in world directions, relative to the mass.
    double t = g_simTime;
    CHECK(selectRow("Vehicle Jump Height", 80), "Vehicle Jump Height"); tap(VK_UP); frames(2);  // the row above it ("Vehicle Jump" also starts two others)
    tap(VK_RETURN); frames(3);
    { auto c = firstKick(t); const float z = c.size() >= 9 ? fcell(c[4]) : 0.f;
      CHECK(c.size() >= 9 && std::fabs(z - std::sqrt(2.f * 9.81f * 3.f)) < 0.01f && c[6] == 0 && c[7] != 0 && fcell(c[3]) == 0.f,
            "a kick of %.2f m/s straight up (world), relative to the mass", z); }
    { float top = hop(0) ; for (float x : {top}) (void)x; }
    { std::string l = lastLog("vjump: 3.0 m asked"); float rose = 0.f; sscanf(l.c_str() + std::max<long>(0, long(l.find("rose ")) ), "rose %f", &rose);
      CHECK(!l.empty() && rose > 2.7f && rose < 3.3f, "the game took 67%% of the kick: topped up, it rose %.2f m (the log: %s)", rose, l.c_str()); }
    // The key: none yet, so J does nothing; bound to J, it jumps.
    tap(VK_F7); frames(5);
    t = g_simTime; tap('J'); frames(5);
    CHECK(kicks(t) == 0, "no key picked: J does nothing");
    tap(VK_F7); frames(5);
    CHECK(press("Vehicle Jump Key"), "Vehicle Jump Key");
    tap('J'); frames(5);
    CHECK(notedSince("Vehicle Jump: J", 0), "bound to J");
    tap(VK_F7); frames(5);
    { float top = hop('J'); CHECK(top > 2.7f && top < 3.3f, "J while driving: up %.2f m (3 m asked)", top); }
    g_simKickTake = 1.f;
    { double t1 = g_simTime; float top = hop('J'); CHECK(top > 2.8f && top < 3.3f && kicks(t1) <= 2, "a game that takes the whole kick: %.2f m, nothing added (%d pushes)", top, kicks(t1)); }
    g_simKickTake = 0.3f;
    { float top = hop('J'); const float most = std::pow(0.3f * 1.5f * std::sqrt(2.f * 9.81f * 3.f), 2.f) / (2.f * 9.81f);
      CHECK(top < most + 0.2f, "a game that takes only 30%%: at most half a kick more (%.2f m, cap %.2f m): never fired off", top, most); }
    g_simKickTake = 0.67f;
    // 10 m.
    tap(VK_F7); frames(5);
    CHECK(selectRow("Vehicle Jump Height", 80), "Vehicle Jump Height again");
    for (int i = 0; i < 14; ++i) { tap(VK_RIGHT); frames(1); }
    tap(VK_F7); frames(5);
    { float top = hop('J'); CHECK(top > 9.3f && top < 10.6f, "10 m asked: up %.2f m", top); }
    // In the air: nothing; twice within a second: one jump.
    tap('J'); frames(20);
    { double t1 = g_simTime; tap('J'); frames(3); CHECK(kicks(t1) == 0 && g_simCarAir, "in the air: no second kick"); }
    for (int i = 0; i < 240; ++i) frame();
    { double t1 = g_simTime; tap('J'); tap('J'); frames(3); CHECK(takeOffs(t1) == 1, "two presses at once: one jump (%d take-offs)", takeOffs(t1)); }
    for (int i = 0; i < 240; ++i) frame();
    // Who and what: a passenger, a boat, the Lazer (Emergency & Military), on foot, Noclip; a motorbike jumps.
    size_t n0 = g_notes.size(); g_simSeat = false; t = g_simTime; tap('J'); frames(3);
    CHECK(kicks(t) == 0 && notedSince("only the driver", n0), "a passenger: no jump, and it says why");
    g_simSeat = true;
    for (const char* m : {"dinghy", "lazer"}) {
        g_playerVeh = newEnt(1, mkey(m), 100.f, 200.f, g_simCarGround, 0.f); frames(3);
        n0 = g_notes.size(); t = g_simTime; tap('J'); frames(3);
        CHECK(kicks(t) == 0 && notedSince("not on boats, aircraft or trailers", n0), "%s: no jump, and it says why", m); }
    g_playerVeh = newEnt(1, mkey("bati"), 100.f, 200.f, g_simCarGround, 0.f); frames(3);
    { float top = hop('J'); CHECK(top > 9.3f, "a motorbike: the same height (%.2f m)", top); }
    noclip::setActive(true); frames(5);
    t = g_simTime; tap('J'); frames(3); CHECK(kicks(t) == 0, "in Noclip: nothing");
    noclip::setActive(false); frames(5);
    g_playerVeh = 0; frames(3);
    n0 = g_notes.size(); tap('J'); frames(3);
    CHECK(notedSince("get in a vehicle first", n0), "on foot: get in a vehicle first");
    // The Hotkeys page lists it, NEW.
    tap(VK_F7); frames(5); tap(VK_BACK); frames(3); tap(VK_BACK); frames(3);  // Vehicle Jump, Vehicle: home
    CHECK(open("Settings") && open("Hotkeys") && selectRow("Vehicle Jump", 40), "Settings > Hotkeys > Vehicle Jump");
    { auto tx = simTexts(); CHECK(simCount(tx, "J") >= 1, "shows J"); }
    tap(VK_F7); frames(40);
    { std::string all; FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char b[512]; while (f && fgets(b, sizeof b, f)) all += b; if (f) fclose(f);
      CHECK(all.find("vehicle_jump_key=J") != std::string::npos, "settings.ini: vehicle_jump_key=J"); }
    for (auto& [nm, ab] : g_argMismatch) { CHECK(false, "%s called with %d cells, NativeDB says %d", nm.c_str(), ab.first, ab.second); }
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ pad combos for every hotkey (0.11.0)
namespace noclip { bool active(); }
namespace ui { bool isOpen(); }
static bool g_simInView = false;  // ViceHook's gameInView: the game in plain view with another program in front
static BOOL simGameInViewFn() { return g_simInView ? TRUE : FALSE; }
// ------------------------------------------------------------------ 0.11.0: Key Bindings (KEROSENE_SIM_KEYBINDS=1, 2)
// Gamen0ut's #109 as merged: any key, a combination (Alt+G) or two pad buttons run a menu row with the menu closed; Esc
// gives no key; a hotkey, the emulator and ViceHook keep their keys; ViceHook's Reload Plugins key can be changed (and
// taken away: OptiScaler's overlay is on Insert too) through ViceHook 0.3.3's getHookKey / setHookKey.
namespace pads { extern bool g_simKeyFilter; extern std::vector<int> g_simBlocked; }
static int g_simVhKeys[2] = {0xC0, 0x2D};  // ` and Insert
static int g_simReloads = 0;
static int simGetHookKey(int w) { return w >= 0 && w < 2 ? g_simVhKeys[w] : -1; }
static BOOL simSetHookKey(int w, int vk) {
    if (w < 0 || w > 1 || vk < 0 || vk > 254) return FALSE;
    if (vk && g_simVhKeys[1 - w] == vk) return FALSE;
    g_simVhKeys[w] = vk;
    return TRUE;
}
static void simRequestReload() { ++g_simReloads; }
static int keybindsRun(int phase) {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    g_vehKeys.insert(mkey("banshee"));
    simGetPadState() = reinterpret_cast<FARPROC>(&simGetPadStateFn);
    simVhExports()["getHookKey"] = reinterpret_cast<FARPROC>(&simGetHookKey);
    simVhExports()["setHookKey"] = reinterpret_cast<FARPROC>(&simSetHookKey);
    simVhExports()["requestPluginReload"] = reinterpret_cast<FARPROC>(&simRequestReload);
    pads::g_simKeyFilter = true;
    const WORD kLB = 0x0100, kRB = 0x0200, kLeft = 0x0004, kX = 0x4000, kY = 0x8000;
    auto hold = [](WORD b) { g_simPadButtons = b; frames(3); };
    auto combo = [&](WORD first, WORD second) { hold(first); hold(WORD(first | second)); hold(first); hold(0); };
    auto withMod = [](int mod, int vk) {
        g_pending.push_back({mod, true}); frame();
        tap(vk);
        g_pending.push_back({mod, false}); frame();
    };
    auto readIni = [] { std::string all; FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char b[512];
                        while (f && fgets(b, sizeof b, f)) all += b; if (f) fclose(f); return all; };
    auto rowValue = [](const char* label) {
        auto t = simTexts(); for (size_t i = 1; i < t.size(); ++i) if (t[i] == label) return t[i - 1]; return std::string(); };
    auto crumb = [] { for (auto& x : simTexts()) if (x.rfind("HOME", 0) == 0) return x; return std::string(); };
    auto openMenu = [&] { if (!ui::isOpen()) { tap(VK_F7); frames(3); } };
    auto closeMenu = [&] { if (ui::isOpen()) { tap(VK_F7); frames(3); } };
    auto home = [&] { openMenu(); for (int i = 0; i < 8 && crumb() != "HOME"; ++i) { tap(VK_BACK); frames(2); } };
    auto noteAfter = [](size_t from, const char* s) { return notedSince(s, from); };
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(10);
    if (phase == 2) {
        printf("== 0.11.0 Key Bindings, session 2: kept in settings.ini\n");
        size_t n0 = g_notes.size();
        tap('G'); frames(2);
        CHECK(!noteAfter(n0, "God Mode:"), "G (In a Vehicle) does nothing on foot after a restart");
        g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true; frames(5);
        n0 = g_notes.size(); tap('G'); frames(2);
        CHECK(noteAfter(n0, "God Mode: on"), "and switches God Mode in a vehicle");
        g_playerVeh = 0; g_simSeat = false; frames(3);
        n0 = g_notes.size(); withMod(VK_MENU, 'G'); frames(2);
        CHECK(noteAfter(n0, "Run Speed: 1.25x"), "Alt+G still steps Run Speed");
        n0 = g_notes.size(); combo(kLB, kY); frames(3);
        CHECK(noteAfter(n0, "Super Jump: on"), "LB + Y still switches Super Jump");
        {   // Reset Kerosene with a ViceHook that reloads plugins (0.12.0, #101): the settings files moved aside, then the reload
        resetkero::testArmReset();
        const std::wstring dir = util::dataDir();
        util::writeFile(dir + L"settings.ini", "reset_marker=1\n");
        const int reloads = g_simReloads;
        if (ui::isOpen()) ui::close();
        frames(3);
        ui::open(); frames(5);
        size_t n = g_notes.size();
        CHECK(open("Settings") && open("Reset Kerosene") && selectRow("Reset Settings to Defaults", 20), "Reset Kerosene's page found");
        tap(VK_RETURN); frames(5); tap(VK_RETURN); frames(20);
        CHECK(!util::fileExists(dir + L"settings.ini") && g_simReloads == reloads + 1 && notedSince("Reloading Kerosene", n),
              "reset: settings.ini moved aside, then ViceHook asked to reload Kerosene (the defaults come with the reload)");
        util::holdFiles({dir + L"settings.ini", dir + L"training.ini", dir + L"bodyshape.ini"}, 0);
        if (ui::isOpen()) ui::close();
        frames(3);
    }
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    printf("== 0.11.0 Key Bindings: any key, a combination or two pad buttons run a menu row\n");
    home();
    CHECK(open("Settings") && open("Key Bindings"), "Settings > Key Bindings");
    CHECK(rowValue("Add Binding") == "0 / 30", "none yet (%s)", rowValue("Add Binding").c_str());
    // G for Player > God Mode.
    size_t n0 = g_notes.size();
    CHECK(selectRow("Add Binding", 10), "Add Binding");
    tap(VK_RETURN); frames(3);
    CHECK(notedSince("Go to the row you want", n0) && crumb() == "HOME  >  SETTINGS", "it says to go to the row, and goes back a page (%s)", crumb().c_str());
    { auto t = simTexts(); CHECK(simCount(t, "Enter: Bind This Row") == 1, "the footer: Enter: Bind This Row"); }
    tap(VK_BACK); frames(2);
    CHECK(open("Player") && selectRow("God Mode", 80), "a link still opens its page while picking: Player > God Mode");
    tap(VK_RETURN); frames(3);
    CHECK(rowValue("Add Binding") == "Key or 2 pad buttons...", "Key Bindings waits for the key (%s)", rowValue("Add Binding").c_str());
    n0 = g_notes.size(); tap('G'); frames(3);
    CHECK(notedSince("G now runs Player > God Mode", n0), "G now runs Player > God Mode");
    closeMenu();
    n0 = g_notes.size(); tap('G'); frames(2);
    CHECK(notedSince("God Mode: on", n0), "menu closed: G switches God Mode on (God Mode: on)");
    n0 = g_notes.size(); tap('G'); frames(2);
    CHECK(notedSince("God Mode: off", n0), "and off");
    pads::g_simBlocked.clear(); frames(2);
    CHECK(std::count(pads::g_simBlocked.begin(), pads::g_simBlocked.end(), int('G')) > 0, "Keep From Game: G is kept from the game");
    openMenu(); n0 = g_notes.size(); tap('G'); frames(2);
    CHECK(!notedSince("God Mode:", n0), "menu open: G does nothing");
    // Alt+G for Player > Run Speed (a number: it steps up, then back to its lowest).
    home();
    open("Settings"); open("Key Bindings"); selectRow("Add Binding", 10); tap(VK_RETURN); frames(2);
    tap(VK_BACK); frames(2);
    open("Player"); open("Movement"); CHECK(selectRow("Run Speed", 80), "Player > Movement > Run Speed");
    tap(VK_RETURN); frames(2);
    n0 = g_notes.size(); withMod(VK_MENU, 'G'); frames(3);
    CHECK(notedSince("Alt+G now runs Movement > Run Speed", n0), "Alt+G now runs Movement > Run Speed");
    closeMenu();
    n0 = g_notes.size(); withMod(VK_MENU, 'G'); frames(2);
    CHECK(notedSince("Run Speed: 1.25x", n0) && !notedSince("God Mode:", n0), "Alt+G: Run Speed 1.25x, God Mode untouched");
    for (int i = 0; i < 15; ++i) { withMod(VK_MENU, 'G'); frames(1); }
    n0 = g_notes.size(); withMod(VK_MENU, 'G'); frames(2);
    CHECK(notedSince("Run Speed: 1.00x", n0), "past 5x: back to 1x");
    n0 = g_notes.size(); withMod(VK_SHIFT, 'G'); frames(2);
    CHECK(notedSince("God Mode: on", n0), "Shift held (sprinting): G still runs its binding");
    tap('G'); frames(2);
    frames(2); pads::g_simBlocked.clear(); frame();
    CHECK(std::count(pads::g_simBlocked.begin(), pads::g_simBlocked.end(), int('G')) == 1, "Alt+G's G isn't kept without Alt held (G's is)");
    // Refused keys: a hotkey's, ViceHook's reload, W alone. Esc on a new binding: cancelled.
    home(); open("Settings"); open("Key Bindings");
    auto tryKey = [&](const char* row, int vk) {
        selectRow("Add Binding", 10); tap(VK_RETURN); frames(2); tap(VK_BACK); frames(2);
        open("Player"); open("Movement"); selectRow(row, 80); tap(VK_RETURN); frames(2); tap(vk); frames(3);
    };
    n0 = g_notes.size(); tryKey("Super Jump", VK_F11);
    CHECK(notedSince("F11 is the Noclip hotkey: pick another key", n0), "F11: the Noclip hotkey, refused");
    n0 = g_notes.size(); tryKey("Super Jump", VK_INSERT);
    CHECK(notedSince("Insert is ViceHook's plugin reload", n0), "Insert: ViceHook's plugin reload, refused");
    n0 = g_notes.size(); tryKey("Super Jump", 'W');
    CHECK(notedSince("W alone walks and drives", n0), "W alone: refused");
    n0 = g_notes.size(); tryKey("Super Jump", VK_ESCAPE);
    CHECK(notedSince("Key binding cancelled", n0), "Esc on a new binding: cancelled");
    // Two pad buttons: LB + Y for Player > Super Jump; the menu's RB + Left refused.
    n0 = g_notes.size();
    selectRow("Add Binding", 10); tap(VK_RETURN); frames(2); tap(VK_BACK); frames(2);
    open("Player"); open("Movement"); selectRow("Super Jump", 80); tap(VK_RETURN); frames(2); combo(kRB, kLeft); frames(3);
    CHECK(notedSince("RB + Left is the Open / Close Menu hotkey", n0) && ui::isOpen(), "RB + Left: the menu's, refused (and the menu stays open)");
    n0 = g_notes.size();
    selectRow("Add Binding", 10); tap(VK_RETURN); frames(2); tap(VK_BACK); frames(2);
    open("Player"); open("Movement"); selectRow("Super Jump", 80); tap(VK_RETURN); frames(2); combo(kLB, kY); frames(3);
    CHECK(notedSince("LB + Y now runs Movement > Super Jump", n0), "LB + Y now runs Movement > Super Jump");
    closeMenu();
    n0 = g_notes.size(); combo(kLB, kY); frames(3);
    CHECK(notedSince("Super Jump: on", n0), "menu closed: LB + Y switches Super Jump on");
    n0 = g_notes.size(); combo(kLB, kY); frames(3);
    CHECK(notedSince("Super Jump: off", n0), "and off");
    // A link: T opens the menu on Teleport. A row that asks for a name: Y opens the menu with the prompt.
    home();
    open("Settings"); open("Key Bindings"); selectRow("Add Binding", 10); tap(VK_RETURN); frames(2);
    tap(VK_BACK); frames(2);
    CHECK(selectRow("Teleport", 40), "Main Menu > Teleport");
    { auto t = simTexts(); CHECK(simCount(t, "Right: Bind This Page") == 1, "on a link the footer says Right: Bind This Page"); }
    tap(VK_RIGHT); frames(2);
    n0 = g_notes.size(); tap('T'); frames(3);
    CHECK(notedSince("T now runs Main Menu > Teleport", n0), "T now runs Main Menu > Teleport");
    selectRow("Add Binding", 10); tap(VK_RETURN); frames(2);  // Key Bindings was opened from the main menu: back there
    open("Teleport"); CHECK(selectRow("Go to Coordinates...", 40), "Teleport > Go to Coordinates...");
    tap(VK_RETURN); frames(2);
    n0 = g_notes.size(); tap('Y'); frames(3);
    CHECK(notedSince("Y now runs Teleport > Go to Coordinates...", n0), "Y now runs Teleport > Go to Coordinates...");
    home(); closeMenu();
    tap('T'); frames(3);
    CHECK(ui::isOpen() && crumb() == "HOME  >  TELEPORT", "menu closed: T opens the menu on Teleport (%s)", crumb().c_str());
    closeMenu();
    tap('Y'); frames(3);
    { auto t = simTexts(); CHECK(ui::isOpen() && simCount(t, "Coordinates X Y Z (or X Y):") == 1, "Y: the menu opens with the coordinates prompt"); }
    tap(VK_ESCAPE); frames(2);
    { auto t = simTexts(); CHECK(simCount(t, "Coordinates X Y Z (or X Y):") == 0, "Esc closes the prompt"); }
    closeMenu();
    // A binding's page: Esc gives no key; In a Vehicle; Try It.
    home(); open("Settings"); open("Key Bindings");
    CHECK(selectRow("G  Player > God Mode", 20), "the G binding's row");
    CHECK(rowValue("G  Player > God Mode") == "Always", "it runs Always (%s)", rowValue("G  Player > God Mode").c_str());
    tap(VK_RETURN); frames(2);
    CHECK(selectRow("Key", 10) && rowValue("Key") == "G", "Key: G");
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); tap(VK_ESCAPE); frames(3);
    CHECK(notedSince("Player > God Mode: no key or pad combo", n0) && rowValue("Key") == "-", "Esc: no key (%s)", rowValue("Key").c_str());
    CHECK(crumb() == "HOME  >  SETTINGS  >  KEY BINDINGS  >  KEY BINDING", "and the menu stays on the page (%s)", crumb().c_str());
    closeMenu(); n0 = g_notes.size(); tap('G'); frames(2);
    CHECK(!notedSince("God Mode:", n0), "G does nothing now");
    openMenu(); selectRow("Key", 10);
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); tap('G'); frames(3);
    CHECK(notedSince("G now runs Player > God Mode", n0), "G again");
    CHECK(selectRow("When", 10), "When");
    tap(VK_RIGHT); tap(VK_RIGHT); frames(2);
    CHECK(rowValue("When") == "In a Vehicle", "In a Vehicle (%s)", rowValue("When").c_str());
    CHECK(selectRow("Try It", 10), "Try It");
    n0 = g_notes.size(); tap(VK_RETURN); frames(2);
    CHECK(notedSince("God Mode: o", n0), "Try It runs it now");
    tap(VK_RETURN); frames(2);
    closeMenu(); n0 = g_notes.size(); tap('G'); frames(2);
    CHECK(!notedSince("God Mode:", n0), "on foot: G (In a Vehicle) does nothing");
    g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true; frames(5);
    n0 = g_notes.size(); tap('G'); frames(2);
    CHECK(notedSince("God Mode: o", n0), "in a vehicle: G switches God Mode");
    tap('G'); frames(2);
    g_playerVeh = 0; g_simSeat = false; frames(3);
    // A hotkey can't take a binding's key or pad combo.
    home(); open("Settings"); open("Hotkeys"); selectRow("Noclip", 40);
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); tap('G'); frames(3);
    CHECK(notedSince("G runs Player > God Mode: change that key binding first", n0), "Noclip on G: refused (a binding's)");
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); combo(kLB, kY); frames(3);
    CHECK(notedSince("LB + Y runs Movement > Super Jump: change that key binding first", n0), "Noclip on LB + Y: refused (a binding's)");
    // Reload Plugins: ViceHook's key, moved, taken away (OptiScaler), and a pad combo.
    CHECK(selectRow("Reload Plugins", 40) && rowValue("Reload Plugins") == "Insert", "Reload Plugins: Insert (%s)", rowValue("Reload Plugins").c_str());
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); tap(VK_HOME); frames(3);
    CHECK(g_simVhKeys[1] == VK_HOME && notedSince("Reload Plugins: Home (kept in ViceHook.ini)", n0), "moved to Home (ViceHook has it)");
    CHECK(selectRow("Ghost Observer", 40), "Ghost Observer");
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); tap(VK_INSERT); frames(3);
    CHECK(notedSince("Ghost Observer: Insert", n0), "Insert is free now: Ghost Observer takes it");
    selectRow("Reload Plugins", 40);
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); tap(VK_F11); frames(3);
    CHECK(g_simVhKeys[1] == VK_F11 && rowValue("Noclip") != "F11 (auto)" && rowValue("Noclip").find("(auto)") != std::string::npos,
          "F11 (Noclip's automatic key): the reload takes it, Noclip moves to %s", rowValue("Noclip").c_str());
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); tap(VK_ESCAPE); frames(3);
    CHECK(g_simVhKeys[1] == 0 && notedSince("Reload Plugins: no key", n0) && rowValue("Reload Plugins") == "-",
          "Esc: no key at all (for OptiScaler) (%s)", rowValue("Reload Plugins").c_str());
    n0 = g_notes.size(); tap(VK_RETURN); frames(2); combo(kLB, kX); frames(3);
    CHECK(notedSince("Reload Plugins: LB + X on a pad", n0), "Reload Plugins on LB + X");
    closeMenu();
    combo(kLB, kX); frames(3);
    CHECK(g_simReloads == 1, "menu closed: LB + X asks ViceHook to reload the plugins");

    home(); open("Settings"); open("Hotkeys"); selectRow("Reload Plugins", 40);
    n0 = g_notes.size(); tap(VK_RIGHT); frames(3);
    CHECK(notedSince("Insert is the Ghost Observer hotkey: Reload Plugins keeps its key", n0) && g_simVhKeys[1] == 0,
          "Right: Insert is Ghost Observer's now, so the reload keeps no key");
    // settings.ini
    { const std::string ini = readIni();
      CHECK(ini.find("keybind.1=G|none|2|1|player|God Mode|Player") != std::string::npos, "settings.ini: keybind.1=G|none|2|1|player|God Mode|Player");
      CHECK(ini.find("=Alt+G|none|0|1|player_movement|Run Speed|Movement") != std::string::npos, "settings.ini: Alt+G for Run Speed");
      CHECK(ini.find("=none|LB+Y|0|1|player_movement|Super Jump|Movement") != std::string::npos, "settings.ini: LB+Y for Super Jump");
      CHECK(ini.find("reload_plugins_pad=none") != std::string::npos && ini.find("reload_plugins_key") == std::string::npos,
            "settings.ini: reload_plugins_pad, and no reload_plugins_key (ViceHook keeps it)"); }
    // Delete a binding: the Y binding.
    home(); open("Settings"); open("Key Bindings");
    CHECK(selectRow("Y  Teleport > Go to Coordinates...", 20), "the Y binding");
    tap(VK_RETURN); frames(2); selectRow("Delete Binding", 20);
    n0 = g_notes.size(); tap(VK_RETURN); frames(3);
    CHECK(notedSince("Teleport > Go to Coordinates... no longer bound (Y)", n0) && crumb() == "HOME  >  SETTINGS  >  KEY BINDINGS",
          "Delete Binding (%s)", crumb().c_str());
    closeMenu(); tap('Y'); frames(3);
    CHECK(!ui::isOpen(), "Y does nothing now");
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

static int padKeysRun(int phase) {
    simGameInView() = reinterpret_cast<FARPROC>(&simGameInViewFn);
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    g_vehKeys.insert(mkey("banshee"));
    simGetPadState() = reinterpret_cast<FARPROC>(&simGetPadStateFn);
    const WORD kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008, kA = 0x1000, kB = 0x2000, kY = 0x8000,
               kLB = 0x0100, kRB = 0x0200;
    auto hold = [](WORD b) { g_simPadButtons = b; frames(3); };
    auto combo = [&](WORD first, WORD second) { hold(first); hold(WORD(first | second)); hold(first); hold(0); };
    auto readIni = [] { std::string all; FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char b[512];
                        while (f && fgets(b, sizeof b, f)) all += b; if (f) fclose(f); return all; };
    auto rowValue = [](const char* label) {  // the value drawn on the row with this label (selected or not)
        auto t = simTexts(); for (size_t i = 1; i < t.size(); ++i) if (t[i] == label) return t[i - 1]; return std::string(); };  // drawn before its label
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(10);
    if (phase == 2) {
        printf("== 0.11.0 pad combos, session 2: kept in settings.ini\n");
        combo(kLB, kRB); frames(5);
        CHECK(ui::isOpen(), "the menu opens on LB + RB, picked last session");
        combo(kLB, kRB); frames(5);
        combo(kLB, kDown); frames(5);
        CHECK(noclip::active(), "Noclip on LB + Down, picked last session");
        combo(kLB, kDown); frames(5);
        return g_fail ? 1 : 0;
    }
    printf("== 0.11.0 pad combos: every hotkey can be two pad buttons\n");
    combo(kRB, kLeft); frames(5);
    CHECK(ui::isOpen(), "RB + Left opens the menu (automatic)");
    { auto t = simTexts(); CHECK(simCount(t, "RB+Left: Close") == 1, "the footer: RB+Left: Close"); }
    CHECK(open("Settings") && open("Hotkeys") && selectRow("Noclip", 40), "Settings > Hotkeys > Noclip");
    // Picked with the pad: A on the row, then hold LB and press Down. The Down doesn't move the menu.
    size_t n0 = g_notes.size();
    hold(kA); hold(0);
    { auto t = simTexts(); CHECK(simCount(t, "Key or 2 pad buttons...") == 1, "the row waits for a key or two pad buttons"); }
    combo(kLB, kDown); frames(3);
    CHECK(notedSince("Noclip: LB + Down on a pad (with the menu closed)", n0), "LB + Down picked, and it says it runs with the menu closed");
    CHECK(selectedRow() == "Noclip", "the Down of the combo didn't move the menu (still on %s)", selectedRow().c_str());
    CHECK(rowValue("Noclip") == "F11 (auto) / LB+Down", "the row: %s", rowValue("Noclip").c_str());
    CHECK(rowValue("Open / Close Menu") == "F7 (auto) / RB+Left", "the menu's row: %s", rowValue("Open / Close Menu").c_str());
    // With the menu open, LB + Down moves the menu, not Noclip.
    combo(kLB, kDown); frames(3);
    CHECK(!noclip::active(), "menu open: LB + Down doesn't switch Noclip on");
    selectRow("Noclip", 40);
    // Refused: a pair another hotkey has, the menu's, ViceMenu's; a single button; B alone cancels.
    CHECK(selectRow("Ghost Observer", 40), "Ghost Observer");
    n0 = g_notes.size(); tap(VK_RETURN); combo(kLB, kDown);
    CHECK(notedSince("LB + Down is already Noclip: change that one first", n0), "a pair Noclip has: refused");
    n0 = g_notes.size(); tap(VK_RETURN); combo(kRB, kLeft);
    CHECK(notedSince("RB + Left is already Open / Close Menu", n0), "the menu's RB + Left: refused");
    n0 = g_notes.size(); tap(VK_RETURN); combo(kRB, kRight);
    CHECK(notedSince("RB + Right is ViceMenu's menu", n0), "RB + Right: ViceMenu's, refused");
    n0 = g_notes.size(); tap(VK_RETURN); hold(kY); hold(0);
    { auto t = simTexts(); CHECK(simCount(t, "Hold one, press another") == 1, "one button let go: hold one, press another"); }
    hold(kB); hold(0);
    CHECK(notedSince("Ghost Observer unchanged", n0) && selectedRow() == "Ghost Observer", "B alone cancels, and doesn't go back a page");
    // The triggers: LT + RT for First Person.
    CHECK(selectRow("First Person", 40), "First Person");
    n0 = g_notes.size(); tap(VK_RETURN);
    g_simPadLT = 255; frames(3); g_simPadRT = 255; frames(3); g_simPadLT = g_simPadRT = 0; frames(3);
    CHECK(notedSince("First Person: LT + RT on a pad", n0), "LT + RT (the triggers past half way)");
    // The menu's own combo: LB + RB. RB + Left is free again.
    CHECK(selectRow("Open / Close Menu", 40), "Open / Close Menu");
    n0 = g_notes.size(); hold(kA); hold(0); combo(kLB, kRB);  // with the pad: the footer shows the pad's hints
    CHECK(notedSince("Open / Close Menu: LB + RB on a pad", n0), "the menu moved to LB + RB");
    { auto t = simTexts(); CHECK(simCount(t, "LB+RB: Close") == 1, "the footer says LB+RB: Close"); }
    combo(kLB, kRB); frames(5);
    CHECK(!ui::isOpen(), "LB + RB closes it");
    combo(kRB, kLeft); frames(5);
    CHECK(!ui::isOpen(), "RB + Left doesn't open it any more");
    // Menu closed: the combos run their hotkeys.
    combo(kLB, kDown); frames(5);
    CHECK(noclip::active(), "menu closed: LB + Down switches Noclip on");
    combo(kLB, kDown); frames(5);
    CHECK(!noclip::active(), "and off");
    { const std::string ini = readIni();
      CHECK(ini.find("noclip_pad=LB+Down") != std::string::npos && ini.find("menu_pad=LB+RB") != std::string::npos &&
            ini.find("first_person_pad=LT+RT") != std::string::npos && ini.find("ghost_pad=none") != std::string::npos,
            "settings.ini: noclip_pad=LB+Down, menu_pad=LB+RB, first_person_pad=LT+RT, ghost_pad=none"); }
    // Vehicle Jump on RB + Y, from its own row on Vehicle > Vehicle Jump; a jump from the pad.
    g_playerVeh = newEnt(1, mkey("banshee"), 100.f, 200.f, 30.f, 0.f); g_simSeat = true; frames(5);
    combo(kLB, kRB); frames(5);
    tap(VK_BACK); frames(3); tap(VK_BACK); frames(3);
    CHECK(open("Vehicle") && open("Vehicle Jump") && selectRow("Vehicle Jump Key", 80), "Vehicle > Vehicle Jump > Vehicle Jump Key");
    n0 = g_notes.size(); tap(VK_RETURN); combo(kRB, kY);
    CHECK(notedSince("Vehicle Jump: RB + Y on a pad", n0), "Vehicle Jump on RB + Y");
    { double t = g_simTime; combo(kRB, kY); frames(3); CHECK(countCalls("APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS", t) >= 1, "RB + Y with the menu open (no menu button in it): the vehicle hops"); }
    // Right clears it.
    n0 = g_notes.size(); tap(VK_RIGHT); frames(3);
    CHECK(notedSince("Vehicle Jump cleared: no key", n0), "Right clears it: no key");
    { double t = g_simTime + 2.0; frames(130); combo(kRB, kY); frames(3); CHECK(countCalls("APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS", t) == 0, "cleared: RB + Y does nothing"); }
    combo(kLB, kRB); frames(5);
    g_playerVeh = 0; g_simSeat = false; frames(3);
    // - is Back too (0.11.0: builds with MFG Unlocker use Backspace), and so it can't be a hotkey.
    auto crumb = [] { for (auto& x : simTexts()) if (x.rfind("HOME", 0) == 0) return x; return std::string(); };
    if (!ui::isOpen()) { tap(VK_F7); frames(5); }
    for (int i = 0; i < 6 && crumb() != "HOME"; ++i) { tap(VK_BACK); frames(2); }  // to the main menu (it opens where it was left)
    CHECK(ui::isOpen() && open("Settings") && open("Hotkeys"), "Settings > Hotkeys (%s)", crumb().c_str());
    {
      tap(VK_OEM_MINUS); frames(3);
      CHECK(crumb() == "HOME  >  SETTINGS", "- goes back a page (%s)", crumb().c_str());
      CHECK(open("Hotkeys") && selectRow("Noclip", 40), "Hotkeys > Noclip again");
      // 0.11.0: picking a key, - (the menu's other Back key) cancels it and doesn't go back a page; Esc gives no key.
      n0 = g_notes.size(); tap(VK_RETURN); tap(VK_OEM_MINUS); frames(3);
      { auto t = simTexts(); CHECK(simCount(t, "Key or 2 pad buttons...") == 0 && crumb() == "HOME  >  SETTINGS  >  HOTKEYS" &&
                                   notedSince("Noclip unchanged", n0),
                                   "picking a key: - cancels (unchanged) and doesn't go back a page"); }
      n0 = g_notes.size(); tap(VK_RETURN); tap(VK_BACK); frames(3);
      CHECK(notedSince("Noclip unchanged", n0) && crumb() == "HOME  >  SETTINGS  >  HOTKEYS", "Backspace: the same");
      n0 = g_notes.size(); tap(VK_RETURN); tap(VK_ESCAPE); frames(3);
      CHECK(notedSince("Noclip: no key", n0) && !noclip::active() && crumb() == "HOME  >  SETTINGS  >  HOTKEYS",
            "Esc: no key (and the menu stays on Hotkeys)");
      CHECK(rowValue("Noclip") == "- / LB+Down", "the row: %s", rowValue("Noclip").c_str());
      { const std::string ini = readIni(); CHECK(ini.find("noclip_key=none") != std::string::npos, "settings.ini: noclip_key=none"); }
      tap(VK_F11); frames(3);
      CHECK(!noclip::active(), "F11 doesn't switch Noclip on any more");
      n0 = g_notes.size(); tap(VK_RIGHT); frames(3);
      CHECK(notedSince("Noclip cleared", n0) && rowValue("Noclip") == "F11 (auto)", "Right: back to automatic (%s)", rowValue("Noclip").c_str());
      n0 = g_notes.size(); tap(VK_RETURN); combo(kLB, kDown); frames(3);  // its pad combo back, for what follows
      CHECK(notedSince("Noclip: LB + Down on a pad", n0), "LB + Down again");
      { auto t = simTexts(); bool hint = false; for (auto& x : t) hint = hint || x == "Backspace / -: Back"; CHECK(hint, "the footer says Backspace / -: Back"); } }
    // Typing a name or a search: - is a dash, not Back.
    for (int i = 0; i < 6 && crumb() != "HOME"; ++i) { tap(VK_BACK); frames(2); }
    CHECK(open("Spawner") && open("Vehicle Spawner") && open("Search All Vehicles"), "Spawner > Vehicle Spawner > Search All Vehicles");
    tap(VK_RETURN); frames(2);
    { const std::string before = crumb(); tap('X'); tap(VK_OEM_MINUS); tap('Y'); frames(2);
      bool typed = false; for (auto& x : simTexts()) typed = typed || x.find("x-y") != std::string::npos;
      CHECK(typed && crumb() == before, "in a search box - types a dash (x-y), the page stays (%s)", crumb().c_str()); }
    tap(VK_ESCAPE); frames(2);
    tap(VK_F7); frames(5);
    // Another program in front (Discord on the other monitor), 0.11.0: the pad works the menu while ViceHook says the
    // game is in plain view, not while that program covers it.
    if (ui::isOpen()) { tap(VK_F7); frames(5); }
    simOtherInFront() = 1; g_simInView = false; frames(3);
    combo(kLB, kRB); frames(5);
    CHECK(!ui::isOpen(), "another program in front, covering the game: the pad doesn't open the menu");
    combo(kLB, kDown); frames(5);
    CHECK(!noclip::active(), "nor run a pad hotkey");
    g_simInView = true; frames(3);
    combo(kLB, kRB); frames(5);
    CHECK(ui::isOpen(), "the game in plain view (Discord on the other monitor): the pad opens the menu");
    { const std::string was = crumb(); hold(kB); hold(0); CHECK(crumb() != was && !crumb().empty(), "and works it: B goes back (%s -> %s)", was.c_str(), crumb().c_str()); }
    combo(kLB, kRB); frames(5);
    CHECK(!ui::isOpen(), "and closes it");
    combo(kLB, kDown); frames(5);
    CHECK(noclip::active(), "a pad hotkey works too (Noclip on LB + Down)");
    combo(kLB, kDown); frames(5);
    simOtherInFront() = 0; g_simInView = false; frames(3);
    combo(kLB, kRB); frames(5);
    CHECK(ui::isOpen(), "the game in front again: as before");
    combo(kLB, kRB); frames(5);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ 0.11.1 mission replay / Mission Launcher (KEROSENE_SIM_MISSION=1)
namespace mission {
struct Entry {
    std::string chapter, name, description, missionId;
    uint32_t scriptHash = 0;
    bool tutorial = false;
    bool nonReplayable = false;
};
void load();
void tick(double now);
bool busy();
const char* stageName();
int lastError();
int launchedOk();
int abortedCount();
int failures();
int medalsUnlocked();
bool requestLaunch(int index);
bool requestShuffled();
size_t shufflePoolSize();
size_t shuffleRemaining();
bool pauseAction(int action);
void abort();
void refreshStatus();
std::string status();
std::string detail();
std::string engineDetail();
const std::vector<Entry>& catalog();
std::vector<std::string> chapters();
std::vector<int> filterIndices(const std::string& chapter, const std::string& search);
std::vector<uint32_t> candidatesFor(const Entry& e);
void simReset();
void simConfigure(bool supported, bool active, uint32_t activeHash, uint32_t replayFlags, int invokeError, uint32_t resolvedHash);
void simSetStatus(bool active, uint32_t activeHash, uint32_t replayFlags);
void simSetInvoke(int invokeError, uint32_t resolvedHash, int smState, bool mrsFound, bool guidResolved);
void simSetFilter(int chapterIdx, const std::string& search);
int simPauseActionCount();
int simPauseActionAt(int i);
}

static int missionRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(60);
    printf("== Mission Launcher catalog, search and state machine\n");
    mission::simReset();
    mission::load();
    {
        const auto& cat = mission::catalog();
        const auto chs = mission::chapters();
        CHECK(cat.size() == 145, "missions.txt loaded 145 missions (%zu)", cat.size());
        CHECK(chs.size() == 7 && chs[0] == "All" && chs[1] == "Chapter 1" && chs[6] == "Other / Story", "chapters: All + 5 chapters + Other / Story (%zu)", chs.size());
        const mission::Entry* prolo = nullptr;
        const mission::Entry* parent = nullptr;
        for (const auto& e : cat) {
            if (e.missionId == "INT_PROLO") prolo = &e;
            if (e.missionId == "CTI_PIL_RD_BC_PARENT") parent = &e;
        }
        CHECK(prolo && prolo->name == "Prologue" && prolo->scriptHash == 0xB5DDD565u && prolo->chapter == "Chapter 1",
              "Prologue: Chapter 1, script 0xB5DDD565 (%s)", prolo ? prolo->name.c_str() : "missing");
        if (prolo) {
            const auto c = mission::candidatesFor(*prolo);
            CHECK(!c.empty() && c[0] == joaat("INT_PROLO") && std::find(c.begin(), c.end(), 0xB5DDD565u) != c.end(),
                  "Prologue candidates start with the mission-id hash and include the script hash (%zu)", c.size());
        }
        if (parent) {
            const auto c = mission::candidatesFor(*parent);
            CHECK(std::find(c.begin(), c.end(), joaat("CTI_PIL_RD_BC_PARENT")) != c.end() &&
                  std::find(c.begin(), c.end(), joaat("CTI_PIL_RD_BC")) != c.end(),
                  "_PARENT mission resolves both parent and stripped-id candidates");
        }
        const auto ch1 = mission::filterIndices("Chapter 1", "");
        CHECK(ch1.size() == 32, "Chapter 1 filter has 32 missions (%zu)", ch1.size());
        const auto ch2 = mission::filterIndices("Chapter 2", "");
        CHECK(ch2.size() == 24, "Chapter 2 filter has 24 missions (%zu)", ch2.size());
        bool allCh2 = true; for (int i : ch2) allCh2 = allCh2 && cat[size_t(i)].chapter == "Chapter 2";
        CHECK(allCh2, "every Chapter 2 row is in Chapter 2");
        const auto searchName = mission::filterIndices("All", "prologue");
        const auto searchDesc = mission::filterIndices("All", "prison counselor");
        const auto searchId = mission::filterIndices("All", "int_prolo");
        const auto searchHex = mission::filterIndices("All", "0xb5ddd565");
        const auto searchNone = mission::filterIndices("Chapter 2", "prologue");
        CHECK(searchName.size() == 2 && searchId.size() == 1 && searchHex.size() == 1 && searchDesc.size() == 1 && searchNone.empty(),
              "search by name/description/id/0x hash (%zu/%zu/%zu/%zu) and chapter+search mismatch (%zu)",
              searchName.size(), searchDesc.size(), searchId.size(), searchHex.size(), searchNone.size());
        CHECK(prolo && prolo->tutorial == false && !prolo->description.empty(), "entry metadata parsed");
        bool hasTutorial = false; for (const auto& e : cat) hasTutorial = hasTutorial || e.tutorial;
        CHECK(hasTutorial, "Free-Roam Tutorial flags detected from descriptions");
    }
    // Missing missions.txt falls back to the compiled copy.
    {
        const std::string path = g_root + "mods/Kerosene/missions.txt";
        const std::string bak = path + ".bak";
        rename(path.c_str(), bak.c_str());
        mission::load();
        CHECK(mission::catalog().size() == 145, "missing missions.txt uses the built-in fallback (%zu)", mission::catalog().size());
        rename(bak.c_str(), path.c_str());
        mission::load();
        CHECK(mission::catalog().size() == 145, "missions.txt reloaded (%zu)", mission::catalog().size());
    }
    // Full async state machine with the simulator's replay service.
    {
        mission::simReset();
        mission::load();
        mission::simConfigure(true, false, 0, 0, 0, 0);
        mission::tick(g_simTime);  // baseline in free roam
        int prolo = -1;
        for (size_t i = 0; i < mission::catalog().size(); ++i)
            if (mission::catalog()[i].missionId == "INT_PROLO") prolo = int(i);
        CHECK(prolo >= 0 && mission::requestLaunch(prolo), "requestLaunch accepted Prologue");
        CHECK(mission::busy() && std::string(mission::stageName()) == "Preparing", "state: Preparing (%s)", mission::stageName());
        mission::tick(g_simTime + 0.016);
        CHECK(mission::busy() && std::string(mission::stageName()) == "Invoking", "state: Invoking (%s)", mission::stageName());
        mission::tick(g_simTime + 0.032);
        CHECK(mission::busy() && std::string(mission::stageName()) == "Waiting", "state: Waiting for Replay Sandbox (%s)", mission::stageName());
        CHECK(mission::detail().find("0") != std::string::npos, "telemetry reports the session (%s)", mission::detail().c_str());
        const uint32_t proloHash = joaat("INT_PROLO");
        mission::simSetStatus(true, proloHash, 1);
        mission::tick(g_simTime + 0.048);
        CHECK(!mission::busy() && mission::launchedOk() == 1 && mission::lastError() == 0, "replay live: launchedOk=1, idle");
        CHECK(mission::status().find("Replay LIVE") != std::string::npos, "status shows Replay LIVE (%s)", mission::status().c_str());
        mission::abort();
        CHECK(mission::abortedCount() == 1 && mission::simPauseActionCount() == 1 && mission::simPauseActionAt(0) == 3,
              "abort sent Quit Mission (pause action 3) and counted it");
        mission::refreshStatus();
        CHECK(mission::status() == "Idle", "status back to Idle (%s)", mission::status().c_str());
    }
    // Active mission before launch: PreClean asks the game to quit it first, then launches.
    {
        mission::simReset();
        mission::simConfigure(true, false, 0, 0, 0, 0);
        mission::tick(g_simTime);
        mission::simSetStatus(true, 0x12345678u, 0);
        int prolo = 0;
        CHECK(mission::requestLaunch(prolo), "requestLaunch while a story mission is active");
        mission::tick(g_simTime + 0.016);
        CHECK(mission::simPauseActionCount() == 1 && mission::simPauseActionAt(0) == 3 && mission::busy() &&
              std::string(mission::stageName()) == "Preparing",
              "pre-clean sent Quit Mission and waits for the active mission to clear");
        mission::tick(g_simTime + 0.032);
        CHECK(std::string(mission::stageName()) == "Invoking", "after the quit settles the launch proceeds (%s)", mission::stageName());
        mission::tick(g_simTime + 0.048);
        CHECK(std::string(mission::stageName()) == "Waiting", "and invokes the replay service");
        mission::abort();
        CHECK(!mission::busy(), "abort cancels the pending launch");
    }
    // Errors and timeout.
    {
        mission::simReset();
        mission::simConfigure(true, false, 0, 0, 9, 0);
        mission::tick(g_simTime);
        CHECK(mission::requestLaunch(0), "requestLaunch for error test");
        mission::tick(g_simTime + 0.016);
        mission::tick(g_simTime + 0.032);
        CHECK(!mission::busy() && mission::lastError() == 9 && mission::failures() == 1, "GUID resolve error 9 reported (%d)", mission::lastError());
        CHECK(mission::status().find("Error:") != std::string::npos, "status shows the error (%s)", mission::status().c_str());
        mission::simReset();
        mission::simConfigure(true, false, 0, 0, 0, 0xCAFEBABEu);
        mission::tick(g_simTime);
        CHECK(mission::requestLaunch(0), "requestLaunch for timeout test");
        mission::tick(g_simTime + 0.016);
        mission::tick(g_simTime + 0.032);
        mission::tick(g_simTime + 0.048);
        CHECK(std::string(mission::stageName()) == "Waiting", "waiting for replay state");
        for (int i = 0; i < 721 && mission::busy(); ++i) mission::tick(g_simTime + 0.1 + i * 0.016);
        CHECK(!mission::busy() && mission::lastError() == 11 && mission::failures() == 1, "timeout after 720 ticks reports error 11 (%d)", mission::lastError());
    }
    // Shuffle bag draws from the filter and does not repeat until exhausted.
    {
        mission::simReset();
        mission::load();
        mission::simConfigure(true, false, 0, 0, 0, 0);
        mission::tick(g_simTime);
        mission::simSetFilter(1, "");  // Chapter 1
        CHECK(mission::shufflePoolSize() == 32 && mission::shuffleRemaining() == 32, "shuffle pool follows the Chapter 1 filter");
        for (int i = 0; i < 32; ++i) {
            CHECK(mission::requestShuffled() && mission::busy(), "shuffle draw %d started a launch", i + 1);
            CHECK(mission::shuffleRemaining() == size_t(31 - i), "shuffle bag remaining %zu", mission::shuffleRemaining());
            mission::abort();
            CHECK(!mission::busy(), "pending shuffled launch cancelled");
        }
        CHECK(mission::shuffleRemaining() == 0, "32 draws exhaust the Chapter 1 shuffle bag");
        CHECK(mission::requestShuffled() && mission::shuffleRemaining() == 31, "the 33rd draw reshuffles the bag (31 remain)");
        mission::abort();
    }
    // Confirmation + menu flow in the real menu.
    {
        mission::simReset();
        mission::load();
        mission::simConfigure(true, false, 0, 0, 0, 0);
        mission::tick(g_simTime);
        tap(VK_F7); frames(10);
        CHECK(open("Mission"), "opened Mission");
        CHECK(selectRow("Mission Launcher", 40), "found Mission Launcher link");
        tap(VK_RETURN); frames(3);
        CHECK(selectRow("Mission Status", 40), "Mission Launcher has a live Status row");
        CHECK(selectRow("Launch Next Shuffled Mission", 60), "Mission Launcher has shuffled launch");
        CHECK(selectRow("Chapter Filter", 60), "Mission Launcher has Chapter Filter");
        CHECK(selectRow("Search Missions...", 60), "Mission Launcher has mission search");
        CHECK(selectRow("[Chapter 1] Prologue", 80), "catalog row [Chapter 1] Prologue is listed");
        size_t n0 = g_notes.size();
        tap(VK_RETURN); frames(2);
        CHECK(!mission::busy() && notedSince("back up your saves first", n0), "first press only arms and warns about story progress/saves");
        tap(VK_RETURN); frames(2);
        CHECK(mission::busy() || mission::launchedOk() == 1, "second press launches the mission");
        const uint32_t proloHash = joaat("INT_PROLO");
        mission::simSetStatus(true, proloHash, 1);
        frames(4);
        CHECK(mission::launchedOk() >= 1 && notedSince("Mission replay started", 0), "replay started and notified");
        CHECK(selectRow("Abort / Quit Active Mission", 400), "found abort row");
        tap(VK_RETURN); frames(3);
        CHECK(mission::abortedCount() >= 1 && mission::simPauseActionCount() >= 1 && mission::simPauseActionAt(mission::simPauseActionCount() - 1) == 3,
              "abort row sent Quit Mission");
    }
    printf("== native argument counts vs NativeDB\n");
    CHECK(g_argMismatch.empty(), "every native call pushed the cell count the NativeDB lists");
    for (auto& [nm, pe] : g_argMismatch) printf("    %s: pushed %d, expected %d\n", nm.c_str(), pe.first, pe.second);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------------ the whole menu tree, for a review (KEROSENE_SIM_DUMP)
void menuDump();  // dump_test.cpp
void menuExportJson(const char* path);
static int dumpRun() {
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.f; W[PLAYER] = pl;
    g_pedOk.insert(PLAYER_KEY);
    FILE* vf = fopen("/tmp/veh_names.txt", "r"); char buf[256];
    while (vf && fgets(buf, sizeof buf, vf)) { std::string s(buf); while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back(); g_vehKeys.insert(mkey(s)); }
    if (vf) fclose(vf);
    const bool json = std::string(getenv("KEROSENE_SIM_DUMP")) == "json";
    if (json) {  // 0.12.0, for the website: the game has every model in Kerosene's lists, as on a real install
        for (const char* list : {"vehicles.txt", "peds.txt", "objects.txt"}) {
            FILE* lf = fopen((g_root + "mods/Kerosene/" + list).c_str(), "r");
            while (lf && fgets(buf, sizeof buf, lf)) {
                std::string s(buf);
                if (s.empty() || s[0] == '#') continue;
                const size_t a = s.find('|');
                if (a == std::string::npos) continue;
                std::string m = s.substr(a + 1, s.find('|', a + 1) == std::string::npos ? std::string::npos : s.find('|', a + 1) - a - 1);
                while (!m.empty() && (m.back() == '\n' || m.back() == '\r' || m.back() == ' ')) m.pop_back();
                const uint64_t k = mkey(m);
                if (std::string(list) == "vehicles.txt") g_vehKeys.insert(k);
                else if (std::string(list) == "peds.txt") g_pedOk.insert(k);
                else g_objKeys.insert(k);
            }
            if (lf) fclose(lf);
        }
    }
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    frames(json ? 240 : 60);
    if (json) {
        const char* out = getenv("KEROSENE_SIM_MENU_JSON");
        menuExportJson(out && *out ? out : "menu.json");
        return 0;
    }
    menuDump();
    if (const char* d = getenv("KEROSENE_SIM_DUMP"); d && std::string(d) == "shots") {  // pictures of the main pages (render.py)
        tap(VK_F7); frames(20);
        shot("menu_home");
        // the holiday banner at a few moments
        for (double at : {105.5, 110.0, 112.5, 114.5}) {  // the sim's clock starts at 100 s
            while (g_simTime < at) frame();
            char nm[32];
            snprintf(nm, sizeof nm, "xmas_%05.1f", at);
            shot(nm);
        }
        const char* pages[] = {"Player", "Weapons", "Vehicle", "Teleport", "Spawner", "World", "NPC Inspector", "Visuals",
                               "Creator & Freecam", "Settings"};
        for (const char* pg : pages) {
            if (!open(pg)) continue;
            frames(2);
            std::string n = std::string("menu_") + pg;
            for (char& c : n) if (c == ' ' || c == '&') c = '_';
            shot(n);
            tap(VK_BACK); frames(3);
        }
    }
    return 0;
}

int simPedAttr(int which) { auto f = g_pedAttr.find({g_playerPed, which}); return f != g_pedAttr.end() ? f->second : 0; }
void trainingTest(int phase, void (*frames)(int));
void hashTest(int phase, void (*frames)(int));
// Spawn by Hash's test (hashspawn_test.cpp): what the game has, and what it was asked.
void simAddObjectModel(uint64_t key) { g_objKeys.insert(key); }
void simAddWeapon(uint32_t hash) { g_weaponOk.insert(hash); }
void simAddLazyPed(uint64_t key) { g_lazyPeds.insert(key); }
void simSetItemSlot(uint32_t item, uint32_t slot) { g_simItemSlot[item] = slot; }
int simCalls(const char* name) { return countCalls(name); }
bool simEntityExists(uint64_t id) { return alive(id); }
uint64_t simLastEntity(int kind) { uint64_t last = 0; for (auto& [id, e] : W) if (e.kind == kind && alive(id) && id > last) last = id; return last; }

int main() {
    for (auto& n : kNDB) g_ndb[n.id] = &n;
    if (const char* phase = getenv("KEROSENE_SIM_TRAINING")) {
        Ent player;
        player.model = PLAYER_KEY;
        W[PLAYER] = player;
        g_pedOk.insert(PLAYER_KEY);
        DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
        frames(60);
        trainingTest(atoi(phase), frames);
        // The attribute and statistic natives Training calls, against the NativeDB's cell counts.
        for (auto& [name, pe] : g_argMismatch) printf("    %s: pushed %d, expected %d\n", name.c_str(), pe.first, pe.second);
        if (!g_argMismatch.empty()) return 1;
        const char* used[] = {"_0x0CDE8ACB5D22736D", "_0x5BEA2E0B99571F5A", "_0xC9441974E6FA0BD7", "GET_ATTRIBUTE_RANK",
                              "SET_ATTRIBUTE_BASE_RANK", "STAT_ID_IS_VALID"};
        for (const char* n : used)
            if (atoi(phase) == 1 && !countCalls(n)) { printf("    training never called %s\n", n); return 1; }
        printf("Training natives: every call pushed the cell count the NativeDB lists\n");
        return 0;
    }
    if (const char* phase = getenv("KEROSENE_SIM_HASH")) {
        Ent player;
        player.model = PLAYER_KEY;
        W[PLAYER] = player;
        g_pedOk.insert(PLAYER_KEY);
        g_vehKeys.insert(mkey("banshee"));
        g_pedOk.insert(mkey("crr_caiman_spectacled_m_00"));
        DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
        frames(60);
        hashTest(atoi(phase), frames);
        // The Mod Shop's fit pushes four cells on purpose (vehicle, item, false: vehcustom.cpp, checked in game), one more
        // than the NativeDB lists: Fit to Your Vehicle goes through it. Any other mismatch fails.
        g_argMismatch.erase("_0xF8D9720AB9633C40");
        for (auto& [name, pe] : g_argMismatch) printf("    %s: pushed %d, expected %d\n", name.c_str(), pe.first, pe.second);
        if (!g_argMismatch.empty()) return 1;
        printf("Spawn by Hash natives: every call pushed the cell count the NativeDB lists\n");
        return 0;
    }
    if (getenv("KEROSENE_SIM_DUMP")) return dumpRun();
    if (const char* pk = getenv("KEROSENE_SIM_PADKEYS")) return padKeysRun(atoi(pk));
    if (const char* kb = getenv("KEROSENE_SIM_KEYBINDS")) return keybindsRun(atoi(kb));
    if (const char* w = getenv("KEROSENE_SIM_WINE_RUN")) return wineRun(w);
    if (const char* a = getenv("KEROSENE_SIM_AIM")) return aimRun(atoi(a));
    if (getenv("KEROSENE_SIM_VJUMP")) return vjumpRun();
    if (const char* u = getenv("KEROSENE_SIM_UPDATE")) return updateRun(u);
    if (getenv("KEROSENE_SIM_GRIP")) return gripRun();
    if (const char* l = getenv("KEROSENE_SIM_LAYER")) return larpRun(l);
    if (getenv("KEROSENE_SIM_TP")) return tpRun();
    if (getenv("KEROSENE_SIM_PAD")) return padRun();
    if (const char* r = getenv("KEROSENE_SIM_REMEMBER")) return rememberRun(atoi(r));
    if (getenv("KEROSENE_SIM_HEAT")) return heatRun();
    if (getenv("KEROSENE_SIM_HEALTH")) return healthRun();
    if (getenv("KEROSENE_SIM_JUMP")) return jumpRun();
    if (getenv("KEROSENE_SIM_AMMO")) return ammoRun();
    if (const char* e = getenv("KEROSENE_SIM_EJECTION")) return ejectionRun(atoi(e));
    if (getenv("KEROSENE_SIM_DRIVE")) return driveRun();
    if (getenv("KEROSENE_SIM_DELETE")) return deleteRun();
    if (getenv("KEROSENE_SIM_SHOP")) return shopRun();
    if (getenv("KEROSENE_SIM_MISSION")) return missionRun();
    if (const char* nn = getenv("KEROSENE_SIM_NEW")) return newRun(atoi(nn));
    // fake game content
    FILE* vf = fopen("/tmp/veh_names.txt", "r"); char buf[256];
    while (fgets(buf, sizeof buf, vf)) { std::string s(buf); while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back(); g_vehKeys.insert(mkey(s)); }
    fclose(vf);
    g_boats.insert(mkey("dinghy")); g_boats.insert(mkey("speeder700gt")); g_boats.insert(mkey("contender"));
    const char* kits = getenv("KEROSENE_SIM_KITS");  // a private copy of the ped name list (default /tmp/kits.txt)
    FILE* kf = fopen(kits && *kits ? kits : "/tmp/kits.txt", "r");
    while (fgets(buf, sizeof buf, kf)) { std::string s(buf); while (!s.empty() && (s.back() == '\n')) s.pop_back(); uint64_t k = mkey(s); if (k % 3 != 0) g_pedOk.insert(k); }  // ~2/3 accepted
    fclose(kf);
    // the animals (0.10.0): real models, all accepted here. From the repo's peds.txt, not the copy under test, so an old
    // peds.txt in the mods folder can't make the fake game reject them.
    if (FILE* pf = fopen("../../data/peds.txt", "r")) {
        while (fgets(buf, sizeof buf, pf)) {
            std::string s(buf);
            if (s.rfind("Animals/", 0) != 0) continue;
            const size_t a = s.find('|'), b = s.find('|', a + 1);
            g_pedOk.insert(mkey(s.substr(a + 1, b - a - 1)));
        }
        fclose(pf);
    }
    g_pedOk.insert(PLAYER_KEY);
    Ent pl; pl.model = PLAYER_KEY; pl.x = 100; pl.y = 200; pl.z = 30; pl.h = 0.5f; W[PLAYER] = pl;
    uint64_t someKit = 0; for (uint64_t k : g_pedOk) if (k != PLAYER_KEY) { someKit = k; break; }
    for (int i = 0; i < 5; ++i) newEnt(0, someKit, 105.f + i, 203.f, 30.f, 0.f);
    for (int i = 0; i < 3; ++i) newEnt(1, mkey("banshee"), 110.f + i * 4, 190.f, 30.f, 0.f);

    printf("== boot\n");
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);
    DllMain((HMODULE)0x5000, DLL_PROCESS_ATTACH, nullptr);  // issue #9: the host starts the plugin's scripts a second time
    frames(5);
    CHECK(!g_notes.empty() && g_notes[0].find("ready") != std::string::npos, "startup notification: %s", g_notes.empty() ? "-" : g_notes[0].c_str());
    { int readyNotes = 0, readyLogs = 0, listLogs = 0;
      for (auto& n : g_notes) readyNotes += n.find("ready") != std::string::npos;
      for (auto& l : g_logs) { readyLogs += l.find(" ready (game ") != std::string::npos; listLogs += l.find("vehicles.txt: ") != std::string::npos; }
      CHECK(readyNotes == 1 && readyLogs == 1 && listLogs == 1, "started twice, ran once: %d ready notification, %d ready log line, %d vehicles.txt load", readyNotes, readyLogs, listLogs); }
    CHECK(!g_handlers.empty(), "keyboard handler registered");
    { int live = 0; for (Script* s : g_scripts) live += !s->done;
      CHECK(live == 2, "two script fibers run (UI + worker); the second start of each stopped (%d live of %zu)", live, g_scripts.size()); }

    printf("== model validation in the background\n");
    frames(120);
    int vchk = 0, pchk = 0; for (auto& k : g_calls) { if (k.name == "IS_MODEL_A_VEHICLE") ++vchk; if (k.name == "IS_MODEL_A_PED") ++pchk; }
    CHECK(vchk >= 327, "every vehicle checked (%d IS_MODEL_A_VEHICLE calls)", vchk);
    CHECK(pchk >= 2319, "every ped checked (%d IS_MODEL_A_PED calls)", pchk);
    { const Call* c = lastCall("IS_MODEL_A_PED"); CHECK(c && c->cells.size() == 1 && (c->cells[0] >> 32) != 0, "model natives get the full 64-bit key (0x%016llX)", c ? (unsigned long long)c->cells[0] : 0ull); }

    printf("== menu open, home\n");
    tap(VK_F7); frames(20);
    shot("01_home");
    CHECK(g_block & VH_BLOCK_KEYBOARD, "game keyboard blocked while the menu is open");
    int before = g_drawCount; (void)before;
    int d = drawsThisFrame();
    CHECK(d > 50 && d < 900, "draw calls per frame with the menu open: %d", d);

    printf("== the holiday banner: pictures, at most 20 changes a second, still with Snow off (0.11.0)\n");
    {   // How often the draw list changes in 2 s with the menu open and resting: each change is a repaint of the overlay.
        auto changes = [](double secs) {
            std::string last;
            int n = -1;
            const double end = g_simTime + secs;
            while (g_simTime < end) {
                char* buf = nullptr; size_t len = 0;
                g_drawOut = open_memstream(&buf, &len);
                frame();
                fclose(g_drawOut); g_drawOut = nullptr;
                std::string now(buf, len); free(buf);
                if (now != last) { ++n; last.swap(now); }
            }
            return n;
        };
        int imgs = 0;
        { char* buf = nullptr; size_t len = 0; g_drawOut = open_memstream(&buf, &len); frame(); fclose(g_drawOut); g_drawOut = nullptr;
          std::string all(buf, len); free(buf);
          for (size_t p = all.find("xmas/"); p != std::string::npos; p = all.find("xmas/", p + 1)) ++imgs; }
        CHECK(imgs >= 40, "the Christmas banner draws its pictures (%d)", imgs);
        const int still0 = changes(2.0);
        CHECK(still0 == 0, "0.11.1: Snow is off by default: nothing changes while you rest (%d changes in 2 s)", still0);
        CHECK(open("Settings") && open("Appearance") && selectRow("Snow", 40), "Settings > Appearance > Snow");
        tap(VK_RETURN); frames(30);  // the selection bar settles first (it slides to the row)
        const int moving = changes(2.0);
        CHECK(moving > 10 && moving <= 41, "Snow on: it moves on a 20 Hz clock: %d changes in 2 s (at most 40)", moving);
        tap(VK_RETURN); frames(30);
        const int still = changes(2.0);
        CHECK(still == 0, "Snow off again: nothing changes while you rest (%d changes in 2 s)", still);
        tap(VK_BACK); frames(2); tap(VK_BACK); frames(3);
        // 0.11.1: the Info Panel's lines change 10 times a second, not every frame (each change repaints the overlay)
        CHECK(open("Visuals") && open("Info Panel") && selectRow("Show Info Panel", 40), "Visuals > Info Panel > Show Info Panel");
        tap(VK_RETURN); frames(3);
        tap(VK_F7); frames(60 * 11);  // menu closed: only the panel is drawn (Visuals wait 10 s after the player is ready)
        { auto walk = std::function<void()>([] { W[PLAYER].x += 0.05f; });
          g_simFrameHook = walk;
          const int panel = changes(2.0);
          g_simFrameHook = nullptr;
          CHECK(panel > 5 && panel <= 21, "0.11.1: the Info Panel, walking: %d changes in 2 s (at most 20: it was one a frame)", panel); }
        tap(VK_F7); frames(10);
        CHECK(selectRow("Show Info Panel", 40), "back on Show Info Panel");
        tap(VK_RETURN); frames(3);
        tap(VK_BACK); frames(2); tap(VK_BACK); frames(3);
    }

    printf("== keys still reach the menu while the game's keyboard is blocked\n");
    CHECK(open("Spawner") && open("Vehicle Spawner"), "navigated into Spawner > Vehicle Spawner with arrows (input via ViceHook's handler)");
    shot("02_spawner");
    CHECK(open("Super"), "opened category Super");
    shot("03_super");
    CHECK(selectRow("Emerus", 20), "found Emerus in Super");
    tap(VK_RETURN); frames(10);
    { const Call* c = lastCall("<spawnVehicle>"); CHECK(c != nullptr, "spawnVehicle called"); }
    CHECK(g_playerVeh != 0 && alive(g_playerVeh), "player seated in the spawned vehicle (Spawn Inside)");
    uint64_t first = g_playerVeh;
    tap(VK_DOWN); tap(VK_RETURN); frames(10);
    CHECK(first != 0, "first spawn recorded");
    CHECK(g_playerVeh != first && alive(g_playerVeh), "second spawn: player moved to the new vehicle");
    CHECK(!alive(first), "Despawn Previous deleted the first vehicle");
    CHECK(W[first].mission, "deleted vehicle was made a mission entity first");
    CHECK(W[first].frozen, "the car you sat in was held still until you were in the new one, then removed");

    // Issue #8: one Kerosene vehicle at a time, however fast you click; none ever overlaps another vehicle.
    auto ourCars = [&]() { std::vector<uint64_t> v; for (auto& [id, e] : W) if (e.kind == 1 && !e.deleted && id >= 0x3008) v.push_back(id); return v; };
    auto boxesOverlap = [](const Ent& a, const Ent& b) {  // 5.2 x 2.3 m cars (the defaults), 1 m clear between them
        if (std::fabs(a.z - b.z) > 3.5f) return false;
        const float hl = 2.6f, hw = 1.15f, gap = 1.0f, dx = b.x - a.x, dy = b.y - a.y;
        const float ax[4][2] = {{-std::sin(a.h), std::cos(a.h)}, {std::cos(a.h), std::sin(a.h)}, {-std::sin(b.h), std::cos(b.h)}, {std::cos(b.h), std::sin(b.h)}};
        auto rad = [&](const Ent& o, const float* u) { float fx = -std::sin(o.h), fy = std::cos(o.h); return hl * std::fabs(fx * u[0] + fy * u[1]) + hw * std::fabs(fy * u[0] - fx * u[1]); };
        for (auto& u : ax) if (std::fabs(dx * u[0] + dy * u[1]) > rad(a, u) + rad(b, u) + gap) return false;
        return true; };
    auto anyOverlap = [&]() { std::vector<uint64_t> all; for (auto& [id, e] : W) if (e.kind == 1 && !e.deleted) all.push_back(id);
        for (size_t i = 0; i < all.size(); ++i) for (size_t j = i + 1; j < all.size(); ++j) if (boxesOverlap(W[all[i]], W[all[j]])) return true; return false; };
    { size_t notesBefore = g_notes.size(); int spawnsBefore = countCalls("<spawnVehicle>");
      tap(VK_RETURN); tap(VK_RETURN); frames(20);  // two quick clicks
      int spawned = 0; for (size_t i = notesBefore; i < g_notes.size(); ++i) spawned += g_notes[i].rfind("Spawned ", 0) == 0;
      CHECK(ourCars().size() == 1, "two quick clicks with Despawn Previous: %zu Kerosene vehicle in the world", ourCars().size());
      CHECK(spawned == countCalls("<spawnVehicle>") - spawnsBefore, "one \"Spawned\" notification per vehicle made (%d for %d)", spawned, countCalls("<spawnVehicle>") - spawnsBefore); }
    CHECK(!anyOverlap(), "no two vehicles overlap after the swaps");

    printf("== a vehicle that sinks through the ground is put back\n");
    g_sinkNext = true;
    tap(VK_RETURN); frames(45);
    CHECK(ourCars().size() == 1 && W[ourCars()[0]].z > 25.f, "sank to z -50 on its first frame, put back at z %.1f", ourCars().empty() ? 0.f : W[ourCars()[0]].z);
    CHECK(!anyOverlap(), "still nothing overlaps");

    printf("== Despawn Previous off: many vehicles, each in its own clear spot\n");
    auto toggleRow = [&](const char* label) { bool ok = selectRow(label, 20); tap(VK_RETURN); frames(3); return ok; };
    tap(VK_BACK); frames(3);
    CHECK(toggleRow("Spawn Inside") && toggleRow("Despawn Previous"), "Spawn Inside and Despawn Previous switched off");
    CHECK(open("Super"), "back in Super");
    CHECK(selectRow("Emerus", 20), "found Emerus again");
    const Ent seat = W[g_playerVeh];
    for (int i = 0; i < 6; ++i) { tap(VK_RETURN); frames(12); }
    CHECK(ourCars().size() == 7, "six more spawns kept: %zu Kerosene vehicles", ourCars().size());
    CHECK(!anyOverlap(), "none of them overlaps another vehicle (yours and the 3 parked Banshees included)");
    { float far = 0; for (uint64_t id : ourCars()) far = std::max(far, std::hypot(W[id].x - seat.x, W[id].y - seat.y));
      CHECK(far < 25.f, "parked around you like a car park (farthest %.1f m from you)", far); }
    tap(VK_BACK); frames(3);
    CHECK(toggleRow("Spawn Inside") && toggleRow("Despawn Previous"), "Spawn Inside and Despawn Previous back on");
    CHECK(open("Super"), "back in Super");
    CHECK(selectRow("Emerus", 20), "found Emerus once more");
    tap(VK_RETURN); frames(20);
    CHECK(ourCars().size() == 1 && alive(g_playerVeh) && ourCars()[0] == g_playerVeh,
          "Despawn Previous on again: one spawn removed all 7 others (%zu left, you're in it)", ourCars().size());
    CHECK(!anyOverlap(), "and nothing overlaps");
    { Ent& car = W[g_playerVeh]; car.x = 100.f; car.y = 200.f; }  // the spawns above moved you ahead: back to the start for the tests below

    printf("== Police & Service: a police car is the model with a police preset applied (0.9.2)\n");
    tap(VK_BACK); frames(3);
    CHECK(open("Police & Service"), "opened Police & Service");
    CHECK(selectRow("Police Lowline", 60), "found Police Lowline");
    { size_t notes = g_notes.size(); tap(VK_RETURN); frames(40);
      const uint64_t car = g_playerVeh;
      CHECK(alive(car) && W[car].model == mkey("lowline") && g_applied.count(car) && g_applied[car] == 0x25A217E7u,
            "a Lowline, with the first police preset 0x25A217E7 applied (got 0x%08X)", g_applied.count(car) ? g_applied[car] : 0u);
      bool said = false; for (size_t i = notes; i < g_notes.size(); ++i) said = said || g_notes[i] == "Spawned Police Lowline";
      CHECK(said, "the notification names it: Spawned Police Lowline"); }
    { tap(VK_RETURN); frames(40); const uint64_t car = g_playerVeh;
      CHECK(g_applied.count(car) && g_applied[car] == 0xFEB8CA15u, "spawned again: the next police preset, 0xFEB8CA15 (got 0x%08X)", g_applied.count(car) ? g_applied[car] : 0u); }
    CHECK(!selectRow("Police Stockade", 60) && !selectRow("Police Tempesta", 60),
          "no Police Stockade or Police Tempesta: they're Gruppe Sechs Stockade and Tempesta (Black) now (0.10.0)");
    { Ent& car = W[g_playerVeh]; car.x = 100.f; car.y = 200.f; }

    printf("== no trackers on spawned vehicles (0.9.2)\n");
    { const uint64_t car = g_playerVeh;  // the second Police Lowline: its police preset has integrated_tracker
      CHECK(!g_tracker.count(car) && g_applied.count(car) && g_applied[car] == 0xFEB8CA15u,
            "Police Lowline: the tracker its police preset fits is taken off, and it stays the police car (preset 0x%08X)", g_applied.count(car) ? g_applied[car] : 0u); }
    tap(VK_BACK); frames(3);
    CHECK(open("Super"), "opened Super");
    CHECK(selectRow("Emerus", 20), "found Emerus");
    { const int calls = g_removeCalls; tap(VK_RETURN); frames(60); const uint64_t car = g_playerVeh;
      CHECK(W[car].model == mkey("emerus") && !g_tracker.count(car) && g_removeCalls > calls,
            "an Emerus that came with a tracker: taken off with the game's remove call (%d calls)", g_removeCalls - calls);
      CHECK(!g_applied.count(car), "and its preset is left alone (the remove call worked)"); }
    g_removeWorks = false;
    { tap(VK_RETURN); frames(60); const uint64_t car = g_playerVeh;
      CHECK(!g_tracker.count(car) && g_applied.count(car) && !vtrackers::presetHasTracker(g_applied[car]),
            "the game ignores the remove call: the plain spawn is put on a tracker-free preset (0x%08X), no tracker", g_applied.count(car) ? g_applied[car] : 0u);
      CHECK(W[car].visible, "and it's drawn after the preset change"); }
    { size_t logs = g_logs.size(), notes = g_notes.size(); tap(VK_BACK); frames(3);
      CHECK(open("Police & Service") && selectRow("Police Lowline", 60), "back to Police Lowline");
      tap(VK_RETURN); frames(150); const uint64_t car = g_playerVeh;
      bool said = false; for (size_t i = logs; i < g_logs.size(); ++i) said = said || g_logs[i].find("stays on after") != std::string::npos;
      CHECK(g_applied.count(car) && !vtrackers::presetHasTracker(0x06540D01u) && g_applied[car] != 0x06540D01u && g_applied[car] != 0x1A465A63u && said &&
            notedSince("Couldn't remove the tracker from Police Lowline", notes),
            "a police version whose tracker won't come off keeps its police preset (0x%08X), and you're told", g_applied.count(car) ? g_applied[car] : 0u); }
    g_removeWorks = true;
    tap(VK_BACK); frames(3);
    CHECK(selectRow("No Trackers", 30), "Vehicle Spawner has No Trackers");
    tap(VK_RETURN); frames(3);
    CHECK(open("Super") && selectRow("Emerus", 20), "Super > Emerus with No Trackers off");
    { const int calls = g_removeCalls; tap(VK_RETURN); frames(60); const uint64_t car = g_playerVeh;
      CHECK(g_tracker.count(car) && g_removeCalls == calls, "No Trackers off: the Emerus keeps its tracker, no remove call"); 
      size_t notes = g_notes.size(); Vehicle v; v.a = car; v.b = 0xBEEF;
      vtrackers::watch(v, true, std::string(), true); frames(40);  // Vehicle > Vehicle Modifications > Remove Tracker
      CHECK(!g_tracker.count(car) && notedSince("Tracker removed from Emerus", notes) && !g_applied.count(car),
            "Vehicle Modifications > Remove Tracker: taken off, said, its look kept"); }
    printf("== presets drawn without a body so far: the tracker fallback never picks one for a plain car (0.10.0)\n");
    CHECK(vpresets::bodyless(0x526BC3A0u) && vpresets::bodyless(0x6459677Bu) && vpresets::bodyless(0x691E2C3Bu) && !vpresets::bodyless(0x06540D01u),
          "the Stockade's and Tempesta's police presets are listed as body-less, a plain preset isn't");
    tap(VK_BACK); frames(3);
    CHECK(selectRow("No Trackers", 30), "No Trackers back on"); tap(VK_RETURN); frames(3);
    CHECK(open("Super"), "in Super again");
    { Ent& car = W[g_playerVeh]; car.x = 100.f; car.y = 200.f; }

    printf("== search\n");
    tap(VK_BACK); frames(3);
    CHECK(open("Search All Vehicles"), "opened vehicle search");
    tap(VK_RETURN); type("dom"); tap(VK_RETURN); frames(3);
    shot("04_search");
    CHECK(selectRow("Dominator", 20), "search \"dom\" lists the Dominators");

    printf("== hold-to-scroll never skips a row\n");
    tap(VK_BACK); tap(VK_BACK); tap(VK_BACK); frames(3);  // search, Vehicle Spawner, Spawner: home
    CHECK(open("Player") && open("Model Changer"), "opened Player > Model Changer");
    CHECK(open("Choose a Model"), "opened Choose a Model");
    CHECK(open("Story Characters"), "opened the largest ped category");
    shot("05_peds_category");
    hold(VK_DOWN, 3.0);
    shot("06_peds_scrolled");
    {   // the counter "N / M" in the title bar tells where the selection is
        FILE* f = fopen((g_root + "06_peds_scrolled.txt").c_str(), "r"); char l[2048]; int sel = 0, tot = 0;
        while (fgets(l, sizeof l, f)) { float a, b, c; unsigned col; int al; int n1, n2; if (sscanf(l, "T %f %f %f %x %d %d / %d", &a, &b, &c, &col, &al, &n1, &n2) == 7) { sel = n1; tot = n2; } }
        fclose(f);
        // 3 s hold at 60 fps: 1 press + 0.32 s delay + 0.88 s at 75 ms + 1.8 s at 30 ms (one row per fire, max one per frame)
        CHECK(sel >= 60 && sel <= 80 && tot > 200, "held Down 3 s: row %d of %d (expected ~73, no skips, no runaway)", sel, tot);
    }
    tap(VK_RETURN); frames(40);
    CHECK(g_playerPed != PLAYER && alive(g_playerPed), "model changer: you control a new ped (CHANGE_PLAYER_PED)");
    CHECK(!W[PLAYER].visible && W[PLAYER].frozen && !W[PLAYER].deleted, "your story character is hidden and kept, not deleted");
    tap(VK_BACK); tap(VK_BACK); frames(3);
    CHECK(selectRow("Restore Original Character"), "found Restore Original Character"); tap(VK_RETURN); frames(40);
    CHECK(g_playerPed == PLAYER && W[PLAYER].visible && !W[PLAYER].frozen, "restored: back in your own character");
    tap(VK_DOWN); frames(2); tap(VK_UP); frames(2);  // stay on the Peds page

    printf("== story character spawn (perschar path)\n");
    CHECK(open("Story Characters"), "opened Story Characters");
    tap(VK_RETURN); frames(40);
    CHECK(alive(0x8888), "Jason spawned through the persistent-character natives");

    printf("== NPC inspector\n");
    tap(VK_BACK); tap(VK_BACK); tap(VK_BACK); frames(3);  // Story Characters, Model Changer, Player: home
    CHECK(open("NPC Inspector"), "opened NPC Inspector");
    frames(70);
    CHECK(selectRow("Next Ped"), "found Next Ped"); tap(VK_RETURN); frames(3);
    shot("07_npc");
    CHECK(open("Actions"), "NPC Inspector > Actions");
    CHECK(selectRow("Give Weapons"), "found Give Weapons"); tap(VK_RETURN); frames(2);
    { const Call* c = lastCall("_GIVE_WEAPON_COLLECTION_TO_PED"); CHECK(c && uint32_t(c->cells[2]) == joaat("LOADOUT_CHEAT_BASIC_WEAPONS") && uint32_t(c->cells[3]) == joaat("loadout"), "weapon set given with the cheat loadout hash"); }
    CHECK(selectRow("Freeze"), "found Freeze"); tap(VK_RETURN); frames(2);
    int frozenPeds = 0; for (auto& [id, e] : W) frozenPeds += e.kind == 0 && e.frozen && id != PLAYER;
    CHECK(frozenPeds == 1, "exactly the selected ped frozen");
    CHECK(selectRow("Clone"), "found Clone"); tap(VK_RETURN); frames(10);
    CHECK(lastCall("<spawnPed>") != nullptr, "clone spawned through spawnPed");
    tap(VK_BACK); frames(3);
    CHECK(open("Tasks"), "NPC Inspector > Tasks");
    CHECK(selectRow("Flee From You"), "found Flee"); tap(VK_RETURN); frames(2);
    CHECK(lastCall("TASK_FLEE_PED") != nullptr, "TASK_FLEE_PED issued");
    { const Call* c = lastCall("GET_SCREEN_COORD_FROM_WORLD_COORD"); CHECK(c != nullptr, "marker projected with GET_SCREEN_COORD_FROM_WORLD_COORD"); }

    printf("== world, time\n");
    tap(VK_BACK); tap(VK_BACK); frames(3);  // Tasks, NPC Inspector: home
    CHECK(open("World"), "opened World");
    CHECK(selectRow("Freeze Traffic & Peds"), "found Freeze Traffic & Peds");
    tap(VK_RETURN); frames(70);  // Freeze Traffic & Peds on
    int frozenAll = 0; for (auto& [id, e] : W) frozenAll += e.frozen && id != PLAYER && !e.deleted;
    CHECK(frozenAll >= 6, "freeze traffic & peds froze %d entities", frozenAll);
    tap(VK_RETURN); frames(3);
    int still = 0; for (auto& [id, e] : W) still += e.frozen && id != PLAYER && !e.deleted;
    CHECK(still == 0, "switching it off unfroze everything (%d still frozen)", still);
    {   // Clear Area (50 m, Everything): ambient peds and vehicles go, story / script entities and you stay
        uint64_t story = newEnt(0, someKit, 104.f, 199.f, 30.f, 0.f); W[story].mission = true; W[story].pop = 7;  // a story mission's ped
        uint64_t far = newEnt(1, mkey("banshee"), 300.f, 200.f, 30.f, 0.f);
        // Everything but the story ped, you, your vehicle and the far car: ambient ones and what Kerosene spawned
        auto ambientOne = [&](uint64_t id, const Ent& e) { return id != PLAYER && id != g_playerVeh && id != far && id != story && !e.deleted; };
        int ambient = 0; for (auto& [id, e] : W) ambient += ambientOne(id, e);
        CHECK(open("Clear Area") && selectRow("Clear Area"), "World > Clear Area > Clear Area");
        size_t notes = g_notes.size();
        tap(VK_RETURN); frames(3);
        int left = 0; for (auto& [id, e] : W) left += ambientOne(id, e);
        CHECK(ambient > 0 && left == 0, "Clear Area removed the %d ambient entities within 50 m (%d left)", ambient, left);
        CHECK(alive(story) && alive(PLAYER) && alive(far) && (!g_playerVeh || alive(g_playerVeh)), "kept the story ped, you, your vehicle and the car 200 m away");
        CHECK(g_notes.size() > notes && g_notes.back().find("Cleared 50 m") == 0, "notified: %s", g_notes.size() > notes ? g_notes.back().c_str() : "(none)");
        CHECK(lastCall("CLEAR_AREA") && int32_t(lastCall("CLEAR_AREA")->cells[3]) == 0x0B5C0583, "the game's CLEAR_AREA ran with its flags");
    }
    tap(VK_BACK); frames(3);  // Clear Area: World
    {   // Density None (#52; 0.11.1, from akarakalp's pull request #111): the per-frame multipliers alone let the game keep
        // making traffic and people on the frames plugin scripts don't run on, so None also sweeps 100 m every second
        const Ent me0 = playerPos();
        auto now0 = [&]() { return g_simTime; };
        uint64_t story = newEnt(0, someKit, me0.x + 6.f, me0.y, me0.z, 0.f); W[story].mission = true; W[story].pop = 7;
        uint64_t walker = newEnt(0, someKit, me0.x + 20.f, me0.y, me0.z, 0.f);
        uint64_t car = newEnt(1, mkey("banshee"), me0.x + 30.f, me0.y, me0.z, 0.f);
        uint64_t driver = newEnt(0, someKit, me0.x + 30.f, me0.y, me0.z, 0.f);
        g_simDrivers[car] = driver;
        uint64_t far = newEnt(0, someKit, me0.x + 150.f, me0.y, me0.z, 0.f);
        auto toNone = [](const char* row) { if (!selectRow(row, 60)) return false; for (int i = 0; i < 4; ++i) { tap(VK_LEFT); frames(2); } return true; };  // Normal (4) to None (0)
        auto toNormal = [](const char* row) { if (!selectRow(row, 60)) return false; for (int i = 0; i < 4; ++i) { tap(VK_RIGHT); frames(2); } return true; };
        double t = now0();
        CHECK(open("Traffic & Peds"), "World > Traffic & Peds");
        CHECK(toNone("Pedestrian Density"), "World > Traffic & Peds > Pedestrian Density: None");
        frames(90);
        CHECK(!alive(walker) && alive(driver) && alive(car) && alive(story) && alive(far) && alive(PLAYER) && countCalls("SET_RANDOM_TRAINS", t) == 0 &&
                  countCalls("CLEAR_AREA", t) == 0,
              "#52: Pedestrian Density None removes the people within 100 m every second, and never a driver in traffic, a story "
              "ped, someone farther off or you (the game's own clear isn't used)");
        uint64_t walker2 = newEnt(0, someKit, me0.x + 50.f, me0.y, me0.z, 0.f);
        frames(80);
        CHECK(!alive(walker2), "#52: and one the game makes on another frame goes within a second or so");
        t = now0();
        CHECK(toNone("Traffic Density"), "World > Traffic Density: None");
        frames(90);
        { const Call* tr = lastCall("SET_RANDOM_TRAINS"); const Call* bo = lastCall("SET_RANDOM_BOATS"); const Call* rg = lastCall("SET_AMBIENT_VEHICLE_RANGE_MULTIPLIER_THIS_FRAME");
          CHECK(!alive(car) && !alive(driver) && alive(story) && alive(far) && countCalls("SET_RANDOM_TRAINS", t) == 1 && tr && tr->cells[0] == 0 &&
                    countCalls("SET_RANDOM_BOATS", t) == 1 && bo && bo->cells[0] == 0 && rg && fcell(rg->cells[0]) == 0.f && countCalls("CLEAR_AREA", t) == 0,
                "#52: Traffic Density None removes the traffic within 100 m with its driver, and switches the game's random trains "
                "and boats off once (%d, %d)", countCalls("SET_RANDOM_TRAINS", t), countCalls("SET_RANDOM_BOATS", t)); }
        t = now0();
        CHECK(toNormal("Traffic Density") && toNormal("Pedestrian Density"), "both back to Normal");
        frames(10);
        { const Call* tr = lastCall("SET_RANDOM_TRAINS");
          CHECK(countCalls("SET_RANDOM_TRAINS", t) == 1 && tr && tr->cells[0] == 1, "#52: back to Normal: trains and boats on again, once"); }
        uint64_t walker3 = newEnt(0, someKit, me0.x + 20.f, me0.y, me0.z, 0.f);
        frames(180);
        CHECK(alive(walker3), "#52: at Normal nobody is swept");
        // Unload Kerosene (and Turn Everything Off) with None: the trains come back (world::reset)
        CHECK(toNone("Traffic Density"), "Traffic Density: None again");
        frames(10);
        t = now0();
        world::reset();
        frames(10);
        { const Call* tr = lastCall("SET_RANDOM_TRAINS");
          CHECK(countCalls("SET_RANDOM_TRAINS", t) == 1 && tr && tr->cells[0] == 1, "#52: Turn Everything Off / Unload Kerosene turns the trains back on"); }
        g_simDrivers.clear();
        tap(VK_BACK); frames(3);  // Traffic & Peds: World
    }
    CHECK(open("Time & Weather"), "opened World > Time & Weather");
    tap(VK_RIGHT); frames(10);  // preset 0.5x
    CHECK(std::fabs(g_timeScale - 0.5f) < 1e-4, "slow motion preset 0.5x applied (%.2f)", g_timeScale);
    int callsBefore = g_timeScaleCalls; frames(10);
    CHECK(g_timeScaleCalls - callsBefore >= 9, "time scale held every frame while slowed");
    tap(VK_LEFT); frames(3); callsBefore = g_timeScaleCalls; frames(30);
    CHECK(std::fabs(g_timeScale - 1.f) < 1e-4 && g_timeScaleCalls == callsBefore, "back to 1.0 once, then left alone");

    printf("== weather: set at once and kept (0.9.2)\n");
    CHECK(selectRow("Weather"), "found the Weather list");
    tap(VK_RIGHT); frames(3);
    { const Call* c = lastCall("SET_WEATHER_TYPE");
      CHECK(c && uint32_t(c->cells[0]) == joaat("am_highpressure_cool") && uint32_t(c->cells[1]) == 1 && uint32_t(c->cells[2]) == 1 && uint32_t(c->cells[5]) == 2,
            "SET_WEATHER_TYPE(High Pressure, Cool) now + persistent + clouds (got 0x%08X %d %d flags %d)", c ? uint32_t(c->cells[0]) : 0,
            c ? int(c->cells[1]) : -1, c ? int(c->cells[2]) : -1, c ? int(c->cells[5]) : -1); }
    CHECK(g_wPrev == joaat("am_highpressure_cool") && g_wNext == g_wPrev, "the game shows it at once");
    CHECK(selectRow("Keep This Weather"), "found Keep This Weather"); tap(VK_RETURN); frames(3);
    CHECK(g_wFrozen, "Keep: the game's weather update stopped");
    g_wNext = joaat("am_rain"); frames(45);
    CHECK(g_wPrev == joaat("am_highpressure_cool") && g_wNext == g_wPrev, "a script's change put back within a second");
    CHECK(selectRow("Rain"), "found Rain"); tap(VK_RIGHT); tap(VK_RIGHT); frames(2);
    CHECK(g_tcMod == joaat("w_mod_precip_100_drizzle"), "Rain Drizzle: the game's drizzle module as the timecycle modifier");
    g_tcIdx = 7; frames(150);
    CHECK(g_tcMod == joaat("w_mod_precip_100_drizzle") && g_tcIdx == int(g_tcMod % 200), "a script's timecycle change: our module put back");
    CHECK(selectRow("Snow"), "found Snow"); tap(VK_RIGHT); tap(VK_RIGHT); frames(2);
    CHECK(g_wNext == joaat("am_drizzle") && g_tcMod == joaat("w_mod_misc_hail"), "Snow Light: drizzle with the hail module (Rain gives way)");
    CHECK(selectRow("Snow Day"), "found Snow Day"); tap(VK_RETURN); frames(2);
    CHECK(g_wNext == joaat("am_heavyrain") && g_tcMod == joaat("w_mod_misc_hail"), "Snow Day: heavy rain with the hail module");
    tap(VK_UP); frames(1); CHECK(true, "back on Snow (the row above Snow Day)"); tap(VK_LEFT); tap(VK_LEFT); tap(VK_LEFT); tap(VK_LEFT); frames(2);
    CHECK(g_tcMod == 0 && g_wNext == joaat("am_highpressure_cool"), "Snow Off: the module cleared, the weather from before back (tc 0x%08X, weather 0x%08X)", g_tcMod, g_wNext);
    CHECK(open("More Weather Types") && open("Classic") && selectRow("Sandstorm"), "found Classic > Sandstorm");
    tap(VK_RETURN); frames(3);
    CHECK(g_wNext == joaat("sandstorm"), "Sandstorm set from the submenu");
    tap(VK_BACK); tap(VK_BACK); frames(3);
    CHECK(selectRow("Back to Normal Weather"), "found Back to Normal Weather"); tap(VK_RETURN); frames(3);
    CHECK(!g_wFrozen && lastCall("CLEAR_WEATHER_TYPE_PERSIST") && g_wRain < 0.f && g_tcMod == 0, "back to normal: unfrozen, persistence cleared, rain and timecycle handed back");

    printf("== animations and wardrobe\n");
    tap(VK_BACK); tap(VK_BACK); frames(3);  // Time & Weather, World: home
    CHECK(open("Player") && open("Animations"), "opened Player > Animations");
    CHECK(open("Dance"), "opened the Dance group");
    CHECK(selectRow("Stop Animation"), "found Stop Animation"); tap(VK_DOWN); tap(VK_DOWN); tap(VK_RETURN); frames(2);
    { const Call* c = lastCall("TASK_START_SCENARIO_IN_PLACE_HASH"); CHECK(c && uint32_t(c->cells[2]) != 0 && int32_t(c->cells[3]) == -1, "a dance scenario started on you (looping)"); }
    tap(VK_BACK); tap(VK_BACK); frames(3);
    CHECK(open("Wardrobe"), "opened Wardrobe");
    frames(3);
    { size_t n = g_notes.size(); CHECK(selectRow("Take Off Everything"), "found Take Off Everything"); tap(VK_RETURN); frames(5);
      CHECK(notedSince("Take Off Everything: needs game build 1.0.2.1", n), "Take Off Everything (issue #13) says why it can't run here (no game code in the simulator), nothing posted");
      CHECK(selectRow("Put Clothes Back"), "found Put Clothes Back"); }
    {   // Stay Undressed: the toggle strips at once, then takes back whatever the game puts on again
        auto J = [](std::initializer_list<const char*> l) { std::vector<uint32_t> v; for (const char* n : l) v.push_back(joaat(n)); return v; };
        size_t n = g_notes.size();
        CHECK(selectRow("Stay Undressed"), "found Stay Undressed"); tap(VK_RETURN); frames(5);
        CHECK(notedSince("Stay Undressed: needs game build 1.0.2.1", n), "Stay Undressed says why it can't run here when the game's clothing code isn't there");
        metaped::simOn = true;
        metaped::simLook = J({"heads", "hair", "basetops", "basebottoms", "undies", "tshirts", "pants", "shoes", "hats"});
        metaped::simRemoves = 0;
        n = g_notes.size();
        CHECK(selectRow("Stay Undressed"), "found Stay Undressed again"); tap(VK_RETURN); frames(400);
        CHECK(notedSince("Stay Undressed on", n) && metaped::simRemoves >= 1, "turned on: stripped at once (%d removals)", metaped::simRemoves);
        CHECK(metaped::simLook == J({"heads", "hair", "basetops", "basebottoms"}), "left the body layers, head and hair: the underwear came off too (%s)", metaped::list(metaped::simLook).c_str());
        const int quiet = metaped::simRemoves;
        frames(300);
        CHECK(metaped::simRemoves == quiet, "nothing worn: no removals while it's quiet (%d)", metaped::simRemoves - quiet);
        for (const char* c : {"undies", "tshirts", "pants", "hats"}) metaped::simLook.push_back(joaat(c));  // a safe house dresses you
        frames(60);
        CHECK(metaped::simRemoves == quiet + 1 && metaped::simLook == J({"heads", "hair", "basetops", "basebottoms"}),
              "the game dressed the character again: taken off within a second (%s)", metaped::list(metaped::simLook).c_str());
        metaped::simLook.push_back(joaat("jackets"));
        frames(60);
        CHECK(metaped::simRemoves == quiet + 2 && !std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat("jackets")), "and again for the next piece");
        n = g_notes.size();
        CHECK(selectRow("Put Clothes Back"), "found Put Clothes Back"); tap(VK_RETURN); frames(60);
        CHECK(notedSince("Stay Undressed off", n), "Put Clothes Back switches Stay Undressed off");
        metaped::simLook.push_back(joaat("tshirts"));
        const int off = metaped::simRemoves;
        frames(120);
        CHECK(metaped::simRemoves == off && std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat("tshirts")), "off: clothes stay on");
        metaped::simOn = false;
    }
    {   // 0.9.2: nothing is respawned for a wardrobe change (the respawn put the player in the chapter 2 safe house, and
        // could bring a default outfit). What comes off is taken off in place (MetaPed); what goes on is put on by the
        // game's own dressing from the wardrobe (metaped::dress), in place.
        auto J = [](std::initializer_list<const char*> l) { std::vector<uint32_t> v; for (const char* n : l) v.push_back(joaat(n)); return v; };
        auto has = [](const char* c) { return (int)std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat(c)); };
        const uint32_t tee = simcat::pick("T-Shirts & Tops"), tee2 = simcat::pick("T-Shirts & Tops", 1), pants = simcat::pick("Pants"),
                       hat = simcat::pick("Hats & Caps"), shorts = simcat::pick("Shorts");
        CHECK(tee && tee2 && pants && hat && shorts, "picked catalog pieces: tee %08X, tee %08X, pants %08X, hat %08X, shorts %08X", tee, tee2, pants, hat, shorts);
        // the shorts are in a MetaPed category their wardrobe category doesn't list (as Lucia's bike shorts were)
        g_pieceCat = {{tee, joaat("tshirts")}, {tee2, joaat("alttshirts")}, {pants, joaat("pants")}, {hat, joaat("hats")}, {shorts, joaat("skirts")}};
        g_inv.clear();
        invAdd(1, 0, 0x1u, false);              // root
        invAdd(2, 1, 0x4F31C2D3u, false);       // character
        invAdd(3, 2, 0x350BCC77u, false);       // wardrobe
        invAdd(4, 3, 0x28B9713Fu, true);        // the body (Male)
        invAdd(5, 3, tee, true); invAdd(6, 3, pants, true); invAdd(7, 3, hat, true); invAdd(8, 3, tee2, false);
        const uint64_t you = g_playerPed;
        { Ent e; e.kind = 0; e.model = mkey("cs_jason_test"); e.x = 10; e.y = 20; e.z = 5; W[0x8888] = e; g_pedOk.insert(e.model); }  // Jason, you
        g_playerPed = 0x8888;
        metaped::simOn = true;
        metaped::simLook = J({"heads", "hair", "tshirts", "pants", "hats"});
        metaped::simDefs = {0, 0, tee, pants, hat};
        int dresses = 0;
        metaped::simDress = [&](const std::vector<uint32_t>& items) {  // the game's dressing: the look is replaced by these pieces
            ++dresses;
            for (size_t i = metaped::simLook.size(); i-- > 0;)  // the body (head included) stays, as the game's composer keeps it
                if (metaped::simDefs[i] && !metaped::bodyPart(metaped::simLook[i])) { metaped::simLook.erase(metaped::simLook.begin() + i); metaped::simDefs.erase(metaped::simDefs.begin() + i); }
            for (uint32_t it : items) if (g_pieceCat.count(it)) { metaped::simLook.push_back(g_pieceCat[it]); metaped::simDefs.push_back(it); }
        };
        int despawns = countCalls("_FORCE_DESPAWN_PERSCHAR"); const int removes0 = metaped::simRemoves;  // despawns: moved on past the way-back test's own rebuilds
        size_t n = g_notes.size();
        wardrobe::testRemove(hat); frames(400);
        CHECK(!has("hats") && has("tshirts") == 1 && has("pants") == 1 && !g_inv[7].worn && metaped::simRemoves == removes0 + 1 && dresses == 0,
              "hat off: just the hat, in place (%s), off in the wardrobe", metaped::list(metaped::simLook).c_str());
        CHECK(notedSince("took off", n), "and it says so");
        n = g_notes.size();
        wardrobe::testWear(tee2); frames(600);
        CHECK(g_inv[8].worn && !g_inv[5].worn && has("alttshirts") == 1 && !has("tshirts") && has("pants") == 1 && dresses == 1,
              "another T-shirt: the old one off in place, the new one put on by the game's dressing (%s)", metaped::list(metaped::simLook).c_str());
        CHECK(notedSince("Jason:", n) && !notedSince("couldn't", n), "the T-shirt change reports success");
        wardrobe::testWear(hat); frames(600);
        CHECK(has("hats") == 1 && has("alttshirts") == 1 && has("pants") == 1 && dresses == 2, "the hat back on, nothing else touched (%s)", metaped::list(metaped::simLook).c_str());
        wardrobe::testRemove(tee2); frames(400);
        CHECK(!has("alttshirts") && has("pants") == 1 && has("hats") == 1, "that T-shirt off in place, the rest stays (%s)", metaped::list(metaped::simLook).c_str());
        invAdd(9, 3, shorts, true); metaped::simLook.push_back(joaat("skirts")); metaped::simDefs.push_back(shorts);
        n = g_notes.size();
        wardrobe::testRemove(shorts); frames(600);
        CHECK(!has("skirts") && has("pants") == 1 && has("hats") == 1 && !g_inv[9].worn && notedSince("took off", n),
              "a piece not found by its category: the clothes off and the wardrobe put back on, without it (%s)", metaped::list(metaped::simLook).c_str());
        CHECK(countCalls("_FORCE_DESPAWN_PERSCHAR") == despawns && g_playerPed == 0x8888 && std::fabs(W[0x8888].x - 10.f) < 0.1f,
              "no respawn in any of it: still you, where you were");
        {   // a one-piece (coveralls; for Lucia a dress) replaces what covers the same places (the pants), not only
            // another one-piece; the hat stays
            const uint32_t dress = simcat::pick("Coveralls & Unitards");
            g_pieceCat[dress] = joaat("costume");
            invAdd(10, 3, dress, false);
            wardrobe::testWear(dress); frames(600);
            CHECK(dress && has("costume") == 1 && !has("pants") && has("hats") == 1 && !g_inv[6].worn && g_inv[10].worn,
                  "coveralls: on, the pants off (they share the legs), the hat stays (%s)", metaped::list(metaped::simLook).c_str());
            wardrobe::testWear(pants); frames(600);
            CHECK(has("pants") == 1 && !has("costume") && !g_inv[10].worn, "pants over coveralls: the coveralls come off (%s)", metaped::list(metaped::simLook).c_str());
        }
        {   // hair, colour, makeup, tattoos: the game keeps them, so taking one off is refused before the wardrobe changes
            const uint32_t hairdo = simcat::pick("Hairstyles");
            invAdd(11, 3, hairdo, true);
            const size_t m = g_notes.size();
            wardrobe::testRemove(hairdo); frames(60);
            CHECK(hairdo && g_inv[11].worn && notedSince("stays on", m), "taking a hairstyle off: refused with a reason, still worn in the wardrobe");
        }
        {   // 0.10.0: a piece the game won't add to the wardrobe goes on Jason's live look instead (in game the give reports
            // done and the piece never arrives); the next pick of it doesn't wait for the give again
            const uint32_t shirt = simcat::pick("Shirts");
            g_pieceCat[shirt] = joaat("shirts");
            const size_t m = g_notes.size();
            const double t0 = g_simTime;
            wardrobe::testWear(shirt); frames(900);
            int worn = 0; for (auto& c : g_calls) worn += c.t >= t0 && c.name == "_0x33E80177B03DA5B6" && !c.cells.empty() && c.cells[0] == 0x8888 && uint32_t(c.cells[2]) == shirt;
            // 0.11.0: it goes on in one build of the whole look with it (composeStory), not glued on by key
            CHECK(shirt && worn == 0 && has("shirts") == 1 && loggedSince("it goes on as a live piece", t0) == 1 && loggedSince("in one build", t0) == 1 && notedSince("Jason", m),
                  "an unowned shirt the game won't add: on Jason anyway, in one build of the whole look (%s)", metaped::list(metaped::simLook).c_str());
            {   // 0.11.0, in game 2026-12-11: undressed (Take Off Everything), then pants back on: glued onto the bare body,
                // the body could show through them. Now they go on in one build of the game's, which hides the body under
                // the clothes; nothing is glued on by key.
                const uint32_t jeans = simcat::pick("Pants", 1);
                g_pieceCat[jeans] = joaat("pants");
                wardrobe::testTakeAll(); frames(300);
                const bool bare = !has("pants") && !has("shirts");
                const double tj = g_simTime;
                wardrobe::testWear(jeans); frames(900);
                int glued = 0; for (auto& c : g_calls) glued += c.t >= tj && c.name == "_0x33E80177B03DA5B6" && c.cells.size() > 2 && uint32_t(c.cells[2]) == jeans;
                CHECK(jeans && bare && has("pants") == 1 && glued == 0 && loggedSince("in one build", tj) == 1,
                      "undressed, then pants on: one build of the game's (the body hidden under them), not glued on (%s)", metaped::list(metaped::simLook).c_str());
                CHECK(!has("shirts") && !has("hats"), "and only the pants: the rest stays off, as you left it (%s)", metaped::list(metaped::simLook).c_str());
                wardrobe::testWear(shirt); frames(900);  // dressed again for what follows
            }
            const double t1 = g_simTime;
            metaped::removeItem(Ped{}, shirt, nullptr); frames(5);
            wardrobe::testWear(shirt); frames(600);
            CHECK(loggedSince("wardrobe: give ", t1) == 0 && has("shirts") == 1, "picked again: straight onto the live look, no second wait for the wardrobe");
            // 0.10.0: a saved outfit keeps that live-look shirt, and wearing the outfit puts it back once it's gone
            const std::string saved = wardrobe::testStoryOutfit();
            char tok[24]; snprintf(tok, sizeof tok, "live:%08X", shirt);
            CHECK(saved.find(tok) != std::string::npos, "Save Current As Outfit keeps the live-look shirt (%s)", saved.c_str());
            metaped::removeItem(Ped{}, shirt, nullptr); frames(5);
            const size_t m2 = g_notes.size();
            wardrobe::testApplyStoryList(saved); frames(1200);
            CHECK(has("shirts") == 1 && notedSince("the test outfit", m2), "wearing that outfit puts the shirt back on the live look (%s)", metaped::list(metaped::simLook).c_str());
        }
        {   // 0.11.0: Jason's outfit saved 1:1 (every piece, with its key), put back exactly after he changed: a piece he
            // put on since (a necklace) comes off, the live-look shirt he took off goes back on, nothing else changes
            auto items = [] { std::vector<uint64_t> v; for (size_t k = 0; k < metaped::simLook.size(); ++k) if (k < metaped::simDefs.size() && metaped::simDefs[k]) v.push_back(metaped::simDefs[k]); std::sort(v.begin(), v.end()); return v; };
            const std::vector<uint64_t> was = items();
            const std::string saved = wardrobe::testStoryOutfit();
            CHECK(saved.find(",=") != std::string::npos, "Save Current As writes every piece 1:1 (=item:category:key) after the wardrobe's items");
            const uint32_t chain = 0x0CA1C0DEu, shirtNow = uint32_t(was.empty() ? 0 : 0);
            (void)shirtNow;
            metaped::simDefs.resize(metaped::simLook.size());
            metaped::simLook.push_back(joaat("necklaces")); metaped::simDefs.push_back(chain);
            for (size_t k = metaped::simLook.size(); k-- > 0;)
                if (metaped::simLook[k] == joaat("shirts")) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
            frames(5);
            const size_t m3 = g_notes.size();
            const double t3 = g_simTime;
            wardrobe::testApplyStoryList(saved); frames(1500);
            CHECK(items() == was && notedSince("exactly as saved", m3) && loggedSince("in one build", t3) == 1,
                  "wearing it again: exactly the saved pieces in one build, the necklace off and the shirt back (%s)", metaped::list(metaped::simLook).c_str());
        }
        {   // #75 (BrianFinch-1): a saved outfit with pieces kept off the wardrobe (live:) applied only partly, and said it
            // worked. The game's look build only knows the wardrobe's pieces and lands asynchronously: it drops the live
            // pieces whenever it lands, also after they were put back, and a read taken before it landed still shows
            // them. Here the build lands in two steps, as a late build does: the wardrobe's new pieces show at once, the
            // live ones go a moment later.
            const uint32_t specs = simcat::pick("Glasses");
            g_pieceCat[specs] = joaat("shades");
            auto syncDress = metaped::simDress;
            wardrobe::testWear(tee2); frames(600);
            double t0 = g_simTime;
            wardrobe::testWear(specs); frames(900);  // the game won't add them: on the live look
            CHECK(specs && has("shades") == 1 && has("alttshirts") == 1 && loggedSince("it goes on as a live piece", t0) == 1,
                  "#75 setup: the T-shirt in the wardrobe, glasses a live piece (%s)", metaped::list(metaped::simLook).c_str());
            const std::string outfit = wardrobe::testStoryOutfit();
            char tok[24]; snprintf(tok, sizeof tok, "live:%08X", specs);
            CHECK(outfit.find(tok) != std::string::npos, "#75: the saved outfit keeps the glasses as a live piece (%s)", outfit.c_str());
            // a wardrobe change builds the look: the glasses it doesn't replace go back on afterwards
            t0 = g_simTime;
            wardrobe::testWear(tee); frames(900);
            CHECK(has("shades") == 1 && has("tshirts") == 1 && !has("alttshirts") && loggedSince("in one build", t0) == 1,
                  "#75: another T-shirt from the wardrobe: one build with the glasses in it, they stay (%s)", metaped::list(metaped::simLook).c_str());
            struct Landing { double at; std::vector<uint32_t> items; bool whole; };
            std::vector<Landing> landings;
            double late = 1.4;
            int builds = 0;
            metaped::simDress = [&](const std::vector<uint32_t>& items) {
                ++dresses; ++builds;
                landings.push_back({g_simTime + 0.2, items, false});  // the wardrobe's pieces show
                landings.push_back({g_simTime + late, items, true});  // the whole look lands: only the wardrobe's pieces
            };
            g_simFrameHook = [&] {
                for (size_t i = 0; i < landings.size();) {
                    if (g_simTime < landings[i].at) { ++i; continue; }
                    const Landing l = landings[i];
                    landings.erase(landings.begin() + long(i));
                    if (l.whole) { syncDress(l.items); continue; }
                    for (uint32_t it : l.items)
                        if (g_pieceCat.count(it) && std::find(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(it)) == metaped::simDefs.end()) {
                            metaped::simLook.push_back(g_pieceCat[it]); metaped::simDefs.resize(metaped::simLook.size() - 1); metaped::simDefs.push_back(it);
                        }
                }
            };
            // the build lands 1.4 s late: before the fix the glasses were read as on, skipped, then dropped
            metaped::removeItem(Ped{}, specs, nullptr); frames(5);
            size_t m = g_notes.size();
            t0 = g_simTime;
            wardrobe::testApplyStoryList(outfit); frames(1200);
            CHECK(has("shades") == 1 && has("alttshirts") == 1 && !has("tshirts") && builds == 1 && loggedSince("in one build", t0) == 1,
                  "#75: the outfit lands whole in one press when the build lands late (%s)", metaped::list(metaped::simLook).c_str());
            CHECK(notedSince("the test outfit", m) && !notedSince("except", m), "and it says so, once the pieces were checked");
            frames(300);
            CHECK(has("shades") == 1, "#75: the glasses are still on 5 s later (%s)", metaped::list(metaped::simLook).c_str());
            // a build that lands even later (3.2 s, after the first check): the glasses are watched, and go on again
            wardrobe::testWear(tee); frames(1200);
            CHECK(has("shades") == 1 && has("tshirts") == 1, "#75: a single wardrobe change with a late build keeps the glasses too (%s)", metaped::list(metaped::simLook).c_str());
            late = 3.2;
            t0 = g_simTime;
            wardrobe::testApplyStoryList(outfit); frames(1500);
            CHECK(has("shades") == 1 && has("alttshirts") == 1 && loggedSince("in one build", t0) == 1,
                  "#75: a build landing 3.2 s late: the glasses are in it (%s)", metaped::list(metaped::simLook).c_str());
            // pressed again, already showing: no build at all, nothing dropped
            const int b0 = builds;
            m = g_notes.size();
            t0 = g_simTime;
            wardrobe::testApplyStoryList(outfit); frames(900);
            CHECK(builds == b0 && has("shades") == 1 && notedSince("already in", m),
                  "#75: the same outfit again: nothing rebuilt, nothing lost (%s)", metaped::list(metaped::simLook).c_str());
            {   // 0.11.0: a game whose build takes only the wardrobe's pieces and lands late: the glasses go on by hand once
                // it has landed, and stay (the fallback of the one build)
                const auto lateDress = metaped::simDress;
                metaped::simDress = [&](const std::vector<uint32_t>& items) {
                    std::vector<uint32_t> owned;
                    for (uint32_t it : items) if (it != specs) owned.push_back(it);
                    lateDress(owned);
                };
                late = 1.4;
                wardrobe::testWear(tee); frames(1200);
                m = g_notes.size();
                t0 = g_simTime;
                wardrobe::testApplyStoryList(outfit); frames(1500);
                frames(300);
                CHECK(has("shades") == 1 && has("alttshirts") == 1 && loggedSince("1 put on by hand after it", t0) == 1 && !notedSince("except", m),
                      "a build that leaves the glasses out and lands late: they go on once it has landed, and stay (%s)", metaped::list(metaped::simLook).c_str());
                metaped::simDress = lateDress;
            }
            // a piece the game never keeps on: reported, not counted as done
            g_simFrameHook = [&] { metaped::removeItem(Ped{}, specs, nullptr); };
            m = g_notes.size();
            t0 = g_simTime;
            wardrobe::testApplyStoryList(outfit); frames(1500);
            CHECK(notedSince("except", m) && !notedSince("exactly as saved", m),
                  "#75: glasses the game keeps taking off: reported as missing, not as success");
            g_simFrameHook = nullptr;
            metaped::simDress = syncDress;
            wardrobe::testWear(specs); frames(900);
        }
        {   // 0.12.1 (a 0.12.0 report): blue gloves (0x8C8642BF) and a black balaclava (0xC0DE3D00) put on with Wear by Hash
            // are in neither the catalog nor Extra Pieces; the game builds their key. The game won't add them to the
            // wardrobe, so they're live pieces, and their record holds no key. Saved in an outfit, then worn again: the
            // outfit's one build left them out without a word, the 1:1 pass had no key for them, and the outfit came back
            // without both ("except 2 pieces the game wouldn't change"). Now they go on by hand once the build has landed.
            const uint32_t gloves = 0x8C8642BFu, clava = 0xC0DE3D00u;
            const std::string wasWearing = wardrobe::testStoryOutfit();  // put back at the end, for the tests after this one
            g_pieceCat[gloves] = joaat("gloves"); g_pieceCat[clava] = joaat("wraps");
            metaped::simKeyless.insert(gloves); metaped::simKeyless.insert(clava);
            auto wears = [](uint32_t item) { return std::count(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(item)) > 0; };
            size_t m = g_notes.size();
            wardrobe::testWear(gloves); frames(900);
            wardrobe::testWear(clava); frames(900);
            CHECK(wears(gloves) && wears(clava) && !notedSince("didn't go on", m),
                  "0.12.1 setup: gloves and a balaclava by hash, outside the catalog and Extra Pieces, on Jason's live look (%s)", metaped::list(metaped::simLook).c_str());
            const std::string saved = wardrobe::testStoryOutfit();
            CHECK(saved.find("live:8C8642BF") != std::string::npos && saved.find("live:C0DE3D00") != std::string::npos &&
                  saved.find("=8C8642BF:EABE0032") != std::string::npos && saved.find("=C0DE3D00:BF718B3A") != std::string::npos,
                  "0.12.1: Save Current As keeps both, as live pieces and in the 1:1 list (%s)", saved.c_str());
            // he changes (another T-shirt from the wardrobe) and takes both off: the outfit puts them back in one press
            wardrobe::testWear(tee2); frames(900);
            metaped::removeItem(Ped{}, gloves, nullptr); metaped::removeItem(Ped{}, clava, nullptr); frames(5);
            CHECK(!wears(gloves) && !wears(clava), "0.12.1: both off before the outfit (%s)", metaped::list(metaped::simLook).c_str());
            m = g_notes.size();
            double t0 = g_simTime;
            wardrobe::testApplyStoryList(saved); frames(1500);
            CHECK(wears(gloves) && wears(clava) && notedSince("exactly as saved", m) && !notedSince("except", m) && loggedSince("in one build", t0) == 1,
                  "0.12.1: the saved outfit puts the gloves and the balaclava back, exactly as saved (%s)", metaped::list(metaped::simLook).c_str());
            frames(300);
            CHECK(wears(gloves) && wears(clava), "0.12.1: and they're still on 5 s later (%s)", metaped::list(metaped::simLook).c_str());
            // saved again from that: still both, as live pieces (Kerosene remembers them as its own after the outfit)
            const std::string again = wardrobe::testStoryOutfit();
            CHECK(again.find("live:8C8642BF") != std::string::npos && again.find("live:C0DE3D00") != std::string::npos,
                  "0.12.1: saved again after the outfit, both are still its live pieces (%s)", again.c_str());
            // an outfit saved before 0.11.0 (no 1:1 list, only live: pieces) brings them back too
            std::string old;
            { std::stringstream ss(saved); std::string t; while (std::getline(ss, t, ',')) if (!t.empty() && t[0] != '=') old += (old.empty() ? "" : ",") + t; }
            metaped::removeItem(Ped{}, gloves, nullptr); metaped::removeItem(Ped{}, clava, nullptr);
            wardrobe::testWear(tee); frames(900);
            m = g_notes.size();
            wardrobe::testApplyStoryList(old); frames(1500);
            CHECK(wears(gloves) && wears(clava) && !notedSince("except", m),
                  "0.12.1: an outfit with live: pieces only (no 1:1 list) puts both back too (%s)", metaped::list(metaped::simLook).c_str());
            // a piece the game keeps taking off: reported, never "exactly as saved"
            g_simFrameHook = [&] { metaped::removeItem(Ped{}, clava, nullptr); };
            wardrobe::testWear(tee2); frames(900);
            m = g_notes.size();
            wardrobe::testApplyStoryList(saved); frames(1500);
            CHECK(notedSince("except", m) && !notedSince("exactly as saved", m) && wears(gloves),
                  "0.12.1: a balaclava the game keeps taking off is reported, the gloves still go on (%s)", metaped::list(metaped::simLook).c_str());
            g_simFrameHook = nullptr;
            metaped::removeItem(Ped{}, gloves, nullptr); metaped::removeItem(Ped{}, clava, nullptr); frames(5);
            metaped::simKeyless.erase(gloves); metaped::simKeyless.erase(clava);
            wardrobe::testApplyStoryList(wasWearing); frames(1500);
            CHECK(!wears(gloves) && !wears(clava) && has("shades") == 1, "0.12.1: back in what he wore before (%s)", metaped::list(metaped::simLook).c_str());
        }
        {   // 0.12.1: a give the wardrobe refuses can leave the item as the character's outfit override, and the first override
            // cleared was kept as "the story outfit" (in game: the gloves, and the Buzz Cut). Restore Story Outfit then put
            // that piece on. A piece kept that way is now forgotten, never put on.
            const std::string path = g_root + "mods/Kerosene/outfits.ini";
            auto storyLine = [&path](const std::string* set) {
                std::string all, v; FILE* f = fopen(path.c_str(), "r"); char b[8192];
                while (f && fgets(b, sizeof b, f)) { if (!strncmp(b, "jason_story=", 12)) { v = b + 12; while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back(); } else all += b; }
                if (f) fclose(f);
                if (set) { f = fopen(path.c_str(), "w"); if (f) { fputs(all.c_str(), f); if (!set->empty()) fprintf(f, "jason_story=%s\n", set->c_str()); fclose(f); } }
                return v; };
            const std::string keep = storyLine(nullptr);
            const uint32_t specs = simcat::pick("Glasses");
            const std::string bogus = util_hex8(specs);
            storyLine(&bogus);
            const uint32_t held0 = g_simHeld;
            const size_t m = g_notes.size();
            wardrobe::testRestoreStoryOutfit(); frames(300);
            CHECK(notedSince("No story outfit was replaced yet", m) && g_simHeld == held0 && storyLine(nullptr).empty(),
                  "0.12.1: a piece kept as the story outfit (%s) is forgotten, never put on as one", bogus.c_str());
            storyLine(&keep);
        }
        {   // 0.12.1 (Syarx's #66): Wardrobe > Body Layers. Each layer of the body that isn't clothing, off and on; a layer
            // taken off stays off (the game puts it back, Kerosene takes it off again), after a restart too (body_layers.ini);
            // a saved outfit doesn't put it back; Put All Back does.
            const uint32_t pubic = 0x76978833u, freckles = 0x0BB0D001u, pubicCat = 0x5EC7A001u, skinCat = 0x5EC7A002u;
            g_pieceCat[pubic] = pubicCat; g_pieceCat[freckles] = skinCat;
            auto wears = [](uint32_t item) { return std::count(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(item)) > 0; };
            auto put = [](uint32_t item, uint32_t cat) { metaped::simDefs.resize(metaped::simLook.size()); metaped::simLook.push_back(cat); metaped::simDefs.push_back(item); };
            auto layersFile = [] { std::string v; FILE* f = fopen((g_root + "mods/Kerosene/body_layers.ini").c_str(), "r"); char b[512];
                                   while (f && fgets(b, sizeof b, f)) if (b[0] != '#' && strchr(b, '=')) v += b; if (f) fclose(f); return v; };
            put(pubic, pubicCat); put(freckles, skinCat);
            const std::string withLayers = wardrobe::testStoryOutfit();  // an outfit saved with every layer on
            std::vector<std::string> rows;
            wardrobe::testLayers(&rows, "");
            const bool listed = std::find(rows.begin(), rows.end(), "Pubic hair") != rows.end() &&
                                std::any_of(rows.begin(), rows.end(), [](const std::string& r) { return r.find("0BB0D001") != std::string::npos; });
            const bool noClothes = std::none_of(rows.begin(), rows.end(), [](const std::string& r) { return r.find("Shades") != std::string::npos || r.find("Glasses") != std::string::npos; });
            CHECK(listed && noClothes, "Body Layers: the body's layers are listed (pubic hair by name, an unnamed one by its item), no clothing (%zu rows)", rows.size());
            size_t m = g_notes.size();
            CHECK(wardrobe::testLayers(nullptr, "Pubic hair"), "Body Layers: Pubic hair selected");
            frames(300);
            CHECK(!wears(pubic) && wears(freckles) && notedSince("Pubic hair off", m) && layersFile().find("76978833") != std::string::npos,
                  "Body Layers: that layer comes off, the other stays, and it's kept in body_layers.ini (%s)", metaped::list(metaped::simLook).c_str());
            CHECK(wardrobe::testReloadLayers() == 1, "Body Layers: body_layers.ini read back as at the next game start: the layer is still kept off");
            double t0 = g_simTime;
            put(pubic, pubicCat); frames(60);  // the game builds the look again
            CHECK(!wears(pubic) && loggedSince("taken off again", t0) == 1, "Body Layers: the game puts it back: taken off again within a second");
            frames(30);
            const int reads0 = wardrobe::testLayersReads();
            frames(300);
            const int reads = wardrobe::testLayersReads() - reads0;
            CHECK(!wears(pubic) && loggedSince("taken off again", t0) == 1 && reads == 0,
                  "Body Layers: 5 s with the look unchanged: nothing taken off again, no piece read but the look (%d reads)", reads);
            m = g_notes.size();
            t0 = g_simTime;
            wardrobe::testApplyStoryList(withLayers); frames(1500);
            CHECK(!wears(pubic) && !notedSince("except", m) && loggedSince("taken off again", t0) == 0,
                  "Body Layers: an outfit saved with the layer on leaves it off (never put back on to be taken off again), and says nothing differs (%s)",
                  metaped::list(metaped::simLook).c_str());
            m = g_notes.size();
            CHECK(wardrobe::testLayers(nullptr, "Put All Back"), "Body Layers: Put All Back");
            frames(300);
            CHECK(wears(pubic) && notedSince("1 of 1 layers back on", m) && layersFile().empty(), "Body Layers: Put All Back: the layer is back, body_layers.ini empty (%s)",
                  metaped::list(metaped::simLook).c_str());
            metaped::removeItem(Ped{}, pubic, nullptr); metaped::removeItem(Ped{}, freckles, nullptr); frames(5);
        }
        {   // #40 (kleokaye-del): mission and cutscene outfits. The game keeps them as looks of Jason's and Lucia's own models;
            // Character Looks was only on the page for a model you became (which breaks the story), now it's on their own
            // Wardrobe page, works on the real Jason, and an outfit saved in a look comes back in it.
            const uint32_t specs = simcat::pick("Glasses");
            looks::simOn = true; looks::simLooks[mkey("cs_jason_test")] = 4; looks::simLoadSeconds = 0.3; looks::simRefuseAsks = 0;
            int lookOn = -1, lookCalls = 0;
            looks::simDress = [&](const Ped&, int i) {  // a mission look: the clothes replaced by its own
                lookOn = i; ++lookCalls;
                for (size_t k = metaped::simLook.size(); k-- > 0;)
                    if (metaped::simDefs[k]) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
                metaped::simLook.push_back(joaat("costume")); metaped::simDefs.push_back(0x7E000000u + uint32_t(i));
            };
            g_pieceCat[0x7E000002u] = joaat("costume");
            size_t m = g_notes.size();
            wardrobe::testStoryLook(2); frames(900);
            CHECK(lookOn == 2 && has("costume") == 1 && !has("tshirts") && wardrobe::testStoryLastLook() == 2 && notedSince("is in look 2", m),
                  "#40: Jason's Wardrobe > Character Looks > Look 2: the real Jason in it, in place (%s)", metaped::list(metaped::simLook).c_str());
            CHECK(countCalls("_FORCE_DESPAWN_PERSCHAR") == despawns && g_playerPed == 0x8888, "#40: still Jason, nothing respawned");
            wardrobe::testWear(specs); frames(900);  // glasses over the mission look
            const std::string inLook = wardrobe::testStoryOutfit();
            CHECK(inLook.find("look:2") != std::string::npos && has("shades") == 1, "#40: Save Current As keeps the look and the glasses (%s)", inLook.c_str());
            wardrobe::testWear(tee); frames(900);  // a wardrobe change: the wardrobe's clothes take the look's place
            CHECK(!has("costume") && has("tshirts") == 1 && wardrobe::testStoryLastLook() < 0 && wardrobe::testStoryOutfit().find("look:") == std::string::npos,
                  "#40: a wardrobe change replaces the look, and the outfit no longer claims it (%s)", metaped::list(metaped::simLook).c_str());
            const int calls = lookCalls;
            m = g_notes.size();
            const double t0 = g_simTime;
            wardrobe::testApplyStoryList(inLook); frames(1500);
            CHECK(lookCalls == calls + 1 && lookOn == 2 && has("costume") == 1 && has("shades") == 1 && loggedSince("live look: 1 of 1 on", t0) == 1 &&
                  notedSince("the test outfit", m), "#40: wearing that outfit puts the look back on, with the glasses over it (%s)", metaped::list(metaped::simLook).c_str());
            wardrobe::testApplyStoryList(inLook); frames(900);
            CHECK(lookCalls == calls + 1 && has("costume") == 1 && has("shades") == 1, "#40: pressed again: already in it, the look isn't put on twice");
            // Take Off Everything takes the look off without a wardrobe change: Kerosene must not go on believing it's on
            // (an independent review found the outfit then did nothing and said it worked)
            wardrobe::testTakeAll(); frames(600);
            CHECK(!has("costume") && wardrobe::testStoryLastLook() < 0 && wardrobe::testStoryOutfit().find("look:") == std::string::npos,
                  "#40: Take Off Everything: the look is off, and Save Current As no longer claims it (%s)", metaped::list(metaped::simLook).c_str());
            m = g_notes.size();
            wardrobe::testApplyStoryList(inLook); frames(1500);
            CHECK(lookCalls == calls + 2 && has("costume") == 1 && has("shades") == 1 && !notedSince("already in", m),
                  "#40: and the outfit puts the look back on after it (%s)", metaped::list(metaped::simLook).c_str());
            // the game dressed him itself (a cutscene, a safe house): the look's pieces aren't on, so it goes on again
            for (size_t k = metaped::simLook.size(); k-- > 0;)
                if (metaped::simDefs[k] == 0x7E000002u) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
            wardrobe::testApplyStoryList(inLook); frames(1500);
            CHECK(lookCalls == calls + 3 && has("costume") == 1, "#40: the game took the look off by itself: the outfit puts it on again");
            looks::simDress = nullptr; looks::simOn = false; looks::simLooks.clear();
            wardrobe::testWear(tee); frames(900);
            {   // a rebuild after Take Off Everything, into an outfit the wardrobe already matches, isn't "already in"
                std::string cur = wardrobe::testStoryOutfit();
                const size_t k = cur.find(",live:");
                if (k != std::string::npos) cur = cur.substr(0, k);
                wardrobe::testTakeAll(); frames(600);
                m = g_notes.size();
                const int d0 = dresses;
                wardrobe::testApplyStoryList(cur); frames(1500);
                CHECK(dresses == d0 + 1 && has("tshirts") == 1 && !notedSince("already in", m) && notedSince("the test outfit", m),
                      "#75: after Take Off Everything the same outfit dresses him again, and doesn't claim he was already in it (%s)",
                      metaped::list(metaped::simLook).c_str());
            }
            wardrobe::testWear(specs); frames(900);
        }
        {   // TheAngryPenguin's report (0.12.0): a mask the game put on (bought in its shop, picked up in a mission: not in the
            // wardrobe inventory, not put on with Kerosene) disappeared while the Wardrobe was used, and Save Current As /
            // Wear Outfit lost it. Here the game puts on a catalog mask and a kit-table piece (outside the catalog), both with
            // no key in their record, as the game's own pieces can be. Every Wardrobe page is opened and built again: nothing
            // may come off or be dressed again. A change made in the Wardrobe (another hat) builds the look: both stay on.
            // The outfit is saved, the game takes both off, and wearing the outfit puts both back.
            uint32_t kitPack = 0;
            const uint32_t mask = simcat::pick("Masks"), kit = wardrobe::testExtraPick(2, 1, &kitPack), hat3 = simcat::pick("Hats & Caps", 3);
            g_pieceCat[mask] = joaat("masks"); g_pieceCat[kit] = joaat("neckwear"); g_pieceCat[hat3] = joaat("hats");
            invAdd(40, 3, hat3, false);
            metaped::simKeyless.insert(mask); metaped::simKeyless.insert(kit);
            auto gamePuts = [](uint32_t item, const char* cat) { metaped::simDefs.resize(metaped::simLook.size()); metaped::simLook.push_back(joaat(cat)); metaped::simDefs.push_back(item); };
            auto wears = [](uint32_t item) { return std::count(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(item)) > 0; };
            gamePuts(mask, "masks"); gamePuts(kit, "neckwear");
            bool inInv = false; for (auto& [g, r] : g_inv) inInv |= r.item == mask || r.item == kit;
            CHECK(mask && kit && hat3 && !inInv && wears(mask) && wears(kit), "the game put a mask (%08X, not in the wardrobe) and a kit piece (%08X) on Jason (%s)", mask, kit,
                  metaped::list(metaped::simLook).c_str());
            const std::vector<uint64_t> lookBefore = metaped::simDefs;
            const int d0 = dresses, r0 = metaped::simRemoves;
            const double tv = g_simTime;
            const bool wasOpen = ui::isOpen();
            ui::open(); frames(3);
            int pages = 0, gone = 0;
            for (int i = 0; wardrobe::testOpenWardrobePage(i, mask); ++i) {
                ++pages;
                frames(90);  // drawn (each row's value, the once-a-second ones too), the wardrobe's tick and the guard
                ui::refresh(); frames(30);
                if (!wears(mask) || !wears(kit)) ++gone;
            }
            for (int i = 0; i < pages; ++i) ui::pop();
            if (!wasOpen) ui::close();
            frames(3);
            CHECK(pages == 18 && !gone && wears(mask) && wears(kit) && metaped::simDefs == lookBefore && dresses == d0 && metaped::simRemoves == r0 &&
                  loggedSince("wardrobe: took", tv) == 0 && loggedSince("in one build", tv) == 0,
                  "every Wardrobe page opened and rebuilt (%d, Jason's and a model's): nothing taken off or dressed again, the mask on throughout (%d pages without it, %d builds, %d removals) (%s)",
                  pages, gone, dresses - d0, metaped::simRemoves - r0, metaped::list(metaped::simLook).c_str());
            size_t m = g_notes.size();
            const double th = g_simTime;
            const int d1 = dresses;
            wardrobe::testWear(hat3); frames(900);
            CHECK(wears(hat3) && wears(mask) && wears(kit) && notedSince("Jason", m) && dresses == d1 + 1 && loggedSince("not from the wardrobe kept over the change", th) == 1,
                  "another hat from the Wardrobe (the look built again): the game's mask and kit piece stay on (%s)", metaped::list(metaped::simLook).c_str());
            for (uint32_t it : {mask, kit}) { metaped::removeItem(Ped{}, it, nullptr); gamePuts(it, it == mask ? "masks" : "neckwear"); }  // on once, whatever happened above
            const std::string saved = wardrobe::testStoryOutfit();
            char mt[16], kt[16]; snprintf(mt, sizeof mt, "=%08X:", mask); snprintf(kt, sizeof kt, "=%08X:", kit);
            CHECK(saved.find(mt) != std::string::npos && saved.find(kt) != std::string::npos, "Save Current As keeps the game's mask and the kit piece (%s)", saved.c_str());
            metaped::removeItem(Ped{}, mask, nullptr); metaped::removeItem(Ped{}, kit, nullptr); frames(5);
            m = g_notes.size();
            wardrobe::testApplyStoryList(saved); frames(1500);
            CHECK(wears(mask) && wears(kit) && notedSince("exactly as saved", m), "wearing that outfit puts the mask and the kit piece back, 1:1 (%s)", metaped::list(metaped::simLook).c_str());
            {   // Put Clothes Back builds the look from the wardrobe too: the game's own pieces stay on, and after Take Off
                // Everything they come back with the clothes
                for (uint32_t it : {mask, kit}) if (!wears(it)) gamePuts(it, it == mask ? "masks" : "neckwear");
                m = g_notes.size();
                const int dp = dresses;
                wardrobe::testPutBack(); frames(1500);
                CHECK(dresses > dp && wears(mask) && wears(kit) && notedSince("dressed again", m),
                      "Put Clothes Back: dressed from the wardrobe, the game's mask and kit piece still on (%s)", metaped::list(metaped::simLook).c_str());
                wardrobe::testTakeAll(); frames(600);
                CHECK(!wears(mask) && !wears(kit), "Take Off Everything takes the game's mask and kit piece off too (%s)", metaped::list(metaped::simLook).c_str());
                m = g_notes.size();
                wardrobe::testPutBack(); frames(1500);
                CHECK(wears(mask) && wears(kit) && wears(hat3) && wears(simcat::pick("Glasses")) && notedSince("dressed again", m),
                      "Put Clothes Back after Take Off Everything: the clothes, the glasses put on with Kerosene and the game's mask and kit piece back on (%s)", metaped::list(metaped::simLook).c_str());
            }
            metaped::removeItem(Ped{}, mask, nullptr); metaped::removeItem(Ped{}, kit, nullptr); frames(5);
            metaped::simKeyless.erase(mask); metaped::simKeyless.erase(kit);
        }
        {   // Wear Their Look (0.11.0): Jason in another character's look, still Jason to the game. The look's head, body
            // and hair are watched; when the game dresses him again they go back on; the Wardrobe is paused meanwhile.
            const uint64_t cal = mkey("cs_cal_test"), jasonModel = mkey("cs_jason_test");
            const uint64_t calHead = 0x4EAD0CA1u, ownHead = 0x4EAD0A50u;
            looks::simOn = true; looks::simLooks[cal] = 3; looks::simLooks[jasonModel] = 4; looks::simLoadSeconds = 0.3; looks::simRefuseAsks = 0;
            auto setHead = [](uint64_t def) {
                for (size_t k = metaped::simLook.size(); k-- > 0;)
                    if (metaped::simLook[k] == joaat("heads")) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
                metaped::simLook.push_back(joaat("heads")); metaped::simDefs.resize(metaped::simLook.size() - 1); metaped::simDefs.push_back(def);
            };
            auto headIs = [](uint64_t def) {
                for (size_t k = 0; k < metaped::simLook.size(); ++k) if (metaped::simLook[k] == joaat("heads") && k < metaped::simDefs.size() && metaped::simDefs[k] == def) return true;
                return false;
            };
            // Cal's look also brings his chain (a necklace): a piece Jason never wears, which Restore has to take off.
            const uint32_t calChain = 0x0C4A1700u;
            auto setPiece = [](const char* cat, uint32_t item, bool on) {
                for (size_t k = metaped::simLook.size(); k-- > 0;)
                    if (k < metaped::simDefs.size() && metaped::simDefs[k] == item) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
                if (on) { metaped::simDefs.resize(metaped::simLook.size()); metaped::simLook.push_back(joaat(cat)); metaped::simDefs.push_back(item); }
            };
            int dressesNow = 0;
            looks::simDress = [&](const Ped& who, int) {  // a whole look: its own head (and Cal's chain)
                if (who.a != 0x8888 && who.a != g_playerPed) return;  // a hidden ped's look is simLookOf's
                ++dressesNow;
                setHead(looks::simLastDonor == cal ? calHead : ownHead);
                setPiece("necklaces", calChain, looks::simLastDonor == cal);
            };
            // Jason built afresh from his story record (the way back): his own head; his clothes as they are
            g_simRebuild = true;
            g_simOnRespawn = [&] { setHead(ownHead); };
            // a hidden ped Kerosene makes of Jason's model (to read the body every Jason has): his own head and body
            metaped::simLookOf = [&](const Ped& p, std::vector<metaped::Component>* out) {
                if (p.a == 0x8888 || p.a == g_playerPed || !alive(p.a)) return false;
                if (W[p.a].model == jasonModel) { out->push_back({joaat("heads"), ownHead}); return true; }
                if (W[p.a].model == cal) { out->push_back({joaat("heads"), calHead}); out->push_back({joaat("necklaces"), calChain}); return true; }
                return false;
            };
            g_pedOk.insert(cal);
            setHead(ownHead);
            *wearlook::mode() = 0;
            bool ok = false; std::string why;
            size_t m = g_notes.size();
            jobs::post("wear", [&] { ok = wearlook::start(cal, 1, &why) == 1; });
            for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
            frames(30);
            CHECK(ok && looks::simLastDonor == cal && headIs(calHead) && g_playerPed == 0x8888 && notedSince("Still Jason to the game", m),
                  "Wear Their Look: Jason wears Cal's look 1 (his head and body), and is still Jason (%s)", why.c_str());
            CHECK(wearlook::status().find("Jason as") != std::string::npos && countCalls("_0x0AB768C90340657C", 0) >= 0, "the page says whose look Jason wears (%s)",
                  wearlook::status().c_str());
            // the Wardrobe is paused while a look is worn (its change would be undone)
            m = g_notes.size();
            const bool teeWorn = g_inv[5].worn;
            wardrobe::testWear(tee2); frames(200);
            CHECK(notedSince("is wearing", m) && g_inv[5].worn == teeWorn, "a Wardrobe change while wearing a look: refused with a reason, the wardrobe unchanged");
            // the game dresses Jason again (a safe house): the look goes back on by itself
            double t0 = g_simTime;
            setHead(ownHead);
            frames(60 * 10);
            CHECK(headIs(calHead) && loggedSince("put back", t0) == 1, "the game put Jason's own look back: Cal's look is back on within seconds, once");
            // a mission keeps its outfit on him: the watcher stops after 10 put-backs in a minute, and says so
            m = g_notes.size();
            g_simFrameHook = [&] { if (headIs(calHead)) setHead(ownHead); };
            frames(60 * 70);
            g_simFrameHook = nullptr;
            for (size_t k = 0; k < g_logs.size(); ++k) if (g_logT[k] >= t0 && g_logs[k].find("wear") != std::string::npos) printf("    [dbg] %.1f %s\n", g_logT[k], g_logs[k].c_str());
            CHECK(notedSince("Wear Their Look paused", m) && wearlook::status().find("paused") != std::string::npos, "a scripted outfit that keeps coming back: paused, with a reason");
            wearlook::again();
            for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
            CHECK(headIs(calHead) && wearlook::status().find("paused") == std::string::npos, "Wear Again: on again, the watcher running");
            // a new session (a load): the look comes back by itself once he's in control
            wearlook::testReset();
            setHead(ownHead);
            t0 = g_simTime;
            frames(60 * 8);
            CHECK(headIs(calHead) && wearlook::model() == cal, "after a load: Cal's look comes back on its own (wear_look.ini)");
            // Revert: his own look, then his wardrobe's clothes
            m = g_notes.size();
            const double t0r = g_simTime;
            wearlook::revert();
            for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
            frames(60 * 6);
            CHECK(loggedSince("put back", t0r) == 0 && headIs(ownHead) && notedSince("looks like themselves again", m) && wearlook::status().find("as themselves") != std::string::npos,
                  "Revert to Yourself: Jason's own look, and it stays (%s; donor %llx head own %d)", wearlook::status().c_str(), (unsigned long long)looks::simLastDonor, headIs(ownHead));
            {   // The way back (0.11.0): a worn look kept across a restart, and the game holding it in its own outfit after
                // Restore Original Character (in game, 2026-12-11: "it flashes Lucia for a second but I'm still the ped").
                auto readIni = [&](const char* key) {
                    FILE* f = fopen((g_root + "mods/Kerosene/wear_look.ini").c_str(), "r"); char line[512]; std::string v;
                    while (f && fgets(line, sizeof line, f)) { std::string l(line); if (l.rfind(std::string(key) + "=", 0) == 0) { v = l.substr(strlen(key) + 1); while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back(); } }
                    if (f) fclose(f);
                    return v;
                };
                std::string iniBefore;
                { FILE* f = fopen((g_root + "mods/Kerosene/wear_look.ini").c_str(), "rb"); char b[4096]; size_t n;
                  while (f && (n = fread(b, 1, sizeof b, f)) > 0) iniBefore.append(b, n); if (f) fclose(f); }
                auto pressRestore = [&] {
                    for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                    peds::testRestore();  // the row's own code (a job)
                    for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                    frames(30);
                    return true;
                };
                // Cal's look on, kept: a new session puts it back on by itself (what the player saw after a restart).
                auto itemsNow = [] { std::vector<uint64_t> v; for (size_t k = 0; k < metaped::simLook.size(); ++k) if (k < metaped::simDefs.size() && metaped::simDefs[k]) v.push_back(metaped::simDefs[k]); std::sort(v.begin(), v.end()); return v; };
                auto listOf = [](const std::vector<uint64_t>& v) { std::string o; char b[16]; for (uint64_t x : v) { snprintf(b, sizeof b, "%08X ", uint32_t(x)); o += b; } return o; };
                const std::vector<uint64_t> asBefore = itemsNow();
                m = g_notes.size();
                jobs::post("wear", [&] { ok = wearlook::start(cal, 1, &why) == 1; });
                for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                wearlook::testReset();
                setHead(ownHead);
                frames(60 * 8);
                CHECK(headIs(calHead) && readIni("jason_on") == "1", "way back: after a restart Jason is in Cal's look again (Keep It On)");
                // 0.11.0 outfits: saved while he wears Cal's look, the outfit keeps the look (wear:) with every piece
                const std::string withLook = wardrobe::testStoryOutfit();
                CHECK(withLook.find("wear:") != std::string::npos && withLook.find(",=") != std::string::npos,
                      "a story outfit saved in Wear Their Look keeps the look (wear:) and every piece 1:1");
                {   // 0.11.0: put on again while he's in that look: no fresh build, quick, and the look stays on
                    const double ta = g_simTime;
                    const size_t ma = g_notes.size();
                    wardrobe::testApplyStoryList(withLook);
                    int fr = 0;
                    for (; fr < 60 * 20 && (jobs::busy() || fr < 5); ++fr) frame();
                    CHECK(loggedSince("built afresh", ta) == 0 && headIs(calHead) && readIni("jason_on") == "1" && fr < 60 * 4 &&
                              (notedSince("is already in", ma) || notedSince("exactly as saved", ma)),
                          "an outfit saved in the look, put on while he wears it: no fresh build, the look stays, done in %.1f s", fr / 60.0);
                    // Outfits picked one after the other: the ones waiting behind are skipped (no queue of outfits seconds apart)
                    const double tb = g_simTime;
                    for (int k = 0; k < 3; ++k) wardrobe::testApplyStoryList(withLook), frame();  // the first one starts at once
                    for (int i = 0; i < 60 * 20 && (jobs::busy() || i < 5); ++i) frame();
                    CHECK(loggedSince("skipped: another outfit was picked after it", tb) == 1, "three outfit presses: the one queued behind the first is skipped, only the newest goes on next");
                }
                {   // 0.11.0, in game 2026-12-11: Wardrobe > Restore Story Outfit pressed while he wore the look (Keep It On on):
                    // the story outfit went on and Keep It On put the look straight back, three presses running. Now the look
                    // comes off first and stays off. The game spawns the rebuilt Jason at its own spot (the "pond", 900,900
                    // here) and, a moment after he's moved back, puts him there once more: he ends on your spot anyway.
                    const float px = W[g_playerPed].x, py = W[g_playerPed].y;
                    int fr = 0, moved = 0, takenAt = -1;
                    g_simFrameHook = [&] {
                        ++fr;
                        if (g_playerPed == 0x8888 && takenAt < 0 && W[0x8888].x != 900.f) takenAt = fr;  // moved back to you
                        if (takenAt >= 0 && fr == takenAt + 2 && !moved) { W[0x8888].x = 900; W[0x8888].y = 900; ++moved; }
                    };
                    const size_t mc = g_notes.size();
                    const double tc = g_simTime;
                    auto storyKept = [] { std::string v; FILE* f = fopen((g_root + "mods/Kerosene/outfits.ini").c_str(), "r"); char b[4096];
                                           while (f && fgets(b, sizeof b, f)) if (!strncmp(b, "jason_story=", 12)) { v = b + 12; while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back(); }
                                           if (f) fclose(f); return v; };
                    const std::string kept0 = storyKept();
                    g_simHeldOnSpawn = 0x51181400u;  // as in game: the outfit made for the look, back after every build
                    g_simHeld = 0x51181400u;
                    wardrobe::testRestoreStoryOutfit();
                    for (int i = 0; i < 60 * 20 && (jobs::busy() || i < 5); ++i) frame();
                    frames(60 * 6);  // Keep It On would have put the look back by now
                    g_simFrameHook = nullptr;
                    g_simHeldOnSpawn = 0;
                    CHECK(storyKept() == kept0 && g_simHeld == 0,
                          "the outfit the game made for the look is cleared and never kept as the story outfit (kept %s, held %08X)",
                          storyKept().c_str(), g_simHeld);
                    const float dx = W[g_playerPed].x - px, dy = W[g_playerPed].y - py;
                    CHECK(!headIs(calHead) && readIni("jason_on") == "0" && loggedSince("put back", tc) == 0 && notedSince("Wear Their Look is off", mc),
                          "Restore Story Outfit while in the look: the look comes off and Keep It On doesn't put it back");
                    CHECK(!W[g_playerPed].frozen && W[g_playerPed].collision && W[g_playerPed].visible,
                          "and he can move: not frozen, collision on, visible (frozen %d, collision %d, visible %d)",
                          int(W[g_playerPed].frozen), int(W[g_playerPed].collision), int(W[g_playerPed].visible));
                    CHECK(moved == 1 && dx * dx + dy * dy < 9.f && loggedSince("spawned 0x", tc) >= 1,
                          "rebuilt at the game's spot and moved there again by the game: Jason ends on your spot (%.0f, %.0f from %.0f, %.0f)",
                          W[g_playerPed].x, W[g_playerPed].y, px, py);
                    // the look back on for what follows, over what he wore before (the story outfit has no shades)
                    { const std::vector<uint64_t> on = itemsNow(); if (!std::count(on.begin(), on.end(), 0x614A7A58ull)) setPiece("shades", 0x614A7A58u, true); }
                    CHECK(itemsNow() == asBefore, "(dressed as before the look again: %s)", listOf(itemsNow()).c_str());
                    jobs::post("wear", [&] { ok = wearlook::start(cal, 1, &why) == 1; });
                    for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                    CHECK(ok && headIs(calHead), "Cal's look on again");
                }
                // (The simulator's wardrobe dressing replaces the whole look, head too, so "himself" is "not in Cal's look" here.)
                // The game holds the look in its own outfit: a second after Jason is dressed in his own look, it dresses him
                // in Cal's again, once (the flash).
                int redressAt = -1, redressed = 0, frame0 = 0;
                g_simFrameHook = [&] {
                    ++frame0;
                    if (!headIs(calHead) && redressAt < 0 && redressed == 0) redressAt = frame0 + 60;
                    if (redressAt >= 0 && frame0 >= redressAt) { setHead(calHead); redressAt = -1; ++redressed; }
                };
                m = g_notes.size();
                double t1 = g_simTime;
                const int cams0 = g_camsMade;
                CHECK(pressRestore(), "way back: Restore Original Character (the row's code)");
                frames(60 * 3);
                g_simFrameHook = nullptr;
                CHECK(redressed == 1 && !headIs(calHead) && notedSince("You're yourself again", m) && !notedSince("already your own", m),
                      "Restore Original Character takes the look off, and when the game dresses Jason in it again it goes back off (%d)", redressed);
                CHECK(itemsNow() == asBefore, "and Jason wears exactly what he wore before the look: nothing of it left, nothing added (%s / before %s)",
                      listOf(itemsNow()).c_str(), listOf(asBefore).c_str());
                CHECK(loggedSince("again after", t1) + loggedSince("the head or body differs", t1) >= 1 && readIni("jason_on") == "0" && readIni("jason_guard") == "1" && !readIni("jason_donor").empty(),
                      "logged when the game put it back; wear_look.ini: the look off, the guard on, the look's pieces known (%s)", readIni("jason_donor").c_str());
                CHECK(g_camsMade > cams0 && g_cams.empty() && !g_renderScript,
                      "the view is held by a script camera while Jason is built afresh (no jump to where the game spawns him), and released after (%d made)",
                      g_camsMade - cams0);
                // Later (a safe house, a load of a save made in the look): the game dresses him in Cal's look on its own.
                t1 = g_simTime;
                setHead(calHead);
                setPiece("necklaces", calChain, true);
                frames(60 * 6);
                CHECK(!headIs(calHead) && itemsNow() == asBefore && loggedSince("pieces of the look they wore are on Jason again", t1) == 1,
                      "the guard: the game dresses him in the look later (head and chain): both off again within seconds (%s)", listOf(itemsNow()).c_str());
                // A new session: the look doesn't come back (it's off), and the guard still knows it.
                wearlook::testReset();
                frames(60 * 6);
                CHECK(!headIs(calHead) && wearlook::model() == 0, "a new session: the look stays off");
                t1 = g_simTime;
                setHead(calHead);
                frames(60 * 8);
                CHECK(!headIs(calHead) && loggedSince("pieces of the look they wore are on Jason again", t1) == 1, "and in a new session the guard still puts his own look back");
                // As himself, Restore says so and does nothing.
                m = g_notes.size();
                const int dress0 = dressesNow;
                CHECK(pressRestore() && notedSince("You're already your own character", m) && dressesNow == dress0,
                      "Restore as himself: \"already your own character\", nothing dressed");
                {   // three quick presses: one Restore (the others wait for it), not three in a row
                    for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                    const size_t q0 = jobs::queued();
                    peds::testRestore(); frame(); peds::testRestore(); frame(); peds::testRestore();
                    CHECK(jobs::queued() <= q0 + 1, "three quick Restore presses: one Restore queued or running (%zu queued)", jobs::queued() - q0);
                    for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                    frames(30);
                }
                // The game's own record holds the look (a save made in it): built afresh from the record he comes back with
                // Cal's chain on, and a scarf the look never had: both come off, and he wears exactly what he wore before.
                {
                    const uint32_t scarf = 0x5CA4F000u;
                    jobs::post("wear", [&] { ok = wearlook::start(cal, 1, &why) == 1; });
                    for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                    const std::vector<uint64_t> before2 = asBefore;
                    // a moment after he's built afresh the game dresses him from the record again: the chain and a scarf
                    int at = -1, added = 0, fr = 0;
                    g_simOnRespawn = [&] { setHead(ownHead); at = fr + 40; };
                    g_simFrameHook = [&] { ++fr; if (at >= 0 && fr >= at && added == 0) { setPiece("necklaces", calChain, true); setPiece("scarves", scarf, true); ++added; at = -1; } };
                    m = g_notes.size();
                    pressRestore();
                    frames(60 * 2);
                    g_simFrameHook = nullptr;
                    g_simOnRespawn = [&] { setHead(ownHead); };
                    CHECK(added == 1 && loggedSince("off necklaces:0C4A1700", 0) >= 1, "the chain and scarf the record put on were seen and taken off (%d)", added);
                    CHECK(ok && itemsNow() == before2 && notedSince("You're yourself again", m),
                          "a record that holds the look (and a piece it adds): Restore leaves Jason exactly as before (%s)", listOf(itemsNow()).c_str());
                }
                // A game that won't let go: paused after 4 put-backs in a minute, and said.
                m = g_notes.size();
                g_simFrameHook = [&] { if (!headIs(calHead)) setHead(calHead); };
                frames(60 * 40);
                g_simFrameHook = nullptr;
                CHECK(notedSince("keeps dressing Jason in a look they wore", m), "a game that keeps dressing him in it: the guard stops and says so");
                g_simFrameHook = nullptr;
                pressRestore();
                frames(60 * 4);
                CHECK(!headIs(calHead), "and Restore Original Character puts his own look on again");
                // ...and wearing that outfit later puts the look back on him (his look from Wear Their Look again)
                for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                m = g_notes.size();
                wardrobe::testApplyStoryList(withLook);
                for (int i = 0; i < 3000 && (jobs::busy() || i < 5); ++i) frame();
                frames(60);
                CHECK(headIs(calHead) && wearlook::active() && notedSince("exactly as saved", m),
                      "wearing the outfit saved in Cal's look: Cal's look is back on Jason, exactly as saved");
                pressRestore();
                frames(60 * 4);
                for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                { FILE* f = fopen((g_root + "mods/Kerosene/wear_look.ini").c_str(), "wb"); if (f) { fwrite(iniBefore.data(), 1, iniBefore.size(), f); fclose(f); } }
                wearlook::testReset();  // the tests below start from the file as it was
                despawns = countCalls("_FORCE_DESPAWN_PERSCHAR");  // the rebuilds above are the way back's, not the wardrobe's
                setPiece("necklaces", calChain, false);
                frames(10);
            }
            {   // 0.11.1 (#116 #119 #123): a lead who wore a look once costs nothing while nothing happens, a piece the way back
                // can do nothing about is never fought, and one the game puts back after every fix is left alone for good.
                const std::string iniPath = g_root + "mods/Kerosene/wear_look.ini";
                std::string iniKeep;
                { FILE* f = fopen(iniPath.c_str(), "rb"); char b[4096]; size_t n; while (f && (n = fread(b, 1, sizeof b, f)) > 0) iniKeep.append(b, n); if (f) fclose(f); }
                auto iniValue = [&](const char* key) {
                    FILE* f = fopen(iniPath.c_str(), "r"); char line[2048]; std::string v;
                    while (f && fgets(line, sizeof line, f)) { std::string l(line); if (l.rfind(std::string(key) + "=", 0) == 0) { v = l.substr(strlen(key) + 1); while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back(); } }
                    if (f) fclose(f);
                    return v;
                };
                auto chainOn = [&] { for (uint64_t d : metaped::simDefs) if (d == calChain) return true; return false; };
                // Cal's look 2 also brings a skin detail (a category Kerosene has no name for: no build changes it)
                const uint32_t calInk = 0x1A7700F1u;
                auto lookOfBefore = metaped::simLookOf;
                metaped::simLookOf = [&, lookOfBefore](const Ped& p, std::vector<metaped::Component>* out) {
                    const bool r = lookOfBefore(p, out);
                    if (r && W[p.a].model == cal) out->push_back({joaat("skin_detail_test"), calInk});
                    return r;
                };
                bool worn = false;
                jobs::post("wear", [&] { worn = wearlook::start(cal, 2, &why) == 1; });
                for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                peds::testRestore();
                for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 6);
                CHECK(worn && !headIs(calHead) && !chainOn() && iniValue("jason_guard") == "1" && iniValue("jason_on") == "0",
                      "0.11.1 guard: (Cal's look 2 worn, then Restore: Jason is himself, the guard on)");
                // A minute with nothing happening: the guard reads what he wears, and that's all (0.11.0 walked the whole
                // wardrobe inventory every 5 s and read his pieces twice a second for as long as a look had been worn)
                double t = g_simTime;
                frames(60 * 60);
                CHECK(countCalls("_INVENTORY_GET_INVENTORY_ITEM_CHILD", t) == 0 && countCalls("_FORCE_DESPAWN_PERSCHAR", t) == 0 &&
                          loggedSince("pieces of the look they wore", t) == 0,
                      "0.11.1 guard: a minute with nothing happening: no wardrobe walk, no rebuild, no fix (%d wardrobe reads, %d builds)",
                      countCalls("_INVENTORY_GET_INVENTORY_ITEM_CHILD", t), countCalls("_FORCE_DESPAWN_PERSCHAR", t));
                // The look's skin detail on him (the game's dressing brings it): nothing the way back can change, never fought
                t = g_simTime;
                setPiece("skin_detail_test", calInk, true);
                frames(60 * 20);
                CHECK(loggedSince("pieces of the look they wore", t) == 0 && countCalls("_FORCE_DESPAWN_PERSCHAR", t) == 0,
                      "0.11.1 guard: a skin detail of the look's (no name, no build changes it) is left alone: no fix, no rebuild");
                setPiece("skin_detail_test", calInk, false);
                frames(60 * 3);
                // Cal's chain, which the game puts back a second after every time it comes off (the lead's own record has it,
                // or a scripted outfit): a few fixes, then left alone for good, and said, instead of a fix every few seconds
                int fr = 0, at = -1, putBack = 0;
                g_simFrameHook = [&] {
                    ++fr;
                    if (chainOn()) { at = -1; return; }
                    if (at < 0) at = fr + 60;
                    else if (fr >= at) { setPiece("necklaces", calChain, true); ++putBack; at = -1; }
                };
                m = g_notes.size();
                t = g_simTime;
                setPiece("necklaces", calChain, true);
                frames(60 * 60);
                const int fixes = loggedSince("pieces of the look they wore are on Jason again", t);
                CHECK(fixes >= 1 && fixes <= 3 && loggedSince("left alone from now on", t) == 1 && notedSince("keeps dressing Jason in a look they wore", m) &&
                          iniValue("jason_settled").find("0C4A1700") != std::string::npos,
                      "0.11.1 guard: a piece the game puts straight back: %d fixes, then left alone for good and said (settled %s)", fixes,
                      iniValue("jason_settled").c_str());
                t = g_simTime;
                frames(60 * 60);
                CHECK(loggedSince("pieces of the look they wore", t) == 0 && countCalls("_FORCE_DESPAWN_PERSCHAR", t) == 0,
                      "0.11.1 guard: and the next minute it isn't fought again (%d fixes)", loggedSince("pieces of the look they wore", t));
                // A new session, the chain still put back by the game: wear_look.ini remembers it's left alone
                wearlook::testReset();
                t = g_simTime;
                frames(60 * 30);
                CHECK(loggedSince("pieces of the look they wore", t) == 0 && countCalls("_FORCE_DESPAWN_PERSCHAR", t) == 0,
                      "0.11.1 guard: a new session: still left alone (no fix at every start)");
                // Restore Original Character, pressed by you, still takes it off, and never puts it back on as theirs
                g_simFrameHook = nullptr;
                for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                t = g_simTime;
                peds::testRestore();
                for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 2);
                CHECK(!chainOn() && loggedSince("isn't back as they were", t) == 0 && iniValue("jason_self").find("0C4A1700") == std::string::npos &&
                          iniValue("jason_settled").empty(),
                      "0.11.1 guard: Restore Original Character takes a left-alone piece off, doesn't keep it as his, and the guard watches it again (self %s)",
                      iniValue("jason_self").c_str());
                // A relapse long after the last fix (a save made in the look, loaded again a minute and a half later) is a
                // new one each time: fixed every time, never left alone
                {
                    int fr2 = 0, back2 = -1, relapses = 0;
                    g_simFrameHook = [&] {
                        ++fr2;
                        if (chainOn()) { back2 = -1; return; }
                        if (relapses >= 4) return;
                        if (back2 < 0) back2 = fr2 + 60 * 90;
                        else if (fr2 >= back2) { setPiece("necklaces", calChain, true); ++relapses; back2 = -1; }
                    };
                    t = g_simTime;
                    m = g_notes.size();
                    frames(60 * 60 * 7);
                    g_simFrameHook = nullptr;
                    CHECK(relapses == 4 && !chainOn() && loggedSince("pieces of the look they wore are on Jason again", t) == 4 &&
                              loggedSince("left alone from now on", t) == 0 && iniValue("jason_settled").empty(),
                          "0.11.1 guard: a relapse every minute and a half: fixed every time (%d fixes), never left alone",
                          loggedSince("pieces of the look they wore are on Jason again", t));
                }
                // A head of the look that comes off every time and comes back (a save loaded again and again): never left
                // alone (a head is only left alone when no fix holds even at the time); the pause caps what it costs
                {
                    int fr3 = 0, back3 = -1;
                    g_simFrameHook = [&] {
                        ++fr3;
                        if (headIs(calHead)) { back3 = -1; return; }
                        if (back3 < 0) back3 = fr3 + 60 * 5;
                        else if (fr3 >= back3) { setHead(calHead); back3 = -1; }
                    };
                    t = g_simTime;
                    m = g_notes.size();
                    frames(60 * 90);
                    g_simFrameHook = nullptr;
                    CHECK(loggedSince("left alone from now on", t) == 0 && iniValue("jason_settled").empty() && loggedSince(": paused (", t) == 1 &&
                              notedSince("keeps dressing Jason in a look they wore", m),
                          "0.11.1 guard: a head that comes back after every fix is never left alone; paused instead, and said");
                    // #116: a pause that lasted one session started the same fixes over at every start; it's kept now
                    CHECK(iniValue("jason_paused") == "1", "0.11.1 guard: the pause is kept in wear_look.ini (%s)", iniValue("jason_paused").c_str());
                    wearlook::testReset();
                    t = g_simTime;
                    frames(60 * 20);
                    CHECK(loggedSince("pieces of the look they wore", t) == 0 && countCalls("_FORCE_DESPAWN_PERSCHAR", t) == 0,
                          "0.11.1 guard: a new session: still paused, no fixes at every start (%d builds)", countCalls("_FORCE_DESPAWN_PERSCHAR", t));
                    for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                    peds::testRestore();
                    for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                    frames(60 * 2);
                    CHECK(!headIs(calHead) && iniValue("jason_paused") == "0", "(and Restore puts his own head back, and the guard watches again)");
                }
                // A new look clears what was left alone (it was about the last one)
                worn = false;
                jobs::post("wear", [&] { worn = wearlook::start(cal, 1, &why) == 1; });
                for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                CHECK(worn && iniValue("jason_settled").empty(), "0.11.1 guard: a new look clears what was left alone (%s)", iniValue("jason_settled").c_str());
                for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                peds::testRestore();
                for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 2);
                {   // #116 (nathanielpj90-ctrl, PR #117): a nail job applied with Kerosene (never a salon, so not in Jason's story
                    // record) is gone after every build. Counted as "the head or body differs", Restore never finished and the guard
                    // rebuilt him every half second, every session: 15 fps. Now it goes back on by its key like a piece of clothing,
                    // and one that can't is left as the build made it: either way Restore finishes, in one build.
                    const uint32_t nailMine = 0x4A110001u, nailRecord = 0x4A110000u;
                    g_pieceCat[nailMine] = joaat("fingernails");
                    g_pieceCat[nailRecord] = joaat("fingernails");
                    auto nailsAre = [](uint32_t n) { for (uint64_t d : metaped::simDefs) if (d == n) return true; return false; };
                    auto respawnBefore = g_simOnRespawn;
                    g_simOnRespawn = [&, respawnBefore] {  // his record's own nails after a build
                        if (respawnBefore) respawnBefore();
                        setPiece("fingernails", nailMine, false);
                        setPiece("fingernails", nailRecord, true);
                    };
                    for (int round = 0; round < 2; ++round) {
                        const bool noKey = round == 1;  // the second time: no key for it on this body, it can't go back on at all
                        if (noKey) { metaped::simKeyless.insert(nailMine); metaped::simNoKey.insert(nailMine); }
                        setPiece("fingernails", nailRecord, false);
                        setPiece("fingernails", nailMine, true);
                        worn = false;
                        jobs::post("wear", [&] { worn = wearlook::start(cal, 2, &why) == 1; });
                        for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                        for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                        t = g_simTime;
                        m = g_notes.size();
                        peds::testRestore();
                        for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                        frames(60 * 2);
                        const int builds = countCalls("_FORCE_DESPAWN_PERSCHAR", t);
                        CHECK(worn && loggedSince("isn't back as they were", t) == 0 && loggedSince("is back exactly as they were", t) == 1 &&
                                  iniValue("jason_restored") == "1" && !headIs(calHead) && builds == 1 &&
                                  (noKey ? nailsAre(nailRecord) && loggedSince("no build brings them", t) == 1 : nailsAre(nailMine)),
                              noKey ? "#116: a nail job with no key on this body: left as the build made it, said in the log, and Restore finishes (%d build)"
                                    : "#116: a nail job applied with Kerosene: Restore puts it back by its key and finishes, in one build (%d build)",
                              builds);
                        t = g_simTime;
                        frames(60 * 60);
                        CHECK(loggedSince("pieces of the look they wore", t) == 0 && countCalls("_FORCE_DESPAWN_PERSCHAR", t) == 0 &&
                                  loggedSince("way back:", t) == 0,
                              "#116: and the minute after: nothing (no fix, no rebuild, nothing logged)");
                        if (noKey) { metaped::simKeyless.erase(nailMine); metaped::simNoKey.erase(nailMine); }
                    }
                    g_simOnRespawn = respawnBefore;
                    setPiece("fingernails", nailMine, false);
                    setPiece("fingernails", nailRecord, false);
                }
                {   // #124 (GoodSmarts): one of Jason's own looks worn, then taken off: the "look's pieces" are his own head and
                    // body, nothing to guard. The guard rebuilt him every few seconds on every save until the pause; it's dropped.
                    worn = false;
                    jobs::post("wear", [&] { worn = wearlook::start(jasonModel, 1, &why) == 1; });
                    for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                    for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                    peds::testRestore();
                    for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                    t = g_simTime;
                    frames(60 * 60);
                    CHECK(worn && iniValue("jason_guard") == "0" && loggedSince("of their own model: nothing to guard", t) <= 1 &&
                              loggedSince("pieces of the look they wore", t) == 0 && countCalls("_FORCE_DESPAWN_PERSCHAR", t) == 0,
                          "#124: after one of Jason's own looks the guard is dropped: no fix, no rebuild (guard %s)", iniValue("jason_guard").c_str());
                    // and another model's look turns it on again
                    worn = false;
                    jobs::post("wear", [&] { worn = wearlook::start(cal, 1, &why) == 1; });
                    for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                    CHECK(worn && iniValue("jason_guard") == "1", "#124: another model's look turns the guard on again");
                    for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                    peds::testRestore();
                    for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                    frames(60 * 2);
                }
                metaped::simLookOf = lookOfBefore;
                setPiece("necklaces", calChain, false);
                { FILE* f = fopen(iniPath.c_str(), "wb"); if (f) { fwrite(iniKeep.data(), 1, iniKeep.size(), f); fclose(f); } }
                wearlook::testReset();
                frames(10);
            }
            // Model Changer's choice routes the picks: Wear Their Look wears a model that has looks, becomes one that
            // hasn't (and says why); Become Them always becomes.
            auto pick = [&](uint64_t key, const char* label, int look) {
                jobs::post("pick", [key, label, look] { peds::testBecome(key, label, look); });
                for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                frames(30);
            };
            auto restore = [&] { bool b = false; jobs::post("restore", [&b] { b = game::restoreOriginal(); }); for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame(); return b; };
            g_pedOk.insert(cal);
            const int swaps0 = countCalls("_0x0AB768C90340657C") + countCalls("CHANGE_PLAYER_PED");
            m = g_notes.size();
            pick(cal, "Cal", 2);
            CHECK(g_playerPed == 0x8888 && wearlook::model() == cal && looks::simLastDonor == cal && notedSince("now looks like", m) &&
                  countCalls("_0x0AB768C90340657C") + countCalls("CHANGE_PLAYER_PED") == swaps0,
                  "Wear Their Look (the default): picking Cal in a list puts his look 2 on Jason, no model change");
            const uint64_t noLooks = mkey("cs_nolooks_test");
            g_pedOk.insert(noLooks);
            m = g_notes.size();
            pick(noLooks, "No Looks", 0);
            CHECK(g_playerPed != 0x8888 && W[g_playerPed].model == noLooks && notedSince("can't be worn as a look", m),
                  "a model with no look of its own: become it instead, and the notice says so");
            CHECK(restore() && g_playerPed == 0x8888, "Restore Original Character: Jason again");
            uint64_t animal = 0; std::string animalName;
            for (const models::Model& md : models::list(models::PEDS)) if (peds::testIsAnimal(md.key)) { animal = md.key; animalName = md.name; break; }
            CHECK(animal != 0, "an animal in the ped list (%s)", animalName.c_str());
            g_pedOk.insert(animal);
            m = g_notes.size();
            pick(animal, "Animal", 0);
            CHECK(g_playerPed != 0x8888 && W[g_playerPed].model == animal && !notedSince("can't be worn", m) && wearlook::model() == cal,
                  "an animal is always become (no look to wear on Jason), and Jason's worn look is kept for later");
            CHECK(restore() && g_playerPed == 0x8888, "back to Jason from the animal");
            *wearlook::mode() = 1;
            m = g_notes.size();
            pick(cal, "Cal", 0);
            CHECK(g_playerPed != 0x8888 && W[g_playerPed].model == cal, "Become Them: picking Cal makes you his model");
            CHECK(restore() && g_playerPed == 0x8888, "and back to Jason");
            *wearlook::mode() = 0;
            // Match Body: a woman's look is worn by Lucia and a man's by Jason, switching first through the character swap.
            {
                const uint64_t mandy = mkey("cs_mandy"), realCal = mkey("cs_cal");
                CHECK(wearlook::bodyOf(mandy) == 'f' && wearlook::bodyOf(realCal) == 'm' && wearlook::bodyOf(mkey("crr_alligator_american_m_00")) == 0,
                      "the game's ped data: Mandy's body is a woman's, Cal's a man's, an alligator none (%c %c)", wearlook::bodyOf(mandy), wearlook::bodyOf(realCal));
                g_pedOk.insert(mandy); g_pedOk.insert(realCal);
                looks::simLooks[mandy] = 3; looks::simLooks[realCal] = 2;
                Ent lucia; lucia.kind = 0; lucia.model = mkey("player_story000_00"); lucia.x = W[0x8888].x + 300.f; lucia.y = W[0x8888].y; lucia.z = W[0x8888].z;
                W[0x8899] = lucia;
                const float jx = W[0x8888].x, jy = W[0x8888].y;
                m = g_notes.size();
                double t1 = g_simTime;
                pick(mandy, "Mandy", 1);
                const float d = std::hypot(W[0x8899].x - jx, W[0x8899].y - jy), dj = std::hypot(W[0x8888].x - jx, W[0x8888].y - jy);
                CHECK(g_playerPed == 0x8899 && looks::simLastDonor == mandy && wearlook::status().find("Lucia as") != std::string::npos &&
                      notedSince("Switched to Lucia", m) && d < 0.1f && dj > 1.f && dj < 4.f && loggedSince("lead switch: now Lucia", t1) == 1 &&
                      countCalls("DO_SCREEN_FADE_OUT", t1) == 0,
                      "Jason picks Mandy: a body swap where he stood (Lucia brought from 300 m, now on his spot %.2f m, Jason %.1f m aside, no fade), "
                      "and Lucia wears Mandy's look (%s)", d, dj, wearlook::status().c_str());
                CHECK(game::swappedFrom() == 1 && notedSince("switches you back to Jason", m),
                      "0.12.0: the swap is remembered (Jason), and the notice says Revert or Restore Original Character switches back");
                m = g_notes.size();
                pick(realCal, "Cal", 0);
                CHECK(g_playerPed == 0x8888 && looks::simLastDonor == realCal && wearlook::model() == realCal && notedSince("Switched to Jason", m),
                      "Lucia picks Cal: switched back to Jason, who wears Cal's look");
                CHECK(game::swappedFrom() == -1, "0.12.0: back where he started: nothing left to switch back");
                // Lucia parked out of the world, the guessed "other protagonist available" native saying no, and the game's
                // ready check saying no: she's spawned from her persistent character and the swap still happens.
                W.erase(0x8899);
                g_simOtherLead = false; g_simLeadReady = false; g_simLuciaSpawns = true;
                m = g_notes.size(); t1 = g_simTime;
                pick(mandy, "Mandy", 0);
                CHECK(g_playerPed == 0x8899 && W[0x8899].visible && std::hypot(W[0x8899].x - jx, W[0x8899].y - jy) < 0.1f && wearlook::model() == mandy &&
                      notedSince("wasn't out in the world", m) && loggedSince("other-protagonist native 0", t1) == 1 && !notedSince("couldn't switch", m),
                      "Lucia not in the world (and the guessed availability native and the ready check saying no): brought in, swapped where Jason stood, in Mandy's look");
                g_simOtherLead = true; g_simLeadReady = true;
                m = g_notes.size();
                pick(realCal, "Cal", 0);
                CHECK(g_playerPed == 0x8888 && wearlook::model() == realCal, "and back to Jason for Cal");
                // 0.12.0: the way back from a Match Body swap. Revert to Yourself takes the look off and swaps back; Restore
                // Original Character (the row's code) too; Swap Character swaps by hand and is never undone by Restore.
                {
                    auto waitJobs = [&] { for (int i = 0; i < 1800 && (jobs::busy() || i < 5); ++i) frame(); frames(30); };
                    // The simulator can't build Lucia's own look back (no hidden-ped look for her model), so her look is
                    // dropped (wear_look.ini and the state) and Revert and Restore go straight to the swap back.
                    auto dropLooks = [&] {
                        std::remove((g_root + "mods/Kerosene/wear_look.ini").c_str());  // g_root: "run/" unless KEROSENE_SIM_ROOT
                        wearlook::testReset();
                    };
                    pick(mandy, "Mandy", 0);
                    CHECK(g_playerPed == 0x8899 && game::swappedFrom() == 1, "Jason picks Mandy again: Lucia, swap remembered");
                    dropLooks();
                    m = g_notes.size();
                    wearlook::revert(); waitJobs();
                    CHECK(g_playerPed == 0x8888 && game::swappedFrom() == -1 && notedSince("Back to Jason", m),
                          "Revert to Yourself: Lucia's look off, and back to Jason (%s)", wearlook::status().c_str());
                    pick(mandy, "Mandy", 0);
                    CHECK(g_playerPed == 0x8899 && game::swappedFrom() == 1, "and once more: Lucia in Mandy's look");
                    dropLooks();
                    m = g_notes.size();
                    peds::testRestore(); waitJobs();
                    CHECK(g_playerPed == 0x8888 && game::swappedFrom() == -1 && notedSince("Back to Jason", m) && !notedSince("already your own", m),
                          "Restore Original Character: the look off and back to Jason, not \"already your own character\"");
                    m = g_notes.size();
                    peds::testRestore(); waitJobs();
                    CHECK(g_playerPed == 0x8888 && notedSince("You're already your own character, Jason", m) && notedSince("Swap Character", m),
                          "Restore as Jason with nothing to undo: \"already your own character\" names him and points to Swap Character");
                    // Swap Character by hand: to Lucia, nothing remembered, so Restore doesn't swap back; then to Jason
                    m = g_notes.size();
                    player::testSwap(); waitJobs();
                    CHECK(g_playerPed == 0x8899 && game::swappedFrom() == -1 && notedSince("You're Lucia now", m),
                          "Swap Character: Lucia where Jason stood, not remembered as a Match Body swap");
                    m = g_notes.size();
                    peds::testRestore(); waitJobs();
                    CHECK(g_playerPed == 0x8899 && notedSince("You're already your own character, Lucia", m), "Restore keeps a swap you chose");
                    player::testSwap(); waitJobs();
                    CHECK(g_playerPed == 0x8888, "Swap Character again: Jason");
                    // A Match Body swap undone by Swap Character is forgotten too
                    pick(mandy, "Mandy", 0);
                    player::testSwap(); waitJobs();
                    CHECK(g_playerPed == 0x8888 && game::swappedFrom() == -1, "a Match Body swap undone by Swap Character is forgotten");
                    pick(realCal, "Cal", 0);
                }
                // in a vehicle: no swap (it's done on foot), nothing worn, and the notice says why
                g_simJasonInCar = true;
                m = g_notes.size();
                const int swaps = countCalls("_0x0AB768C90340657C");
                pick(mandy, "Mandy", 0);
                CHECK(g_playerPed == 0x8888 && countCalls("_0x0AB768C90340657C") == swaps && wearlook::model() == realCal &&
                      notedSince("couldn't switch you to Lucia", m) && notedSince("vehicle", m) && !notedSince("You are now", m),
                      "in a car: nothing changes (no stretched look, no model change), and the notice says to get out first");
                g_simJasonInCar = false; g_simLuciaSpawns = false;
                g_simOtherLead = true;
                *wearlook::match() = false;
                m = g_notes.size();
                pick(mandy, "Mandy", 0);
                CHECK(g_playerPed == 0x8888 && wearlook::model() == mandy && notedSince("Match Body is off", m),
                      "Match Body off: Jason wears Mandy's look himself, with a warning that it can look stretched");
                *wearlook::match() = true;
                W[0x8899].deleted = true; W.erase(0x8899);
            }
            // the rows: the choice on the Model Changer page, and the Wear Their Look page with what's worn
            for (int i = 0; i < 6; ++i) tap(VK_BACK);
            frames(3);
            if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
            CHECK(open("Player") && open("Model Changer") && selectRow("Mode", 40) && simCount(simTexts(), "Wear Their Look") == 2,
                  "Player > Model Changer: Mode, set to Wear Their Look (and the Wear Their Look page)");
            CHECK(open("Wear Their Look") && selectRow("Revert to Yourself", 40) && selectRow("Keep It On", 40) && selectRow("Next Outfit", 40),
                  "the Wear Their Look page: Next Outfit, Keep It On, Revert to Yourself");
            m = g_notes.size();
            selectRow("Revert to Yourself", 40); tap(VK_RETURN);
            for (int i = 0; i < 1800 && (jobs::busy() || i < 5); ++i) frame();
            CHECK(notedSince("looks like themselves again", m) && !wearlook::active(), "Revert to Yourself from the page");
            despawns = countCalls("_FORCE_DESPAWN_PERSCHAR");  // Revert builds him afresh (the way back): not the wardrobe's respawn
            {   // Restore Character (Failsafe), 0.12.0 (#149 drako3333, discussion #140 j4n3dyn4m1t3, #101): a restore point
                // per lead, taken once a session and before the first change, only from a whole look; a restore from it
                // that brings an invisible Jason back (head and body gone, and a story record that builds him without them).
                printf("== restore failsafe\n");
                for (int i = 0; i < 1500 && jobs::busy(); ++i) frame();
                const std::string rpPath = g_root + "mods/Kerosene/restore_point.ini", wlPath = g_root + "mods/Kerosene/wear_look.ini";
                auto slurp = [](const std::string& p) { std::string t; FILE* f = fopen(p.c_str(), "rb"); char b[4096]; size_t n; while (f && (n = fread(b, 1, sizeof b, f)) > 0) t.append(b, n); if (f) fclose(f); return t; };
                auto rpKey = [&](const char* key) {  // what restore_point.ini holds (written by the background writer: readLines sees it)
                    std::string t = slurp(rpPath), v; size_t a = 0;
                    while (a < t.size()) { size_t e = t.find('\n', a); if (e == std::string::npos) e = t.size(); std::string l = t.substr(a, e - a); if (!l.empty() && l.back() == '\r') l.pop_back();
                        if (l.rfind(std::string(key) + "=", 0) == 0) v = l.substr(strlen(key) + 1); a = e + 1; }
                    return v;
                };
                auto wlKey = [&](const char* key) {
                    std::string t = slurp(wlPath), v; size_t a = 0;
                    while (a < t.size()) { size_t e = t.find('\n', a); if (e == std::string::npos) e = t.size(); std::string l = t.substr(a, e - a); if (!l.empty() && l.back() == '\r') l.pop_back();
                        if (l.rfind(std::string(key) + "=", 0) == 0) v = l.substr(strlen(key) + 1); a = e + 1; }
                    return v;
                };
                const std::string wlKeep = slurp(wlPath);
                const std::vector<uint32_t> lookKeep = metaped::simLook; const std::vector<uint64_t> defsKeep = metaped::simDefs;
                auto respawnKeep = g_simOnRespawn; auto dressKeep = looks::simDress;
                const uint32_t bodyTop = 0x0B0D7001u, bodyBottom = 0x0B0D7002u, scarf2 = 0x5CA4F001u, cap = 0x0CA90001u;
                auto hasCat = [](const char* c) { return (int)std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat(c)); };
                auto hasItem = [](uint32_t it) { return std::count(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(it)) > 0; };
                auto dropCat = [](const char* c) {
                    for (size_t k = metaped::simLook.size(); k-- > 0;)
                        if (metaped::simLook[k] == joaat(c)) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); if (k < metaped::simDefs.size()) metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
                };
                auto invisible = [&] { dropCat("heads"); dropCat("basetops"); dropCat("basebottoms"); };
                auto whole = [&] { setHead(ownHead); if (!hasItem(bodyTop)) setPiece("basetops", bodyTop, true); if (!hasItem(bodyBottom)) setPiece("basebottoms", bodyBottom, true); };
                for (auto [it, c] : std::initializer_list<std::pair<uint32_t, const char*>>{{uint32_t(ownHead), "heads"}, {bodyTop, "basetops"}, {bodyBottom, "basebottoms"}, {scarf2, "necklaces"}, {cap, "hats"}})
                    g_pieceCat[it] = joaat(c);
                whole();
                setPiece("hats", cap, false);
                frames(30);
                CHECK(g_playerPed == 0x8888 && game::lead() == 1 && !wearlook::active(), "failsafe: Jason in control, himself (lead %d)", game::lead());
                // A session starts: one point, one log line, one write; nothing more while nothing changes.
                std::remove(rpPath.c_str());
                failsafe::testReset();
                double t0 = g_simTime;
                frames(60 * 12);
                const std::string latest1 = rpKey("jason_latest");
                CHECK(loggedSince("failsafe: Jason's restore point saved: ", t0) == 1 && loggedSince("(head, body ok), kept as the first good point", t0) == 1 &&
                          latest1.find("=4EAD0A50:378AD10C") != std::string::npos && latest1.find("=0B0D7001:") != std::string::npos && rpKey("jason_golden") == "@latest",
                      "failsafe: a session starts: Jason's restore point taken once, head and body with their keys, logged once (%s)", latest1.substr(0, 60).c_str());
                { FILE* f = fopen(rpPath.c_str(), "a"); if (f) { fputs("# marker\n", f); fclose(f); } }  // a rewrite would drop this line
                const double t1 = g_simTime;
                frames(60 * 30);
                CHECK(loggedSince("failsafe:", t1) == 0 && slurp(rpPath).find("# marker") != std::string::npos,
                      "failsafe: 30 s later, nothing read into the file again, nothing logged (no rewrite while it's unchanged)");
                CHECK(slurp(rpPath).size() < 4096, "failsafe: restore_point.ini stays small (%zu bytes)", slurp(rpPath).size());
                // Before the first change of the session: the look changed since (the game put a scarf on him): kept again,
                // once; the second change keeps nothing.
                setPiece("necklaces", scarf2, true);
                frames(30);
                const double t2 = g_simTime;
                wardrobe::testWear(tee2);
                for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                CHECK(loggedSince("failsafe: Jason's restore point saved: ", t2) == 1 && rpKey("jason_latest").find("=5CA4F001:") != std::string::npos &&
                          rpKey("jason_golden").find("=5CA4F001:") == std::string::npos && !rpKey("jason_golden").empty(),
                      "failsafe: right before the first Wardrobe change, the changed look is kept as the latest point (the first good one stays)");
                const double t3 = g_simTime;
                wardrobe::testWear(tee);
                for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 6);
                CHECK(loggedSince("failsafe:", t3) == 0, "failsafe: a second change keeps nothing more");
                // A session that starts headless (a damaged save, #149): no point from it, said once in the log; the first
                // good point is still in the file.
                const std::string golden1 = rpKey("jason_golden");
                failsafe::testReset();
                dropCat("heads");
                const double t4 = g_simTime;
                frames(60 * 15);
                CHECK(loggedSince("restore point saved", t4) == 0 && loggedSince("failsafe: Jason's look has no head: no restore point", t4) == 1 && rpKey("jason_golden") == golden1,
                      "failsafe: a session that starts headless takes no point (logged once) and keeps the first good one");
                // Wearing a look: no point taken from it (a session that starts in a kept look).
                whole();
                jobs::post("wear", [&] { ok = wearlook::start(cal, 1, &why) == 1; });
                for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame();
                failsafe::testReset();
                const double t5 = g_simTime;
                frames(60 * 12);
                CHECK(ok && wearlook::active() && loggedSince("restore point saved", t5) == 0 && loggedSince("restore point unchanged", t5) == 0,
                      "failsafe: no point while he wears a character's look (%d)", int(wearlook::active()));
                // Invisible: no head, no body, and a story record that builds him without them; a cap on that the point
                // doesn't have, the scarf it has gone. Restore Jason (latest point) brings it all back.
                wearlook::revert();
                for (int i = 0; i < 1500 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 4);
                {   // The way-back guard (on: he just wore Cal's look) never keeps a headless look as him.
                    const std::string self0 = wlKey("jason_self");
                    dropCat("heads");
                    frames(60 * 20);
                    CHECK(wlKey("jason_guard") == "1" && wlKey("jason_self") == self0 && self0.find("4EAD0A50") != std::string::npos,
                          "failsafe: the way-back guard doesn't keep the headless Jason as clean (jason_self unchanged, with his head: %s)", self0.substr(0, 40).c_str());
                    whole();
                }
                // A new session with the scarf on: its point holds the scarf.
                setPiece("necklaces", scarf2, true);
                failsafe::testReset();
                frames(60 * 12);
                CHECK(rpKey("jason_latest").find("=5CA4F001:") != std::string::npos, "failsafe: a new session's point (with the scarf)");
                invisible();
                setPiece("necklaces", scarf2, false);
                setPiece("hats", cap, true);
                g_simOnRespawn = [&] { invisible(); };
                failsafe::testReset();
                size_t m0 = g_notes.size();
                const double t6 = g_simTime;
                const int builds0 = countCalls("_FORCE_DESPAWN_PERSCHAR");
                failsafe::restore(1, false);
                for (int i = 0; i < 3000 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 4);
                CHECK(headIs(ownHead) && hasItem(bodyTop) && hasItem(bodyBottom) && loggedSince("head and body pieces put back by key", t6) == 1,
                      "failsafe: Restore Jason from an invisible state: the record builds him without them, the point's head and body go back on by key (%s)",
                      metaped::list(metaped::simLook).c_str());
                CHECK(hasItem(scarf2) && !hasItem(cap) && notedSince("is restored from the restore point of", m0) && notedSince("Save the game now", m0),
                      "failsafe: and every piece 1:1 (the scarf back, the cap off), and you're told to save the game");
                CHECK(countCalls("_FORCE_DESPAWN_PERSCHAR") - builds0 == 1 && wlKey("jason_self").find("4EAD0A50") != std::string::npos && wlKey("jason_on") == "0",
                      "failsafe: one build, no loop; the way back keeps the restored look as him (%d builds)", countCalls("_FORCE_DESPAWN_PERSCHAR") - builds0);
                // The first good point, when the keys don't bring the head and body back either: his own model's look 0.
                invisible();
                for (uint32_t it : {uint32_t(ownHead), bodyTop, bodyBottom}) g_pieceCat.erase(it);  // the game won't put them on by key
                int ownLooks = 0;
                looks::simDress = [&](const Ped& who, int) {
                    if (who.a != 0x8888 && who.a != g_playerPed) return;
                    if (looks::simLastDonor == jasonModel) { ++ownLooks; whole(); }
                };
                m0 = g_notes.size();
                const double t7 = g_simTime;
                failsafe::restore(1, true);
                for (int i = 0; i < 3000 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 2);
                CHECK(headIs(ownHead) && hasItem(bodyTop) && ownLooks >= 1 && !hasItem(scarf2) && notedSince("is restored from the restore point of", m0) &&
                          loggedSince("in their own model's look 0", t7) == 1,
                      "failsafe: Restore Jason (First Good Point): no key works, his own look 0 brings head and body, then the first point 1:1 (no scarf) (%s)",
                      metaped::list(metaped::simLook).c_str());
                // Restore Original Character on an invisible Jason with nothing of a look on him: not "already your own
                // character", the failsafe repairs him.
                for (auto [it, c] : std::initializer_list<std::pair<uint32_t, const char*>>{{uint32_t(ownHead), "heads"}, {bodyTop, "basetops"}, {bodyBottom, "basebottoms"}})
                    g_pieceCat[it] = joaat(c);
                invisible();
                m0 = g_notes.size();
                peds::testRestore();
                for (int i = 0; i < 3000 && (jobs::busy() || i < 5); ++i) frame();
                frames(60 * 2);
                CHECK(headIs(ownHead) && hasItem(bodyTop) && !notedSince("already your own character", m0),
                      "failsafe: Restore Original Character on an invisible Jason repairs him instead of \"already your own character\" (%s)",
                      metaped::list(metaped::simLook).c_str());
                // The page: Player > Model Changer > Restore Character (Failsafe)
                for (int i = 0; i < 6; ++i) tap(VK_BACK);
                frames(3);
                if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
                CHECK(open("Player") && open("Model Changer") && open("Restore Character (Failsafe)") && selectRow("Restore Jason", 20) &&
                          selectRow("Restore Lucia (First Good Point)", 20) && selectRow("Save Current As Restore Point", 20) && selectRow("Restore Both Characters", 20),
                      "failsafe: Model Changer > Restore Character (Failsafe): Restore Jason / Lucia, their first good points, Restore Both, Save Current");
                m0 = g_notes.size();
                selectRow("Save Current As Restore Point", 20); tap(VK_RETURN); frames(5);
                CHECK(notedSince("Jason's restore point saved", m0) && rpKey("jason_golden") == "@latest", "failsafe: Save Current As Restore Point keeps it as both points");
                // put back what the tests after these expect
                g_simOnRespawn = respawnKeep; looks::simDress = dressKeep;
                for (uint32_t it : {uint32_t(ownHead), bodyTop, bodyBottom, scarf2, cap}) g_pieceCat.erase(it);
                metaped::simLook = lookKeep; metaped::simDefs = defsKeep;
                { FILE* f = fopen(wlPath.c_str(), "wb"); if (f) { fwrite(wlKeep.data(), 1, wlKeep.size(), f); fclose(f); } }
                wearlook::testReset();
                frames(10);
            }
            despawns = countCalls("_FORCE_DESPAWN_PERSCHAR");  // and the failsafe's restores
            for (int i = 0; i < 6; ++i) tap(VK_BACK);
            frames(3);
            if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
            open("Player"); open("Wardrobe");  // where the tests after these expect to be
            looks::simDress = nullptr; looks::simOn = false; looks::simLooks.clear();
            g_simRebuild = false; g_simOnRespawn = nullptr; metaped::simLookOf = nullptr;
        }
        {   // #76 / #89: Jason's lists showed Lucia's clothes (and picking one dressed him in hers). The key builder makes a
            // key for the other body's pieces too, so the catalog's gender tag decides for every tagged piece now.
            uint32_t mens = 0, womens = 0, dressId = 0, untagged = 0;
            for (const simcat::CatItem& c : simcat::kItems) {
                const std::string cat = simcat::kCats[c.cat].name;
                if (!mens && c.gender == 1 && cat == "T-Shirts & Tops") mens = c.id;
                if (!womens && c.gender == 2 && cat == "T-Shirts & Tops") womens = c.id;
                if (!dressId && c.gender == 2 && cat == "Dresses & Jumpsuits") dressId = c.id;
                if (!untagged && c.gender == 0 && cat == "Tattoos") untagged = c.id;
            }
            CHECK(wardrobe::testWhoMale() == 1, "#76: the wardrobe works on Jason here");
            CHECK(wardrobe::testListed(mens, false) && !wardrobe::testListed(womens, false) && !wardrobe::testListed(dressId, false),
                  "#76: Jason's lists: men's T-shirts, no women's T-shirts or dresses (before: every piece the key builder took)");
            CHECK(wardrobe::testListed(womens, true) && wardrobe::testListed(dressId, true), "#76: Both Genders lists the women's pieces too");
            CHECK(wardrobe::testListed(untagged, false), "#76: an untagged piece (a tattoo) is still listed by the game's key builder");
            CHECK(wardrobe::testRowName(womens, true).find("(Women's)") != std::string::npos && wardrobe::testRowName(mens, true).find("(Men's)") != std::string::npos &&
                  wardrobe::testRowName(mens, false).find("(Men") == std::string::npos,
                  "#76: with Both Genders on each piece says whose it is (%s)", wardrobe::testRowName(womens, true).c_str());
            CHECK(wardrobe::testPedListed(womens, false, 0) && !wardrobe::testPedListed(womens, true, 1) && wardrobe::testPedListed(mens, true, 1),
                  "#89: a ped's lists (NPC Inspector, a model) follow the same rule for its body");
            // the 0.11.0 catalog audit: every untagged piece decided by the game's own shops (Jason's and Lucia's are separate)
            CHECK(!wardrobe::testListed(0x6ACD0B77u, false) && wardrobe::testListed(0x6ACD0B77u, true),
                  "audit: Net Sleeveless is a women's piece: not in Jason's lists, there with Both Genders");
            uint32_t jasonBase = 0, makeup = 0, legging = 0;
            for (const simcat::CatItem& c : simcat::kItems) {
                const std::string cat = simcat::kCats[c.cat].name;
                if (!jasonBase && c.gender == 1 && cat == "Bras & Bikini Tops") jasonBase = c.id;
                if (!makeup && cat == "Makeup") makeup = c.id;
                if (!legging && cat == "Leggings" && c.parts != c.cat) legging = c.id;
            }
            CHECK(jasonBase && wardrobe::testCatTitle(jasonBase, true) == "Base Layer Tops" && wardrobe::testCatTitle(jasonBase, false) != "Base Layer Tops",
                  "audit: Jason's pieces of the game's bikini-top type are under Base Layer Tops (%s), Lucia's keep the bra name",
                  wardrobe::testCatTitle(jasonBase, true).c_str());
            CHECK(makeup && !wardrobe::testListed(makeup, false), "audit: makeup is Lucia's (the game sells it in her salon only)");
            CHECK(legging && wardrobe::testBehaviourCat(legging) != 0, "audit: leggings the game files as pants are listed under Leggings, and still replace as pants");
            int unnamed = 0;
            for (const simcat::CatItem& c : simcat::kItems) unnamed += simcat::kStr[c.name][0] == 0;
            CHECK(unnamed == 0, "audit: every catalog piece has a name (%d without)", unnamed);
            // Extra Pieces (0.11.0): the game's own pieces outside the catalog, put on by key (item, pack)
            CHECK(wardrobe::testExtraCount(1) == 45 && wardrobe::testExtraCount(2) == 1289 && wardrobe::testExtraCount(3) == 44,
                  "extras: 45 story outfit pieces, 1,289 kit pieces, 44 phone cases (%d, %d, %d)", wardrobe::testExtraCount(1),
                  wardrobe::testExtraCount(2), wardrobe::testExtraCount(3));
            uint32_t pack = 0;
            const uint32_t kitHat = wardrobe::testExtraPick(2, 1, &pack);
            // 0.12.0: a kit table piece whose item holds no record for its pack goes on by the item that does (its parent)
            auto holderOf = [](uint32_t item, uint32_t pk) {
                for (const simcat::KitAlt& a : simcat::kKitAlts) if (a.item == item && a.pack == pk) return a.alt;
                return item; };
            const uint32_t kitHatKey = holderOf(kitHat, pack);
            g_pieceCat[kitHat] = joaat("hats"); g_pieceCat[kitHatKey] = joaat("hats");
            for (size_t k = metaped::simLook.size(); k-- > 0;)
                if (metaped::simLook[k] == joaat("hats")) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
            double t0 = g_simTime;
            wardrobe::testWearExtraStory(kitHat, pack); frames(900);
            int wn = 0; uint64_t wlo = 0;
            for (auto& c : g_calls) if (c.t >= t0 && c.name == "_0x33E80177B03DA5B6" && c.cells.size() >= 3 && c.cells[0] == 0x8888) ++wn, wlo = c.cells[2];
            CHECK(kitHat && wn == 1 && uint32_t(wlo) == kitHatKey && uint32_t(wlo >> 32) == (pack ? pack : 0x44E21C90u) && has("hats") == 1,
                  "extras: a kit piece goes on Jason's live look by its key, item %08X (its record's holder %08X) pack %08X (%s)", kitHat, kitHatKey, pack,
                  metaped::list(metaped::simLook).c_str());
            const std::string withKit = wardrobe::testStoryOutfit();
            char ktok[24]; snprintf(ktok, sizeof ktok, "live:%08X", kitHatKey);  // the item it went on by
            CHECK(withKit.find(ktok) != std::string::npos, "extras: Save Current As keeps it (%s)", withKit.c_str());
            metaped::removeItem(Ped{}, kitHatKey, nullptr); frames(5);
            wardrobe::testApplyStoryList(withKit); frames(1500);
            CHECK(has("hats") == 1, "extras: and wearing that outfit puts it back on (%s)", metaped::list(metaped::simLook).c_str());
            // a phone case: found in the inventory by item, equipped
            const uint32_t caseId = wardrobe::testExtraPick(3, 1, nullptr);
            invAdd(40, 2, caseId, false);
            size_t mc = g_notes.size();
            wardrobe::testPhoneCase(caseId); frames(300);
            CHECK(caseId && g_inv[40].worn && notedSince("phone:", mc), "extras: a phone case Jason owns goes on his phone (equipped)");
            g_inv[2].kids.pop_back(); g_inv.erase(40);
            mc = g_notes.size();
            const uint32_t other = wardrobe::testExtraPick(3, 2, nullptr);
            wardrobe::testPhoneCase(other); frames(400);
            CHECK(notedSince("wouldn't add", mc), "extras: one the game won't add says so");
            // Extra Pieces groups across categories (0.12.0): catalog pieces stay in their own category and are listed
            // here too; kit pieces join a group by their kit group's style ("like Army Cap").
            auto hasRow = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
            auto rowWith = [](const std::vector<std::string>& v, const std::string& s) {
                for (const std::string& r : v) if (r.find(s) != std::string::npos) return r;
                return std::string(); };
            std::vector<std::string> top, masks, tac;
            wardrobe::testExtraRows("", false, &top, "");
            CHECK(hasRow(top, "Novelty Masks") && hasRow(top, "Tactical & Military Gear") && hasRow(top, "Police & Security Gear") && hasRow(top, "Costumes")
                  && hasRow(top, "Uniforms & Workwear") && hasRow(top, "NPC kit pieces"),
                  "extras: the groups across categories are on Jason's Extra Pieces page, with a note on the NPC kit pieces (%zu rows)", top.size());
            wardrobe::testExtraRows("Novelty Masks", true, &masks, "");
            CHECK(!rowWith(masks, "Senator Mask").empty() && !rowWith(masks, "Luchador Mask").empty() && !rowWith(masks, "Creepy Man Mask").empty()
                  && !rowWith(masks, "Hockey Mask").empty() && !rowWith(masks, "Novelty Mask 45").empty() && masks.size() == 80 && masks[0] == "Search in Novelty Masks",
                  "extras: Novelty Masks lists the Senator, Luchador, Creepy and Hockey masks, the kit mask like them and the NPC kits' novelty masks (%zu rows, its search first)", masks.size());
            wardrobe::testExtraRows("Tactical & Military Gear", true, &tac, "");
            const std::string tacHat = rowWith(tac, "(like Army Cap)");
            CHECK(!rowWith(tac, "Body Armor").empty() && !rowWith(tac, "Tactical Cargos").empty() && !rowWith(tac, "Combat Boots").empty() && !tacHat.empty(),
                  "extras: Tactical & Military Gear lists body armor, tactical cargos, combat boots and the kit Army Caps (%zu rows, %s)", tac.size(), tacHat.c_str());
            uint32_t tacId = 0;
            for (const auto& [id, nm] : wardrobe::findItems("army cap", 50)) if (nm.find("like Army Cap") != std::string::npos && !tacId) tacId = id;
            const auto senator = wardrobe::findItems("senator mask", 10);
            bool armorByGroup = false;
            for (const auto& [id, nm] : wardrobe::findItems("tactical military", 200)) armorByGroup = armorByGroup || nm.rfind("Body Armor", 0) == 0;
            CHECK(tacId && !senator.empty() && senator[0].first == 0x88DA602Eu && armorByGroup,
                  "extras: Spawn by Hash's name search finds the kit Army Cap (%08X), the Senator Mask and, by its group's name, body armor", tacId);
            uint32_t tacKey = holderOf(tacId, 0x44E21C90u);
            if (tacKey == tacId) tacKey = holderOf(tacId, 0);
            g_pieceCat[tacId] = joaat("hats"); g_pieceCat[tacKey] = joaat("hats");
            for (size_t k = metaped::simLook.size(); k-- > 0;)
                if (metaped::simLook[k] == joaat("hats")) { metaped::simLook.erase(metaped::simLook.begin() + long(k)); metaped::simDefs.erase(metaped::simDefs.begin() + long(k)); }
            t0 = g_simTime;
            const bool picked = wardrobe::testExtraRows("Tactical & Military Gear", true, nullptr, tacHat);
            frames(900);
            wn = 0; wlo = 0;
            for (auto& c : g_calls) if (c.t >= t0 && c.name == "_0x33E80177B03DA5B6" && c.cells.size() >= 3) ++wn, wlo = c.cells[2];
            CHECK(picked && wn == 1 && uint32_t(wlo) == tacKey && uint32_t(wlo >> 32) == 0x44E21C90u && has("hats") == 1,
                  "extras: selecting it in Tactical & Military Gear puts it on by its key, item %08X (by %08X) pack Base (%s)", tacId, tacKey, tacHat.c_str());
            // NPC kit pieces (0.12.0, kind 4): decoded from the ped kit files (tools/re/wardrobe_audit/scripts/npc_kits.py), named
            // after their drawable, in their category and group, put on by their own key (item, pack) like the kit pieces.
            CHECK(wardrobe::testExtraCount(4) == 10001, "extras: 10,001 NPC kit pieces, the colours NPCs wear included (%d)", wardrobe::testExtraCount(4));
            std::vector<std::string> cos, pol, tac2;
            wardrobe::testExtraRows("Costumes", false, &cos, "");
            wardrobe::testExtraRows("Police & Security Gear", false, &pol, "");
            wardrobe::testExtraRows("Tactical & Military Gear", false, &tac2, "");
            const std::string animal = rowWith(cos, "Animal Costume 5 (style 1)"), armor = rowWith(tac2, "SWAT Torso Armor 1 (style 3)");
            CHECK(animal == "Animal Costume 5 (style 1)" && hasRow(cos, "Bondage Suit 1 (style 1)") && hasRow(cos, "Animal Costume 1 (style 2)")
                  && hasRow(cos, "Animal Costume 6 (style 2)") && !rowWith(cos, "costume head").empty(),
                  "extras: Costumes lists the NPC kits' animal costumes in the colours NPCs wear, the bondage suit and the costume heads for Jason (%zu rows)", cos.size());
            CHECK(!armor.empty() && !rowWith(tac2, "Tactical Helmet 1 (style 1)").empty() && !rowWith(pol, "Police Duty Belt 1 (style 3)").empty()
                  && !rowWith(pol, "Police Waist Holster 1").empty(),
                  "extras: Tactical & Military Gear lists the SWAT torso armor and tactical helmets, Police & Security Gear the duty belts and holsters (%zu, %zu rows)",
                  tac2.size(), pol.size());
            std::vector<std::string> armorCat;
            wardrobe::testExtraRows("Body Armor", false, &armorCat, "");
            CHECK(hasRow(armorCat, "SWAT Torso Armor 1 (style 3)") && hasRow(armorCat, "Military Torso Armor 1 (style 1)"),
                  "extras: and they stay in their own category (Body Armor: %zu rows)", armorCat.size());
            {   // 0.12.0 (Vodka: "extremely laggy"): Extra Pieces' long pages. Their lists are worked out once per body and Both
                // Genders setting (a page opened again goes through none of the 11,379 pieces), and long pages have a search.
                auto ms = [](auto f) { const auto a = std::chrono::steady_clock::now(); f(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); };
                std::vector<std::string> r;
                const int scans0 = wardrobe::testExtraScans();
                double top = 0, shoes = 0, tacg = 0, find = 0;
                size_t topN = 0, shoesN = 0, tacN = 0;
                constexpr int kRuns = 20;
                for (int k = 0; k < kRuns; ++k) {
                    top += ms([&] { r.clear(); wardrobe::testExtraRows("", true, &r, ""); }); topN = r.size();
                    shoes += ms([&] { r.clear(); wardrobe::testExtraRows("Footwear", true, &r, ""); }); shoesN = r.size();
                    tacg += ms([&] { r.clear(); wardrobe::testExtraRows("Tactical & Military Gear", true, &r, ""); }); tacN = r.size();
                    find += ms([&] { wardrobe::findItems("zzzz nothing", 50); });
                }
                printf("  PERF  Extra Pieces, Both Genders, average of %d opens: top page %.2f ms (%zu rows), Footwear %.2f ms (%zu rows), Tactical & Military Gear %.2f ms (%zu rows); a name search finding nothing %.2f ms\n",
                       kRuns, top / kRuns, topN, shoes / kRuns, shoesN, tacg / kRuns, tacN, find / kRuns);
                CHECK(wardrobe::testExtraScans() - scans0 <= 1 && shoesN > 2000 && shoes / kRuns < 50,
                      "extras: Footwear (%zu rows) opened %d times, the lists worked out %d time(s) (at most once per body and setting)",
                      shoesN, kRuns, wardrobe::testExtraScans() - scans0);
                CHECK(!r.empty() && r[0] == "Search in Tactical & Military Gear", "extras: a long Extra Pieces page starts with a search (%s)", r.empty() ? "" : r[0].c_str());
                wardrobe::testExtraFilter("combat boots");
                r.clear();
                wardrobe::testExtraRows("Footwear", true, &r, "");
                wardrobe::testExtraFilter("");
                bool allBoots = r.size() > 2;
                for (size_t k = 2; k < r.size(); ++k) { std::string lo = r[k]; for (char& ch : lo) ch = char(tolower((unsigned char)ch)); allBoots = allBoots && lo.find("combat boots") != std::string::npos; }
                CHECK(allBoots && r[1] == "Clear Search", "extras: searching Footwear for \"combat boots\" lists only those (%zu rows)", r.size() - 2);
            }
            uint32_t animalId = 0, armorId = 0;
            for (const auto& [id, nm] : wardrobe::findItems("animal costume 5", 10)) if (nm == "Animal Costume 5 (style 1)") animalId = id;
            for (const auto& [id, nm] : wardrobe::findItems("swat torso armor", 80)) if (nm == "SWAT Torso Armor 1 (style 3)" && id == 0xE3B5BBC2u) armorId = id;
            CHECK(animalId == 0xFB1EBACEu && armorId == 0xE3B5BBC2u, "extras: Spawn by Hash's name search finds them (%08X, %08X)", animalId, armorId);
            uint32_t lastHi = 0;
            auto wearRow = [&](const char* group, const std::string& row, uint32_t id, uint32_t cat, uint32_t* packOut) {
                if (cat) g_pieceCat[id] = cat;
                const double ts = g_simTime;
                const bool ok = wardrobe::testExtraRows(group, false, nullptr, row);
                frames(1500);
                int n = 0; uint64_t lo = 0;
                for (auto& c : g_calls) if (c.t >= ts && c.name == "_0x33E80177B03DA5B6" && c.cells.size() >= 4) ++n, lo = c.cells[2], lastHi = uint32_t(c.cells[3]);
                *packOut = uint32_t(lo >> 32);
                return ok && n == 1 && uint32_t(lo) == id;
            };
            uint32_t gotPack = 0;
            const bool animalOn = wearRow("Costumes", animal, 0xFB1EBACEu, joaat("costume"), &gotPack);
            CHECK(animalOn && gotPack == 0x44E21C90u && has("costume") >= 1 && ((lastHi >> 8) & 0xFF) == 0x04,
                  "extras: selecting Animal Costume 5 puts it on Jason by its own key, item FB1EBACE pack Base, key byte 9 0x04 as the game's own (%08X; %s)",
                  lastHi, metaped::list(metaped::simLook).c_str());
            const bool armorOn = wearRow("Tactical & Military Gear", armor, 0xE3B5BBC2u, joaat("armortorso"), &gotPack);
            CHECK(armorOn && gotPack == 0xE5B8A1A9u && has("armortorso") == 1,
                  "extras: selecting SWAT Torso Armor 1 (style 3) puts it on by its own key, item E3B5BBC2 pack E5B8A1A9 (%08X; %s)", gotPack,
                  metaped::list(metaped::simLook).c_str());
            metaped::removeItem(Ped{}, 0xFB1EBACEu, nullptr); metaped::removeItem(Ped{}, 0xE3B5BBC2u, nullptr); frames(5);
            {   // In game (Vodka, 2026-12-13): a key the game takes but draws nothing for (SWAT Torso Armor 2 by its family's top
                // item). The piece's next item for the same look is tried, and the one that shows is used from then on.
                // Here the game draws Animal Costume 6 (style 2) only by its other item, 8F6CE9D7 (the one that showed in game).
                const std::string a6 = rowWith(cos, "Animal Costume 6 (style 2)");
                g_pieceCat.erase(0x291A16D4u); g_pieceCat[0x8F6CE9D7u] = joaat("costume");
                const double ts = g_simTime;
                const size_t n6 = g_notes.size();
                const bool ok = wardrobe::testExtraRows("Costumes", false, nullptr, a6);
                frames(2400);
                double onAt = -1;
                for (size_t k = n6; k < g_notes.size(); ++k) if (g_notes[k] == "Jason: Animal Costume 6 (style 2)") onAt = g_noteT[k];
                CHECK(onAt > 0 && onAt - ts < 5.5 && g_notes.size() == n6 + 1,
                      "extras: and it's on %.1f s after the pick (the first item is given 3 s to show, no wait after it comes off), one notification", onAt - ts);
                std::vector<uint32_t> tried;
                for (auto& c : g_calls) if (c.t >= ts && c.name == "_0x33E80177B03DA5B6" && c.cells.size() >= 3) tried.push_back(uint32_t(c.cells[2]));
                auto wearsItem = [](uint32_t it) { return std::count(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(it)) > 0; };
                CHECK(ok && tried.size() == 2 && tried[0] == 0x291A16D4u && tried[1] == 0x8F6CE9D7u && wearsItem(0x8F6CE9D7u) && loggedSince("trying its next item", ts) == 1,
                      "extras: a key that shows nothing: its next item for the same look is tried and goes on (%zu tries; %s)", tried.size(), metaped::list(metaped::simLook).c_str());
                metaped::removeItem(Ped{}, 0x8F6CE9D7u, nullptr); frames(5);
                const double t2 = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, a6);
                frames(1500);
                tried.clear();
                for (auto& c : g_calls) if (c.t >= t2 && c.name == "_0x33E80177B03DA5B6" && c.cells.size() >= 3) tried.push_back(uint32_t(c.cells[2]));
                CHECK(tried.size() == 1 && tried[0] == 0x8F6CE9D7u && wearsItem(0x8F6CE9D7u), "extras: and the item that showed is the one used the next time (%zu tries)", tried.size());
                // 0.12.0 (Vodka log line 73): picked again while it's on, it stays on and says so (it was "taken but
                // nothing changed", taken off, and its other item tried for 3 s)
                size_t nb = g_notes.size();
                const double t3 = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, a6);
                frames(600);
                int wears3 = 0;
                for (auto& c : g_calls) if (c.t >= t3 && c.name == "_0x33E80177B03DA5B6") ++wears3;
                CHECK(wears3 == 0 && wearsItem(0x8F6CE9D7u) && notedSince("Jason is already wearing Animal Costume 6 (style 2)", nb) && g_notes.size() == nb + 1
                      && loggedSince("taken but nothing changed", t3) == 0 && g_noteT[nb] - t3 < 0.2,
                      "extras: picked again while it's on, it stays on, one notification says so at once (%d wear calls, %zu notes)", wears3, g_notes.size() - nb);
                metaped::removeItem(Ped{}, 0x8F6CE9D7u, nullptr); frames(5);
            }
            {   // 0.12.0 (Vodka log): a key the game takes requests for but never loads blocked the job queue 6 s per click, said
                // so twice in the log, and was waited for again on every pick. Now: one wait of 3 s for all of a piece's items
                // together, one notification, and picked again it fails at once.
                auto idOf = [](const std::string& nm) { uint32_t r = 0; for (const auto& [id, n2] : wardrobe::findItems(nm, 80)) if (n2 == nm && !r) r = id; return r; };
                auto never = [](uint32_t id) { metaped::simNoLoad.insert(id); for (const simcat::KitAlt& a : simcat::kKitAlts) if (a.item == id) metaped::simNoLoad.insert(a.alt); };
                const std::string a1 = "Animal Costume 1 (style 1)", a12 = "Animal Costume 1 (style 2)", bond = "Bondage Suit 1 (style 1)";
                const uint32_t a1Id = idOf(a1), a12Id = idOf(a12), bondId = idOf(bond);
                never(a1Id); never(a12Id);
                g_pieceCat[bondId] = joaat("costume");
                size_t nb = g_notes.size();
                double ts = g_simTime;
                const bool ok1 = wardrobe::testExtraRows("Costumes", false, nullptr, a1);
                frames(600);
                CHECK(a1Id && ok1 && g_notes.size() == nb + 1 && notedSince("Jason: the game didn't load Animal Costume 1 (style 1)", nb) && g_noteT[nb] - ts < 6.4
                      && loggedSince("not loaded after", ts) == 1,
                      "extras: a piece the game never loads: given up after %.1f s (was 6 s per item), one notification, one log line (%zu notes)",
                      g_notes.size() > nb ? g_noteT[nb] - ts : -1.0, g_notes.size() - nb);
                nb = g_notes.size(); ts = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, a1);
                frames(120);
                CHECK(g_notes.size() == nb + 1 && notedSince("didn't load Animal Costume 1 (style 1) earlier, so it isn't waited for again", nb) && g_noteT[nb] - ts < 0.5,
                      "extras: picked again, it fails in %.2f s and says it didn't load earlier", g_notes.size() > nb ? g_noteT[nb] - ts : -1.0);
                // a second click on the piece being put on is the same pick; another pick supersedes it at once
                nb = g_notes.size(); ts = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, a12);
                frames(30);
                wardrobe::testExtraRows("Costumes", false, nullptr, a12);
                frames(30);
                const double tb = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, bond);
                frames(600);
                auto wearsItem = [](uint32_t it) { return std::count(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(it)) > 0; };
                double bondAt = -1;
                for (size_t k = nb; k < g_notes.size(); ++k) if (g_notes[k] == "Jason: " + bond) bondAt = g_noteT[k];
                CHECK(a12Id && bondId && notedSince("still putting Animal Costume 1 (style 2) on", nb) && !notedSince("didn't load", nb) && wearsItem(bondId)
                      && g_notes.size() == nb + 2 && loggedSince("for a newer pick", ts) == 1 && bondAt > 0 && bondAt - tb < 2.5,
                      "extras: a second click on a piece still loading is one pick; a new pick supersedes it, and goes on %.1f s later (%zu notes)",
                      bondAt - tb, g_notes.size() - nb);
                metaped::removeItem(Ped{}, bondId, nullptr); frames(5);
                metaped::simNoLoad.clear();
            }
            {   // Kit pins (0.12.0, in game on Vodka and in the executable): a piece outside the catalog is known to the game only
                // while a kit that defines it is registered; its own key never brings the kit in (taken, then failed for good).
                // Animal Costume 6 (style 1), 1A63CD8E, is defined only by ie_polcc_m_00's kit (model C10B46C5B409C8E8): the
                // Wardrobe asks for that model's look until the game knows the item, and only then for the piece.
                const uint32_t a61 = 0x1A63CD8Eu, a13 = 0x83350801u;
                const uint64_t polcc = 0xC10B46C5B409C8E8ull;
                const bool looksWas = looks::simOn;
                looks::simOn = true;
                looks::simPinned.clear();
                int pins = 0;
                looks::simPin = [&](uint64_t m) { ++pins; if (m == polcc) metaped::simUnregistered.erase(a61); };
                metaped::simUnregistered.insert(a61); metaped::simUnregistered.insert(a13);
                g_pieceCat[a61] = joaat("costume"); g_pieceCat[a13] = joaat("costume");
                metaped::simRequests.erase(a61); metaped::simRequests.erase(a13);
                auto wearsItem = [](uint32_t it) { return std::count(metaped::simDefs.begin(), metaped::simDefs.end(), uint64_t(it)) > 0; };
                const double ts = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, rowWith(cos, "Animal Costume 6 (style 1)"));
                frames(1500);
                int wears = 0; for (auto& c : g_calls) if (c.t >= ts && c.name == "_0x33E80177B03DA5B6" && c.cells.size() >= 3 && uint32_t(c.cells[2]) == a61) ++wears;
                CHECK(looks::simPinned.count(polcc) && wears == 1 && wearsItem(a61) && loggedSince("registered with model", ts) == 1,
                      "kit pins: a piece only an NPC kit defines: its kit is registered first (the model's look asked for), then it goes on (%d pin asks, %s)",
                      pins, metaped::list(metaped::simLook).c_str());
                const int before = pins;
                for (const double tk = g_simTime; g_simTime < tk + 7.0;) frame();
                CHECK(pins >= before + 2, "kit pins: the kit is asked for again every few seconds while it's kept (%d more asks)", pins - before);
                // a kit that never registers the item: given up within seconds, the piece's key never asked for, and said
                size_t n0 = g_notes.size();
                const double t1 = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, rowWith(cos, "Animal Costume 1 (style 3)"));
                for (const double tk = g_simTime; g_simTime < tk + 20.0;) frame();
                int wears13 = 0; for (auto& c : g_calls) if (c.t >= t1 && c.name == "_0x33E80177B03DA5B6" && c.cells.size() >= 3 && uint32_t(c.cells[2]) == a13) ++wears13;
                double gaveUp = -1; for (size_t i = 0; i < g_logs.size(); ++i) if (g_logT[i] >= t1 && g_logs[i].find("not loaded after") != std::string::npos) { gaveUp = g_logT[i] - t1; break; }
                CHECK(wears13 == 0 && metaped::simRequests[a13] == 0 && notedSince("the game didn't load", n0) && gaveUp > 0 && gaveUp < 14.0,
                      "kit pins: a kit that doesn't come in: given up in %.1f s, the piece's own key never asked for (so it isn't spoiled), and said", gaveUp);
                // 0.12.0: picked again within a minute, the kit isn't waited for again: one notification at once, the key still never asked for
                n0 = g_notes.size();
                const double t2 = g_simTime;
                wardrobe::testExtraRows("Costumes", false, nullptr, rowWith(cos, "Animal Costume 1 (style 3)"));
                frames(120);
                CHECK(g_notes.size() == n0 + 1 && notedSince("the game didn't load Animal Costume 1 (style 3) (the NPC kit it comes from didn't load)", n0)
                      && g_noteT[n0] - t2 < 0.5 && metaped::simRequests[a13] == 0,
                      "kit pins: picked again, it says so in %.2f s without waiting for the kit again, and its key still isn't asked for",
                      g_notes.size() > n0 ? g_noteT[n0] - t2 : -1.0);
                {   // 0.12.0: a pin is kept while a piece it was pinned for is worn, however long (checked every 10 s)
                    const double step = g_simStep; g_simStep = 0.25;
                    for (const double tk = g_simTime; g_simTime < tk + 150.0;) frame();
                    g_simStep = step;
                    CHECK(wearsItem(a61) && wardrobe::testPins(polcc) >= 1000, "kit pins: kept for 150 s while its piece is on (%d)", wardrobe::testPins(polcc));
                }
                metaped::removeItem(Ped{}, a61, nullptr); frames(5);
                {   // an animal costume has no head of its own: the head its NPC outfits wear with it goes on too, in the mask's place
                    const uint32_t suit = 0xAE55C064u, head = 0x45C56B41u;
                    g_pieceCat[suit] = joaat("costume"); g_pieceCat[head] = joaat("masks");
                    size_t nh = g_notes.size();
                    const double th = g_simTime;
                    const bool okh = wardrobe::testExtraRows("Costumes", false, nullptr, rowWith(cos, "Animal Costume 1 (style 2)"));
                    for (const double tk = g_simTime; g_simTime < tk + 15.0;) frame();
                    CHECK(okh && wearsItem(suit) && wearsItem(head) && notedSince("with its head", nh) && loggedSince("went on too", th) == 1
                          && hasRow(cos, "Animal Costume 1 Head (style 2, costume head)"),
                          "costume heads: Animal Costume 1 (style 2) goes on with its own head, named after it (%s)", metaped::list(metaped::simLook).c_str());
                    metaped::removeItem(Ped{}, suit, nullptr); metaped::removeItem(Ped{}, head, nullptr); frames(5);
                    // 0.12.1: a costume is a set. The black suit's head goes on over a balaclava and a hat (they come off
                    // and are kept); another costume takes the old head off (or swaps it); the suit taken off takes its head
                    // with it and puts back what the set replaced.
                    const uint32_t clava = 0xC0DE3D00u, cap = 0x0CA90001u, suit6a = 0x1A63CD8Eu, head6a = 0xF253EF95u, suit6b = 0x291A16D4u;
                    g_pieceCat[clava] = joaat("wraps"); g_pieceCat[cap] = joaat("hats");
                    g_pieceCat[suit6a] = joaat("costume"); g_pieceCat[head6a] = joaat("masks"); g_pieceCat[suit6b] = joaat("costume");
                    auto put = [](uint32_t item, const char* c) { metaped::simDefs.resize(metaped::simLook.size()); metaped::simLook.push_back(joaat(c)); metaped::simDefs.push_back(item); };
                    auto pick = [&](const char* row) { const bool ok = wardrobe::testExtraRows("Costumes", false, nullptr, rowWith(cos, row));
                                                       for (const double tk = g_simTime; g_simTime < tk + 15.0;) frame(); return ok; };
                    put(clava, "wraps"); put(cap, "hats");
                    nh = g_notes.size();
                    CHECK(pick("Animal Costume 1 (style 2)") && wearsItem(suit) && wearsItem(head) && !wearsItem(clava) && !wearsItem(cap) && notedSince("with its head", nh),
                          "costume sets: over a balaclava and a cap, the black suit's head goes on and they come off (%s)", metaped::list(metaped::simLook).c_str());
                    CHECK(pick("Animal Costume 6 (style 1)") && wearsItem(suit6a) && wearsItem(head6a) && !wearsItem(suit) && !wearsItem(head) && !wearsItem(clava),
                          "costume sets: another costume with a head: suit and head swapped, nothing of the old set left (%s)", metaped::list(metaped::simLook).c_str());
                    CHECK(pick("Animal Costume 6 (style 2)") && std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat("costume")) == 1 && !wearsItem(suit6a) && !wearsItem(head6a) && wearsItem(clava) && wearsItem(cap),
                          "costume sets: a costume with no head: the old head comes off, the balaclava and cap go back (%s)", metaped::list(metaped::simLook).c_str());
                    CHECK(pick("Animal Costume 1 (style 2)") && wearsItem(suit) && wearsItem(head) && !wearsItem(clava) && std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat("costume")) == 1,
                          "costume sets: the black suit again: its head, the balaclava off again, one costume on");
                    metaped::removeItem(Ped{}, head, nullptr); frames(5);
                    nh = g_notes.size();
                    CHECK(pick("Animal Costume 1 (style 2)") && wearsItem(head) && notedSince("with its head", nh),
                          "costume sets: picked again with its head gone: the head goes back on (%s)", metaped::list(metaped::simLook).c_str());
                    wardrobe::testStoryLiveOff(suit); frames(300);
                    CHECK(!wearsItem(suit) && !wearsItem(head) && wearsItem(clava) && wearsItem(cap),
                          "costume sets: the suit taken off takes its head with it, and the balaclava and cap go back (%s)", metaped::list(metaped::simLook).c_str());
                    // a mask put on over the set's place meanwhile isn't overwritten when the set comes off
                    pick("Animal Costume 1 (style 2)");
                    const uint32_t mask2 = 0x0CA90002u; g_pieceCat[mask2] = joaat("wraps");
                    metaped::removeItem(Ped{}, head, nullptr); put(mask2, "wraps"); frames(5);
                    wardrobe::testStoryLiveOff(suit); frames(300);
                    CHECK(!wearsItem(suit) && wearsItem(mask2) && !wearsItem(clava) && wearsItem(cap),
                          "costume sets: a wrap put on since stays; the old balaclava doesn't go over it, the cap goes back (%s)", metaped::list(metaped::simLook).c_str());
                    for (uint32_t it : {clava, cap, mask2}) metaped::removeItem(Ped{}, it, nullptr);
                    frames(5);
                }
                {   // 0.12.0: with none of its pieces on any ped Kerosene dressed for 2 minutes, a kit pin is let go (before, up
                    // to 24 kits stayed in the game's memory, asked for every 3 s, for the rest of the session)
                    const double step = g_simStep; g_simStep = 0.25;
                    const double tl = g_simTime;
                    const int asks0 = pins;
                    for (; g_simTime < tl + 150.0;) frame();
                    const int asksMid = pins;
                    for (const double tk = g_simTime; g_simTime < tk + 30.0;) frame();
                    g_simStep = step;
                    CHECK(!wearsItem(a61) && wardrobe::testPins(polcc) < 1000 && loggedSince("kit pin for model C10B46C5B409C8E8 let go: none of its", tl) == 1
                          && asksMid > asks0 && pins == asksMid,
                          "kit pins: let go once none of its pieces was worn for 2 minutes, and no longer asked for (%d asks before, %d after)", asksMid - asks0, pins - asksMid);
                }
                metaped::simUnregistered.clear();
                looks::simPin = nullptr; looks::simOn = looksWas;
            }
            wardrobe::testWearExtraStory(kitHat, pack); frames(900);  // the kit hat from above back on, as the tests below found him
        }
        n = g_notes.size();
        auto keep = metaped::simDress;
        metaped::simDress = [&](const std::vector<uint32_t>&) { ++dresses; };  // a dressing that shows nothing
        wardrobe::testWear(tee); frames(900);
        CHECK(notedSince("couldn't be shown", n) && g_inv[5].worn && countCalls("_FORCE_DESPAWN_PERSCHAR") == despawns,
              "when the game's dressing shows nothing: saved in the wardrobe, you're told, still no respawn");
        metaped::simDress = keep;
        g_playerPed = you;
        W[0x8888].deleted = true;
        n = g_notes.size();
        wardrobe::testWear(hat); frames(600);
        CHECK(notedSince("worn the next time", n), "Jason not in the world: saved in the wardrobe, nobody else dressed");
        metaped::simDress = nullptr;
        g_inv.clear(); metaped::simOn = false; metaped::simLook.clear(); metaped::simDefs.clear();
    }
    {   // issue #13: what Take Off Everything sends for removal (metaped::plan), by the game's category names
        auto J = [](std::initializer_list<const char*> l) { std::vector<uint32_t> v; for (const char* n : l) v.push_back(joaat(n)); return v; };
        auto same = [](std::vector<uint32_t> a, std::vector<uint32_t> b) { std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end()); return a == b; };
        const auto lucia = J({"heads", "eyes", "teeth", "eyelashes", "hair", "hairstrands", "basetops", "basebottoms", "undies", "bras",
                              "tshirts", "pants", "shoes", "necklaces", "shades", "proxytshirts", "fingernails"});
        const metaped::StripResult r = metaped::plan(lucia);
        CHECK(r.base && same(r.requested, J({"undies", "bras", "tshirts", "pants", "shoes", "necklaces", "shades", "proxytshirts"})) && r.leftOn.empty(),
              "Lucia: clothes, underwear and accessories go (%s); body layers, head, hair, eyes, teeth and nails stay", metaped::list(r.requested).c_str());
        const metaped::StripResult b = metaped::plan(J({"heads", "hair", "shirts", "pants", "hats", "watches", "beard"}));
        CHECK(!b.base && same(b.requested, J({"hats", "watches"})) && same(b.leftOn, J({"shirts", "pants"})),
              "a model with no body layers: only its accessories (%s), its clothes stay on (%s)", metaped::list(b.requested).c_str(), metaped::list(b.leftOn).c_str());
        const metaped::StripResult jas = metaped::plan(J({"heads", "hair", "tshirts", "pants", "shoes", "hats"}), true);  // Jason: no body layers listed
        CHECK(!jas.base && jas.bodyAssumed && same(jas.requested, J({"tshirts", "pants", "shoes", "hats"})) && jas.leftOn.empty(),
              "a story character with no body layers listed (Jason in game) is stripped anyway (%s)", metaped::list(jas.requested).c_str());
        CHECK(metaped::plan(J({"basetops", "basebottoms", "heads", "hair"})).requested.empty(), "nothing but the body: nothing to take off");
        CHECK(metaped::plan(J({"basetops", "basebottoms", "undies", "bras"})).requested.size() == 2, "underwear on a body: it comes off");
        CHECK(metaped::name(joaat("tshirts")) == "tshirts" && metaped::name(joaat("basetops")) == "basetops", "category names for the log and lab mped");
    }
    CHECK(open("Clothing"), "opened Clothing (categories from the item catalog)");
    shot("12_wardrobe");
    tap(VK_BACK); tap(VK_BACK); tap(VK_BACK); frames(3);  // Clothing, Wardrobe, Player: home
    CHECK(open("World") && open("Time & Weather"), "back to World > Time & Weather");

    printf("== freecam: candidate check and fallback chain\n");
    tap(VK_BACK); tap(VK_BACK); frames(3);
    CHECK(open("Creator & Freecam"), "opened Creator & Freecam");
    CHECK(selectRow("Detached Freecam"), "found Detached Freecam"); tap(VK_RETURN); frames(60);
    CHECK(g_renderScript, "a script camera renders (first type refused, second accepted)");
    tap(VK_F7); frames(15);
    float x0 = g_camPos[0], y0 = g_camPos[1];
    hold('W', 1.0);
    float moved = std::hypot(g_camPos[0] - x0, g_camPos[1] - y0);
    CHECK(moved > 5.f && moved < 15.f, "W flies the camera ~10 m/s (moved %.1f m in 1 s)", moved);
    CHECK(g_block & VH_BLOCK_KEYBOARD, "keyboard kept from the game while flying");
    CHECK(W[PLAYER].frozen, "character frozen while detached");
    g_camYaw += 40.f; frames(2);
    shot("08_freecam_hud");
    tap(VK_F7); frames(10);
    CHECK(selectRow("Detached Freecam"), "found Detached Freecam"); tap(VK_RETURN); frames(5);
    CHECK(!g_renderScript && !W[PLAYER].frozen, "freecam off: gameplay camera back, character unfrozen");

    printf("== ghost observer hotkey\n");
    tap(VK_F7); frames(10);
    tap(VK_F9); frames(40);
    CHECK(!W[PLAYER].visible && W[PLAYER].frozen && g_renderScript, "F9: invisible + frozen + freecam");
    CHECK(countCalls("SET_EVERYONE_IGNORE_PLAYER") > 0 && countCalls("SET_POLICE_IGNORE_PLAYER") > 0, "F9: everyone and police ignore you");
    tap(VK_F9); frames(10);
    CHECK(W[PLAYER].visible && !W[PLAYER].frozen && !g_renderScript, "F9 again: everything restored");

    printf("== spooner (0.12.0, Kyuhl's #106)\n");
    {   // Spooner Mode on its automatic key (F6 under VIctory): its camera, you frozen, the keyboard its own; off again
        const int camsBefore = g_camsMade;
        tap(VK_F6); frames(60);
        CHECK(spooner::active() && g_renderScript && g_camsMade > camsBefore && W[PLAYER].frozen && (g_block & VH_BLOCK_KEYBOARD),
              "F6: Spooner Mode: its camera renders, you're frozen, the keyboard is Spooner Mode's");
        const float sx = g_camPos[0], sy = g_camPos[1];
        hold('W', 1.0);
        const float flown = std::hypot(g_camPos[0] - sx, g_camPos[1] - sy);
        CHECK(flown > 3.f && flown < 40.f, "W flies the Spooner camera (%.1f m in 1 s)", flown);
        tap(VK_F6); frames(10);
        CHECK(!spooner::active() && !g_renderScript && !W[PLAYER].frozen, "F6 again: the gameplay camera back, you unfrozen");
        // 0.12.0: the pad is kept from the game in Spooner Mode (buttons, triggers, both sticks: no walking on the spot)
        {
            const int k0 = pads::g_simCamKeep;
            tap(VK_F6); frames(30);
            CHECK(spooner::active() && pads::g_simCamKeep > k0 + 20 && pads::g_simCamRight,
                  "0.12.0: Spooner Mode keeps the whole pad from the game, the right stick too (%d frames)", pads::g_simCamKeep - k0);
            // The object browser: Tab opens it, typing searches, Enter spawns at the crosshair and it stays open
            const uint64_t cone = util::modelKey("prop_am_roadcone_light_02a");
            g_objKeys.insert(cone);
            tap(VK_TAB); frames(5);
            CHECK(spooner::browserShown(), "0.12.0: Tab opens the object browser in Spooner Mode");
            { std::string tmp = g_root + "_browser.txt"; g_drawOut = fopen(tmp.c_str(), "w"); frame(); fclose(g_drawOut); g_drawOut = nullptr;
              std::string all; FILE* f = fopen(tmp.c_str(), "r"); char line[2048]; while (fgets(line, sizeof line, f)) all += line; fclose(f);
              CHECK(all.find("OBJECT BROWSER") != std::string::npos && all.find("Objects") != std::string::npos && all.find("Placed") != std::string::npos,
                    "the browser is drawn: its title and tabs (Recent, Objects, Vehicles, Peds, Placed)");
              CHECK(all.find("Lights") != std::string::npos, "Objects lists objects.txt's categories (Lights)"); }
            const float camX = g_camPos[0], camY = g_camPos[1];
            type("roadcone light 02a"); frames(5);
            CHECK(std::hypot(g_camPos[0] - camX, g_camPos[1] - camY) < 0.5f, "typing in the search doesn't fly the camera (W, A, S, D are letters there)");
            int made0 = countCalls("<spawnObject>");
            tap(VK_RETURN); frames(60);
            CHECK(countCalls("<spawnObject>") == made0 + 1 && spooner::browserShown(),
                  "Enter on a search result spawns it at the crosshair, and the browser stays open");
            tap(VK_RETURN); frames(60);
            CHECK(countCalls("<spawnObject>") == made0 + 2, "Enter again: another one");
            // Recent and Placed
            for (int i = 0; i < 25; ++i) tap(VK_BACK);  // clear the search
            tap(VK_LEFT); frames(3);   // Recent
            { std::string tmp = g_root + "_browser2.txt"; g_drawOut = fopen(tmp.c_str(), "w"); frame(); fclose(g_drawOut); g_drawOut = nullptr;
              std::string all; FILE* f = fopen(tmp.c_str(), "r"); char line[2048]; while (fgets(line, sizeof line, f)) all += line; fclose(f);
              CHECK(all.find("prop_am_roadcone_light_02a") != std::string::npos, "Recent has what was spawned"); }
            tap(VK_LEFT); frames(3);   // Placed (wraps)
            size_t alive2 = 0; for (auto& kv : W) if (kv.second.model == cone && !kv.second.deleted) ++alive2;
            tap(VK_DELETE); frames(10);
            size_t alive3 = 0; for (auto& kv : W) if (kv.second.model == cone && !kv.second.deleted) ++alive3;
            CHECK(alive2 == 2 && alive3 == 1, "Placed lists them; Delete removes the one selected (%zu -> %zu)", alive2, alive3);
            tap(VK_ESCAPE); frames(3);
            CHECK(!spooner::browserShown() && spooner::active(), "Esc closes the browser, Spooner Mode stays on");
            hold('W', 0.5);
            CHECK(std::hypot(g_camPos[0] - camX, g_camPos[1] - camY) > 1.f, "closed: W flies again");
            tap(VK_F6); frames(10);
            CHECK(!spooner::active(), "F6: off again");
            std::string ini2; for (auto& l : util::readLines(util::dataDir() + L"settings.ini")) ini2 += l + "\n";
            CHECK(ini2.find("spooner_recent=0x") != std::string::npos && ini2.find("prop_am_roadcone_light_02a") != std::string::npos,
                  "Recent is kept in settings.ini (spooner_recent)");
        }
        // the page, and its rows not Remember Options' (its own settings are in settings.ini)
        tap(VK_F7); frames(10);
        tap(VK_BACK); frames(3);  // Creator & Freecam: home
        CHECK(open("Spooner") && selectRow("Spooner Mode", 30) && selectRow("Controls", 30) && selectRow("Spawn", 30) && selectRow("Attach to Vehicle", 30),
              "the Spooner page: Spooner Mode, Controls, Spawn, Selected, Attach to Vehicle");
        {   // 0.12.1: Spooner > Controls shows its keys as on the key in every language (in Chinese the arrow key Down
            // was 倒地, "knocked down", and Delete the verb 删除)
            CHECK(open("Controls"), "Spooner > Controls");
            const int cp = ui::testPageByTitle("Controls");
            i18n::setLanguage("zh-CN");
            const std::string down = ui::testRowValue(cp, "Look Down"), del = ui::testRowValue(cp, "Delete");
            i18n::setLanguage("en-US");
            CHECK(down == "Down" && del == "Delete", "in Chinese, Look Down's key reads Down and Delete's Delete (%s, %s)", down.c_str(), del.c_str());
            // 0.12.1 (#141): an animation search in Polish finds the Polish names, and English still works
            i18n::setLanguage("pl-PL");
            const int plHits = anims::testSearchCount("taniec"), enHits = anims::testSearchCount("dance");
            i18n::setLanguage("en-US");
            const int enOnly = anims::testSearchCount("taniec");
            CHECK(plHits > 50 && enHits > 50 && enOnly == 0,
                  "Polish: an animation search for \"taniec\" finds the dances (%d, \"dance\" %d; in English \"taniec\" finds %d)", plHits, enHits, enOnly);
            tap(VK_BACK); frames(3);
        }
        CHECK(selectRow("Freeze When Placed", 40), "Freeze When Placed found");
        tap(VK_RETURN); frames(120);
        std::string ini; for (auto& l : util::readLines(util::dataDir() + L"settings.ini")) ini += l + "\n";
        CHECK(ini.find("spooner_freeze_placed=0") != std::string::npos && ini.find("remember.spooner") == std::string::npos && ini.find("remember.Spooner") == std::string::npos,
              "a Spooner setting goes to settings.ini as its own key, and nothing of the Spooner's pages is remembered");
        tap(VK_RETURN); frames(30);  // back on
        // Spooner Mode from the menu closes the menu, and the hotkey is on Settings > Hotkeys
        CHECK(selectRow("Spooner Mode", 40), "Spooner Mode row");
        tap(VK_RETURN); frames(60);
        CHECK(spooner::active() && !ui::isOpen(), "Spooner Mode turned on from the menu closes the menu");
        tap(VK_F6); frames(10);
        CHECK(!spooner::active(), "and off on its key");
        tap(VK_F7); frames(10);
        tap(VK_BACK); frames(3);
        CHECK(open("Settings") && open("Hotkeys") && selectRow("Spooner Mode", 60), "Settings > Hotkeys has Spooner Mode");
        tap(VK_BACK); tap(VK_BACK); frames(3);
        CHECK(open("Creator & Freecam"), "back to Creator & Freecam");
        tap(VK_F7); frames(10);  // closed, as the tests below expect
    }

    printf("== sandbox (0.12.0, Gamen0ut's #174, asked for in #126)\n");
    {   // the page and its toys; Meteor Shower runs and Turn Everything Off stops it; the toys that act on the world by
        // themselves aren't Remember Options' (they'd start at the next session's load), the others are
        tap(VK_F7); frames(10);
        tap(VK_BACK); frames(3);  // Creator & Freecam: home
        CHECK(open("Sandbox") && selectRow("Shockwave", 30) && selectRow("Tornado", 60) && selectRow("Black Hole", 60) && selectRow("Vehicle Gun", 60)
              && selectRow("Super Punch", 80) && selectRow("Ground Slam", 80) && selectRow("Zombie Mode", 80),
              "the Sandbox page: Shockwave, Tornado, Black Hole, Vehicle Gun, Super Punch, Ground Slam, Zombie Mode");
        CHECK(selectRow("Meteor Shower", 80), "Meteor Shower found");
        double t = g_simTime;
        tap(VK_RETURN); frames(300);
        const int booms = countCalls("ADD_EXPLOSION", t);
        CHECK(booms >= 1, "Meteor Shower on: explosions around you (%d in 5 s)", booms);
        frames(120);  // Remember Options writes a second or so after a change
        std::string ini; for (auto& l : util::readLines(util::dataDir() + L"settings.ini")) ini += l + "\n";
        CHECK(ini.find("remember.sandbox.Meteor Shower") == std::string::npos, "Meteor Shower isn't remembered (it would start at the next load)");
        CHECK(selectRow("Vehicle Gun", 80), "Vehicle Gun found");
        tap(VK_RETURN); frames(120);
        ini.clear(); for (auto& l : util::readLines(util::dataDir() + L"settings.ini")) ini += l + "\n";
        CHECK(ini.find("remember.sandbox.Vehicle Gun=1") != std::string::npos, "Vehicle Gun is remembered (it only fires when you do)");
        tap(VK_RETURN); frames(120);  // off again: back at its default
        tap(VK_BACK); frames(3);
        CHECK(open("Settings") && selectRow("Turn Everything Off", 80), "Settings > Turn Everything Off");
        tap(VK_RETURN); frames(5);
        t = g_simTime; frames(300);
        CHECK(countCalls("ADD_EXPLOSION", t) == 0, "Turn Everything Off stops Meteor Shower");
        tap(VK_BACK); frames(3);
        CHECK(open("Creator & Freecam"), "back to Creator & Freecam");
        tap(VK_F7); frames(10);  // closed, as the tests below expect
        // What it made is deleted after a hot reload in the same run of the game (pid 42 here), never from a file a
        // closed or crashed game left (its handles could be a story mission's car by now)
        const std::string state = simPath((util::dataDir() + L"sandbox_state.ini").c_str());
        auto writeState = [&](int pid, uint64_t e) {
            FILE* f = fopen(state.c_str(), "w");
            fprintf(f, "pid=%d\ncount=1\nfxcount=0\ne0=%llx:%llx\n", pid, (unsigned long long)e, 0xBEEFull);
            fclose(f);
        };
        const uint64_t other = newEnt(1, 0x1234, 520.f, 0.f, 10.f, 0.f), mine = newEnt(1, 0x1234, 530.f, 0.f, 10.f, 0.f);
        writeState(7, other);
        sandbox::recoverAfterReload(); frames(30);
        CHECK(alive(other), "a Sandbox file from another run of the game: nothing deleted");
        writeState(42, mine);
        sandbox::recoverAfterReload(); frames(30);
        CHECK(!alive(mine), "after a hot reload in this run: what the Sandbox made is deleted");
        sandbox::recoverAfterReload(); frames(30);
        CHECK(alive(other), "and the file is cleared after (a second start deletes nothing)");
    }

    printf("== bookmarks with typed names\n");
    tap(VK_F7); frames(10);
    tap(VK_BACK); frames(3);  // Creator & Freecam: home
    CHECK(open("Teleport") && open("Saved Locations"), "opened Teleport > Saved Locations");
    selectRow("Save Current Location"); tap(VK_RETURN); frames(2);
    for (int i = 0; i < 8; ++i) tap(VK_BACK);  // clear the default name
    type("beach shot"); tap(VK_RETURN); frames(5);
    shot("09_bookmarks");
    FILE* bf = fopen((g_root + "mods/Kerosene/bookmarks.txt").c_str(), "r"); bool saved = false;
    if (bf) { while (fgets(buf, sizeof buf, bf)) { float x, y, z; if (sscanf(buf, "beach shot|%f|%f|%f", &x, &y, &z) == 3)
        saved = std::fabs(x - playerPos().x) < 0.01f && std::fabs(y - playerPos().y) < 0.01f && std::fabs(z - playerPos().z) < 0.01f; } fclose(bf); }
    CHECK(saved, "bookmark \"beach shot\" written with its coordinates");
    float bx = playerPos().x, by = playerPos().y;
    playerPos().x = 0; playerPos().y = 0;
    CHECK(open("beach shot"), "opened the bookmark");
    tap(VK_RETURN); frames(60);  // held there until its collision is in (0.9.2)
    CHECK(std::fabs(playerPos().x - bx) < 0.01f && std::fabs(playerPos().y - by) < 0.01f && !playerPos().frozen, "teleported back to the bookmark (with the vehicle)");
    tap(VK_BACK); tap(VK_BACK); frames(2);  // the bookmark, Saved Locations: Teleport
    CHECK(selectRow("Teleport to Waypoint"), "found Teleport to Waypoint"); tap(VK_RETURN); frames(90);
    // In the car: its origin goes 1.3 m above the ground (the model's base height, 1 m when the game won't say, + 0.3).
    CHECK(std::fabs(playerPos().x - 500.f) < 0.01f && std::fabs(playerPos().z - 13.3f) < 0.05f && !playerPos().frozen,
          "waypoint: put on the ground once it loaded, car and all (z %.1f)", playerPos().z);

    printf("== mission fail needs a second press\n");
    tap(VK_BACK); frames(3);
    CHECK(open("Mission"), "opened Mission");
    int hb = countCalls("SET_ENTITY_HEALTH"); tap(VK_RETURN); frames(2);
    CHECK(countCalls("SET_ENTITY_HEALTH") == hb, "first press only arms it");
    tap(VK_RETURN); frames(2);
    { const Call* c = lastCall("SET_ENTITY_HEALTH"); CHECK(c && c->cells[2] == 0, "second press: health 0 (wasted)"); }

    printf("== clean recording mode\n");
    tap(VK_BACK); frames(3); tap(VK_F7); frames(20);
    tap(VK_F8); frames(2);
    size_t notes = g_notes.size();
    CHECK(drawsThisFrame() == 0, "F8 with the menu closed: nothing drawn");
    tap(VK_F7); frames(20);
    CHECK(drawsThisFrame() > 50, "opening the menu still shows it");
    tap(VK_F7); frames(20); tap(VK_F8); frames(2);
    CHECK(g_notes.size() == notes + 1, "notifications suppressed while clean, back after");

    printf("== settings persisted\n");
    tap(VK_F7); frames(5);
    CHECK(open("Settings") && open("Appearance"), "opened Settings > Appearance");
    CHECK(selectRow("Accent Color"), "found Accent Color"); tap(VK_RIGHT); frames(2);
    // The 2026 holiday edition starts in the Christmas theme, so one step right is the theme after it.
    FILE* sf = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); int acc = -1;
    if (sf) { while (fgets(buf, sizeof buf, sf)) if (strncmp(buf, "accent=", 7) == 0) acc = atoi(buf + 7); fclose(sf); }
    CHECK(acc == (ui::kChristmasAccent + 1) % ui::themeCount(), "settings.ini has the accent one step after Christmas (%d)", acc);
    tap(VK_BACK); frames(3);
    CHECK(open("Advanced") && open("Diagnostics"), "opened Settings > Advanced > Diagnostics");
    shot("10_diagnostics");

    printf("== vehicle placement probe (lab vplace)\n");
    { std::string r = vehicles::placementProbe("cheetah2"); printf("    %s\n", r.c_str());
      CHECK(r.find("spot (") != std::string::npos && countCalls("GET_CLOSEST_VEHICLE_NODE_WITH_HEADING") > 0 && countCalls("GET_MODEL_DIMENSIONS") > 0,
            "placement probe: dimensions asked, road node asked, a clear spot found"); }


    printf("== issue #10: bodyguards never turn on you\n");
    {
        g_playerVeh = 0; g_playerPed = PLAYER;
        Ent& me = W[PLAYER]; me.x = 100.f; me.y = 200.f; me.z = 30.f; me.h = 0.f;  // facing +y
        for (const char* m : {"s_m_x_aa_privatesecurityhighend_00", "s_m_x_aa_privatesecurityhigh_00"}) g_pedOk.insert(mkey(m));
        const uint64_t firstNew = g_nextId;
        bodyguards::spawnSquad(3); frames(60);
        std::vector<uint64_t> guards; for (auto& [id, e] : W) if (id >= firstNew && e.kind == 0 && !e.deleted) guards.push_back(id);
        CHECK(guards.size() == 3, "three bodyguards hired (%zu)", guards.size());
        if (guards.size() == 3) {
            const uint64_t g1 = guards[0], g2 = guards[1], g3 = guards[2];
            auto attr = [&](uint64_t ped, int id) { int v = -1; for (auto& k : g_calls) if (k.name == "SET_PED_COMBAT_ATTRIBUTES" && k.cells[0] == ped && int(k.cells[2]) == id) v = int(k.cells[3]); return v; };
            CHECK(attr(g1, 113) == 1 && attr(g1, 13) == 0 && attr(g1, 22) == 0,
                  "combat settings: friendly blocking on (113 = %d), arrest off (13 = %d), execute off (22 = %d)", attr(g1, 113), attr(g1, 13), attr(g1, 22));
            auto lastTask = [&](uint64_t ped, double since) -> const Call* { const Call* r = nullptr; for (auto& k : g_calls) if (k.t >= since && !k.cells.empty() && k.cells[0] == ped && (k.name == "TASK_COMBAT_PED" || k.name == "TASK_FOLLOW_TO_OFFSET_OF_ENTITY" || k.name == "CLEAR_PED_TASKS_IMMEDIATELY")) r = &k; return r; };
            auto logged = [&](const char* what, double since) { int n = 0; for (size_t i = 0; i < g_logs.size(); ++i) n += g_logT[i] >= since && g_logs[i].find(what) != std::string::npos; return n; };
            CHECK(g_rel[g1] == joaat("PLAYER"), "a guard is on your side (relationship group PLAYER)");
            CHECK(g_law.count(g1) && g_law[g1] == 0 && g_relHome[g1] == joaat("PLAYER") && g_shield[g1] == joaat("PLAYER"),
                  "police stuff stripped: law flags 0, home group PLAYER (not COP), your side can't hurt it");
            {   // you punch, shoot or run into a guard: nothing to answer, nobody turns
                double th = g_simTime; hit(g3, PLAYER); frames(40);
                int turned = 0; for (uint64_t g : guards) turned += g_combat.count({g, PLAYER});
                CHECK(turned == 0 && !g_hurtBy.count(g3), "you hit a guard: it isn't hurt, and no guard turns on you (%d did)", turned);
                (void)th; }
            {   // the game puts a guard back in its model's own group and law role: put right within 2 s
                g_rel[g2] = joaat("COP"); g_law[g2] = 0x113; frames(150);
                CHECK(g_rel[g2] == joaat("PLAYER") && g_law[g2] == 0, "a guard the game moved back to COP with its law flags is ours again within 2.5 s");
            }
            {   // a police model's law response: it goes after you (you shot a cop), not as "combat", and misses
                double tl = g_simTime; g_lawTarget[g2] = PLAYER; frames(20);
                CHECK(logged("turned on you", tl) == 0, "a guard whose target reads as you but isn't firing is left alone (a follower's leader)");
                g_shooting.insert(g2); frames(20);
                int forgot = 0; for (auto& k : g_calls) forgot += k.t >= tl && k.name == "_REMOVE_TARGET" && k.cells[0] == g2 && k.cells[2] == PLAYER;
                CHECK(!g_lawTarget.count(g2) && forgot > 0 && logged("after you 1", tl) == 1,
                      "a SWAT guard the law sends after you, firing, is taken off you within a quarter second, and forgets you");
                // firing while facing you, at nobody we gave it
                tl = g_simTime; g_facing.insert({g3, PLAYER});
                for (int i = 0; i < 40 && logged("firing at you 1", tl) == 0; ++i) { g_shooting.insert(g3); frame(); }  // it keeps firing
                g_shooting.erase(g3); g_facing.erase({g3, PLAYER}); frames(2);
                CHECK(logged("firing at you 1", tl) == 1, "a guard firing your way at nobody of ours is taken off you");
            }

            // The game turns a guard on you (a police / guard model and a wanted level, your friendly fire, ...).
            double t0 = g_simTime;
            g_combat.insert({g1, PLAYER}); frames(40);
            CHECK(!g_combat.count({g1, PLAYER}) && countCalls("CLEAR_PED_TASKS_IMMEDIATELY", t0) > 0 && logged("turned on you", t0) == 1,
                  "a guard fighting you is taken off you within half a second, and the log says so");
            { const Call* c = lastTask(g1, t0); CHECK(c && c->name == "TASK_FOLLOW_TO_OFFSET_OF_ENTITY", "then it follows you again (%s)", c ? c->name.c_str() : "nothing"); }
            t0 = g_simTime;
            g_combat.insert({g1, PLAYER}); frames(2); g_combat.erase({g1, PLAYER}); frames(40);
            CHECK(logged("turned on you", t0) == 0, "one odd reading of \"fighting you\" does nothing");
            // ... and keeps doing it: three times in 30 s and it's sent away.
            t0 = g_simTime;
            for (int i = 0; i < 2; ++i) { g_combat.insert({g1, PLAYER}); frames(40); }
            CHECK(!alive(g1), "a guard that keeps turning on you (3 times in 30 s) is sent away");
            CHECK(!g_notes.empty() && g_notes.back().find("kept turning on you") != std::string::npos, "notified: %s", g_notes.empty() ? "-" : g_notes.back().c_str());

            // Your partner (your side) shooting at someone is not a foe; a stranger shooting is.
            const uint64_t partner = newEnt(0, mkey("s_m_x_aa_privatesecurityhigh_00"), 103.f, 205.f, 30.f, 0.f);
            g_rel[partner] = joaat("PLAYER"); g_shooting.insert(partner);
            t0 = g_simTime; frames(40);
            int atPartner = 0; for (auto& k : g_calls) atPartner += k.t >= t0 && k.name == "TASK_COMBAT_PED" && k.cells[2] == partner;
            CHECK(atPartner == 0, "someone on your side shooting is never a foe (%d combat tasks at them)", atPartner);
            g_shooting.erase(partner); W[partner].deleted = true;

            const uint64_t foe = newEnt(0, mkey("s_m_x_aa_privatesecurityhigh_00"), 100.f, 215.f, 30.f, 0.f);  // 15 m ahead of you
            g_shooting.insert(foe);
            t0 = g_simTime; frames(30);
            int atFoe = 0; for (auto& k : g_calls) atFoe += k.t >= t0 && k.name == "TASK_COMBAT_PED" && k.cells[2] == foe;
            CHECK(atFoe >= 1, "a stranger shooting near you is fought (%d combat tasks)", atFoe);

            // You stand between a guard and its target: it steps aside instead of shooting through you.
            W[g2].x = 100.f; W[g2].y = 196.f;  // 4 m behind you, the foe 15 m ahead: you're in the line
            t0 = g_simTime; frames(20);
            { const Call* c = lastTask(g2, t0); float ox = c && c->name == "TASK_FOLLOW_TO_OFFSET_OF_ENTITY" ? fcell(c->cells[4]) : 0.f;
              CHECK(c && c->name == "TASK_FOLLOW_TO_OFFSET_OF_ENTITY" && std::fabs(ox) >= 2.f,
                    "a guard with you in its line of fire steps %.1f m aside", ox); }
            t0 = g_simTime; frames(150);
            { int again = 0; for (auto& k : g_calls) again += k.t >= t0 && k.name == "TASK_COMBAT_PED" && k.cells[0] == g2 && k.cells[2] == foe;
              CHECK(again > 0, "and fights again from there"); }
            W[g2].x = 98.6f; W[g2].y = 198.8f;  // back in its slot, out of the line

            // A stray round while it fights the foe is not "turning": it steps aside, it isn't taken off.
            frames(160);  // the step cooldowns pass
            t0 = g_simTime;
            g_hurtBy[PLAYER].insert(g3); frames(20);
            CHECK(logged("turned on you", t0) == 0 && alive(g3), "a stray round from a guard shooting a foe isn't turning on you");
            { const Call* c = lastTask(g3, t0); CHECK(c && c->name == "TASK_FOLLOW_TO_OFFSET_OF_ENTITY", "it steps out of your way (%s)", c ? c->name.c_str() : "nothing"); }
            // With nobody to shoot, hurting you is turning on you.
            g_shooting.erase(foe); W[foe].deleted = true; frames(40);
            t0 = g_simTime;
            g_hurtBy[PLAYER].insert(g3); frames(20);
            CHECK(logged("turned on you", t0) == 1, "a guard that hurts you with nobody else around is put back on your side");
            CHECK(alive(g2) && alive(g3), "the two loyal guards stay");

            // A police model (made in COP, like the game's SWAT) is never hired: the game turns it on you when wanted.
            g_copModel = mkey("s_m_x_aa_privatesecurityhighend_00");  // the model the next hire takes, made as police
            const uint64_t before = g_nextId; size_t notes = g_notes.size();
            bodyguards::spawnSquad(1); frames(60);
            int kept = 0; for (auto& [id, e] : W) kept += id >= before && e.kind == 0 && !e.deleted;
            bool told = false; for (size_t i = notes; i < g_notes.size(); ++i) told = told || g_notes[i].find("police can't be bodyguards") != std::string::npos;
            CHECK(kept == 0 && told && logged("is a police model", 0) == 1, "a police model is made, recognised and removed, not hired (%d kept)", kept);
            g_copModel = 0;
        }
    }

    printf("== One wardrobe for any ped (issue #1): NPCs, spawned peds, a model you became\n");
    {
        auto J = [](std::initializer_list<const char*> l) { std::vector<uint32_t> v; for (const char* n : l) v.push_back(joaat(n)); return v; };
        auto has = [](const char* c) { return (int)std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat(c)); };
        auto onPed = [](uint64_t item) { return (int)std::count(metaped::simDefs.begin(), metaped::simDefs.end(), item); };
        auto calls = [](const char* name, uint64_t ped, double t, const Call** last = nullptr) {
            int k = 0;
            for (auto& c : g_calls) if (c.t >= t && c.name == name && !c.cells.empty() && c.cells[0] == ped) { ++k; if (last) *last = &c; }
            return k; };
        // a look: categories with the item in each (0: a body part)
        auto dress = [](std::initializer_list<std::pair<const char*, uint32_t>> l) {
            metaped::simLook.clear(); metaped::simDefs.clear();
            for (auto& [c, it] : l) { metaped::simLook.push_back(joaat(c)); metaped::simDefs.push_back(it); } };
        const uint32_t tee = simcat::pick("T-Shirts & Tops", 2), hat = simcat::pick("Hats & Caps", 1), shoes = simcat::pick("Shoes", 1),
                       jacket = 0x5A5A0001u, jeans = 0x5A5A0002u, npcShoes = 0x5A5A0003u;  // the NPC's own pieces (not in the catalog)
        g_pieceCat[tee] = joaat("alttshirts"); g_pieceCat[hat] = joaat("hats"); g_pieceCat[shoes] = joaat("shoes");
        g_pieceCat[jacket] = joaat("jackets"); g_pieceCat[jeans] = joaat("pants"); g_pieceCat[npcShoes] = joaat("shoes");
        metaped::simOn = true; metaped::simDress = nullptr; metaped::simRequests.clear(); metaped::simLoadRequests = 3; metaped::simNoKey.clear();

        // the NPC Inspector's row is a working page, and the page's catalog counts don't ask the game per item
        for (int i = 0; i < 4; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("NPC Inspector") && selectRow("Clothing", 80), "NPC Inspector > Clothing");
        tap(VK_RETURN); frames(5);
        { const bool w = selectRow("Wearing Now", 40), t = selectRow("Take Off Everything", 40), b = selectRow("Put Clothes Back", 40),
                     o = selectRow("Outfits", 40);
          CHECK(w && t && b && o, "it's the wardrobe page for that ped: Wearing Now (%d), Take Off Everything (%d), Put Clothes Back (%d), Outfits (%d)", w, t, b, o); }
        { const double t = g_simTime; CHECK(selectRow("Clothing", 40), "Clothing"); tap(VK_RETURN); frames(5);
          int male = 0; for (auto& c : g_calls) male += c.t >= t && c.name == "IS_PED_MALE";
          CHECK(selectRow("T-Shirts", 80) && male <= 2, "its categories, with the ped's gender asked %d time(s), not once per catalog item", male); }
        for (int i = 0; i < 5; ++i) tap(VK_BACK);
        frames(3);

        // an NPC in its own clothes: a piece on, its own top off first; Wearing Now lists its own pieces too
        const uint64_t npc = newEnt(0, mkey("a_m_y_beach_01"), 15.f, 20.f, 5.f, 0.f);
        Ped q; q.a = npc; q.b = 0xBEEF;
        dress({{"heads", 0}, {"hair", 0}, {"basetops", 0}, {"basebottoms", 0}, {"tshirts", 0x5A5A0004u}, {"jackets", jacket}, {"pants", jeans}, {"shoes", npcShoes}});
        g_pieceCat[0x5A5A0004u] = joaat("tshirts");
        size_t n = g_notes.size(); double t = g_simTime;
        wardrobe::testPedWear(q, tee); frames(400);
        const Call* w = nullptr;
        CHECK(onPed(tee) == 1 && !has("tshirts") && has("jackets") == 1 && has("pants") == 1 && has("basetops") == 1,
              "a T-shirt on an NPC: its own top off, the rest and the body stay (%s)", metaped::list(metaped::simLook).c_str());
        CHECK(metaped::simRequests[tee] >= 3 && calls("_0x33E80177B03DA5B6", npc, t, &w) == 1 && w && w->cells.size() == 5 && uint32_t(w->cells[2]) == tee &&
              ((w->cells[3] >> 16) & 0xFF) == 0x0F && w->cells[4] == 1,
              "loaded first (%d requests), then the game's equip command once: the key with every LOD, flag TRUE", metaped::simRequests[tee]);
        CHECK(notedSince(": 247 ", n) && wardrobe::testPedState(q, 0) == 4 && wardrobe::testPedState(q, 1) == 1,
              "it says so; the look before the change was saved (%d pieces), and the T-shirt is Kerosene's (%d)", wardrobe::testPedState(q, 0), wardrobe::testPedState(q, 1));
        // one of its own pieces off: the jacket, by its item
        t = g_simTime; n = g_notes.size();
        wardrobe::testPedTakeOff(q, jacket); frames(300);
        CHECK(!has("jackets") && onPed(jeans) == 1 && onPed(tee) == 1 && notedSince("took off", n) && loggedSince("by its item", t) == 1,
              "its own jacket off by its item, nothing else (%s)", metaped::list(metaped::simLook).c_str());
        // Take Off Everything, then Put Clothes Back: its own clothes again, Kerosene's T-shirt gone
        wardrobe::testPedStrip(q); frames(400);
        CHECK(!onPed(jeans) && !onPed(npcShoes) && !onPed(tee) && has("basetops") == 1 && has("heads") == 1, "Take Off Everything on the NPC (%s)", metaped::list(metaped::simLook).c_str());
        n = g_notes.size();
        wardrobe::testPedRestore(q); frames(600);
        CHECK(onPed(jacket) == 1 && onPed(jeans) == 1 && onPed(npcShoes) == 1 && onPed(0x5A5A0004u) == 1 && !onPed(tee) && wardrobe::testPedState(q, 1) == 0 &&
              notedSince("back in its own clothes", n), "Put Clothes Back: its own four pieces back on (with their own keys), Kerosene's T-shirt off (%s)", metaped::list(metaped::simLook).c_str());
        {   // 0.12.0: Put Clothes Back with a piece from outside the catalog whose record holds no key (a kit piece the game put
            // on): its key is built the way Extra Pieces builds one, as Wear Outfit's 1:1 list does. It used to stay off.
            const auto look0 = metaped::simLook; const auto defs0 = metaped::simDefs;
            uint32_t kpack = 0;
            const uint32_t kitp = wardrobe::testExtraPick(2, 1, &kpack);
            g_pieceCat[kitp] = joaat("neckwear");
            metaped::simKeyless.insert(kitp);
            metaped::simDefaultPackOnly.insert(kitp);  // as in game: the key builder has no key for it in the default pack
            const uint64_t e3 = newEnt(0, mkey("a_m_y_beach_01"), 19.f, 20.f, 5.f, 0.f);
            Ped q3; q3.a = e3; q3.b = 0xBEEF;
            dress({{"heads", 0}, {"basetops", 0}, {"basebottoms", 0}, {"pants", jeans}, {"neckwear", kitp}});
            wardrobe::testPedStrip(q3); frames(400);
            const bool stripped = !onPed(kitp) && !onPed(jeans);
            const size_t n3 = g_notes.size();
            wardrobe::testPedRestore(q3); frames(900);
            CHECK(kitp && stripped && onPed(kitp) == 1 && onPed(jeans) == 1 && notedSince("is back in its own clothes", n3) && !notedSince("except", n3),
                  "Put Clothes Back: a keyless kit piece it wore goes back on too, by a key built for it (%s)", metaped::list(metaped::simLook).c_str());
            metaped::simKeyless.erase(kitp);
            metaped::simDefaultPackOnly.erase(kitp);
            metaped::simLook = look0; metaped::simDefs = defs0;
        }
        // Stay Undressed on an NPC: clothes the game puts back come off again, without a job per frame
        wardrobe::testPedKeep(q, true); frames(400);
        const int removes = metaped::simRemoves;
        metaped::simLook.push_back(joaat("pants")); metaped::simDefs.push_back(jeans);
        frames(60);
        CHECK(!onPed(jeans) && metaped::simRemoves == removes + 1, "Stay Undressed on the NPC: the pants the game put back came off within a second");
        frames(120);
        CHECK(metaped::simRemoves == removes + 1, "and nothing more while nothing comes back");
        wardrobe::testPedKeep(q, false);
        // outfits: saved as keys for the model, worn again on another ped of that model, loaded together
        wardrobe::testPedRestore(q); frames(600);
        CHECK(wardrobe::testPedSaveOutfit(q, 1), "outfit 1 saved for a_m_y_beach_01");
        const uint64_t twin = newEnt(0, mkey("a_m_y_beach_01"), 17.f, 20.f, 5.f, 0.f);
        Ped q2; q2.a = twin; q2.b = 0xBEEF;
        dress({{"heads", 0}, {"basetops", 0}, {"basebottoms", 0}, {"shorts", 0x5A5A0005u}});
        metaped::simRequests.clear(); t = g_simTime; n = g_notes.size();
        wardrobe::testPedWearOutfit(q2, 1); frames(800);
        CHECK(onPed(jacket) == 1 && onPed(jeans) == 1 && onPed(npcShoes) == 1 && !has("shorts") && calls("_0x33E80177B03DA5B6", twin, t) == 4 && notedSince("is wearing outfit 1", n),
              "outfit 1 on the other beach ped: its shorts off, the four pieces on (%s)", metaped::list(metaped::simLook).c_str());
        int maxAsks = 0; for (auto& [k, v] : metaped::simRequests) maxAsks = std::max(maxAsks, v);
        CHECK(maxAsks <= 4, "the four pieces loaded together (at most %d requests each, not one piece after another)", maxAsks);
        // Dress Like Me: your pieces on the NPC; a piece with no version for its body is reported
        const uint64_t meWas = g_playerPed;
        const uint64_t model = newEnt(0, mkey("a_f_y_beach_01"), 12.f, 20.f, 5.f, 0.f);
        g_playerPed = model;  // you, as a model from Peds
        dress({{"heads", 0}, {"basetops", 0}, {"basebottoms", 0}, {"hats", hat}, {"shoes", shoes}});
        // (the simulator has one look for every ped: Dress Like Me copies from this look onto itself, which is enough to
        // check the keys and the report)
        metaped::simNoKey.insert(shoes); metaped::simGender = 0;  // the shoes have no version for the NPC's body
        n = g_notes.size();
        wardrobe::testDressLikeMe(q); frames(800);
        CHECK(notedSince("don't fit this body", n) && onPed(hat) == 1, "Dress Like Me: the hat goes on, the shoes with no version for that body are reported");
        metaped::simNoKey.clear(); metaped::simGender = 1;
        g_playerPed = meWas;
        // hair colours replace each other (the game adds a piece next to what's there), and on a ped's own hair Kerosene
        // says colours need a catalog hairstyle; covering clothing never bares a ped with no body under it
        const uint32_t col1 = simcat::pick("Hair Color"), col2 = simcat::pick("Hair Color", 1);
        g_pieceCat[col1] = joaat("hairtint"); g_pieceCat[col2] = joaat("hairtint");
        dress({{"heads", 0}, {"basetops", 0}, {"basebottoms", 0}, {"hair", 0x5A5A00AAu}});
        n = g_notes.size();
        wardrobe::testPedWear(q, col1); frames(400);
        wardrobe::testPedWear(q, col2); frames(400);
        CHECK(col1 && col2 && !onPed(col1) && onPed(col2) == 1 && onPed(0x5A5A00AAu) == 1,
              "a second hair colour replaces the first, the hair stays (%s)", metaped::list(metaped::simLook).c_str());
        CHECK(notedSince("colours only show on the catalog's hairstyles", n), "on the ped's own hair: told to put a catalog hairstyle on first");
        dress({{"heads", 0}, {"alttshirts", 0x5A5A00BBu}, {"pants", 0x5A5A00CCu}});
        wardrobe::testPedWear(q, tee); frames(400);
        CHECK(onPed(tee) == 1 && onPed(0x5A5A00BBu) == 1, "no body under its clothes: a new top in the same place goes over its own, which stays (%s)",
              metaped::list(metaped::simLook).c_str());
        // a ped gone while its piece loads: nothing is put on anything
        metaped::simLoadRequests = 1000;
        const uint64_t gone = newEnt(0, mkey("a_f_y_beach_01"), 18.f, 20.f, 5.f, 0.f);
        Ped g; g.a = gone; g.b = 0xBEEF;
        t = g_simTime; n = g_notes.size();
        wardrobe::testPedWear(g, shoes); frames(30); W[gone].deleted = true; frames(400);
        CHECK(calls("_0x33E80177B03DA5B6", gone, t) == 0 && notedSince("is gone", n), "a ped gone while its piece loads: nothing put on, and it says so");
        t = g_simTime; n = g_notes.size();
        wardrobe::testPedWear(q, shoes); frames(800);
        CHECK(calls("_0x33E80177B03DA5B6", npc, t) == 0 && notedSince("didn't load", n), "a piece that doesn't load: given up after 6 s, and it says so");
        metaped::simLoadRequests = 3;
        // state of peds that are gone is dropped, and a reused handle starts fresh
        const int before = wardrobe::testPedState(q, 2);
        W[npc].deleted = true; W[twin].deleted = true; W[model].deleted = true; frames(200);
        CHECK(wardrobe::testPedState(q, 2) < before && wardrobe::testPedState(q, 0) == -1, "the gone peds' saved looks are dropped (%d -> %d)", before, wardrobe::testPedState(q, 2));
        metaped::simOn = false;
    }

    printf("== Character Looks (pull request #26): a model's own looks, on any ped\n");
    {
        auto has = [](const char* c) { return (int)std::count(metaped::simLook.begin(), metaped::simLook.end(), joaat(c)); };
        auto onPed = [](uint64_t item) { return (int)std::count(metaped::simDefs.begin(), metaped::simDefs.end(), item); };
        auto dress = [](std::initializer_list<std::pair<const char*, uint32_t>> l) {
            metaped::simLook.clear(); metaped::simDefs.clear();
            for (auto& [c, it] : l) { metaped::simLook.push_back(joaat(c)); metaped::simDefs.push_back(it); } };
        // the game's dressing of a whole look: the clothes replaced by the look's own (look N: a dress 0x7E00000N and shoes)
        uint64_t dressed = 0;
        looks::simDress = [&](const Ped& p, int i) {
            dressed = p.a;
            for (size_t k = metaped::simLook.size(); k-- > 0;)
                if (metaped::simDefs[k]) { metaped::simLook.erase(metaped::simLook.begin() + k); metaped::simDefs.erase(metaped::simDefs.begin() + k); }
            metaped::simLook.push_back(joaat("dress")); metaped::simDefs.push_back(0x7E000000u + uint32_t(i));
            metaped::simLook.push_back(joaat("shoes")); metaped::simDefs.push_back(0x7E000100u + uint32_t(i));
        };
        metaped::simOn = true; metaped::simDress = nullptr; metaped::simRequests.clear(); metaped::simLoadRequests = 3; metaped::simNoKey.clear();
        looks::simOn = true; looks::simLooks.clear(); looks::simLooks[mkey("cs_mandy")] = 3; looks::simLoadSeconds = 0.3; looks::simRefuseAsks = 0; looks::simRefusals = 0;
        looks::simDresses = 0;
        const uint32_t ownTop = 0x5A5A0101u, ownPants = 0x5A5A0102u;
        g_pieceCat[ownTop] = joaat("tshirts"); g_pieceCat[ownPants] = joaat("pants");
        const uint64_t mandy = newEnt(0, mkey("cs_mandy"), 21.f, 20.f, 5.f, 0.f);
        Ped q; q.a = mandy; q.b = 0xBEEF;
        dress({{"heads", 0}, {"basetops", 0}, {"basebottoms", 0}, {"tshirts", ownTop}, {"pants", ownPants}});
        size_t n = g_notes.size();
        wardrobe::testPedLook(q, 1); frames(400);
        CHECK(looks::simDresses == 1 && dressed == mandy && onPed(0x7E000001u) == 1 && !onPed(ownTop) && !onPed(ownPants) && has("basetops") == 1 &&
              notedSince("is in look 1", n), "look 1 (never picked at random) on an NPC: the whole look, its own clothes gone, it says so (%s)",
              metaped::list(metaped::simLook).c_str());
        CHECK(wardrobe::testPedLastLook(q) == 1 && wardrobe::testPedState(q, 0) == 2, "remembered as the look Kerosene put on (%d); its own look saved first (%d pieces)",
              wardrobe::testPedLastLook(q), wardrobe::testPedState(q, 0));
        // Stay Undressed is switched off by a look (or it would take the look off again)
        wardrobe::testPedKeep(q, true); frames(400);
        n = g_notes.size();
        wardrobe::testPedLook(q, 2); frames(400);
        const int removes = metaped::simRemoves;
        frames(120);
        CHECK(onPed(0x7E000002u) == 1 && metaped::simRemoves == removes && notedSince("is in look 2", n), "a look while it's kept undressed: the look stays on (%s)",
              metaped::list(metaped::simLook).c_str());
        // Put Clothes Back: its own clothes again, the look gone, nothing remembered
        n = g_notes.size();
        wardrobe::testPedRestore(q); frames(600);
        CHECK(onPed(ownTop) == 1 && onPed(ownPants) == 1 && !onPed(0x7E000002u) && wardrobe::testPedLastLook(q) == -1 && notedSince("back in its own clothes", n),
              "Put Clothes Back undoes a look: its own top and pants again (%s)", metaped::list(metaped::simLook).c_str());
        // a look it doesn't have, a model with none, a ped gone while the look loads
        int before = looks::simDresses;
        n = g_notes.size();
        wardrobe::testPedLook(q, 5); frames(200);
        CHECK(looks::simDresses == before && notedSince("look 5 didn't go on: this model has looks 0 to 2", n), "look 5 of a model with 3: nothing put on, it says which there are");
        const uint64_t beach = newEnt(0, mkey("a_m_y_beach_01"), 23.f, 20.f, 5.f, 0.f);
        Ped b; b.a = beach; b.b = 0xBEEF;
        n = g_notes.size();
        wardrobe::testPedLook(b, 0); frames(200);
        CHECK(looks::simDresses == before && notedSince("no looks of its own", n), "a model with no looks of its own: nothing put on, it says so");
        looks::simLoadSeconds = 100;
        const uint64_t gone = newEnt(0, mkey("cs_mandy"), 25.f, 20.f, 5.f, 0.f);
        Ped g; g.a = gone; g.b = 0xBEEF;
        n = g_notes.size();
        wardrobe::testPedLook(g, 0); frames(30); W[gone].deleted = true; frames(400);
        CHECK(looks::simDresses == before && notedSince("is gone", n), "a ped gone while its look loads: nothing put on anything, and it says so");
        looks::simLoadSeconds = 0.3;
        // what the PR's author met in game (2026-12-08): the first time a look's files come from disk, slowly...
        dress({{"heads", 0}, {"basetops", 0}, {"basebottoms", 0}, {"tshirts", ownTop}});
        looks::simLoadSeconds = 4.0; before = looks::simDresses; int calls0 = looks::simDressCalls; n = g_notes.size();
        wardrobe::testPedLook(q, 0); frames(600);
        CHECK(looks::simDresses == before + 1 && onPed(0x7E000000u) == 1 && notedSince("is in look 0", n) && looks::simDressCalls - calls0 <= 16,
              "a look whose files take 4 s to come in still goes on the first time, tried every 0.25 s (%d calls), not given up after a few frames",
              looks::simDressCalls - calls0);
        // ...and asked for again every second while they aren't in: a first ask the game turns away is no failure
        looks::simLoadSeconds = 0.3; looks::simRefuseAsks = 2; before = looks::simDresses; int asks0 = looks::simAsks; n = g_notes.size();
        wardrobe::testPedLook(q, 1); frames(400);
        CHECK(looks::simDresses == before + 1 && looks::simAsks - asks0 == 3 && onPed(0x7E000001u) == 1 && notedSince("is in look 1", n),
              "the game turns the first two asks away: asked again a second apart, the third is taken and the look goes on (%d asks)", looks::simAsks - asks0);
        // ...and a game that says not yet with the files in is asked again
        looks::simRefusals = 3; before = looks::simDresses; n = g_notes.size();
        wardrobe::testPedLook(q, 2); frames(400);
        CHECK(looks::simDresses == before + 1 && onPed(0x7E000002u) == 1 && notedSince("is in look 2", n), "the game says not yet three times: asked again until it takes it");
        // a game that never takes the request: given up after 3 asks in a row, nothing put on, the next look still works
        looks::simRefuseAsks = 1000; before = looks::simDresses; asks0 = looks::simAsks; n = g_notes.size();
        wardrobe::testPedLook(q, 0); frames(400);
        CHECK(looks::simDresses == before && looks::simAsks - asks0 == 3 && notedSince("didn't go on: the game wouldn't load it", n),
              "files the game won't load: 3 asks a second apart, then it says so (%d asks)", looks::simAsks - asks0);
        looks::simRefuseAsks = 0; n = g_notes.size();
        wardrobe::testPedLook(q, 0); frames(300);
        CHECK(onPed(0x7E000000u) == 1 && notedSince("is in look 0", n), "and the next look still goes on (no switch-off for the session)");
        // files that come in at once: one dress call, no waiting for the first try
        { const int a0 = looks::simAsks, c0 = looks::simDressCalls;
          looks::simLoadSeconds = 0;
          wardrobe::testPedLook(q, 1); frames(300);
          CHECK(onPed(0x7E000001u) == 1 && looks::simDressCalls - c0 == 1, "files in at once: on with one dress call, not after 0.75 s (%d ask, %d call)",
                looks::simAsks - a0, looks::simDressCalls - c0);
          looks::simLoadSeconds = 0.3; }

        // the menu: NPC Inspector > Clothing > Character Looks, on the inspector's ped
        npc::select(q);
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("NPC Inspector") && open("Clothing") && selectRow("Character Looks", 60), "NPC Inspector > Clothing > Character Looks");
        tap(VK_RETURN); frames(5);
        { const bool l0 = selectRow("Look 0", 40), l2 = selectRow("Look 2", 40), next = selectRow("Next Look", 40), none = !selectRow("Look 3", 20);
          CHECK(l0 && l2 && next && none, "the page lists the model's three looks and Next Look (Look 0 %d, Look 2 %d, Next Look %d, no Look 3 %d)", l0, l2, next, none); }
        before = looks::simDresses; n = g_notes.size();
        CHECK(selectRow("Look 2", 40), "Look 2"); tap(VK_RETURN); frames(400);
        CHECK(looks::simDresses == before + 1 && dressed == mandy && onPed(0x7E000002u) == 1 && notedSince("is in look 2", n), "selected: look 2 goes on the inspector's ped");
        n = g_notes.size();
        CHECK(selectRow("Next Look", 40), "Next Look"); tap(VK_RETURN); frames(400);
        CHECK(onPed(0x7E000000u) == 1 && wardrobe::testPedLastLook(q) == 0 && notedSince("is in look 0", n), "Next Look after the last one: look 0 again");
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);

        // become Mandy in Peds: the model changer says she has looks, and the Wardrobe's page dresses you
        for (auto& m : models::list(models::PEDS)) if (m.name == "cs_mandy") m.state = 1;
        g_pedOk.insert(mkey("cs_mandy"));
        const uint64_t was = g_playerPed;
        n = g_notes.size();
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Player") && open("Model Changer") && open("Choose a Model") && open("Story Characters") && open("Cs Mandy"),
              "Player > Model Changer > Choose a Model > Story Characters > Cs Mandy");
        frames(900);
        CHECK(g_playerPed != was && W[g_playerPed].model == mkey("cs_mandy") && notedSince("You are now Cs Mandy: 3 looks in Wardrobe > Character Looks", n),
              "became Mandy: the model changer says where her 3 looks are");
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Player") && open("Wardrobe") && open("Character Looks") && selectRow("Look 1", 40), "Wardrobe > Character Looks, on you");
        before = looks::simDresses; n = g_notes.size();
        tap(VK_RETURN); frames(400);
        CHECK(looks::simDresses == before + 1 && dressed == g_playerPed && onPed(0x7E000001u) == 1 && notedSince("is in look 1", n), "look 1 on you, as Mandy");
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);
        bool back = false;
        jobs::post("restore", [&back] { back = game::restoreOriginal(); });
        frames(900);
        CHECK(back && g_playerPed == was, "back to your own character");
        W[mandy].deleted = true; W[beach].deleted = true;
        looks::simOn = false; looks::simDress = nullptr; looks::simLooks.clear();
        metaped::simOn = false; metaped::simLook.clear(); metaped::simDefs.clear();
    }

    printf("== A story model's own body (bodyuppers / bodylowers), and its own clothes put back as its look\n");
    {
        auto onPed = [](uint64_t item) { return (int)std::count(metaped::simDefs.begin(), metaped::simDefs.end(), item); };
        auto put = [](uint32_t cat, uint32_t item) { metaped::simLook.push_back(cat); metaped::simDefs.push_back(item); };
        uint64_t dressed = 0;
        looks::simDress = [&](const Ped& p, int i) {  // as above: a look replaces the clothes with its own dress and shoes
            dressed = p.a;
            for (size_t k = metaped::simLook.size(); k-- > 0;)
                if (metaped::simLook[k] == joaat("dress") || metaped::simLook[k] == joaat("shoes")) {
                    metaped::simLook.erase(metaped::simLook.begin() + k); metaped::simDefs.erase(metaped::simDefs.begin() + k); }
            metaped::simLook.push_back(joaat("dress")); metaped::simDefs.push_back(0x7E000000u + uint32_t(i));
            metaped::simLook.push_back(joaat("shoes")); metaped::simDefs.push_back(0x7E000100u + uint32_t(i));
        };
        metaped::simOn = true; metaped::simDress = nullptr; metaped::simRequests.clear(); metaped::simLoadRequests = 3;
        looks::simOn = true; looks::simLooks.clear(); looks::simLooks[mkey("cs_vicki")] = 3; looks::simLoadSeconds = 0.3; looks::simRefuseAsks = 0; looks::simRefusals = 0;
        const uint32_t skinUp = 0x5B000001u, skinLow = 0x5B000002u, tone = 0x5B000003u, unknownPart = 0x5B000004u;
        for (uint32_t i = 0; i < 3; ++i) for (uint32_t it : {0x7E000000u + i, 0x7E000100u + i}) { metaped::simKeyless.insert(it); metaped::simNoKey.insert(it); }
        for (uint32_t it : {skinUp, skinLow, tone, unknownPart}) { metaped::simKeyless.insert(it); metaped::simNoKey.insert(it); }
        const uint64_t mandy = newEnt(0, mkey("cs_vicki"), 31.f, 20.f, 5.f, 0.f);
        Ped q; q.a = mandy; q.b = 0xBEEF;
        // her body, skin tone and a part in a category no table names; in look 1 (a dress and shoes the game keeps no key for)
        metaped::simLook.clear(); metaped::simDefs.clear();
        put(joaat("heads"), 0); put(joaat("bodyuppers"), skinUp); put(joaat("bodylowers"), skinLow); put(joaat("skintone"), tone);
        put(0x3D021A99u, unknownPart); put(joaat("dress"), 0x7E000001u); put(joaat("shoes"), 0x7E000101u);
        size_t n = g_notes.size();
        wardrobe::testPedStrip(q); frames(400);
        CHECK(!onPed(0x7E000001u) && !onPed(0x7E000101u) && onPed(skinUp) && onPed(skinLow) && onPed(tone) && onPed(unknownPart) && notedSince("2 pieces off", n),
              "Take Off Everything on a story model: bodyuppers + bodylowers are its body, so the dress and shoes come off and the body stays (%s)",
              metaped::list(metaped::simLook).c_str());
        CHECK(wardrobe::testPedState(q, 0) == 2, "its own look saved as its 2 pieces of clothing, not its skin or the part Kerosene can't name (%d)", wardrobe::testPedState(q, 0));
        // Put Clothes Back: no key for them and its look not known yet: nothing is touched, it says what to do
        n = g_notes.size();
        wardrobe::testPedRestore(q); frames(300);
        CHECK(!onPed(0x7E000001u) && onPed(skinUp) && notedSince("can't be put back piece by piece", n), "Put Clothes Back, its look not known: left as it is, told to pick its look");
        // a look worn once is known by its pieces: look 1 is hers, so Put Clothes Back puts look 1 on
        double t = g_simTime;
        wardrobe::testPedLook(q, 1); frames(300);
        CHECK(loggedSince("own look was look 1", t) == 1, "putting look 1 on shows it's the look she wore");
        wardrobe::testPedLook(q, 2); frames(300);
        n = g_notes.size();
        wardrobe::testPedRestore(q); frames(400);
        CHECK(onPed(0x7E000001u) == 1 && onPed(0x7E000101u) == 1 && !onPed(0x7E000002u) && onPed(skinUp) && notedSince("is back in its own clothes (look 1)", n),
              "Put Clothes Back: back in look 1, her own (%s)", metaped::list(metaped::simLook).c_str());
        // Stay Undressed on her: clothes that come back come off, the body stays
        wardrobe::testPedKeep(q, true); frames(400);
        put(joaat("shoes"), 0x7E000101u);
        frames(60);
        CHECK(!onPed(0x7E000101u) && onPed(skinUp) && onPed(skinLow) && onPed(tone), "Stay Undressed on her: the shoes the game put back came off, her body stays");
        wardrobe::testPedKeep(q, false);
        W[mandy].deleted = true;
        metaped::simKeyless.clear(); metaped::simNoKey.clear();
        looks::simOn = false; looks::simDress = nullptr; looks::simLooks.clear();
        metaped::simOn = false; metaped::simLook.clear(); metaped::simDefs.clear();
    }

    printf("== Outfits saved and loaded 1:1 (0.10.0)\n");
    {
        auto onPed = [](uint64_t item) { return (int)std::count(metaped::simDefs.begin(), metaped::simDefs.end(), item); };
        auto put = [](const char* cat, uint32_t item) { metaped::simLook.push_back(joaat(cat)); metaped::simDefs.push_back(item); };
        auto drop = [](uint32_t item) { for (size_t k = metaped::simDefs.size(); k-- > 0;) if (metaped::simDefs[k] == item) { metaped::simDefs.erase(metaped::simDefs.begin() + k); metaped::simLook.erase(metaped::simLook.begin() + k); } };
        auto equips = [](uint64_t ped, double t) { int k = 0; for (auto& c : g_calls) k += c.t >= t && c.name == "_0x33E80177B03DA5B6" && !c.cells.empty() && c.cells[0] == ped; return k; };
        metaped::simOn = true; metaped::simDress = nullptr; metaped::simRequests.clear(); metaped::simLoadRequests = 3;
        metaped::simNoKey.clear(); metaped::simKeyless.clear(); metaped::simGender = 1;
        const uint32_t jacket = 0x5A5B0001u, pants = 0x5A5B0002u, shoes = 0x5A5B0003u, hair = 0x5A5B0004u;
        const uint32_t hat = simcat::pick("Hats & Caps", 3), hairdo = simcat::pick("Hairstyles", 2);
        g_pieceCat[jacket] = joaat("jackets"); g_pieceCat[pants] = joaat("pants"); g_pieceCat[shoes] = joaat("shoes"); g_pieceCat[hair] = joaat("hair");
        g_pieceCat[hat] = joaat("hats"); g_pieceCat[hairdo] = joaat("hair");
        // a ped of a model in the lists: its name as the menu shows it has spaces ("A M M Aa Bigshot ...")
        const uint64_t bp = newEnt(0, mkey("a_m_m_aa_bigshot_beachpop_mixed_high_00"), 41.f, 20.f, 5.f, 0.f);
        Ped q; q.a = bp; q.b = 0xBEEF;
        metaped::simLook.clear(); metaped::simDefs.clear();
        put("heads", 0); put("basetops", 0); put("basebottoms", 0); put("jackets", jacket); put("pants", pants); put("shoes", shoes); put("hair", hair);
        const bool saved = wardrobe::testPedSaveOutfit(q, 1);
        std::string file; { FILE* f = fopen((g_root + "mods/Kerosene/outfits.ini").c_str(), "r"); char line[4096]; while (f && fgets(line, sizeof line, f)) file += line; if (f) fclose(f); }
        CHECK(saved && !wardrobe::testPedOutfitValue(q, 1).empty() && file.find("slot.1=a_m_m_aa_bigshot_beachpop_mixed_high_00|") != std::string::npos,
              "saved for a model whose shown name has spaces, and it's in outfits.ini as slot 1 with the model's own name (it used to be dropped)");
        // changed since: the pants off, a hat on, another hairstyle in place of its hair
        drop(pants); put("hats", hat); drop(hair); put("hair", hairdo);
        double t = g_simTime; size_t n = g_notes.size();
        wardrobe::testPedWearOutfit(q, 1); frames(900);
        CHECK(onPed(jacket) == 1 && onPed(pants) == 1 && onPed(shoes) == 1 && onPed(hair) == 1 && !onPed(hat) && !onPed(hairdo) && notedSince("is wearing outfit 1", n),
              "Wear Outfit 1: exactly as saved: the pants back, the hat off, its own hair back and the new hairstyle gone (%s)", metaped::list(metaped::simLook).c_str());
        CHECK(equips(bp, t) == 2, "only the missing pieces go on (the pants and the hair: %d equips), nothing taken off and put on again", equips(bp, t));
        // 0.11.0, 1:1: pieces put on since (a necklace, a watch) come off and nothing else moves; a piece of a category
        // Kerosene doesn't know (it can be part of the body) is left alone and reported, not taken off
        g_pieceCat[0x5A5B0010u] = joaat("necklaces"); g_pieceCat[0x5A5B0011u] = joaat("watches");
        put("necklaces", 0x5A5B0010u); put("watches", 0x5A5B0011u);
        n = g_notes.size();
        wardrobe::testPedWearOutfit(q, 1); frames(900);
        CHECK(!onPed(0x5A5B0010u) && !onPed(0x5A5B0011u) && onPed(jacket) == 1 && onPed(pants) == 1 && onPed(hair) == 1 && notedSince("exactly as saved", n),
              "1:1: the necklace and watch put on since are off again, everything else as saved (%s)", metaped::list(metaped::simLook).c_str());
        put("skinfx", 0x5A5B0012u);
        n = g_notes.size();
        wardrobe::testPedWearOutfit(q, 1); frames(900);
        CHECK(onPed(0x5A5B0012u) == 1 && notedSince("except 1 piece", n), "1:1: a piece of an unknown category is left on (it can be the body) and reported");
        drop(0x5A5B0012u);
        {   // TheAngryPenguin's report (0.12.0): a piece the game put on this ped from outside the catalog (a kit piece) whose
            // record holds no key: saved with the outfit and put back when it's worn, not kept "only if still on"
            uint32_t kpack = 0;
            const uint32_t kitp = wardrobe::testExtraPick(2, 1, &kpack);
            g_pieceCat[kitp] = joaat("neckwear");
            metaped::simKeyless.insert(kitp);
            put("neckwear", kitp);
            const bool kitSaved = wardrobe::testPedSaveOutfit(q, 1);
            drop(kitp);
            n = g_notes.size();
            wardrobe::testPedWearOutfit(q, 1); frames(900);
            CHECK(kitp && kitSaved && onPed(kitp) == 1 && onPed(jacket) == 1 && notedSince("exactly as saved", n),
                  "a keyless kit piece the game put on: saved, and Wear Outfit puts it back 1:1 (%s; %s)", metaped::list(metaped::simLook).c_str(),
                  wardrobe::testPedOutfitValue(q, 1).c_str());
            drop(kitp);
            metaped::simKeyless.erase(kitp);
            wardrobe::testPedSaveOutfit(q, 1);
        }
        // more slots: 15 at first, Add More Slots adds 5 (and Saved NPCs 10)
        CHECK(wardrobe::testSlotCount("slots") == 15 && wardrobe::testSlotCount("jason") == 15, "15 outfit slots at first, for any model and for Jason");
        wardrobe::testAddSlots("slots"); frames(1); wardrobe::testAddSlots("jason"); frames(1); wardrobe::testAddSlots("jason"); frames(1);
        CHECK(wardrobe::testSlotCount("slots") == 20 && wardrobe::testSlotCount("jason") == 25 && wardrobe::testSlotCount("lucia") == 15,
              "Add More Slots: 5 more each time, per list (any model 20, Jason 25, Lucia still 15)");
        const int npc0 = wardrobe::savedNpcSlots();
        wardrobe::addSavedNpcSlots();
        CHECK(npc0 == 20 && wardrobe::savedNpcSlots() == 30, "Saved NPCs: 20 at first, Add More Slots adds 10 (%d -> %d)", npc0, wardrobe::savedNpcSlots());
        {   // 0.12.0: saved_npcs.ini is read once for a whole page of slots, not once (or three times) per slot
            bool ok = false, done = false; std::string what;
            jobs::post("save npc", [&] { ok = wardrobe::saveNpc(q, 2, &what); done = true; });
            for (int i = 0; i < 1800 && !done; ++i) frame();
            frames(90);  // past the second the file is kept for
            const int r0 = wardrobe::testSavedNpcReads();
            int used = 0; std::string summary;
            for (int i = 1; i <= wardrobe::savedNpcSlots(); ++i)
                if (wardrobe::savedNpcModel(i)) { ++used; summary = wardrobe::savedNpcLabel(i) + "; " + wardrobe::savedNpcSummary(i); }
            const int reads = wardrobe::testSavedNpcReads() - r0;
            CHECK(done && ok && used == 1 && wardrobe::savedNpcModel(2) && reads == 1,
                  "Saved NPCs: a page of %d slots reads saved_npcs.ini once (%d reads; %s)", wardrobe::savedNpcSlots(), reads, summary.c_str());
            const bool cleared = wardrobe::clearSavedNpc(2);
            CHECK(cleared && !wardrobe::savedNpcModel(2), "Saved NPCs: a slot emptied reads as empty at once (the kept file is read again)");
        }
        // a story model: its own clothes have no key, so the outfit is its look plus what was put on it
        looks::simOn = true; looks::simLooks[mkey("cs_vicki")] = 3; looks::simLoadSeconds = 0.3; looks::simRefuseAsks = 0; looks::simRefusals = 0;
        looks::simDress = [&](const Ped&, int i) {  // a whole look: every piece of clothing replaced (body, head and hair stay)
            for (size_t k = metaped::simLook.size(); k-- > 0;)
                if (metaped::simDefs[k] && metaped::simLook[k] != joaat("hair") && metaped::simLook[k] != joaat("bodyuppers") &&
                    metaped::simLook[k] != joaat("bodylowers")) { metaped::simLook.erase(metaped::simLook.begin() + k); metaped::simDefs.erase(metaped::simDefs.begin() + k); }
            put("dress", 0x7E000000u + uint32_t(i)); put("shoes", 0x7E000100u + uint32_t(i));
        };
        for (uint32_t i = 0; i < 3; ++i) for (uint32_t it : {0x7E000000u + i, 0x7E000100u + i}) { metaped::simKeyless.insert(it); metaped::simNoKey.insert(it); }
        const uint64_t vk = newEnt(0, mkey("cs_vicki"), 43.f, 20.f, 5.f, 0.f);
        Ped v; v.a = vk; v.b = 0xBEEF;
        metaped::simLook.clear(); metaped::simDefs.clear();
        put("heads", 0); put("bodyuppers", 0x5B100001u); put("bodylowers", 0x5B100002u); put("dress", 0x7E000000u); put("shoes", 0x7E000100u);
        metaped::simKeyless.insert(0x5B100001u); metaped::simKeyless.insert(0x5B100002u);
        wardrobe::testPedLook(v, 1); frames(400);
        wardrobe::testPedWear(v, hat); frames(500);
        const bool lookSaved = wardrobe::testPedSaveOutfit(v, 2);
        const std::string val = wardrobe::testPedOutfitValue(v, 2);
        CHECK(lookSaved && val.rfind("cs_vicki|look:1,", 0) == 0 && onPed(hat) == 1,
              "Vicki in look 1 with a hat: saved as look 1 and the hat (%s)", val.c_str());
        wardrobe::testPedLook(v, 2); frames(400);
        drop(hat);
        n = g_notes.size();
        wardrobe::testPedWearOutfit(v, 2); frames(1200);
        CHECK(onPed(0x7E000001u) == 1 && onPed(0x7E000101u) == 1 && onPed(hat) == 1 && !onPed(0x7E000002u) && onPed(0x5B100001u) && notedSince("is wearing outfit 2", n),
              "Wear Outfit 2: look 1 again, the hat back, look 2 gone, her body untouched (%s)", metaped::list(metaped::simLook).c_str());
        // her own clothes, in a look Kerosene hasn't seen: they can't be saved, and it says what to do
        const uint64_t vk2 = newEnt(0, mkey("cs_vicki"), 45.f, 20.f, 5.f, 0.f);
        Ped v2; v2.a = vk2; v2.b = 0xBEEF;
        metaped::simLook.clear(); metaped::simDefs.clear();
        put("heads", 0); put("bodyuppers", 0x5B100001u); put("bodylowers", 0x5B100002u); put("dress", 0x5C000001u);
        metaped::simKeyless.insert(0x5C000001u); metaped::simNoKey.insert(0x5C000001u);
        CHECK(!wardrobe::testPedSaveOutfit(v2, 3) && wardrobe::testPedOutfitValue(v2, 3).empty(), "her own clothes in a look not seen yet: not saved (no outfit that can't be put back)");
        // every slot is for any model: Vicki's outfit (slot 2) on the beach ped swaps it for Vicki where it stands
        W[vk].deleted = true; W[vk2].deleted = true;
        g_pedOk.insert(mkey("cs_vicki")); g_pedOk.insert(mkey("a_m_m_aa_bigshot_beachpop_mixed_high_00"));
        metaped::simLook.clear(); metaped::simDefs.clear();
        put("heads", 0); put("basetops", 0); put("basebottoms", 0); put("jackets", jacket); put("pants", pants);
        const uint64_t idBefore = g_nextId;
        n = g_notes.size();
        wardrobe::testPedWearOutfit(q, 2); frames(1500);
        uint64_t swapped = 0;
        for (auto& [id, e] : W) if (id >= idBefore && !e.deleted && e.kind == 0 && e.model == mkey("cs_vicki")) swapped = id;
        CHECK(swapped && W[bp].deleted && onPed(0x7E000001u) == 1 && onPed(hat) == 1 && !onPed(jacket) && notedSince("is wearing outfit 2", n),
              "Vicki's outfit on the beach ped: swapped for a Vicki where it stood, in look 1 with the hat (%s)", metaped::list(metaped::simLook).c_str());
        // and on you, from the Wardrobe as a model: you become the beach model in outfit 1
        const uint64_t meBefore = g_playerPed;
        n = g_notes.size();
        wardrobe::testSelfWearOutfit(1); frames(1500);
        CHECK(g_playerPed != meBefore && W[g_playerPed].model == mkey("a_m_m_aa_bigshot_beachpop_mixed_high_00") && onPed(jacket) == 1 && onPed(pants) == 1 &&
              onPed(shoes) == 1 && notedSince("is wearing outfit 1", n), "outfit 1 on you: you become the beach model, in its outfit (%s)", metaped::list(metaped::simLook).c_str());
        // an outfit filed per model by an earlier 0.10.0 build moves into a free slot when an Outfits page opens
        { FILE* f = fopen((g_root + "mods/Kerosene/outfits.ini").c_str(), "a"); fprintf(f, "model.cs_vicki_4=look:2\n"); fclose(f); }
        // the page lists every slot whatever the ped is, and the save page every slot too
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        { const bool page = open("Player") && open("Wardrobe") && open("Outfits");
          const bool o1 = selectRow("Outfit 1", 60), o2 = selectRow("Outfit 2", 60), o10 = selectRow("Outfit 10", 60), save = selectRow("Save Current As...", 60);
          CHECK(page && o1 && o2 && o10 && save, "Wardrobe > Outfits (as the beach model) lists all ten slots, Vicki's too, and Save Current As... (%d %d %d %d %d)", page, o1, o2, o10, save); }
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);
        { std::string f2; FILE* f = fopen((g_root + "mods/Kerosene/outfits.ini").c_str(), "r"); char line[4096]; while (f && fgets(line, sizeof line, f)) f2 += line; if (f) fclose(f);
          CHECK(f2.find("model.cs_vicki_4") == std::string::npos && f2.find("=cs_vicki|look:2") != std::string::npos, "an old per-model outfit was moved into a free slot"); }
        { bool back = false;
          jobs::post("restore", [&back] { back = game::restoreOriginal(); });
          frames(900);
          CHECK(back && g_playerPed == meBefore, "back to your own character"); }
        // Jason's Wardrobe > Outfits lists the outfits of any model too (becoming that model)
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        { const bool page = open("Player") && open("Wardrobe") && open("Outfits");
          int steps = -1;  // how far down the first other-model outfit is: it must be on the first screen
          for (int k = 0; k < 12 && steps < 0; ++k) { if (selectRow("Cs Vicki: Outfit 2", 1)) steps = k; }
          for (int k = 0; k < 20; ++k) tap(VK_UP);
          CHECK(page && steps >= 0 && steps <= 9 && selectRow("A M M Aa Bigshot", 40) && selectRow("Save Current As...", 40),
                "your own Wardrobe > Outfits lists the other models' outfits by name near the top (Cs Vicki's %d rows down), saving on its own page", steps); }
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);
        W[swapped].deleted = true;
        metaped::simKeyless.clear(); metaped::simNoKey.clear();
        looks::simOn = false; looks::simDress = nullptr; looks::simLooks.clear();
        metaped::simOn = false; metaped::simLook.clear(); metaped::simDefs.clear();
    }

    printf("== Wardrobe: the whole catalog by default\n");
    {
        for (int i = 0; i < 4; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Player") && open("Wardrobe") && selectRow("Wardrobe Items Only", 80), "Wardrobe > Wardrobe Items Only");
        std::string state;  // the value drawn on the selected row's line
        { std::string tmp = g_root + "_probe.txt"; g_drawOut = fopen(tmp.c_str(), "w"); frame(); fclose(g_drawOut); g_drawOut = nullptr;
          FILE* f = fopen(tmp.c_str(), "r"); char line[2048]; float rowY = -1; std::vector<std::pair<float, std::string>> texts;
          while (fgets(line, sizeof line, f)) {
              float x, y, sz; unsigned col; int al; char txt[1024] = {0};
              if (sscanf(line, "T %f %f %f %x %d %1023[^\n]", &x, &y, &sz, &col, &al, txt) != 6) continue;
              texts.push_back({y, txt});
              if (std::string(txt).rfind("Wardrobe Items Only", 0) == 0 && col == 0xFFFFFFFFu && al == 0) rowY = y;
          }
          fclose(f);
          for (auto& [y, t] : texts) if (std::fabs(y - rowY) < 0.008f && (t == "ON" || t == "OFF")) state = t; }
        CHECK(state == "OFF", "it's off when the game starts: every category lists the whole catalog, owned or not (%s)", state.c_str());
        for (int i = 0; i < 4; ++i) tap(VK_BACK);
        frames(3);
        // become a model in Peds: the Wardrobe is that model's page; back to your character: the story wardrobe again
        const uint64_t was = g_playerPed;
        bool became = false;
        g_pedOk.insert(mkey("a_m_y_beach_01"));
        jobs::post("become", [&became] { became = game::setPlayerModel(mkey("a_m_y_beach_01")); });
        frames(900);
        CHECK(became && g_playerPed != was, "became a_m_y_beach_01 through the model changer");
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Player") && open("Wardrobe") && selectRow("Outfits", 60) && selectRow("Put Clothes Back", 60) && !selectRow("Restore Story Outfit", 40),
              "the Wardrobe works on the model you became: its own look, Put Clothes Back, Outfits (no story outfit)");
        for (int i = 0; i < 4; ++i) tap(VK_BACK);
        frames(3);
        bool back = false;
        jobs::post("restore", [&back] { back = game::restoreOriginal(); });
        frames(900);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(back && g_playerPed == was && open("Player") && open("Wardrobe") && selectRow("Restore Story Outfit", 80), "back to your character: the story wardrobe again");
        for (int i = 0; i < 4; ++i) tap(VK_BACK);
        frames(3);
    }

    printf("== Animals: by class and habitat, and playing as one\n");
    {
        auto calls = [](const char* name, uint64_t ped, double t, const Call** last = nullptr) {
            int k = 0;
            for (auto& c : g_calls) if (c.t >= t && c.name == name && !c.cells.empty() && c.cells[0] == ped) { ++k; if (last) *last = &c; }
            return k; };
        for (int i = 0; i < 5; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Spawner") && open("Ped Spawner") && selectRow("Animals", 120), "Spawner > Ped Spawner > Animals");
        tap(VK_RETURN); frames(5);
        { bool all = true; std::string miss;
          for (const char* r : {"Mammals", "Birds", "Reptiles", "Fish", "Amphibians", "Crustaceans & Insects", "Land", "Water", "Sky", "All Animals", "Animal Controls"})
              if (!selectRow(r, 30)) { all = false; miss += std::string(r) + " "; }
          CHECK(all, "the Animals page: by class, by habitat, all of them, and the controls%s%s", miss.empty() ? "" : "; missing ", miss.c_str()); }
        CHECK(open("Mammals") && selectRow("Boxer (Female)", 300) && selectRow("Labrador Retriever", 300), "Mammals lists the dogs by name (Boxer (Female), Labrador Retriever)");
        tap(VK_BACK); frames(3);
        CHECK(open("Sky") && selectRow("Bald Eagle", 200) && !selectRow("Boxer", 120), "Sky: the birds, not the dogs");
        for (int i = 0; i < 6; ++i) tap(VK_BACK);
        frames(3);

        // playing as a dog: R attacks the ped in front of it, E barks at it, Space jumps (a hop when the game doesn't)
        const uint64_t was = g_playerPed;
        g_pedOk.insert(mkey("crm_dog_boxer_m_00")); g_pedOk.insert(mkey("crb_pelican_browneastern_m_00"));
        bool became = false;
        double t = g_simTime;
        jobs::post("become", [&became] { became = game::setPlayerModel(mkey("crm_dog_boxer_m_00")); if (became) animals::becameAnimal(game::me()); });
        frames(900);
        CHECK(became && animals::controlling() && loggedSince("animal: became crm_dog_boxer_m_00", t) == 1, "became a Boxer: Kerosene knows it's an animal (and logs its weapon)");
        Ent& dog = W[g_playerPed];
        dog.x += 60.f; dog.y += 60.f;  // away from the ambient peds: only the victim is near
        const uint64_t victim = newEnt(0, mkey("a_m_y_beach_01"), dog.x - std::sin(dog.h) * 1.5f, dog.y + std::cos(dog.h) * 1.5f, dog.z, 0.f);
        t = g_simTime;
        tap('R'); frames(5);
        const Call* d = nullptr;
        CHECK(calls("TASK_COMBAT_ANIMAL_CHARGE_PED", g_playerPed, t) == 1 && calls("APPLY_DAMAGE_TO_PED", victim, t, &d) == 1 && d && d->cells[2] == 45 &&
              calls("APPLY_FORCE_TO_ENTITY", victim, t) == 1 && calls("SET_ENTITY_VELOCITY", g_playerPed, t) == 0,
              "R, a ped 1.5 m in front: the dog bites where it stands (45 damage, the ped knocked back), no pounce");
        frames(60);
        CHECK(calls("CLEAR_PED_TASKS", g_playerPed, t) == 1, "the attack task is ended after 0.7 s: control back, no running after the ped");
        // the AI starts chasing after the bite: cut short
        t = g_simTime;
        frames(10); tap('R'); frames(3);
        dog.x += 1.5f; frames(2);
        CHECK(calls("CLEAR_PED_TASKS", g_playerPed, t) == 1 && loggedSince("started chasing", t) == 1 && g_simTime - t < 0.4,
              "a bite that turns into a chase (moved 1.5 m) is ended at once");
        dog.x -= 1.5f;  // back, away from the ambient peds
        frames(60);
        // only the victim near the dog (a bodyguard from earlier follows the player around)
        for (auto& [id, e] : W)
            if (id != g_playerPed && id != victim && e.kind == 0 && !e.deleted && std::hypot(e.x - dog.x, e.y - dog.y) < 30.f) e.deleted = true;
        // 4.5 m away: a pounce at it, and the bite when it lands
        W[victim].x = dog.x - std::sin(dog.h) * 4.5f; W[victim].y = dog.y + std::cos(dog.h) * 4.5f;
        g_simCarry = true;
        t = g_simTime;
        tap('R'); frames(1);
        const Call* v = nullptr;
        const int leaps = calls("SET_ENTITY_VELOCITY", g_playerPed, t, &v);
        const float vz = v ? fcell(v->cells[3]) : 0.f, vxy = v ? std::hypot(fcell(v->cells[2]), fcell(v->cells[2], 1)) : 0.f;
        frames(40);
        CHECK(leaps == 3 && vz > 2.5f && vxy > 3.f && calls("APPLY_DAMAGE_TO_PED", victim, t) == 1 && calls("TASK_COMBAT_ANIMAL_CHARGE_PED", g_playerPed, t) == 1 &&
              loggedSince("(pounce)", t) == 1,
              "R, a ped 4.5 m away: the dog pounces at it (3 frames, %.1f m/s across, %.1f up) and bites when it lands", vxy, vz);
        g_simCarry = false; g_simVx = g_simVy = g_simVz = 0.f;
        frames(60);
        // too far: a snap at the air, nothing runs
        W[victim].x = dog.x - std::sin(dog.h) * 12.f; W[victim].y = dog.y + std::cos(dog.h) * 12.f;
        t = g_simTime;
        tap('R'); frames(30);
        CHECK(calls("TASK_COMBAT_ANIMAL_CHARGE_PED", g_playerPed, t) == 0 && calls("SET_ENTITY_VELOCITY", g_playerPed, t) == 0 &&
              loggedSince("nobody within", t) == 1, "R with nobody near: a snap at the air, the dog doesn't run off");
        W[victim].x = dog.x - std::sin(dog.h) * 2.f; W[victim].y = dog.y + std::cos(dog.h) * 2.f;
        t = g_simTime;
        tap('E'); frames(5);
        const Call* b = nullptr;
        CHECK(calls("TASK_BARK", g_playerPed, t, &b) == 1 && b && b->cells[2] == victim, "E: it barks at that ped");
        frames(80);
        CHECK(calls("CLEAR_PED_TASKS", g_playerPed, t) == 1, "and the bark task ends after 1.2 s (it doesn't walk on)");
        // moving on its own, no key held: its tasks cleared, then cleared at once; with W held it's left alone
        CHECK(calls("SET_BLOCKING_OF_NON_TEMPORARY_EVENTS", g_playerPed, 0) >= 1, "its own reactions are blocked, as for a player");
        frames(60);
        g_simGait = 2; g_simGaitSpeed = 4.f; g_simDirX = 0.f; g_simDirY = 1.f;
        t = g_simTime;
        frames(10);
        const int soft = calls("CLEAR_PED_TASKS", g_playerPed, t), hard = calls("CLEAR_PED_TASKS_IMMEDIATELY", g_playerPed, t);
        frames(60);
        CHECK(soft == 1 && hard == 0 && calls("CLEAR_PED_TASKS_IMMEDIATELY", g_playerPed, t) >= 1 && loggedSince("moved on its own", t) == 1 &&
              loggedSince("kept moving", t) == 1,
              "the dog walking off by itself with no key held: its tasks cleared at once, then cleared outright 0.6 s later (logged once each)");
        t = g_simTime;
        hold('W', 1.5);
        CHECK(calls("CLEAR_PED_TASKS", g_playerPed, t) == 0 && calls("CLEAR_PED_TASKS_IMMEDIATELY", g_playerPed, t) == 0, "W held: you're moving it, left alone");
        g_simGait = 0; g_simGaitSpeed = 0.f; g_simVx = g_simVy = 0.f;
        frames(30);
        t = g_simTime;
        tap(VK_SPACE); frames(30);
        int up = 0; for (auto& c : g_calls) up += c.t >= t && c.name == "SET_ENTITY_VELOCITY" && !c.cells.empty() && c.cells[0] == g_playerPed;
        CHECK(calls("TASK_JUMP", g_playerPed, t) == 1 && up == 3 && loggedSince("a hop instead", t) == 1, "Space: TASK_JUMP, and a hop when the game doesn't jump it (%d frames)", up);
        t = g_simTime;
        tap(VK_F7); frames(5); tap('R'); frames(5); tap(VK_BACK); tap(VK_BACK); frames(5);
        CHECK(calls("TASK_COMBAT_ANIMAL_CHARGE_PED", g_playerPed, t) == 0, "not with the menu open");
        // a pelican: Space takes off (here the game doesn't lift it, and Kerosene says so)
        jobs::post("restore", [] { game::restoreOriginal(); }); frames(600);
        became = false;
        jobs::post("become", [&became] { became = game::setPlayerModel(mkey("crb_pelican_browneastern_m_00")); if (became) animals::becameAnimal(game::me()); });
        frames(900);
        size_t n = g_notes.size(); t = g_simTime;
        tap(VK_SPACE); frames(150);
        CHECK(became && calls("TASK_FLY_TO_COORD", g_playerPed, t) >= 2 && calls("TASK_JUMP", g_playerPed, t) == 0 && notedSince("won't fly this bird", n),
              "a pelican: Space takes off (flies toward the camera), and when the game keeps it on the ground it says so");
        // back to yourself: the keys are the game's again
        jobs::post("restore", [] { game::restoreOriginal(); }); frames(600);
        t = g_simTime;
        tap('R'); frames(5);
        CHECK(g_playerPed == was && !animals::controlling() && calls("TASK_COMBAT_ANIMAL_CHARGE_PED", g_playerPed, t) == 0, "yourself again: R does nothing of Kerosene's");
        W[victim].deleted = true;
    }
    {
        // A peds.txt from 0.9.2 (94 animals under one "Animals" heading) left in the data folder by an update that only
        // copied Kerosene.asi: the built-in 304 by class and habitat take the old animals' place.
        const std::string p = g_root + "mods/Kerosene/peds.txt";
        std::string cur;
        { FILE* f = fopen(p.c_str(), "rb"); char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f))) cur.append(b, n); fclose(f); }
        FILE* f = fopen(p.c_str(), "w");
        fputs("Police & Law|csb_cop_01\nAnimals|a_c_boar_01\nAnimals|a_c_shark_01\nAnimals|my_own_animal\n", f);
        fclose(f);
        models::load();
        size_t animals = 0, flat = 0, police = 0;
        for (const models::Model& m : models::list(models::PEDS)) {
            if (m.category.rfind("Animals/", 0) == 0) ++animals;
            if (m.category == "Animals") ++flat;
            if (m.category == "Police & Law") ++police;
        }
        CHECK(animals == 304 && flat == 0 && police == 1,
              "an old peds.txt (one Animals heading): its animals give way to the built-in 304, its other lines stay");
        frames(2);
        f = fopen(p.c_str(), "wb"); fwrite(cur.data(), 1, cur.size(), f); fclose(f);
        models::load();
        animals = 0;
        for (const models::Model& m : models::list(models::PEDS)) animals += m.category.rfind("Animals/", 0) == 0;
        CHECK(animals == 304 && models::list(models::PEDS).size() == 2540, "the shipped peds.txt is read as it is");
        frames(30);
    }

    printf("== No Ragdoll (pull request #16): held every frame, high-fall recovery\n");
    {
        g_playerVeh = 0; g_playerPed = PLAYER; g_simInAir = false;
        Ent& me = W[PLAYER]; me.x = 100.f; me.y = 200.f; me.z = 30.f;
        // calls of one native on one ped since t (bodyguards use the ragdoll natives too)
        auto on = [](const char* name, uint64_t ped, double t, const Call** last = nullptr) {
            int k = 0;
            for (auto& c : g_calls) if (c.t >= t && c.name == name && !c.cells.empty() && c.cells[0] == ped) { ++k; if (last) *last = &c; }
            return k; };
        auto fall = [&](float from, float to, float step) {  // in the air from `from` down to `to`, then landed
            me.z = from; g_simInAir = true;
            for (float z = from; z > to; z -= step) { me.z = z; frame(); }
            me.z = to; g_simInAir = false; };
        for (int i = 0; i < 4; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Player") && open("Health & Abilities") && selectRow("No Ragdoll", 60), "Player > Health & Abilities > No Ragdoll");
        double t = g_simTime; tap(VK_RETURN); frames(30);
        const Call* f = nullptr; const int holds = on("SET_RAGDOLL_BLOCKING_FLAGS", PLAYER, t, &f);
        CHECK(holds >= 30 && f && f->cells.size() == 3 && f->cells[2] == 0x3EFFF && on("SET_PED_CAN_RAGDOLL", PLAYER, t) >= 30 &&
              on("SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT", PLAYER, t) >= 30,
              "on: held every frame (%d in 30 frames), every cause but dead peds blocked (0x%llX)", holds, f ? (unsigned long long)f->cells.back() : 0ull);
        t = g_simTime; fall(31.f, 30.f, 0.2f); frames(20);
        CHECK(on("CLEAR_PED_TASKS_IMMEDIATELY", PLAYER, t) == 0, "a 1 m drop is left alone");
        me.z = 60.f; frames(2); t = g_simTime; fall(60.f, 30.f, 0.5f); double land = g_simTime; frames(30);
        const Call* c = nullptr; const Call* v = nullptr;
        const int stood = on("CLEAR_PED_TASKS_IMMEDIATELY", PLAYER, t, &c); on("SET_ENTITY_VELOCITY", PLAYER, t, &v);
        CHECK(stood == 1 && c && c->t - land > 0.09 && c->t - land < 0.2 && v && v->t == c->t,
              "a 30 m fall: stood up once, %.2f s after landing, velocity zeroed", c ? c->t - land : -1.0);
        me.z = 60.f; frames(30); t = g_simTime; g_simInAir = true;
        for (int i = 0; i < 20; ++i) { me.z = 60.f - i * 0.5f; frame(); }
        const double stall = g_simTime; frames(40); g_simInAir = false; frames(10);
        c = nullptr; const int ledge = on("CLEAR_PED_TASKS_IMMEDIATELY", PLAYER, t, &c);
        CHECK(ledge == 1 && c && c->t - stall > 0.24 && c->t - stall < 0.4,
              "still in the air on a ledge after a 10 m drop: stood up once, %.2f s after it stopped", c ? c->t - stall : -1.0);
        me.z = 30.f; frames(5);
        // a teleport from 300 m down to the street while in the air is a move, not a fall
        t = g_simTime; g_simInAir = true; me.z = 300.f; frames(10); me.z = 31.f; frame(); fall(31.f, 30.f, 0.2f); frames(30);
        CHECK(on("CLEAR_PED_TASKS_IMMEDIATELY", PLAYER, t) == 0, "a teleport down from 300 m isn't taken for a fall");
        // switching character: the ped left behind gets its ragdoll back, the new one is held
        const uint64_t other = newEnt(0, W[PLAYER].model, 104.f, 200.f, 30.f, 0.f);
        t = g_simTime; g_playerPed = other; frames(5);
        const Call* r = nullptr; on("SET_PED_CAN_RAGDOLL", PLAYER, t, &r);  // Kerosene sees the switch on the next frame
        CHECK(r && r->cells.back() == 1 && on("CLEAR_RAGDOLL_BLOCKING_FLAGS", PLAYER, t) == 1 && on("SET_RAGDOLL_BLOCKING_FLAGS", PLAYER, r->t + 0.001) == 0 &&
              on("SET_RAGDOLL_BLOCKING_FLAGS", other, t) >= 4, "switching character: the one left behind can fall again, the new one is held");
        t = g_simTime; g_playerPed = PLAYER; frames(5); W[other].deleted = true;
        CHECK(on("CLEAR_RAGDOLL_BLOCKING_FLAGS", other, t) == 1 && on("SET_RAGDOLL_BLOCKING_FLAGS", PLAYER, t) >= 5, "and back again");
        t = g_simTime; CHECK(selectRow("No Ragdoll", 60), "No Ragdoll row again"); tap(VK_RETURN); frames(5);
        r = nullptr; on("SET_PED_CAN_RAGDOLL", PLAYER, t, &r);
        CHECK(on("CLEAR_RAGDOLL_BLOCKING_FLAGS", PLAYER, t) == 1 && r && r->cells.back() == 1, "off: ragdoll allowed again, the flags cleared once");
        t = g_simTime; me.z = 60.f; frames(5); fall(60.f, 30.f, 0.5f); frames(30);
        CHECK(on("SET_RAGDOLL_BLOCKING_FLAGS", PLAYER, t) == 0 && on("CLEAR_PED_TASKS_IMMEDIATELY", PLAYER, t) == 0, "off: nothing per frame, a fall is left alone");
        tap(VK_BACK); frames(3);
    }

    printf("== Run Speed: up to 5x, on the ground only\n");
    {
        g_playerVeh = 0; g_playerPed = PLAYER; g_simInAir = g_simPhysAir = false;
        Ent& me = W[PLAYER]; me.h = 0.6f;
        auto forces = [](double t) { int k = 0; for (auto& c : g_calls) if (c.t >= t && c.name == "APPLY_FORCE_TO_ENTITY" && !c.cells.empty() && c.cells[0] == PLAYER) ++k; return k; };
        auto hs = [] { return std::sqrt(g_simVx * g_simVx + g_simVy * g_simVy); };
        auto avg = [&](int n) { double sum = 0; for (int i = 0; i < n; ++i) { frame(); sum += hs(); } return float(sum / n); };
        auto gait = [&](int g, float speed, float dirAngle) { g_simGait = g; g_simGaitSpeed = speed;
            g_simDirX = -std::sin(dirAngle); g_simDirY = std::cos(dirAngle); };
        for (int i = 0; i < 4; ++i) tap(VK_BACK);
        frames(3);
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Player") && open("Movement") && selectRow("Run Speed", 60), "Player > Movement > Run Speed");
        for (int i = 0; i < 24; ++i) tap(VK_RIGHT);  // past the end: stops at 5x
        gait(3, 7.0f, me.h); frames(180);
        float a = avg(60);
        CHECK(a > 33.f && a < 37.f, "the slider goes to 5x: sprinting at %.1f m/s (asked 35)", a);
        for (int i = 0; i < 4; ++i) tap(VK_LEFT);
        frames(120); a = avg(60);
        CHECK(a > 26.5f && a < 29.5f, "sprinting at 4x: %.1f m/s (normal 7, asked 28)", a);
        gait(3, 7.0f, me.h + 1.5708f); frames(120); a = avg(60);
        CHECK(a > 26.5f && a < 29.5f && std::fabs(g_simVx * -std::sin(me.h + 1.5708f) + g_simVy * std::cos(me.h + 1.5708f) - hs()) < 0.5f,
              "strafing sideways at 4x: %.1f m/s, along the way you move", a);
        gait(1, 1.6f, me.h); frames(120); a = avg(60);
        CHECK(a > 6.0f && a < 6.8f, "walking at 4x: %.1f m/s (asked 6.4)", a);
        g_simPerUnit = 0.4f; gait(3, 7.0f, me.h); frames(240); a = avg(60);
        CHECK(a > 26.5f && a < 29.5f, "with the push half as strong as measured it still gets there: %.1f m/s", a);
        g_simPerUnit = 0.8f; frames(120);
        double t = g_simTime; g_simWall = true; gait(3, 0.3f, me.h); frames(60);
        CHECK(forces(t + 0.05) == 0, "running into a wall: no push");
        g_simWall = false; gait(3, 7.0f, me.h); frames(180);
        const float onGround = hs();
        // Off a ledge, and the game reports it one frame late: the push of that frame is taken back.
        t = g_simTime; g_simPhysAir = true; frame(); g_simInAir = true; float peak = 0;
        for (int i = 0; i < 30; ++i) { frame(); peak = std::max(peak, hs()); }
        CHECK(peak <= onGround + 1.0f && forces(t + 0.02) == 0, "off a ledge at %.1f m/s, seen a frame late: the push that slipped through is taken back, then at most %.1f m/s", onGround, peak);
        g_simPhysAir = g_simInAir = false; frames(60);
        for (int i = 0; i < 12; ++i) tap(VK_LEFT);
        t = g_simTime; frames(60);
        CHECK(forces(t) == 0, "at 1x: no push at all");
        g_simGait = 0; g_simGaitSpeed = 0.f; g_simVx = g_simVy = 0.f;
        tap(VK_BACK); frames(3);
    }

    printf("== issue #41: Phone Guard, the model notice and the Restore Original Character hotkey\n");
    {
        // The real Jason or Lucia is hidden while you're a model, so the phone's Contacts crash the game: Phone Guard puts
        // you back in your story character as soon as the phone comes up, once per opening, only as a model, only while on.
        auto told = [] { int k = 0; for (auto& s : g_notes) k += s.find("As a model the story can't find Jason or Lucia") != std::string::npos; return k; };
        CHECK(told() == 1, "the first model change of the session said what doesn't work as a model, once (%d)", told());
        auto settle = [] { for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame(); frames(20); };
        auto become = [&settle](const char* model) {
            g_pedOk.insert(mkey(model));
            bool ok = false;
            jobs::post("become", [&ok, model] { ok = game::setPlayerModel(mkey(model)); });
            settle();
            return ok && g_playerPed != PLAYER && alive(g_playerPed);
        };
        auto switches = [](double t) { return countCalls("_0x0AB768C90340657C", t); };  // CHANGE_PLAYER_PED
        auto asks = [](double t) { return countCalls("IS_PED_RUNNING_MOBILE_PHONE_TASK", t); };
        g_playerVeh = 0; g_simPhone = false;
        for (int i = 0; i < 5; ++i) tap(VK_BACK);
        frames(3);

        CHECK(become("a_m_y_beach_01"), "a model again (a_m_y_beach_01)");
        size_t n0 = g_notes.size(); double t = g_simTime;
        frames(60);
        CHECK(asks(t) >= 2 && asks(t) <= 5, "as a model the phone is asked about a few times a second, not every frame (%d in 1 s)", asks(t));
        CHECK(told() == 1 && g_notes.size() == n0, "the notice isn't said again, and nothing else is said while the phone is down");
        n0 = g_notes.size(); t = g_simTime;
        g_simPhone = true;
        frames(30);
        CHECK(g_playerPed == PLAYER && W[PLAYER].visible && !W[PLAYER].frozen, "the phone came up as a model: back in your story character within 0.5 s");
        CHECK(notedSince("Phone Guard: back to your story character (Contacts crash the game while you're a model)", n0), "and a notification says why");
        frames(180);
        CHECK(switches(t) == 1 && !notedSince("You're already your own character", n0), "the phone stays up 3 s: one restore for that opening, nothing more");
        t = g_simTime; frames(120);
        CHECK(asks(t) == 0, "as your own character the phone isn't even asked about (phone up, 2 s)");
        g_simPhone = false; frames(30);

        // A restore that fails: still one try per opening, and the next opening tries again.
        CHECK(become("a_m_y_beach_01"), "a model again");
        g_simRefuseSwitch = true;
        n0 = g_notes.size(); t = g_simTime;
        g_simPhone = true; frames(240);
        int failed = 0; for (size_t i = n0; i < g_notes.size(); ++i) failed += g_notes[i].find("Phone Guard couldn't switch back") != std::string::npos;
        CHECK(g_playerPed != PLAYER && switches(t) == 1 && failed == 1, "the game refuses the switch: one try and one notification while the phone stays up 4 s (%d, %d)", switches(t), failed);
        g_simRefuseSwitch = false;
        g_simPhone = false; frames(30);
        n0 = g_notes.size(); t = g_simTime;
        g_simPhone = true; frames(30);
        CHECK(g_playerPed == PLAYER && switches(t) == 1 && notedSince("Phone Guard: back to your story character", n0), "the next opening tries again, and it works");
        g_simPhone = false; frames(30);

        // Off: nothing happens.
        CHECK(become("a_m_y_beach_01"), "a model again");
        if (!selectRow("Player", 30)) { tap(VK_F7); frames(10); }
        CHECK(open("Player") && open("Model Changer") && selectRow("While You're a Model", 40), "Player > Model Changer > While You're a Model");
        // NEW: the row is tagged 0.11.0, and a tag shows only in its own release series (0.12.0: no longer new)
        { auto tx = simTexts(); CHECK(simCount(tx, "story on hold") == 1 && (KEROSENE_VERSION_MINOR != 11 || simCount(tx, "NEW") >= 1),
                                      "it says the story is on hold while you're a model (NEW only in the 0.11 series)"); }
        tap(VK_RETURN); frames(3);  // its own page (0.11.0: with Fight Like Your Character)
        // the page has two switches on by default (Phone Guard, Fight Like Your Character) and Copy Flags off
        CHECK(selectRow("Phone Guard", 40) && simCount(simTexts(), "ON") == 2, "Phone Guard: on by default");
        tap(VK_RETURN); frames(3);
        CHECK(simCount(simTexts(), "OFF") == 2 && simCount(simTexts(), "ON") == 1, "switched off");
        tap(VK_F7); frames(10);
        n0 = g_notes.size(); t = g_simTime;
        g_simPhone = true; frames(180);
        CHECK(g_playerPed != PLAYER && switches(t) == 0 && !notedSince("Phone Guard", n0) && asks(t) == 0,
              "Phone Guard off: the phone comes up as a model and nothing is done (not even asked)");
        g_simPhone = false; frames(10);
        tap(VK_F7); frames(10);
        CHECK(selectRow("Phone Guard", 40), "Phone Guard row again"); tap(VK_RETURN); frames(3);
        CHECK(simCount(simTexts(), "ON") == 2, "and on again");

        // The hotkey: none until you pick one, then it restores like the row.
        CHECK(selectRow("Restore Character Key", 40), "Restore Character Key row");
        { auto tx = simTexts(); CHECK(simCount(tx, "-") >= 1, "no key until you pick one (-)"); }
        tap(VK_RETURN); frames(3); tap(VK_PAUSE); frames(5);
        CHECK(notedSince("Restore Original Character: Pause", 0), "Restore Original Character bound to Pause");
        { FILE* f = fopen((g_root + "mods/Kerosene/settings.ini").c_str(), "r"); char line[256]; std::string all;
          while (f && fgets(line, sizeof line, f)) all += line; if (f) fclose(f);
          CHECK(all.find("restore_character_key=Pause") != std::string::npos && all.find("restore_character_pad=none") != std::string::npos,
                "settings.ini: restore_character_key=Pause, restore_character_pad=none"); }
        tap(VK_F7); frames(10);
        n0 = g_notes.size(); t = g_simTime;
        tap(VK_PAUSE); settle();
        CHECK(g_playerPed == PLAYER && switches(t) == 1 && notedSince("You're yourself again", n0), "Pause: back in your story character");
        n0 = g_notes.size();
        tap(VK_PAUSE); settle();
        CHECK(notedSince("You're already your own character", n0), "Pause again as yourself: it says so");
        tap(VK_F7); frames(10);
        CHECK(selectRow("Restore Character Key", 40), "Restore Character Key row"); tap(VK_RIGHT); frames(3);
        CHECK(notedSince("Restore Original Character cleared: no key", n0), "Right clears it");
        CHECK(told() == 1, "the model notice was said once this session (%d)", told());
        for (int i = 0; i < 5; ++i) tap(VK_BACK);
        frames(3);
    }

    printf("== fighting as another ped (0.11.0): your side, personality and health go with control\n");
    {
        auto settle = [] { for (int i = 0; i < 900 && (jobs::busy() || i < 5); ++i) frame(); frames(20); };
        auto setGroup = [](double t, uint64_t ped, uint32_t g) { int k = 0; for (auto& c : g_calls)
            k += c.t >= t && c.name == "SET_PED_RELATIONSHIP_GROUP_HASH" && c.cells.size() >= 3 && c.cells[0] == ped && uint32_t(c.cells[2]) == g; return k; };
        if (g_playerPed != PLAYER) { jobs::post("restore", [] { game::restoreOriginal(); }); settle(); }
        double t = g_simTime;
        g_pedOk.insert(mkey("g_m_y_streetgang_01"));
        bool ok = false;
        jobs::post("become", [&ok] { ok = game::setPlayerModel(mkey("g_m_y_streetgang_01")); });
        settle();
        const uint64_t model = g_playerPed;
        CHECK(ok && model != PLAYER && setGroup(t, model, joaat("PLAYER")) == 1 && loggedSince("as player: new ped", t) == 1,
              "a model takes your side: its relationship group set to yours (PLAYER), logged");
        CHECK(loggedSince("as player: flags differ from the ped you were", t) == 1, "and what still differs is logged for a report");
        CHECK(g_brawl.count(model) && g_brawl[model] == 0x5EEDB0B0u, "the model gets your brawling style (your punches and kicks), not the ambient bs_ai");
        CHECK(g_pflags.count(std::make_pair(model, 25)) && !g_pflags[std::make_pair(model, 25)], "and DisableMelee (25), which the game made it with, is cleared");
        // an NPC you play as gets your side, and its own back when you leave it
        const uint64_t npcId = newEnt(0, mkey("a_m_y_beach_01"), 14.f, 20.f, 5.f, 0.f);
        W[npcId].pop = 1;
        g_simHuman.insert(npcId);
        g_pedOk.insert(mkey("a_m_y_beach_01"));
        Ped q; q.a = npcId; q.b = 0xBEEF;
        t = g_simTime;
        jobs::post("play as", [&ok, q] { ok = game::playAsNpc(q); });
        settle();
        CHECK(ok && g_playerPed == npcId && setGroup(t, npcId, joaat("PLAYER")) == 1 && loggedSince("as player: borrowed ped", t) == 1,
              "Play as Nearest NPC: the NPC takes your side while you play it");
        t = g_simTime;
        jobs::post("restore", [] { game::restoreOriginal(); });
        settle();
        CHECK(g_playerPed == PLAYER && setGroup(t, npcId, joaat("CIVMALE")) == 1 && loggedSince("given back its side", t) == 1,
              "back to your character: the NPC gets its own side (CIVMALE) back");
        CHECK(g_brawl[npcId] == 0x802C604Du && g_pflags[std::make_pair(npcId, 25)], "and its own moves (bs_ai) and flags back");
        // off: nothing is carried over
        bool* on = asplayer::enabled();
        *on = false;
        t = g_simTime;
        jobs::post("become", [&ok] { ok = game::setPlayerModel(mkey("g_m_y_streetgang_01")); });
        settle();
        CHECK(ok && loggedSince("as player:", t) == 0 && countCalls("SET_PED_RELATIONSHIP_GROUP_HASH", t) == 0, "Fight Like Your Character off: the ped stays as the game made it");
        *on = true;
        jobs::post("restore", [] { game::restoreOriginal(); });
        settle();
        const std::string chk = asplayer::compare();
        CHECK(chk.find("own character") != std::string::npos, "the check as yourself says there's nothing to compare");
    }

    printf("== issue #9: nothing said twice\n");
    { auto twice = [](const std::vector<std::string>& v, const std::vector<double>& t, std::string* what) {
          int n = 0;
          for (size_t i = 1; i < v.size(); ++i)
              for (size_t j = i; j-- > 0 && t[j] == t[i];)
                  if (v[j] == v[i]) { if (!n) *what = v[i]; ++n; break; }
          return n; };
      std::string w1, w2; int l = twice(g_logs, g_logT, &w1), n = twice(g_notes, g_noteT, &w2);
      CHECK(l == 0, "no log line written twice in one frame (%zu lines; %d twice%s%s)", g_logs.size(), l, l ? ": " : "", w1.c_str());
      CHECK(n == 0, "no notification shown twice in one frame (%zu shown; %d twice%s%s)", g_notes.size(), n, n ? ": " : "", w2.c_str()); }

    printf("== addons\n");
    addonsTest(g_pass, g_fail, frames, g_logs, g_notes);

    printf("== body shape\n");
    bodyshapeTest(g_pass, g_fail, frames);

    {   // Reset Kerosene (0.12.0, issue #101 by tomycrosound): Settings > Reset Kerosene. This run's ViceHook can't reload
        // plugins, so the settings reset finishes at the next game start: the files are moved aside now and stay unwritten.
        printf("== reset kerosene\n");
        resetkero::testArmReset();
        const std::wstring dir = util::dataDir();
        util::writeFile(dir + L"settings.ini", "reset_marker=1\nremember_options=1\n");
        util::writeFile(dir + L"training.ini", "train_marker=1\n");
        if (!util::fileExists(dir + L"outfits.ini")) util::writeFile(dir + L"outfits.ini", "keep=1\n");
        if (ui::isOpen()) ui::close();
        frames(3);
        ui::open(); frames(5);
        size_t n = g_notes.size();
        CHECK(open("Settings") && open("Reset Kerosene") && selectRow("Reset Settings to Defaults", 20), "Settings > Reset Kerosene > Reset Settings to Defaults found");
        tap(VK_RETURN); frames(10);
        CHECK(notedSince("again within 5 s", n) && util::fileExists(dir + L"settings.ini"), "reset: the first press only asks for a second one");
        tap(VK_RETURN); frames(30);
        std::string backupDir;
        std::error_code ec;
        for (auto& e : std::filesystem::directory_iterator(simPath((dir + L"backup").c_str()), ec))
            if (e.path().filename().string().rfind("reset-", 0) == 0) backupDir = e.path().string();
        std::string moved;
        if (!backupDir.empty()) { FILE* f = fopen((backupDir + "/settings.ini").c_str(), "r"); char b[256] = {}; if (f) { if (fread(b, 1, sizeof b - 1, f)) {} fclose(f); } moved = b; }
        CHECK(!util::fileExists(dir + L"settings.ini") && !util::fileExists(dir + L"training.ini") && moved.find("Kerosene settings") != std::string::npos
              && util::fileExists(dir + L"outfits.ini") && notedSince("back to their defaults", n) && notedSince("Restart the game to finish", n),
              "reset: settings.ini and training.ini moved into Kerosene\\backup\\reset-..., saved outfits kept, told to restart (%s)", backupDir.c_str());
        util::writeFileSoon(dir + L"settings.ini", "stale=1\n"); util::writeFile(dir + L"training.ini", "stale=1\n"); remember::forget();
        frames(200);
        CHECK(!util::fileExists(dir + L"settings.ini") && !util::fileExists(dir + L"training.ini"), "reset: nothing writes the old settings back before the game restarts");
        util::writeFile(dir + L"outfits.ini", "keep=2\n");
        CHECK(util::readLines(dir + L"outfits.ini").size() == 1 && util::readLines(dir + L"outfits.ini")[0] == "keep=2", "reset: other files are written as usual");
        util::holdFiles({dir + L"settings.ini", dir + L"training.ini", dir + L"bodyshape.ini"}, 0);  // the next game start
        // Reset Characters to Original: Jason and Lucia from their first good restore points, the other lead first
        const double tc = g_simTime;
        n = g_notes.size();
        CHECK(selectRow("Reset Characters to Original", 20), "Reset Characters to Original found");
        tap(VK_RETURN); frames(5); tap(VK_RETURN);
        for (const double tk = g_simTime; g_simTime < tk + 40.0 && (jobs::busy() || g_simTime < tk + 1.0);) frame();
        frames(30);
        CHECK(loggedSince("reset: characters back to their first good points", tc) == 1 && notedSince("Reset Kerosene:", n),
              "reset: the characters are put back from their first good restore points, and you're told");
        if (ui::isOpen()) ui::close();
        frames(3);
    }

    printf("== native argument counts vs NativeDB\n");
    if (g_argMismatch.empty()) CHECK(true, "every native call pushed the cell count the NativeDB lists");
    for (auto& [n, pe] : g_argMismatch) CHECK(false, "%s pushed %d cells, NativeDB says %d", n.c_str(), pe.first, pe.second);
    std::set<std::string> used; for (auto& k : g_calls) if (k.name[0] != '<') used.insert(k.name);
    printf("  natives exercised: %zu distinct, %zu calls\n", used.size(), g_calls.size());
    FILE* uf = fopen((g_root + "natives_used.txt").c_str(), "w"); for (auto& u : used) { const NDB* nd = nullptr; for (auto& [id, p] : g_ndb) if (u == p->name) nd = p; fprintf(uf, "%s %s\n", u.c_str(), nd ? nd->conf : "?"); } fclose(uf);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
