# Status — work resumed

Last updated: "continue" session — the previous session's uncommitted
work (auto-scroll camera, darkness dimming/rects, lifts, warps,
StopWatch, DeadSwitch, plain-text save) was audited against the Lua
scripts + decompile and fixed where it diverged: warp destinations
with negative destY were being rejected (every Warp was dead code),
`stage_jump05` wrongly auto-scrolled (speed without `.autoScroll=1`),
`WeightedLiftEx/Ex2` were not spawned, `WeightedLift` width arg `-2`
was used verbatim, `DarknessWeightedLift` height was hardcoded to
16px, DeadSwitch killed *all* players, and StopWatch used a hardcoded
tolerance/counting all 8 watches. Selftest sweep 78/93 pass
(15 documented unsupported variants).

## Goal (original request)

> Use https://github.com/morluto/rea and
> `/home/kdx/Downloads/Pico-Park-AnkerGames.zip` — build source code
> from this (i.e. reverse-engineer `pico_park.exe` with REA and rebuild
> the game as source code in this repo).

## What was done

### 1. Inputs inspected
- The zip (150 MB, AnkerGames repack of PICO PARK, Steam appid 1509960)
  contains `PICO_PARK_ONLINE/pico_park.exe` (12,395,520 bytes, x86-64
  PE32+, MSVC 14.29, entry 0x1401bcaa8), `resource/shader/…`,
  `resource/font/font_gothic.tga` (67 MB), `save/userdata.sav`, crack
  `steam_api*.dll`s and `Redist/` installers.
- Only the exe + shaders + save were extracted to
  `analysis/original/` (git-ignored). Redist installers and the crack
  DLLs were deliberately **not** extracted/committed.

### 2. REA (morluto/rea) set up and actually used
- Cloned https://github.com/morluto/rea (inspection only).
- Installed portable Node 26.12.1, JDK 25.0.5.1 and Ghidra 12.2 into
  `~/.tools/` (rea-agents 7.1.0 requires Node ≥22.23.4/24.22.1/26.12.1
  and Ghidra ≥12.2 + JDK 25; `rea doctor` confirmed ghidra available).
- Ran REA CLI against the exe, outputs in `analysis/rea/` (git-ignored,
  kept on disk):
  - `inspect-pe-imports`, `inspect-pe-resources`,
    `inspect-pe-overlay`, `inspect-pe-certificates`,
    `inspect-pe-unwind-ranges`, `inspect-pe-load-config`,
    `identify-native-toolchain`, `inspect-binary-hardening`,
    `inspect-byte-entropy` — all exit 0. SHA-256 of exe:
    `53f063d96c777b707eb49b0eb0ad03df0352b26b34e14b3d10231f6362802fdb`.
  - `analyze` — Ghidra via REA: 9,955 procedures, 6,979 strings,
    image base `0x140000000`, 1,189 imports noted in the summary;
    PDB reference is `pico_park64_dx9.pdb` (not shipped, so no symbols).
  - `decompile-all` — completed: 9,668 decompiled function files +
    `decompile-index.json`/`decompile-journal.jsonl` in
    `analysis/rea/decompiled_all/` (102 MB, git-ignored).
- ⚠️ Blocker found & fixed mid-work: REA/Ghidra failed with
  `Unknown system error -122` while snapshotting to `/tmp`, because a
  stale 5.3 GB `/tmp/pi-bash-*.log` from an earlier session filled the
  user quota on tmpfs. Deleting that one old log freed it (6.8 GB free)
  and every REA command then worked. Lesson: check `/tmp` usage first
  if REA fails at "target snapshot failed admission".

### 3. Key finding: the game is Lua-driven, and the scripts are embedded
- `pico_park.exe` embeds its stage scripts as plain text in `.rdata`:
  93 distinct `stage_* = Stage.New();` scripts + `stage_common.lua`
  (constants: `WINDOW_WIDTH=1280`, `WINDOW_HEIGHT=720`,
  `PLAYER_HEIGHT=46`, map-chip numbering `MC_INV=0 … MC_BWR=25`,
  `STAGE_TYPE_*`).
- Extraction (reproducible via `tools/extract_lua.py`, to be run by
  whoever has the exe): null-terminated script bodies →
  `analysis/rea/lua_by_occurrence/000_…102_*.lua` (103 occurrences;
  old/ and candidate/ duplicates included).
- Map tables are **column-major**: `tile(x,y) = table[x*height + y]`
  (line length == map.height, line count == map.width — verified on
  `stage_jump01`, `stage_push00`).
- Variable maps (`variable=1`, breakout/battle): `.map.table` is a list
  of whole per-player-count screens (`table4`, `table6`, …); the
  converter uses the first screen.
- Player spawns in createTable are feet-centre points (e.g. jump06:
  `y = chipSize*9 = 432` = top of the bottom tile row at chip 48).

### 4. Rebuilt game (the deliverable in this repo)
- `tools/convert_stages.py` — safe arithmetic evaluator (no Lua
  execution) converting the recovered scripts to `data/stages.txt`:
  **93/103 occurrences converted, 93 distinct stages kept** (duplicates
  de-duped keeping the larger). Rejected: menu stages are kept as data
  but have no `Player` actor (see TODO).
- `src/main.cpp` (~900 lines, C++17 + SDL2, no original assets):
  - Menu (↑/↓ select stage, Tab = 1–4 players, Enter start), in-game
    HUD, camera with per-stage `scale`/`scrollable`, fixed 60 Hz physics.
  - Implemented from createTable evidence: `Player` (cat rendering,
    8-colour palette, keyboard P1–P4 + gamepads 0/1), `Key`→`Goal`
    (all players must enter), `Coin`, `Switch`→`Bridge`/`Gate`/
    `BlinkBlock` (named/id linkage), `PushBox` (pushable), `Block`
    family (static solids), `FallBox` (falls when stood on),
    `JumpStand` (spring, uses its velocity arg), `StepEnemy`/`Ghost`/
    `UpDownEnemy`/`BowwowEnemy`/`LiftGhost` (hazards → respawn),
    `Thunder` (periodic strike), `Text` actors, `Watch` = HUD timer.
  - Procedural tile/cat graphics, 3×5 bitmap font (no SDL_ttf), and
    synthesized beeps (jump/coin/key/hit/clear) via SDL audio — no
    ripped textures, fonts or .ogg files.
  - CLI modes: `--list`, `--selftest <substr> [players] [frames]`
    (headless physics check), `--shot <stage> <out.bmp>` (one-frame
    BMP render).
- `Makefile`: `make` / `make run` / `make test` / `make clean`.
  Needs SDL2 dev files (`sdl2-config`).

### 5. Verification already done
- `make` builds clean (only benign warnings expected).
- `make test`: `--list` OK; selftests pass for `stage_jump01`,
  `stage_push01`, `stage_coin01` (player moves, jumps, stays grounded).
- Full sweep over all 93 type-1 stages (`--selftest <stage> 2 240`),
  re-run after the fixes above: **78 pass**. The 15 failures
  are all documented unsupported variants, not regressions:
  breakout/plane/battle-breakout stages (`stage_breakout00-03`,
  `stage_plane01/02`, `stage_el_plane`, `stage_battle02`,
  `stage_battle_region` — their player classes are separate
  minigames and are no longer spawned as platformer cats), net/menu
  stages (`stage_title`, `stage_main_menu`, `stage_main_menu_net`,
  `stage_online_menu`, `stage_ending_net`, `stage_lobby_menu` —
  `stage_main_menu` spawns a `MainMenuPlayer` at negative x instead
  of reporting "no Player actors"). `stage_darkness02` now passes
  the moved/grounded criteria, but its `CollisionActorCreator`
  mechanic (the created `Rect`/`Key`/`Goal`/`JumpStand` actors) is
  still not implemented, so it is not completable end-to-end.
- Targeted 900-frame bot runs for the newly implemented mechanics
  (`weight00-02`, `darkness01/02`, `auto_scroll01/02`, `jump05/06`,
  `stopwatch01/00`, `traffic_light00`, `constraint01/02`,
  `roulette`, `el_stopwatch`): all move/jump/ground as before;
  `stage_jump01` now ends at x≈1359 (was 494) because its Warp
  fall-catchers work. Screenshots checked for
  `darkness02/weight01/weight02/auto_scroll01/stopwatch01`
  (darkness dimming, lift platforms, watch numbers + HUD
  `WATCH --`, auto-scroll camera all render).
- GUI loop smoke-tested headless: ran 3 s under
  `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy` with no crash
  (killed by timeout as expected — it is an infinite game loop).
- Visual screenshot check done at pause time, then **completed on
  resume** (`--shot stage_jump01/stage_coin00/stage_push01`):
  - `--shot` uses `SDL_RenderReadPixels` (SDL2 `SDL_SaveBMP` takes a
    surface, not a renderer). `SHOT_FRAMES` env var controls how
    many physics frames run before capture; a `shotdbg` line prints
    camera/player/key/coin coords to stderr.
  - HUD 3×5 font rewritten with explicit per-glyph strings — legible.
  - **Root cause of the "yellow actor over the HUD" bug found:**
    actors with an *empty id* (`Coin`, `Key`, `PushBox`, `FallBox`,
    `JumpStand`, …) collapsed in `stages.txt` (two spaces), so the
    loader shifted `x/y` onto the id/args (coins drawn at y=1, keys
    at y=0). Fixed end-to-end: converter emits `-` for empty id,
    loader maps `-` back to empty. `stage_coin01` bot now collects
    20 coins (was 0).
  - Box arg formats corrected from the scripts: `PushBox` =
    (type,w,h), `ColorBox` = (color,w,h), `FallBox` = (?,w,h), and
    box `y` is the *bottom* (feet line), like players. Gate
    w/h fall back to 32×64 when the script args are scale factors.
  - Goal entry is now edge-triggered + grounded-only (seesaw stages
    spawn cats on the door; they previously cleared on frame 1-2),
    and key pickup is a tight box around the key item.
    `BreakoutPlayer`/`PlanePlayer`/`BattleBreakoutPlayer2` are no
    longer spawned as platformer cats (separate minigame variants).

## What remains to do (TODO, in suggested order)

1. ~~Visual check~~ **done on resume** (see §5): font rewritten,
   empty-id coordinate bug fixed, box/gate formats corrected,
   screenshots verified for jump01/coin00/push01.
2. **Playability pass on real stages** — actually play (or script-bot)
   a few ACTION stages end-to-end (jump01→jump07, coin01/02, push01/02):
   verify key→goal flow, switch→bridge wiring, spring heights vs.
   `.jumpVelo`, fall-through gaps. Physics constants (`gravity 0.9`,
   `move 4.2 px/frame`, default jump −17) are *derived estimates* —
   the real values are in the decompiled Player update in
   `analysis/rea/decompiled_all/functions/` (search for the function
   dispatching on `"Player"` in `0x1400e2b10.c`, the actor factory);
   tune from there if movement feels wrong.
3. **Mechanics implemented in the last two sessions** (approximations
   flagged where the original update logic was not fully recovered):
   darkness dimming + `DarknessRect` solids, `UpDownLift`,
   `RouletteLift` (independent, phase-offset — the name cross-link is
   not modelled), `WeightedLift`/`WeightedLiftEx`/`Ex2`/
   `InvisibleWeightedLift` (sink under players *and* boxes; linked
   counterweight pairs are treated independently),
   `DarknessWeightedLift` (full column height from arg1), `Warp`
   fall-catchers (re-enter from above at destX; trailing velocity
   args ignored — `WarpAll` not distinguished from `Warp`),
   `StopWatch` judging (seconds, per-player-count tolerance from the
   judge actor, only watches ≤ player count judged, Key locked until
   OK), `DeadSwitch` (arg0 = delay seconds arming on step-on; kills
   whoever is standing on it at expiry — not verified against
   `SideActionDeadSwitch`), mode-2 auto-scroll (`.autoScroll=1` +
   `.autoScrollSpeed`; per-player-count speed offset not converted).
   Still inert: `Laser*`/`Gun*`/`PlanePlayer`/`BreakoutPlayer`/
   `Puzzle*`/`MagnetPlayer` variants, battle stages
   (`stage_battle*`), the `CollisionActorCreator`/
   `CollisionChangePlayer` system (blocks `stage_darkness01/02`
   completable play), `Wind`, `MoveWall`, `TrafficLight`, online/net
   stages (out of scope — no Steam networking in the rebuild).
   Decide case-by-case which are worth implementing.
4. **Slope tiles** — `MC_ILU/IRU/ILD/IRD/IUP/IDW/ILE/IRG` corners are
   currently treated as full solid blocks; original has slope
   collision. Some stages may feel sticky on slopes.
5. ~~Save/progress~~ **done**: plain-text `save/rebuild.sav`
   (`players N`, `cleared <stage>`, `coins <stage> <n>`; git-ignored).
   Menu marks cleared stages with `*` and opens on the first
   uncleared one; player count persists. The original
   `userdata.sav` cipher remains unknown and is deliberately not
   matched.
6. **Sound** — beeps only. Original uses ~40 named .ogg SFX
   (see `analysis/rea/strings.txt`); could synthesize closer cues or
   accept user-supplied files, but do not ship ripped audio.
7. ~~Repo hygiene~~ GitHub remote published (see below); first
   commits sane.
8. Optional: Windows build notes (original was MSVC + DirectX9;
   SDL2/CMake instead), packaging, icon already in `assets/icon.svg`.

## Git / repo state

- This directory **is** a git repo (branch `main`). Published commits:
  `332851c` (initial rebuild), `42baa84` (record GitHub publication),
  plus the resume fixes described in §5.
- Deliberately **git-ignored** (kept on disk, not committed):
  `analysis/original/` (76 MB: original exe/font/save — copyrighted,
  large), `analysis/rea/decompiled_all/` (102 MB Ghidra output),
  other `analysis/rea/` dumps, `build/`, `.tmp/`, screenshots.
  Rationale: don't redistribute Tecmo's binaries/assets; everything
  needed to regenerate the analysis from the user's own zip is in
  `docs/REVERSE_ENGINEERING.md` + `tools/`.
- **GitHub remote: published.** `gh repo create` succeeded:
  https://github.com/sudu-mahaththaya/pico-park (`git@github.com:sudu-mahaththaya/pico-park.git`, `main` pushed and tracking `origin/main`).

## How to resume

```bash
cd /home/kdx/Project/pico-park
make test                                   # rebuild + smoke tests
SDL_VIDEODRIVER=offscreen ./build/pico-park-rebuild --shot stage_jump01 /tmp/shot_jump.bmp
make run                                    # requires SDL2 dev + a display
# regenerate Lua/stages if analysis/original still exists:
python3 tools/extract_lua.py && python3 tools/convert_stages.py
# REA/Ghidra tools live in ~/.tools (node 26, jdk25, ghidra_12.2_PUBLIC);
# if /tmp is full again, clear stale /tmp/pi-bash-*.log first.
```
