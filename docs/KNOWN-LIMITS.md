# Known limits (alpha)

These need a native function GTA VI 1.0.2.1 doesn't have, or one nobody has found yet. The rows are in the menu,
marked **N/A**, and say what to use instead.

- Liveries. Custom paint and nitrous are in Vehicle > Vehicle
  Modifications (Vehicle Mods, since 0.10.2): they fit the game's own mod items with the four-cell fit (vehicle, item, false). Paint is matched to the
  nearest of the game's own paints (about 4,000 in 1.0.2.1), so an exact RGB value can land a shade off. A vehicle with
  no mod component (some can't be modded) ignores the calls: the menu says so. Mod Shop (0.11.1, build 1.0.2.1 only):
  Full Upgrade picks the highest "Stage" / "Level" by name, else the last part listed, which may not be the strongest
  in a slot with many parts. Parts for This Vehicle, Every Part in the Game and Show Every Slot use the game's add
  routine without the shop's kit check: a part made for another model may not show, or sit in the wrong place. Wheel
  and tire steps other than wheel size and rim offset are numbered (Width 1, 2...) in the game's order: their values
  aren't decoded yet. Part names are the game's English ones in every language; the game names only the 11,461 parts its shops sell. A colour without a name shows by its colour and hex, and a model's own part with no name anywhere in the game's files (about 15,900) as its slot and place, "Spoiler 3 (factory)". Saved Vehicles can't save the dirt
  (no getter in this build) beyond a dirt slot, or a plate's text (no plate natives). Unlimited Nitrous is EXP: its natives come from VISE's static research, not yet
  checked in game here.
- Police Siren (#126): traffic and NPCs don't pull over for it. A police car's siren is the engine's own code with its
  parts; no native makes ambient drivers react to another vehicle's siren.
- Wardrobe for NPCs, spawned peds and models you became (0.10.0, EXP, build 1.0.2.1 only): NPC Inspector > Clothing, Spawner >
  Ped Spawner > Clothing and the Wardrobe while you're a model work on the ped's live look through the game's own loader.
  The catalog is Jason's and Lucia's: a piece made for another body may not show (the notification says so). The game
  can dress an ambient ped again when it reloads it (peds you spawned keep their clothes). Put Clothes Back only knows
  the look from before Kerosene's first change in this session; a piece whose key the game's record doesn't hold, and
  that isn't in the catalog, can't be put back. Outfits are per model name. Hair and brow colours only show on the
  catalog's hairstyles (most peds' own hair isn't one): put a hairstyle on first.
- Reset Kerosene (0.12.0, Settings): Reset Settings to Defaults reloads Kerosene through ViceHook's plugin reload (the
  same as Reload Plugins); with an older ViceHook.dll that can't, the defaults come at the next game start, and nothing is
  saved to settings.ini until then. Your old settings are in `Kerosene\backup\reset-<date>-<time>\`: copy them back with
  the game closed to undo. Reset Characters to Original uses the restore points (Restore Character (Failsafe)): Jason and
  Lucia go back to the first whole look Kerosene saw of them, which is their look from before Kerosene only if Kerosene
  0.12.0 saw them before you changed them; with no restore point yet they aren't changed (you're told). The game's own
  progress (cash, training levels, story) is never reset.
- NPC gear in Extra Pieces (0.12.0, EXP): the pieces come from the NPCs' kits and are made for their bodies. One marked
  "big body" is cut for a larger model and may not show, or show oddly, on Jason or Lucia; the game decides. A piece
  that still shows nothing after its other keys are tried says so ("nothing changed on screen"). Most NPC pieces need
  the kit of a ped model that wears them: the first one from a kit takes a few seconds while the game reads that kit, and
  Kerosene keeps the last 24 kits registered; a piece whose kit doesn't come in within about 8 s says so. An animal costume's
  head is a separate mask ("Animal Costume N Head", in Costumes): the four suits the game's outfits give a head put it
  on with them, and since 0.12.1 the suit and its head are a set: the head takes the place of any mask, balaclava, hat or
  helmet (kept, and put back when the suit comes off, where nothing else has taken that place), another costume takes the
  old head off or swaps it, and a costume picked again puts a missing head back. Animal Costume 1 (style 1), 5 (style 1)
  and 6 (style 2) have no head in the game; the game's NPCs also wear gloves and shoes with some suits, which Kerosene
  leaves to you. Costume sets are checked in the simulator, not yet in game. The women's
  animal costume is in no kit, so it has no item id and isn't listed (the men's is). There are no radios in any kit. An
  item that comes in several packs is listed once per pack, with the same name and a style number. The
  game's own pieces (a shop or mission mask) are kept over a Wardrobe change, Put Clothes Back and saved outfits by
  their key or one built for them; one the game has no key for on that body can't be put back (the log names it).
- **Body Layers** (Wardrobe, 0.12.1, EXP, from Syarx's #66): Jason and Lucia only. Layers the game has no name for show
  their item number, so finding the one you want can take a few tries. A layer is kept off by taking it off again when
  the game puts it back, so it can show for up to half a second after a change of clothes, an interior or a respawn; if
  the game puts layers back more than 30 times in a minute they're left on (and you're told). A layer taken off without
  a key the game can rebuild can't be put back on its own: select it again (Kerosene stops keeping it off), then Put
  Clothes Back or a respawn brings it back. Kept-off layers
  are per body model, so they come back if the character's body model changes (Match Body, a mod).
- Character Looks (0.10.0, EXP, build 1.0.2.1 only): a look goes on once. When the game dresses the ped again itself (a
  cutscene, a respawn, a model change, an ambient ped reloaded) it picks a look of its own: choose it again. Only models
  with looks in the game's outfit data have any (the page says when one has none). Checked in game on you (all nine of
  cs_mandy's looks under larp); on NPCs it is the same call on another ped. A story model's own clothes have no key the
  game keeps: Put Clothes Back can only put such a ped back into the look it wore once Kerosene has seen that look (put
  it on once); until then it says to pick the look in Character Looks. Wearing Now leaves out pieces in categories
  Kerosene can't name (they may be the body), so an NPC piece in such a category isn't listed.
- Armour Vest (0.11.0): checked in game as Jason (the vest gave 150 / 150 armour; the armour profile alone gave none).
  On a model you became the vest goes on its look: whether that gives armour isn't checked yet. If it ends with "No
  armour", ViceHook.log has every vital before and after each step (`armour:` lines): please send it.
- Auto Drive (0.11.0): the game's driver AI drives, so it drives like the game's traffic (Calm waits at lights; a road it
  can't route to ends with "the car isn't moving"). A car goes to the road nearest the target. Cars are checked in game;
  boats, helicopters (they land at the end) and planes (handed back to you in the air) use the game's pilot tasks with
  GTA V's arguments and aren't checked yet. The driving styles are GTA V's driving-style flags: if one misbehaves, the log
  line (`autodrive:`) names it.
- Another program in front (0.11.0): the controller works the menu only while nothing of that program lies over the
  game; drag it to the other monitor (or minimize it). The keyboard needs the game in front. Both need the ViceHook.dll
  from the 0.11.0 download (an older one hides the menu whenever another program is in front).
- Hotkeys on a controller (0.11.0): a combo with the d-pad, A or B (the buttons that work the menu) runs only with the menu
  closed; RB + d-pad right can't be picked (ViceMenu's key); - can't be a hotkey (it's Back). Checked in the simulator,
  not yet in game.
- Remember Options (0.11.0): never brings back what shouldn't switch on by itself at a start (Noclip, Freecam, Ghost
  Observer, Freeze Player, Freeze Traffic & Peds, Riot Mode, Keep Area Clear, Stay Undressed, the clock and game speed,
  Clean Recording Mode), nor your game's own progress (Criminal Profile, Relationship) or the Heat switches. Options come
  back once you've been in control for 5 s. The 0.11.0 menu reorganization keeps every remembered option's key.
- Update check (0.11.0): it needs the internet once a start; offline, behind a firewall that blocks Kerosene, or with
  both servers down, the version just keeps its usual colour (ViceHook.log's `updates:` line says what happened). It
  reads the latest *release*, so a release that's only a draft or a pre-release on the servers isn't offered.
- Grip (0.11.0, works in game): there's no grip, downforce or per-vehicle gravity native in this build, so Grip pushes the vehicle
  into the road each frame it's on the ground (an impulse relative to its mass, along its own down axis). It's left out
  in the air, in water, tipped past about 70 degrees, for a passenger and in Noclip, and on boats, aircraft and trains /
  trailers (by category, plus the aircraft filed under Emergency & Military); a vehicle not in vehicles.txt gets it
  unless the game says it's a boat. `grip:` lines in ViceHook.log say which vehicles it held and which it left alone.
- Vehicle Jump (0.11.0, works in game): there's no vehicle-jump native, so it's a kick straight up. A car on its springs doesn't take
  all of it (#72 read 2.0 m/s from a kick of 3), so Kerosene reads the climb for a quarter second and adds what's
  missing, at most half a kick more: a vehicle that takes much less than half (if any does) jumps lower than asked.
  Each jump's `vjump:` line in ViceHook.log says how high it went: please send it if a jump is off.
- Police Siren (0.11.0, works in game, build 1.0.2.1 only): there's no siren native in this build, so it's the four siren parts of the
  police presets, put on with the game's add routine. It stays on that vehicle: there's no Remove yet, so its horn runs
  the siren from then on (spawn another for a plain horn). The first time in a session the parts are looked up (from the
  item catalog at once, or by a memory search of about 2 s); ViceHook.log's `siren:` lines say which way it went and
  how it ended: please send them if it doesn't work.
- No Vehicle Ejection (0.12.1, #161, build 1.0.2.1): motorcycles and bicycles only (a bike the game doesn't call one
  and Kerosene's list doesn't have, such as an addon model, isn't held); going through a car's windscreen is another
  mechanism, not covered.
- Remove All Ammo (0.12.1, #120, build 1.0.2.1 only): no ammo native lowers the ammo, so it writes the game's ammo
  records, found by a search the first time in a session (a few seconds, when other jobs wait), and again after a load
  moves them. Throwables are left alone (at 0 the game takes them away). A weapon it emptied is filled again by Refill
  All Ammo, Infinite Ammo or giving it again (the game's own refill can't).
- Aim Assist (0.12.1, #29): the head and chest are fixed heights above the ped's middle (the game's bone positions
  aren't confirmed yet), so a crouching, lying or seated person can be missed high in Bullet mode (Direct Hit takes its
  damage anyway). The lock follows a target between its 15 looks a second, so the person nearest the crosshair can
  change a moment late. Bullet mode fires a bullet from just in front of the target, so with the Line-of-Sight Check
  off it reaches people behind walls. A bullet that doesn't hurt is made up for 0.15 s later; a target the game won't
  let you hurt (a story character in a scene) can't be killed this way either. Shots go where the lock is even when a
  closer person stands in the line of fire. The circle and box are drawn by the overlay, so they show in recordings
  unless Visuals > Hide From Capture is on.
- Super Jump (0.11.0): there's no super-jump native, so Kerosene shapes the game's own jump, and the game fights it near
  the top: up to about 20 m you get close to Jump Height, above that less (50 m reaches about 38 m). A wall in the way
  stops the push along the ground. Explosive Landing (0.12.1, #138) needs a fall of 1.5 m or more (not a hop onto a
  ledge); its blasts hurt everyone around you, bodyguards included, and set nearby cars alight (one that blows up after
  the landing's protected second can still hurt you).
- Heat (0.11.0, build 1.0.2.1 only; Player > Wanted Level > Heat): Clear Heat and the clothing, appearance and vehicle
  icons work on the police records in the game's memory, with the wanted stars still on too (0.11.1, #114), which have no fixed address: the first option looks for them
  (a few seconds), in writable memory below 8 GB, where every record seen in game was. If a heat is on and an option says
  there's none, they weren't there: tell us (ViceHook.log has a `heat: searched` line). The weapon icon isn't stored: the
  game checks it live (a weapon in your hands in the area), so it can't be cleared. The heat level can only be ended:
  writing a higher or lower tier changed the record but not the red stars. The CCTV, cloud CCTV and couple icons haven't
  been seen in game yet. See [research/heat/NOTES.md](../research/heat/NOTES.md).
- Body Shape (0.10.0, EXP, build 1.0.2.1 only): Jason and Lucia only, never a model you became (those keep the game's
  body). Not yet checked in game. A body control the game keeps setting itself (one an animation drives) is left to the
  game: the slider stops holding it until you move it again. Size goes from the character's own up to 125%, never
  smaller. Face, fit, bounce and standing need the game's skeleton-posing routine untouched: with another mod that
  hooks it (the Modmee Character Editor itself), they stay off and the page says why; body sliders and size still work.
  After a fault in a game call that part is off until the game restarts (ViceHook.log says which).
- Outfits (0.10.0): a story model's own clothes have no key, so its outfit is saved as its look plus the pieces put on
  or taken off; until Kerosene has seen that look (put it on once in Character Looks) the outfit isn't saved. A piece
  with no key that isn't in the catalog can't be put back on a ped that no longer wears it (it's kept when it's on),
  unless the game's own key builder knows it for that body (0.12.1: Wear by Hash pieces, in an outfit's 1:1 list).
  Outfits saved by an earlier 0.10.0 build were never written (they were dropped when the file was saved). Wearing an
  outfit of another model on an NPC swaps the NPC for a new ped of that model (its tasks and ties to a mission don't
  carry over); Jason, Lucia and bodyguards aren't swapped. 0.11.0: every outfit also keeps every piece worn when it was
  saved and ends with a 1:1 pass; a piece with no key of its own (some of a story model's own) only comes back with its
  look, a piece of a category Kerosene doesn't know is never taken off (it can be part of the body, as cs_mandy's skin
  parts were), and hair only comes off once the saved hair is on, so those can still differ: the notice says how many,
  ViceHook.log which. Body Shape isn't part of an outfit. Checked in the simulator, not yet in game.
- Jason and Lucia: a piece the game won't add to their wardrobe (most unowned ones) is worn on the live look only, so a
  safe house, a respawn, a mission or Put Clothes Back takes it off again (they dress from the wardrobe). Since 0.11.0 a
  saved outfit, and a piece put on from the Wardrobe, goes on in one build of the game's own dressing with every piece in
  it (what's on now, less what the new piece replaces; over a mission or cutscene look a piece still goes on over it);
  a piece the build leaves out goes on by hand once the build has landed and is checked twice
  ([#75](https://github.com/ACDevkit/Kerosene/issues/75) by BrianFinch-1). 0.12.1: a piece outside the catalog (Wear by
  Hash) is never in that build: it goes on by its key after the build has landed, so an outfit with one takes a few
  seconds instead of about one. A piece the game keeps removing is named in
  the notification ("... except N pieces ..."): select the outfit again. ViceHook.log says how many pieces each build
  took ("in one build: N pieces, N taken by the build"). Checked in the simulator, with a late build too, not yet in
  game.
- Wardrobe lists ([#76](https://github.com/ACDevkit/Kerosene/issues/76) by IAmZT90, [#89](https://github.com/ACDevkit/Kerosene/issues/89) by xiaomingwa, 0.11.0): a piece is listed for Jason or Lucia by the catalog's gender tag, or for an
  untagged piece by the shop that sells it (the 0.11.0 audit); the few sold nowhere and untagged (54 tattoos, hair
  colours, brow gels) show for both. With Both Genders on, the other character's pieces may not fit or show.
  69 pieces have no name anywhere in the game's files: they're numbered per kind ("Tattoo 3 (no name in the game)").
- Extra Pieces (0.11.0, EXP): the game's pieces outside its catalog (kit table, story outfit sets) have no names and
  are numbered; some kit pieces are shop displays (a single shoe, an open or closed variant) and may not show on a
  body. A saved outfit keeps such a piece by item only, so one that comes in several packs comes back in its first.
  Phone cases go through the character's inventory, like an unowned wardrobe piece: one the game won't add says so.
  Not yet checked in game. NPC-only outfits and cutscene-only pieces aren't listed: their files (the game's `.#kit`
  archive and the cutscene MetaPed archives) aren't decoded yet; Character Looks and Dress Me Like This Ped reach many.
- Character Looks for Jason and Lucia (#40, 0.11.0): a look is the whole outfit of their own model, put on the real
  character; the game dresses them from the wardrobe again at its next change (a mission, a cutscene, a safe house), so
  choose it again or save it in an outfit. An outfit that exists only inside one scene, in neither the game's catalog
  nor the model's looks, can't be listed.
- Animal Controls (0.10.0, EXP): the attack is Kerosene's own pounce and hit; the game's attack task only plays the
  bite clip, and some species may have none (the hit still lands). Calls use the game's bark and warn tasks, so a
  species without one is silent. A bird the game won't fly can be flown with Player > Noclip. Some species may have no attack or sound of their own (fish, insects).
  A water animal can't get along on land: become it in the water. Every animal model in the name list is listed; one
  the running game rejects is hidden, so the count in game can be lower than 310.
- Key Bindings (0.11.0): a binding runs with the menu closed only, one row a frame. Keep From Game needs the layer's
  per-key keyboard filter (the one that lets WASD through with the menu open); without it the game gets the key too, and
  pad buttons always reach the game, as the hotkeys' do. A row is found by its page and English label: a row whose label
  changes with what it shows (a saved slot's name) can't be found once it changes, and the binding says so. Checked in
  the simulator; in game only #109's own keys so far.
- The menu is ViceHook's own window over the game (GTA VI has no drawing natives), not part of the game's picture:
  screenshots and recordings show it unless Visuals > Hide From Capture is on. Lossless Scaling and Magpie are handled
  since ViceHook 0.3.4 (the menu is kept out of their capture and drawn over their picture: #61); another scaler or
  frame-generation tool that captures the screen can still show it twice (its WGC capture, which takes the game's
  window alone, avoids that). On Linux, a separate window over the game isn't always shown: under Wayland through
  XWayland it can be black, invisible or flicker, so play borderless (Alt+Enter) or start with `PROTON_ENABLE_WAYLAND=1`
  (#22, #87; Kerosene says so once, 0.12.1). On niri neither helped in #87. Under Gamescope Wine keeps the keyboard from
  the game unless `UseTakeFocus=N` is set in the prefix's `HKCU\Software\Wine\X11 Driver`: since 0.12.1 Kerosene sets
  it when it isn't set (restart once), and clears the overlay's last picture that Gamescope kept showing after the menu
  closed (#38). Another plugin's drawing can still be left on screen there until ViceHook does the same. Drawing the
  menu inside the game's picture comes with the move to VISE.
- Reload Plugins (0.11.0): its key is ViceHook's, changed only with the ViceHook.dll of Kerosene 0.11.0 (ViceHook 0.3.3);
  another ViceHook.dll keeps Insert. Each mods folder's ViceHook has its own `ViceHook.ini`.
- Addons (0.10.0): ViceHook loads plugins only when the game starts or on its reload key (Insert unless moved), so a new addon copied in
  while the game runs shows up after that (Rescan Addons only finds plugins ViceHook has already loaded). An addon is
  native code in the game: Kerosene catches its crashes and exceptions and switches it off after three in 30 seconds,
  but an addon that overwrites the game's memory or never returns can still take the game down. Only install addons
  you trust. Addon spawning (API 1.2, 0.12.1, Kyuhl's #102) works from an addon's own jobs only, up to 64 spawns alive per
  addon; what an addon spawned stays when it stops (Clear Area removes it). Checked in the simulator, not yet in game.
- Playing a single animation clip (1,424 scenario animations work).
- Aborting a mission or skipping a checkpoint directly: Force Mission Fail runs the game's own fail screen; Mission
  Launcher > Abort / Skip Stage / Restart Stage / Restart Mission use the game's Pause-channel UI events and direct
  in-VM MissionReplayService replay (0.12.1-alpha feature branch, build 1.0.2.1 only; not yet checked in game). The
  direct replay path needs the story script thread and GC scope; there is no legacy Pause > Progress UIApp fallback.
  Out-of-order replays can break story progress: back up saves first.
- Hiding the game's own HUD (Clean Recording Mode hides everything Kerosene draws).
- Wardrobe: since 0.9.2 pieces come off and go on in place (build 1.0.2.1; other builds still respawn the character,
  which can move you to the story character's safe house). A hairstyle, hair colour, tattoo, makeup or nails can't be
  taken off on screen (the game keeps them): the menu says so; put another on instead. Take Off Everything (0.9.2, EXP)
  works on the live character instead, through the game's MetaPed code (build 1.0.2.1 only): everything but the body comes off, and a
  model with no body under its clothes only loses its accessories. Nothing puts a borrowed model's clothes back yet
  (pick it again in Model Changer); Put Clothes Back dresses Jason or Lucia in their wardrobe outfit in place. Take Off
  Everything is one pass: a safe house, an interior or a respawn dresses the character again. Stay Undressed (0.9.2,
  EXP) checks twice a second and takes the clothes off again; it is session only and switches itself off when you dress.
- Cash is EXP and for game build 1.0.2.1 only: Player > Add Cash / Set Cash change the wallet through the game's own
  inventory code (not a native), so they switch themselves off on any other build. The game's own cash display shows
  the new amount the next time it shows cash (a shop or a purchase); the wallet holds at most $20,000 (the game's own limit, above it the shops reject purchases), and Set
  Cash needs at least $1 in your wallet first (the game removes an empty cash item): Add Cash (0.10.1) works from $0, as
  it pays through the game's own transaction, and pays the character you control (an NPC without a wallet of its own
  can't take cash). BuckMe (0.12.0, #53): Add BuckMe and Set BuckMe pay into your story character's BuckMe account through the
  game's own transaction, as a deposit, so the money can be spent, withdrawn and moved to family savings. The account's own
  limit applies (it grows with the story; "That's all BuckMe holds for now" says when it's reached), and $999,999,999 at most.
  Set BuckMe only raises the balance: the game takes money out only through a spend or a transfer. Up to 0.11.1 Add BuckMe
  wrote the number: it showed, but the game refused bank transactions until a reload, and above the account's limit it
  didn't show at all; loading the save again puts such an account right. Paying in only works as Jason or Lucia (not as a
  model) and on game build 1.0.2.1; elsewhere the rows are N/A rather than writing the number. See `research\cash\NOTES.md`.
- larp only: larp itself can stop with "GPU device removed" after a while (its own GPU work fails). The fix is
  the NVIDIA driver setting 0x001abc0f (GIMZZY's play.cmd offers to set it; for plain larp the CNF announcement has the NVIDIA Profile Inspector steps). See `research\larp\NOTES.md`.
- Nerr (0.10.1): Kerosene runs there as under larp (it is larp's program, `runtime\bin\larp.exe`). Since 0.10.2 it has
  keys of its own (menu F5, clean recording F8, Ghost Observer Home), since Nerr keeps F1 to F4, F7 and F9; Nerr's larp
  showed no force on-foot key (checked 2026-12-10). If a later Nerr adds one on F5, move the menu in Settings >
  Hotkeys. Nerr's own "Load local DLL and ASI mods" setting must stay off:
  Kerosene starts through its loader (`runtime\bin\xinput1_4.dll`), and Nerr's could load it a second time. With
  Menyoo on, Menyoo keeps F7. Tested in game on Nerr 4.0 r5 (menu, noclip, wardrobe, model change, vehicle spawning).
- Controllers (0.10.2): Kerosene reads Xbox pads (through ViceHook's XInput), PlayStation pads (DualShock 4, DualSense,
  DualSense Edge) and Switch Pro pads (8BitDo in Switch mode too) for the menu itself, USB or Bluetooth. Other
  DirectInput pads (a generic USB pad, an 8BitDo in D-input mode) reach the menu only through a layer that reads them
  with `SDL3.dll` (larp and its forks). A pad hidden by HidHide reaches it only as the Xbox pad DS4Windows makes of it.
- bandaid (0.10.2) is supported from its README, not tried in game: the loader beside `target\release\bandaid.exe`
  assumes bandaid loads `xinput1_4.dll` from its own folder as larp and Vodka do, and ViceHook finds the game in it as
  in larp. If the menu doesn't open there, send `target\release\mods\ViceHook.log` (or say there's no
  `ViceHookLoader.log` in that mods folder: then bandaid didn't load the loader). A `cargo clean` deletes Kerosene.
- darner v2026.12.08.01 and newer load the mods folder only with `DARNER_MODS=1` in `darner-settings.txt` (issue #60).
  `install.bat` adds it to darner's home (`%LOCALAPPDATA%\darner`, the DARNER FOLDER picked in darner's F1 menu, or
  `DARNER_HOME`), which is where darner.exe reads it wherever darner.exe itself is. A darner update that resets its
  settings can take it out again: Kerosene then doesn't load at all, so it can't tell you; run `install.bat` again or add
  the line by hand. darner's source / script folder (the one with `.darner-root` and `Play-Darner.cmd`) applies a
  `darner-settings.txt` of its own at every start: `install.bat "<that folder>"` adds the line there too; the installer
  doesn't search for such folders by itself. A Windows environment variable doesn't work.
- Keyboard with the menu open (0.10.2): only the menu's keys are kept from the game, through the layer's own keyboard
  imports (GetAsyncKeyState, GetKeyState, GetKeyboardState, GetRawInputData in its .exe, the DLLs beside it and the game
  image) and the game's GameInput keyboard reading. A layer that reads the keyboard some other way could still see the
  arrows and Enter while you work the menu; if none of its keyboard imports is found at all, the menu keeps the whole
  keyboard from the game, as before (Kerosene's log says which: `keyboard:` lines). `menu_keys_only=0` keeps it whole anyway.
- W and S in a vehicle (0.10.2): where the layer leaves them out, Kerosene adds full throttle or brake through the
  game's GameInput pad reading; it has no half throttle, and a layer that has no stand-in pad at all (the game reading
  the keyboard itself) gets nothing added. A layer that made W the left stick still also pushes the stick, so in an
  aircraft W pitches the nose as well as adding throttle (the layer's mapping, not Kerosene's).
- Controllers in the game (0.10.2): a pad the layer doesn't read is shown to it as an Xbox pad (XInput slot 1), so its
  in-game prompts are Xbox ones, and rumble and the light bar aren't passed on to the pad yet (the game's rumble is
  accepted and dropped). Since 0.11.0 a kind of pad the layer reads itself is never emulated: Kerosene reads that from
  the layer's program at start (`SDL3.dll` loaded: every kind; larp's PlayStation reader, "PlayStation pad connected",
  in LarpCity, larp-amd, MiniXS, Vodka, larp-dilih, darner and VIctory-NVIDIA's forks, or foxhound's, which Ocean
  Drive took in with foxhound 0.8.2: DualShock 4 and DualSense; darner's generic reader: Switch Pro; unless
  `LARP_DUALSENSE`, `DARNER_DUALSENSE`, `VICTORY_DUALSENSE`, `VICTORY_HID_PADS`, `DARNER_GENERIC_PADS` or
  `VICTORY_GENERIC_PADS` is `0` in the environment or, for darner's, in `darner-settings.txt`) and from play (the game getting a pad's presses from the layer, or a d-pad, A or B press with the menu
  open, which only a layer reading the pad itself can hand on). Otherwise it decides from what the layer's GameInput
  hands the game while you press buttons with the menu closed and the game in front: 3 separate presses over 2 seconds
  that never reach the game. Up to 0.10.2, 45 frames sufficed, so LarpCity holding its input back (prewarming, its F10
  menu) could get a DualSense it reads emulated too; it then read Kerosene's copy instead of its own and its mouse
  camera went to the right stick. A reader switched off somewhere else (darner's settings in a DARNER FOLDER picked
  in its F1 menu) isn't seen: `pad_emulation=2` emulates anyway, `pad_emulation=0` never. Ocean Drive's source and
  darner's couldn't be read here (both hosts out of reach); darner's program and its README were checked, and Ocean
  Drive, like VIctory, never holds the game's input back, so what the game gets decides rightly there. It needs the layer to read pads through XInput imports (VIctory, Ocean
  Drive, larp without `SDL3.dll`) and the game's GameInput to be found. Not tried in game yet: the Switch Pro pad under
  a layer with its own PlayStation reader (emulated while no pad the layer reads is connected).
  `SDL3.dll` goes only where it's needed (0.11.1, #108): into a larp that has none and no PlayStation reader of its own,
  or for a pad connected that neither the layer nor Kerosene reads (an 8BitDo in D-input mode, a generic pad: looked
  for when `install.bat` or `update.bat` runs, so plug such a pad in before, or add `SDL3.dll` and an empty `SDL3.keep`
  by hand). Where larp reads PlayStation pads itself, `SDL3.dll` turns that reader off, and with it a DualSense's
  adaptive triggers, light bar and PS5 rumble; Kerosene's own copy is taken out there, a layer's own is never touched.
- MiniXS (0.10.2): Kerosene's menu is on F4 there (clean recording F2, Ghost Observer Home, First Person End): MiniXS
  keeps F1 and F10 (its menu), F3 (its panel), F5 (force on-foot), F6, F7, F8 and F12 (read in its source). Its mods
  folder is `%LOCALAPPDATA%\larp\mods`. Works in game (0.10.2).
- Vodka (0.10.1): Kerosene keeps off Vodka's F5 to F10, so the menu is on F4 there (Ghost Observer F2, clean recording
  F3, First Person F12). Vodka has no `bin` folder: the loader must be beside `vodka.exe`, and one copied into a `bin`
  folder there does nothing. Vodka's own first person (F7) and Kerosene's are the same view: use one of the two. Works
  in game under Vodka (2026-12-09; the port is woxa99's, pull request #20).
- Model Changer: the story needs the real Jason or Lucia (issue #41). This build can't change their model in place
  (SET_PLAYER_MODEL only queues a request nothing applies in free roam), so a model is a new ped your control moves
  into, and the real character is kept hidden until Restore Original Character. Everything of the story that looks for
  them fails while you're a model or an NPC you play as: the character swap, holding hands, talking and the other
  interactions with your partner (also once they've got in and out of a car), talking to people, starting missions, and
  barbershops and clothing shops (they show the hidden character beside you, and nothing changes on you). Opening
  Contacts on the phone crashes the game. **Phone Guard** (Model Changer, on by default) asks the game four times a second
  whether the ped you control has the phone out (IS_PED_RUNNING_MOBILE_PHONE_TASK) and, when it comes up, puts you back
  in your story character at once, by Restore Original Character's own path, with a notification saying why: once per
  opening (a restore the game refuses isn't tried again until the phone has been put away). Switched off, Contacts
  can crash the game again. Checked in the simulator, not yet in game: whether the restore always comes before a quick
  tap on Contacts, and that changing ped with the phone out is clean (the phone native's second argument has no name in
  the NativeDB; Kerosene passes false). The first time in a session you become someone, a notification lists what
  doesn't work. What to do: Restore Original Character before a mission, a shop, your partner or the phone (it can be on
  a key: Model Changer > Restore Character Key, or Settings > Hotkeys; none until you pick one). To change how Jason or
  Lucia look, stay them and use the Wardrobe (Clothing, Hair & Body, Character Looks, Outfits, Body Shape): it changes the real character
  in place, so the story keeps working.
- Restore Original Character (0.11.0): it works after a restart, a reloaded save or a hot reload (state.ini keeps who
  you left across game runs), from a model, an NPC or a worn look. From a model: the hidden story ped of this run, else
  Jason or Lucia from the game's persistent record (revived, spawned, or despawned and spawned again), else the lead the
  game put in the model's body rebuilt from that record, else the other lead with a notice. Not checked in game: a save
  made while you're a model (Become Them) and loaded after a restart; whether the record then always builds the lead in
  their own body (the log says "still not theirs" if not). From a worn look (checked in game, 2026-12-11, under Vodka):
  what they wore before the look is put back piece by piece (see Wear Their Look below), which builds them afresh from
  their record for a moment: a hidden stand-in holds the camera, with no fade. A switch the game refuses (a phone, a
  scene, a mission start) is said and tried again on the next press. Restore never moves control off a ped it can't
  tell isn't yours.
- Restore Character (Failsafe) (0.12.0, Model Changer and Wardrobe; #149, discussion #140, #101): checked in the
  simulator, not yet in game. A restore point is only taken from a whole look: a head, and a body layer (basetops /
  basebottoms, bodyuppers / bodylowers, fullbody) or, on a body whose layers the game doesn't list, at least four other
  body parts (the first point) or half as many as the lead's point has. A lead who has never been seen whole since
  0.12.0 has no point (their Original Outfit is used when it's whole); Restore then repairs only the head and body, with
  their own model's look 0 (its hair and clothes). The head and body go back by their keys only when the game's record
  of them held a key at capture (else look 0). Restore builds the lead once from the game's story record: a save that
  baked a broken look in builds it again, which is why the repair follows the build and why you're told to save
  afterwards; until you save, every load brings the damaged look back. Restore Lucia while you're Jason (or the other
  way) uses the game's character swap, which the story refuses at times (said). Body Shape values aren't part of the
  point (Body Shape keeps its own). Restore Both Characters ends on the lead you started on.
- Wear Their Look (0.11.0, Model Changer's default Mode): you stay Jason or Lucia in another character's look, so the
  story works; checked in game (2026-12-11, under Vodka), Match Body's switch included. The game dresses its leads again itself (cutscenes, safe houses, respawns,
  loads, shops): the look comes back within a few seconds (Keep It On), so you can see your own look for a moment, and a
  mission that keeps its outfit on you pauses it after five tries in a minute (Wear Again). A clothing shop or a
  barbershop changes the real character, and the look goes back on top. The look is built for its own model's
  skeleton, so **Match Body** (on by default) switches you to Lucia for a woman's look and to Jason for a man's, through
  the game's character-swap core (`_CHANGE_PLAYER_TO_PED` into the other lead, as VISE's protagonist switcher does;
  not yet checked in game from Kerosene). It only switches on foot, out of a loading screen; otherwise nothing is worn
  and the notice says why (Match Body off wears it as you are, stretched). The unnamed native scripthook-vi calls
  `_IS_OTHER_PROTAGONIST_AVAILABLE` said no in game with Jason unlocked in free roam, so it's only logged, and the game's
  ready check (`_IS_PROTAGONIST_PED_READY_FOR_SWITCH`) is waited on for 2 s and then the swap goes ahead, as in VISE. A
  lead the game has parked out of the world is spawned from their persistent character for the swap (as Story
  Characters > Spawn does), with a notice: in a part of the story that belongs to the other lead (a chapter you play as
  one of them, or before the other is unlocked), swap back before a mission or saving, since a save made as the
  "wrong" lead there is untested. It's a body swap where you stand (the other lead is put on your spot and heading, the one you left a
  step aside; a lead parked far away is fetched), with no switch scene or fade. Mid-mission, switching can upset a mission that
  expects one lead: switch in free roam. 0.12.0: the swap Match Body makes is remembered (`state.ini`, across game runs),
  and Revert to Yourself or Restore Original Character swaps you back; it's forgotten once you're that lead again some
  other way, so the story's own switches are never undone. A save keeps whoever you play when you save. Player > Jason &
  Lucia > Swap Character swaps by hand (the same swap, so the same limits: on foot, outside a vehicle, when the story
  lets you). A save made after a Match Body swap in 0.11.1 or earlier has nothing remembered: use Swap Character.
  Bodies come from DurtyFree's 1.0.2.1 ped data; a model not in it goes by its
  name (`_f_` / `_m_`), else it isn't switched for. A child's, an XXL or a bodybuilder's look still doesn't fit either
  lead's size, and Jason and Lucia are a bit taller (1.027) or shorter (0.942) than most models (1.0).
  Your voice, walk and moves stay yours. While a look is worn the Wardrobe's clothes, outfits and Character Looks on
  you are paused (Revert to Yourself first); Take Off Everything still works. Animals and models with no look of their
  own can't be worn: they're become, with the old limits. The look is watched by its head, body and hair pieces only.
  The game's own accessory menu (the bandana) works on the real character's clothes: if the game redresses them for it,
  the worn look goes back on and the change shows after Revert to Yourself.
  **The way back** (Restore Original Character, Revert to Yourself): the game keeps an outfit of its own for each lead,
  and one it put together while they wore a look holds the look (a save made in it keeps it too), so taking the look off
  once isn't enough. Kerosene takes what they wear the moment their first look goes on (`wear_look.ini`, `<lead>_before`,
  every piece with its key), reads the look's own pieces once off a hidden ped of its model, clears the outfit the game
  holds for them (kept for Restore Story Outfit), builds them afresh from their story record, dresses them from their
  wardrobe and then puts back exactly the pieces they wore before: extra ones off by item, missing ones on by their key,
  a fresh build again when the head or body differs, watched for 6 s. A guard then takes a piece of the look off within
  a couple of seconds if the game puts it back (pieces they wore before, their wardrobe's and their body's are never
  touched). Since 0.11.1 it costs one read a second (nothing more while their outfit doesn't change), never fights
  tattoos, make-up or skin detail, leaves alone for good a piece the game puts straight back after three fixes
  (`<lead>_settled`; a head or body only when no fix held at all; cleared by your own Restore, Revert or the next look),
  and pauses with a notice after 4 fixes in five minutes, kept until your own Restore. Only the head and body need a
  fresh build: nails, eyes, teeth, lashes and colouring go back on piece by piece, and one with no key (a nail job put on
  with Kerosene isn't in the story record) is left as the build made it, logged. After a look of the lead's own model
  (Jason in one of Jason's looks) the guard steps aside: its pieces are their own (0.11.1, #124). A piece with no key of its own on this body (some of a story model's
  own) can't be put back by itself (logged). Looks worn before this build have no "before": the first Restore builds the
  lead afresh from their record and wardrobe instead. Every step and piece is in ViceHook.log (`way back:`).
- Fighting as another ped (0.11.0): the ped you become gets your brawling style, attributes, the player's health
  settings, side, interaction personality, health and carried weapons, and loses four flags that block a player
  fighting (Fight Like Your Character). Not yet checked in game: whether that's everything the game needs for melee,
  lock-on and grapples on every model. If a model still can't do something, Model Changer > While You're a Model > Check
  logs what differs from your story character (`as player check` in ViceHook.log), and Copy Flags (EXP) copies the rest.
  The story itself (missions, the character swap, shops, your partner) still needs the real Jason or Lucia (#41). An
  animal keeps its own moves (Animal Controls) and carries no weapons.
- Play as Nearest NPC (0.10.1) works through the Model Changer's control switch, so it shares its limits: it doesn't
  check for a mission or a cutscene (the guesses for those in the pull request were left out). It only takes the
  street's own people (population types 1-5) and peds you spawned: taking the prison prologue's inmates (type 8)
  crashed the game, so in a story scene it finds nobody to take, and Copy Nearest NPC becomes a copy of them instead. It won't take story characters, your bodyguards, animals or anyone in a vehicle,
  and won't start while you're in a vehicle. Saved NPCs save what a ped wears through the Wardrobe; for a model with
  looks (the prison's m_int_prolo_f_00 has 72) the first save learns the model's loaded looks on a hidden ped (a few
  seconds, once, kept in look_items.ini) and picks the look holding the ped's clothes, or the closest one; a ped
  dressed in pieces from several looks comes back in that closest look.
- World: Clear Area clears with Kerosene's own deletion and works; its **Spare Story Missions** check (by the game's
  population type) and the game's own `CLEAR_AREA` flags aren't confirmed in game yet, and Traffic / Pedestrian Density,
  Peds Flee, No Random Police and Gravity are EXP (never checked in game). Density changes how many *new* cars and
  people appear; Clear Area removes what's already there. None (0.11.1, #111) also switches the game's random trains and
  boats off and removes the traffic or people that still appear within 100 m every second; how much it takes in game
  hasn't been measured yet.
- Teleports onto water (rivers, canals, the sea) ask the game for the water height (GET_WATER_HEIGHT_NO_WAVES), not
  checked in game yet. Without an answer you land on the river bed (and swim up), or at sea level where the ground is
  below it. Interiors still land on the building (often the roof) until their spot is fixed.
- Reveal Map (World, 0.10.1) can't be undone: the cleared fog is kept in your save, and the game can only fog the whole
  map again (places you explored yourself too), so the row asks for a second press. See `research\map\NOTES.md`.
- Relationship (Player, 0.10.1) can only be set on game build 1.0.2.1 (it widens the range the story allows in the
  game's memory for the call); elsewhere the page shows the value. Criminal Profile's Irredeemable is the game's
  "permanent" state; Kerosene takes it away again, and it was tested on a throwaway save, so try it on one first.
- Training Levels (Player > Jason & Lucia, 0.12.0) works on game build 1.0.2.1 only: it finds the Fitness app's record
  in the story's memory, a second or two after a Training page opens (elsewhere the page says the data isn't ready, and
  a saved lock can still be switched off). The visible body follows a strength change after a save and reload. A level
  set here skips the game's own workout, so Kerosene gives the +10 max health or stamina that workout would; Lucia's
  special fifth strength level gives none. Locks belong to Jason and Lucia, not to a save: a locked level is put back
  in any save you load until you switch the lock off (or use Turn Everything Off).
- Lock Cash keeps your story character's wallet, not an NPC's you play as. Lock BuckMe only tops the balance back up, paying
  in what was spent through the game's transaction (0.12.0), up to the account's limit, and only while you're Jason or Lucia. 6 stars needs Never Wanted off. Clear Wanted Level (0.12.1, #85) holds the stars at
  0 for a second in a chase so the police drop the crime, twice at most; if they come back anyway it says so (Never Wanted
  ends it). Its heat clear is the Heat page's, game build 1.0.2.1 only. Checked in the simulator, not yet in game.
- Full screen: ViceHook draws the menu in its own see-through window over the game. Up to 0.9.2 it picked the game's
  window once at start, and the menu could stay hidden in larp's full screen; the ViceHook shipped with 0.10.0 covers
  whichever game window is in front, on any monitor and scaling (checked in full screen on LarpCity 1.2.5 rc1 at
  2560x1440 and larp-amd at 1920x1200). A truly exclusive full screen would still hide it; larp's full screen is a borderless window. Kerosene
  reads the pad directly as well (0.9.2), and ViceHook.log's `overlay:` lines explain a hidden menu.
- Weather (0.9.2): set the game's own persistent way (read from its code) and checked in game. Mission weathers
  are made for one mission's scene and can look odd elsewhere. Snow (EXP): GTA VI draws no falling snow of its own,
  so Snow is its hail effect on a rainy sky plus its snow level (snow on cars, specks on grass); the roads don't
  turn white. The snow level is one value in the game's memory, written only on 1.0.2.1 after a check. Falling rain
  doesn't draw under the PC layer we test on (larp):
  the game's own Heavy Rain and Thunderstorm weathers darken the sky and bring wind, thunder and rain sound, but no
  drops, with or without Kerosene. Kerosene sets everything the game uses for rain (the weather and its rain module);
  the drops are the GPU particle pass, which is the layer's to fix. Rain (EXP) uses the script timecycle slot, so a
  mission that sets its own timecycle look takes turns with it.
- Bodyguards: police outfits can't be bodyguards. In this game a police model won't fight police and goes after you
  when the police come for you, whatever Kerosene sets (its group, law flags, combat profile), so the SWAT types are gone
  and a cop can't be recruited (0.9.1). See `research\bodyguards\POLICE.md`.
- No Trackers (0.9.2, checked in game): a tracker is a part from the car's factory preset. Kerosene takes it off with
  the game's own remove-part native. If a build ignores that call from a plugin, a plain spawn is put on a tracker-free preset (its paint and trim can differ from what the game picked), but a police
  version keeps its police preset and so its tracker (you're told), and so do the 16 models whose every preset has one
  (Astron, Cavalcade, Dubsta, Hermes, Spritz, Gresley XT, Ripley, Riot, the military ones, Ambulance, Fire Truck, Dibnah).
- Spawn by Hash (Spawner, 0.12.0): models (vehicles, peds, objects) are 16-digit keys and items (clothing, parts,
  weapons, presets) 8-digit hashes; an 8-digit "model hash" from a GTA V tool doesn't exist in GTA VI (type the model's
  name instead). Objects are new in 0.12.0 (the game's object create, as Kyuhl's Spooner #106 and ViceHook do it): a key the game
  accepts but can't place says it didn't load. A clothing piece goes on only a body it
  has a version for (the game decides); a preset applies only to its own model's kits; a part made for another model may
  not show. Only what this page spawned is deleted by its Delete rows. The text box takes 40 characters. A key the game
  doesn't know at once is loaded and asked again (a second or two, "Asking the game"). Names from older GTA VI name
  lists that 1.0.2.1 doesn't have (such as a_c_alligator_01: the game's own are crr_alligator_american_m_00 and the rest
  of the cr*_ names) say the game has no such model; 0.12.0 took the six a_c_* animals out of the ped list.
- Spooner (0.12.0, Kyuhl's #106): `objects.txt` is not every object in the game. GTA VI's lists of model names are
  obfuscated, so it holds about 4,800 names read from the running game while flying and teleporting across the map;
  Spawn by Model Name takes any other name or 64-bit key. The mouse wheel reaches Kerosene only through a forwarder in
  front of the game window's procedure (it's put in when Spooner Mode starts and taken out when Kerosene unloads);
  under larp and Vodka the first click after Alt+Tab goes to the layer, which takes the mouse back, and isn't a Spooner
  click. Until Kerosene has learned the game's rotation units, the Spooner guesses them from the numbers it reads. A thing
  attached Solid is moved with the vehicle every frame, so at high speed it can trail by a frame; the game's own attach
  (Solid off) is smooth but other vehicles pass through it. The object browser's search needs the keyboard (on a pad,
  browse by category); its letters type in the search, so WASD don't fly while it's open (the sticks do). The pad's
  buttons in Spooner Mode are fixed (the keys can be changed). Keeping the pad from the game in the camera modes goes
  through Kerosene's filter on the game's own pad reading (GameInput): where that can't be put in (settings.ini
  pad_game_filter=0, or a layer whose reading Kerosene doesn't reach) the left stick still reaches the game and the
  right stick turns the game's camera, which the freecam and Spooner Mode follow.
- Sandbox (0.12.0, Gamen0ut's #174): toys that spawn things (Car / Ped Rain, Vehicle Gun) keep only as many as
  their settings say and delete the oldest; the game's vehicle budget still caps how many can exist. Black Hole
  deletes only what isn't a story mission's (those pile up at the core). After a hot reload what the Sandbox made is
  deleted; after a game restart or crash it's left to the game (its handles mean nothing in another run). The toys
  that act on the world by themselves start off each session (Remember Options doesn't keep them).
- Vehicle Spawner > Placement > On the Road is EXP: the game's road nodes (GET_CLOSEST_VEHICLE_NODE_WITH_HEADING) aren't
  checked in game yet; Beside You is the default. `lab vplace` shows what a spawn would do.
- larp only: larp has its own first-person view (F7, and its F10 menu). While it's on, Kerosene's First Person can't
  turn it off: use one of the two.
- Ped relationship groups (who likes or hates you) and wanted-level tuning: not in the menu yet. Their natives
  aren't verified in GTA VI and the game's own scripts don't call them. See `research\relationships\NOTES.md`.
- Translations (0.11.0): French, German, Latin American Spanish, Brazilian Portuguese, Russian and Turkish are new,
  loaded and checked in the simulator but not yet read in game; a label much longer than the English can be cut with
  "..." on a narrow menu. One English text is one key, so a word used for two things ("Heavy", a weapon class and a
  rain strength; "Down", a key and a downed bodyguard) gets one translation that fits one of them better. The game's
  Russian has no vehicle names, so Russian shows them in English, as the game does.
- Translations (0.12.1): Simplified Chinese has every text (0.12.0's from #189), and so does the new Polish (#141;
  loaded and checked in the simulator, not yet read in game). French, German, Latin American
  Spanish, Brazilian Portuguese, Russian and Turkish don't have 0.12.0's yet (the Spooner, the Sandbox, Training Levels,
  Spawn by Hash and the rest, about 450 to 540 texts each): those show in English until they're translated.
