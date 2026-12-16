// Kerosene - shared declarations for modules that still use the hook directly (core.h + the hook + game).
//
// Layout
//   util.cpp       strings, hashing (joaat, 64-bit model keys), paths, ini files, logging, notifications
//   game.cpp       the game: player, entities, 64-bit model natives, deletion, nearby scan, projection
//   jobs.cpp       a second script fiber that runs slow work (spawning, model loads) off the UI fiber
//   models.cpp     vehicle / ped model lists (data\vehicles.txt, data\peds.txt), validated in game
//   ui.cpp         theme, drawing, menu engine, input, text entry
//   player.cpp     Player
//   vehicles.cpp   Vehicle spawner + Vehicle options
//   metaped.cpp    The live look of a ped (MetaPed): clothes off the ped you control (issue #13)
//   looks.cpp      Character looks: a ped in one of its own model's looks (pull request #26)
//   trackers.cpp   No trackers on spawned vehicles (0.9.2): the tracker part taken off, or a tracker-free preset
//   peds.cpp       Peds: spawner, model changer, story characters (clothing is wardrobe.cpp)
//   npc.cpp        NPC inspector (director mode)
//   world.cpp      World, Time & Weather, Mission
//   freecam.cpp    Detached freecam, Ghost observer
//   noclip.cpp     Noclip (on foot and in vehicles)
//   firstperson.cpp First Person: the game's own first-person view (build 1.0.2.1)
//   weapons.cpp    Weapons: loadouts (presets, your own, a builder), give one, ammo, gun modes
//   carry.cpp      Weapon carry classes and limits (build 1.0.2.1)
//   bookmarks.cpp  Coordinate bookmarks, waypoint, undo last teleport
//   locations.cpp  1,400+ named places to teleport to (locations.txt)
//   bodyguards.cpp Bodyguards (on the engine: core.h + engine.h, no hook code)
//   speedometer.cpp Speedometer (on the engine)
//   visuals.cpp    Visuals: ESP, waypoint marker, crosshair, radar, info panel (on the engine)
//   aimassist.cpp  Weapons > Aim Assist: silent aim inside a circle round the crosshair (on the engine; #29)
//   engine_vicehook.cpp  engine.h on ViceHook; builds/ holds per-build numbers (see ENGINE.md)
//   settings.cpp   Menu settings, diagnostics, about
//   main.cpp       DllMain, the two script fibers, the frame loop
#pragma once

#include "core.h"
#include <set>
#include "natives.h"  // ViceHook SDK: includes main.h, types.h, nativecaller.h
#include "../include/kerosene_addon.h"

// Between the hook's types and the engine's: the same bytes, so a straight copy.
static_assert(sizeof(engine::Handle) == sizeof(Entity), "engine::Handle mirrors the hook's entity reference");
inline engine::Handle toHandle(const Entity& e) { return engine::Handle{e.a, e.b}; }
inline Entity toEntity(const engine::Handle& h) {
    Entity e;
    e.a = h.a;
    e.b = h.b;
    return e;
}
inline engine::Vec3 toVec3(const Vector3& v) { return engine::Vec3{v.x, v.y, v.z}; }
inline Vector3 toVector3(const engine::Vec3& v) {
    Vector3 r;
    r.x = v.x;
    r.y = v.y;
    r.z = v.z;
    return r;
}

// ============================================================================================
//  game
// ============================================================================================
namespace game {
Ped me();
int player();
Vehicle vehicle();         // the vehicle the player is using, or none
bool driverSeat();         // sitting in the driver's seat of a vehicle now (not getting in or out)
Entity mover();            // the vehicle when driving, else the player
bool exists(const Entity& e);
bool isPed(const Entity& e);
Vector3 coords(const Entity& e);
float heading(const Entity& e);               // radians in GTA VI
Vector3 offset(const Entity& e, float x, float y, float z);
void teleport(const Entity& e, Vector3 p);
float dist(Vector3 a, Vector3 b);
Vector3 vec(float x, float y, float z);

uint64_t modelOf(const Entity& e);            // full 64-bit key (the SDK wrapper drops the high half)
bool modelIsPed(uint64_t key);
bool modelIsVehicle(uint64_t key);
bool modelIsBoat(uint64_t key);
bool modelValid(uint64_t key);
bool loadModel(uint64_t key, int timeoutMs);  // waits: worker fiber only
void releaseModel(uint64_t key);
bool setPlayerModel(uint64_t key);            // waits: worker fiber only (creates the ped, takes control)
bool restoreOriginal(std::string* why = nullptr);  // waits: back to your story character, from any state (a restart, a reloaded save)
bool restorable();                            // there's a way back to try: you're a model or an NPC, or Kerosene can't tell
bool playAsNpc(const Ped& ped);               // waits: worker fiber only (control into an NPC already in the world)
bool playingAsNpc();                          // you're playing as such an NPC (it's left in the world afterwards)
const char* npcSwitchBlocked();               // why you can't switch into an NPC now; nullptr when you can
int lead();                                   // 1 you're Jason, 0 Lucia, -1 neither (a model, an NPC)
bool switchLead(bool toJason, std::string* why = nullptr);  // the character swap: control into the other lead (worker fiber)
// The lead Kerosene swapped you away from by itself (0.12.0): Match Body puts a woman's look on Lucia and a man's on Jason,
// so wearing one can swap you, and a save made then loads you as the other lead. Kept in state.ini across game runs, and
// dropped as soon as you're that lead again by any way (the story's own switch, a swap, a reloaded save).
int swappedFrom();                            // 1 Jason, 0 Lucia, -1 Kerosene didn't swap you (or you're back)
void noteSwap(int from);                      // Kerosene just swapped you from lead `from` on its own (Match Body)
int homeLead();                               // the lead you'd be without that swap: swappedFrom(), else lead()
int swapBack(std::string* why = nullptr);     // worker fiber: undo that swap. 1 done, 0 nothing to undo, -1 couldn't (why)
const char* npcRefused(const Ped& ped);       // why this ped can't be played as; nullptr when it can
inline constexpr const char* kNpcInScene = "That ped is part of a story scene: Model Changer > Copy Nearest NPC copies them";  // npcRefused's answer for them
// Despawn and spawn a story character again so the ped is built from the wardrobe.
// If you are that character, control, position and seat come back to the new ped.
// Waits: worker fiber only.
bool rebuildStoryCharacter(uint32_t charHash);
bool transformed();                           // you're controlling another ped (a model change, or an NPC you took over)
Ped basePed();                                // your story character, even while you're another ped
uint32_t originalCharacter();                 // its persistent-character hash when known (0 if not)
void transformTick(double now);               // UI fiber, every frame: visibility, hidden original, death

bool deleteEntity(Entity& e);                 // mission entity + DELETE_*; true if it is gone
bool spawnedByKerosene(const Entity& e);      // made by createPed / createVehicle this session (World's Clear Area clears these)
bool createVehicle(uint64_t key, Vector3 pos, float heading, Vehicle* out);  // worker fiber only (waits)
bool createPed(uint64_t key, Vector3 pos, float heading, Ped* out);          // worker fiber only (waits)
bool createHelperPed(uint64_t key, Vector3 pos, float heading, Ped* out);    // the same, addons not told (a ped Kerosene uses and deletes)
bool createObject(uint64_t key, Vector3 pos, Object* out);                    // worker fiber only (waits); 0.12.0, Spawn by Hash
bool groundZ(Vector3 at, float* z);
Entity aimedEntity();                          // what the player is free-aiming at
void trackAim(double now);                     // every frame: remembers the last live ped you aimed at
Ped recentAimedPed(double maxAge);             // the ped you're aiming at, or aimed at within maxAge seconds
std::vector<Ped> nearbyPeds(float radius, int max);
std::vector<Vehicle> nearbyVehicles(float radius, int max);
std::vector<Ped> pedsNear(const Ped& who, int max);           // that ped's own nearby list (not you, no players)
std::vector<Vehicle> vehiclesNear(const Ped& who, int max);   // the vehicles in that ped's nearby list (not yours)

// Camera maths. Rotation units of the camera natives are found out in game (see game.cpp).
bool worldToScreen(Vector3 w, float* sx, float* sy);
bool rotIsDegrees();                           // best current knowledge
bool rotUnitsKnown();                          // learnRotationUnits has decided (until then rotIsDegrees guesses degrees)
void learnRotationUnits();                     // call each frame while the gameplay camera renders
Vector3 rotToDir(Vector3 rot);                 // forward vector of a camera rotation (order 2)

bool nativeOk(uint64_t id);                    // nativeExists, cached
void giveWeaponSet(const Ped& p, int index);   // the game's cheat loadouts (synchronous)
extern const char* const kWeaponSetNames[];
extern const int kWeaponSetCount;
}  // namespace game

// ============================================================================================
//  feature modules: each builds its menu and runs per-frame work
// ============================================================================================
// Story-mode training levels, per-character locks, and menu. Runs on the UI fiber.
namespace trainingMenu {
int buildMenu();
void tick(double now);
void reset();
}
// Criminal Profile (criminal.cpp, 0.10.1, lixiangwuxian #35 and Gamen0ut #55): Jason's and Lucia's profile and score, with
// a lock. UI fiber (criminal::tick from the main loop).
namespace criminal {
bool supported();
std::string current(int who);   // 0 Jason, 1 Lucia: "Professional (0)", "" when unsupported
void tick(double now);
int buildMenu();
}  // namespace criminal
// Relationship (relationship.cpp, 0.10.1, Gamen0ut #57): Jason and Lucia's relationship, 0 to 100, with a lock. UI fiber.
namespace relation {
bool supported();       // can be set (game build 1.0.2.1, MSVC build)
float current();        // the game's value, -1 when it can't be read
std::string status();   // "69 (the story allows 22 to 69)"
void tick(double now);
int buildMenu();
}  // namespace relation
namespace player {
struct State {
    bool god = false, invisible = false, freeze = false, policeIgnore = false, everyoneIgnore = false;
    bool neverWanted = false, noRagdoll = false, stamina = false, focus = false;  // focus: Unlimited Focus (0.10.1)
    bool noVehicleEjection = false;  // never knocked off a motorcycle or bicycle (0.12.1, #161)
    bool regen = false;  // Fast Health Regeneration (0.11.0)
    bool superJump = false, jumpForward = false;  // Super Jump, and at 45 degrees the way you're heading (0.11.0)
    float jumpHeight = 5.0f;                      // metres a super jump reaches
    bool explosiveLanding = false;                // a super jump lands with a blast, bigger the higher it's set (0.12.1, #138)
    float runSpeed = 1.0f;
    int wanted = 0;
};
void runBoost(const Ped& p, float mult, float dt);  // Run Speed, every frame (dt: seconds since the last call)
State& state();
void applyOffs(const State& before);  // switch off, once, what was on in `before` but is off now
bool walletRecord(uint64_t guid[2], uint32_t* qty);  // story wallet (read only): its GUID and the cash it holds
int buildMenu(int wardrobeM, int modelChangerM, int animsM);  // the Player page; the other three are built first and linked from it
void tick(double now);
void reset();
}  // namespace player
// Story-mode cash through the game's own inventory code (wallet.cpp). Build 1.0.2.1 only: every call is
// signature-checked and guarded, and a fault switches it off for the session.
namespace wallet {
enum class Result { Ok, Unsupported, NoPlayer, NotReady, NoCashItem, Invalid, AtLimit, Faulted, NoOwnWallet, Refused, Unconfirmed, AccountFull, WouldLower };
enum class Bucket { Wallet, Bank, Stash };  // the game's three money containers; BuckMe is one of Bank / Stash (research\cash\NOTES.md)
constexpr int64_t kBuckMeCap = 999999999;  // the most Kerosene puts in BuckMe (VISE's cap); the game's own account limit, which grows with the story, applies first
constexpr int64_t kWalletCap = 20000;       // pocket cash is capped by the game at $20,000 per character; above it, shops reject purchases
const char* text(Result r);
bool supported(std::string* why = nullptr);
Result readBucket(Bucket bucket, int64_t* quantity, int* stacks = nullptr);  // the first stack's quantity (BuckMe = the first Bank stack) and how many stacks there are
Result balances(int64_t out[4]);  // the game's own getters: cash, bank, stash, total (for diagnosis)
Result read(int64_t* cash);                                              // the game's own cash getter
// Wallet: capped at kWalletCap (a larger amount is cut to it). Bank: the game's whole bank balance, up to kBuckMeCap; Set lowers other bank
// stacks (savings) if needed. Stash: the item's own quantity. These write the number: for BuckMe that only changes what the game shows, and
// the game refuses bank transactions until a reload, so the menu pays BuckMe in with creditBank / topUpBank instead (lab only here).
Result add(int64_t amount, int64_t* before = nullptr, int64_t* after = nullptr, Bucket bucket = Bucket::Wallet);  // amount > 0
Result set(int64_t value, int64_t* before = nullptr, int64_t* after = nullptr, Bucket bucket = Bucket::Wallet);   // value >= 1 (an emptied item may be removed)
// The cash of the character you control, in its own inventory (0.10.1): the game pays it in, as when the story pays you, so it
// works from $0 and for an NPC or model you're playing as that has a wallet of its own. Up to kWalletCap.
bool creditSupported(std::string* why = nullptr);
Result cashOf(const Ped& who, int64_t* cash);                                          // who: the ped you control
Result credit(const Ped& who, int64_t amount, int64_t* before = nullptr, int64_t* after = nullptr);  // worker fiber (waits for the game)
// BuckMe, paid in by the game's own transaction, as a deposit (0.12.0, issue #53; realKarasu's #98 with Storm's #125), so it can be
// spent, withdrawn and moved to family savings. Your story character's account (never a model's); the game's account limit, which
// grows with the story, applies (AccountFull, or less than asked). before / after: the game's bank balance. Worker fiber.
bool bankCreditSupported(std::string* why = nullptr);
Result creditBank(int64_t amount, int64_t* before = nullptr, int64_t* after = nullptr);
Result topUpBank(int64_t target, int64_t* before = nullptr, int64_t* after = nullptr);  // up to target, never down (WouldLower)
}  // namespace wallet
// Vehicle mod parts read through the game's own code (vehmods.cpp): research for the lab command `vmod`.
namespace vmods {
struct Info { uint64_t entity = 0, vehicle = 0; uint32_t ecs = 0; uint64_t comp = 0, compC1E = 0; };
bool inspect(const Entity& veh, Info* out);                       // false off build 1.0.2.1
bool slot(const Info& info, uint32_t slotHash, uint32_t* out);    // the item fitted in a slot (0: none); false without a mod component
uint32_t kit(const Info& info);                                   // its mod kit (fittedModKitHash), 0 if unknown
struct Part { uint64_t def = 0; uint32_t hash = 0; };             // a fitted item: the game's item def and its hash
bool parts(const Info& info, std::vector<Part>* out);             // the parts fitted now (false: can't be read)
bool addPart(const Info& info, uint64_t def);                     // the game's own add, no kit check (1.0.2.1 only)
// The slots a car has, and the parts it accepts in one (issue #128): the game's own lists (1.0.2.1 only; false: unreadable).
bool slotList(const Info& info, std::vector<uint32_t>* out);
bool slotParts(const Info& info, uint32_t slotHash, std::vector<uint32_t>* out);
// Every mod item of the game's catalog (0.11.1, the Mod Shop's Every Part in the Game): its hash, its definition and the
// slot its meta names (0 when it has none). Read once, under SEH; false: unreadable (off build 1.0.2.1).
struct CatalogItem { uint32_t hash = 0, slot = 0; uint64_t def = 0; };
bool catalog(std::vector<CatalogItem>* out);
// The simulator's stand-in for a car's mod component (tests/sim; not in the game build): off until a test turns it on.
void simReset(bool on, uint32_t kit);
void simSlot(uint32_t slot, const std::vector<uint32_t>& parts);  // the parts the game lists for a slot
bool simListed(uint32_t item);                                     // a part some slot lists (the fit native takes it)
void simCatalogItem(uint32_t hash, uint32_t slot);
void simHooks(void (*add)(uint64_t car, uint32_t item), std::vector<uint32_t> (*fitted)(uint64_t car));
// The item definitions with these hashes, from the game's mod item catalog (0 where none; false: unreadable).
bool findItems(const uint32_t* hashes, int n, uint64_t* out);
// The game's paint items (0.10.2, PR #23 by Marek-Codex): every mod item of the item database that is a paint, with
// the slot it goes in and its colour, read once from the game (1.0.2.1 only; empty elsewhere or if it can't be read).
struct PaintItem { uint32_t item = 0, slot = 0; uint8_t r = 0, g = 0, b = 0; };
const std::vector<PaintItem>& paints();
const PaintItem* nearestPaint(uint32_t slotHash, int r, int g, int b);  // the closest colour for that slot, or null
// The colour the game gives an item (its paint RGB native, 0xCC9674C536710C5C): false when it has none (not a colour).
bool itemColour(uint32_t item, uint8_t* r, uint8_t* g, uint8_t* b);
}  // namespace vmods
// Vehicle Mods (vehcustom.cpp, 0.10.2): live custom paint and nitrous through the game's own mod items.
namespace vcustom {
int buildMenu(const std::function<void(ui::Menu&)>& afterPaint = {});  // Vehicle Modifications; afterPaint adds rows after Paint
void tick(double now);
}  // namespace vcustom
// Mod Shop and Wheels & Tires (vehshop.cpp, 0.11.1, from Gamen0ut's #133): every slot of the vehicle you're in, every part
// the game lists for it, its other kits' parts and every part in the game; names from data\vehicle_parts.txt.
namespace vshop {
int buildMenu();   // Vehicle > Mod Shop
int wheelsMenu();  // Vehicle > Wheels & Tires
void tick(double now);
std::string slotName(uint32_t slot);
std::string partName(uint32_t item);
struct Kit { uint32_t kit = 0; std::string name; std::vector<uint32_t> presets; };
const std::vector<Kit>& kitsOf(const std::string& model);  // a model's mod kits (its own first) and their presets
std::vector<uint32_t> knownSlots();                        // every slot vehicle_parts.txt names
int64_t readSlot(const Vehicle& v, uint32_t slot);         // the item in a slot (0 empty, -1 unknown)
// The mod shop's fit: what's in the slot off, the item on (0: just off), checked 0.4 s later; anyPart: the game's add
// routine first (no kit check), as a part the car's kit doesn't list needs. Fits between beginBatch and endBatch are
// counted together ("Full Upgrade: 9 of 9 parts on").
void fit(const Vehicle& v, uint32_t slot, uint32_t item, bool anyPart);
void beginBatch(const std::string& what);
void endBatch();
void forgetCar();  // read the car's mod component again (after a preset changed its kit)
// Spawn by Hash (0.12.0): a part by its item hash.
uint32_t slotOf(uint32_t item);  // the slot the game puts it in (0: not a mod part, or unknown off build 1.0.2.1)
bool named(uint32_t item);       // vehicle_parts.txt names it
int fitByHash(uint32_t item);    // onto the vehicle you're in: 1 fitted (checked 0.4 s later), 0 not a part, -1 not in a vehicle
std::vector<std::pair<uint32_t, std::string>> findParts(const std::string& text, size_t most);  // by name: every word
}  // namespace vshop
// Saved Vehicles (vehsaved.cpp, 0.11.1): the vehicle you're in, 1:1 (model, kit, every slot's part, every part fitted),
// in Kerosene\vehicles_saved.ini; 10 slots, 10 more at a time up to 200.
namespace vsaved {
int buildMenu();
std::string usedText();  // "3 / 10"
}  // namespace vsaved
// Vehicle presets (vehpresets.cpp, 0.9.2): a police / taxi / news car is the plain model with one of the game's
// police (taxi, news) presets applied, which puts it on that kit with its parts and livery.
namespace vpresets {
struct Setup {
    std::string name;                 // what the menu calls it ("Police Lowline")
    uint32_t preset = 0;              // the preset to apply
    std::vector<uint32_t> presets;    // or the next of these each spawn (a model's police presets, or a captured car's kit)
    std::vector<uint32_t> items;      // a captured car's parts: the one of `presets` that gives these is used
    bool empty() const { return !preset && presets.empty(); }
};
bool supported();
std::vector<uint32_t> possible(const Vehicle& v);   // the presets of the car's current kit
std::vector<uint32_t> items(const Vehicle& v);      // the parts fitted now
bool apply(const Vehicle& v, uint32_t preset);
bool bodyless(uint32_t preset);                     // a police preset whose part list leaves the body out (0.10.0)
// apply(), and for a bodyless preset put back the parts it took off (the body): worker fiber (waits a few frames)
bool applyKeepingBody(const Vehicle& v, uint32_t preset);
uint32_t kitOf(const Vehicle& v);                   // its mod kit (logs), 0 if unknown
uint32_t matchParts(const Vehicle& v, const std::vector<uint32_t>& candidates, const std::vector<uint32_t>& parts);  // applies each in turn
std::string encode(const Setup& s);                 // vehicles.txt's 4th column
Setup decode(const std::string& text);
}  // namespace vpresets
// No trackers on spawned vehicles (trackers.cpp, 0.9.2): a tracker is a part from the car's factory preset. Every
// vehicle Kerosene makes is watched: the tracker is taken off with the game's own remove-part native and checked; a
// plain spawn that keeps it is put on one of its model's tracker-free presets. Non-blocking: UI fiber (vehicles::tick).
// Remove All Ammo / Refill All Ammo through the game's ammo records (ammo.cpp, 0.12.1, from Gamen0ut's #120 for #115):
// every gun the player carries to 0 / 0. Build 1.0.2.1 only; the first use searches for the weapon pool (worker fiber,
// a few seconds), later ones walk the pool found. The natives can't fill an emptied record again, so Refill All Ammo,
// Infinite Ammo and a give with full ammo fill the emptied ones through their records (refillAll / topUp: no search).
namespace ammo {
void removeAll();                          // UI fiber: a job that empties every gun you carry, and says how many
int refillAll();                           // the guns Remove All Ammo emptied, to full; how many. Any fiber
void topUp(const Ped& p, uint32_t weapon);  // that one, if Remove All Ammo emptied it and p is you. Any fiber
}  // namespace ammo
// Heat (heat.cpp, 0.11.0, from Gamen0ut's #62): the police search after a chase, in the police records in memory. The
// first option looks for the records on the worker fiber (a few seconds); the ones found are kept while they hold a
// heat, so the icon switches after it act at once. Game build 1.0.2.1 only. UI fiber.
namespace heat {
void clearHeat();            // the red stars: every record's heat level to 0 ("Heat cleared")
int clearNow(int* top);      // worker fiber: the same, at once; records cleared (*top: highest heat level), -1 not 1.0.2.1
void clearIdentification();  // the clothing, appearance and vehicle icons off
std::string levelText();     // the highest heat level in the records found ("-" none, "..." while looking)
bool* outfitIcon();          // the icon switches: off erases that part of the description (saved), on writes it back
bool* faceIcon();
bool* carIcon();
void iconsChanged();
void tick(double now);
#if !(defined(_WIN32) && defined(_MSC_VER))
void setTestMemory(const void* p, size_t n);  // simulator only: the memory the search goes through
#endif
}  // namespace heat
namespace vtrackers {
struct Look { bool known = false, fromItems = false; uint32_t item = 0; };  // known: the slot could be read (or a tracker was seen); item: 0 none
Look look(const Vehicle& v);
// fixedVersion: a police / captured version (its preset is kept: only the remove call). loud: notify how it went.
void watch(const Vehicle& v, bool fixedVersion, const std::string& label = std::string(), bool loud = false);
void tick(double now);
bool& enabled();                          // Vehicle Spawner > No Trackers (on by default)
std::string status(const Vehicle& v);     // "None", "Fitted", "?" (can't be read), "" (no vehicle)
bool presetHasTracker(uint32_t preset);
}  // namespace vtrackers
// No Key Needed (nokey.cpp, 0.10.1, Gamen0ut #54): spawned cars start without the Key Cloner (lock state 1, immobilizer
// bits cleared). UI fiber only (vehicles::tick, menu actions).
namespace vnokey {
bool supported();
bool unlock(const Vehicle& v);      // the car you're in, now (Vehicle > Fuel & Keys > Unlock (No Key))
void watch(const Vehicle& v);       // a new spawn: unlocked on the next tick, again 1 s and 4 s later
void tick(double now);
bool& enabled();                    // Vehicle Spawner > No Key Needed (on by default)
}  // namespace vnokey
// Fuel (fuel.cpp, 0.10.1, Gamen0ut #54): Refuel and Infinite Fuel for the vehicle you're in. UI fiber only.
namespace vfuel {
bool supported();
bool read(const Vehicle& v, float* capacity, float* level);
std::string status(const Vehicle& v);  // "73%", "?" (can't read), "" (no vehicle)
bool refuel(const Vehicle& v);
bool& infinite();                      // Vehicle > Fuel & Keys > Infinite Fuel
void tick(double now);
}  // namespace vfuel
// Police Siren (siren.cpp, 0.11.0, from Gamen0ut's #70; Vehicle > Vehicle Modifications): the four parts every police
// car's siren comes with, put on any car or motorbike with the game's own add routine; the horn then runs it, as in a
// police car. Build 1.0.2.1 only.
namespace siren {
bool supported();
void add(const Vehicle& v);  // posts a worker job: finds the parts once a session, adds the missing ones, tells you
}  // namespace siren
// Auto Drive (autodrive.cpp, 0.11.0, from akarakalp's #94): the vehicle you drive takes you to the waypoint, a saved
// location or a named place, or cruises around (Vehicle > Auto Drive).
namespace vautodrive {
int buildMenu();
void start();  // to the waypoint
void stop();
void reset();  // Turn Everything Off, Unload: stopped, quietly
void toggle();
bool active();
void tick(double now);  // UI fiber, every frame: the hotkey, and stops it on arrival or when you take over
}  // namespace vautodrive
namespace vehicles {
int buildSpawner();
int buildOptions();
void tick(double now);
std::string placementProbe(const std::string& model);  // lab vplace: model dimensions, the nearest road node, the spot a spawn would take
// Spawns a model as the Spawner does (its rules: Despawn Previous, Spawn Inside, No Trackers...), its version (setup:
// vehicles.txt's 4th column) on, then `then` on the new vehicle, on the worker fiber (Saved Vehicles, 0.11.1).
void spawnWith(uint64_t key, const std::string& label, const std::string& setup, std::function<void(const Vehicle&)> then);
uint32_t presetOf(const Vehicle& v);  // the preset Kerosene put on a vehicle (0: none it knows of)
void spawnKey(uint64_t key, const std::string& label);  // Spawn by Hash (0.12.0): as the Spawner spawns (its rules)
float baseHeight(const Entity& v);  // its origin's height above its wheels' base (the model's own size; 1 m when unknown)
}  // namespace vehicles
namespace peds {
int buildMenu();      // Player > Model Changer (0.11.0; the Peds page before)
int spawnerMenu();    // Spawner > Ped Spawner (after buildMenu)
void tick(double now);  // UI fiber: the Restore Original Character hotkey, Phone Guard and the model notice (#41)
void spawnNamed(const std::string& nameOrKey);  // the Ped Spawner path: model name or 0x key
void spawnKey(uint64_t key, const std::string& label);   // Spawn by Hash (0.12.0): in front of you, as the Ped Spawner does
void becomeKey(uint64_t key, const std::string& label);  // Spawn by Hash: Model Changer's way (Wear Their Look or Become Them)
// The same ped in another outfit: the model whose name differs only in its trailing number
// (a_m_m_beach_00 -> a_m_m_beach_01). dir +1 / -1. Only models the game accepts are returned.
bool outfitVariant(uint64_t key, int dir, uint64_t* out, std::string* outName);
std::string nameOf(uint64_t key);  // model name if it's in the lists, else "0x..."
void playAs(const Ped& ped);       // Play as this NPC (a job): says why not, or who you are now
bool isLookSaved(uint64_t model, int index);     // Saved Character Looks (0.10.1, woxa99's pull request #20)
void toggleSavedLook(uint64_t model, int index); // star or unstar look `index` of a model (saved_character_looks.ini)
Ped clothingCandidate();                         // Select Nearest Ped: the person you face within 10 m, else the nearest within 40 m
}  // namespace peds
// The ped you become fights like your story character (asplayer.cpp, 0.11.0): its side, interaction personality, health
// and weapons go with control, and come back to an NPC you borrowed when control leaves it.
namespace asplayer {
struct Snapshot {
    bool valid = false;
    Ped from;
    uint32_t group = 0, home = 0, personality = 0, brawl = 0;
    int maxHealth = 0, health = 0;
    int ranks[16] = {};  // ePedAttribute ranks (asplayer.cpp kRanks)
    std::vector<uint32_t> weapons;
};
Snapshot capture(const Ped& you);                                        // before control moves
void apply(const Ped& np, const Snapshot& s, bool borrowed, bool animal);  // worker fiber, after
void keepOwn(const Ped& p);                                              // an NPC about to be borrowed: what is its own
void release(const Ped& p);                                              // control left a borrowed NPC
std::string compare();                                                   // the check: you now against the story character
bool* enabled();                                                         // Fight Like Your Character (Model Changer)
bool* copyFlags();                                                       // Copy Flags (EXP)
}  // namespace asplayer
namespace metaped { struct Worn; struct PieceKey; }  // below (the restore failsafe's declarations name them first)
// Wear Their Look (wearlook.cpp, 0.11.0): Jason or Lucia in another character's look, staying themselves to the game
// (missions, phone, shops, money); kept on by a watcher that puts it back when the game dresses them again.
namespace wearlook {
int* mode();                                          // Model Changer's choice: 0 Wear Their Look, 1 Become Them
bool* keep();                                         // Keep It On (the watcher)
void saveSettings();
bool active();                                        // the character you are wears a look now
std::string status();                                 // "Jason as Cal", "Lucia as herself"...
uint64_t model();                                     // the model whose look your story character wears (0 none)
int look();
bool* match();                                        // Match Body: a woman's look on Lucia, a man's on Jason (switching first)
char bodyOf(uint64_t model);                          // the model's body: m, f, M / F (XXL), b (bodybuilder), k, i (child); 0 unknown
int start(uint64_t model, int index, std::string* why);   // worker fiber; 1 worn, 0 can't be worn (why: become it instead),
                                                          // -1 refused and said why (the switch to the right lead failed)
void nextLook(int dir);
void revert();
bool swapBackSaying();                                // worker: back into the lead Match Body swapped you from (0.12.0); false: the game refused now
bool anyOn();                                         // a look is saved on for Jason or Lucia (it comes back after a load)
bool anyWorn();                                       // Jason or Lucia has worn a look (the way-back guard watches them)
void chose(const Ped& p);                                    // worker: an outfit went on p: its pieces are never the look's to take off
int takeOff(std::string* who = nullptr, bool forOutfit = false);  // worker fiber: Restore Original Character's part: 0 nothing to do,
                                                                // 1 done, -1 failed; forOutfit: only the look off (an outfit goes on next)
void again();
void tick(double now);
void testReset();
// The restore failsafe's side (failsafe.cpp, 0.12.0).
int lookLeft(const Ped& p);                           // 1: a look (or a piece of the last one) is on p, 0 none, -1 not Jason or Lucia
void standDown();                                     // both leads' looks off and the guard's pause and counts cleared (a restore runs)
void adopt(int w, const std::vector<metaped::Worn>& pieces);  // lead w (1 Jason, 0 Lucia) is this now: their clean state (_before, _self)
}  // namespace wearlook
// Playing as an animal (animals.cpp, 0.10.0): attack, jump, call and bird flight for an animal you became (Model Changer or the Ped Spawner).
namespace animals {
void tick(double now);
bool controlling();               // the ped you control is an animal
bool on();                        // Animal Controls switched on
void attack();
void jump();
void sound();
void takeOff();                   // birds: take off, or land when in the air
void becameAnimal(const Ped& me); // worker fiber, after a model change: its animal weapon, a word about water
void rows(ui::Menu& m);           // the Animal Controls rows
}  // namespace animals
namespace npc       { int buildMenu(); void tick(double now); void drawHud(); void reset(); void select(const Ped& p); Ped selected(); void reloadScenarios(); }  // select / selected: the inspector's ped; reloadScenarios: addons came or went
// Weather (weather.cpp, 0.9.2): forced now and persistent; Keep also stops the game's weather update.
namespace weather   { void addItems(int menu); void apply(int i); bool applyName(const std::string& name); void logState(const char* tag); void snowLab(float v); void snowLevelLab(float v); void dumpTypes();
                      void backToNormal(); void reset(); void tick(double now); }
namespace world     { int buildWorld(int timeM); int buildTime(); int buildMission(); void tick(double now); void reset(); void labArea(float r, uint32_t flags); }
// Mission Launcher / Mission Replay (mission.cpp, ported from Menyoo DX12 v3.1.5's MIT source): browse the mission
// catalog (Kerosene\missions.txt), filter/search, launch through the game's MissionReplayService, abort, pause-menu
// stage controls, and live status. Game build 1.0.2.1 only; UI fiber.
namespace mission {
struct Entry {
    std::string chapter, name, description, missionId;
    uint32_t scriptHash = 0;
    bool tutorial = false;      // [Free-Roam Tutorial] entry
    bool nonReplayable = false; // [Non-Replayable Scene] entry
};
void load();                 // reads Kerosene\missions.txt (built-in fallback when missing)
int buildMenu();             // the Mission Launcher page
void tick(double now);       // UI fiber, every frame: poll status and advance pending launches
bool supported(std::string* why = nullptr);
bool busy();
const char* stageName();
int lastError();
int launchedOk();
int abortedCount();
int failures();
int medalsUnlocked();
bool requestLaunch(int index);   // arming/confirmation is done in the menu
bool requestShuffled();          // non-repeating Fisher-Yates draw from the current filter
size_t shufflePoolSize();
size_t shuffleRemaining();
bool pauseAction(int action);    // 0 skip stage, 1 restart stage, 2 restart mission, 3 quit mission
void abort();                    // cancel pending launch and/or quit the active mission replay
void refreshStatus();
std::string status();            // live status line
std::string detail();            // active hash/flags and session counters
std::string engineDetail();      // replay service diagnostics
const std::vector<Entry>& catalog();
std::vector<std::string> chapters();
std::vector<int> filterIndices(const std::string& chapter, const std::string& search);
std::vector<uint32_t> candidatesFor(const Entry& e);  // mission id / hint / _PARENT / script hash candidates
#if !((defined(_WIN32) && defined(_MSC_VER)) || defined(PENGVIN_NATIVE))
void simReset();
void simConfigure(bool supported, bool active, uint32_t activeHash, uint32_t replayFlags, int invokeError, uint32_t resolvedHash);
void simSetStatus(bool active, uint32_t activeHash, uint32_t replayFlags);
void simSetInvoke(int invokeError, uint32_t resolvedHash, int smState, bool mrsFound, bool guidResolved);
void simSetFilter(int chapterIdx, const std::string& search);
int simPauseActionCount();
int simPauseActionAt(int i);
#endif
}
namespace freecam {
int buildMenu();
void tick(double now, float dt);
void drawHud();
bool active();
void setActive(bool on);
void ghost(bool on);
bool ghostOn();
bool position(Vector3* out);  // camera position while active
void recoverAfterReload();
}  // namespace freecam
// Spooner (spooner.cpp, 0.12.0, by Kyuhl, pull request #106; first released as the Spooner addon): Menyoo-style placing
// of objects, vehicles and peds from a free camera.
namespace spooner {
int buildMenu();
void tick(double now, float dt);  // after freecam::tick
void drawHud();
bool active();
void off();                       // leave Spooner Mode now
void recoverAfterReload();
void shutdown();                  // DllMain detach: the game window's messages stop coming to us (no natives)
bool browserShown();              // 0.12.0: the object browser is open (Spooner Mode on, the menu closed)
}  // namespace spooner
// Noclip: fly you (or the vehicle you're in) through everything; really moves you (noclip.cpp).
namespace noclip {
void toggleRow(ui::Menu& m);  // Noclip, Noclip Speed, Noclip Transparency rows (Player menu)
void tick(double now, float dt);
void drawHud();
bool active();
void setActive(bool on);
void off();                   // switch off at once
void recoverAfterReload();
}  // namespace noclip
// First Person: the game's own first-person view (firstperson.cpp). Build 1.0.2.1 only, checked and guarded.
namespace firstperson {
bool supported(std::string* why = nullptr);
bool on();
void set(bool want);
int mode();                     // the game's current view: 0 third person, 2 first person, -1 unknown
std::string status();
void rows(ui::Menu& m);         // First Person, First Person In Vehicles, First Person View (Player menu)
void tick(double now);
void off();                     // switch off and put the game's camera back
void shutdown();                // DllMain detach: put the game back, nothing else
void lab(const std::string& sub);
}  // namespace firstperson
// Named places in Leonida from locations.txt: search, region, category, nearest; teleport, fix and calibrate (locations.cpp).
namespace locations {
void load();
int buildMenu();
int menuId();
bool teleportTo(const std::string& idOrName);  // the menu's teleport, by id (L1234) or exact name (lab, simulator)
std::vector<std::string> ids(const std::string& category);  // every id, or those of one category (lab tpcheck)
// lab tpcheck: teleport to each place of a category (part of its name, "" for all; or one id), stand 1.5 s, and log
// whether you landed and stayed on top. Worker fiber only. Returns the summary line.
std::string check(const std::string& category, int first, int count);
// Places whose name or area contains `query` (all when empty), nearest `from` first, at most `max` (Auto Drive).
struct Place { std::string name; Vector3 pos; };
std::vector<Place> find(const std::string& query, const Vector3& from, size_t max);
}  // namespace locations
namespace bookmarks {
int buildMenu();
void load();
void rememberSpot();  // call right before a teleport of the player: Undo Last Teleport comes back here
void undo();          // Undo Last Teleport
void forgetLastSpot();  // the teleport didn't happen after all (you were put back): drop its undo entry
std::vector<locations::Place> list();  // your saved spots, in order (Auto Drive)
void tickHotkeys();   // UI fiber, every frame: the Teleport to Waypoint and Undo Last Teleport hotkeys
}  // namespace bookmarks
// Teleports that land you safely (teleport.cpp): you're held still while the spot's collision streams in, put on the
// ground (or the water surface), and watched for a moment in case you sink through. Everything that crosses the map
// goes through here: Locations, Teleport to Waypoint, bookmarks, Go to Coordinates, Undo Last Teleport.
namespace teleport {
enum class Mode {
    Ground,  // find the ground under to.x, to.y (to.z, when above 1, is a hint of the height there)
    Exact,   // go to exactly `to` (a spot you stood on): held there until its collision has loaded
};
struct Request {
    Vector3 to{};
    Mode mode = Mode::Ground;
    std::string label;          // "Teleported to <label>"
    bool heading = false;       // face headingRad on arrival
    float headingRad = 0.f;
    bool remember = true;       // Undo Last Teleport comes back to where you were
    bool quiet = false;         // no "Teleported to" notification (the log line is still written)
};
struct Result {
    bool ok = false;     // landed (false: nothing solid there, you were put back where you started)
    bool water = false;  // on a water surface
    float ground = 0.f;  // the ground found (Exact: the spot's height)
    float z = 0.f;       // where the entity was put
    int ms = 0;          // how long finding the ground took
};
bool go(const Request& r);  // posts the job; false (and says why) when it can't start
Result land(Request r);     // the job itself: worker fiber only (waits). lab tpcheck uses it directly
bool busy();
void tick(double now);      // UI fiber, every frame: the watch after a landing
}  // namespace teleport
// Hook-side callers (game.cpp, peds.cpp) pass the hook's entity type.
namespace bodyguards {
inline bool isBodyguard(const Entity& e) { return isBodyguard(toHandle(e)); }
}  // namespace bodyguards
namespace settingsm {
int buildMenu();
void load();
void save();
void rebindHotkey(ui::Hotkey h);        // press the new key for h (Esc: no key; Backspace cancels), as in Settings > Hotkeys
std::string hotkeyValue(ui::Hotkey h);  // "End", "F4 (auto) / RB+Left", "- / LB+Down", "-" (none)
void clearHotkey(ui::Hotkey h);         // its key back to automatic, no pad combo (Right on a hotkey row)
// A key or pad combo a hotkey has, or ViceHook's reload or console key: who names it. For Key Bindings.
bool hotkeyUses(int vk, std::string* who);
bool hotkeyUsesPad(int combo, std::string* who);
}  // namespace settingsm
// Key Bindings (keybinds.cpp, 0.11.0; Gamen0ut's #109): any key, a combination such as Alt+E, or two pad buttons run a
// menu row with the menu closed. UI fiber.
namespace keybinds {
void load();
int buildMenu();          // Settings > Key Bindings
void tick(double now);    // after ui::tick: this frame's keys and pad
// A binding has this key (with these modifiers; -1: with any) or this pad combo: who names it ("Alt+E runs God Mode").
// For the hotkeys and ViceHook's reload key, which can't share a key with a binding.
bool keyUsed(int vk, int mods, std::string* who);
bool padUsed(int combo, std::string* who);
}  // namespace keybinds
// Remember Options (remember.cpp, 0.11.0, from Gamen0ut's #59): the menu's values kept in settings.ini and restored at the
// next start. UI fiber.
// The update check (updates.cpp, 0.11.0): the latest release's tag from git.kerosene.gg, else GitHub, once a start on
// a background thread; the banner's version turns green (up to date) or red (an update is out, with a notification).
namespace updates {
enum class State { Unknown, UpToDate, Outdated };
bool& enabled();              // Settings > Advanced > Check for Updates (update_check)
void tick(double now);        // UI fiber: starts the check a few seconds in, reads its answer
void checkNow();              // check again (the row's action)
State state();
std::string latestText();     // "v0.12.0-alpha", or "" before an answer
std::string status();         // the row's value: "v0.10.2-alpha (up to date)", "checking...", "couldn't check"
bool newer(const std::string& a, const std::string& b);  // version a after b (tests)
bool valid(const std::string& tag);
}  // namespace updates
namespace remember {
bool& enabled();          // Settings > Remember Options
void setEnabled(bool on);
void load();              // settings.ini, before the menus are built
void snapshotDefaults();  // after the menus are built: every static row's value is its default
void changed();           // a row changed in the menu (ui.cpp): write soon
void eachKey(const std::function<void(const std::string&)>& fn);  // every saveable row's key (built pages): for checks
void pageBuilt(int id);   // a dynamic page built its rows (ui.cpp): the first build gives their defaults
void forget();            // Settings > Forget Remembered Options
int count();              // remembered options in settings.ini
void tick(double now);
}  // namespace remember
// Sandbox (sandbox.cpp, 0.12.0, by Gamen0ut, pull request #174; asked for in issue #126): Shockwave, Force Field, Gravity
// Inverter, Vehicle Gun, Car / Ped Rain, Meteor Shower, Ejector Seat, Tornado, Black Hole, Telekinesis, Fire Trail, Freeze /
// Gravity Gun, Chain Explosions, Zombie Mode, Super Punch, Dash, Ignition Touch, Ragdoll Gun, Money Gun, Earthquake,
// Low-Gravity Cars, Ground Slam. UI fiber.
namespace sandbox { int buildMenu(); void tick(double now); void reset(); void recoverAfterReload(); }
namespace selftest  { void tick(double now); }
namespace lab       { void tick(double now); }
namespace anims     { int buildMenu(); }  // scenario animations (animations.cpp)
namespace weapons  {
int buildMenu();
std::vector<uint32_t> carriedList(const Ped& p);  // the weapons on p's body (what its wheel shows)
bool giveTo(const Ped& p, uint32_t weapon);        // worker fiber: one weapon onto p's body (no swap, nothing thrown)
void tick(double now);
std::string inventory(const Ped& p);
void testImpact(int mode);
std::string giveWithFit(uint32_t weapon, int mode);  // lab wfit: one give with an explicit landing mode (0 keep, 1 swap, 2 store)
std::string loadoutState();                         // lab loadout: what you carry, by kind and carry class
std::string carryState(const std::string& arg);     // lab carry [on|off]
// Spawn by Hash (0.12.0): any weapon by its hash.
bool valid(uint32_t weapon);                        // IS_WEAPON_VALID (never Unarmed)
std::string label(uint32_t weapon);                 // its name, "" when Kerosene's list doesn't have it
void giveMe(uint32_t weapon);                       // into your hands, as the Weapons page gives (posts the job)
std::vector<std::pair<uint32_t, std::string>> findWeapons(const std::string& text, size_t most);  // by name: every word
}
// Weapon carry limits and classes (carry.cpp): the game's 2 long guns / 2 handguns / 1 melee. Raising the limits is lab research only.
namespace carry {
constexpr int kMost = 50;  // the game's own ceiling for long guns and handguns
struct Limits { int inventory = 0, longGuns = 0, handguns = 0, third = 0; };
bool supported(std::string* why = nullptr);
bool read(const Ped& p, Limits* out);        // false: not build 1.0.2.1, not a character inventory, or no player
int weaponClass(uint32_t weapon);            // the game's carry class: 3 long gun, 2 handgun, 1 one-of-a-kind (melee), 0 not limited; -1 unknown
bool raise(const Ped& p, int to = kMost);    // only ever raises; true when all three are at least `to`
bool restore(const Ped& p);                  // back to 2 / 2 / 1 with plain writes (nothing carried is taken away)
}  // developer command file (lab.cpp)
// Clothing, hair and cosmetics of the story characters, through their inventory (wardrobe.cpp).
namespace wardrobe {
struct Owned { uint32_t item = 0, slot = 0; bool worn = false; uint64_t guid[2] = {}; };
struct Contents { int inv = -1; uint32_t characterSlot = 0; int male = -1; uint64_t wardrobe[2] = {}; std::vector<Owned> items; };
int inventoryOf(const Ped& p);                                        // -1: not a story character
// worker fiber: the character you are (Jason / Lucia) dressed from their wardrobe, in place (Wear Their Look > Revert).
// keepStory false: an outfit the game holds for them (a mission outfit, or one it composed while they wore someone's look)
// is cleared first (kept for Restore Story Outfit), so the game's next dressing is the wardrobe too.
bool dressFromWardrobe(bool keepStory = true);
std::vector<uint32_t> wornItems(bool* ok = nullptr);  // what the wardrobe of the lead you are says they wear (items); *ok: it could be read
uint32_t heldOutfit();              // the outfit the game holds for the lead you are now (0 none)
void clearHeldOutfit();             // the outfit the game holds for the lead you are cleared (kept for Restore Story Outfit)
void stayUndressedOff(const char* why);  // Stay Undressed off (Restore dresses them as they were)
void recordHeld(bool on);           // off while a look comes off: the outfit the game holds then isn't kept as a story outfit
bool load(const Ped& p, Contents* out, std::string* why, int who = -1); // what a story character owns and wears (who: 1 Jason, 0 Lucia)
int equip(int inv, const uint64_t guid[2], bool on, uint32_t reason = 0);                  // put on / take off an owned item
int buildMenu();
void tick(double now);
void testWear(uint32_t id);  // lab: the menu's wear path
// Spawn by Hash (0.12.0): any piece by its item hash.
int itemKind(uint32_t id);                    // 1 catalog piece, 2 Extra Pieces, 0 unknown to Kerosene (the game may still have it)
std::string itemLabel(uint32_t id);           // its name, "" when Kerosene doesn't know it
std::string itemGroup(uint32_t id);           // its category ("Eyewear"), "" when unknown
void wearItem(const Ped& p, uint32_t id);     // Jason / Lucia you control: their wardrobe; anyone else: their live look (posts the job)
void takeOffItem(const Ped& p, uint32_t id);  // the same, off
std::vector<std::pair<uint32_t, std::string>> findItems(const std::string& text, size_t most);  // by name: every word
bool isStoryCharacter(const Ped& p);      // p is Jason or Lucia (the Wardrobe's own test)
void wearOn(const Ped& p, uint32_t id);   // one catalog piece onto any ped's live look (posts the job)
void testRemove(uint32_t id);  // the menu's take-off path (simulator)
// Clothing for any ped (0.10.0, GitHub issue #1): the Ped Clothing page, and whose clothes it changes.
int pedClothingMenu();
void pedClothingFor(const Ped& p, const std::string& who);  // who: shown name ("" = the model's name)
// The live pages' jobs on a given ped (lab, simulator): each posts a job, like the rows.
void testPedWear(const Ped& p, uint32_t id);
void testPedTakeOff(const Ped& p, uint32_t id);
void testPedStrip(const Ped& p);
void testPedRestore(const Ped& p);
void testPedKeep(const Ped& p, bool on);
bool testPedSaveOutfit(const Ped& p, int slot);
std::string testPedOutfitValue(const Ped& p, int slot);  // outfit slot `slot` as saved in outfits.ini ("" none)
void testSelfWearOutfit(int slot);                        // Wear Outfit on you, from the Wardrobe as a model
void testPedWearOutfit(const Ped& p, int slot);
void testDressLikeMe(const Ped& p);
int testPedState(const Ped& p, int what);  // 0 saved pieces (-1 none), 1 pieces Kerosene put on, 2 peds with state
void testPedLook(const Ped& p, int index);  // Character Looks: look `index` of its model on the ped (posts the job)
// Saved NPCs (Peds, 0.10.1): people saved with their model and exact outfit, the Outfits way, in Kerosene\saved_npcs.ini.
constexpr int kSavedNpcs = 20;                             // slots at first; Add More Slots adds 10 (0.11.0)
int savedNpcSlots();                                       // how many slots there are now (saved_npcs.ini count)
void addSavedNpcSlots();                                   // 10 more, up to 200
bool saveNpc(const Ped& p, int slot, std::string* what);  // worker fiber (waits); slot 1..savedNpcSlots(); what: who and what was saved, or why not
uint64_t savedNpcModel(int slot);                          // 0: the slot is empty
std::string savedNpcSummary(int slot);                     // "Name: 12 pieces", "" when empty
std::string savedNpcLabel(int slot);                       // "Name, look 12" for the row's value, "" when empty
void dressSavedNpc(const Ped& p, int slot);                // worker fiber: p (of the slot's model) in the saved outfit
void becomeSavedNpc(int slot);                             // worker fiber: you become the slot's model, in its outfit
bool clearSavedNpc(int slot);                              // empties the slot (false: saved_npcs.ini couldn't be written)
void wearCharacterLook(const Ped& p, int index);  // worker fiber: look `index` of p's model on p (Character Looks)
void becomeInLook(uint64_t model, int index);     // worker fiber: you become `model`, in its look `index`
void becomeCopyOf(const Ped p);                            // worker fiber: you become a copy of p (its model and outfit); p stays
int testPedLastLook(const Ped& p);          // the look Kerosene last put on it (-1 none since)
std::string testStoryOutfit();                         // what Save Current As Outfit saves for Jason / Lucia
void testApplyStoryList(const std::string& list);      // Wear Outfit with that list (posts the job)
void testRestoreStoryOutfit();                         // Restore Story Outfit (posts the job)
// The restore failsafe's side (failsafe.cpp, 0.12.0).
bool buildKey(const Ped& p, uint32_t item, metaped::PieceKey* k);  // a key for a piece whose record holds none (the Wardrobe's key builder)
bool wearExactly(const Ped& p, const std::vector<metaped::Worn>& want, const std::string& who, std::vector<metaped::Worn>* left);  // worker: 1:1
}
// The live look of any ped through the game's MetaPed code (metaped.cpp, 0.9.2, issue #13): its component categories,
// and clothes off the ped you control. Build 1.0.2.1 only: signature-checked, every call guarded, off after a fault.
namespace metaped {
struct StripResult {
    bool ok = false;                  // the removal ran (or there was nothing to remove)
    bool base = false;                // the ped has both body layers (basetops, basebottoms): clothing can come off
    bool baseKept = true;             // and they're still there afterwards
    bool bodyAssumed = false;         // no body layers listed, but the caller knows the body is there (a story character)
    std::vector<uint32_t> seen;       // every category the ped had before (for the log)
    std::vector<uint32_t> requested;  // the categories sent for removal
    std::vector<uint32_t> removed;    // gone at the last look (about 4 s later)
    std::vector<uint32_t> returned;   // back again at the last look
    std::vector<uint32_t> leftOn;     // clothing left on a ped with no body under it
    std::string why;                  // when !ok
};
struct Component { uint32_t cat = 0; uint64_t def = 0; };  // a category, and which piece fills it (its definition)
bool supported(std::string* why = nullptr);
bool read(const Ped& p, std::vector<uint32_t>* categories, std::string* why = nullptr);  // the ped's component categories now
bool look(const Ped& p, std::vector<Component>* components, std::string* why = nullptr);  // and which piece is in each
bool differs(const std::vector<Component>& a, const std::vector<Component>& b);          // a piece came, went or changed
std::vector<uint32_t> cats(const std::vector<Component>& components);
int clothing(const std::vector<uint32_t>& categories);  // clothing and accessory categories in it (what Take Off Everything takes)
bool canDress(std::string* why = nullptr);
// The game dresses p in these items, in place, as one look (none: in its own record of its look); asynchronous.
bool dress(const Ped& p, const std::vector<uint32_t>& items, std::string* why = nullptr);
bool remove(const Ped& p, const std::vector<uint32_t>& categories, std::string* why = nullptr);
StripResult plan(const std::vector<uint32_t>& categories, bool bodyKnown = false);  // what would come off (requested, base, leftOn): no game calls
StripResult strip(const Ped& p, bool bodyKnown = false);              // worker fiber (waits ~4 s): every clothing category off, then checked
// One piece onto any ped (0.10.0, GitHub issue #1): the game's 12-byte item key for that ped's body, loaded, then put on.
struct PieceKey { uint64_t lo = 0; uint32_t hi = 0; int gender = -1; };
bool canWear(std::string* why = nullptr);
// pack 0: the item's default pack (0x44E21C90); another pack keeps a piece from the game's own packs.
bool pieceKey(const Ped& p, uint32_t item, PieceKey* out, std::string* why = nullptr, uint32_t pack = 0);  // false: no such piece for this body
// Every piece on the ped: its item and category, and its key when the game's record of it holds a valid one (keyAt >= 0).
struct Worn { uint32_t item = 0, cat = 0; uint64_t def = 0; PieceKey key; int keyAt = -1; };
bool worn(const Ped& p, std::vector<Worn>* out, std::string* why = nullptr);
// The raw bytes behind every piece (lab `mped raw`, 0.12.1): the component's entry (0x28 bytes), the record the entry points to
// (0x60 bytes) and the piece's definition (0x60 bytes). For pieces whose record holds no key `worn` can read.
struct RawPiece { uint32_t item = 0, cat = 0; uint64_t def = 0, rec = 0; uint8_t entry[0x28] = {}; uint8_t record[0x60] = {}; uint8_t definition[0x60] = {}; bool haveRecord = false, haveDef = false; };
bool rawPieces(const Ped& p, std::vector<RawPiece>* out, std::string* why = nullptr);
bool removeItem(const Ped& p, uint32_t item, std::string* why = nullptr);  // one piece off by its item (RemoveMetaPedItem), any ped
int bodyGender(const Ped& p);              // the gender value the game builds this body's item keys with (-1 unknown)
uint64_t pedObject(const Ped& p);          // the ped's object (CPed*) from its reference; 0 when unknown (Body Shape)
bool buildPart(uint32_t category);         // of the body parts, the ones only a fresh build changes: head, body layers, full body (0.11.1)
bool bodyPart(uint32_t category);          // body layers, head, eyes, teeth, lashes, nails, a story model's skin tone and make-up: never listed or taken off
bool hair(uint32_t category);              // hair and beards (a ped's own hair may have no key: only replaced, never just taken off)
bool listable(uint32_t category);          // clothing, accessories, hair and beards: a piece in it can be listed and taken off without baring the body
bool covers(uint32_t category);            // clothing that covers the body (only taken off a ped with a body under it)
int itemFits(uint32_t item, int gender);   // 1: the item has a version for that body (the game's key builder), 0 no, -1 unknown
int pieceLoaded(const PieceKey& k);                                  // 1 loaded, 0 not yet, -1 unavailable
bool requestPiece(const PieceKey& k, std::string* why = nullptr);    // ask the game to load it (nothing waits in the game)
bool wearPiece(const Ped& p, const PieceKey& k);                     // a loaded piece on, through the game's script command
void removePiece(const Ped& p, uint32_t item);                       // an item off, through the game's script command
bool hasBody(const std::vector<uint32_t>& categories);               // both body layers (basetops + basebottoms, or a story model's bodyuppers + bodylowers)
std::string name(uint32_t category);          // "tshirts", or the hash
std::string list(const std::vector<uint32_t>& categories);
}  // namespace metaped
// Restore Character (Failsafe) (failsafe.cpp, 0.12.0; #149, discussion #140, #101): a restore point per lead, taken when
// a session starts and before its first change, only from a whole look (a head and a body), kept in restore_point.ini;
// and a restore from it that works when the character is invisible and nothing else brings them back.
// Reset Kerosene (reset.cpp, 0.12.0, issue #101 by tomycrosound): Settings > Reset Kerosene: every setting back to its
// default (the settings files moved to Kerosene\backup, Kerosene reloaded) and Jason and Lucia back as they were.
namespace resetkero {
int buildMenu();
void testArmReset();  // the simulator: forget a first press and a running reset
}  // namespace resetkero
namespace failsafe {
void tick(double now);                    // UI fiber, every frame: a look every few seconds until each lead's point is taken, then nothing
void beforeChange(const char* what);      // any fiber: a change to the lead you play is about to happen (the first one is kept before)
int health(const Ped& p, int w);          // lead w (1 Jason, 0 Lucia) on p: 1 head and body there, 0 missing, -1 can't tell now
bool broken();                            // the lead you play has no head or no body
void repair(int w, const Ped& p);         // worker: the head and body back on (by key, else their own look 0), bounded
bool restoreNow(int w, bool golden);      // worker: the whole restore here, in the current job (w -1: the lead you play)
void restore(int w, bool golden);         // posts the restore (one at a time)
void restoreBoth();
bool havePoint(int w);                    // a restore point is kept for lead w (1 Jason, 0 Lucia)
int restoreBothNow(bool golden);          // worker: both leads back (golden: their first good points first), ending on the one you play (or Match Body swapped you from); how many
void saveCurrent();                       // Save Current As Restore Point
int buildMenu();                          // the page (made once; Model Changer and the Wardrobe link to it)
void testReset();                         // the simulator: a new session
}  // namespace failsafe
// Body Shape (bodyshape.cpp, 0.10.0, Wardrobe > Body Shape): Jason's and Lucia's body sliders, size, face shape, clothes
// fit and bounce. From the Modmee Character Editor by Modmee (with its author's permission), built on the research of
// KLVS and Z-ROX; the body controls' names from SixNG by holdmysocks. Build 1.0.2.1 only, every call guarded.
namespace bodyshape {
int buildMenu();                       // the Body Shape page (linked from the Wardrobe)
bool supported(std::string* why = nullptr);
void tick(double now);                 // UI fiber, every frame: holds what is set (nothing when nothing is)
void off();                            // Unload Kerosene: the character's own body back, settings saved
void resetAll();                       // Reset Kerosene: both characters' own body, size, face, fit and bounce (saved)
void shutdown(bool processExit);       // DllMain detach: our pose callbacks off (no game calls; waits unless the game is exiting)
void simSet(bool on, int who);         // the simulator only: the menu acts as if the game were there (who 0 Jason, 1 Lucia)
}  // namespace bodyshape
// Character looks (looks.cpp, 0.10.0, pull request #26 by dschmidt10): any ped in one of its own model's looks
// (outfit:<model>#look=N), including looks the game never picks at random (cs_mandy's look 1). Build 1.0.2.1 only:
// signature-checked, every call guarded, off after a fault.
namespace looks {
enum class Result { Done, Unsupported, NoPed, NoLooks, NoSuchLook, NotLoaded, Refused, Faulted };
const char* text(Result r);
bool supported(std::string* why = nullptr);
// The ids of the looks of p's model, in the game's order (look 0 first); read once per model. Empty: none of its own.
bool list(const Ped& p, std::vector<uint32_t>* ids, std::string* why = nullptr);
int count(const Ped& p, std::string* why = nullptr);                // how many; -1 when they can't be read
Result wear(const Ped& p, int index, std::string* why = nullptr);  // worker fiber: waits (up to ~8 s) until it's on
// Wear Their Look (0.11.0): look `index` of another model's (donor) put on p, who stays the same ped (Jason or Lucia).
Result wearFrom(const Ped& p, uint64_t donor, int index, std::string* why = nullptr);  // worker fiber
int countOf(const Ped& p, uint64_t donor, std::string* why = nullptr);                // the donor's looks; -1 unreadable
// The looks of p's model whose files are in now (worn by a ped near you, or put on lately): the ones worth trying first.
bool loaded(const Ped& p, std::vector<int>* indices, std::string* why = nullptr);
// Kit pins (0.12.0): ask for look 0 of ped model `model`, which registers that model's kit with the game (as a ped of it
// does), so the clothing items the kit defines can be loaded by key (RE: 0x02795A70 / 0x027A35B0). 1 asked, 0 the model
// has no look or isn't in the game's model list, -1 unavailable. Asked again every few seconds to keep the kit registered.
int pinKit(uint64_t model, std::string* why = nullptr);
#if !(defined(_WIN32) && defined(_MSC_VER))
extern std::set<uint64_t> simPinned;               // simulator: models asked for (the test registers their items)
extern std::function<void(uint64_t)> simPin;
#endif
}  // namespace looks
// One Kerosene per game (instance.cpp): copies of Kerosene in the same game elect one that runs; the others wait.
// Addons (addons.cpp, 0.10.0, pull request #30 by NaVAWU): other plugins that add pages to the menu through
// include\kerosene_addon.h.
namespace addons {
struct Module {
    KeroseneAddonInfoFn info;
    KeroseneAddonInitFn init;
    KeroseneAddonShutdownFn shutdown;  // may be null
    uint64_t base;                     // module base address: one addon per module
    std::string file;
};
int buildMenu();                         // the Addons page
int settingsMenu();                      // Settings > Advanced > Addon Settings (after buildMenu)
int known();                             // addons Kerosene knows of (loaded, or switched off): the main menu lists Addons then
bool load(const Module& m);              // UI fiber: info, then init; false if the addon was rejected
void tick(double now, float dt);         // UI fiber, every frame: the addons' tick functions
void reap(const std::vector<uint64_t>& present);  // addons whose module is no longer loaded are switched off
#ifdef _WIN32
void found(HMODULE m, const std::wstring& path);  // the module scan: loads m if it exports kerosene_addon_init
#endif
void shutdown();                         // Kerosene is unloading: call every addon's shutdown
void entitySpawned(int kind, uint64_t model, const Entity& e);  // a ped (KEROSENE_ENTITY_PED) or vehicle Kerosene created; any fiber
void playerModelChanged(uint64_t from, uint64_t to);          // any fiber
std::vector<std::string> dataLines(int kind);                  // lines of active addons: 0 vehicles, 1 peds, 2 scenarios, 3 locations
std::vector<std::pair<std::string, std::string>> themeSources();  // active addons: {id, name}
void event(uint32_t type);                                       // an event without data (KEROSENE_EVENT_*); any fiber
void teleported(Vector3 at, bool water);                         // any fiber
void readSettings(const util::Ini& ini);   // settings.ini: addons_enabled, addon_job_cap, addon_disabled
void writeSettings(util::Ini& ini);
}  // namespace addons
namespace instance {
bool waitForTurn();          // UI fiber, before anything else: returns once this copy runs the game (WAITs meanwhile)
bool heartbeat(double now);  // UI fiber, every frame: false when another copy took the game over (then wait again)
bool owner();                // this copy runs the game
bool otherCopyOwns();        // any thread: another copy runs the game now (a hot reload's new copy)
void rescan();               // UI fiber: look for new plugins now
void release();              // DllMain detach: give the game back
std::string status();        // Diagnostics
}  // namespace instance
// Entity creation: Kerosene's own path (finds the game's TLS slot itself), then ViceHook's spawn* as fallback.
// Spawn by Hash (hashspawn.cpp, 0.12.0, Spawner > Spawn by Hash): anything the game has by its hash or name: vehicles,
// peds (spawn or become), objects, clothing (wear), vehicle parts (fit), weapons (give), vehicle presets (apply).
namespace hashspawn {
enum { kAuto = 0, kVehicle, kPed, kObject, kClothing, kPart, kWeapon, kPreset };
int buildMenu();          // the page (created once; other pages link to it)
void preset(int kind);    // a link's Type ("Wear by Hash": kClothing)
// The simulator.
std::string testParse(const std::string& s);  // "0x8AB4E6C3", "0x...16", "name:banshee", "bad", "empty"
void testSet(const std::string& text, int kind);
int testFoundKind();
std::string testFoundLabel();
std::string testFoundWhy();
size_t testResults();
size_t testRecent();
size_t testObjects();
}  // namespace hashspawn
namespace vspawn {
bool vehicle(uint64_t key, Vector3 pos, float heading, Vehicle* out, std::string* why);
bool ped(uint64_t key, Vector3 pos, float heading, Ped* out, std::string* why);
bool object(uint64_t key, Vector3 pos, Object* out, std::string* why);  // 0.12.0: a prop (Spawn by Hash)
bool giveItem(const Ped& p, uint32_t item, int count, std::string* why);
bool giveItemRaw(const Ped& p, uint32_t item, uint64_t c3, uint64_t c4, uint64_t c5, std::string* why);              // waits: worker fiber only
int slot();
}
