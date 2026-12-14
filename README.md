<img src="assets/icon.svg" width="64" height="64" alt="">

# Pico_Park (rebuild)

A from-scratch source-code rebuild of **PICO PARK** gameplay,
reverse-engineered from the original `pico_park.exe` with
[REA](https://github.com/morluto/rea) + Ghidra and reimplemented in
C++17/SDL2. **93 stages** recovered from the Lua scripts embedded in
the original binary, converted to data by `tools/convert_stages.py`.

> ⚠️ Status: **work in progress** — see [`STATUS.md`](STATUS.md) for
> what is done, what is verified (selftest sweep 78/93; the 15
> failures are documented unsupported minigame/menu variants), and
> the remaining TODO list, and
> [`docs/REVERSE_ENGINEERING.md`](docs/REVERSE_ENGINEERING.md) for
> the evidence trail. No original textures, audio or binaries are
> included in this repo; graphics and sounds are procedural.
> Progress (cleared stages, best coins, player count) is kept in a
> plain-text `save/rebuild.sav` next to the game.

## Build & run

Requires a C++17 compiler and SDL2 development files
(`sdl2-config` must be on PATH).

```bash
make            # build/pico-park-rebuild
make run        # play
make test       # headless smoke tests (--list + 3 selftests)
```

CLI modes:

```bash
./build/pico-park-rebuild --list
./build/pico-park-rebuild --selftest stage_jump01 2 600
./build/pico-park-rebuild --shot stage_jump01 shot.bmp
```

## Controls

| Player | Move | Jump |
|---|---|---|
| P1 | `A` / `D` | `W` or `Space` |
| P2 | `←` / `→` | `↑` |
| P3 | `J` / `L` | `I` |
| P4 | `KP4` / `KP6` | `KP8` |

Gamepads 0/1 also control P1/P2. Menu: `↑`/`↓` select stage,
`Tab` changes player count (1–4), `Enter` starts.
In game: `R` restart, `N`/`P` next/previous stage, `Esc` menu,
`M` mute.

Goal: grab the key (if the stage has one) and get **every** player
into the goal door. Coins are optional collectibles.

## Layout

- `src/main.cpp` — the whole game (engine, physics, SDL rendering)
- `data/stages.txt` — 93 stages converted from the original Lua
- `tools/extract_lua.py` — recover stage scripts from `pico_park.exe`
- `tools/convert_stages.py` — Lua → `data/stages.txt` converter
- `docs/REVERSE_ENGINEERING.md` — REA/Ghidra evidence & derivations
- `STATUS.md` — what was done, what's verified, what's left (TODO)

## Follow-up: the new Rust game

This repo now serves as the **reference pack** for a new, original
game: [`docs/REFERENCE_FOR_NEW_GAME.md`](docs/REFERENCE_FOR_NEW_GAME.md)
distils the data formats, physics constants, mechanic catalogue and
pitfalls found here, and `/home/kdx/Project/pico-park-reference.tar.gz`
is a clean source archive of this repo at HEAD. The new game —
**HopSquad**, a cross-platform (Windows/macOS/Linux/mobile/web)
party platformer in Rust with online host/join and automatic host
migration — lives in the sibling folder `../pico-park-rust` and at
https://github.com/sudu-mahaththaya/hop-squad. It shares no content
with this reference; only the engineering lessons carried over.

Created in DeepAI Code.
