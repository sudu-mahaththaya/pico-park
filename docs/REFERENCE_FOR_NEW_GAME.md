# Reference pack — distilled notes for building a new game

This repo (C++17/SDL2 rebuild of PICO PARK gameplay, reverse-engineered
with REA + Ghidra) is kept as a **reference implementation**. A clean
source archive is packed next to this repo as
`pico-park-reference.tar.gz` (git-tracked files at HEAD; no `build/`,
`analysis/` originals, saves, or screenshots).

The new game (Rust, `/home/kdx/Project/pico-park-rust`) is **original**
— do not copy Pico Park stage data, names, or assets from here. What
is worth reusing is the *engineering*: data formats, fixed-timestep
platformer physics, actor/mechanic catalogue, and the pitfalls list.

## Rebuilding the reference

```bash
make            # needs SDL2 dev files (sdl2-config)
make run        # play: menu, Tab = 1-4 players, Enter = start
make test       # --list + selftests
./build/pico-park-rebuild --selftest stage_jump01 2 600
SDL_VIDEODRIVER=offscreen ./build/pico-park-rebuild --shot stage_jump01 shot.bmp
```

`src/main.cpp` is one file (~1200 lines): stage loader → `Game::step`
(fixed 60 Hz) → SDL renderer. `tools/convert_stages.py` regenerated
`data/stages.txt` from the recovered Lua; `tools/extract_lua.py`
recovers the Lua from the original exe. Regeneration notes and the
full evidence trail: `docs/REVERSE_ENGINEERING.md`, `STATUS.md`.

## Data format (`data/stages.txt`)

```
STAGE <name> <type> <scrollable> <limitPlayer> <scale> <jumpVelo> <w> <h> <chip> <autoScroll> <isDarkness>
MAP
<h rows of w ints, row-major>
ACTORS <n>
A <class> <id|-> <x> <y> <args...>     (string args prefixed s:)
END
```

- Empty id is written `-`; the loader maps it back to `""`. Forgetting
  this shifts `x/y` for every id-less actor (the worst bug found —
  coins/keys spawned at y≈0 for a whole session).
- Map chips: `0=MC_INV` (invisible solid), `1=MC_NON` (empty),
  `2=MC_BLK`, `3-5=MC_FL*`, `6-8=MC_CE*`, `9-10=MC_WA*`, `11=MC_INC`
  (invisible solid), `12-19` slope/corner chips (treated solid in the
  rebuild), `20-25` wood block, `26-29` dark, `30-35` brick.
  `chipSolid()` = everything except `MC_NON/MC_INV` in this rebuild;
  `MC_INV` tiles are out-of-bounds fillers. (Stage scripts store maps
  column-major; the converter already transposed to row-major.)

## Physics constants (derived, tune per game)

Window 1280×720. Player 36×46 px (`PLAYER_HEIGHT=46` verbatim from
`stage_common.lua`). Gravity `0.9 px/frame²` @60 Hz, max fall
`18 px/frame`, move speed `4.2 px/frame`, jump velocity `-17`
(scripts override per stage, e.g. `-24`). Spawn `x,y` for players is
**feet-centre**; boxes' `y` is the **bottom** edge. Landing is done by
stepping the AABB in 1px increments until it touches — simple and
robust at these speeds.

## Actor/mechanic catalogue (arg formats from createTable evidence)

| Class | Args / semantics used in the rebuild |
|---|---|
| `Player` variants | spawn feet-centre; 8 colour slots |
| `Key` / `Goal` | goal entry edge-triggered + grounded-only (seesaw cats spawn on the door); all players must enter |
| `Coin` | optional collectible |
| `Switch` id X → `Bridge`/`Gate` id X | name/id linkage; bridges appear, gates open while pressed |
| `PushBox` | `(type, w, h)`, `y` = bottom; pushed horizontally |
| `ColorBox` | `(color, w, h)` |
| `FallBox` | `(id, w, h)`; falls 3 px/frame once stood on |
| `JumpStand` | arg0 = launch velocity (e.g. `-20`) |
| `UpDownLift` | arg0 = travel range (triangular ping-pong) |
| `WeightedLift` | arg0 = range, arg1 = width **only if > 0** (one stage ships `-2`); sinks under players/boxes |
| `WeightedLiftEx/Ex2` | like WeightedLift; arg2 = speed factor; trailing args are per-player-count ranges |
| `DarknessWeightedLift` | args `(w, h, range)` — `h` is the full column height (up to 480) |
| `Warp`/`WarpAll` | `(zoneW, zoneH, destX, destY, velX, velY)`; zones sit **below** the map as fall-catchers, `destY` is commonly negative (re-enter from above the map and fall in) |
| `DarknessRect` | `(w, h)` solid rect, only in darkness stages |
| `StopWatch` id N + `Switch` id `"StopWatchN"` | watch runs in seconds, freezes while its switch is held; judge tolerance comes from the judge actor's args indexed by player count (`0.40/0.45/0.50` s); only watches ≤ player count are judged; Key locked until OK |
| `DeadSwitch` | arg0 = delay seconds (missing/0 → 3 s); approximate semantics (see STATUS) |
| `StepEnemy/Ghost/...` | sin-patrol hazards → respawn at spawn |
| auto-scroll | `SideActionStage` ctor `0x1400ea9e0`: mode 2 (true auto-scroll) **only** when `.autoScroll != 0`; `.autoScrollSpeed` alone does nothing; speed offset per player count exists but is tiny |

Decompile anchors if you need the originals: actor factory
`0x1400e2b10`, stage ctor `0x1400ea9e0`, `SideActionWarp` update
`0x1400d3090` (inconclusive — the rebuild uses the fall-in
interpretation above).

## Lessons worth carrying into a new (esp. multiplayer) game

1. **Fixed timestep + integer-friendly state makes netcode sane.**
   Host-authoritative simulation at 60 Hz, clients send only
   `{left,right,jump}` bitfields, host broadcasts snapshots at
   ~20 Hz, clients interpolate. Deterministic-ish sim = a migrating
   host can resume from the last snapshot.
2. **Edge-trigger level events** (goal entry, pickups) or spawns on
   top of triggers will fire instantly.
3. **Per-player-count tuning is real**: several original systems
   (watch tolerance, lift ranges, auto-scroll speed) scale with
   player count. Decide this in your data format up front.
4. **Tokenised text formats bite**: an empty field collapsing into
   whitespace shifting (the `-` id above) and scripts whose tuple
   field 2 changes meaning per class cost real debugging time.
   Prefer keyed/typed encoding (e.g. ASCII grids + explicit headers)
   for a new game.
5. **Fall-catcher warps beat death pits for party play**: falling
   below a gap respawns you back into the level from above instead
   of killing flow — good for mixed-skill online lobbies.
6. **Approximations must be labelled.** Several mechanics above are
   playable interpretations, not recovered truth (enemy patrols,
   DeadSwitch, Warp velocity args, RouletteLift linkage). The docs
   flag each one; keep that habit in the new project.
