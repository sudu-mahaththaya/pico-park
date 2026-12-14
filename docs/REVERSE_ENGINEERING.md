# Reverse-engineering notes (REA → source rebuild)

How `pico_park.exe` was analysed with REA
(https://github.com/morluto/rea) and what the rebuilt game in
`src/main.cpp` is based on. **Observations** are directly in the
evidence files; **derivations** are reasoned from them; **unknowns**
are listed honestly. Full pause/resume status: `../STATUS.md`.

## Toolchain actually used

| Tool | Version | Purpose |
|---|---|---|
| REA (`rea-agents` npm) | 7.1.0 | orchestration, PE inspections, Ghidra provider bridge |
| Ghidra | 12.2 (headless, via REA) | disassembly + decompilation (9,955 procedures) |
| Node.js | 26.12.1 (portable, `~/.tools`) | REA runtime (7.x needs ≥22.23.4 / 24.22.1 / 26.12.1) |
| JDK | Temurin 25.0.5.1 (`~/.tools`) | Ghidra 12.2 requirement |
| Python 3 | stdlib only | Lua extraction + conversion |
| binutils (`objdump`/`strings`) | system | cross-checks |

Environment: `GHIDRA_INSTALL_DIR=~/.tools/ghidra_12.2_PUBLIC`,
`JAVA_HOME=~/.tools/jdk-25.0.5.1+2`,
`PATH=~/.tools/node-v26.12.1-linux-x64/bin:$PATH`.

Failure encountered: REA's Ghidra session snapshots the target into
`/tmp/rea-ghidra-*` and failed with `Unknown system error -122`
(EDQUOT) even though `df` showed space — a stale 5.3 GB
`/tmp/pi-bash-*.log` from an earlier session had consumed the tmpfs
user quota. Removing that single file fixed every REA command.

## Subject

- File: `PICO_PARK_ONLINE/pico_park.exe` from
  `/home/kdx/Downloads/Pico-Park-AnkerGames.zip` (AnkerGames repack,
  Steam appid 1509960 = PICO PARK).
- Size 12,395,520 bytes; SHA-256
  `53f063d96c777b707eb49b0eb0ad03df0352b26b34e14b3d10231f6362802fdb`.
- PE32+ x86-64, image base `0x140000000`, entry `0x1401bcaa8`,
  MSVC 14.29 linker, timestamp in header 2026-10-20 (repack artefact).
- PDB reference `pico_park64_dx9.pdb` (DX9 build) — not shipped, so
  Ghidra recovered no function names (all `FUN_…`).
- Imports include Direct3D9, DirectInput, XAudio2-era audio, Steam,
  Lua (embedded), plus MSVC runtime. REA logs:
  `analysis/rea/inspect-pe-*.log`, `analyze.log` (local only).
- Entropy 7.26 overall (normal for code + packed textures/scripts).

## Architecture (observations)

1. **Native C++ engine + embedded Lua levels.** The exe's `.rdata`
   contains 103 occurrences of `<stage> = Stage.New();` script bodies
   and one `stage_common.lua` constants block — recovered verbatim by
   `tools/extract_lua.py`. Sound/texture init strings
   (`sound/jump.ogg`, `tex/tex_*.tga`, `font/font_gothic.tga`, shaders
   under `resource/`) confirm the asset list; several `.ogg`/texture
   payloads are packed right after some scripts in `.rdata`.
2. **Actor factory** — Ghidra function `0x1400e2b10` dispatches on
   createTable class-name strings (`"Player"`, `"GuardPlayer"`,
   …) to per-class constructors. This is the evidence that the
   createTable classes in the Lua are real engine actors.
3. **Stage model** (`stage_common.lua`, verbatim):
   `WINDOW_WIDTH=1280`, `WINDOW_HEIGHT=720`, `PLAYER_HEIGHT=46`,
   `DIR_UP/DOWN/LEFT/RIGHT = 0..3`, `STAGE_TYPE_NONE=0,
   ACTION=1, PUZZLE=2, PUZZLE_T3=3, PUZZLE_DR=4, BREAKOUT=5,
   PUZZLE_VS=6, PUZZLE_VS_T3=7, PUZZLE_VS_DR=8`, `Map.New()` =
   `{chipSize=32, width, height, table}`, `Stage.New()` =
   `{type, scale=1.0, map}`.
4. **Map chips** `MC_INV=0 MC_NON=1 MC_BLK=2 MC_FLC=3 MC_FLL=4
   MC_FLR=5 MC_CEC=6 MC_CEL=7 MC_CER=8 MC_WAL=9 MC_WAR=10 MC_INC=11
   MC_ILU=12 MC_IRU=13 MC_ILD=14 MC_IRD=15 MC_IUP=16 MC_IDW=17
   MC_ILE=18 MC_IRG=19 MC_BHU=20 MC_BHC=21 MC_BHD=22 MC_BWL=23
   MC_BWC=24 MC_BWR=25` (+ `MC_BR*` brick chips used in breakout
   scripts, `MC_DLU/DLD/DRU/DRD` in darkness scripts).
5. **Map tables are column-major** *(derivation, strongly verified)*:
   for every converted stage, `#tokens == width*height` when read as
   *height tokens per line × width lines*, i.e.
   `tile(x,y) = table[x*height + y]`. The two apparent exceptions
   (`stage_title`, `stage_main_menu`: declared width 27 but
   40×15 tokens) are screen-sized menu maps whose table is a full
   1280px-wide buffer; the converter derives width from the count.
6. **Variable maps** (`map.variable=1`, breakout/battle): `.map.table`
   is a list of complete screens (`table4`/`table6`/`table8`/`table10`
   chunks, indexed by player count in the original). The rebuild uses
   the first screen only.
7. **Actor spawn points**: `Player` createTable `x,y` is the
   feet-centre *(derivation)* — e.g. `stage_jump06` spawns at
   `y = chipSize*9 = 432`, exactly the top of the bottom tile row
   (chip 48, height 10). Treating `y` as the actor top instead leaves
   players embedded in the floor (visible in the first selftest run).
8. **Per-stage physics hooks in scripts**: `.jumpVelo` (`-24` in
   `stage_coin00/02`, `stage_jump04`), `.scale` (1 or 1.5),
   `.scrollable`, `.limitPlayer`, `.autoScrollSpeed` (converted; the
   `SideActionStage` ctor `0x1400ea9e0` enables true auto-scroll mode
   only when `.autoScroll != 0` — `stage_jump05` sets the speed alone),
   `.isDarkness`, `JumpStand` velocity arg (e.g. `-20`).

## What the rebuild implements vs. simplifies

Implemented (from the evidence above): tile collision for all chips,
1–4 players (8 spawn slots in scripts, palette by index), key→goal
with all-players-must-enter rule, coins, named switches driving
bridges/gates/blink-blocks, pushable boxes, static blocks, fall
boxes, jump springs, patrol/ghost hazards, thunder strikes, text
actors, timer HUD, `UpDownLift`/`RouletteLift`/`WeightedLift*`/
`DarknessWeightedLift` platforms (factory `0x1400e2b10`: arg0 = travel
range, arg1 = width when > 0), `Warp` fall-catcher zones (destY is
commonly negative — re-enter from above the map), darkness-stage
dimming + `DarknessRect` solids, `StopWatch` judging (tolerance from
the judge actor's per-player-count args; the Key stays locked until
OK), `DeadSwitch` countdowns, mode-2 auto-scroll camera, and a
plain-text save (`save/rebuild.sav`: player count, cleared stages,
best coins).

Simplifications (**derivations/unknowns**, flagged in `STATUS.md`):
gravity `0.9 px/frame²`, move speed `4.2 px/frame`, default jump
velocity `-17` (scripts override), slope chips treated as solid
blocks, enemy patrol = sine around spawn, thunder = periodic column
strike, switch = hold-to-activate, no networking/puzzle/battle
modes, no original textures/audio (all procedural/synthesized),
no save-file compatibility (`userdata.sav` cipher unknown).

Notable decompiled anchors if real constants are wanted later:
actor factory `0x1400e2b10` (2774 lines — the `"Player"` branch),
asset-init `0x140089b30` (texture/sound registration, e.g.
`sound/jump.ogg` at line 394), entry `0x1401bcaa8`. All 9,955
functions are in `analysis/rea/decompiled_all/functions/` locally.

## Regenerating the evidence

```bash
unzip Pico-Park-AnkerGames.zip   # or extract just pico_park.exe
python3 tools/extract_lua.py     # -> analysis/rea/lua_by_occurrence/
python3 tools/convert_stages.py  # -> data/stages.txt (93 stages)
export PATH=$HOME/.tools/node-v26.12.1-linux-x64/bin:$PATH \
       GHIDRA_INSTALL_DIR=$HOME/.tools/ghidra_12.2_PUBLIC \
       JAVA_HOME=$HOME/.tools/jdk-25.0.5.1+2
npx -y rea-agents@latest analyze /abs/path/pico_park.exe
npx -y rea-agents@latest decompile-all /abs/path/pico_park.exe \
    --output /abs/path/decompiled_all
```
