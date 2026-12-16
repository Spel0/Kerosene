// Kerosene - Mission Launcher and Mission Replay (0.12.1-alpha feature branch).
//
// Ported from Menyoo DX12 v3.1.5's mission replay implementation (MIT License):
//   Copyright (c) 2026 joeplenty
//   https://github.com/joeplenty/menyoo-dx12 (tag v3.1.5)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
// documentation files (the "Software"), to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
// to permit persons to whom the Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of
// the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
// THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
// CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//
// What this does (game build 1.0.2.1 only):
//  - Mission Launcher (Mission > Mission Launcher): every catalog mission from Kerosene\missions.txt (generated from
//    Menyoo DX12's names.json), chapter filter, text search, launch with confirmation, non-repeating shuffle bag,
//    abort/quit, pause-menu stage controls, and live status.
//  - Replay: Menyoo v3.1.5's Schema v30 direct in-VM call to MissionReplayService::StartReplayAsync::MoveNext, inside
//    the story script thread's VM context and GC scope (with RestoreThread before GcScopeExit on every exit path).
//    Candidate hashes cover the mission id, all catalog ids sharing the script hash, _PARENT-stripped ids and the
//    script hash; ResolveMissionGuidFromHash picks the concrete GUID, then StartReplayAsync runs asynchronously.
//  - Status polls get_active_mission_hash() and get_mission_replay_flags() read-only (bit 0 = Replay Sandbox live),
//    with timeouts and error reporting; active mission controls dispatch the official Pause-channel UI events.
#include "kerosene.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>

#include "missions_default.inc"

namespace mission {
namespace {

bool isUnsafeScriptName(const std::string& name) {
    const std::string low = util::lower(util::trim(name));
    if (low.empty() || low == "main") return true;
    static const char* const kBlocked[] = {"startup", "main", "pause", "ui_", "app_", "net_", "mp_", "debug_"};
    for (const char* p : kBlocked)
        if (low.rfind(p, 0) == 0) return true;
    return false;
}

uint32_t parseHash(const std::string& raw) {
    std::string s = util::trim(raw);
    if (s.empty()) return 0;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s = s.substr(2);
    char* end = nullptr;
    const unsigned long long v = strtoull(s.c_str(), &end, 16);
    if (end == s.c_str() || *end != 0) return 0;
    return uint32_t(v);
}

bool parseCatalog(const std::vector<std::string>& lines, std::vector<Entry>* out) {
    out->clear();
    for (const std::string& raw : lines) {
        const std::string line = util::trim(raw);
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> p = util::split(line, '|');
        if (p.size() < 5) continue;
        Entry e;
        e.chapter = util::trim(p[0]);
        e.name = util::trim(p[1]);
        e.scriptHash = parseHash(p[2]);
        e.missionId = util::trim(p[3]);
        std::string desc = util::trim(p[4]);
        for (size_t i = 5; i < p.size(); ++i) desc += "|" + util::trim(p[i]);
        e.description = desc;
        if (e.name.empty() || e.scriptHash == 0) continue;
        if (e.chapter.empty()) e.chapter = "Story";
        e.tutorial = e.description.find("[Free-Roam Tutorial]") != std::string::npos || e.name.rfind("FT_", 0) == 0;
        e.nonReplayable = e.description.find("[Non-Replayable Scene]") != std::string::npos;
        out->push_back(e);
    }
    return !out->empty();
}

std::vector<Entry> g_catalog;
std::vector<std::string> g_chapters{"All"};
std::map<uint32_t, std::vector<std::string>> g_hints;
std::string g_search;
int g_chapterIdx = 0;

void appendCandidate(std::vector<uint32_t>& out, uint32_t hash) {
    if (!hash || out.size() >= 8) return;
    if (std::find(out.begin(), out.end(), hash) != out.end()) return;
    out.push_back(hash);
}

void appendMissionIdCandidate(std::vector<uint32_t>& out, const std::string& raw) {
    const std::string id = util::lower(util::trim(raw));
    if (id.empty()) return;
    appendCandidate(out, util::joaat(id.c_str()));
    if (id.size() > 7 && id.compare(id.size() - 7, 7, "_parent") == 0)
        appendCandidate(out, util::joaat(id.substr(0, id.size() - 7).c_str()));
}

std::vector<uint32_t> candidatesOf(const Entry& e) {
    std::vector<uint32_t> out;
    appendMissionIdCandidate(out, e.missionId);
    const auto it = g_hints.find(e.scriptHash);
    if (it != g_hints.end())
        for (const std::string& id : it->second) appendMissionIdCandidate(out, id);
    appendCandidate(out, e.scriptHash);
    return out;
}

uint8_t chapterNumber(const std::string& chapter) {
    const std::string low = util::lower(util::trim(chapter));
    if (low.find("chapter 2") != std::string::npos || low == "2") return 2;
    if (low.find("chapter 3") != std::string::npos || low == "3") return 3;
    if (low.find("chapter 4") != std::string::npos || low == "4") return 4;
    if (low.find("chapter 5") != std::string::npos || low == "5") return 5;
    return 1;
}

int chapterRank(const std::string& chapter) {
    const std::string low = util::lower(util::trim(chapter));
    for (int n = 1; n <= 5; ++n)
        if (low.find("chapter " + std::to_string(n)) != std::string::npos || low == std::to_string(n)) return n;
    return 99;
}

struct ShuffleBag {
    std::vector<size_t> order;
    size_t cursor = 0;
    uint64_t seed = 0x9E3779B97F4A7C15ull;

    void reset() { order.clear(); cursor = 0; }
    size_t next(size_t len) {
        if (len == 0) return size_t(-1);
        if (order.size() != len || cursor >= len) {
            order.resize(len);
            for (size_t i = 0; i < len; ++i) order[i] = i;
            for (size_t i = len; i-- > 1;) {
                seed = seed * 6364136223846793005ull + 1442695040888963407ull;
                const size_t j = size_t((seed >> 33) % (i + 1));
                std::swap(order[i], order[j]);
            }
            cursor = 0;
        }
        return order[cursor++];
    }
    size_t remaining(size_t len) const { return order.size() != len ? len : len - std::min(cursor, len); }
};
ShuffleBag g_bag;

// ---- launch state machine -------------------------------------------------------------------------------------
enum class Stage : uint8_t { Idle, PreClean, Invoke, Verify };

struct Job {
    Stage stage = Stage::Idle;
    int index = -1;
    std::string label;
    uint32_t scriptHash = 0;
    uint32_t missionIdHash = 0;
    uint32_t chapterGate = 0;
    uint32_t candidates[8] = {};
    int candidateCount = 0;
    int ticks = 0;
    bool quitSent = false;
    int directSmState = -99;
};

struct Diag {
    bool mrsFound = false;
    bool guidResolved = false;
    int smState = -99;
    int errorCode = 0;
    int medalsUnlocked = 0;
    int launchedOk = 0;
    int aborted = 0;
    int failures = 0;
    int pauseActionsOk = 0;
    uint32_t resolvedHash = 0;
};

struct InvokeOut {
    uint32_t resolvedHash = 0;
    int smState = -99;
    int error = 0;
    bool mrsFound = false;
    bool guidResolved = false;
};

Job g_job;
Diag g_diag;
bool g_baselineCaptured = false;
uint32_t g_baselineActiveHash = 0;
uint32_t g_activeHash = 0;
uint32_t g_replayFlags = 0;
bool g_havePoll = false;
double g_nextPoll = 0;
std::string g_lastErrorText;
int g_lastErrorCode = 0;
std::string g_lastLaunchedLabel;
int g_armedKind = 0;  // 1 catalog mission, 2 shuffled launch
int g_armedIndex = -1;
double g_armedUntil = 0;
bool g_abortPending = false;
double g_abortUntil = 0;

const char* errorText(int code) {
    switch (code) {
        case 1: return "game replay service unavailable on this build";
        case 2: return "main story script thread not found (be in story mode / free roam)";
        case 3: return "story script import table not found";
        case 4: return "MissionReplayService type not found";
        case 5: return "script VM context not found";
        case 6: return "story tick callback not found";
        case 7: return "MissionReplayService not found";
        case 8: return "MissionReplayService is busy";
        case 9: return "mission GUID couldn't be resolved (unknown mission hash?)";
        case 10: return "StartReplayAsync returned an unexpected state";
        case 11: return "the game didn't start the replay (timeout)";
        case 12: return "a game call faulted; Mission Launcher is off until you restart";
        default: return "unknown error";
    }
}

// Mission gate hashes used for in-memory medal pre-seeding (build 1.0.2.1).
constexpr uint32_t kMissionGateProlo = 0x62131F35u;
constexpr uint32_t kMissionGateChase = 0x03DA4607u;
constexpr uint32_t kMissionGateCh2 = 0x3C9B93B4u;
constexpr uint32_t kMissionGateCh3 = 0x44457A80u;
constexpr uint32_t kMissionGateCh4 = 0x2625203Au;
constexpr uint32_t kMissionGateCh5 = 0x5F04E6E1u;

// ---- engine bridge: real game memory on MSVC Windows and PengVIn's native Linux port, simulator hooks elsewhere
#if defined(PENGVIN_NATIVE)
#define KEROSENE_MISSION_TRY PV_TRY
#define KEROSENE_MISSION_EXCEPT(...) PV_EXCEPT(__VA_ARGS__)
#elif defined(_WIN32) && defined(_MSC_VER)
#define KEROSENE_MISSION_TRY __try
#define KEROSENE_MISSION_EXCEPT(...) __except(__VA_ARGS__)
#endif

#if (defined(_WIN32) && defined(_MSC_VER)) || defined(PENGVIN_NATIVE)

// Game build 1.0.2.1 (PE timestamp 1794606036, image size 0x0B06D000), from Menyoo DX12 v4.2.3's rvas.json and
// v3.1.5's Schema v30 replay layout. Every call is gated on the build stamp + image size and guarded reads/calls.
constexpr uint32_t kImageSize = 0x0B06D000u;
constexpr uint64_t kGScrThreads = 0x09DF7858;
constexpr uint32_t kScriptHashMain = 0x5B5EEFFEu;
constexpr uint64_t kScrThreadProgramPtr = 0x270;
constexpr uint64_t kScrThreadScriptHash = 0x2B8;
constexpr uint64_t kScrThreadState = 0x344;
constexpr uint64_t kScrThreadTickCbHandle = 0x2B0;
constexpr uint64_t kScrProgTypesPtr = 0x30;
constexpr uint64_t kScrProgImportsCnt = 0x144;
constexpr uint64_t kScrProgImportsPtr = 0x148;
constexpr uint32_t kScrProgHashImp01 = 0x08D17348u;
constexpr uint32_t kScrProgHashImp03 = 0x17CA1D94u;
constexpr uint32_t kScrTypeIdMissionReplay = 0x4861u;
constexpr uint32_t kScrPcStoryTickSteady = 0x0003652Du;
constexpr uint32_t kScrPcResolveMissionGuid = 0x00049A45u;
constexpr uint32_t kScrPcStartReplayMovenext = 0x007A1FFEu;
constexpr uint64_t kGScrTypeMapCap = 0x0AAE3870;
constexpr uint64_t kGScrTypeMapPtr = 0x0AAE3878;
constexpr uint64_t kFnScrGcScopeEnter = 0x000644B10;
constexpr uint64_t kFnScrGcScopeExit = 0x000644920;
constexpr uint64_t kFnScrVmSwitchThread = 0x00066080;
constexpr uint64_t kFnScrVmRestoreThread = 0x00065FD0;
constexpr uint64_t kFnScrGcHandleResolve = 0x0001540FD0;
constexpr uint64_t kFnScrVmInvokeMethod = 0x00051860;
constexpr uint64_t kFnGetActiveMissionHash = 0x0289E1E0;
constexpr uint64_t kFnGetMissionReplayFlags = 0x014EAB50;
constexpr uint64_t kFnDispatchUiScriptEvent = 0x01B96760;
constexpr uint64_t kFnStatIdIsUnlocked = 0x0332FAD0;
constexpr uint64_t kFnStatIdSetInt = 0x0332F990;
constexpr uint64_t kGUiScriptEventMgr = 0x074FC240;
constexpr uint32_t kUiEventChannelPause = 0x01C46AD2u;
constexpr uint32_t kUiEventItemSelected = 0xB841988Cu;
constexpr uint32_t kUiEventSkipStage = 0xB0D1F534u;
constexpr uint32_t kUiEventRestartStage = 0x1BA4EF77u;
constexpr uint32_t kUiEventRestartMission = 0x686063B4u;
constexpr uint32_t kUiEventQuitMission = 0xC9738CD6u;
constexpr uint32_t kStatBaseHighestMedal = 0x88B7A27Fu;

struct ScrFnDesc16 {
    uint32_t fn_pc;
    uint32_t flags;
    uint64_t prog_ptr;
};
static_assert(sizeof(ScrFnDesc16) == 16, "ScrFnDesc16 layout");

struct alignas(16) StartReplaySM {
    int32_t state;
    uint32_t pad_04;
    uint64_t builder_box;
    uint64_t builder_task;
    uint64_t mrs_ptr;
    uint8_t mission_guid[16];
    uint64_t cancel_token;
    uint64_t awaiter1;
    uint64_t awaiter2;
    uint64_t pad_48;
};
static_assert(sizeof(StartReplaySM) == 0x50, "StartReplaySM layout");

struct UiScriptEventPayload {
    uint32_t event_type_hash;
    uint32_t int_param;
    uint32_t hash_param;
    uint32_t pad_0c;
    uint32_t data_hash;
    uint32_t pad_14;
};
static_assert(sizeof(UiScriptEventPayload) == 24, "UiScriptEventPayload layout");

struct CStatId {
    uint32_t base_hash;
    uint32_t perm_hash;
    uint32_t prefix_hash;
};
static_assert(sizeof(CStatId) == 12, "CStatId layout");

uint64_t g_base = 0;
int g_buildState = 0;  // 0 unchecked, 1 ok, -1 unavailable
bool g_faulted = false;
std::string g_buildWhy;

bool readable(uint64_t p, size_t n) {
    if (p < 0x10000 || p + n < p) return false;
    MEMORY_BASIC_INFORMATION mi;
    for (uint64_t q = p & ~uint64_t(0xFFF); q < p + n; q += 0x1000)
        if (!VirtualQuery(reinterpret_cast<const void*>(q), &mi, sizeof mi) || mi.State != MEM_COMMIT ||
            (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & 0xEE))
            return false;
    return true;
}
bool peek(uint64_t p, void* out, size_t n) {
    if (!readable(p, n)) return false;
    KEROSENE_MISSION_TRY {
        memcpy(out, reinterpret_cast<const void*>(p), n);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool r8(uint64_t p, uint8_t* v) { return peek(p, v, 1); }
bool r16(uint64_t p, uint16_t* v) { return peek(p, v, 2); }
bool r32(uint64_t p, uint32_t* v) { return peek(p, v, 4); }
bool ri32(uint64_t p, int32_t* v) { return peek(p, v, 4); }
bool r64(uint64_t p, uint64_t* v) { return peek(p, v, 8); }

uint64_t splitmix64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}

bool checkBuild() {
    if (g_buildState) return g_buildState > 0;
    g_buildState = -1;
    g_base = reinterpret_cast<uint64_t>(getGameBase());
    uint32_t pe = 0, stamp = 0, size = 0;
    if (!g_base || !peek(g_base + 0x3C, &pe, 4) || pe < 0x40 || pe > 0x1000 || !peek(g_base + pe + 8, &stamp, 4) ||
        !peek(g_base + pe + 0x18 + 0x38, &size, 4)) {
        g_buildWhy = "the game image can't be read";
        return false;
    }
    if (stamp != KEROSENE_GAME_BUILD || size != kImageSize) {
        g_buildWhy = util::fmt("needs game build 1.0.2.1 (this one is %08X)", stamp);
        return false;
    }
    g_buildState = 1;
    util::log("mission: bound (image %llX)", static_cast<unsigned long long>(g_base));
    return true;
}

bool engSupported(std::string* why) {
    if (g_faulted) {
        if (why) *why = "switched off after a fault";
        return false;
    }
    const bool ok = checkBuild();
    if (!ok && why) *why = g_buildWhy;
    return ok;
}

bool guardedActiveHash(uint32_t* out) {
    KEROSENE_MISSION_TRY {
        using Fn = uint32_t(__fastcall*)();
        *out = reinterpret_cast<Fn>(g_base + kFnGetActiveMissionHash)();
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedReplayFlags(uint32_t* out) {
    KEROSENE_MISSION_TRY {
        using Fn = uint32_t(__fastcall*)();
        *out = reinterpret_cast<Fn>(g_base + kFnGetMissionReplayFlags)();
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedDispatch(uint64_t mgr, uint32_t channel, const UiScriptEventPayload* payload, uint8_t* ret) {
    KEROSENE_MISSION_TRY {
        using Fn = uint8_t(__fastcall*)(const void*, uint32_t, const UiScriptEventPayload*);
        *ret = reinterpret_cast<Fn>(g_base + kFnDispatchUiScriptEvent)(reinterpret_cast<const void*>(mgr), channel, payload);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedStatUnlocked(const CStatId* id, uint8_t* ret) {
    KEROSENE_MISSION_TRY {
        using Fn = uint8_t(__fastcall*)(const CStatId*);
        *ret = reinterpret_cast<Fn>(g_base + kFnStatIdIsUnlocked)(id);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedStatSetInt(const CStatId* id, int32_t value, uint64_t flags, uint8_t* ret) {
    KEROSENE_MISSION_TRY {
        using Fn = uint8_t(__fastcall*)(const CStatId*, int32_t, uint64_t);
        *ret = reinterpret_cast<Fn>(g_base + kFnStatIdSetInt)(id, value, flags);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool engPoll(uint32_t* activeHash, uint32_t* flags) {
    if (g_faulted || !checkBuild()) return false;
    if (!guardedActiveHash(activeHash) || !guardedReplayFlags(flags)) {
        g_faulted = true;
        util::log("mission: status poll faulted; Mission Launcher is off until you restart");
        return false;
    }
    return true;
}

int unlockOneMedal(uint32_t missionHash) {
    if (!missionHash) return 0;
    CStatId id{kStatBaseHighestMedal, 0, missionHash};
    uint8_t unlocked = 0;
    if (guardedStatUnlocked(&id, &unlocked) && unlocked != 0) return 0;
    uint8_t ok = 0;
    if (guardedStatSetInt(&id, 1, 1, &ok) && ok != 0) return 1;
    return 0;
}

int engUnlockMedals(const uint32_t* candidates, int count, uint32_t chapterGate) {
    if (g_faulted || !checkBuild()) return 0;
    int n = 0;
    n += unlockOneMedal(kMissionGateProlo);
    n += unlockOneMedal(kMissionGateChase);
    if (chapterGate) n += unlockOneMedal(chapterGate);
    for (int i = 0; i < count; ++i) n += unlockOneMedal(candidates[i]);
    return n;
}

int engPauseAction(int action) {
    if (g_faulted || !checkBuild()) return 0;
    uint32_t hash = 0;
    switch (action) {
        case 0: hash = kUiEventSkipStage; break;
        case 1: hash = kUiEventRestartStage; break;
        case 2: hash = kUiEventRestartMission; break;
        case 3: hash = kUiEventQuitMission; break;
        default: return 0;
    }
    uint64_t mgr = 0;
    if (!r64(g_base + kGUiScriptEventMgr, &mgr) || mgr <= 0x10000) {
        util::log("mission: pause action %d: UI script event manager not found", action);
        return 0;
    }
    const UiScriptEventPayload payload{kUiEventItemSelected, 0, hash, 0, 0, 0};
    uint8_t ret = 0;
    if (!guardedDispatch(mgr, kUiEventChannelPause, &payload, &ret)) {
        g_faulted = true;
        util::log("mission: pause action %d faulted; Mission Launcher is off until you restart", action);
        return 0;
    }
    util::log("mission: pause action %d (hash %08X) -> %u", action, hash, unsigned(ret));
    return ret != 0 ? 1 : 0;
}

bool findMainStoryThread(uint64_t* out) {
    KEROSENE_MISSION_TRY {
    uint64_t arr = 0;
    if (!r64(g_base + kGScrThreads, &arr) || arr <= 0x10000) return false;
    uint16_t count = 0;
    if (!r16(g_base + kGScrThreads + 8, &count)) return false;
    const int n = std::min<int>(count, 512);
    for (int i = 0; i < n; ++i) {
        uint64_t tptr = 0;
        if (!r64(arr + uint64_t(i) * 8, &tptr) || tptr <= 0x10000) continue;
        uint32_t shash = 0;
        if (!r32(tptr + kScrThreadScriptHash, &shash) || shash != kScriptHashMain) continue;
        uint8_t state = 0xFF;
        if (!r8(tptr + kScrThreadState, &state)) continue;
        if (state >= 4 && state <= 7) continue;
        *out = tptr;
        return true;
    }
    return false;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool resolveStoryImportProgs(uint64_t storyThread, uint64_t* imp01, uint64_t* imp03) {
    KEROSENE_MISSION_TRY {
    uint64_t prog = 0;
    if (!r64(storyThread + kScrThreadProgramPtr, &prog) || prog <= 0x10000) return false;
    uint32_t impCnt = 0;
    uint64_t impArr = 0;
    if (!r32(prog + kScrProgImportsCnt, &impCnt) || !r64(prog + kScrProgImportsPtr, &impArr)) return false;
    const uint32_t n = std::min<uint32_t>(impCnt, 256);
    if (!n || impArr <= 0x10000) return false;
    uint64_t a = 0, b = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint64_t entry = impArr + uint64_t(i) * 0x18;
        uint64_t pptr = 0;
        uint32_t phash = 0;
        if (!r64(entry, &pptr) || !r32(entry + 8, &phash) || pptr <= 0x10000) continue;
        if (phash == kScrProgHashImp01) a = pptr;
        else if (phash == kScrProgHashImp03) b = pptr;
    }
    if (a > 0x10000 && b > 0x10000) {
        *imp01 = a;
        *imp03 = b;
        return true;
    }
    return false;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool resolveCanonicalScrType(uint64_t imp01, uint64_t* out) {
    KEROSENE_MISSION_TRY {
    uint64_t types = 0;
    if (!r64(imp01 + kScrProgTypesPtr, &types) || types <= 0x10000) return false;
    const uint64_t raw = types + uint64_t(kScrTypeIdMissionReplay) * 0x88;
    int32_t dedup = 0;
    if (!ri32(raw + 0x6C, &dedup)) return false;
    if (dedup >= 0) {
        *out = raw;
        return true;
    }
    uint32_t cap = 0;
    uint64_t tbl = 0;
    if (r32(g_base + kGScrTypeMapCap, &cap) && cap > 0 && (cap & (cap - 1)) == 0 &&
        r64(g_base + kGScrTypeMapPtr, &tbl) && tbl > 0x10000) {
        const size_t mask = size_t(cap) - 1;
        const size_t start = size_t(splitmix64(raw)) & mask;
        const size_t steps = std::min<size_t>(cap, 4096);
        for (size_t step = 0; step < steps; ++step) {
            const uint64_t slot = tbl + uint64_t((start + step) & mask) * 16;
            uint64_t key = 0;
            if (!r64(slot, &key) || key == 0) break;
            if (key == raw) {
                uint64_t val = 0;
                if (r64(slot + 8, &val) && val > 0x10000) {
                    *out = val;
                    return true;
                }
                break;
            }
        }
    }
    *out = raw;
    return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint64_t guardedHandleResolve(uint32_t handle) {
    KEROSENE_MISSION_TRY {
        using Fn = uint64_t(__fastcall*)(uint32_t);
        return reinterpret_cast<Fn>(g_base + kFnScrGcHandleResolve)(handle);
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// Walks the main story thread's tick delegate -> ServiceContainer array for the live MissionReplayService.
int walkLiveMissionReplayService(uint64_t storyThread, uint64_t expectedType, uint64_t* out) {
    KEROSENE_MISSION_TRY {
    uint32_t tickHandle = 0;
    if (!r32(storyThread + kScrThreadTickCbHandle, &tickHandle) || tickHandle == 0) return 6;
    const uint64_t tickCb = guardedHandleResolve(tickHandle);
    if (tickCb <= 0x10000) return 6;
    uint32_t pc = 0;
    if (!r32(tickCb + 0x18, &pc) || pc != kScrPcStoryTickSteady) return 6;
    uint64_t obj = 0, enumPtr = 0, runner = 0, container = 0, list = 0, arr = 0;
    if (!r64(tickCb + 0x28, &obj) || obj <= 0x10000) return 7;
    if (!r64(obj + 0x08, &enumPtr) || enumPtr <= 0x10000) return 7;
    if (!r64(enumPtr + 0x18, &runner) || runner <= 0x10000) return 7;
    if (!r64(runner + 0x08, &container) || container <= 0x10000) return 7;
    if (!r64(container + 0x08, &list) || list <= 0x10000) return 7;
    if (!r64(list + 0x08, &arr) || arr <= 0x10000) return 7;
    uint32_t cnt = 0, arrLen = 0, stride = 0;
    if (!r32(list + 0x10, &cnt) || !r32(arr + 0x08, &arrLen) || !r32(arr + 0x10, &stride)) return 7;
    if (stride != 8) return 7;
    const uint32_t n = std::min<uint32_t>(std::min<uint32_t>(cnt, arrLen), 4096);
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t svc = 0;
        if (!r64(arr + 0x28 + uint64_t(i) * 8, &svc) || svc <= 0x10000) continue;
        uint64_t vt = 0;
        if (!r64(svc, &vt) || vt != expectedType) continue;
        uint8_t state = 0xFF;
        if (!r8(svc + 0x08, &state) || state != 0) return 8;
        *out = svc;
        return 0;
    }
    return 7;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return 12;
    }
}

// Guarded calls into the title. No C++ objects live inside these functions (PV_TRY rules).
bool guardedEnterGc(uint32_t* guard) {
    KEROSENE_MISSION_TRY {
        using Fn = void(__fastcall*)(uint32_t*, uint32_t);
        reinterpret_cast<Fn>(g_base + kFnScrGcScopeEnter)(guard, 2);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedExitGc(uint32_t* guard) {
    KEROSENE_MISSION_TRY {
        using Fn = void(__fastcall*)(uint32_t*);
        reinterpret_cast<Fn>(g_base + kFnScrGcScopeExit)(guard);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedSwitchVm(uint64_t storyThread, uint8_t* ctx) {
    KEROSENE_MISSION_TRY {
        using Fn = void(__fastcall*)(uint64_t, void*, uint8_t*, uint8_t, uint8_t);
        reinterpret_cast<Fn>(g_base + kFnScrVmSwitchThread)(storyThread, nullptr, ctx, 1, 0);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedRestoreVm(uint8_t* ctx) {
    KEROSENE_MISSION_TRY {
        using Fn = void(__fastcall*)(uint8_t*);
        reinterpret_cast<Fn>(g_base + kFnScrVmRestoreThread)(ctx);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedInvoke(void* vm, const ScrFnDesc16* fn, uint32_t argc, const uint64_t* argv, uint64_t* ret, uint32_t retCap) {
    KEROSENE_MISSION_TRY {
        using Fn = void(__fastcall*)(void*, const ScrFnDesc16*, uint32_t, const uint64_t*, uint64_t*, uint32_t);
        reinterpret_cast<Fn>(g_base + kFnScrVmInvokeMethod)(vm, fn, argc, argv, ret, retCap);
        return true;
    } KEROSENE_MISSION_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int invokeDirectMissionReplay(const uint32_t* candidates, int count, InvokeOut* out) {
    if (!checkBuild() || g_faulted) return 1;
    bool any = false;
    for (int i = 0; i < count; ++i)
        if (candidates[i]) any = true;
    if (!any) return 1;
    uint64_t storyThread = 0;
    if (!findMainStoryThread(&storyThread)) return 2;
    uint64_t imp01 = 0, imp03 = 0;
    if (!resolveStoryImportProgs(storyThread, &imp01, &imp03)) return 3;
    uint64_t expectedType = 0;
    if (!resolveCanonicalScrType(imp01, &expectedType)) return 4;

    alignas(16) uint32_t gcGuard[2] = {0, 0};
    alignas(16) uint8_t vmCtx[0x68] = {};
    bool entered = false;
    bool switched = false;
    int resultErr = 0;
    uint32_t resolvedV = 0;
    int smStateV = -99;
    bool mrsFoundV = false;
    bool guidResolvedV = false;

    if (!guardedEnterGc(gcGuard)) {
        resultErr = 12;
    } else {
        entered = true;
        vmCtx[0x60] = 1;
        if (!guardedSwitchVm(storyThread, vmCtx)) {
            resultErr = 12;
        } else {
            switched = true;
            uint64_t vmPtr = 0;
            memcpy(&vmPtr, &vmCtx[0x18], 8);
            if (vmPtr <= 0x10000) {
                resultErr = 5;
            } else {
                void* vm = reinterpret_cast<void*>(vmPtr);
                uint64_t mrs = 0;
                const int walkErr = walkLiveMissionReplayService(storyThread, expectedType, &mrs);
                if (walkErr != 0) {
                    resultErr = walkErr;
                } else {
                    mrsFoundV = true;
                    uint8_t guid16[16] = {};
                    uint32_t resolved = 0;
                    const ScrFnDesc16 fnResolve{kScrPcResolveMissionGuid, 0, imp03};
                    for (int i = 0; i < count; ++i) {
                        const uint32_t cand = candidates[i];
                        if (!cand) continue;
                        memset(guid16, 0, sizeof guid16);
                        uint64_t argv1[3] = {0, uint64_t(cand), reinterpret_cast<uint64_t>(guid16)};
                        uint64_t ret1 = 0;
                        if (!guardedInvoke(vm, &fnResolve, 3, argv1, &ret1, 1)) {
                            resultErr = 12;
                            break;
                        }
                        bool allZero = true;
                        for (uint8_t b : guid16)
                            if (b) allZero = false;
                        if ((ret1 & 0xFF) != 0 && !allZero) {
                            resolved = cand;
                            break;
                        }
                    }
                    if (resultErr == 12) {
                        // A game call faulted; the finally-equivalent below restores the VM and GC scope.
                    } else if (!resolved) {
                        resultErr = 9;
                    } else {
                        guidResolvedV = true;
                        resolvedV = resolved;
                        StartReplaySM sm{};
                        sm.state = -1;
                        sm.mrs_ptr = mrs;
                        memcpy(sm.mission_guid, guid16, 16);
                        const ScrFnDesc16 fnStart{kScrPcStartReplayMovenext, 0, imp01};
                        uint64_t argv2[1] = {reinterpret_cast<uint64_t>(&sm)};
                        if (!guardedInvoke(vm, &fnStart, 1, argv2, nullptr, 0)) {
                            resultErr = 12;
                        } else {
                            smStateV = sm.state;
                            if (sm.state == 0 || sm.state == 1 || sm.state == -2) resultErr = 0;
                            else resultErr = 10;
                        }
                    }
                }
            }
        }
    }
    if (switched && vmCtx[0x60] == 1) guardedRestoreVm(vmCtx);
    if (entered) guardedExitGc(gcGuard);

    out->error = resultErr;
    out->resolvedHash = resolvedV;
    out->smState = smStateV;
    out->mrsFound = mrsFoundV;
    out->guidResolved = guidResolvedV;
    return resultErr;
}

int engInvoke(const uint32_t* candidates, int count, InvokeOut* out) {
    if (g_faulted || !checkBuild()) {
        *out = InvokeOut{};
        out->error = 1;
        return 1;
    }
    const int err = invokeDirectMissionReplay(candidates, count, out);
    if (err == 12) {
        g_faulted = true;
        util::log("mission: game call faulted; Mission Launcher is off until you restart");
    }
    return err;
}

#else  // simulator, and builds that aren't MSVC: no game memory, but the state machine can be exercised

bool g_simSupported = false;
bool g_simActive = false;
uint32_t g_simActiveHash = 0;
uint32_t g_simReplayFlags = 0;
int g_simInvokeError = 0;
uint32_t g_simResolvedHash = 0;
int g_simSmState = 0;
bool g_simMrsFound = true;
bool g_simGuidResolved = true;
std::vector<int> g_simPauseActions;

bool engSupported(std::string* why) {
    if (!g_simSupported) {
        if (why) *why = "the simulator has no game replay service";
        return false;
    }
    return true;
}
bool engPoll(uint32_t* activeHash, uint32_t* flags) {
    if (!g_simSupported) return false;
    *activeHash = g_simActiveHash;
    *flags = g_simReplayFlags;
    return true;
}
int engUnlockMedals(const uint32_t*, int, uint32_t) { return 0; }
int engPauseAction(int action) {
    if (!g_simSupported) return 0;
    g_simPauseActions.push_back(action);
    if (action == 3) {
        g_simActive = false;
        g_simActiveHash = 0;
        g_simReplayFlags = 0;
    }
    return 1;
}
int engInvoke(const uint32_t* candidates, int count, InvokeOut* out) {
    *out = InvokeOut{};
    if (!g_simSupported) {
        out->error = 1;
        return 1;
    }
    out->resolvedHash = g_simResolvedHash ? g_simResolvedHash : (count > 0 ? candidates[0] : 0);
    out->smState = g_simSmState;
    out->mrsFound = g_simMrsFound;
    out->guidResolved = g_simGuidResolved;
    out->error = g_simInvokeError;
    return g_simInvokeError;
}

#endif

uint32_t chapterGateHash(uint8_t chapter) {
    switch (chapter) {
        case 2: return kMissionGateCh2;
        case 3: return kMissionGateCh3;
        case 4: return kMissionGateCh4;
        case 5: return kMissionGateCh5;
        default: return 0;
    }
}

bool isLiveStatus() {
    if (!g_havePoll) return false;
    const bool replayOn = (g_replayFlags & 1u) != 0;
    const bool activeMission = g_activeHash != 0 && (g_baselineActiveHash == 0 || g_activeHash != g_baselineActiveHash);
    return replayOn || activeMission;
}

bool refreshPoll() {
    uint32_t active = 0, flags = 0;
    if (!engPoll(&active, &flags)) return false;
    g_activeHash = active;
    g_replayFlags = flags;
    g_havePoll = true;
    if (!g_baselineCaptured) {
        g_baselineActiveHash = active;
        g_baselineCaptured = true;
    }
    return true;
}

bool startLaunch(int index, bool shuffled) {
    if (index < 0 || index >= int(g_catalog.size())) return false;
    const Entry& e = g_catalog[size_t(index)];
    if (e.scriptHash == 0) {
        util::notify("Mission Launcher: that mission has no script hash");
        return false;
    }
    if (g_job.stage != Stage::Idle) {
        util::notify("Mission Launcher: a mission launch is already in progress");
        return false;
    }
    const std::vector<uint32_t> cands = candidatesOf(e);
    g_job = Job{};
    g_job.index = index;
    g_job.label = std::string("[") + e.chapter + "] " + e.name;
    g_job.scriptHash = e.scriptHash;
    g_job.missionIdHash = cands.empty() ? e.scriptHash : cands[0];
    g_job.chapterGate = chapterGateHash(chapterNumber(e.chapter));
    g_job.candidateCount = int(std::min<size_t>(cands.size(), 8));
    for (int i = 0; i < g_job.candidateCount; ++i) g_job.candidates[i] = cands[size_t(i)];
    g_job.stage = Stage::PreClean;
    g_job.ticks = 0;
    g_job.quitSent = false;
    g_abortPending = false;
    g_abortUntil = 0;
    g_diag.mrsFound = false;
    g_diag.guidResolved = false;
    g_diag.smState = -99;
    g_diag.errorCode = 0;
    g_diag.resolvedHash = 0;
    g_lastErrorCode = 0;
    g_lastErrorText.clear();
    util::log("mission: %slaunch requested: %s (script %08X, candidates %d)", shuffled ? "shuffled " : "", g_job.label.c_str(),
              e.scriptHash, g_job.candidateCount);
    return true;
}

std::vector<int> currentFilteredIndices() {
    const std::string chapter = g_chapterIdx > 0 && g_chapterIdx < int(g_chapters.size()) ? g_chapters[size_t(g_chapterIdx)] : "All";
    return filterIndices(chapter, g_search);
}

size_t currentShufflePoolSize() {
    const std::vector<int> filtered = currentFilteredIndices();
    return filtered.empty() ? g_catalog.size() : filtered.size();
}

void resetArm() {
    g_armedKind = 0;
    g_armedIndex = -1;
    g_armedUntil = 0;
}

void requestLaunchConfirmed(int index) {
    const double now = util::now();
    if (index < 0 || index >= int(g_catalog.size())) return;
    if (g_armedKind == 1 && g_armedIndex == index && now <= g_armedUntil) {
        resetArm();
        startLaunch(index, false);
        ui::refresh();
        return;
    }
    g_armedKind = 1;
    g_armedIndex = index;
    g_armedUntil = now + 3.0;
    const Entry& e = g_catalog[size_t(index)];
    util::notify("Press again within 3 s to launch \"%s\". Out-of-order missions can break story progress: back up your saves first.",
                 e.name.c_str());
}

void requestShuffleConfirmed() {
    const double now = util::now();
    if (g_armedKind == 2 && now <= g_armedUntil) {
        resetArm();
        requestShuffled();
        ui::refresh();
        return;
    }
    g_armedKind = 2;
    g_armedIndex = -1;
    g_armedUntil = now + 3.0;
    util::notify("Press again within 3 s to launch a random mission. Out-of-order missions can break story progress: back up your saves first.");
}

void searchPrompt() {
    ui::textInput("Search missions (name, chapter, description, mission id or 0x hash):", g_search, [](const std::string& s) {
        g_search = util::trim(s);
        g_bag.reset();
        resetArm();
        ui::refresh();
    });
}

}  // namespace

// ---- catalog -------------------------------------------------------------------------------------------------
void load() {
    g_catalog.clear();
    g_chapters.assign(1, "All");
    g_hints.clear();
    const std::wstring path = util::dataDir() + L"missions.txt";
    std::vector<std::string> lines = util::readLines(path);
    bool fallback = false;
    if (!parseCatalog(lines, &g_catalog)) {
        fallback = true;
        lines.clear();
        for (const char* l : kDefaultMissions) lines.emplace_back(l);
        parseCatalog(lines, &g_catalog);
    }
    for (const Entry& e : g_catalog) {
        if (std::find(g_chapters.begin(), g_chapters.end(), e.chapter) == g_chapters.end()) g_chapters.push_back(e.chapter);
        if (!e.missionId.empty()) {
            auto& list = g_hints[e.scriptHash];
            if (std::find(list.begin(), list.end(), e.missionId) == list.end()) list.push_back(e.missionId);
        }
    }
    if (g_chapters.size() > 1)
        std::stable_sort(g_chapters.begin() + 1, g_chapters.end(),
                         [](const std::string& a, const std::string& b) { return chapterRank(a) < chapterRank(b); });
    g_chapterIdx = 0;
    g_search.clear();
    g_bag.reset();
    resetArm();
    if (fallback)
        util::log("mission: missions.txt missing or empty: using the built-in %zu-mission list", g_catalog.size());
    else
        util::log("mission: %zu missions loaded in %zu chapters from %s", g_catalog.size(), g_chapters.size() - 1,
                  util::toUtf8(path).c_str());
}

const std::vector<Entry>& catalog() { return g_catalog; }

std::vector<std::string> chapters() { return g_chapters.empty() ? std::vector<std::string>{"All"} : g_chapters; }

std::vector<uint32_t> candidatesFor(const Entry& e) { return candidatesOf(e); }

std::vector<int> filterIndices(const std::string& chapter, const std::string& search) {
    const std::string ch = chapter.empty() ? "All" : chapter;
    const std::string needle = util::lower(util::trim(search));
    const std::string hexNeedle = needle.rfind("0x", 0) == 0 ? needle.substr(2) : needle;
    std::vector<int> out;
    out.reserve(g_catalog.size());
    for (size_t i = 0; i < g_catalog.size(); ++i) {
        const Entry& e = g_catalog[i];
        if (isUnsafeScriptName(e.name)) continue;
        if (ch != "All" && e.chapter != ch) continue;
        if (!needle.empty()) {
            bool matches = util::lower(e.name).find(needle) != std::string::npos ||
                           util::lower(e.chapter).find(needle) != std::string::npos ||
                           util::lower(e.description).find(needle) != std::string::npos ||
                           util::lower(e.missionId).find(needle) != std::string::npos;
            if (!matches && !hexNeedle.empty()) {
                char buf[16];
                snprintf(buf, sizeof buf, "%08x", e.scriptHash);
                matches = std::string(buf).find(hexNeedle) != std::string::npos;
            }
            if (!matches) continue;
        }
        out.push_back(int(i));
    }
    return out;
}

// ---- engine API ----------------------------------------------------------------------------------------------
bool supported(std::string* why) { return engSupported(why); }

bool busy() { return g_job.stage != Stage::Idle; }

const char* stageName() {
    switch (g_job.stage) {
        case Stage::Idle: return "Idle";
        case Stage::PreClean: return "Preparing";
        case Stage::Invoke: return "Invoking";
        case Stage::Verify: return "Waiting";
    }
    return "Idle";
}

int lastError() { return g_lastErrorCode; }
int launchedOk() { return g_diag.launchedOk; }
int abortedCount() { return g_diag.aborted; }
int failures() { return g_diag.failures; }
int medalsUnlocked() { return g_diag.medalsUnlocked; }

bool requestLaunch(int index) { return startLaunch(index, false); }

bool requestShuffled() {
    if (g_job.stage != Stage::Idle) {
        util::notify("Mission Launcher: a mission launch is already in progress");
        return false;
    }
    const std::vector<int> filtered = currentFilteredIndices();
    std::vector<int> pool = filtered;
    if (pool.empty()) {
        pool.resize(g_catalog.size());
        for (size_t i = 0; i < g_catalog.size(); ++i) pool[i] = int(i);
    }
    if (pool.empty()) {
        util::notify("Mission Launcher: no missions loaded");
        return false;
    }
    const size_t pos = g_bag.next(pool.size());
    if (pos >= pool.size()) return false;
    const int target = pool[pos];
    const size_t left = g_bag.remaining(pool.size());
    const bool ok = startLaunch(target, true);
    if (ok) util::log("mission: shuffle bag: %zu of %zu left", left, pool.size());
    return ok;
}

size_t shufflePoolSize() { return currentShufflePoolSize(); }
size_t shuffleRemaining() { return g_bag.remaining(currentShufflePoolSize()); }

bool pauseAction(int action) {
    if (action < 0 || action > 3) return false;
    const int ret = engPauseAction(action);
    if (ret) ++g_diag.pauseActionsOk;
    return ret != 0;
}

void abort() {
    const Stage was = g_job.stage;
    const bool hadPending = was != Stage::Idle;
    if (hadPending) {
        util::log("mission: cancelled pending launch (%s)", g_job.label.c_str());
        g_job = Job{};
    }
    if (refreshPoll() && isLiveStatus()) {
        if (pauseAction(3)) {
            ++g_diag.aborted;
            util::log("mission: abort sent Quit Mission on the pause channel");
            util::notify("Mission Launcher: mission quit requested");
        } else {
            util::log("mission: abort: Quit Mission pause event was not accepted");
            util::notify("Mission Launcher: couldn't send Quit Mission (pause channel not ready?)");
        }
    } else if (hadPending && was == Stage::Verify) {
        // StartReplayAsync was already accepted and may bring the replay up a moment later: watch briefly and quit it.
        g_abortPending = true;
        g_abortUntil = util::now() + 12.0;
        util::log("mission: abort: replay launch was in flight; will quit it if it appears");
        util::notify("Mission Launcher: launch cancelled; the replay will be quit if it starts");
    } else if (!hadPending) {
        util::notify("Mission Launcher: no active mission or pending replay to abort");
    }
    resetArm();
    ui::refresh();
}

void refreshStatus() {
    g_nextPoll = 0;
    refreshPoll();
}

void tick(double now) {
    if (g_job.stage == Stage::Idle) {
        if (now >= g_nextPoll) {
            g_nextPoll = now + 0.25;
            refreshPoll();
            if (g_abortPending) {
                if (now >= g_abortUntil) {
                    g_abortPending = false;
                    util::log("mission: abort: the in-flight replay never appeared");
                } else if (isLiveStatus()) {
                    g_abortPending = false;
                    if (pauseAction(3)) {
                        ++g_diag.aborted;
                        util::log("mission: abort pending: sent Quit Mission for the replay that appeared");
                        util::notify("Mission Launcher: mission quit requested");
                    }
                }
            }
        }
        return;
    }
    if (g_job.stage == Stage::PreClean) {
        if (!refreshPoll()) {
            const int err = 1;
            g_diag.errorCode = err;
            g_diag.failures++;
            g_lastErrorCode = err;
            g_lastErrorText = errorText(err);
            util::log("mission: launch failed (%d): %s", err, g_lastErrorText.c_str());
            util::notify("Mission Launcher: %s", i18n::tr(g_lastErrorText).c_str());
            g_job = Job{};
            return;
        }
        if (!isLiveStatus()) {
            g_job.stage = Stage::Invoke;
            return;
        }
        if (!g_job.quitSent) {
            g_job.quitSent = true;
            g_job.ticks++;
            pauseAction(3);
            return;
        }
        if (g_job.ticks >= 45) {
            util::log("mission: pre-clean timeout: proceeding with launch while mission state settles");
            g_job.stage = Stage::Invoke;
            return;
        }
        g_job.ticks++;
        return;
    }
    if (g_job.stage == Stage::Invoke) {
        g_diag.medalsUnlocked += engUnlockMedals(g_job.candidates, g_job.candidateCount, g_job.chapterGate);
        InvokeOut out;
        const int err = engInvoke(g_job.candidates, g_job.candidateCount, &out);
        g_diag.mrsFound = out.mrsFound;
        g_diag.guidResolved = out.guidResolved;
        g_diag.smState = out.smState;
        g_diag.errorCode = err;
        if (err != 0) {
            g_diag.failures++;
            g_lastErrorCode = err;
            g_lastErrorText = errorText(err);
            util::log("mission: launch failed (%d): %s [%s]", err, g_lastErrorText.c_str(), g_job.label.c_str());
            util::notify("Mission Launcher: %s", i18n::tr(g_lastErrorText).c_str());
            g_job = Job{};
            return;
        }
        g_job.missionIdHash = out.resolvedHash;
        g_diag.resolvedHash = out.resolvedHash;
        g_job.ticks = 0;
        util::log("mission: %s: service found, GUID resolved (%08X), StartReplayAsync state %d; polling replay status",
                  g_job.label.c_str(), out.resolvedHash, out.smState);
        g_job.stage = Stage::Verify;
        return;
    }
    if (g_job.stage == Stage::Verify) {
        if (!refreshPoll()) {
            const int err = 1;
            g_diag.errorCode = err;
            g_diag.failures++;
            g_lastErrorCode = err;
            g_lastErrorText = errorText(err);
            util::log("mission: status poll failed (%d) while waiting for replay: %s", err, g_job.label.c_str());
            util::notify("Mission Launcher: %s", i18n::tr(g_lastErrorText).c_str());
            g_job = Job{};
            return;
        }
        const bool replayOn = (g_replayFlags & 1u) != 0;
        const bool activeMatched = g_activeHash != 0 && g_activeHash == g_job.missionIdHash &&
                                   (g_baselineActiveHash == 0 || g_activeHash != g_baselineActiveHash);
        if (replayOn || activeMatched) {
            g_diag.launchedOk++;
            g_diag.errorCode = 0;
            g_lastErrorCode = 0;
            g_lastErrorText.clear();
            g_lastLaunchedLabel = g_job.label;
            util::log("mission: replay started: %s (resolved %08X, flags %X, active %08X)", g_job.label.c_str(),
                      g_job.missionIdHash, g_replayFlags, g_activeHash);
            util::notify("Mission replay started: %s", g_job.label.c_str());
            g_job = Job{};
            return;
        }
        if (g_job.ticks >= 720) {
            const int err = 11;
            g_diag.errorCode = err;
            g_diag.failures++;
            g_lastErrorCode = err;
            g_lastErrorText = errorText(err);
            util::log("mission: launch timed out waiting for replay state: %s", g_job.label.c_str());
            util::notify("Mission Launcher: %s", i18n::tr(g_lastErrorText).c_str());
            g_job = Job{};
            return;
        }
        g_job.ticks++;
        return;
    }
}

std::string status() {
    std::string why;
    if (!engSupported(&why)) {
        if (g_job.stage == Stage::PreClean || g_job.stage == Stage::Invoke || g_job.stage == Stage::Verify)
            return util::fmt(i18n::tr("Launching: %s").c_str(), stageName());
        return util::fmt(i18n::tr("Unavailable: %s").c_str(), i18n::tr(why.c_str()).c_str());
    }
    if (g_job.stage != Stage::Idle) {
        switch (g_job.stage) {
            case Stage::PreClean: return i18n::tr("Launching: closing active mission...");
            case Stage::Invoke: return i18n::tr("Launching: invoking replay service...");
            case Stage::Verify: return i18n::tr("Launching: waiting for Replay Sandbox...");
            default: break;
        }
    }
    const bool replayOn = (g_replayFlags & 1u) != 0;
    if (replayOn) {
        if (g_activeHash != 0) return util::fmt(i18n::tr("Replay LIVE (0x%08X)").c_str(), g_activeHash);
        return i18n::tr("Replay Sandbox LIVE");
    }
    if (g_activeHash != 0 && (g_baselineActiveHash == 0 || g_activeHash != g_baselineActiveHash))
        return util::fmt(i18n::tr("Active mission (0x%08X)").c_str(), g_activeHash);
    if (g_lastErrorCode != 0)
        return std::string(i18n::tr("Error: ")) + i18n::tr(g_lastErrorText.empty() ? errorText(g_lastErrorCode) : g_lastErrorText.c_str());
    return i18n::tr("Idle");
}

std::string detail() {
    return util::fmt(i18n::tr("Active %08X | Flags %X | %d ok / %d abort").c_str(), g_activeHash, g_replayFlags,
                     g_diag.launchedOk, g_diag.aborted);
}

std::string engineDetail() {
    std::string why;
    const bool ok = engSupported(&why);
    return util::fmt("Svc=%s Guid=%s SM=%d Err=%d | %d/%d",
                     g_diag.mrsFound ? "Y" : "N", g_diag.guidResolved ? "Y" : "N", g_diag.smState, g_diag.errorCode,
                     ok ? 1 : 0, g_diag.medalsUnlocked);
}

// ---- menu ----------------------------------------------------------------------------------------------------
int buildMenu() {
    if (g_catalog.empty()) load();
    int id = ui::create("Mission Launcher", "mission_launcher");
    ui::get(id).rebuild = [](ui::Menu& m) {
        if (g_chapterIdx < 0 || g_chapterIdx >= int(g_chapters.size())) g_chapterIdx = 0;
        const std::vector<std::string> chs = chapters();
        m.filter = g_search;
        m.info("Mission Status", "Live status of the mission replay service: idle, launching, Replay Sandbox live, an active "
               "story mission, or the last error. Out-of-order missions can break story progress: back up your saves first.",
               [] { return status(); });
        m.info("Replay Telemetry", "Live active mission hash and Replay Sandbox flags (bit 0 = replay live), plus this "
               "session's successful launches and aborts.", [] { return detail(); });
        m.info("Replay Engine", "MissionReplayService lookup and async state machine diagnostics (Service found, GUID "
               "resolved, StartReplayAsync state, last error code).", [] { return engineDetail(); });
        m.info("Before You Launch", "Launching a story mission out of order can break story progress, skip unlocks or alter "
               "your save. Back up your save folder first (never launch a mission during another activity or cutscene).");
        m.action("Launch Next Shuffled Mission", "Draws a non-repeating random mission from the current chapter and search "
                 "filter and launches it in the game's Replay Sandbox. Press twice to confirm.", [] { requestShuffleConfirmed(); })
            .val([] {
                const size_t rem = shuffleRemaining();
                const size_t pool = shufflePoolSize();
                return util::fmt("%zu / %zu", rem, pool);
            })
            .exp();
        m.action("Abort / Quit Active Mission", "Cancels a pending launch and sends the game's own Pause-menu Quit Mission "
                 "event for an active mission or Replay Sandbox, returning to free roam.", [] { abort(); })
            .exp();
        m.action("Skip Current Mission Stage", "Sends the game's official Pause-menu Skip Stage event (checkpoints/stage).",
                 [] { pauseAction(0); })
            .exp();
        m.action("Restart Current Mission Stage", "Sends the game's official Pause-menu Restart Stage / checkpoint retry event.",
                 [] { pauseAction(1); })
            .exp();
        m.action("Restart Current Mission", "Sends the game's official Pause-menu Restart Mission event.",
                 [] { pauseAction(2); })
            .exp();
        m.action("Quit Active Mission (Clean Exit)", "Sends the game's official Pause-menu Quit Mission event so the story "
                 "controller exits cleanly to free roam.", [] { pauseAction(3); })
            .exp();
        m.list("Chapter Filter", &g_chapterIdx, chs, "Filter the mission list by story chapter.", [] {
            g_bag.reset();
            resetArm();
            ui::refresh();
        }).noSave();
        const std::string searchLabel = g_search.empty() ? i18n::tr("Search Missions...")
                                                        : util::fmt(i18n::tr("Search: \"%s\"").c_str(), g_search.c_str());
        m.action(searchLabel, "Filter missions by name, chapter, description, mission id or 32-bit hex script hash (e.g. 0x...).",
                 [] { searchPrompt(); })
            .val([] { return g_search.empty() ? i18n::tr("(type)") : g_search; });
        if (!g_search.empty())
            m.action("Clear Mission Search", "Show all missions in the selected chapter.", [] {
                g_search.clear();
                g_bag.reset();
                resetArm();
                ui::refresh();
            });
        const std::string chapter = g_chapterIdx > 0 && g_chapterIdx < int(chs.size()) ? chs[size_t(g_chapterIdx)] : "All";
        const std::vector<int> filtered = filterIndices(chapter, g_search);
        m.info("Missions", "Missions matching the current chapter and search.",
               [filtered] { return util::fmt("%zu / %zu", filtered.size(), g_catalog.size()); });
        if (g_catalog.empty()) {
            m.info("No Missions Loaded", "Kerosene\\missions.txt is missing or has no valid entries.");
        } else if (filtered.empty()) {
            m.info("No Matching Missions", "Clear the chapter filter or search text to see every mission.");
        } else {
            for (int idx : filtered) {
                const Entry& e = g_catalog[size_t(idx)];
                std::string desc = e.description.empty() ? i18n::tr("Replay this story mission.") : e.description;
                if (e.tutorial && desc.find("[Free-Roam Tutorial]") == std::string::npos)
                    desc = "[Free-Roam Tutorial] " + desc;
                if (e.nonReplayable && desc.find("[Non-Replayable Scene]") == std::string::npos)
                    desc = "[Non-Replayable Scene] " + desc;
                desc += util::fmt(" [0x%08X]", e.scriptHash);
                desc += i18n::tr(" Press twice to confirm; out-of-order missions can break story progress (back up saves first).");
                if (!e.missionId.empty()) desc += "  " + e.missionId;
                const std::string label = std::string("[") + e.chapter + "] " + e.name;
                m.action(label, desc, [idx] { requestLaunchConfirmed(idx); })
                    .val([hash = e.scriptHash] { return util::fmt("0x%08X", hash); });
            }
        }
    };
    return id;
}

#if !((defined(_WIN32) && defined(_MSC_VER)) || defined(PENGVIN_NATIVE))
// Simulator hooks: exercise the launch state machine without game memory.
void simReset() {
    g_simSupported = false;
    g_simActive = false;
    g_simActiveHash = 0;
    g_simReplayFlags = 0;
    g_simInvokeError = 0;
    g_simResolvedHash = 0;
    g_simSmState = 0;
    g_simMrsFound = true;
    g_simGuidResolved = true;
    g_simPauseActions.clear();
    g_job = Job{};
    g_diag = Diag{};
    g_baselineCaptured = false;
    g_baselineActiveHash = 0;
    g_activeHash = 0;
    g_replayFlags = 0;
    g_havePoll = false;
    g_nextPoll = 0;
    g_lastErrorCode = 0;
    g_lastErrorText.clear();
    g_lastLaunchedLabel.clear();
    g_abortPending = false;
    g_abortUntil = 0;
    resetArm();
    g_bag.reset();
}
void simConfigure(bool supported, bool active, uint32_t activeHash, uint32_t replayFlags, int invokeError,
                  uint32_t resolvedHash) {
    g_simSupported = supported;
    g_simActive = active;
    g_simActiveHash = activeHash;
    g_simReplayFlags = replayFlags;
    g_simInvokeError = invokeError;
    g_simResolvedHash = resolvedHash;
}
void simSetStatus(bool active, uint32_t activeHash, uint32_t replayFlags) {
    g_simActive = active;
    g_simActiveHash = activeHash;
    g_simReplayFlags = replayFlags;
}
void simSetInvoke(int invokeError, uint32_t resolvedHash, int smState, bool mrsFound, bool guidResolved) {
    g_simInvokeError = invokeError;
    g_simResolvedHash = resolvedHash;
    g_simSmState = smState;
    g_simMrsFound = mrsFound;
    g_simGuidResolved = guidResolved;
}
void simSetFilter(int chapterIdx, const std::string& search) {
    g_chapterIdx = chapterIdx;
    g_search = search;
    g_bag.reset();
    resetArm();
}
int simPauseActionCount() { return int(g_simPauseActions.size()); }
int simPauseActionAt(int i) { return i >= 0 && i < int(g_simPauseActions.size()) ? g_simPauseActions[size_t(i)] : -1; }
#endif

}  // namespace mission
