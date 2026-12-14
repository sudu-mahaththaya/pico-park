// pico-park-rebuild — a from-scratch reimplementation of the gameplay of
// PICO PARK (Tecmo / TADOSUKE), reconstructed from reverse-engineering
// evidence produced with REA (https://github.com/morluto/rea, rea-agents
// 7.1.0) + Ghidra 12.2 against the original pico_park.exe. See
// docs/REVERSE_ENGINEERING.md for the evidence trail and the exact list of
// what is observation vs. derivation vs. unknown.
//
// Original assets/textures are NOT used: graphics are drawn procedurally,
// sounds are synthesized, and only the level *data* (Lua stage scripts that
// were embedded as strings in the original .rdata and converted by
// tools/convert_stages.py into data/stages.txt) is carried over.
//
// Evidence anchors used here:
//   * stage_common.lua (embedded): WINDOW 1280x720, PLAYER_HEIGHT 46,
//     map-chip numbering 0..34, STAGE_TYPE_* numbering.
//   * Stage Lua createTables: actor classes, ids, spawn x/y, extra args;
//     .jumpVelo (e.g. -24 in stage_coin00), .scale, .scrollable,
//     .limitPlayer, .map.{width,height,chipSize}.
//   * REA/Ghidra inventory: 9,955 procedures, image base 0x140000000,
//     actor-factory dispatch on class names ("Player", "WarpGunPlayer",
//     "MagnetPlayer", "GuardPlayer", ...), sound asset names
//     (sound/jump.ogg, sound/coin.ogg, sound/clear.ogg, ...).
//   * Map tables are column-major in the scripts: tile(x,y)=table[x*h+y]
//     (verified: line length == map.height, line count == map.width).
//
// Controls (keyboard, up to 4 players on one keyboard + gamepads 0/1):
//   P1: A/D move, W or Space jump      P2: Left/Right, Up jump
//   P3: J/L move, I jump               P4: KP4/KP6 move, KP8 jump
//   R restart stage, Esc menu, N/P next/previous stage, M mute.

#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

// ---------------------------------------------------------------- constants
constexpr int   kWinW = 1280, kWinH = 720;      // stage_common.lua
constexpr float kPlayerH = 46.f;                // PLAYER_HEIGHT
constexpr float kPlayerW = 36.f;                // derived (< PLAYER_HEIGHT)
constexpr float kGravity = 0.9f;                // px/frame^2 @60fps (derived, see docs)
constexpr float kMoveSpeed = 4.2f;              // px/frame @60fps (derived)
constexpr float kDefaultJumpVelo = -17.f;       // scripts override with .jumpVelo
constexpr int   kFps = 60;

// Map chips (stage_common.lua numbering). 35 = MC_BR (used in scripts).
enum Chip : int {
  MC_INV=0, MC_NON=1, MC_BLK=2, MC_FLC=3, MC_FLL=4, MC_FLR=5, MC_CEC=6,
  MC_CEL=7, MC_CER=8, MC_WAL=9, MC_WAR=10, MC_INC=11, MC_ILU=12, MC_IRU=13,
  MC_ILD=14, MC_IRD=15, MC_IUP=16, MC_IDW=17, MC_ILE=18, MC_IRG=19,
  MC_BHU=20, MC_BHC=21, MC_BHD=22, MC_BWL=23, MC_BWC=24, MC_BWR=25,
  MC_DLU=26, MC_DLD=27, MC_DRU=28, MC_DRD=29, MC_BR1=30, MC_BR2=31,
  MC_BR3=32, MC_BR4=33, MC_BR5=34, MC_BR=35,
};
bool chipSolid(int c) {
  switch (c) {
    case MC_NON: case MC_INV: return false;
    default: return true;  // incl. MC_INC & corner chips (invisible-solid)
  }
}
bool chipVisible(int c) { return c != MC_NON && c != MC_INC && !(c>=MC_ILU && c<=MC_IRG); }

// ------------------------------------------------------------------- stages
struct ActorDef {
  std::string cls, id;
  float x = 0, y = 0;
  std::vector<float> args;        // numeric values after x,y
  std::vector<std::string> sargs; // string values after x,y ("s:..." in data)
  float arg(size_t i, float dflt = 0.f) const { return i < args.size() ? args[i] : dflt; }
};

struct Stage {
  std::string name;
  int type = 1, scrollable = 0, limitPlayer = 0;
  float scale = 1.f, jumpVelo = kDefaultJumpVelo, autoScroll = 0.f; // px/frame (autoScrollSpeed)
  int darkness = 0;
  int w = 0, h = 0, chip = 32;
  std::vector<int> tiles;  // row-major: tiles[y*w+x]
  std::vector<ActorDef> actors;
  int tile(int x, int y) const {
    if (x < 0 || y < 0 || x >= w || y >= h) return MC_INV;
    return tiles[(size_t)y * w + x];
  }
};

std::string siblingPath(const char* argv0, const std::string& rel) {
  std::vector<std::string> tries = { rel, std::string("data/stages.txt") };
  std::string a = argv0 ? argv0 : "";
  auto slash = a.rfind('/');
  if (slash != std::string::npos) {
    tries.push_back(a.substr(0, slash) + "/" + rel);
    tries.push_back(a.substr(0, slash) + "/../data/stages.txt");
    tries.push_back(a.substr(0, slash) + "/../../data/stages.txt");
  }
  for (auto& t : tries) { std::ifstream f(t); if (f) return t; }
  return rel;
}

std::vector<Stage> loadStages(const std::string& path) {
  std::ifstream in(path);
  if (!in) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); return {}; }
  std::vector<Stage> stages;
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("STAGE ", 0) != 0) continue;
    Stage s;
    {
      std::istringstream iss(line); std::string tag;
      float autoScroll = 0.f;
      if (!(iss >> tag >> s.name >> s.type >> s.scrollable >> s.limitPlayer >>
            s.scale >> s.jumpVelo >> s.w >> s.h >> s.chip)) continue;
      iss >> autoScroll;  // optional 10th field (older data has 9)
      s.autoScroll = autoScroll;
      iss >> s.darkness;
    }
    s.tiles.assign((size_t)s.w * s.h, MC_NON);
    std::getline(in, line);  // MAP
    for (int y = 0; y < s.h; ++y) {
      std::getline(in, line);
      std::istringstream iss(line); int v, x = 0;
      while (iss >> v && x < s.w) s.tiles[(size_t)y * s.w + x++] = v;
    }
    std::getline(in, line);  // ACTORS n
    int n = 0; std::sscanf(line.c_str(), "ACTORS %d", &n);
    for (int i = 0; i < n; ++i) {
      std::getline(in, line);
      std::istringstream iss(line);
      ActorDef a; std::string tag;
      if (!(iss >> tag >> a.cls >> a.id >> a.x >> a.y)) continue;
      if (a.id == "-") a.id.clear();  // '-' = empty id in stages.txt
      std::string tok;
      while (iss >> tok) {
        if (tok.rfind("s:", 0) == 0) a.sargs.push_back(tok.substr(2));
        else { try { a.args.push_back(std::stof(tok)); } catch (...) {} }
      }
      s.actors.push_back(std::move(a));
    }
    std::getline(in, line);  // END
    stages.push_back(std::move(s));
  }
  return stages;
}

// -------------------------------------------------------------------- audio
struct Synth {
  SDL_AudioDeviceID dev = 0; bool muted = false;
  void init() {
    SDL_AudioSpec want{}, have{};
    want.freq = 22050; want.format = AUDIO_S16; want.channels = 1; want.samples = 1024;
    dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev) SDL_PauseAudioDevice(dev, 0);
  }
  void tone(float freq, int ms, float vol = 0.25f) {
    if (!dev || muted) return;
    int n = 22050 * ms / 1000;
    std::vector<Sint16> buf(n);
    for (int i = 0; i < n; ++i) {
      float t = (float)i / 22050.f;
      float env = 1.f - (float)i / n;
      buf[i] = (Sint16)(std::sin(6.28318f * freq * t) * vol * env * 32767.f);
    }
    SDL_QueueAudio(dev, buf.data(), n * 2);
  }
  void jump() { tone(520, 90, .18f); }
  void coin() { tone(990, 70, .2f); tone(1320, 120, .18f); }
  void key()  { tone(784, 80, .2f); tone(1175, 160, .2f); }
  void hit()  { tone(140, 160, .3f); }
  void clear(){ tone(659,120,.2f); tone(880,120,.2f); tone(1046,260,.22f); }
  void click(){ tone(880, 40, .15f); }
};

// --------------------------------------------------------------- tiny 3x5 font
// Each glyph is 15 chars, row-major (5 rows x 3 cols, '1' = pixel).
// Covers HUD + Text actor strings (uppercased at draw time).
const std::map<char, const char*>& font() {
  static const std::map<char, const char*> f = {
    {'A',"010101111101101"},{'B',"110101110101110"},{'C',"011100100100011"},
    {'D',"110101101101110"},{'E',"111100110100111"},{'F',"111100110100100"},
    {'G',"011100101101011"},{'H',"101101111101101"},{'I',"111010010010111"},
    {'J',"001001001101010"},{'K',"101110100110101"},{'L',"100100100100111"},
    {'M',"101111101101101"},{'N',"101111111111101"},{'O',"010101101101010"},
    {'P',"110101110100100"},{'Q',"010101101010001"},{'R',"110101110101101"},
    {'S',"011100010001110"},{'T',"111010010010010"},{'U',"101101101101111"},
    {'V',"101101101101010"},{'W',"101101101111101"},{'X',"101101010101101"},
    {'Y',"101101010010010"},{'Z',"111001010100111"},
    {'0',"111101101101111"},{'1',"010110010010111"},{'2',"010101001010111"},
    {'3',"110001010001110"},{'4',"101101111001001"},{'5',"111100110001110"},
    {'6',"011100110101010"},{'7',"111001001010010"},{'8',"010101010101010"},
    {'9',"010101011001110"},
    {' ',"000000000000000"},{'.',"000000000000010"},{',',"000000000010100"},
    {'-',"000000111000000"},{'_',"000000000000111"},{'/',"001001010100100"},
    {'(',"001010010010001"},{')',"100010010010100"},{'!',"010010010000010"},
    {'?',"110001010000010"},{':',"000010000010000"},{'+',"000010111010000"},
    {'=',"000111000111000"},{'<',"001010100010001"},{'>',"100010001010100"},
    {'\'',"010010000000000"},{'%',"101001010100101"},{'*',"101010101000000"},
  };
  return f;
}
void drawText(SDL_Renderer* r, const std::string& s, int x, int y, int px,
              SDL_Color c) {
  SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
  int cx = x;
  for (char ch0 : s) {
    char ch = (char)std::toupper((unsigned char)ch0);
    auto it = font().find(ch);
    const char* g = (it == font().end() ? "111111111111111" : it->second);
    for (int i = 0; i < 15; ++i) {
      if (g[i] != '1') continue;
      SDL_Rect rc{cx + (i % 3) * px, y + (i / 3) * px, px, px};
      SDL_RenderFillRect(r, &rc);
    }
    cx += 4 * px;
  }
}
int textW(const std::string& s, int px) { return (int)s.size() * 4 * px - px; }

// ------------------------------------------------------------------- actors
struct Player {
  int idx = 0;                 // 1-based player number ("1".."8")
  float x = 0, y = 0, vx = 0, vy = 0;
  float spawnX = 0, spawnY = 0;
  bool grounded = false, enteredGoal = false, dead = false, wasInGoal = false;
  int facing = 1, anim = 0, deadTimer = 0, warpCd = 0;
  SDL_Color color{255,255,255,255};
};
struct Box {
  std::string cls; float x, y, w, h; bool alive = true; float vy = 0;
};

struct Platform {
  std::string cls;
  float x, y, w, h;       // base position (y = surface at dy=0)
  float range = 0, dy = 0, prevDy = 0, speedF = 1.5f;
  int phase = 0;
  float top() const { return y + dy; }
};

struct StopWatch {
  ActorDef def;
  float value = 0;
  bool frozen = false;
};

struct Game {
  const Stage* st = nullptr;
  std::vector<Player> players;
  std::vector<Box> boxes;                 // PushBox / Block / FallBox
  std::vector<ActorDef> switches, bridges, gates, blinkBlocks;
  std::vector<ActorDef> keys, coins, jumpStands, texts, enemies, thunders;
  std::vector<ActorDef> warps, darknessRects;
  std::vector<Platform> platforms;
  std::vector<StopWatch> stopWatches;
  bool stopwatchOk = false;
  bool watchGateKey = false;   // a CoopStopWatch/Judge/Score actor locks the Key
  float watchTol = 0.4f;       // seconds; from the judge actor's per-count args
  std::vector<int> switchTimers;  // parallel to switches; DeadSwitch countdown
  std::vector<char> coinTaken;
  bool hasKey = false, stageClear = false;
  int clearTimer = 0, frame = 0, coinsGot = 0, deaths = 0;
  float camX = 0, camY = 0, autoCamX = 0;
  std::vector<std::string> pressedSwitches;

  static const SDL_Color kPalette[8];

  void load(const Stage& s, int wantPlayers) {
    st = &s; players.clear(); boxes.clear(); switches.clear(); bridges.clear();
    gates.clear(); blinkBlocks.clear(); keys.clear(); coins.clear();
    jumpStands.clear(); texts.clear(); enemies.clear(); thunders.clear();
    warps.clear(); darknessRects.clear(); platforms.clear(); switchTimers.clear();
    stopWatches.clear(); stopwatchOk = false; watchGateKey = false; watchTol = 0.4f;
    hasKey = false; stageClear = false; clearTimer = 0; frame = 0;
    coinsGot = 0; deaths = 0; pressedSwitches.clear(); autoCamX = 0;
    for (auto& a : s.actors) {
      if (a.cls == "Player" || a.cls == "WarpGunPlayer" || a.cls == "MagnetPlayer" ||
          a.cls == "GuardPlayer" || a.cls == "CollisionChangePlayer" ||
          a.cls == "MajorityPlayer" || a.cls == "MultiPlayer" ||
          a.cls == "MultiSinglePlayer" || a.cls == "SleepPlayer" ||
          a.cls == "TitlePlayer" || a.cls == "MainMenuPlayer" ||
          a.cls == "StretchPlayer" ||
          a.cls == "SwitchPlayer" || a.cls == "UndeadPlayer") {
        if ((int)players.size() >= wantPlayers) continue;
        Player p;
        p.idx = (int)players.size() + 1;
        // createTable x,y for Player is the feet-centre spawn point
        // (e.g. jump06: y=432 == top of the bottom tile row at chip 48).
        p.x = p.spawnX = a.x - kPlayerW / 2; p.y = p.spawnY = a.y - kPlayerH;
        p.color = kPalette[(p.idx - 1) % 8];
        players.push_back(p);
      } else if (a.cls == "Key" || a.cls == "BreakoutKey" || a.cls == "LaserKeyBox") keys.push_back(a);
      else if (a.cls == "Coin") coins.push_back(a);
      else if (a.cls == "Switch" || a.cls == "ScaleSwitch" || a.cls == "DeadSwitch" ||
               a.cls == "PhysicsSwitch" || a.cls == "CollisionSwitch" || a.cls == "WarpSwitch") switches.push_back(a);
      else if (a.cls == "Bridge" || a.cls == "KeyBridge") bridges.push_back(a);
      else if (a.cls == "Gate") gates.push_back(a);
      else if (a.cls == "BlinkBlock") blinkBlocks.push_back(a);
      else if (a.cls == "JumpStand" || a.cls == "JumpStandEx") jumpStands.push_back(a);
      else if (a.cls == "Text") texts.push_back(a);
      else if (a.cls == "Thunder" || a.cls == "EndlessThunder") thunders.push_back(a);
      else if (a.cls == "StepEnemy" || a.cls == "UpDownEnemy" || a.cls == "Ghost" ||
               a.cls == "BowwowEnemy" || a.cls == "LiftGhost") enemies.push_back(a);
      else if (a.cls == "UpDownLift" || a.cls == "RouletteLift") {
        // args: (range, ...) — triangular travel from the spawn y.
        // RouletteLift pairs are cross-linked by name in the scripts;
        // approximated here as an independent lift (phase-offset).
        Platform pf; pf.cls = a.cls; pf.x = a.x; pf.y = a.y; pf.w = 96; pf.h = 16;
        pf.range = a.arg(0, 120);
        pf.phase = a.cls == "RouletteLift" ? (int)(a.x) % 300 : 0;
        platforms.push_back(pf);
      } else if (a.cls == "WeightedLift" || a.cls == "WeightedLiftEx" ||
                 a.cls == "WeightedLiftEx2" || a.cls == "InvisibleWeightedLift" ||
                 a.cls == "DarknessWeightedLift") {
        // WeightedLift/Ex/Ex2 factory (0x1400e2b10): arg0 = travel range,
        // arg1 = width applied only when > 0 (stage_weight01 has arg1=-2),
        // Ex arg2 = speed factor. DarknessWeightedLift args: (w, h, range)
        // and h is the full column height (e.g. 480 in stage_darkness02).
        Platform pf; pf.cls = a.cls; pf.x = a.x; pf.y = a.y; pf.h = 16;
        pf.speedF = 1.5f;
        if (a.cls == "DarknessWeightedLift") {
          pf.w = a.arg(0) > 16 ? a.arg(0) : 96;
          float hh = a.arg(1, 16);
          pf.h = (hh >= 8 && hh <= 2000) ? hh : 16;
          pf.range = a.args.size() > 2 ? a.arg(2) : a.arg(0);
        } else {
          pf.w = a.arg(1, 96) > 0 ? a.arg(1, 96) : 96;
          pf.range = a.arg(0, 120);
          if (a.cls != "WeightedLift") {
            float sf = a.arg(2, 0);  // Ex speed factor (0.4/0.5 in scripts)
            pf.speedF = (sf > 0.05f && sf <= 4.f) ? sf * 3.f : 1.5f;
          }
        }
        platforms.push_back(pf);
      } else if (a.cls == "Warp" || a.cls == "WarpAll") {
        warps.push_back(a);
      } else if (a.cls == "DarknessRect") {
        darknessRects.push_back(a);
      } else if (a.cls == "StopWatch") {
        StopWatch w; w.def = a; w.value = 0; w.frozen = false;
        stopWatches.push_back(w);
      } else if (a.cls == "CoopStopWatch" || a.cls == "StopWatchScore" ||
                 a.cls == "StopWatchJudge") {
        // Judge actors: args after x,y are (0, tol[1P], tol[2P], tol[3P], ...)
        // in seconds (0.40/0.45/0.50 in the scripts). Index by player count.
        watchGateKey = true;
        float t = a.arg((size_t)wantPlayers, 0);
        if (t > 0) watchTol = t;
      } else if (a.cls == "PushBox") {
        // createTable args: (type, w, h); y is the box bottom (feet line)
        float w = a.arg(1, 32), h = a.arg(2, 32);
        boxes.push_back({a.cls, a.x, a.y - h, w, h, true, 0});
      } else if (a.cls == "ColorBox") {
        // args: (color, w, h); y is the box bottom
        float w = a.arg(1, 32), h = a.arg(2, 32);
        boxes.push_back({a.cls, a.x, a.y - h, w, h, true, 0});
      } else if (a.cls == "Block" || a.cls == "BigBox" || a.cls == "SmallBox" ||
                 a.cls == "NormalBox" || a.cls == "BallBox") {
        // args vary by class (size / w,h); fall back to 32px when implausible
        float w = a.arg(0, 32), h = a.arg(1, w);
        if (w < 8) w = 32;
        if (h < 8) h = w;
        boxes.push_back({a.cls, a.x, a.y - h, w, h, true, 0});
      } else if (a.cls == "FallBox") {
        // args: (?, w, h); y is the box bottom
        float w = a.arg(1, 32), h = a.arg(2, 32);
        boxes.push_back({a.cls, a.x, a.y - h, w, h, true, 0});
      }
      // All other actor classes (puzzle/battle/net-only variants, timers,
      // judges...) are parsed but inert in this rebuild; see docs.
    }
    coinTaken.assign(coins.size(), 0);
    switchTimers.assign(switches.size(), -1);
  }

  // solid AABB test against tiles
  bool tileSolidAt(float px, float py) const {
    int tx = (int)std::floor(px / st->chip), ty = (int)std::floor(py / st->chip);
    return chipSolid(st->tile(tx, ty));
  }
  bool rectHitsTiles(float x, float y, float w, float h) const {
    return tileSolidAt(x, y) || tileSolidAt(x + w - 0.01f, y) ||
           tileSolidAt(x, y + h - 0.01f) || tileSolidAt(x + w - 0.01f, y + h - 0.01f) ||
           tileSolidAt(x + w / 2, y) || tileSolidAt(x + w / 2, y + h - 0.01f);
  }
  bool bridgeActive(const ActorDef& b) const {
    return std::find(pressedSwitches.begin(), pressedSwitches.end(), b.id) != pressedSwitches.end() ||
           std::find(pressedSwitches.begin(), pressedSwitches.end(), std::string("Bridge")) != pressedSwitches.end();
  }
  bool blinkOn(const ActorDef&) const { return (frame / 90) % 2 == 0; }
  bool gateSolid(const ActorDef& g) const {
    return std::find(pressedSwitches.begin(), pressedSwitches.end(), g.id) == pressedSwitches.end();
  }
  // solid rects from actors (static-ish); returns index into boxes or -1
  bool rectHitsActors(float x, float y, float w, float h, int ignoreBox = -1, Box** hitBox = nullptr) {
    auto overlap = [&](float ax, float ay, float aw, float ah) {
      return x < ax + aw && x + w > ax && y < ay + ah && y + h > ay;
    };
    for (size_t i = 0; i < boxes.size(); ++i) {
      auto& b = boxes[i];
      if ((int)i == ignoreBox || !b.alive) continue;
      if (overlap(b.x, b.y, b.w, b.h)) { if (hitBox) *hitBox = &boxes[i]; return true; }
    }
    for (auto& pf : platforms) {
      if (overlap(pf.x, pf.top(), pf.w, pf.h)) return true;
    }
    for (auto& d : darknessRects) {
      if (overlap(d.x, d.y, d.arg(0, 32), d.arg(1, 32))) return true;
    }
    for (auto& b : bridges) {
      if (!bridgeActive(b)) continue;
      float bw = std::abs(b.arg(0, 8)) * st->chip;
      if (overlap(b.x, b.y - 8, bw, 16)) return true;
    }
    for (auto& b : blinkBlocks) {
      if (!blinkOn(b)) continue;
      if (overlap(b.x, b.y, st->chip, st->chip)) return true;
    }
    for (auto& g : gates) {
      if (!gateSolid(g)) continue;
      float gw = g.arg(0, 32), gh = g.arg(1, 64);
      if (gw < 8) gw = 32;
      if (gh < 8) gh = 64;
      if (overlap(g.x, g.y, gw, gh)) return true;
    }
    return false;
  }
  bool hitsSolid(float x, float y, float w, float h) {
    return rectHitsTiles(x, y, w, h) || rectHitsActors(x, y, w, h);
  }

  void killPlayer(Player& p, Synth* snd) {
    if (p.dead) return;
    p.dead = true; p.deadTimer = 0; ++deaths;
    if (snd) snd->hit();
  }

  // one fixed 1/60 step; input[i] = {left,right,jump}
  void step(const bool input[][3], Synth* snd) {
    ++frame;
    pressedSwitches.clear();
    // switches (standing on them presses them)
    for (auto& sw : switches) {
      for (auto& p : players) {
        if (p.dead || p.enteredGoal) continue;
        if (p.x + kPlayerW > sw.x - 4 && p.x < sw.x + 36 &&
            std::abs((p.y + kPlayerH) - sw.y) < 26) {
          pressedSwitches.push_back(sw.id);
          break;
        }
      }
    }
    if (!stopWatches.empty()) {
      // Each watch runs in seconds and freezes while its paired
      // "StopWatch<id>" switch is pressed. Only watches numbered by the
      // current player count are judged (scripts ship 4/8 watches for
      // up to 8 slots). OK latches once all judged watches are frozen
      // within the judge tolerance; stepping off a switch resumes it.
      int nP = (int)players.size();
      bool allFrozen = nP > 0;
      float lo = 1e9f, hi = -1e9f;
      int judged = 0;
      for (auto& w : stopWatches) {
        int wid = std::atoi(w.def.id.c_str());
        bool participates = (wid <= 0 || wid <= nP);
        std::string sid = "StopWatch" + w.def.id;
        w.frozen = participates &&
            std::find(pressedSwitches.begin(), pressedSwitches.end(), sid) != pressedSwitches.end();
        if (!participates) continue;
        ++judged;
        if (w.frozen) {
          lo = std::min(lo, w.value);
          hi = std::max(hi, w.value);
        } else {
          w.value += 1.f / 60.f;
          allFrozen = false;
        }
      }
      if (!stopwatchOk && judged > 0 && allFrozen && (hi - lo) <= watchTol) {
        stopwatchOk = true;
        if (snd) snd->coin();
      }
    }
    // moving platforms (lifts): update offsets, carry standing players
    for (auto& pf : platforms) {
      pf.prevDy = pf.dy;
      float newDy = pf.dy;
      if (pf.cls == "UpDownLift" || pf.cls == "RouletteLift") {
        float ph = std::fmod((float)(frame + pf.phase), 300.f) / 300.f;
        float tri = ph < 0.5f ? ph * 2.f : 2.f - ph * 2.f;
        newDy = pf.range * tri;
      } else {
        // weighted: sinks toward range while stood on, springs back when empty
        bool stood = false;
        for (auto& pl : players) {
          if (pl.dead) continue;
          if (pl.x + kPlayerW > pf.x && pl.x < pf.x + pf.w &&
              std::abs((pl.y + kPlayerH) - pf.top()) < 18) stood = true;
        }
        for (auto& b : boxes) {
          if (!b.alive) continue;
          if (b.x + b.w > pf.x && b.x < pf.x + pf.w &&
              std::abs((b.y + b.h) - pf.top()) < 18) stood = true;
        }
        float target = stood ? pf.range : 0.f;
        float d = target - pf.dy;
        float stepv = std::max(-pf.speedF, std::min(pf.speedF, d));
        newDy = pf.dy + stepv;
      }
      float delta = newDy - pf.dy;
      if (delta != 0.f) {
        for (auto& pl : players) {
          if (pl.dead) continue;
          if (pl.x + kPlayerW > pf.x && pl.x < pf.x + pf.w &&
              std::abs((pl.y + kPlayerH) - pf.top()) < 18) pl.y += delta;
        }
        pf.dy = newDy;
      }
    }
    // DeadSwitch countdowns: arg0 = delay in seconds (missing/0 -> 3s).
    // Stepping on the switch arms it; at expiry whoever is standing on
    // it dies. (Approximation: SideActionDeadSwitch's update semantics
    // were not fully recovered; see STATUS.md.)
    for (size_t si = 0; si < switches.size(); ++si) {
      if (switches[si].cls != "DeadSwitch") continue;
      auto& sw = switches[si];
      auto standingOn = [&](Player& pl) {
        return !pl.dead && !pl.enteredGoal &&
               pl.x + kPlayerW > sw.x - 4 && pl.x < sw.x + 36 &&
               std::abs((pl.y + kPlayerH) - sw.y) < 26;
      };
      bool anyOn = false;
      for (auto& pl : players) if (standingOn(pl)) anyOn = true;
      if (anyOn && switchTimers[si] < 0) {
        float sec = sw.arg(0, 3);
        switchTimers[si] = (int)((sec > 0 ? sec : 3) * 60);
      }
      if (switchTimers[si] >= 0 && --switchTimers[si] == 0) {
        switchTimers[si] = -1;
        for (auto& pl : players) if (standingOn(pl)) killPlayer(pl, snd);
      }
    }
    // boxes physics (gravity only; pushing handled in player move)
    for (auto& b : boxes) {
      if (!b.alive || b.cls == "Block" || b.cls == "BigBox" || b.cls == "SmallBox" ||
          b.cls == "NormalBox" || b.cls == "ColorBox" || b.cls == "BallBox") continue;
      bool falling = b.cls == "FallBox";
      float stepVy = falling ? 3.f : 3.f;
      // FallBox only falls once something stood on it (its y reaches a player top)
      bool touched = false;
      if (b.cls == "FallBox") {
        for (auto& p : players)
          if (p.x + kPlayerW > b.x && p.x < b.x + b.w &&
              std::abs(p.y - (b.y + b.h)) < 4) touched = true;
        if (!touched && b.vy == 0) continue;
      }
      (void)stepVy;
      if (!rectHitsTiles(b.x, b.y + b.h + 1, b.w, 1) && !rectHitsActors(b.x, b.y + b.h + 1, b.w, 1)) {
        b.y += 3.f; b.vy = 3.f;
      }
    }
    // players
    for (size_t i = 0; i < players.size(); ++i) {
      Player& p = players[i];
      if (p.dead) {
        if (++p.deadTimer > 45) {
          p.dead = false; p.x = p.spawnX; p.y = p.spawnY; p.vx = p.vy = 0;
          // rewind the auto-scroll camera so a respawn behind it is not
          // an instant re-kill loop
          if (st->autoScroll > 0)
            autoCamX = std::min(autoCamX, std::max(0.f, p.spawnX - 80));
        }
        continue;
      }
      if (p.enteredGoal) continue;
      bool L = input[i][0], R = input[i][1], J = input[i][2];
      p.vx = (R ? kMoveSpeed : 0) + (L ? -kMoveSpeed : 0);
      if (p.vx != 0) p.facing = p.vx > 0 ? 1 : -1;
      p.vy += kGravity;
      if (p.vy > 18.f) p.vy = 18.f;
      if (J && p.grounded) { p.vy = st->jumpVelo; p.grounded = false; if (snd) snd->jump(); }
      // X axis (with PushBox pushing)
      float nx = p.x + p.vx;
      Box* hitB = nullptr;
      if (!rectHitsTiles(nx, p.y, kPlayerW, kPlayerH - 2) &&
          !rectHitsActors(nx, p.y, kPlayerW, kPlayerH - 2, -1, &hitB)) {
        p.x = nx;
      } else if (hitB && hitB->cls == "PushBox") {
        float bnx = hitB->x + p.vx;
        if (!rectHitsTiles(bnx, hitB->y, hitB->w, hitB->h) &&
            !rectHitsActors(bnx, hitB->y, hitB->w, hitB->h, (int)(hitB - boxes.data()))) {
          hitB->x = bnx; p.x = nx;
        }
      }
      // Y axis
      float ny = p.y + p.vy;
      bool wasGround = p.grounded;
      p.grounded = false;
      if (!hitsSolid(p.x, ny, kPlayerW, kPlayerH)) {
        p.y = ny;
      } else if (p.vy > 0) {
        // land: step up in small increments
        float target = ny;
        while (p.y + 1 < target && !hitsSolid(p.x, p.y + 1, kPlayerW, kPlayerH)) p.y += 1;
        p.grounded = true; p.vy = 0;
      } else if (p.vy < 0) {
        while (p.y - 1 > ny && !hitsSolid(p.x, p.y - 1, kPlayerW, kPlayerH)) p.y -= 1;
        p.vy = 0;
      }
      (void)wasGround;
      if (p.grounded && p.vx != 0) ++p.anim;
      // fell out of the world
      if (p.y > st->h * st->chip + 200) killPlayer(p, snd);
      // JumpStand springs (js.y is the floor/feet line it stands on)
      for (auto& js : jumpStands) {
        if (p.x + kPlayerW > js.x - 6 && p.x < js.x + 38 &&
            p.y + kPlayerH > js.y - 28 && p.y + kPlayerH < js.y + 4 && p.vy >= 0) {
          p.vy = js.arg(0, -20); p.grounded = false;
          if (snd) snd->jump();
        }
      }
      // enemies
      for (auto& e : enemies) {
        float ex = e.x + std::sin(frame * 0.02f + (float)e.y) * 40.f, ey = e.y - 30;
        if (e.cls == "StepEnemy") ex = e.x + std::sin(frame * 0.015f + e.x * 0.01f) * 90.f;
        if (p.x + kPlayerW - 6 > ex && p.x + 6 < ex + 30 &&
            p.y + kPlayerH - 4 > ey && p.y + 4 < ey + 30) killPlayer(p, snd);
      }
      // thunder strikes periodically near its x
      for (auto& t : thunders) {
        if (frame % 150 > 135) {
          if (std::abs((p.x + kPlayerW / 2) - t.x) < 26 && p.y < t.y && p.y + kPlayerH > t.y - 300)
            killPlayer(p, snd);
        }
      }
      // coins
      for (size_t ci = 0; ci < coins.size(); ++ci) {
        if (coinTaken[ci]) continue;
        auto& c = coins[ci];
        if (p.x + kPlayerW > c.x - 4 && p.x < c.x + 20 && p.y + kPlayerH > c.y - 6 && p.y < c.y + 26) {
          coinTaken[ci] = 1; ++coinsGot; if (snd) snd->coin();
        }
      }
      // key (locked until the stopwatch judge passes, when the stage
      // has a CoopStopWatch/StopWatchJudge/StopWatchScore actor)
      if (!hasKey && (!watchGateKey || stopwatchOk)) for (auto& k : keys) {
        if (p.x + kPlayerW > k.x - 4 && p.x < k.x + 20 && p.y + kPlayerH > k.y - 4 && p.y < k.y + 18) {
          hasKey = true; if (snd) snd->key();
        }
      }
      // goal (edge-triggered: spawning inside a goal does not count,
      // e.g. seesaw stages spawn the cats on top of the door)
      {
        bool inside = false;
        for (auto& a : st->actors) {
          if (a.cls != "Goal" && a.cls != "KeyGoal") continue;
          if (p.x + kPlayerW > a.x - 10 && p.x < a.x + 44 &&
              p.y + kPlayerH > a.y - 70 && p.y < a.y + 10) inside = true;
        }
        bool unlocked = hasKey || keys.empty();
        if (inside && !p.wasInGoal && unlocked && p.grounded) {
          p.enteredGoal = true;
          if (snd) snd->click();
        }
        p.wasInGoal = inside;
      }
      // Warp/WarpAll zones: args (zoneW, zoneH, destX, destY, velX, velY).
      // Zones sit below the map (fall catchers in e.g. stage_jump01) and
      // destY is typically negative (e.g. -48 = one chip above the map
      // top): the player re-enters from above the map at destX and falls
      // in. The trailing velocity args (0,-50 in the scripts) are not
      // applied as px/frame velocities — that unit does not match the
      // jumpVelo-scale physics; vy is zeroed instead. WarpAll is treated
      // like Warp for the entering player (see STATUS.md TODO).
      if (p.warpCd > 0) --p.warpCd;
      if (p.warpCd == 0) for (auto& w : warps) {
        float zw = w.arg(0, 0), zh = w.arg(1, 0), dx = w.arg(2, -1), dy = w.arg(3, -1);
        if (zw < 4 || zh < 4) continue;
        if (dx < 0 || dx >= st->w * st->chip) continue;
        if (dy < -4.f * st->h * st->chip || dy >= (st->h + 1) * st->chip) continue;
        if (p.x + kPlayerW > w.x && p.x < w.x + zw && p.y + kPlayerH > w.y && p.y < w.y + zh) {
          p.x = dx; p.y = dy - kPlayerH; p.vx = 0; p.vy = 0; p.warpCd = 60;
          if (snd) snd->click();
          break;
        }
      }
    }
    // stage clear when every living player entered the goal
    if (!stageClear && !players.empty()) {
      bool all = true;
      for (auto& p : players) if (!p.enteredGoal) all = false;
      if (all) { stageClear = true; clearTimer = 0; if (snd) snd->clear(); }
    }
    if (stageClear) ++clearTimer;
    // camera
    float vw = kWinW / st->scale, vh = kWinH / st->scale;
    float mw = (float)st->w * st->chip, mh = (float)st->h * st->chip;
    float cx = mw * 0.5f, cy = mh * 0.5f;
    if (!players.empty()) {
      float sx = 0, sy = 0; int n = 0;
      for (auto& p : players) if (!p.enteredGoal) { sx += p.x; sy += p.y; ++n; }
      if (n) { cx = sx / n + kPlayerW / 2; cy = sy / n + kPlayerH / 2; }
    }
    if (st->autoScroll > 0) {
      autoCamX += st->autoScroll;
      camX = std::min(autoCamX, std::max(0.f, mw - vw));
      camY = mh <= vh ? (mh - vh) / 2 : std::max(0.f, std::min(cy - vh / 2, mh - vh));
      for (auto& pl : players)
        if (!pl.dead && !pl.enteredGoal && pl.x + kPlayerW < camX - 10) killPlayer(pl, snd);
      return;
    }
    float tx = st->scrollable ? cx - vw / 2 : (mw - vw) / 2;
    float ty = mh <= vh ? (mh - vh) / 2 : std::min(cy - vh / 2, mh - vh);
    if (mw <= vw) tx = (mw - vw) / 2;
    if (ty < 0 && mh > vh) ty = 0;
    camX = std::max(0.f, std::min(tx, std::max(0.f, mw - vw)));
    camY = mh <= vh ? (mh - vh) / 2 : std::max(0.f, std::min(ty, mh - vh));
    if (mw > vw) camX = std::max(0.f, std::min(tx, mw - vw));
  }
};

const SDL_Color Game::kPalette[8] = {
  {235,80,80,255}, {80,140,235,255}, {90,200,110,255}, {245,200,70,255},
  {240,130,200,255}, {80,210,220,255}, {250,150,70,255}, {180,120,240,255},
};

// ---------------------------------------------------------------- rendering
float W2SX(const Game& g, float wx) { return (wx - g.camX) * g.st->scale; }
float W2SY(const Game& g, float wy) { return (wy - g.camY) * g.st->scale; }

void drawCat(SDL_Renderer* r, const Player& p, const Game& g) {
  if (p.dead && (g.frame / 4) % 2) return;
  float sx = W2SX(g, p.x), sy = W2SY(g, p.y), sc = g.st->scale;
  int w = (int)(kPlayerW * sc), h = (int)(kPlayerH * sc);
  SDL_Color body = p.dead ? SDL_Color{120,120,120,255} : p.color;
  SDL_SetRenderDrawColor(r, body.r, body.g, body.b, 255);
  // body (rounded-ish: main rect + head circle approximated by rect)
  SDL_Rect bd{(int)sx, (int)(sy + h * 0.22f), w, (int)(h * 0.78f)};
  SDL_RenderFillRect(r, &bd);
  SDL_Rect hd{(int)sx, (int)sy, w, (int)(h * 0.45f)};
  SDL_RenderFillRect(r, &hd);
  // ears (filled triangles, scanline rasterised)
  auto tri = [&](float x1, float y1, float x2, float y2, float x3, float y3) {
    float mn = std::min(y1, std::min(y2, y3)), mx = std::max(y1, std::max(y2, y3));
    for (float yy = mn; yy <= mx; yy += 1.f) {
      auto edge = [&](float ax, float ay, float bx, float by, float& lo, float& hi) {
        if (yy < std::min(ay, by) || yy > std::max(ay, by) || ay == by) { lo = 1e9f; hi = -1e9f; return; }
        float t = (yy - ay) / (by - ay); lo = hi = ax + t * (bx - ax);
      };
      float a1, b1, a2, b2, a3, b3;
      edge(x1, y1, x2, y2, a1, b1); edge(x2, y2, x3, y3, a2, b2); edge(x3, y3, x1, y1, a3, b3);
      float lo = std::min(a1, std::min(a2, a3)), hi = std::max(b1, std::max(b2, b3));
      if (hi > -1e8f && lo < 1e8f) SDL_RenderDrawLineF(r, lo, yy, hi, yy);
    }
  };
  tri(sx, sy + 2, sx + w * 0.28f, sy + 2, sx + w * 0.14f, sy - h * 0.22f);
  tri(sx + w * 0.72f, sy + 2, sx + w, sy + 2, sx + w * 0.86f, sy - h * 0.22f);
  // eyes
  SDL_SetRenderDrawColor(r, 25, 25, 35, 255);
  int ex = p.facing > 0 ? 4 : -2;
  SDL_Rect e1{(int)(sx + w * 0.28f) + ex, (int)(sy + h * 0.24f), std::max(2, w / 8), std::max(3, h / 7)};
  SDL_Rect e2{(int)(sx + w * 0.62f) + ex, (int)(sy + h * 0.24f), std::max(2, w / 8), std::max(3, h / 7)};
  SDL_RenderFillRect(r, &e1); SDL_RenderFillRect(r, &e2);
  // feet (walk cycle)
  SDL_SetRenderDrawColor(r, body.r, body.g, body.b, 255);
  int fo = (p.anim / 3) % 2 ? 2 : 0;
  SDL_Rect f1{(int)sx + fo, (int)(sy + h - 3), w / 3, 3};
  SDL_Rect f2{(int)(sx + w * 0.6f) - fo, (int)(sy + h - 3), w / 3, 3};
  SDL_RenderFillRect(r, &f1); SDL_RenderFillRect(r, &f2);
}

SDL_Color tileColor(int c, int x, int y) {
  (void)x; (void)y;
  switch (c) {
    case MC_WAL: case MC_WAR: return {150,104,60,255};
    case MC_FLC: case MC_FLL: case MC_FLR: return {176,128,84,255};
    case MC_CEC: case MC_CEL: case MC_CER: return {150,104,60,255};
    case MC_BLK: return {70,70,86,255};
    case MC_BWL: case MC_BWC: case MC_BWR: case MC_BHU: case MC_BHC: case MC_BHD:
      return {196,152,90,255};
    case MC_BR1: case MC_BR2: case MC_BR3: case MC_BR4: case MC_BR5: case MC_BR:
      return {190,80,70,255};
    case MC_DLU: case MC_DLD: case MC_DRU: case MC_DRD: return {90,70,120,255};
    default: return {120,120,120,255};
  }
}

void render(SDL_Renderer* r, Game& g, const std::string& stageLabel) {
  const Stage& s = *g.st;
  // background: slow hue drift by stage hash (originals use textured BGs)
  unsigned hash = 0; for (char c : s.name) hash = hash * 31 + (unsigned char)c;
  SDL_Color sky{ (Uint8)(90 + hash % 60), (Uint8)(150 + hash % 40), (Uint8)(200 - hash % 50), 255 };
  SDL_SetRenderDrawColor(r, sky.r, sky.g, sky.b, 255);
  SDL_RenderClear(r);
  int chip = s.chip;
  int x0 = std::max(0, (int)std::floor(g.camX / chip)), x1 = std::min(s.w - 1, (int)std::ceil((g.camX + kWinW / s.scale) / chip));
  int y0 = std::max(0, (int)std::floor(g.camY / chip)), y1 = std::min(s.h - 1, (int)std::ceil((g.camY + kWinH / s.scale) / chip));
  for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
    int c = s.tile(x, y);
    if (!chipVisible(c)) continue;
    SDL_Color col = tileColor(c, x, y);
    SDL_SetRenderDrawColor(r, col.r, col.g, col.b, 255);
    float sx = W2SX(g, x * chip), sy = W2SY(g, y * chip), sc = s.scale;
    SDL_Rect rc{(int)sx, (int)sy, (int)(chip * sc) + 1, (int)(chip * sc) + 1};
    SDL_RenderFillRect(r, &rc);
    // top grass/light strip for floor-ish tiles, brick lines for MC_BR
    if (c == MC_FLC || c == MC_FLL || c == MC_FLR || c == MC_WAL || c == MC_WAR) {
      SDL_SetRenderDrawColor(r, 96, 176, 92, 255);
      SDL_Rect top{(int)sx, (int)sy, rc.w, std::max(2, (int)(5 * sc))};
      SDL_RenderFillRect(r, &top);
    }
    if (c >= MC_BR1 && c <= MC_BR) {
      SDL_SetRenderDrawColor(r, 120, 45, 40, 255);
      SDL_Rect ln{(int)sx, (int)(sy + chip * sc / 2), rc.w, 2};
      SDL_RenderFillRect(r, &ln);
    }
    if (c >= MC_BWL && c <= MC_BWR) {
      SDL_SetRenderDrawColor(r, 120, 84, 44, 255);
      SDL_Rect ln{(int)sx, (int)(sy + chip * sc / 2), rc.w, 2};
      SDL_RenderFillRect(r, &ln);
    }
  }
  auto rect = [&](float x, float y, float w, float h, SDL_Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255);
    SDL_Rect rc{(int)W2SX(g, x), (int)W2SY(g, y), (int)(w * s.scale), (int)(h * s.scale)};
    SDL_RenderFillRect(r, &rc);
  };
  // lifts (moving platforms)
  for (auto& pf : g.platforms) {
    bool dark = pf.cls == "DarknessWeightedLift";
    rect(pf.x, pf.top(), pf.w, pf.h, dark ? SDL_Color{110, 90, 150, 255} : SDL_Color{150, 155, 170, 255});
    rect(pf.x, pf.top(), pf.w, 4, {210, 215, 225, 255});
  }
  // bridges / blink blocks / gates
  for (auto& b : g.bridges) {
    if (!g.bridgeActive(b)) continue;
    float len = std::abs(b.arg(0, 8)) * chip, dir = b.arg(1, 1) < 0 ? -1.f : 1.f;
    float bx = dir > 0 ? b.x : b.x - len;
    rect(bx, b.y - 6, len, 12, {170, 120, 70, 255});
  }
  for (auto& b : g.blinkBlocks) if (g.blinkOn(b)) rect(b.x, b.y, chip, chip, {240, 180, 60, 255});
  for (auto& gt : g.gates) {
    if (!g.gateSolid(gt)) continue;
    float gw = gt.arg(0, 32), gh = gt.arg(1, 64);
    if (gw < 8) gw = 32;
    if (gh < 8) gh = 64;
    rect(gt.x, gt.y, gw, gh, {150, 150, 165, 255});
  }
  // boxes
  for (auto& b : g.boxes) {
    if (!b.alive) continue;
    SDL_Color c = b.cls == "PushBox" ? SDL_Color{205, 140, 70, 255}
                : b.cls == "FallBox" ? SDL_Color{160, 120, 90, 255} : SDL_Color{150, 150, 160, 255};
    rect(b.x, b.y, b.w, b.h, c);
    SDL_SetRenderDrawColor(r, 60, 40, 20, 255);
    SDL_Rect outline{(int)W2SX(g, b.x), (int)W2SY(g, b.y), (int)(b.w * s.scale), (int)(b.h * s.scale)};
    SDL_RenderDrawRect(r, &outline);
  }
  // switches
  for (auto& sw : g.switches) {
    bool on = std::find(g.pressedSwitches.begin(), g.pressedSwitches.end(), sw.id) != g.pressedSwitches.end();
    rect(sw.x, sw.y - (on ? 6 : 12), 32, on ? 6 : 12, on ? SDL_Color{90,220,110,255} : SDL_Color{220,90,90,255});
  }
  for (auto& w : g.stopWatches) {
    char vb[8]; std::snprintf(vb, sizeof vb, "%02d", (int)w.value);
    drawText(r, vb, (int)W2SX(g, w.def.x) - 12, (int)W2SY(g, w.def.y), 3,
             w.frozen ? SDL_Color{90,220,110,255} : SDL_Color{230,230,240,255});
  }
  // jump stands (springs), js.y = base/feet line
  for (auto& js : g.jumpStands) {
    rect(js.x, js.y - 10, 36, 10, {90, 90, 100, 255});
    rect(js.x + 4, js.y - 28, 28, 18, {235, 200, 60, 255});
  }
  // coins
  for (size_t i = 0; i < g.coins.size(); ++i) {
    if (g.coinTaken[i]) continue;
    auto& c = g.coins[i];
    float bob = std::sin((g.frame + (int)c.x) * 0.08f) * 3.f;
    float squish = std::abs(std::cos(g.frame * 0.06f)) * 0.7f + 0.3f;
    rect(c.x + 6 - 4 * squish, c.y + bob, 16 * squish, 22, {250, 215, 70, 255});
  }
  // enemies
  for (auto& e : g.enemies) {
    float ex = e.x + std::sin(g.frame * 0.02f + e.y) * 40.f, ey = e.y - 30;
    if (e.cls == "StepEnemy") ex = e.x + std::sin(g.frame * 0.015f + e.x * 0.01f) * 90.f;
    if (e.cls == "Ghost" || e.cls == "LiftGhost") ey += std::sin(g.frame * 0.05f + e.x) * 12.f;
    rect(ex, ey, 30, 30, e.cls == "Ghost" ? SDL_Color{230,230,245,255} : SDL_Color{120,60,170,255});
  }
  // thunder warning/strike
  for (auto& t : g.thunders) {
    if (g.frame % 150 > 135) rect(t.x - 4, t.y - 300, 8, 300, {255, 240, 120, 255});
    else if (g.frame % 150 > 120) rect(t.x - 2, t.y - 60, 4, 60, {255, 255, 200, 255});
  }
  // keys
  for (auto& k : g.keys) {
    if (g.hasKey) break;
    float bob = std::sin(g.frame * 0.07f + k.x) * 4.f;
    rect(k.x + 4, k.y + bob, 10, 18, {250, 215, 70, 255});
    rect(k.x + 12, k.y + 12 + bob, 10, 5, {250, 215, 70, 255});
    rect(k.x + 16, k.y + 17 + bob, 4, 8, {250, 215, 70, 255});
  }
  // goal door
  for (auto& a : s.actors) {
    if (a.cls != "Goal" && a.cls != "KeyGoal") continue;
    bool unlocked = g.hasKey || g.keys.empty();
    rect(a.x, a.y - 66, 44, 72, unlocked ? SDL_Color{120, 220, 140, 255} : SDL_Color{130, 130, 140, 255});
    rect(a.x + 8, a.y - 58, 28, 58, unlocked ? SDL_Color{70, 60, 50, 255} : SDL_Color{70, 70, 80, 255});
    if (!unlocked) rect(a.x + 17, a.y - 30, 10, 14, {250, 215, 70, 255});
  }
  // text actors
  for (auto& t : g.texts) {
    std::string txt = t.sargs.empty() ? std::string("TEXT") : t.sargs[0];
    int tw = textW(txt, 3);
    drawText(r, txt, (int)W2SX(g, t.x) - tw / 2, (int)W2SY(g, t.y), 3, {255,255,255,255});
  }
  // darkness stages: dim the view, cats are drawn lit afterwards
  if (s.darkness) {
    SDL_SetRenderDrawColor(r, 5, 5, 18, 72);
    SDL_Rect full{0, 0, kWinW, kWinH}; SDL_RenderFillRect(r, &full);
  }
  for (auto& d : g.darknessRects) {
    float dw = d.arg(0, 32), dh = d.arg(1, 32);
    SDL_Rect rc{(int)W2SX(g, d.x), (int)W2SY(g, d.y), (int)(dw * s.scale), (int)(dh * s.scale)};
    SDL_SetRenderDrawColor(r, 90, 100, 140, 255); SDL_RenderFillRect(r, &rc);
    SDL_Rect top{rc.x, rc.y, rc.w, 4};
    SDL_SetRenderDrawColor(r, 210, 220, 245, 255); SDL_RenderFillRect(r, &top);
  }
  // players
  for (auto& p : g.players) if (!p.enteredGoal) drawCat(r, p, g);
  // HUD
  char buf[128];
  std::snprintf(buf, sizeof buf, "%s  P%d  COIN %d  KEY %s  TIME %02d:%02d  DEATHS %d%s",
                stageLabel.c_str(), (int)g.players.size(), g.coinsGot,
                g.hasKey || g.keys.empty() ? "OK" : "--",
                g.frame / 3600, (g.frame / 60) % 60, g.deaths,
                g.stopWatches.empty() ? "" : (g.stopwatchOk ? "  WATCH OK" : "  WATCH --"));
  drawText(r, buf, 12, 10, 3, {255,255,255,255});
  if (g.stageClear) {
    SDL_SetRenderDrawColor(r, 0, 0, 0, 160);
    SDL_Rect dim{0, 0, kWinW, kWinH}; SDL_RenderFillRect(r, &dim);
    drawText(r, "CONGRATULATIONS!", kWinW / 2 - textW("CONGRATULATIONS!", 8) / 2, 300, 8, {255, 230, 90, 255});
    drawText(r, "COINS " + std::to_string(g.coinsGot), kWinW / 2 - textW("COINS 0", 4) / 2, 420, 4, {255,255,255,255});
  }
}

// -------------------------------------------------------------------- input
struct InputState {
  bool left[4] = {}, right[4] = {}, jump[4] = {};
  bool menuUp = false, menuDown = false, confirm = false, playersCycle = false;
  bool restart = false, menu = false, next = false, prev = false, mute = false;
};

InputState pollInput(SDL_GameController* pads[2]) {
  InputState in;
  const Uint8* ks = SDL_GetKeyboardState(nullptr);
  in.left[0] = ks[SDL_SCANCODE_A];  in.right[0] = ks[SDL_SCANCODE_D];
  in.jump[0] = ks[SDL_SCANCODE_W] || ks[SDL_SCANCODE_SPACE];
  in.left[1] = ks[SDL_SCANCODE_LEFT]; in.right[1] = ks[SDL_SCANCODE_RIGHT];
  in.jump[1] = ks[SDL_SCANCODE_UP];
  in.left[2] = ks[SDL_SCANCODE_J]; in.right[2] = ks[SDL_SCANCODE_L]; in.jump[2] = ks[SDL_SCANCODE_I];
  in.left[3] = ks[SDL_SCANCODE_KP_4]; in.right[3] = ks[SDL_SCANCODE_KP_6]; in.jump[3] = ks[SDL_SCANCODE_KP_8];
  in.menuUp = ks[SDL_SCANCODE_UP] || ks[SDL_SCANCODE_W];
  in.menuDown = ks[SDL_SCANCODE_DOWN] || ks[SDL_SCANCODE_S];
  in.confirm = ks[SDL_SCANCODE_RETURN] || ks[SDL_SCANCODE_SPACE] || ks[SDL_SCANCODE_KP_ENTER];
  in.playersCycle = ks[SDL_SCANCODE_TAB];
  in.restart = ks[SDL_SCANCODE_R];
  in.menu = ks[SDL_SCANCODE_ESCAPE];
  in.next = ks[SDL_SCANCODE_N];
  in.prev = ks[SDL_SCANCODE_P];
  in.mute = ks[SDL_SCANCODE_M];
  for (int i = 0; i < 2; ++i) {
    auto* pad = pads[i]; if (!pad) continue;
    if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX) < -8000) in.left[i] = true;
    if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX) > 8000) in.right[i] = true;
    if (in.jump[i] == false &&
        (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A) ||
         SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY) < -8000)) in.jump[i] = true;
  }
  return in;
}

// ---------------------------------------------------------------- pipelines
int selftest(const std::vector<Stage>& stages, const std::string& want,
             int players, int frames) {
  const Stage* found = nullptr;
  for (auto& s : stages) if (want.empty() || s.name == want || s.name.find(want) != std::string::npos) { found = &s; break; }
  if (!found) { std::fprintf(stderr, "selftest: stage not found: %s\n", want.c_str()); return 2; }
  Game g; g.load(*found, players);
  if (g.players.empty()) { std::fprintf(stderr, "selftest: %s has no Player actors\n", found->name.c_str()); return 3; }
  bool input[4][3] = {};
  float x0 = g.players[0].x, y0 = g.players[0].y;
  bool jumped = false, groundedSeen = false;
  for (int f = 0; f < frames; ++f) {
    for (int i = 0; i < 4; ++i) {               // every cat: run right + hop
      input[i][1] = true;
      input[i][2] = (f % 50) < 8;
    }
    if (g.players[0].vy < -5) jumped = true;
    if (g.players[0].grounded) groundedSeen = true;
    g.step(input, nullptr);
    if (g.stageClear) break;
  }
  auto& p = g.players[0];
  std::printf("selftest %s: players=%zu start=(%.0f,%.0f) end=(%.0f,%.0f) "
              "grounded=%d jumped=%d coins=%d deaths=%d clear=%d frames=%d\n",
              found->name.c_str(), g.players.size(), x0, y0, p.x, p.y,
              (int)groundedSeen, (int)jumped, g.coinsGot, g.deaths,
              (int)g.stageClear, g.frame);
  bool moved = std::abs(p.x - x0) > 20.f;
  return (moved && (groundedSeen || jumped || g.coinsGot > 0)) ? 0 : 1;
}

struct SaveData {
  int players = 2;
  std::map<std::string, int> bestCoins;
  std::map<std::string, bool> cleared;
};
// Save file lives in ./save/ relative to the working directory
// (run from the repo root, as `make run` does).
const char* kSavePath = "save/rebuild.sav";

SaveData loadSave() {
  SaveData s;
  std::ifstream in(kSavePath);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream iss(line);
    std::string key, val; iss >> key >> val;
    if (key == "players") s.players = std::max(1, std::min(4, std::atoi(val.c_str())));
    else if (key == "cleared") s.cleared[val] = true;
    else if (key == "coins") {
      std::string nm; int n = 0; iss >> nm >> n;
      if (!nm.empty()) s.bestCoins[nm] = n;
    }
  }
  return s;
}

void storeSave(const SaveData& s) {
  std::error_code ec;
  std::filesystem::create_directories("save", ec);
  std::ofstream out(kSavePath);
  if (!out) return;
  out << "players " << s.players << "\n";
  for (auto& kv : s.cleared) if (kv.second) out << "cleared " << kv.first << "\n";
  for (auto& kv : s.bestCoins) out << "coins " << kv.first << " " << kv.second << "\n";
}

int runGame(const std::vector<Stage>& stages) {
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) {
    std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1;
  }
  SDL_Window* win = SDL_CreateWindow("PICO PARK (rebuild)",
      SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, kWinW, kWinH, 0);
  if (!win) { std::fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
  SDL_Renderer* r = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (!r) r = SDL_CreateRenderer(win, -1, 0);
  if (!r) { std::fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
  Synth snd; snd.init();
  SDL_GameController* pads[2] = {nullptr, nullptr};
  for (int i = 0; i < 2; ++i) {
    for (int j = 0; j < SDL_NumJoysticks(); ++j) {
      auto* p = SDL_GameControllerOpen(j);
      if (p && !pads[0]) pads[0] = p; else if (p && !pads[1]) pads[1] = p;
      if (p) break;
    }
    if (pads[i]) break;
  }
  // playable = action stages that spawn at least one Player
  std::vector<const Stage*> playable;
  for (auto& s : stages) {
    if (s.type != 1) continue;
    bool hasP = false;
    for (auto& a : s.actors) if (a.cls == "Player") hasP = true;
    if (hasP) playable.push_back(&s);
  }
  if (playable.empty()) { std::fprintf(stderr, "no playable stages\n"); return 1; }

  SaveData save = loadSave();
  enum Mode { MENU, GAME } mode = MENU;
  int sel = 0, wantPlayers = save.players, stageIdx = 0;
  for (int i = 0; i < (int)playable.size(); ++i)
    if (!save.cleared[playable[i]->name]) { sel = i; break; }
  Game g; bool running = true, prevConfirm = false, prevCycle = false, prevUp = false, prevDown = false;
  bool clearRecorded = false;
  auto startStage = [&](int idx) {
    stageIdx = idx; g.load(*playable[idx], wantPlayers); mode = GAME;
    clearRecorded = false;
    save.players = wantPlayers;
    storeSave(save);
  };
  while (running) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) if (ev.type == SDL_QUIT) running = false;
    InputState in = pollInput(pads);
    if (mode == MENU) {
      if (in.menuDown && !prevDown) { sel = (sel + 1) % (int)playable.size(); snd.click(); }
      if (in.menuUp && !prevUp) { sel = (sel + (int)playable.size() - 1) % (int)playable.size(); snd.click(); }
      if (in.playersCycle && !prevCycle) { wantPlayers = wantPlayers % 4 + 1; snd.click(); }
      prevUp = in.menuUp; prevDown = in.menuDown; prevCycle = in.playersCycle;
      if (in.confirm && !prevConfirm) startStage(sel);
      prevConfirm = in.confirm;
      // menu render
      SDL_SetRenderDrawColor(r, 24, 28, 44, 255); SDL_RenderClear(r);
      drawText(r, "PICO PARK", kWinW / 2 - textW("PICO PARK", 10) / 2, 50, 10, {255, 230, 90, 255});
      drawText(r, "REBUILT FROM REVERSE ENGINEERING - REA + GHIDRA", 300, 170, 3, {160, 200, 255, 255});
      char buf[96];
      std::snprintf(buf, sizeof buf, "PLAYERS %d (TAB TO CHANGE)", wantPlayers);
      drawText(r, buf, kWinW / 2 - textW(buf, 4) / 2, 200, 4, {255,255,255,255});
      int per = 14;
      int page = sel / per;
      for (int i = page * per; i < std::min((page + 1) * per, (int)playable.size()); ++i) {
        std::string nm = playable[i]->name;
        SDL_Color c = i == sel ? SDL_Color{255, 230, 90, 255} : SDL_Color{200, 200, 210, 255};
        if (i == sel) drawText(r, ">", 300, 250 + (i - page * per) * 30, 4, c);
        if (save.cleared[nm]) nm += " *";
        drawText(r, nm, 340, 250 + (i - page * per) * 30, 4, c);
      }
      drawText(r, "UP/DOWN SELECT  ENTER START  ESC QUIT", 320, 680, 3, {170,170,180,255});
      SDL_RenderPresent(r);
      SDL_Delay(16);
      continue;
    }
    // GAME
    if (in.mute) { snd.muted = !snd.muted; }
    if (in.menu) mode = MENU;
    else if (in.restart) g.load(*playable[stageIdx], wantPlayers);
    else if (in.next) startStage((stageIdx + 1) % (int)playable.size());
    else if (in.prev) startStage((stageIdx + (int)playable.size() - 1) % (int)playable.size());
    else {
      bool input[4][3] = {};
      for (int i = 0; i < 4 && i < (int)g.players.size(); ++i) {
        input[i][0] = in.left[i]; input[i][1] = in.right[i]; input[i][2] = in.jump[i];
      }
      g.step(input, &snd);
      if (g.stageClear && !clearRecorded) {
        clearRecorded = true;
        save.cleared[playable[stageIdx]->name] = true;
        save.bestCoins[playable[stageIdx]->name] =
            std::max(save.bestCoins[playable[stageIdx]->name], g.coinsGot);
        storeSave(save);
      }
      if (g.stageClear && g.clearTimer > 150)
        startStage((stageIdx + 1) % (int)playable.size());
    }
    render(r, g, playable[stageIdx]->name);
    SDL_RenderPresent(r);
  }
  SDL_Quit();
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::string path = siblingPath(argc > 0 ? argv[0] : "", "data/stages.txt");
  std::vector<Stage> stages = loadStages(path);
  if (stages.empty()) return 1;
  std::printf("loaded %zu stages from %s\n", stages.size(), path.c_str());
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--list") {
      for (auto& s : stages) std::printf("%s type=%d %dx%d chip=%d scale=%g actors=%zu\n",
          s.name.c_str(), s.type, s.w, s.h, s.chip, s.scale, s.actors.size());
      return 0;
    }
    if (a == "--shot") {
      // Render one stage to a BMP for visual inspection (headless-friendly).
      std::string want = i + 1 < argc ? argv[++i] : "stage_jump01";
      std::string out = i + 1 < argc ? argv[++i] : "shot.bmp";
      const Stage* found = nullptr;
      for (auto& s : stages) if (s.name == want) found = &s;
      if (!found) { std::fprintf(stderr, "shot: stage not found %s\n", want.c_str()); return 2; }
      SDL_Init(SDL_INIT_VIDEO);
      SDL_Window* win = SDL_CreateWindow("shot", 0, 0, kWinW, kWinH, SDL_WINDOW_HIDDEN);
      SDL_Renderer* r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
      Game g; g.load(*found, 2);
      bool input[4][3] = {}; input[0][1] = true;
      int shotFrames = 90;
      if (const char* sf = std::getenv("SHOT_FRAMES")) shotFrames = std::atoi(sf);
      for (int f = 0; f < shotFrames; ++f) { input[0][2] = (f % 50) < 8; g.step(input, nullptr); }
      std::fprintf(stderr, "shotdbg cam=%.0f,%.0f players:", g.camX, g.camY);
      for (auto& pl : g.players) std::fprintf(stderr, " (%.0f,%.0f)", pl.x, pl.y);
      std::fprintf(stderr, " hasKey=%d keys:", (int)g.hasKey);
      for (auto& k : g.keys) std::fprintf(stderr, " (%.0f,%.0f)", k.x, k.y);
      std::fprintf(stderr, " coins(first5):");
      for (size_t ci = 0; ci < g.coins.size() && ci < 5; ++ci) std::fprintf(stderr, " (%.0f,%.0f)", g.coins[ci].x, g.coins[ci].y);
      std::fprintf(stderr, "\n");
      render(r, g, found->name);
      SDL_RenderPresent(r);
      SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, kWinW, kWinH, 32, SDL_PIXELFORMAT_ARGB8888);
      int rc = -1;
      if (surf) {
        rc = SDL_RenderReadPixels(r, nullptr, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch);
        if (!rc) rc = SDL_SaveBMP(surf, out.c_str());
        SDL_FreeSurface(surf);
      }
      std::printf("shot %s -> %s (%s)\n", want.c_str(), out.c_str(), rc ? SDL_GetError() : "ok");
      SDL_Quit();
      return rc ? 1 : 0;
    }
    if (a == "--selftest") {
      std::string want = i + 1 < argc ? argv[++i] : "";
      int players = i + 1 < argc ? std::atoi(argv[i + 1]) : 2;
      if (i + 1 < argc && players >= 1 && players <= 8) ++i;
      int frames = i + 1 < argc ? std::atoi(argv[i + 1]) : 600;
      if (i + 1 < argc) ++i;
      return selftest(stages, want, players, frames);
    }
  }
  return runGame(stages);
}
