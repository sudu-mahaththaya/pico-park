# Status — paused

Last updated: when the user said "pause work for now and save what did
and what have to do things and update repo and git create repo for it".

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
- Full sweep over all 93 type-1 stages (`--selftest <stage> 2 240`):
  all pass except `stage_darkness02` (bot falls/dies repeatedly —
  darkness mechanic not implemented, see TODO) and the menu stages
  (`stage_title`, `stage_main_menu`, `stage_main_menu_net`,
  `stage_online_menu`, `stage_ending_net`, `stage_lobby_menu`) which
  spawn no `Player` actor by design (and are excluded from the menu).
- GUI loop smoke-tested headless: ran 3 s under
  `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy` with no crash
  (killed by timeout as expected — it is an infinite game loop).
- Visual screenshot check **done at pause time** (after fixing
  `--shot` to use `SDL_RenderReadPixels` — SDL2's `SDL_SaveBMP`
  takes a surface, not a renderer): `stage_jump01` renders cats,
  floor and wall correctly, but the HUD's 3×5 bitmap font glyphs
  collide/garble (several letters share codes in the font table) and
  a yellow actor (key?) overlaps the HUD at the top — fix font table
  and check that actor's camera-relative position on resume.

## What remains to do (TODO, in suggested order)

1. **Visual check (partially done)** — `stage_jump01` screenshot
   verified at pause time (see §5): fix the garbled HUD bitmap font
   and the yellow actor overlapping the HUD; also screenshot
   `stage_coin00` and `stage_push01`.
2. **Playability pass on real stages** — actually play (or script-bot)
   a few ACTION stages end-to-end (jump01→jump07, coin01/02, push01/02):
   verify key→goal flow, switch→bridge wiring, spring heights vs.
   `.jumpVelo`, fall-through gaps. Physics constants (`gravity 0.9`,
   `move 4.2 px/frame`, default jump −17) are *derived estimates* —
   the real values are in the decompiled Player update in
   `analysis/rea/decompiled_all/functions/` (search for the function
   dispatching on `"Player"` in `0x1400e2b10.c`, the actor factory);
   tune from there if movement feels wrong.
3. **Missing mechanics** (actors currently parsed-but-inert):
   `DarknessRect`/`stage_darkness02`, `Laser*`/`Gun*`/`PlanePlayer`/
   `BreakoutPlayer`/`Puzzle*`/`MagnetPlayer` variants, `Warp*` zone
   actors (screen-boundary warps), `WeightedLift`/`UpDownLift`/
   `Roulette`, `StopWatch` objectives, `DeadSwitch` countdowns,
   battle stages (`stage_battle*`), auto-scroll speed
   (`.autoScrollSpeed` wasn't converted), online/net stages
   (out of scope — no Steam networking in the rebuild).
   Decide case-by-case which are worth implementing.
4. **Slope tiles** — `MC_ILU/IRU/ILD/IRD/IUP/IDW/ILE/IRG` corners are
   currently treated as full solid blocks; original has slope
   collision. Some stages may feel sticky on slopes.
5. **Save/progress** — original `userdata.sav` is obfuscated
   (34256 bytes, repeated `XXXXXXXXXXXX` blocks, unknown cipher);
   the rebuild has no persistence yet. Add a plain-text/JSON save
   (unlocked stages, coins) if wanted — do not try to match the
   original format unless a use case appears.
6. **Sound** — beeps only. Original uses ~40 named .ogg SFX
   (see `analysis/rea/strings.txt`); could synthesize closer cues or
   accept user-supplied files, but do not ship ripped audio.
7. **Repo hygiene on resume** — confirm the first commit (made at
   pause time) is sane; consider a GitHub remote (see below).
8. Optional: Windows build notes (original was MSVC + DirectX9;
   SDL2/CMake instead), packaging, icon already in `assets/icon.svg`.

## Git / repo state at pause

- This directory **is** a git repo (DeepAI Code created it, branch
  `main`, initially no commits). At pause time the first commit was
  created containing: `README.md`, `STATUS.md`,
  `docs/REVERSE_ENGINEERING.md`, `Makefile`, `.gitignore`,
  `src/main.cpp`, `tools/convert_stages.py`, `tools/extract_lua.py`,
  `data/stages.txt`, `assets/icon.svg`.
- Deliberately **git-ignored** (kept on disk, not committed):
  `analysis/original/` (76 MB: original exe/font/save — copyrighted,
  large), `analysis/rea/decompiled_all/` (102 MB Ghidra output),
  other `analysis/rea/` dumps, `build/`, `.tmp/`, screenshots.
  Rationale: don't redistribute Tecmo's binaries/assets; everything
  needed to regenerate the analysis from the user's own zip is in
  `docs/REVERSE_ENGINEERING.md` + `tools/`.
- **GitHub remote: NOT created.** Checking/using `gh` auth was denied
  by the permission system during the pause request. To publish:
  `gh repo create pico-park --public --source=. --push` (or create an
  empty repo on github.com and `git remote add origin … && git push`)
  — needs the user's go-ahead/auth. Until then the commit exists
  locally only.

## How to resume

```bash
cd /home/kdx/.deepai-code/projects/pico-park
make test                                   # rebuild + smoke tests
SDL_VIDEODRIVER=offscreen ./build/pico-park-rebuild --shot stage_jump01 /tmp/shot_jump.bmp
make run                                    # requires SDL2 dev + a display
# regenerate Lua/stages if analysis/original still exists:
python3 tools/extract_lua.py && python3 tools/convert_stages.py
# REA/Ghidra tools live in ~/.tools (node 26, jdk25, ghidra_12.2_PUBLIC);
# if /tmp is full again, clear stale /tmp/pi-bash-*.log first.
```
