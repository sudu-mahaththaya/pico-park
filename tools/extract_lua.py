#!/usr/bin/env python3
"""Extract the Lua stage scripts embedded as plain-text strings in
pico_park.exe (.rdata) — recovered during REA/Ghidra analysis.

Usage:
    python3 tools/extract_lua.py [path/to/pico_park.exe] [outdir]

Defaults: analysis/original/PICO_PARK_ONLINE/pico_park.exe ->
          analysis/rea/lua_by_occurrence/

Each script body is a NUL-terminated string starting at
"<stage_name> = Stage.New();" — exactly how __PICO_PARK_ONLINE in the
zip was found during analysis. Bodies are cut at the first NUL (or at
embedded "OggS"/"RIFF" media signatures, which follow some scripts in
the packed data) and written as NNN_<stage_name>.lua in occurrence
order. tools/convert_stages.py consumes this directory.

Also extracts stage_common.lua (the constants block starting with
"if( STAGE_COMMON_LUA == nil )") to analysis/rea/stage_common_candidate.lua.
Only run this on a legally obtained copy of the game.
"""
import pathlib, re, sys

exe = pathlib.Path(sys.argv[1] if len(sys.argv) > 1
                   else "analysis/original/PICO_PARK_ONLINE/pico_park.exe")
out = pathlib.Path(sys.argv[2] if len(sys.argv) > 2
                   else "analysis/rea/lua_by_occurrence")
out.mkdir(parents=True, exist_ok=True)
data = exe.read_bytes()

starts = [(m.start(), m.group(1).decode())
          for m in re.finditer(rb"([A-Za-z0-9_]+) = Stage\.New\(\);", data)]
for i, (pos, name) in enumerate(starts):
    end = starts[i + 1][0] if i + 1 < len(starts) else pos + 20000
    chunk = data[pos:end]
    z = chunk.find(b"\x00")
    if z > 0:
        chunk = chunk[:z]
    for sig in (b"OggS", b"RIFF"):
        j = chunk.find(sig)
        if j > 500:
            chunk = chunk[:j]
    (out / f"{i:03d}_{name}.lua").write_bytes(chunk)
print(f"wrote {len(starts)} stage occurrences -> {out}")

anchor = data.find(b"MC_INV = 0;")
if anchor >= 0:
    s = data.rfind(b"\x00", 0, anchor) + 1
    e = data.find(b"\x00", anchor)
    dst = out.parent / "stage_common_candidate.lua"
    dst.write_bytes(data[s:e])
    print(f"stage_common.lua ({e - s} bytes) -> {dst}")
