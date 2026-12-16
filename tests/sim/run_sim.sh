#!/bin/sh
# Runs Kerosene against a simulated game (Linux, g++). Needs: a ViceHook checkout (VICEHOOK=path),
# /tmp/veh_names.txt and /tmp/kits.txt (the vehicle / ped-kit name lists; see tools/_gen_default_lists.py).
set -e
cd "$(dirname "$0")"
VICEHOOK=${VICEHOOK:-../../../vicehook}
python3 gen_native_db.py "$VICEHOOK/data/natives-1794606036.json"
g++ -std=c++17 -O1 -w -Ishim -I"$VICEHOOK/sdk/inc" -I../../src sim.cpp training_test.cpp hashspawn_test.cpp addons_test.cpp bodyshape_test.cpp dump_test.cpp ../../src/*.cpp -o sim
rm -rf run && mkdir -p run/mods/Kerosene && cp -r ../../data/* run/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run/" ./sim
# Two sessions in a fresh trainer folder, including saved per-character lock targets.
(
training_run=$(mktemp -d)
trap 'rm -rf -- "$training_run"' 0
mkdir -p "$training_run/mods/Kerosene"
cp -r ../../data/. "$training_run/mods/Kerosene/"
KEROSENE_SIM_ROOT="$training_run/" KEROSENE_SIM_TRAINING=1 ./sim
KEROSENE_SIM_ROOT="$training_run/" KEROSENE_SIM_LAYER=minixs KEROSENE_SIM_TRAINING=2 ./sim
)
# Spawn by Hash (0.12.0): every kind, the page's actions, and Recent across two sessions.
(
hash_run=$(mktemp -d)
trap 'rm -rf -- "$hash_run"' 0
mkdir -p "$hash_run/mods/Kerosene"
cp -r ../../data/. "$hash_run/mods/Kerosene/"
KEROSENE_SIM_ROOT="$hash_run/" KEROSENE_SIM_HASH=1 ./sim
KEROSENE_SIM_ROOT="$hash_run/" KEROSENE_SIM_LAYER=minixs KEROSENE_SIM_HASH=2 ./sim
)
# Weapons > Aim Assist (0.12.1, selebate's #29): the run, then a second start on the same folder (Remember Options).
rm -rf run_aim && mkdir -p run_aim/mods/Kerosene && cp -r ../../data/* run_aim/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_aim/" KEROSENE_SIM_AIM=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_aim/" KEROSENE_SIM_AIM=2 ./sim
rm -rf run_aim
# Linux (0.12.1, wine.cpp): Windows, Gamescope (UseTakeFocus unset and set), Wayland (two starts) and Proton's Wayland driver.
for mode in windows gamescope gamescope-set wayland driver; do
  rm -rf run_wine && mkdir -p run_wine/mods/Kerosene && cp -r ../../data/* run_wine/mods/Kerosene/
  KEROSENE_SIM_ROOT="$PWD/run_wine/" KEROSENE_SIM_WINE_RUN=$mode ./sim
  [ "$mode" = wayland ] && KEROSENE_SIM_ROOT="$PWD/run_wine/" KEROSENE_SIM_WINE_RUN=$mode KEROSENE_SIM_WINE_SECOND=1 ./sim
done
rm -rf run_wine
# Remember Options (0.10.3): three sessions on one Kerosene folder.
rm -rf run_remember && mkdir -p run_remember/mods/Kerosene && cp -r ../../data/* run_remember/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_remember/" KEROSENE_SIM_REMEMBER=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_remember/" KEROSENE_SIM_REMEMBER=2 ./sim
KEROSENE_SIM_ROOT="$PWD/run_remember/" KEROSENE_SIM_REMEMBER=3 ./sim
# No Vehicle Ejection (0.12.1, #161): switched on on a bike, a restart, then off while mounted.
rm -rf run_ejection && mkdir -p run_ejection/mods/Kerosene && cp -r ../../data/* run_ejection/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_ejection/" KEROSENE_SIM_EJECTION=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_ejection/" KEROSENE_SIM_EJECTION=2 ./sim
# Heat (0.10.3): fake police records in memory.
rm -rf run_heat && mkdir -p run_heat/mods/Kerosene && cp -r ../../data/* run_heat/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_heat/" KEROSENE_SIM_HEAT=1 ./sim
# Fast Health Regeneration and Armour Vest (0.10.3).
rm -rf run_health && mkdir -p run_health/mods/Kerosene && cp -r ../../data/* run_health/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_health/" KEROSENE_SIM_HEALTH=1 ./sim
# Super Jump (0.10.3).
rm -rf run_jump && mkdir -p run_jump/mods/Kerosene && cp -r ../../data/* run_jump/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_jump/" KEROSENE_SIM_JUMP=1 ./sim
# Remove All Ammo through the ammo records (0.12.1, #120): a fake weapon pool in memory.
rm -rf run_ammo && mkdir -p run_ammo/mods/Kerosene && cp -r ../../data/* run_ammo/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_ammo/" KEROSENE_SIM_AMMO=1 ./sim
# Auto Drive and the 0.10.3 hotkeys.
rm -rf run_drive && mkdir -p run_drive/mods/Kerosene && cp -r ../../data/* run_drive/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_drive/" KEROSENE_SIM_DRIVE=1 ./sim
# Delete Current Vehicle keeps trying (0.11.1, #112).
rm -rf run_delete && mkdir -p run_delete/mods/Kerosene && cp -r ../../data/* run_delete/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_delete/" KEROSENE_SIM_DELETE=1 ./sim
# NEW tags (0.10.3): two sessions.
rm -rf run_new && mkdir -p run_new/mods/Kerosene && cp -r ../../data/* run_new/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_new/" KEROSENE_SIM_NEW=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_new/" KEROSENE_SIM_NEW=2 ./sim
# Grip (0.10.3).
rm -rf run_grip && mkdir -p run_grip/mods/Kerosene && cp -r ../../data/* run_grip/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_grip/" KEROSENE_SIM_GRIP=1 ./sim
# Vehicle Jump (0.10.3).
rm -rf run_vjump && mkdir -p run_vjump/mods/Kerosene && cp -r ../../data/* run_vjump/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_vjump/" KEROSENE_SIM_VJUMP=1 ./sim
# Pad combos for every hotkey (0.11.0): two sessions.
rm -rf run_padkeys && mkdir -p run_padkeys/mods/Kerosene && cp -r ../../data/* run_padkeys/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_padkeys/" KEROSENE_SIM_PADKEYS=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_padkeys/" KEROSENE_SIM_PADKEYS=2 ./sim
# The pad works the menu (0.10.2), and Spooner Mode on a pad: flying, looking, the object browser, rotating (0.12.0).
rm -rf run_pad && mkdir -p run_pad/mods/Kerosene && cp -r ../../data/* run_pad/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_pad/" KEROSENE_SIM_PAD=1 ./sim
# Key Bindings and Reload Plugins (0.11.0, Gamen0ut's #109): two sessions.
rm -rf run_keybinds && mkdir -p run_keybinds/mods/Kerosene && cp -r ../../data/* run_keybinds/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_keybinds/" KEROSENE_SIM_KEYBINDS=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_keybinds/" KEROSENE_SIM_KEYBINDS=2 ./sim
# The update check (0.11.0): what the servers answer, and what the menu does with it.
for m in newer:v99.0.0-alpha same:v0.11.0-alpha older:v0.10.2-alpha none: junk:latest off:v99.0.0-alpha; do
  rm -rf run_update && mkdir -p run_update/mods/Kerosene && cp -r ../../data/* run_update/mods/Kerosene/
  KEROSENE_SIM_ROOT="$PWD/run_update/" KEROSENE_SIM_UPDATE="${m%%:*}" KEROSENE_SIM_LATEST="${m#*:}" ./sim
done
# Mod Shop, Saved Vehicles, Brake Power, versions (0.11.1).
rm -rf run_shop && mkdir -p run_shop/mods/Kerosene && cp -r ../../data/* run_shop/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_shop/" KEROSENE_SIM_SHOP=1 ./sim
# Mission Launcher / Mission Replay (0.12.1-alpha feature branch).
rm -rf run_mission && mkdir -p run_mission/mods/Kerosene && cp -r ../../data/* run_mission/mods/Kerosene/
KEROSENE_SIM_ROOT="$PWD/run_mission/" KEROSENE_SIM_MISSION=1 ./sim
