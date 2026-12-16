# Developing Kerosene

How Kerosene is built and where its data comes from. For install and use, see the [README](../README.md).

## Data files (`mods\Kerosene\`)

| File | |
|---|---|
| `vehicles.txt`, `peds.txt` | `category|model name` (optional `|0xKEY`). `peds.txt` and `src/models_default.inc` are written by `tools/gen_ped_categories.py --dump peds.json --names names.txt.gz --write` (0.12.0: DurtyFree's gta-vi-data-dumps and the Vice Viewer VI name list; 27 categories). Missing files fall back to a built-in copy. A vehicle's optional 4th column is a version: `name=Police Lowline;presets=0x25A217E7,...` (the game's presets, the next one each spawn; `research/vehicles/NOTES.md`), or `title=` (0.11.1): the game's English name of a plain row, not a version |
| `vehicle_parts.txt` | the Mod Shop's names (0.11.1, `tools/re/gen_vehicle_data.py`): `S|slot hash|group|name` (196 slots), `P|item hash|name` (13,101 parts), `K|model|kit|name|presets` (every kit of every model, its own first, and their presets) |
| `vehicle_model_parts.txt` | `model|item,item,...`: each model's parts across all its kits' presets (Mod Shop > Parts for This Vehicle) |
| `vehicles_saved.ini` | Saved Vehicles (0.11.1): `count=N` (10 to 200), `slot.N=name|model|key|kit|preset|dirt|slot:part,...|part,...` (hex) |
| `vehicles_captured.txt` | vehicles added with Add Current Vehicle to List: `Captured|model|0xKEY|preset=0x...;items=0x...,...;kind=police` (0.9.2; older ones may still be at the end of `vehicles.txt`) |
| `bookmarks.txt` | `name|x|y|z|heading` |
| `spawn_by_hash.ini` | Spawner > Spawn by Hash's Recent (0.12.0): `recent.N=<type>|0x<hash>|<name>`, newest first, 20 at most (type: 1 vehicle, 2 ped, 3 object, 4 clothing, 5 part, 6 weapon, 7 preset) |
| `training.ini` | Training Levels' locks (0.12.0): `jason.` / `lucia.` + `strength.` / `cardio.` / `focus.` + `level`, `points`, `sessions` (levels from 0), only for a skill that's locked |
| `objects.txt` | the Spooner's object names (0.12.0, Kyuhl's #106): `category|model name`, about 4,800 read from the running game (not every object: the game's name lists are obfuscated) |
| `sandbox_state.ini` | what the Sandbox made (0.12.0, Gamen0ut's #174): `pid`, `count`, `e<N>=<handle>:<handle>` (hex), `fxcount`, `fx<N>`; deleted after a hot reload in the same run of the game (same `pid`), else cleared |
| `loadouts.txt` | your loadouts: `name|weapon hash,weapon hash,...` (hex), written by Weapons > Loadouts |
| `scenarios.txt` | `Label|0xHASH` for NPC scenarios |
| `settings.ini` | menu position, colours, hotkeys (`menu_key`, `clean_key`, `ghost_key`, `noclip_key`, `first_person_key`, `spooner_key`; the Spooner's own `spooner_*` settings), First Person in vehicles (`first_person_vehicles`), Christmas snow on / off (`snow2`: Snow, off by default since 0.11.1, when it was `snow`), noclip speed and transparency, the selected theme (`theme_file`), speedometer (`speedo_*`), Visuals (`vis_*`), experimental lock, the freecam camera hash once found, and the pads (0.10.2): `pad_game_filter=0` (the game's GameInput isn't filtered while the menu is open) , `pad_emulation=0` (a pad the layer doesn't read isn't shown to it as an Xbox pad; `=2`, 0.11.0: shown even when the layer's program has its own reader for that kind) and `menu_keys_only=0` (the open menu keeps the whole keyboard from the game, not only its own keys), `keyboard_driving=0` (W and S aren't added as the throttle and brake in the driver's seat), and Remember Options (0.11.0): `remember_options=0` switches it off (on when missing), and each remembered row is `remember.<page>.<row>=<value>` (the page's title image id or English title, the row's English label; a list as `index\|option text`), Key Bindings (0.11.0, Gamen0ut's #109): `keybind.N=<[Ctrl+][Alt+][Shift+]key or none>\|<pad combo or none>\|<when: 0 always, 1 on foot, 2 in a vehicle>\|<keep from game 0/1>\|<page id name>\|<row's English label>\|<page's English title>` (#109's `key\|when\|keep\|title\|row` is read too), hotkeys set to no key as `none` (0.11.0, Esc on the row; never `menu_key`), `perf_log=1` (0.11.1: every per-frame step timed, the slowest written to ViceHook.log every 10 s as `perf:` lines, and ViceHook 0.3.4's own timings switched on through `setPerfLog`), `sdl3_note=1` (0.11.1, #108: the one notification that `SDL3.dll` in the layer's folder keeps a PlayStation pad's adaptive triggers off was shown), and `reload_plugins_pad` (Reload Plugins' pad combo; its key is ViceHook's, in `ViceHook.ini` beside `ViceHook.dll`: `[keys] reload_key=Insert`, `console_key=`, a key name, `0x2D` or `none`) |
| `banner.png` | header logo; `titles\<menu>.png` (1024x128, transparent) adds per-menu title art. `pricedown\` holds the heading letters |
| `outfits.ini` | saved Wardrobe outfits: `jason_N` / `lucia_N` = worn item ids (hex) and `live:ID` for live-look pieces; `slot.N` = `<model name>|<outfit>`, ten outfits of any model: `look:N` (its character look), `LO:HI` piece keys, `-ID` look pieces not worn, `?ID` pieces that can't be saved (0.10.0; `model.<model name>_N` entries from earlier 0.10.0 builds move into free slots); 0.11.0: after either kind, `=item:category[:key lo:key hi:gender]` for every piece worn when it was saved (put back 1:1), `wear:<model>:<look>` on a story outfit saved in Wear Their Look; `count.slots` / `count.jason` / `count.lucia`: how many slots each list has (15 at first, Add More Slots adds 5) |
| `bodyshape.ini` | Body Shape (0.10.0): `jason.` / `lucia.` + `body.<control>`, `size`, `face.<slider>`, `fit.<slider>`, `bounce.<slider>` (percent, or cm for fit), `stand=0` when Stand Straight When Taller is off, and each character's own values (`base.<control id>`, `own_size`), read once; only what differs from the start is written |
| `missions.txt` | Mission Launcher catalog (0.12.1-alpha feature branch): `chapter|name|0xscript_hash|mission_id|description`, generated from Menyoo DX12 v3.1.5's names.json by `tools/gen_missions.py`; missing files fall back to `src/missions_default.inc` |
| `locations.txt` | the 1,414 named places of Locations (region, district, category, flags); add your own lines |
| `locations_fixes.txt` | exact spots saved with Locations > Fix Last Location (they also calibrate the rest) |
| `themes\*.ini` | custom themes (colours, sizes, PNG images, frame, effects); see `themes\README.txt` |
| `locales\*.ini` | translations (0.10.0, by xuanwoa): `zh-CN.ini` is Simplified Chinese, `en-US.ini` the English key list translators work from; see [TRANSLATING.md](TRANSLATING.md) |
| `look_items.ini` | the pieces of each look of a model, learned by Saved NPCs (0.10.1): `<model key hex>.<look> = item,item,...`; delete it to learn them again |
| `saved_character_looks.ini` | Model Changer > Saved Character Looks (0.10.1, from woxa99's pull request #20): `<model key, 16 hex digits>.<look> = 1`, one line per starred look, 150 at most |
| `saved_npcs.ini` | Model Changer > Saved NPCs (0.10.1): `npc.N` = `<model name>|<outfit>`, the outfit written as in `outfits.ini`'s `slot.N` (empty after the bar: the model's own look), N 1 to 20; since 0.11.0 the outfit also has its 1:1 list (`=` entries), and `count` is how many slots there are (20 at first, Add More Slots adds 10) |
| `state.ini` | runtime state used after a hot reload: the freecam camera, noclip and your bodyguards; your hidden story character while you're another ped (`original_ped`, `original_borrowed` when it's an NPC you took over, and `original_session`, the run of the game the ped reference was written in, 0.10.1); since 0.11.0 who you left across game runs (`away`, `original_char`), the bodies Jason and Lucia were seen in (`story_model.<character>`) and the models Kerosene put you in (`became_models`), so Restore Original Character works after a restart; `swapped_from` (0.12.0): the lead Match Body swapped you away from (1 Jason, 0 Lucia), undone by Revert to Yourself or Restore Original Character and dropped once you're that lead again |
| `wear_look.ini` | Wear Their Look (0.11.0): per lead (`jason_` / `lucia_`) the look worn (`_model`, `_look`, `_on`), `keep`, `match`, `mode`; the way back: `_guard` (has worn a look), `_donor` / `_donor_model` / `_donor_look` (the look's own pieces, read off a hidden ped), `_base` (body pieces every ped of the lead's model has), `_before` (every piece worn when the first look went on, `item:category[:key lo:key hi:gender]`), `_restored`, `_self` (as last seen without the look), `_chosen` (pieces from outfits worn since, never the look's) and, since 0.11.1, `_settled` (pieces of the look the game put straight back after three fixes: the guard leaves them alone; cleared by your own Restore, Revert or the next look) and `_paused` (the guard paused after more than 4 fixes in 5 minutes, until your own Restore, Revert or the next look) |
| `body_layers.ini` | Wardrobe > Body Layers (0.12.1, from Syarx's #66): the layers of Jason's and Lucia's body taken off, kept off between sessions: `<model key hex>.<item hex> = <category> <key lo> <key hi> <key gender> <keyed>`; delete it to have them all back (Reset Kerosene moves it aside with the other settings) |

### Exact categories from your game files

Needs Python 3 and [vicerpf](https://github.com/0x000NULL/vicerpf):

```
python tools\extract_models.py "D:\path\to\your GTA VI folder" --out "%LOCALAPPDATA%\victory\mods\Kerosene"
```

Then *Settings > Advanced > Reload Data Files* (or restart).

## How it's organised

`src/version.h` (version), `core.h` (the hook-free core: `util` / `jobs` / `models` / `ui`), `mission.cpp` (Mission Launcher and Mission Replay, ported from Menyoo DX12 v3.1.5), `engine.h` (what
features need from the game, in Kerosene's own types), `engine_vicehook.cpp` (the only place engine calls become
ViceHook natives), `builds/` (numbers that belong to one game build, picked at runtime), `kerosene.h` (core + the
hook, for files not yet moved), one file per feature area, `i18n.cpp` (translations: `i18n::tr` for menu text, `i18n::name` for data names;
0.10.0, by xuanwoa), `addons.cpp` (the addon API of `include/kerosene_addon.h`: other plugins' pages under Addons,
`docs/ADDONS.md`; 0.10.0, by NaVAWU), `bodyshape.cpp` (Wardrobe > Body Shape: body controls, size and a
hook on the game's skeleton posing for face, fit, bounce and standing; 0.10.0, from the Modmee Character Editor, KLVS
and Z-ROX), `keybinds.cpp` (Settings > Key Bindings: any key, combination or pad combo runs a menu row with the menu
closed, through `ui::pickRow` / `ui::runRow`; 0.11.0, from Gamen0ut's #109), `main.cpp` (entry, two script fibers). Features on the
engine can't call natives at all; `src/ENGINE.md` explains moving a feature, adding a build or swapping the hook,
and `python tools/check_layers.py` shows how far the move has got. Slow work (spawning, model loading, ground
probing) runs on a second fiber so the menu never freezes. `tests/sim` runs the whole plugin against a
simulated game and checks every native call's cell count against the NativeDB (`tests/sim/run_sim.sh`); with
`KEROSENE_SIM_DUMP=json` it writes the whole menu as the code builds it to `docs/menu.json` (`tools/export_menu.sh`;
the website's menu replica and "What's in it" are built from that file, so run it before a release when the menu
changed). It also
plays the game's side of the issues it guards: a second start of the plugin (#9), a sinking spawn and parked cars (#8),
combat, damage and relationship groups for the bodyguards (#10), fake addons for the addon API (`addons_test.cpp`, spawning through Kerosene since 0.12.1) and the Body Shape menu with a simulated Jason and Lucia
(`bodyshape_test.cpp`), and the way back from Wear Their Look (0.11.0: a look kept across a restart, the game dressing
Jason in it again, a record that holds the look and adds a piece; `g_simRebuild` builds Jason afresh on a despawn and
spawn, `metaped::simLookOf` gives the hidden peds their own looks; 0.11.1: what the guard costs in an idle minute, a piece the game puts straight back, the pause kept across a restart, a nail job that no build gives back, and a look of the lead's own model; 0.12.0: Match Body's swap remembered and undone by Revert to Yourself and Restore Original Character, and Swap Character). It needs `/tmp/veh_names.txt` and `/tmp/kits.txt`
(the model names of `data/vehicles.txt` and `data/peds.txt`, one per line; `KEROSENE_SIM_KITS=path` reads the ped names from another file, 0.12.0). `KEROSENE_SIM_LAYER=larp` (or `larp-migrate`, with an
old `settings.ini`) runs it as larp, for the hotkeys (#5); `minixs` / `minixs-migrate` as MiniXS (0.10.2), and
`KEROSENE_SIM_PAD=1` a pad that works the menu through `getPadState` alone. `KEROSENE_SIM_KEYBINDS=1`, then `=2`, runs Key
Bindings and Reload Plugins against a fake ViceHook that has `getHookKey` / `setHookKey` / `requestPluginReload`
(`simVhExports()` in the shim hands any export in by name). The main run (0.12.0) also covers the NPC kit pieces: `metaped::simUnregistered` holds items no registered kit defines
(never loaded, as in game) and `looks::simPin` is what asking for a model's look registers; the "== restore failsafe" block
takes restore points and restores an invisible Jason; 0.12.1: the story wardrobe block wears gloves and a balaclava by
hash (outside the catalog and Extra Pieces, keyless, refused by the wardrobe), saves them in an outfit and wears it back,
with and without the 1:1 list; "== reset kerosene" checks Reset Kerosene (the files moved aside and
not written back), and the keybinds run its plugin reload. "== spooner" turns Spooner Mode on and off on its key, flies it, and checks its page, a setting, the
Hotkeys row, that the pad is kept from the game, and the object browser by keyboard (search, spawn, Recent, Placed,
Delete); the pad run (`KEROSENE_SIM_PAD=1`, in run_sim.sh) flies, looks, opens the browser and spawns from it, and rotates
the selection with LB / RB and the right stick (the sticks are `g_simPadLX` and the rest; `SET_ENTITY_ROTATION` is
simulated); "== sandbox" opens the Sandbox, runs Meteor Shower and stops it with Turn Everything Off, checks what Remember
Options keeps, and the cleanup after a hot reload (only with this run's process id). The Wardrobe's NPC data is rebuilt by
`tools/re/wardrobe_audit/scripts/npc_kits.py` (npc_kit_items.json, kit_pins.json, kit_record_holders.json, from the decoded
ped kit files) and then `tools/re/gen_wardrobe2.py` (README in tools/re). `KEROSENE_SIM_HASH=1`, then `=2` (0.12.0), runs Spawn by Hash: parsing, every kind, the page's actions,
objects through ViceHook's `spawnObject` and Recent across a restart; `KEROSENE_SIM_TRAINING=1`, then `=2`, Training Levels
against a fake story arena. `KEROSENE_SIM_AMMO=1` (0.12.1, #120) runs Remove All Ammo against a weapon pool and ammo
records laid out in test memory as the game has them (`ammo::setTestMemory`). `KEROSENE_SIM_DELETE=1` runs Delete Current Vehicle against a
game that lets you out of the car late, or never (0.11.1, #112). Controllers (`src/pads.cpp`) are tested
without the game on Windows by `tests\pads\run-pads-test.cmd` (`live` shows what Kerosene reads from your pads);
`tools\get_sdl3.cmd` puts the pinned SDL 3 in `build\sdl3\` for the larp zip. `KEROSENE_SIM_TP=1` runs the teleports (`teleport.cpp`) against simulated
terrain (hills, a river, the sea, a place off the map) and collision that only streams in around the player: every
place in `locations.txt` has to land and hold. In game, `tpcheck nature` in `lab.run` does the same for real and logs
each place to ViceHook.log.

`Menu::markNew("0.11.1")` tags a row or page NEW. A tag shows for its whole release series up to this build (0.11.0's and 0.11.1's rows in 0.11.1, never 0.10.x's or a later one's), until it's seen; what's seen is kept in `settings.ini` (`new_seen=`, by series, so it carries over from one 0.11.x to the next), and Mark All as Seen covers each version on its own. `perf_log=1` in `settings.ini` times every per-frame step (`PERF(name, call)` in `main.cpp`) and logs the slowest every 10 s as `perf:` lines in ViceHook.log (0.11.1).

The installer and updater (`release\install.bat`, `release\update.bat`) have their own tests: run
`tests\installer\run-tests.cmd` after any change to them (everything happens in `%TEMP%`, never in your game
folders). Two rules keep them working on every PC: a path goes to a CALL as `"%%NAME%%"`, never `"%NAME%"` (CALL
doubles every `^` in its text, so a folder like `C:\Games^1` would break; a FOR variable or `%1` goes into a variable
first), and PowerShell is called with `-NoProfile -NonInteractive -Command` only, never `-ExecutionPolicy Bypass`
(`release.bat` refuses it: antivirus engines flag it, and it does nothing for `-Command`).

## Research notes (what this build relies on)

- Model keys are the low 64 bits of MurmurHash3_x64_128 (seed 0) of the lower-case model name: checked against
  all 327 keys of the game's vehicle model table (ScriptHook VI's list, read from game memory) and the
  player's `0x6B13B6B43F959856` (`player_story000_00`).
- `natives.h` types model parameters as 32-bit; Kerosene calls every model native with the full 64-bit key.
- Entities are 16-byte references; headings are radians; camera rotation units are learned in game.
- While a plugin blocks game input, `GetAsyncKeyState` returns nothing to plugins too; use the keyboard handler.
- Probe before building: `trace count 10` in `ViceConsole.run` counts every native the game's scripts call for
  10 s (cheap, safe). If the game never calls a native, test it with one `lab.run` line before writing a feature
  on it. Most native names are carried over from GTA V and only `verified-*` entries in the NativeDB are proven.
- The lab (`src/lab.cpp`, `mods\Kerosene\lab.run`) is in developer builds only (0.12.0): `build.bat lab` or a
  double-click on `build_lab.cmd` defines `KEROSENE_LAB` and builds it in; a plain `build.bat` and `release.bat` leave it
  out, and a build without it logs once that a `lab.run` it finds is ignored. The lab's screen capture (`GetDC`,
  `StretchBlt`, `PrintWindow`), key presses (`SendInput`) and commands read from a file are what antivirus engines flag
  a DLL as remote-control malware for, so `release.bat` refuses a `Kerosene.asi` that imports `SendInput`, `PrintWindow`
  or `StretchBlt`. Never share a lab build. Use `lab::` code only from `lab.cpp` (main.cpp's `lab::tick` call stays: in
  a build without the lab it's the one-time check above).
- Version info (0.12.0): `src/Kerosene.rc` gives `Kerosene.asi` a publisher, product, version, license and source link
  (Properties > Details), all from `src/version.h`: bump the version there and nothing else. `build.bat` compiles it
  with the Windows SDK's `rc.exe` and links `build\Kerosene.res` in (without `rc.exe` it still builds, with a warning,
  and `release.bat` then refuses it). ViceHook's `src/version.h`, `src/version.rc` and `loader/xinput1_4.rc` do the same
  for `ViceHook.dll` and the loader: bump ViceHook's version in its `src/version.h` for every build you hand out.
  A DLL that names nobody is one of the things antivirus engines count against it. Keep the strings plain ASCII.
- Building on Linux (0.12.1, from saucecode's #118): `make` builds the same `Kerosene.asi` build.bat does, into
  `build-linux/` (never `build/`, which holds build.bat's output, ViceHook.dll and the loader for release.bat), with
  clang-cl, lld-link and llvm-rc (LLVM 17 or newer: `apt install clang lld llvm`) and Microsoft's C++ runtime and
  Windows SDK, which [xwin](https://github.com/Jake-Shadle/xwin) downloads (`xwin --accept-license --arch x86_64
  --manifest-version 16 splat --output ~/.xwin`; doing so accepts Microsoft's license terms; `XWIN=<folder>` if it's
  elsewhere). `--manifest-version 16` takes Visual Studio 2019's runtime and SDK 10.0.22621: in December 2026 xwin 0.6.5
  and 0.7.0 stop on Visual Studio 2022's list ("unable to find x86_64 headers for Win11SDK_10.0.26100"). The switches are
  build.bat's (`/std:c++17 /O2 /EHsc /MT /utf-8 /W3 /Brepro`, no UNICODE), with the version resource; `make LAB=1` is
  `build.bat lab`; `make check` runs release.bat's checks on the result (no lab, the version marker); `make clean`
  deletes `build-linux/` only. The release zips are still made by `release.bat` on Windows.
- Linux players (0.12.1): `release/install.sh` and `release/update.sh` are the Linux side of install.bat and
  update.bat, in the same zips. Keep the two pairs doing the same things: a change to one installer goes into the
  other, with its tests (`tests/installer/run-tests.cmd` and `tests/installer/run-tests.sh`; the second runs on any
  Linux with bash, python3 and sha256sum, and uses shellcheck when it's there). Both .sh files stay plain ASCII with LF
  line endings (`.gitattributes`; release.bat refuses them otherwise). In game, `src/wine.cpp` is everything that
  differs under Wine and Proton; it does nothing on Windows. `KEROSENE_SIM_WINE_RUN` in the simulator covers it.
- Research folders: `research\larp` (running ViceHook and Kerosene under larp / CNF), `research\cash` (wallet), `research\map` (fog of war: the game's one fog map behind Reveal Map, 0.10.1; `BLIPS.md` and `blip_styles.txt` are the game's blip styles and icons behind Game Minimap Blips, decoded by `tools\re\blips\blip_styles.py`),
  `research\wardrobe` (the game's MetaPed look, its 241 categories, Take Off Everything and how a piece is put on and taken off in place), `research\camera` (the game's first-person view: the camera component, its fields and how Kerosene finds it), `research\weapons` (how a give lands, the carry limits and classes, and how Loadouts swap without drops), `research\wardrobe` (outfit natives, what works and the leads), `research\paint` (vehicle paint and parts, N/A), `research\relationships` (ped attitudes and wanted tuning, untested), `research\visuals` (how the overlay draws
  and captures, what ESP is built on, what's next).
  0.10.1 adds `research\criminal` and `research\temperament` (Criminal Profile: the condition behind Irredeemable, and the
  score with its bands and setter), `research\relationship` (Jason and Lucia's relationship and its range),
  `research\wanted` (the 6th star's score cap) and, in `research\vehicles`, the Key Cloner and fuel.

## Writing the changelog

The website (kerosene.gg/changelog) shows each release collapsed: the bold sentence it starts with, then one line per
bullet under **Added** (or Fixed / Changed when nothing was added), taken from each bullet's bold lead. So, in
`CHANGELOG.md`:

- Start the release with a **bold headline** sentence, then a short paragraph.
- One bullet per feature or fix, starting with a **bold lead** that makes sense on its own ("**Snow and Snow Day**",
  not "**Snow**"), at most 90 characters; the details follow it. Several bullets about the same feature become one.
- Sections are plain lines: `Added`, `Fixed`, `Changed`, `Removed`, `Known issues`, `Known limits`, `Not done`,
  `Research notes`, `Developer notes`. Developer and research notes are folded away and need no bold leads.
- To pick the summary lines yourself, put `<!-- highlights: One | Two | Three -->` in the release's intro.

`python tools/check_changelog.py` checks the newest release against these rules (`--all` for every release); the release
command runs it and stops on a problem.
