#!/usr/bin/env python3
"""Convert stage Lua scripts recovered from pico_park.exe (embedded .rdata
strings, evidence: see analysis/rea/) into the text format consumed by the
rebuilt engine in src/main.cpp.

Lua tables are evaluated with a tiny safe arithmetic evaluator (numbers,
identifiers from earlier assignments, + - * / and parentheses only).
Map tables in the original scripts are stored column-major:
tile(x, y) = table[x * map.height + y]  (verified against stage_push00 /
stage_jump00 where line length == height and line count == width).
"""
import ast, pathlib, re, sys

SRC = pathlib.Path("analysis/rea/lua_by_occurrence")
COMMON = pathlib.Path("analysis/rea/stage_common_candidate.lua")
OUT = pathlib.Path("data/stages.txt")

CHIPS = {  # from stage_common.lua, verbatim numbering
    "MC_INV":0,"MC_NON":1,"MC_BLK":2,"MC_FLC":3,"MC_FLL":4,"MC_FLR":5,
    "MC_CEC":6,"MC_CEL":7,"MC_CER":8,"MC_WAL":9,"MC_WAR":10,"MC_INC":11,
    "MC_ILU":12,"MC_IRU":13,"MC_ILD":14,"MC_IRD":15,"MC_IUP":16,"MC_IDW":17,
    "MC_ILE":18,"MC_IRG":19,"MC_BHU":20,"MC_BHC":21,"MC_BHD":22,"MC_BWL":23,
    "MC_BWC":24,"MC_BWR":25,"MC_DLU":26,"MC_DLD":27,"MC_DRU":28,"MC_DRD":29,
    "MC_BR1":30,"MC_BR2":31,"MC_BR3":32,"MC_BR4":33,"MC_BR5":34,"MC_BR":35,
}
STAGE_TYPES = {"STAGE_TYPE_NONE":0,"STAGE_TYPE_ACTION":1,"STAGE_TYPE_PUZZLE":2,
    "STAGE_TYPE_PUZZLE_T3":3,"STAGE_TYPE_PUZZLE_DR":4,"STAGE_TYPE_BREAKOUT":5,
    "STAGE_TYPE_PUZZLE_VS":6,"STAGE_TYPE_PUZZLE_VS_T3":7,"STAGE_TYPE_PUZZLE_VS_DR":8}

def strip_comments(text):
    out, i, instr = [], 0, False
    while i < len(text):
        c = text[i]
        if instr:
            out.append(c)
            if c == '"': instr = False
            i += 1
        elif c == '"':
            instr = True; out.append(c); i += 1
        elif text.startswith("--", i):
            j = text.find("\n", i)
            if j < 0: break
            i = j
        else:
            out.append(c); i += 1
    return "".join(out)

def ev(expr, env):
    expr = expr.strip().rstrip(";")
    if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.]*", expr):  # identifier / stage.prop
        key = expr.split(".")[-1]
        if key in env: return float(env[key])
        raise KeyError(expr)
    tree = ast.parse(expr, mode="eval")
    def go(n):
        if isinstance(n, ast.Expression): return go(n.body)
        if isinstance(n, ast.Constant) and isinstance(n.value,(int,float)): return float(n.value)
        if isinstance(n, ast.Name):
            if n.id in env: return float(env[n.id])
            raise KeyError(n.id)
        if isinstance(n, ast.Attribute):
            if n.attr in env: return float(env[n.attr])
            raise KeyError(n.attr)
        if isinstance(n, ast.UnaryOp) and isinstance(n.op, ast.USub): return -go(n.operand)
        if isinstance(n, ast.UnaryOp) and isinstance(n.op, ast.UAdd): return go(n.operand)
        if isinstance(n, ast.BinOp):
            a,b = go(n.left), go(n.right)
            if isinstance(n.op, ast.Add): return a+b
            if isinstance(n.op, ast.Sub): return a-b
            if isinstance(n.op, ast.Mult): return a*b
            if isinstance(n.op, ast.Div): return a/b
        raise ValueError(ast.dump(n))
    return go(tree)

def balanced(text, start):
    """text[start]=='{' -> (inner, end_index_exclusive)"""
    depth, instr, i = 0, False, start
    while i < len(text):
        c = text[i]
        if instr:
            if c == '"': instr = False
        elif c == '"': instr = True
        elif c == '{': depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0: return text[start+1:i], i+1
        i += 1
    raise ValueError("unbalanced")

def split_top(s, sep=","):
    parts, depth, instr, cur = [], 0, False, ""
    for c in s:
        if instr:
            cur += c
            if c == '"': instr = False
        elif c == '"': instr = True; cur += c
        elif c in "{(": depth += 1; cur += c
        elif c in "})": depth -= 1; cur += c
        elif c == sep and depth == 0: parts.append(cur); cur = ""
        else: cur += c
    if cur.strip(): parts.append(cur)
    return parts

def parse_stage(path):
    raw = path.read_bytes()
    for enc in ("utf-8","cp932"):
        try: text = raw.decode(enc); break
        except UnicodeDecodeError: continue
    else: text = raw.decode("utf-8", errors="replace")
    m = re.search(r"(stage_[A-Za-z0-9_]+)\s*=\s*Stage\.New\(\)", text)
    if not m: return None, "not a stage script"
    name = m.group(1)
    text = strip_comments(text)
    env = {"WINDOW_WIDTH":1280.0, "WINDOW_HEIGHT":720.0, "PLAYER_HEIGHT":46.0}
    env.update({k:float(v) for k,v in CHIPS.items()})
    # first pass: simple assignments in order (stage props + locals)
    props = {}
    for am in re.finditer(r"(?:([A-Za-z_][A-Za-z0-9_]*)\.)?([A-Za-z_][A-Za-z0-9_]*)\s*=\s*([^;\n]+);", text):
        obj, key, expr = am.group(1), am.group(2), am.group(3)
        if key in ("createTable","table"): continue
        if obj and not obj.startswith(name) and obj != name:
            # e.g. stage_x.map.width -> key width with map context handled below
            pass
        if expr.strip() in STAGE_TYPES:
            props[key] = float(STAGE_TYPES[expr.strip()]); env[key] = props[key]; continue
        try: val = ev(expr, {**env, **props})
        except Exception: continue
        if obj and ".map" in (obj or ""): pass
        props[key] = val
        env[key] = val
    dm = re.search(r"\bisDarkness\s*=\s*([0-9.]+)", text)
    if dm: props["isDarkness"] = float(dm.group(1))
    # authoritative map fields
    def field(pat, default=None):
        mm = re.search(pat, text)
        if not mm: return default
        try: return ev(mm.group(1), {**env, **props})
        except Exception: return default
    mp_w = field(r"\.map\.width\s*=\s*([^;\n]+)[;\n]")
    mp_h = field(r"\.map\.height\s*=\s*([^;\n]+)[;\n]")
    chip = field(r"\.map\.chipSize\s*=\s*([^;\n]+)[;\n]", 32)
    if mp_w is None or mp_h is None: return None, "no map size"
    mp_w, mp_h, chip = int(mp_w), int(mp_h), int(chip)
    # map chips
    mm = re.search(r"\.map\.table\s*=", text)
    if not mm: return None, "no map table"
    brace = text.index("{", mm.end())
    inner, _ = balanced(text, brace)
    # variable maps (breakout/battle) build .map.table from .map.tableN chunks
    subtables = {}
    for sm in re.finditer(r"\.map\.(table\d+)\s*=", text):
        b = text.index("{", sm.end()); sinner, _ = balanced(text, b)
        subtables[sm.group(1)] = re.findall(r"MC_[A-Z0-9]+", sinner)
    toks = []
    parts = [p.strip() for p in split_top(inner)]
    refs = [re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*\.map\.(table\d+)", p) for p in parts]
    if parts and all(refs) and all(r and r.group(1) in subtables for r in refs):
        # variable=1 maps: .map.table is a list of complete per-player-count
        # screens (table4/table6/...).  The rebuilt engine uses the first.
        toks = list(subtables[refs[0].group(1)])
    else:
        for part in parts:
            rm = re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*\.map\.(table\d+)", part)
            if rm and rm.group(1) in subtables: toks.extend(subtables[rm.group(1)])
            else: toks.extend(re.findall(r"MC_[A-Z0-9]+", part))
    if len(toks) != mp_w*mp_h:
        # title/menu stages declare screen width but ship a wider table;
        # accept when the token count is an exact multiple of height.
        if mp_h and len(toks) % mp_h == 0 and len(toks) >= mp_w*mp_h:
            mp_w = len(toks)//mp_h
        else:
            return None, f"map token count {len(toks)} != {mp_w}x{mp_h}"
    if any(t not in CHIPS for t in toks):
        return None, f"unknown chip {[t for t in toks if t not in CHIPS][:3]}"
    # createTable
    actors = []
    cm = re.search(r"\.createTable\s*=", text)
    if cm:
        brace = text.index("{", cm.end())
        inner, _ = balanced(text, brace)
        for entry in split_top(inner):
            entry = entry.strip()
            if not entry.startswith("{"): continue
            einner, _ = balanced(entry, 0)
            toks2 = [t.strip() for t in split_top(einner)]
            vals = []
            ok = True
            for t in toks2:
                sm = re.fullmatch(r'"([^"]*)"', t)
                if sm: vals.append(("s", sm.group(1)))
                else:
                    try: vals.append(("n", ev(t, {**env, **props})))
                    except Exception: ok = False; break
            if not ok or len(vals) < 5: continue
            # class is first string token at index 1 or 2
            ci = next((i for i,v in enumerate(vals) if v[0]=="s"), None)
            if ci is None or ci > 2 or ci+3 >= len(vals): continue
            cls = vals[ci][1]
            aid = vals[ci+1][1] if vals[ci+1][0]=="s" else ""
            if vals[ci+2][0]!="n" or vals[ci+3][0]!="n": continue
            x, y = vals[ci+2][1], vals[ci+3][1]
            rest = vals[ci+4:]
            args = []
            for k,v in rest:
                args.append(f"s:{v}" if k=="s" else f"{v:g}")
            actors.append((cls, aid, x, y, " ".join(args)))
    stype = int(props.get("type", 0))
    stage = {
        "name": name, "type": stype,
        "scrollable": int(props.get("scrollable", 0)),
        "limitPlayer": int(props.get("limitPlayer", 0)),
        "scale": props.get("scale", 1.0),
        "jumpVelo": props.get("jumpVelo", -17.0),
        # SideActionStage ctor (0x1400ea9e0): mode=2 (true auto-scroll) only
        # when .autoScroll != 0; .autoScrollSpeed alone (e.g. stage_jump05)
        # does NOT enable it. Emit the speed only in auto-scroll stages.
        "autoScroll": props.get("autoScrollSpeed", 0.0) if props.get("autoScroll") else 0.0,
        "isDarkness": int(props.get("isDarkness", 0) or 0),
        "w": mp_w, "h": mp_h, "chip": chip,
        "chips_colmajor": [CHIPS[t] for t in toks],
        "actors": actors,
    }
    return stage, "ok"

def main():
    OUT.parent.mkdir(parents=True, exist_ok=True)
    seen, converted, rejected = {}, [], []
    for p in sorted(SRC.glob("*.lua")):
        st, why = parse_stage(p)
        if st is None:
            rejected.append((p.name, why)); continue
        prev = seen.get(st["name"])
        if prev and len(prev["chips_colmajor"]) <= len(st["chips_colmajor"]):
            rejected.append((p.name, f"duplicate {st['name']} (kept earlier/larger)")); continue
        if prev:
            converted.remove(prev); rejected.append((prev["name"], f"duplicate {st['name']} replaced by larger"))
        seen[st["name"]] = st; converted.append(st)
    converted.sort(key=lambda s: s["name"])
    with OUT.open("w") as f:
        f.write("# Converted from recovered pico_park.exe Lua stage scripts by tools/convert_stages.py\n")
        f.write(f"# stages: {len(converted)}\n")
        for s in converted:
            f.write(f"STAGE {s['name']} {s['type']} {s['scrollable']} {s['limitPlayer']} "
                    f"{s['scale']:g} {s['jumpVelo']:g} {s['w']} {s['h']} {s['chip']} {s['autoScroll']:g} {s['isDarkness']}\n")
            f.write("MAP\n")
            for y in range(s["h"]):
                row = [s["chips_colmajor"][x*s["h"]+y] for x in range(s["w"])]
                f.write(" ".join(str(c) for c in row) + "\n")
            f.write(f"ACTORS {len(s['actors'])}\n")
            for cls, aid, x, y, args in s["actors"]:
                # '-' marks an empty id so whitespace tokenisation in the
                # loader cannot shift x/y (Coin/Key/PushBox/... have no id)
                f.write(f"A {cls} {aid if aid else '-'} {x:g} {y:g} {args}\n")
            f.write("END\n")
    print(f"converted {len(converted)} stages -> {OUT}")
    for s in converted: print(" OK ", s["name"], "type", s["type"], f"{s['w']}x{s['h']}", "actors", len(s["actors"]))
    print(f"rejected {len(rejected)}")
    for n,w in rejected: print(" SKIP ", n, w)

if __name__ == "__main__":
    main()
