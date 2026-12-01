// Modern.hpp - "Modern Experience(tm)": a satire of modern gaming, layered over the game.
//
//  * achievements for every mundane action, a battle pass, a fake launcher / cookie banner /
//    day-one patch, tutorials for everything, loot boxes and "revive" offers (all fake)
//  * all HUD text and overlay text in a smooth HD font (Poppins), drawn at window resolution
//  * "shading everywhere": drop shadows, bloom and a vignette
//  * fake "FrameGen" that only adds ghosting to everything
//
// Nothing here changes game logic; it only reads the game's RAM, the keyboard, and paints on top.
// Needs STB_TRUETYPE_IMPLEMENTATION to be defined in exactly one .cpp before including this.
#ifndef SMB_MODERN_HPP
#define SMB_MODERN_HPP

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "stb_truetype.h"
#include "FontData.hpp"
#include "Sfx.hpp"


#ifdef MODERN_PROF
#include <chrono>
static double gProf[16]; static std::chrono::steady_clock::time_point gProfT;
#define PLAP(i) { auto t_ = std::chrono::steady_clock::now(); gProf[i] += std::chrono::duration<double, std::milli>(t_ - gProfT).count(); gProfT = t_; }
#define PSTART() { gProfT = std::chrono::steady_clock::now(); }
#else
#define PLAP(i)
#define PSTART()
#endif

/** A tiny pool of worker threads for splitting per-pixel work into bands. The calling thread works too. */
struct WorkPool
{
    std::vector<std::thread> th;
    std::mutex m;
    std::condition_variable cv, cvd;
    std::atomic<const std::function<void(int)>*> job{ nullptr };
    std::atomic<int> total{ 0 }, next{ 0 }, done{ 0 };
    unsigned gen = 0;
    bool stop = false;

    WorkPool()
    {
        const unsigned hw = std::thread::hardware_concurrency();
        const int n = hw >= 6 ? 3 : (hw >= 3 ? 2 : (hw == 2 ? 1 : 0));
        for (int i = 0; i < n; i++) th.emplace_back([this] { worker(); });
    }
    void worker()
    {
        unsigned seen = 0;
        for (;;)
        {
            { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return stop || gen != seen; }); if (stop) return; seen = gen; }
            drain();
        }
    }
    void drain()
    {
        for (;;)
        {
            const int i = next.fetch_add(1);
            const int t = total.load();
            if (i >= t) break;
            (*job.load())(i);
            if (done.fetch_add(1) + 1 == t) { std::lock_guard<std::mutex> l(m); cvd.notify_all(); }
        }
    }
    void run(int tasks, const std::function<void(int)>& f)
    {
        if (th.empty() || tasks < 2) { for (int i = 0; i < tasks; i++) f(i); return; }
        {
            std::lock_guard<std::mutex> l(m);
            job.store(&f); total.store(tasks); done.store(0); next.store(0); gen++;
        }
        cv.notify_all();
        drain();
        std::unique_lock<std::mutex> l(m);
        cvd.wait(l, [&] { return done.load() >= total.load(); });
    }
};
static inline WorkPool& workPool() { static WorkPool* p = new WorkPool(); return *p; }
/** Runs f(from, to) over bands of `chunk` rows (or items) covering 0..total. */
template <class F> static inline void parRange(int total, int chunk, const F& f)
{
    const int tasks = (total + chunk - 1) / chunk;
    const std::function<void(int)> job = [&](int t) { f(t * chunk, std::min(total, (t + 1) * chunk)); };
    workPool().run(tasks, job);
}
namespace modern
{

typedef uint32_t u32;

//---------------------------------------------------------------------
// Canvas: straight-alpha ARGB drawing surface at window resolution
//---------------------------------------------------------------------
struct Canvas
{
    int w = 0, h = 0;
    std::vector<u32> px;

    void resize(int W, int H)
    {
        if (W != w || H != h)
        {
            w = W;
            h = H;
            px.assign((size_t)W * (size_t)H, 0u);
        }
    }
    void clear() { std::fill(px.begin(), px.end(), 0u); }

    static inline u32 over(u32 d, u32 s)
    {
        u32 sa = s >> 24;
        if (sa == 0) return d;
        u32 da = d >> 24;
        if (sa == 255 || da == 0) return s;
        u32 oa = sa + da * (255 - sa) / 255;
        u32 r = 0;
        for (int sh = 0; sh <= 16; sh += 8)
        {
            u32 sc = (s >> sh) & 255, dc = (d >> sh) & 255;
            u32 c = (sc * sa * 255 + dc * da * (255 - sa)) / (oa * 255);
            r |= (c > 255 ? 255 : c) << sh;
        }
        return (oa << 24) | r;
    }
    inline void blendPx(int x, int y, u32 c)
    {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        u32& d = px[(size_t)y * w + x];
        d = over(d, c);
    }
    void fillRect(int x0, int y0, int x1, int y1, u32 c)
    {
        x0 = std::max(x0, 0); y0 = std::max(y0, 0);
        x1 = std::min(x1, w); y1 = std::min(y1, h);
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++)
            {
                u32& d = px[(size_t)y * w + x];
                d = over(d, c);
            }
    }
    void fillRoundRect(int x0, int y0, int x1, int y1, int r, u32 c)
    {
        r = std::max(0, std::min(r, std::min((x1 - x0) / 2, (y1 - y0) / 2)));
        for (int y = std::max(y0, 0); y < std::min(y1, h); y++)
            for (int x = std::max(x0, 0); x < std::min(x1, w); x++)
            {
                int dx = 0, dy = 0;
                if (x < x0 + r) dx = x0 + r - x - 1; else if (x >= x1 - r) dx = x - (x1 - r);
                if (y < y0 + r) dy = y0 + r - y - 1; else if (y >= y1 - r) dy = y - (y1 - r);
                if ((x < x0 + r || x >= x1 - r) && (y < y0 + r || y >= y1 - r) && dx * dx + dy * dy > r * r) continue;
                u32& d = px[(size_t)y * w + x];
                d = over(d, c);
            }
    }
    void fillCircle(int cx, int cy, int r, u32 c)
    {
        for (int y = cy - r; y <= cy + r; y++)
            for (int x = cx - r; x <= cx + r; x++)
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) blendPx(x, y, c);
    }
};

static inline u32 argb(int a, int r, int g, int b) { return ((u32)a << 24) | ((u32)r << 16) | ((u32)g << 8) | (u32)b; }
static inline u32 withAlpha(u32 c, int a) { return (c & 0x00FFFFFFu) | ((u32)std::max(0, std::min(255, a)) << 24); }

//---------------------------------------------------------------------
// HD font
//---------------------------------------------------------------------
class HDFont
{
public:
    bool init()
    {
        ok = stbtt_InitFont(&bold, kFontBold, 0) && stbtt_InitFont(&med, kFontMedium, 0);
        return ok;
    }

    float measure(const std::string& s, float px, bool b)
    {
        float x = 0;
        size_t i = 0;
        while (i < s.size())
        {
            int cp = next(s, i);
            x += glyph(b, cp, (int)std::lround(px)).adv;
        }
        return x;
    }

    /** y is the baseline. */
    void draw(Canvas& c, float x, float y, const std::string& s, float px, u32 color, bool b, bool shadow = false)
    {
        if (!ok) return;
        if (shadow)
        {
            float o = std::max(1.0f, px / 10.0f);
            draw(c, x + o, y + o, s, px, argb(((color >> 24) * 150) / 255, 0, 0, 0), b, false);
        }
        int ipx = (int)std::lround(px);
        float pen = x;
        size_t i = 0;
        const int ca = (int)(color >> 24);
        while (i < s.size())
        {
            int cp = next(s, i);
            const Glyph& g = glyph(b, cp, ipx);
            int gx = (int)std::lround(pen) + g.xoff, gy = (int)std::lround(y) + g.yoff;
            for (int yy = 0; yy < g.h; yy++)
                for (int xx = 0; xx < g.w; xx++)
                {
                    int a = g.bmp[(size_t)yy * g.w + xx];
                    if (a) c.blendPx(gx + xx, gy + yy, (color & 0x00FFFFFFu) | ((u32)(a * ca / 255) << 24));
                }
            pen += g.adv;
        }
    }

private:
    struct Glyph { int w = 0, h = 0, xoff = 0, yoff = 0; float adv = 0; std::vector<uint8_t> bmp; };
    stbtt_fontinfo bold, med;
    bool ok = false;
    std::unordered_map<uint64_t, Glyph> cache;

    static int next(const std::string& s, size_t& i)
    {
        unsigned char c = (unsigned char)s[i++];
        if (c < 0x80) return c;
        int n = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : 1;
        int cp = c & (0x3F >> n);
        while (n-- > 0 && i < s.size()) cp = (cp << 6) | ((unsigned char)s[i++] & 0x3F);
        return cp;
    }

    const Glyph& glyph(bool b, int cp, int px)
    {
        uint64_t key = ((uint64_t)(b ? 1 : 0) << 40) | ((uint64_t)px << 32) | (uint64_t)(uint32_t)cp;
        auto it = cache.find(key);
        if (it != cache.end()) return it->second;
        Glyph g;
        stbtt_fontinfo* f = b ? &bold : &med;
        float scale = stbtt_ScaleForPixelHeight(f, (float)std::max(px, 1));
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(f, cp, &adv, &lsb);
        g.adv = adv * scale;
        int w = 0, h = 0, xo = 0, yo = 0;
        unsigned char* bmp = stbtt_GetCodepointBitmap(f, 0, scale, cp, &w, &h, &xo, &yo);
        if (bmp != nullptr)
        {
            g.w = w; g.h = h; g.xoff = xo; g.yoff = yo;
            g.bmp.assign(bmp, bmp + (size_t)w * h);
            stbtt_FreeBitmap(bmp, nullptr);
        }
        return cache.emplace(key, std::move(g)).first->second;
    }
};

//---------------------------------------------------------------------
// Achievements, tutorials, modals
//---------------------------------------------------------------------
enum Ach
{
    A_BOOT, A_START, A_STEP, A_MOON, A_JUMP, A_CARDIO, A_RUN, A_DUCK, A_IDLE, A_PAUSE, A_COIN, A_CAPITAL,
    A_LOOT, A_BIG, A_STOMP, A_DEATH, A_SKILL, A_TIME, A_LEVEL, A_SETTINGS, A_FULLSCREEN, A_HUNTER,
    A_TUTORIAL, A_WHALE, A_BONK, A_BRICK, A_FIRE, A_COMBO, A_LAG, A_REVIVE, A_JACKPOT, A_STAR, A_TEXTURE, A_BUG, A_AD, A_FASHION, A_TOS, A_RATED,
    A_C25, A_C50, A_C100, A_C250, A_C500, A_C1000,
    A_ENTER0,                      // 32 "entered level" achievements (world*4 + level)
    A_FINISH0 = A_ENTER0 + 32,     // 32 "completed level" achievements
    A_KILL0 = A_FINISH0 + 32,      // 11 enemy types x 6 tiers (1, 5, 10, 25, 50, 100)
    A_COUNT = A_KILL0 + 66
};
static const int KILL_TIERS[6] = { 1, 5, 10, 25, 50, 100 };
enum KillType { KT_GOOMBA, KT_KOOPA, KT_PARA, KT_BUZZY, KT_SPINY, KT_HAMMER, KT_LAKITU, KT_PIRANHA, KT_BULLET, KT_CHEEP, KT_BLOOPER, KT_COUNT };
static int killTypeOf(int id)
{
    switch (id)
    {
    case 6: return KT_GOOMBA; case 0: case 3: return KT_KOOPA; case 0x0e: case 0x0f: case 0x10: return KT_PARA; case 2: return KT_BUZZY;
    case 0x12: return KT_SPINY; case 5: return KT_HAMMER; case 0x11: return KT_LAKITU; case 0x0d: return KT_PIRANHA; case 8: case 0x33: return KT_BULLET;
    case 0x0a: case 0x0b: case 0x14: return KT_CHEEP; case 7: return KT_BLOOPER; default: return -1;
    }
}

static const int COIN_MILESTONES[6] = { 25, 50, 100, 250, 500, 1000 };

struct AchInfo { const char* title; const char* desc; int xp; };

static const AchInfo ACH_BASE[A_C25] = {
    { "Hello, World",          "Launched the game. Bold move.", 5 },
    { "Press Start",           "Pressed Start. Your journey begins.", 10 },
    { "First Steps",           "Moved to the right. Groundbreaking.", 10 },
    { "Moonwalker",            "Moved to the left. Why, though?", 10 },
    { "Gravity Enthusiast",    "Pressed jump for the first time.", 10 },
    { "Cardio Day",            "Jumped 25 times. Hydrate.", 15 },
    { "Speed Demon",           "Held B while moving. Fast!", 10 },
    { "Low Profile",           "Pressed Down. Respectfully.", 10 },
    { "Idle Legend",           "Did absolutely nothing for 5 seconds.", 10 },
    { "Break Time",            "Paused the game. Self-care matters.", 10 },
    { "Shiny Object",          "Collected your first coin.", 10 },
    { "Capitalism",            "Collected 10 coins.", 15 },
    { "Gambler",               "Opened a loot box.", 15 },
    { "Big Mood",              "Became bigger. Growth mindset.", 15 },
    { "Stomp Specialist",      "Defeated an enemy by jumping on it.", 15 },
    { "Learning Experience",   "Died for the first time.", 10 },
    { "Skill Issue",           "Died 3 times.", 15 },
    { "Procrastinator",        "Under 100 seconds left on the clock.", 15 },
    { "Level Complete",        "Finished a level. Only 0.01% of the game.", 25 },
    { "Settings? In MY Game?", "Opened the settings menu.", 10 },
    { "Immersion",             "Toggled fullscreen.", 10 },
    { "Achievement Hunter",    "Earned 5 achievements. Addicting, huh?", 20 },
    { "Tutorial Fatigue",      "Dismissed 5 tutorials.", 20 },
    { "Whale",                 "Considered a microtransaction.", 20 },
    { "Bonk",                  "Hit a block with your head.", 10 },
    { "Wrecking Ball",         "Smashed a brick.", 15 },
    { "Pyromaniac",            "Threw a fireball.", 15 },
    { "Combo Breaker",         "Stomped 3 enemies in a row.", 25 },
    { "Slideshow",             "Survived an FPS drop. It wasn't you.", 15 },
    { "Second Wind",           "Revived with your own coins.", 25 },
    { "Jackpot",               "Got a rare item from a loot box.", 25 },
    { "Rainbow Road",          "Became invincible. Briefly.", 20 },
    { "Missing Texture",       "Spotted an enemy that forgot its texture. Intentional.", 15 },
    { "Works On My Machine",   "Witnessed a bug. It is a feature.", 15 },
    { "Ad Enjoyer",            "Sat through a sponsored message.", 10 },
    { "Fashion Victim",        "Bought a skin nobody can see.", 15 },
    { "I Have Read And Agree", "Accepted the Terms without reading them.", 10 },
    { "Five Stars",            "Rated a game you were asked to rate.", 15 },
};

struct AchInfoS { std::string title, desc; int xp; };

/** All achievements: the hand-written ones, coin milestones and one pair per level. */
static const std::vector<AchInfoS>& achTable()
{
    static std::vector<AchInfoS> t;
    if (!t.empty()) return t;
    for (int i = 0; i < A_C25; i++) t.push_back({ ACH_BASE[i].title, ACH_BASE[i].desc, ACH_BASE[i].xp });
    static const char* const cT[6] = { "Side Hustle", "Startup Founder", "Hoarder", "Offshore Account", "Too Big To Fail", "Please Go Outside" };
    static const char* const cD[6] = { "Collected 25 coins. Passive income!", "Collected 50 coins. Seed round closed.",
                                       "Collected 100 coins. That is a lot of coins.", "Collected 250 coins. Tax season is coming.",
                                       "Collected 500 coins. The economy noticed.", "Collected 1000 coins. Touch grass." };
    for (int i = 0; i < 6; i++) t.push_back({ cT[i], cD[i], 15 + i * 5 });
    static const char* const eT[32] = {
        "Grassy Beginnings", "Below the Surface", "Treetop Trail", "Koopa Keep", "Second Verse", "Deep Blue", "Bridge Over Trouble", "Stronghold Two",
        "Rolling Hills", "Canopy Walk", "Over the Gap", "The Cold Fort", "Hammer Time", "Cavern Crawl", "Sky Steps", "Dungeon Four",
        "Windy Meadow", "Sunken Halls", "High Wire", "Lava Lair", "Long Road East", "Tunnel Vision", "Cloud Climber", "Castle Quintet",
        "Pipe Maze", "Flooded Depths", "Treetop Gauntlet", "Bowser's Backyard", "Last Meadow", "The Final Dive", "Bridge to Nowhere", "The Last Castle" };
    static const char* const fT[32] = {
        "Course Cleared", "Back Above Ground", "Reached the Treetops", "Keep Conquered", "Verse Two Done", "Surfaced", "Crossed the Bridge", "Second Stronghold Down",
        "Hills Behind You", "Canopy Cleared", "Gap Crossed", "Frozen Fort Fallen", "Hammers Dodged", "Out of the Dark", "Sky High", "Fourth Dungeon Down",
        "Wind Tamed", "Hall Drained", "Wire Walked", "Lava Survived", "Road Completed", "Light at the End", "Cloud Nine", "Fifth Castle Fallen",
        "Maze Solved", "Came Up for Air", "Gauntlet Run", "Backyard Cleared", "Meadow Mastered", "Resurfaced", "Bridge Burned", "Castle Complete" };
    static const char* const eV[6] = { "The loading screen was the hardest part.", "Bold of you to start this level.", "A brave new rectangle awaits.",
                                       "Left the safety of the previous level.", "Tutorial not included. (It is.)", "Entered the unknown. It is mostly pixels." };
    static const char* const fV[6] = { "That is one less level to go.", "Took a while, but you did it.", "Flagpole acquired.", "Nothing to see here. Move along.",
                                       "Another level, another timer.", "Your plumbing license is safe." };
    for (int i = 0; i < 32; i++)
    {
        char a[64], b[96];
        snprintf(a, sizeof a, "%d-%d: %s", i / 4 + 1, i % 4 + 1, eT[i]);
        snprintf(b, sizeof b, "%s", (i % 4 == 3) ? "Entered the castle. No refunds." : eV[(i * 5 + i / 4) % 6]);
        t.push_back({ a, b, 5 });
    }
    for (int i = 0; i < 32; i++)
    {
        char a[64], b[96];
        snprintf(a, sizeof a, "%d-%d: %s", i / 4 + 1, i % 4 + 1, fT[i]);
        snprintf(b, sizeof b, "%s", fV[(i * 7 + i / 4) % 6]);
        t.push_back({ a, b, 20 });
    }
    static const char* const kn[KT_COUNT] = { "Goomba", "Koopa", "Paratroopa", "Buzzy Beetle", "Spiny", "Hammer Bro", "Lakitu", "Piranha Plant", "Bullet Bill", "Cheep Cheep", "Blooper" };
    static const char* const kp[KT_COUNT] = { "Goombas", "Koopas", "Paratroopas", "Buzzy Beetles", "Spinies", "Hammer Bros.", "Lakitus", "Piranha Plants", "Bullet Bills", "Cheep Cheeps", "Bloopers" };
    static const char* const tn[6] = { "Rookie", "Hunter", "Slayer", "Menace", "Nemesis", "Terminator" };
    for (int ty = 0; ty < KT_COUNT; ty++)
        for (int k = 0; k < 6; k++)
        {
            char a[64], b[96];
            snprintf(a, sizeof a, "%s %s", kn[ty], tn[k]);
            if (k == 0) snprintf(b, sizeof b, "Defeated your first %s.", kn[ty]);
            else snprintf(b, sizeof b, "Defeated %d %s.", KILL_TIERS[k], kp[ty]);
            t.push_back({ a, b, 10 + k * 5 });
        }
    return t;
}

enum ModalId
{
    M_INFO, M_TUT, M_LAUNCHER, M_SIGNIN, M_SIGNIN_FAIL, M_COOKIE, M_COOKIE_MANAGE, M_COOKIE_REJECT, M_PATCH,
    M_REVIVE, M_BUY, M_BUY_FAIL, M_LOOT, M_LOOT_RESULT, M_IDLE, M_LOOT_ROLL, M_SLEEP, M_CRASH,
    M_AD, M_PLUS, M_WORLD9, M_TOS, M_PASS, M_SKIN, M_SURVEY, M_RATE, M_WELLNESS, M_CLOUD, M_DAILY, M_MATCH, M_SKIP, M_HSKIP, M_SHARE
};

enum CmdType { CMD_COIN, CMD_POWER, CMD_STAR, CMD_LIFE, CMD_REVIVE, CMD_SHRINK, CMD_BRICK };
struct Cmd { int type; int n; };

struct Input
{
    bool right = false, left = false, down = false, up = false, a = false, b = false, start = false;
    uint8_t snd[5] = { 0, 0, 0, 0, 0 };   // the game's sound queue writes: $FB..$FF
};

struct Modal
{
    int id = M_INFO;
    std::string title;
    std::vector<std::string> lines;
    std::vector<std::string> buttons;
    std::vector<bool> faint;         // low-contrast button (dark pattern)
    int minFrames = 30;              // buttons are disabled for this long
    int progressFrames = 0;          // > 0: progress modal, closes by itself, cannot be skipped
    int age = 0;
    int sel = 0;
    bool reminded = false;
    u32 accent = 0;                  // 0 = default blue
    int page = 0;
    int countdown = 0;               // > 0: counts down to a follow-up (idle -> sleep)
    int icon = -1;                   // loot icon (see Icon)
    int iconCount = 1;
    std::string footer;
    bool mic = false;                // a "voice chat" box sits on the ad's close button
};

/** Values read from the game each frame. */
struct Hud
{
    bool visible = false;
    bool showTime = false;
    int score = 0, coins = 0, world = 1, level = 1, time = 0;
};

struct Tut { const char* key; const char* title; std::vector<const char*> lines; };

static const std::vector<Tut>& tutorials()
{
    static const std::vector<Tut> t = {
        { "hud", "Tutorial: The HUD", { "The top of the screen shows your score, coins, current world and time." } },
        { "move", "Tutorial: Movement", { "Press Left or Right to move." } },
        { "jump", "Tutorial: Jumping", { "Press A to jump.", "Hold the button longer to jump higher." } },
        { "run", "Tutorial: Running", { "Hold B while moving to run." } },
        { "duck", "Tutorial: Crouching", { "Press Down to crouch." } },
        { "coin", "Tutorial: Coins", { "Collect coins to raise your score.", "Collect 100 coins for an extra life." } },
        { "stomp", "Tutorial: Stomping", { "Jump on enemies to defeat them." } },
        { "power", "Tutorial: Power-Ups", { "Mushrooms make Mario bigger.", "Big Mario can take one extra hit." } },
        { "death", "Tutorial: Lives", { "You lost a life.", "Lose all of your lives and the game is over." } },
        { "time", "Tutorial: The Clock", { "Time is running low.", "Reach the flagpole before the timer hits zero." } },
        { "bump", "Tutorial: Blocks", { "Hit blocks from below to reveal what is inside." } },
        { "brick", "Tutorial: Bricks", { "Big Mario can break bricks.", "Small Mario can only bump them." } },
        { "item", "Tutorial: Mystery Blocks", { "Mystery blocks contain items.", "Hit one from below to open it." } },
        { "smack", "Tutorial: Shells", { "A moving shell defeats enemies.", "It can also hurt you." } },
        { "vine", "Tutorial: Vines", { "Climb the vine to reach hidden areas." } },
        { "fire", "Tutorial: Fire Power", { "Fire Mario can throw fireballs with B." } },
        { "oneup", "Tutorial: 1-UP", { "You earned an extra life." } },
        { "star", "Tutorial: Starman", { "Starman makes you invincible for a short time.", "Touch enemies to defeat them." } },
        { "flag", "Tutorial: The Flagpole", { "You reached the end of the level.", "Grab the pole higher for more points." } },
        { "hurt", "Tutorial: Taking Damage", { "Taking damage shrinks you.", "Small Mario loses a life when hit." } },
        { "goomba", "Tutorial: Goombas", { "Goombas walk back and forth.", "Jump on them to defeat them." } },
        { "koopa", "Tutorial: Koopa Troopas", { "Stomp a Koopa Troopa and it retreats into its shell.", "Kick the shell to launch it." } },
        { "redkoopa", "Tutorial: Red Koopas", { "Red Koopas turn around at ledges." } },
        { "buzzy", "Tutorial: Buzzy Beetles", { "Buzzy Beetles are immune to fireballs.", "Jump on them instead." } },
        { "spiny", "Tutorial: Spinies", { "Spinies cannot be stomped.", "Avoid them or use a fireball." } },
        { "lakitu", "Tutorial: Lakitu", { "Lakitu throws Spinies from the clouds.", "Defeat it to stop them." } },
        { "piranha", "Tutorial: Piranha Plants", { "Piranha Plants come out of pipes.", "Time your jump." } },
        { "bullet", "Tutorial: Bullet Bills", { "Bullet Bills are fired from cannons.", "Jump over them or stomp them." } },
        { "para", "Tutorial: Paratroopas", { "Paratroopas fly until they are stomped." } },
        { "cheep", "Tutorial: Cheep Cheeps", { "Cheep Cheeps swim and jump out of the water." } },
        { "podoboo", "Tutorial: Podoboos", { "Podoboos leap out of lava." } },
        { "bloober", "Tutorial: Bloopers", { "Bloopers chase you underwater." } },
        { "hammer", "Tutorial: Hammer Bros.", { "Hammer Bros. throw hammers.", "Stomp them or use fireballs." } },
        { "bowser", "Tutorial: Bowser", { "Bowser breathes fire.", "Reach the axe to defeat him." } },
        { "flame", "Tutorial: Fire Breath", { "Avoid the flames." } },
        { "firebar", "Tutorial: Fire Bars", { "Fire bars rotate around a block.", "Time your jump." } },
        { "spring", "Tutorial: Springboards", { "Jump on a springboard to jump higher." } },
    };
    return t;
}

struct Box { int ulx, uly, lrx, lry; };
static inline uint32_t hsh(int x, int y)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
static inline float vnoise(float x, float y)
{
    const int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    const float a = (hsh(xi, yi) & 1023) / 1023.0f, b2 = (hsh(xi + 1, yi) & 1023) / 1023.0f;
    const float c = (hsh(xi, yi + 1) & 1023) / 1023.0f, d = (hsh(xi + 1, yi + 1) & 1023) / 1023.0f;
    return (a + (b2 - a) * fx) + ((c + (d - c) * fx) - (a + (b2 - a) * fx)) * fy;
}

class Modern
{
public:
    std::string nativeTitle, nativeText; bool nativePending = false;
    bool takeNativeCrash(std::string& t, std::string& m) { if (!nativePending) return false; nativePending = false; t = nativeTitle; m = nativeText; return true; }
    bool popups = true;          // F3 turns off all pop-up windows (toasts and effects stay)
    bool guides = true;          // F4: objective trail and enemy / power-up arrows
    std::function<void(int, int)> pokeFn;   // lets random "bugs" write to the game (set by the frontend)
    void setGoal(int col, int kind) { goalCol = col; goalKind = kind; }
    void triggerBug() { forceBug = true; }
    bool controlsInverted() const { return invertLeft > 0; }
    Hud hud;
    int xp = 0; double xpShow = 0;

    bool init() { return font.init(); }
    void setSeed(uint32_t s) { rng = s ? s : 0x9E3779B9u; }

    bool modalActive() const { return popups && !modals.empty(); }
    bool launcherActive() const { return modalActive() && modals.front().id == M_LAUNCHER; }

    /** Sound effects requested since the last call (bit mask of sfx::SFX_*). */
    int takeSfx() { int m = sfxMask; sfxMask = 0; return m; }
    /** Things the frontend must do to the game (rewards, revive). */
    std::vector<Cmd> takeCommands() { std::vector<Cmd> c; c.swap(cmds); return c; }
    bool snapshotDue() { bool d = snapDue; snapDue = false; return d; }
    bool clearSnapshots() { bool d = snapClear; snapClear = false; return d; }
    int playFrameCount() const { return playFrames; }
    int deathCoinCount() const { return deathCoins; }

    /** Everything that should appear at the start of a session. */
    void startSequence()
    {
        modals.clear();
        Modal l; l.id = M_LAUNCHER; l.title = "MARIO ONLINE\xE2\x84\xA2 LAUNCHER"; l.progressFrames = 270; l.minFrames = 0;
        modals.push_back(l);
        Modal s; s.id = M_SIGNIN; s.title = "Sign in to MarioID";
        s.lines = { "Sign in to sync your progress and unlock online features." };
        s.buttons = { "Sign In", "Continue as Guest" }; s.faint = { false, true }; s.minFrames = 45;
        modals.push_back(s);
        Modal c; c.id = M_COOKIE; c.title = "We value your privacy";
        c.lines = { "We and our partners store and access information on your device to personalize content, measure performance and improve our services." };
        c.buttons = { "Accept All", "Manage Preferences", "Reject" }; c.faint = { false, false, true }; c.minFrames = 75;
        modals.push_back(c);
        Modal p; p.id = M_PATCH; p.title = "Update 1.0.1";
        p.lines = { "Release notes:", "- Improved stability and performance", "- Fixed an audio synchronization issue", "- Updated online services and security" };
        p.progressFrames = 150; p.minFrames = 0;
        modals.push_back(p);
        unlock(A_BOOT);
    }

    void disablePopups() { popups = false; modals.clear(); reminders.clear(); }
    void resetAll()
    {
        modals.clear(); reminders.clear(); popQueue.clear(); popActive = false; confetti.clear();
        ghostValid = false; banner.life = 0; wasted = false; lagFrames = 0; hitStop = 0; zoomPunch = 0;
        shake = 0; flash = 0; cmds.clear(); sparks.clear(); ftexts.clear(); trail.clear(); nShd = 0; nMarks = 0; deathPending = false;
        bugs.clear(); camBug = 0; invertLeft = 0; nTex = 0; bugToast.life = 0;
    }

    // --- events coming from the frontend ---
    void notifySettingsOpened() { unlock(A_SETTINGS); }
    void notifyFullscreen() { unlock(A_FULLSCREEN); }

    /** Call after the frontend has restored a saved state (revive). */
    void afterRevive()
    {
        prevValid = false;
        wasted = false;
        deathPending = false;
        snapClear = false;
        unlock(A_REVIVE);
        lastReviveFrame = playFrames;
        bugs.clear(); camBug = 0; invertLeft = 0; jumbleLeft = 0; rotLeft = 0; jumbleSlot = -1; rotSlot = -1;
        if (pokeFn) { pokeFn(0x0709, 0x20); pokeFn(0x070a, 0x70); }
        showBanner("REVIVED!", argb(255, 120, 230, 160));
        sfxMask |= sfx::SFX_REVIVE;
        lagFrames = 0;
        hitStop = 0;
        flash = 0.8f; flashR = 120; flashG = 255; flashB = 170;
    }
    void reviveFailed()
    {
        Modal f; f.id = M_INFO; f.title = "Revive failed";
        f.lines = { "No restore point was found.", "You have not been charged." };
        f.buttons = { "OK" }; f.minFrames = 20;
        pushFront(f);
    }
    /** Fireworks for a reward the frontend just gave. */
    void rewardEffect(int type)
    {
        switch (type)
        {
        case CMD_POWER: effect(0.08f, 0, 2, pickWord(W_POWER), argb(255, 255, 230, 90)); burst(50, 1); break;
        case CMD_STAR: effect(0.08f, 0, 2, pickWord(W_STAR), argb(255, 255, 120, 220)); burst(80, 0); break;
        case CMD_LIFE: effect(0.06f, 0, 0, pickWord(W_ONEUP), argb(255, 120, 230, 120)); burst(60, 2); break;
        default: burst(25, 3); break;
        }
        sfxMask |= sfx::SFX_SPARKLE;
    }
    /** After the frontend changed the game (rewards): do not treat that as player actions. */
    void resync(const std::function<int(int)>& peek)
    {
        pCoins = peek(0x075e);
        int stored = 0;
        for (int i = 0; i < 6; i++) stored = stored * 10 + (peek(0x07dd + i) % 10);
        pStored = stored;
        pStatus = peek(0x0756);
        pStar = peek(0x079f);
        pGes = peek(0x0e);
    }

    /** Call once per main-loop iteration (menu closed): ages popups, banners, confetti, reminders. */
    void advanceTime()
    {
        frames++;
        if (speedFrames > 0) speedFrames--;
        // Achievement pop-ups and banners wait while a pop-up window is open, so they never
        // pile on top of tutorials: they play (in order, one at a time) once it is closed.
        const bool blocked = modalActive();
        if (popActive && !blocked)
        {
            popAge++;
            if (popAge > POP_LIFE) popActive = false;
        }
        if (!popActive && !blocked && !popQueue.empty())
        {
            popAch = popQueue.front();
            popQueue.pop_front();
            popActive = true;
            popAge = 0;
            sfxMask |= sfx::SFX_ACH;
        }
        if (banner.life > 0 && !blocked) { banner.age++; if (banner.age > banner.life) banner.life = 0; }
        if (bugToast.life > 0 && !blocked) { bugToast.age++; if (bugToast.age > bugToast.life) bugToast.life = 0; }
        for (size_t i = 0; i < confetti.size();)
        {
            Piece& p = confetti[i];
            p.x += p.vx; p.y += p.vy; p.vy += 0.05f; p.vx *= 0.995f; p.age++;
            if (p.y > gH + 6 || p.age > 240) confetti.erase(confetti.begin() + (long)i); else i++;
        }
        for (size_t i = 0; i < reminders.size();)
        {
            if (--reminders[i].first <= 0)
            {
                if (popups) modals.push_back(reminders[i].second);
                reminders.erase(reminders.begin() + (long)i);
            }
            else i++;
        }
        if (lagShow > 0) lagShow--;
        if (!blocked)
        {
            for (size_t i = 0; i < sparks.size();)
            {
                Spark& p = sparks[i];
                p.x += p.vx; p.y += p.vy; p.vy += 0.045f; p.age++;
                if (p.age > p.life) sparks.erase(sparks.begin() + (long)i); else i++;
            }
            for (size_t i = 0; i < ftexts.size();)
            {
                FText& t = ftexts[i];
                t.y -= 0.55f; t.age++;
                if (t.age > t.life) ftexts.erase(ftexts.begin() + (long)i); else i++;
            }
        }
    }

    /**
     * Returns true if this game frame should not be run (hit-stop after a big hit, or a fake
     * lag spike). The frontend then just shows the previous frame again.
     */
    bool frameFrozen()
    {
        if (hitStop > 0) { hitStop--; return true; }
        if (lagFrames > 0)
        {
            lagFrames--;
            lagShow = 40;
            return (rnd() % 100) < 72;
        }
        return false;
    }

    /** One frame of modal handling. Returns true while a modal is on screen. */
    bool modalFrame(bool left, bool right, bool confirm)
    {
        if (!modalActive()) return false;
        Modal& m = modals.front();
        m.age++;
        if (m.id == M_LOOT_ROLL && m.age == 52) { sfxMask |= sfx::SFX_STAB; }
        if (m.countdown > 0 && m.age >= m.countdown)
        {
            // nobody answered: go to sleep
            modals.pop_front();
            Modal z; z.id = M_SLEEP; z.title = "Sleep mode";
            z.lines = { "x" }; z.buttons = { "Wake up" }; z.minFrames = 30;
            modals.push_front(z);
            return true;
        }
        if (m.progressFrames > 0)
        {
            if (m.age >= m.progressFrames) finishModal(-1);
            return modalActive();
        }
        if (m.id == M_AD)
        {
            if (m.age >= 300 || (confirm && m.age >= 20 && !m.mic)) finishModal(0);
            return modalActive();
        }
        const int nb = (int)m.buttons.size();
        if (left && m.sel > 0) m.sel--;
        if (right && m.sel < nb - 1) m.sel++;
        if (confirm && m.age >= m.minFrames && nb > 0) finishModal(m.sel);
        return modalActive();
    }

    /**
     * Game-state hook, called after every game frame. peek reads one byte of the game's RAM.
     */
    void tick(const std::function<int(int)>& peek, const Input& in)
    {
        const int om = peek(0x0770), task = peek(0x0772), ges = peek(0x0e);
        const int coinsNow = peek(0x075e), status = peek(0x0756), star = peek(0x079f);
        int stored = 0;
        for (int i = 0; i < 6; i++) stored = stored * 10 + (peek(0x07dd + i) % 10);
        const int timeNow = (peek(0x07f8) % 10) * 100 + (peek(0x07f9) % 10) * 10 + (peek(0x07fa) % 10);
        const int world = peek(0x075f), level = peek(0x075c), area = peek(0x0760);

        const bool inLevel = (om == 1 || om == 2);   // mode 2 is the "Thank you Mario" scene: same look as the level
        hud.visible = inLevel;
        hud.showTime = inLevel;
        hud.score = (stored * 10) % 1000000;
        hud.coins = coinsNow;
        hud.world = world + 1;
        hud.level = level + 1;
        hud.time = timeNow;

        const bool play = (om == 1 && task == 3);
        bgArea = peek(0x074e); bgPlay = inLevel;
        collectShade(peek, inLevel ? 1 : om);
        titleScreen = (om == 0); introScreen = (om == 1 && task != 3 && task < 3);
        titleHideHud = (om == 0);
        const int lvlIdx = world * 4 + level;
        if (om == 2 && curLevel == 31) finishLevel(31);   // the princess: the very last level is done
        const bool aEdge = in.a && !pA, rEdge = in.right && !pR, lEdge = in.left && !pL, dEdge = in.down && !pD, bEdge = in.b && !pB, sEdge = in.start && !pS;
        pA = in.a; pR = in.right; pL = in.left; pD = in.down; pB = in.b; pS = in.start;

        if (!play)
        {
            prevValid = false;
            idle = 0;
            heart = false;
            wasted = false;
            deathPending = false;
            nShd = 0; nMarks = 0; nTex = 0; trail.clear();
            bugs.clear(); camBug = 0; invertLeft = 0;
            snapClear = true;
            lagFrames = 0;
            return;
        }
        playFrames++;

        if (lvlIdx >= 0 && lvlIdx < 32 && lvlIdx != curLevel)
        {
            if (curLevel >= 0 && lvlIdx > curLevel) finishLevel(curLevel);
            curLevel = lvlIdx;
            unlock(A_ENTER0 + lvlIdx);
            enterCount++;
            liveLevelStart(lvlIdx, peek(0x074e));
        }

        if (!seenPlay)
        {
            seenPlay = true;
            unlock(A_START);
            tutorial("hud");
            if (popups)
            {
                Modal d; d.id = M_DAILY; d.title = "Daily Login Reward";
                d.lines = { "Day 1 of 7. Log in tomorrow for the next reward.", "Today's reward: 1 coin." };
                d.buttons = { "Claim", "Skip" }; d.faint = { false, true }; d.minFrames = 40; d.accent = argb(255, 250, 204, 21);
                reminders.push_back({ 150, d });
            }
        }

        // --- state-based things that need no history ---
        if (status >= 1) hasBeenBig = true;
        heart = hasBeenBig && status == 0 && ges == 8;
        enemies = 0;
        for (int i = 0; i < 5; i++)
        {
            if (peek(0x0f + i) == 0 || peek(0x03d8 + i) != 0) continue;
            const int id = peek(0x16 + i);
            if (id < 0x15 || id == 0x2d || id == 0x33) enemies++;
            if (prevValid) seeEnemy(id);
        }
        if (peek(0x0f + 5) != 0 && peek(0x03d8 + 5) == 0 && prevValid) seeEnemy(peek(0x16 + 5));

        if (prevValid)
        {
            if (rEdge) { unlock(A_STEP); tutorial("move"); }
            if (lEdge) unlock(A_MOON);
            if (dEdge) { unlock(A_DUCK); tutorial("duck"); }
            if (aEdge)
            {
                jumps++;
                unlock(A_JUMP);
                if (jumps == 25) unlock(A_CARDIO);
                tutorial("jump");
            }
            if (bEdge) tutorial("run");
            if (in.b && in.right) { runFrames++; if (runFrames == 120) unlock(A_RUN); } else runFrames = 0;
            if (sEdge) unlock(A_PAUSE);

            if (!(in.right || in.left || in.down || in.up || in.a || in.b)) idle++; else idle = 0;
            if (idle == 300) unlock(A_IDLE);
            if (idle == 600)
            {
                Modal m; m.id = M_IDLE; m.title = "Are you still there?";
                m.lines = { "x" };
                m.buttons = { "I'm still here" }; m.minFrames = 20; m.countdown = 3600;
                pushModal(m);
            }

            // --- the game's own sound requests tell us what just happened ---
            const uint8_t sq1 = in.snd[4], sq2 = in.snd[3], noise = in.snd[2];
            // swimming uses the same sound as a stomp, so it must not count there
            const bool swimming = peek(0x0704) != 0 || peek(0x074e) == 0;
            if ((sq1 & 0x04) && !swimming) onStomp();
            if (sq1 & 0x08) { tutorial("smack"); effect(0.04f, 2, 3, pickWord(W_SMACK), argb(255, 255, 160, 60)); }
            if (sq1 & 0x02) { unlock(A_BONK); tutorial("bump"); showBanner(pickWord(W_BUMP), argb(255, 255, 190, 120), 0, true); }
            if (sq1 & 0x20)
            {
                unlock(A_FIRE); tutorial("fire");
                if (playFrames - lastFireWord > 150) { lastFireWord = playFrames; showBanner(pickWord(W_FIRE), argb(255, 255, 140, 60), 0, true); }
            }
            if (sq1 & 0x40)
            {
                unlock(A_LEVEL);
                finishLevel(curLevel);
                tutorial("flag");
                effect(0.10f, 3, 0, pickWord(W_FLAG), argb(255, 255, 214, 102));
                burst(140, 0);
                sfxMask |= sfx::SFX_STAB;
                flagReached = true; flagFxT = 150; photoT = 0; raceFinish();
                flash = 0.5f; flashR = 255; flashG = 220; flashB = 120;
                if (popups && timeNow > 200)
                {
                    Modal k; k.id = M_SKIP; k.title = "Skip the countdown?";
                    const int cost = 5 + (int)(rnd() % 11);
                    char b2[96];
                    snprintf(b2, sizeof b2, "Don't wait for the timer. Fast-forward it for %d coins.", cost);
                    k.lines = { b2, "You have " + std::to_string(coinsNow) + " coins." };
                    k.page = cost; k.buttons = { "Skip (" + std::to_string(cost) + " coins)", "No thanks" }; k.faint = { false, true };
                    k.minFrames = 40; k.accent = argb(255, 45, 212, 191);
                    pushModal(k);
                }
            }
            if (noise & 0x01)
            {
                unlock(A_BRICK);
                tutorial("brick");
                effect(0.035f, 4, 2, pickWord(W_BRICK), argb(255, 255, 140, 80));
            }
            if (sq2 & 0x02) { tutorial("item"); showBanner(pickWord(W_ITEM), argb(255, 255, 230, 140), 0, true); }
            if (sq2 & 0x04) tutorial("vine");
            if (sq2 & 0x20)
            {
                tutorial("power"); petCheer = 70;
                effect(0.04f, 0, 3, pickWord(W_POWER), argb(255, 255, 230, 90));
                flash = 0.55f; flashR = 255; flashG = 230; flashB = 120;
                burst(40, 1);
                sfxMask |= sfx::SFX_SPARKLE;
                // the game has already changed the status by now, so the status from the previous frame tells what Mario was
                if (star > 0 && pStar == 0) { /* star: the rainbow tint below */ }
                else if (pStatus == 0) { puT = 0; }              // mushroom: three zooms into Mario, then back out
                else if (status > pStatus)
                {
                    fireFxT = 150; flash = 0.7f; flashR = 255; flashG = 140; flashB = 30; shake = std::max(shake, 3.0f);
                }   // fire flower
            }
            if (sq2 & 0x40)
            {
                tutorial("oneup");
                effect(0.06f, 0, 0, pickWord(W_ONEUP), argb(255, 120, 230, 120));
                burst(60, 2);
            }

            if (coinsNow > pCoins || (pCoins >= 99 && coinsNow == 0))
            {
                coinEvents++;
                unlock(A_COIN);
                if (coinEvents == 10) unlock(A_CAPITAL);
                for (int k = 0; k < 6; k++) if (coinEvents == COIN_MILESTONES[k]) unlock(A_C25 + k);
                tutorial("coin");
                coinFx();
                if (evType == 0 && evLeft > 0) cmds.push_back({ CMD_COIN, 1 });
                if (coinEvents % 10 == 0) { effect(0.05f, 0, 0, pickWord(W_COIN), argb(255, 255, 210, 80)); burst(50, 3); }
            }
            if (status > pStatus)
            {
                unlock(A_BIG);
            }
            if (status < pStatus && ges != 0x0B)
            {
                tutorial("hurt");
                effect(0.03f, 6, 0, pickWord(W_HURT), argb(255, 255, 90, 90));
                flash = 0.6f; flashR = 255; flashG = 40; flashB = 40;
                sfxMask |= sfx::SFX_OUCH;
            }
            if (star > 0 && pStar == 0)
            {
                unlock(A_STAR);
                tutorial("star");
                effect(0.08f, 0, 3, pickWord(W_STAR), argb(255, 255, 120, 220));
                burst(80, 1);
            }
            // death: either the death animation starts, or the death jingle plays (a fall into a pit
            // never enters the death animation state)
            if (!deathPending && ((ges == 0x0B && pGes != 0x0B) || (in.snd[1] & 0x01)))
            {
                deathPending = true;
                deaths++;
                deathCoins = coinsNow;
                wasted = true;
                wastedText = pickWord(W_WASTED);
                unlock(A_DEATH);
                if (deaths == 3) unlock(A_SKILL);
                tutorial("death");
                revive(coinsNow);
                if (deaths == 2)
                {
                    Modal v; v.id = M_SURVEY; v.title = "Quick question";
                    v.lines = { "Did you feel your last death was unfair?" };
                    v.buttons = { "Yes", "No", "Not sure" }; v.minFrames = 40;
                    pushModal(v);
                }
                else if (deaths == 3)
                {
                    Modal v; v.id = M_RATE; v.title = "Enjoying the game?";
                    v.lines = { "If you are having fun, please take a moment to rate the game." };
                    v.buttons = { "Rate Now", "Not Now" }; v.faint = { false, true }; v.minFrames = 45;
                    pushModal(v);
                }
            }
            if (!flagReached && timeNow > 0 && timeNow < 100 && pTime >= 100)
            {
                unlock(A_TIME);
                tutorial("time");
            }
            if (world != pWorld || level != pLevel) { unlock(A_LEVEL); snapClear = true; }
            if (area != pArea) snapClear = true;

            // a stomp combo ends when its window runs out
            if (combo > 0 && playFrames - lastStompFrame > 150) combo = 0;

            // fake FPS drops: they only start while something is going on, but the countdown runs all the time
            if (ges == 8 && lagCooldown > 0) lagCooldown--;
            if (enemies >= 1 && ges == 8 && lagCooldown <= 0)
            {
                lagFrames = 50 + (int)(rnd() % 50);               // about a second
                lagCooldown = 420 + (int)(rnd() % 540);            // every 7 to 16 seconds
                lagPing = 12 + (int)(rnd() % 20);                  // the "FPS" shown while it lasts
                unlock(A_LAG);
            }

            extrasTick(peek, ges);

            // world overlays for the next frame
            collectWorld(peek, ges, playFrames);

            // playtime reminder and fake service messages
            if (popups && playFrames - lastWellness >= 54000 && playFrames > 0)
            {
                lastWellness = playFrames;
                Modal w; w.id = M_WELLNESS; w.title = "Playtime reminder";
                char b[80]; snprintf(b, sizeof b, "You have been playing for %d minutes.", playFrames / 3600);
                w.lines = { b, "Consider taking a short break." };
                w.buttons = { "OK", "Remind me in 15 min" }; w.minFrames = 60; w.accent = argb(255, 74, 222, 128);
                pushModal(w);
            }
            if (ges == 8 && playFrames % 60 == 0 && rnd() % 260 == 0)
            {
                showBanner("Scheduled maintenance in 5 minutes", argb(255, 255, 176, 80), 0, true);
                banner.sub = "Online services may be unavailable.";
                banner.life = 120;
            }

            // random bugs (about one every few minutes), and the ones that are running
            if (forceBug || (ges == 8 && playFrames % 60 == 0 && rnd() % 10 == 0)) startBug(peek, ges);
            applyBugs(peek);

            // --- power-up, star, fire, flag and vine effects ---
            const int mcx = (plUlx + plLrx) / 2, mcy = (plUly + plLry) / 2;
            if (puT >= 0)
            {
                puCx = mcx; puCy = mcy;
                auto ease = [](double k) { k = std::max(0.0, std::min(1.0, k)); return 1 - (1 - k) * (1 - k) * (1 - k); };
                const int t = puT++;
                double z;
                if (t < 12) z = 0.28 * ease(t / 10.0);
                else if (t < 30) z = 0.28 + 0.28 * ease((t - 18) / 10.0);
                else if (t < 48) z = 0.56 + 0.28 * ease((t - 36) / 10.0);
                else if (t < 66) z = 0.84;
                else z = 0.84 * (1.0 - ease((t - 66) / 36.0));
                if (t == 0 || t == 18 || t == 36) { sfxMask |= sfx::SFX_SPARKLE; shake = std::max(shake, 2.0f); }
                zoomExtra = (float)z;
                if (t > 104) { puT = -1; zoomExtra = 0; }
            }
            if (photoT >= 0)
            {
                puCx = mcx; puCy = mcy;
                auto ease2 = [](double k) { k = std::max(0.0, std::min(1.0, k)); return 1 - (1 - k) * (1 - k) * (1 - k); };
                const int t = photoT++;
                const double z = t < 10 ? 0.5 * ease2(t / 10.0) : (t < 62 ? 0.5 : 0.5 * (1.0 - ease2((t - 62) / 20.0)));
                if (t == 0) { flash = 0.9f; flashR = 255; flashG = 255; flashB = 255; sfxMask |= sfx::SFX_SPARKLE; showBanner("PERFECT SHOT!", argb(255, 255, 255, 255), 0, true); }
                if (puT < 0) zoomExtra = (float)z;
                if (t == 72 && popups)
                {
                    Modal sh; sh.id = M_SHARE; sh.title = "Share your score?";
                    char b3[64]; snprintf(b3, sizeof b3, "Score: %06d", (stored * 10) % 1000000);
                    sh.lines = { b3, "Show everyone how you did." };
                    sh.buttons = { "Share", "No thanks" }; sh.faint = { false, true }; sh.minFrames = 40; sh.accent = argb(255, 96, 165, 250);
                    pushModal(sh);
                }
                if (t > 82) { photoT = -1; if (puT < 0) zoomExtra = 0; }
            }
            if (fireFxT > 0)
            {
                fireFxT--;
                for (int k = 0; k < 4; k++)
                {
                    Spark sp; const bool left = (rnd() & 1) != 0;
                    sp.x = left ? 1.0f : (float)gW - 1.0f; sp.y = (float)(rnd() % (uint32_t)std::max(1, gH));
                    sp.vx = (left ? 1.0f : -1.0f) * (0.5f + (rnd() % 100) / 70.0f); sp.vy = -0.2f - (rnd() % 100) / 120.0f;
                    sp.age = 0; sp.life = 24 + (int)(rnd() % 22);
                    static const u32 fc[4] = { 0xFFFF5A1F, 0xFFFF9F1C, 0xFFFFD23F, 0xFFFF3D00 };
                    sp.color = fc[rnd() % 4];
                    sparks.push_back(sp);
                }
            }
            starFx += (((peek(0x079f) > 0) ? 1.0f : 0.0f) - starFx) * 0.05f;
            if (flagFxT > 0)
            {
                flagFxT--;
                if (flagFxT % 14 == 0)
                {
                    const float fx = 40.0f + (float)(rnd() % (uint32_t)(gW - 80)), fy = 50.0f + (float)(rnd() % 80);
                    static const u32 pc[5] = { 0xFFFF4D4D, 0xFFFFD23F, 0xFF4DD2FF, 0xFF7CFF6B, 0xFFFF7AE0 };
                    const u32 col = pc[rnd() % 5];
                    for (int k = 0; k < 28; k++)
                    {
                        Spark sp; const float an = k * 6.2831853f / 28.0f, sv = 0.9f + (rnd() % 40) / 40.0f;
                        sp.x = fx; sp.y = fy; sp.vx = std::cos(an) * sv; sp.vy = std::sin(an) * sv; sp.age = 0; sp.life = 44; sp.color = col;
                        sparks.push_back(sp);
                    }
                    sfxMask |= sfx::SFX_SPARKLE;
                }
            }
            {
                const bool climbNow = (peek(0x1d) == 3 && ges == 8);
                if (climbNow && !climbing)
                {
                    effect(0.03f, 0, 0, nullptr, 0);
                    showBanner("Vine!", argb(255, 120, 230, 120), 0, true);
                    for (int k = 0; k < 18; k++)
                    {
                        Spark sp; sp.x = (float)(mcx + (int)(rnd() % 21) - 10); sp.y = (float)(mcy - yOffCur + (int)(rnd() % 21) - 10);
                        sp.vx = ((int)(rnd() % 100) - 50) / 70.0f; sp.vy = -0.2f - (rnd() % 100) / 150.0f; sp.age = 0; sp.life = 40;
                        sp.color = (rnd() & 1) ? 0xFF58C858 : 0xFFB8F8B8;
                        sparks.push_back(sp);
                    }
                    sfxMask |= sfx::SFX_SPARKLE;
                }
                climbing = climbNow;
            }
            // enemy kills, by type (an enemy's "defeated" flag turning on)
            for (int i = 0; i < 6; i++)
            {
                const bool fl = peek(0x0f + i) != 0, df = fl && (peek(0x1e + i) & 0x20);
                const int id = peek(0x16 + i);
                if (df && !pDef[i] && pFl[i] && pIdK[i] == id)
                {
                    const int ty = killTypeOf(id);
                    if (ty >= 0)
                    {
                        const int n = ++killCount[ty];
                        for (int k = 0; k < 6; k++) if (n == KILL_TIERS[k]) unlock(A_KILL0 + ty * 6 + k);
                    }
                }
                pDef[i] = df; pFl[i] = fl; pIdK[i] = id;
            }
            // brick pieces from the "broken brick" bug
            for (size_t k = 0; k < brks.size();) { if (--brks[k].left <= 0) brks.erase(brks.begin() + (long)k); else k++; }

            // fake friends are common; corner ads show up now and then
            if (cad.on)
            {
                if (!modalActive()) cad.age++;
                if (cad.age >= 300) cad.on = false;
            }
            else if (ges == 8 && playFrames % 60 == 0 && rnd() % 100 < 5 && !modalActive() && popups)
            {
                static const char* const adBrand[5] = { "MushroomCola\xE2\x84\xA2", "WarpPipe VPN", "Koopa Insurance", "Super Mario+", "FireFlower Energy" };
                static const char* const adTag[5] = { "Taste the Growth.", "Stay connected.", "Coverage that fits you.", "Play without limits.", "Fuel your game." };
                cad.on = true; cad.age = 0; cad.page = (int)(rnd() % 5); cad.corner = (int)(rnd() % 4); cad.mic = (rnd() % 100) < 20;
                cad.brand = adBrand[cad.page]; cad.tag = adTag[cad.page];
                hits.clear();
            }
            if (jumbleLeft > 0 && --jumbleLeft == 0) jumbleSlot = -1;
            if (rotLeft > 0 && --rotLeft == 0) rotSlot = -1;

            // weather and time of day: a full day lasts five minutes of play
            {
                const double p = std::fmod(playFrames / (60.0 * 300.0), 1.0);
                if (p < 0.40) { todN = 0; todD = 0; }
                else if (p < 0.50) { const float k = (float)((p - 0.40) / 0.10); todN = k; todD = std::sin(3.14159f * k); }
                else if (p < 0.85) { todN = 1; todD = 0; }
                else if (p < 0.95) { const float k = (float)((p - 0.85) / 0.10); todN = 1 - k; todD = std::sin(3.14159f * k); }
                else { todN = 0; todD = 0; }
                if (rainLeft > 0) rainLeft--;
                else if (playFrames % 600 == 0 && rnd() % 100 < 20) rainLeft = 1500;
                const float tgt = rainLeft > 0 ? 1.0f : 0.0f;
                rainFx += (tgt - rainFx) * 0.01f;
                if (rainFx > 0.6f && rnd() % 1500 == 0) { flash = 0.5f; flashR = 200; flashG = 210; flashB = 255; }
            }
            // a friend shows up now and then
            if (frd.life > 0) { frd.age++; if (frd.age > frd.life) frd.life = 0; }
            else if (ges == 8 && playFrames % 60 == 0 && rnd() % 100 < 7 && !modalActive())
            {
                static const char* const names[13] = { "Luigi", "Toad", "Peach", "Yoshi", "Toadette", "Wario", "Skye", "Claw", "Dough", "Iccy", "Wawario", "Wawaluigi", "King Julian" };
                static const u32 cols[13] = { 0xFF38A838, 0xFFD83838, 0xFFF080B0, 0xFF58C858, 0xFFE070A0, 0xFFE8C020, 0xFF3AA0E8, 0xFF8A5A2A, 0xFFD8A860, 0xFF40C8D8, 0xFF9A9A18, 0xFF6A38B8, 0xFFE87818 };
                const int who = (int)(rnd() % 13), kind = (int)(rnd() % 5);
                char b[64];
                frd.name = names[who]; frd.col = cols[who];
                switch (kind)
                {
                case 0: frd.msg = "is online"; break;
                case 1: snprintf(b, sizeof b, "is playing World %d-%d", (int)(rnd() % 8) + 1, (int)(rnd() % 4) + 1); frd.msg = b; break;
                case 2: frd.msg = "joined your party"; break;
                case 3: frd.msg = "sent you a gift: 1 coin"; cmds.push_back({ CMD_COIN, 1 }); break;
                default: frd.msg = "wants to play with you"; break;
                }
                frd.age = 0; frd.life = 300;
            }
            // limited-time events
            if (evLeft > 0)
            {
                evLeft--;
                if (evType == 1 && evLeft % 50 == 0) burst(30, (int)(rnd() % 4));
                if (evLeft == 0) { showBanner("EVENT ENDED", argb(255, 190, 198, 214), 0, true); evCool = 2400; }
            }
            else
            {
                if (evCool > 0) evCool--;
                else if (ges == 8 && playFrames % 60 == 0 && rnd() % 100 < 2 && !modalActive())
                {
                    static const char* const evName[3] = { "DOUBLE COINS", "FIREWORKS FESTIVAL", "BONUS XP" };
                    evType = (int)(rnd() % 3); evLeft = evTotal = 1200;
                    char b[64]; snprintf(b, sizeof b, "LIMITED-TIME EVENT: %s", evName[evType]);
                    showBanner(b, argb(255, 255, 214, 102), 0, false);
                    banner.sub = "Active for 20 seconds."; banner.life = 140;
                    sfxMask |= sfx::SFX_STAB;
                }
            }

            // loot boxes: a 3% chance every second of play
            if (ges == 8 && playFrames % 60 == 0 && rnd() % 100 < 3 && !modalActive()) lootBox();

            // restore points for revive: only genuinely safe spots (solid ground well under both feet and
            // a margin on each side, no vertical speed, no enemy close by), never mid-air or at a ledge
            if (ges == 8 && (playFrames % 10) == 0 && safeSpot(peek)) snapDue = true;
        }

        prevValid = true;
        pCoins = coinsNow; pStored = stored; pStatus = status; pGes = ges; pTime = timeNow;
        pWorld = world; pLevel = level; pArea = area; pStar = star;
    }

    //-----------------------------------------------------------------
    // Pixel post-processing on the 256xH game frame
    //-----------------------------------------------------------------

    std::vector<int> cloudLab;
    struct CPix { int x, y; uint32_t c; int parent; };
    std::vector<CPix> cloudPix;

    /** The clouds sway from side to side. They are found by colour, then moved as whole shapes. */
    void wobbleClouds(uint32_t* b, int w, int h, int yOff, uint32_t bd32)
    {
        const int y0 = std::max(1, 34 - yOff), y1 = std::min(h - 1, 150 - yOff);
        if (y1 <= y0) return;
        if (cloudLab.size() != (size_t)w * h) cloudLab.assign((size_t)w * h, -1);
        cloudPix.clear();
        auto excl = [&](int x, int y)
        {
            const int sy = y + yOff;
            for (int k = 0; k < nFire; k++) if (x >= fireSrc[k].ulx && x <= fireSrc[k].lrx && sy >= fireSrc[k].uly && sy <= fireSrc[k].lry) return true;
            for (const auto& bk : blkList) if (x >= bk[0] - 1 && x < bk[0] + 17 && sy >= bk[1] - 1 && sy < bk[1] + 17) return true;
            return false;
        };
        auto isCloud = [](uint32_t c)
        {
            const int r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
            return std::min(r, std::min(g, bl)) >= 0xF0 || (r < 90 && g > 160 && bl > 230);
        };
        for (int y = y0; y < y1; y++)
            for (int x = 1; x < w - 1; x++)
                if (isCloud(b[(size_t)y * w + x]) && !excl(x, y))
                {
                    cloudLab[(size_t)y * w + x] = (int)cloudPix.size();
                    cloudPix.push_back({ x, y, b[(size_t)y * w + x], (int)cloudPix.size() });
                }
        if (cloudPix.empty()) return;
        // the dark outline: dark pixels touching the cloud
        const size_t nBody = cloudPix.size();
        for (size_t k = 0; k < nBody; k++)
        {
            static const int dx4[4] = { 1, -1, 0, 0 }, dy4[4] = { 0, 0, 1, -1 };
            for (int d = 0; d < 4; d++)
            {
                const int x = cloudPix[k].x + dx4[d], y = cloudPix[k].y + dy4[d];
                if (x < 1 || x >= w - 1 || y < y0 || y >= y1) continue;
                const size_t i = (size_t)y * w + x;
                if (cloudLab[i] >= 0) continue;
                const uint32_t c = b[i];
                if ((int)std::max((c >> 16) & 255, std::max((c >> 8) & 255, c & 255)) < 90 && !excl(x, y))
                {
                    cloudLab[i] = (int)cloudPix.size();
                    cloudPix.push_back({ x, y, c, (int)cloudPix.size() });
                }
            }
        }
        // group touching pixels into shapes
        auto root = [&](int a) { while (cloudPix[(size_t)a].parent != a) { cloudPix[(size_t)a].parent = cloudPix[(size_t)cloudPix[(size_t)a].parent].parent; a = cloudPix[(size_t)a].parent; } return a; };
        for (size_t k = 0; k < cloudPix.size(); k++)
        {
            const int x = cloudPix[k].x, y = cloudPix[k].y;
            const int nb[2] = { cloudLab[(size_t)y * w + x - 1], cloudLab[(size_t)(y - 1) * w + x] };
            for (int q : nb) if (q >= 0) { const int ra = root((int)k), rb = root(q); if (ra != rb) cloudPix[(size_t)ra].parent = rb; }
        }
        std::vector<int> minx(cloudPix.size(), 1 << 30);
        for (size_t k = 0; k < cloudPix.size(); k++) { const int r = root((int)k); minx[(size_t)r] = std::min(minx[(size_t)r], cloudPix[k].x + scrollAbs); }
        // a cloud that touches Mario or an enemy stays where it is, so nothing is drawn over a sprite
        auto nearActor = [&](int x, int y)
        {
            const int sy = y + yOff;
            if (x >= plUlx - 7 && x <= plLrx + 7 && sy >= plUly - 7 && sy <= plLry + 7) return true;
            for (int k = 0; k < nShEn; k++) if (x >= shEn[k].ulx - 6 && x <= shEn[k].lrx + 6 && sy >= shEn[k].uly - 6 && sy <= shEn[k].lry + 6) return true;
            for (int k = 0; k < nAct; k++) if (x >= actBox[k].ulx - 6 && x <= actBox[k].lrx + 6 && sy >= actBox[k].uly - 6 && sy <= actBox[k].lry + 6) return true;   // platforms, lifts and the like
            return false;
        };
        std::vector<char> still(cloudPix.size(), 0);
        {   // only blobs that are as big as a cloud count; thin white edges of platforms and the like stay put
            std::unordered_map<int, std::array<int, 5>> bb;   // minx, maxx, miny, maxy, count
            for (size_t k = 0; k < nBody; k++)
            {
                auto& q = bb.emplace(root((int)k), std::array<int, 5>{ 1 << 30, -1, 1 << 30, -1, 0 }).first->second;
                q[0] = std::min(q[0], cloudPix[k].x); q[1] = std::max(q[1], cloudPix[k].x); q[2] = std::min(q[2], cloudPix[k].y); q[3] = std::max(q[3], cloudPix[k].y); q[4]++;
            }
            for (size_t k = 0; k < cloudPix.size(); k++)
            {
                const auto it = bb.find(root((int)k));
                if (it == bb.end() || it->second[1] - it->second[0] < 9 || it->second[3] - it->second[2] < 4 || it->second[4] < 28) still[(size_t)root((int)k)] = 1;
            }
        }
        for (size_t k = 0; k < cloudPix.size(); k++) if (nearActor(cloudPix[k].x, cloudPix[k].y)) still[(size_t)root((int)k)] = 1;
        for (size_t k = 0; k < cloudPix.size(); k++)
        {
            const CPix& p = cloudPix[k];
            cloudLab[(size_t)p.y * w + p.x] = -1;
            if (!still[(size_t)root((int)k)]) b[(size_t)p.y * w + p.x] = bd32;
        }
        const float tt = (float)frames;
        std::unordered_map<int, std::vector<int>> groups;
        for (size_t k = 0; k < cloudPix.size(); k++) if (!still[(size_t)root((int)k)]) groups[root((int)k)].push_back((int)k);
        for (auto& gp : groups)
        {
            const std::vector<int>& ids = gp.second;
            int bx0 = 1 << 30, by0 = 1 << 30, bx1 = -1, by1 = -1;
            for (int k : ids) { const CPix& p = cloudPix[(size_t)k]; bx0 = std::min(bx0, p.x); bx1 = std::max(bx1, p.x); by0 = std::min(by0, p.y); by1 = std::max(by1, p.y); }
            const int lw = bx1 - bx0 + 1, lh = by1 - by0 + 1;
            std::vector<uint32_t> img((size_t)lw * lh, 0);
            std::vector<uint8_t> msk((size_t)lw * lh, 0);
            for (int k : ids) { const CPix& p = cloudPix[(size_t)k]; img[(size_t)(p.y - by0) * lw + p.x - bx0] = p.c; msk[(size_t)(p.y - by0) * lw + p.x - bx0] = 1; }
            const float ph = (float)(hsh(minx[(size_t)gp.first] / 3, 7) & 1023) * 0.0061f;
            const double dx = std::sin(tt * 0.035f + ph) * 2.4;
            const double ang = std::sin(tt * 0.03f + ph * 1.7f) * 0.09;   // about 5 degrees each way
            const double cs = std::cos(ang), sn = std::sin(ang), cx = lw / 2.0, cy = lh / 2.0;
            const int pad = 6;
            for (int y = by0 - pad; y <= by1 + pad; y++)
                for (int x = bx0 - pad - 3; x <= bx1 + pad + 3; x++)
                {
                    if (x < 0 || x >= w || y < y0 || y >= y1) continue;
                    const double ux = x - bx0 - cx - dx, uy = y - by0 - cy;
                    const int sx = (int)std::floor(cx + ux * cs + uy * sn + 0.5), sy = (int)std::floor(cy - ux * sn + uy * cs + 0.5);
                    if (sx < 0 || sy < 0 || sx >= lw || sy >= lh || !msk[(size_t)sy * lw + sx]) continue;
                    b[(size_t)y * w + x] = img[(size_t)sy * lw + sx];
                }
        }
    }

    /** Scrambles the tiles of an enemy sprite. */
    void jumbleSprite(uint32_t* b, int w, int h, int yOff, const Box& bx, uint32_t bd)
    {
        const int x0 = std::max(0, bx.ulx), x1 = std::min(w, bx.lrx), y0 = std::max(0, bx.uly - yOff), y1 = std::min(h, bx.lry - yOff);
        if (x1 - x0 < 8 || y1 - y0 < 8) return;
        std::vector<uint32_t> src((size_t)(x1 - x0) * (y1 - y0));
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) src[(size_t)(y - y0) * (x1 - x0) + (x - x0)] = b[(size_t)y * w + x];
        const int tw = 4, tx = (x1 - x0) / tw, ty = (y1 - y0) / tw;
        std::vector<int> perm((size_t)tx * ty);
        for (size_t i = 0; i < perm.size(); i++) perm[i] = (int)i;
        const int seed = frames / 6;
        std::sort(perm.begin(), perm.end(), [&](int a, int c) { return hsh(a, seed) < hsh(c, seed); });
        for (int j = 0; j < ty; j++)
            for (int i = 0; i < tx; i++)
            {
                const int sidx = perm[(size_t)j * tx + i], sj = sidx / tx, si = sidx % tx;
                for (int yy = 0; yy < tw; yy++)
                    for (int xx = 0; xx < tw; xx++)
                        b[(size_t)(y0 + j * tw + yy) * w + x0 + i * tw + xx] = src[(size_t)(sj * tw + yy) * (x1 - x0) + si * tw + xx];
            }
    }

    /** Turns an enemy sprite by some angle. */
    void rotateSprite(uint32_t* b, int w, int h, int yOff, const Box& bx, uint32_t bd)
    {
        const int x0 = std::max(0, bx.ulx), x1 = std::min(w, bx.lrx), y0 = std::max(0, bx.uly - yOff), y1 = std::min(h, bx.lry - yOff);
        if (x1 - x0 < 6 || y1 - y0 < 6) return;
        const int bw = x1 - x0, bh = y1 - y0;
        std::vector<uint32_t> src((size_t)bw * bh);
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++) { src[(size_t)y * bw + x] = b[(size_t)(y0 + y) * w + x0 + x]; if ((src[(size_t)y * bw + x] & 0xFFFFFF) != (bd & 0xFFFFFF)) b[(size_t)(y0 + y) * w + x0 + x] = bd; }
        const double cx = bw / 2.0, cy = bh * 0.62, cs = std::cos(rotAng), sn = std::sin(rotAng);
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++)
            {
                const double dx = x - cx, dy = y - cy;
                const int sx = (int)std::lround(cx + dx * cs + dy * sn), sy = (int)std::lround(cy - dx * sn + dy * cs);
                if (sx < 0 || sy < 0 || sx >= bw || sy >= bh) continue;
                const uint32_t c = src[(size_t)sy * bw + sx];
                if ((c & 0xFFFFFF) != (bd & 0xFFFFFF)) b[(size_t)(y0 + y) * w + x0 + x] = c;
            }
    }

    /** Glow around fire (fireballs, fire bars, Bowser's flames, podoboos) and a wobbling, glowing lava. */
    void fireAndLava(uint32_t* b, int w, int h, int yOff)
    {
        const float fl = 0.8f + 0.2f * sinT(frames * 0.35f);
        for (int k = 0; k < nFire; k++)
        {
            const int x0 = std::max(0, fireSrc[k].ulx - 6), x1 = std::min(w, fireSrc[k].lrx + 7);
            const int y0 = std::max(0, fireSrc[k].uly - yOff - 6), y1 = std::min(h, fireSrc[k].lry - yOff + 7);
            const int rw = x1 - x0, rh = y1 - y0;
            if (rw < 4 || rh < 4) continue;
            std::vector<float> m((size_t)rw * rh, 0.0f), t2((size_t)rw * rh, 0.0f);
            bool any = false;
            for (int y = 0; y < rh; y++)
                for (int x = 0; x < rw; x++)
                {
                    const uint32_t c = b[(size_t)(y0 + y) * w + x0 + x];
                    const int r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
                    if (r >= 0xE0 && g >= 0x50 && bl <= 0x70 && r - bl >= 0xA0) { m[(size_t)y * rw + x] = 1.0f; any = true; }
                }
            if (!any) continue;
            for (int pass = 0; pass < 2; pass++)
            {
                const int R = 3;
                for (int y = 0; y < rh; y++) for (int x = 0; x < rw; x++) { float sum = 0; for (int d = -R; d <= R; d++) sum += m[(size_t)y * rw + std::max(0, std::min(rw - 1, x + d))]; t2[(size_t)y * rw + x] = sum / (2 * R + 1); }
                for (int y = 0; y < rh; y++) for (int x = 0; x < rw; x++) { float sum = 0; for (int d = -R; d <= R; d++) sum += t2[(size_t)std::max(0, std::min(rh - 1, y + d)) * rw + x]; m[(size_t)y * rw + x] = sum / (2 * R + 1); }
            }
            for (int y = 0; y < rh; y++)
                for (int x = 0; x < rw; x++)
                {
                    const float v = std::min(1.0f, m[(size_t)y * rw + x] * 3.2f) * fl;
                    if (v < 0.02f) continue;
                    uint32_t& c = b[(size_t)(y0 + y) * w + x0 + x];
                    const int r = std::min(255, (int)(((c >> 16) & 255) + 190 * v)), g = std::min(255, (int)(((c >> 8) & 255) + 95 * v)), bl = std::min(255, (int)((c & 255) + 20 * v));
                    c = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
                }
        }
        if (bgArea != 3 || !bgPlay) return;
        // lava: reddish-orange pixels low on the screen of a castle
        const int ly0 = std::max(0, 150 - yOff);
        auto isLava = [&](int x, int y)
        {
            const uint32_t c = b[(size_t)y * w + x];
            const int r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
            if (!(r >= 0xB0 && g <= 0xB0 && bl <= 0x50 && r - g >= 0x30)) return false;
            const int sy = y + yOff;
            if (x >= plUlx - 3 && x <= plLrx + 3 && sy >= plUly - 3 && sy <= plLry + 3) return false;
            for (int k = 0; k < nShEn; k++) if (x >= shEn[k].ulx - 3 && x <= shEn[k].lrx + 3 && sy >= shEn[k].uly - 3 && sy <= shEn[k].lry + 3) return false;
            for (int k = 0; k < nFire; k++) if (x >= fireSrc[k].ulx && x <= fireSrc[k].lrx && sy >= fireSrc[k].uly && sy <= fireSrc[k].lry) return false;
            return true;
        };
        std::vector<uint8_t> lm((size_t)w * h, 0);
        bool any = false;
        for (int y = ly0; y < h; y++) for (int x = 0; x < w; x++) if (isLava(x, y)) { lm[(size_t)y * w + x] = 1; any = true; }
        if (!any) return;
        std::vector<uint32_t> row((size_t)w);
        for (int y = ly0; y < h; y++)
        {
            const int sh = (int)std::lround(sinT(frames * 0.08f + y * 0.45f) * 1.7f);
            if (!sh) continue;
            for (int x = 0; x < w; x++) row[(size_t)x] = b[(size_t)y * w + x];
            for (int x = 0; x < w; x++)
            {
                const int sx = x - sh;
                if (sx >= 0 && sx < w && lm[(size_t)y * w + sx] && lm[(size_t)y * w + x]) b[(size_t)y * w + x] = row[(size_t)sx];
            }
        }
        for (int x = 0; x < w; x++)
        {
            int top = -1;
            for (int y = ly0; y < h; y++) if (lm[(size_t)y * w + x]) { top = y; break; }
            if (top < 0) continue;
            const float fl2 = 0.8f + 0.2f * sinT(frames * 0.1f + x * 0.07f);
            for (int y = std::max(0, top - 20); y < top; y++)
            {
                if (lm[(size_t)y * w + x]) continue;
                const float a = 0.34f * (1.0f - (top - y) / 20.0f) * fl2;
                uint32_t& c = b[(size_t)y * w + x];
                const int r = std::min(255, (int)(((c >> 16) & 255) + 255 * a)), g = std::min(255, (int)(((c >> 8) & 255) + 110 * a)), bl = std::min(255, (int)((c & 255) + 20 * a));
                c = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        }
    }

    /** After a fake error message the picture is torn and scrambled for a moment. */
    void glitchFrame(uint32_t* b, int w, int h)
    {
        const float I = (float)glitchT / (float)glitchTotal;
        const int bands = 4 + (int)(12 * I);
        std::vector<uint32_t> row((size_t)w);
        for (int k = 0; k < bands; k++)
        {
            const int y0 = (int)(rnd() % (uint32_t)h), bh = 2 + (int)(rnd() % 14);
            const int sh = ((int)(rnd() % (uint32_t)(10 + (int)(70 * I)))) * ((rnd() & 1) ? 1 : -1);
            for (int y = y0; y < std::min(h, y0 + bh); y++)
            {
                for (int x = 0; x < w; x++) row[(size_t)x] = b[(size_t)y * w + x];
                for (int x = 0; x < w; x++) b[(size_t)y * w + x] = row[(size_t)(((x - sh) % w + w) % w)];
            }
        }
        for (int k = 0; k < 3 + (int)(5 * I); k++)
        {
            const int bw2 = 16 + (int)(rnd() % 60), bh2 = 10 + (int)(rnd() % 40);
            const int sx = (int)(rnd() % (uint32_t)(w - bw2)), sy = (int)(rnd() % (uint32_t)(h - bh2)), dx = (int)(rnd() % (uint32_t)(w - bw2)), dy = (int)(rnd() % (uint32_t)(h - bh2));
            std::vector<uint32_t> tmp((size_t)bw2 * bh2);
            for (int y = 0; y < bh2; y++) for (int x = 0; x < bw2; x++) tmp[(size_t)y * bw2 + x] = b[(size_t)(sy + y) * w + sx + x];
            const int mode = (int)(rnd() % 3);
            for (int y = 0; y < bh2; y++)
                for (int x = 0; x < bw2; x++)
                {
                    uint32_t c = tmp[(size_t)y * bw2 + x];
                    if (mode == 1) c = 0xFF000000 | ((c & 255) << 16) | (c & 0xFF00) | ((c >> 16) & 255);
                    else if (mode == 2) c = 0xFF000000 | (~c & 0xFFFFFF);
                    b[(size_t)(dy + y) * w + dx + x] = c;
                }
        }
        for (int k = 0; k < (int)(260 * I); k++)
        {
            const int x = (int)(rnd() % (uint32_t)w), y = (int)(rnd() % (uint32_t)h);
            b[(size_t)y * w + x] = 0xFF000000 | (rnd() & 0xFFFFFF);
        }
    }

    void postProcess(uint32_t* b, int w, int h, int yOff)
    {
        const size_t n = (size_t)w * h;
        if (scratch.size() != n * 3)
        {
            scratch.assign(n * 3, 0); ghost.assign(n, 0); ghostValid = false; mask.assign(n, 0);
            vig.clear(); copy.assign(n, 0);
        }
        if (vig.empty()) buildVignette(w, h);

        PSTART();
        // 1. replace the HUD text with HD text: erase the game's own HUD (near-white text, coin icon)
        if (hud.visible || titleHideHud)
        {
            const uint32_t bd = b[(size_t)1 * w + 1] & 0xFFFFFF;
            const int y0 = std::max(0, 16 - yOff), y1 = std::min(h, 33 - yOff);
            for (int y = y0; y < y1; y++)
                for (int x = 0; x < w; x++)
                {
                    uint32_t c = b[(size_t)y * w + x];
                    int r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
                    const bool coinIcon = (x >= 80 && x < 100);
                    if (coinIcon || std::min(r, std::min(g, bl)) >= 0xC8) b[(size_t)y * w + x] = 0xFF000000 | bd;
                }
        }

        PLAP(0);
        // 1a. clouds sway, broken bricks vanish, jumbled / rotated sprites
        {
            const uint32_t bdc = b[(size_t)1 * w + 1] & 0xFFFFFF;
            if (!titleScreen && (int)(bdc & 255) > (int)((bdc >> 16) & 255) + 50) wobbleClouds(b, w, h, yOff, 0xFF000000 | bdc);
            for (const Brk& bk : brks)
            {
                const int sx = bk.absX - scrollAbs, sy = bk.y - yOff;
                if (sx < 0 || sx + 16 > w || sy < 0 || sy + 16 > h) continue;
                const uint32_t pc = b[(size_t)(sy + 8) * w + sx + 8];
                if (((pc >> 16) & 255) < 150 || ((pc >> 8) & 255) > 140 || (pc & 255) > 90) continue;   // only while it is still a brick
                for (int y = sy; y < sy + 16; y++) for (int x = sx; x < sx + 16; x++) b[(size_t)y * w + x] = 0xFF000000 | bdc;
            }
            if (jumbleBox.lrx > jumbleBox.ulx) jumbleSprite(b, w, h, yOff, jumbleBox, bdc);
            if (rotBox.lrx > rotBox.ulx) rotateSprite(b, w, h, yOff, rotBox, bdc);
        }

        PLAP(1);
        // 1b. blob shadows on the ground under Mario and the enemies
        yOffCur = yOff;
        if (hud.visible || bgPlay) captureMario(b, w, h, yOff);
        for (int k = 0; k < nShd; k++)
        {
            const Shd& d = shd[k];
            const float air = (float)std::min(d.air, 80);
            const float halfW = (d.hw + 2.0f) * (1.0f - air / 160.0f);
            const float alpha = 0.55f - 0.25f * air / 80.0f;
            const int gy = d.gy - yOff;
            for (int y = std::max(0, gy); y < std::min(h, gy + 4); y++)
                for (int x = std::max(0, (int)(d.cx - halfW)); x <= std::min(w - 1, (int)(d.cx + halfW)); x++)
                {
                    const float ex = (x - d.cx) / halfW, ey = (y - gy + 0.5f) / 3.5f;
                    const float q = 1.0f - (ex * ex + ey * ey);
                    if (q <= 0) continue;
                    const float k2 = 1.0f - alpha * std::min(1.0f, q * 1.6f);
                    const uint32_t c = b[(size_t)y * w + x];
                    if (((c >> 16) & 255) > 200 && ((c >> 8) & 255) > 130 && (c & 255) < 110) continue;   // coins and gold are never shadowed
                    b[(size_t)y * w + x] = 0xFF000000 | ((uint32_t)(((c >> 16) & 255) * k2) << 16) | ((uint32_t)(((c >> 8) & 255) * k2) << 8) | (uint32_t)((c & 255) * k2);
                }
        }

        PLAP(2);
        // 1c. "missing texture" enemies: the magenta / black checkerboard over the sprite itself
        {
            const uint32_t bk = b[(size_t)1 * w + 1] & 0xFFFFFF;
            for (int k = 0; k < nTex; k++)
            {
                const Box& q = texBox[k];
                for (int y = std::max(0, q.uly - yOff); y < std::min(h, q.lry - yOff + 1); y++)
                    for (int x = std::max(0, q.ulx); x < std::min(w, q.lrx + 1); x++)
                    {
                        if ((b[(size_t)y * w + x] & 0xFFFFFF) == bk) continue;   // keep the backdrop
                        const int cell = ((x - q.ulx) / 4 + (y - (q.uly - yOff)) / 4) & 1;
                        b[(size_t)y * w + x] = cell ? 0xFF000000 : 0xFFFF00FF;
                    }
            }
        }

        const float tm2 = (float)frames;
        PLAP(3);
        // 2. soft drop shadows: anything that is not the flat backdrop casts one, down and right
        const uint32_t bd = b[(size_t)1 * w + 1] & 0xFFFFFF;
        for (size_t i = 0; i < n; i++) mask[i] = ((b[i] & 0xFFFFFF) != bd) ? 1 : 0;
        for (int y = 2; y < h; y++)
            for (int x = 2; x < w; x++)
            {
                size_t i = (size_t)y * w + x;
                if (mask[i]) continue;
                int k = 0;
                if (mask[i - (size_t)w - 1]) k = 2;
                else if (mask[i - 2 * (size_t)w - 2] || mask[i - (size_t)w - 2] || mask[i - 2 * (size_t)w - 1]) k = 1;
                if (k)
                {
                    uint32_t c = b[i];
                    int num = (k == 2) ? 9 : 12;   // out of 16
                    uint32_t r = (((c >> 16) & 255) * num) >> 4, g = (((c >> 8) & 255) * num) >> 4, bl = ((c & 255) * num) >> 4;
                    b[i] = 0xFF000000 | (r << 16) | (g << 8) | bl;
                }
            }


        PLAP(4);
        // 2b. a detailed backdrop: replaces the flat colour behind everything (tables built once, cheap per frame)
        {
            const bool sky = (int)(bd & 255) > (int)((bd >> 16) & 255) + 50;
            if (sky || bgPlay)
            {
                const int kind = sky ? 0 : (bgArea == 3 ? 2 : (bgArea == 2 ? 1 : 0));   // black level-intro screens get the level's own backdrop
                if (bgTabW != w || bgTabH != h) buildBgTables(w, h);
                const int ws = scrollAbs & ~3, tm = (frames / 3) * 3;
                const int gch = (bd >> 8) & 255, gsh = (bd >> 16) & 255;
                const uint32_t bd24 = bd & 0xFFFFFF;
                const int todQ = (int)(todN * 12) * 13 + (int)(todD * 12), rainQ = (int)(rainFx * 6);
                const long long key = (((long long)(todQ * 8 + rainQ)) << 44) ^ ((long long)kind << 60) ^ ((long long)bgArea << 56) ^ ((long long)(ws >> 2) << 20) ^ (long long)((kind != 0 || bgArea == 0) ? tm : 0) ^ ((long long)w << 40);
                const bool rebuild = (key != bgKey) || bgBuf.size() != n;
                bgKey = key;
                if (bgBuf.size() != n) bgBuf.assign(n, 0);
                if (rebuild) {
                // per-column tables for this frame
                static int h1[1024], h2[1024], rid[1024], tre[1024], pil[1024], ht[1024];
                if (kind == 0 && bgArea != 0)
                    for (int x = 0; x < w; x++)
                    {
                        const float xs1 = x + ws * 0.16f, xs2 = x + ws * 0.34f;
                        h1[x] = (int)(160 + 15 * std::sin(xs1 * 0.022f + 1.3f) + 8 * std::sin(xs1 * 0.057f + 0.4f));
                        h2[x] = (int)(184 + 11 * std::sin(xs2 * 0.03f + 4.0f) + 6 * std::sin(xs2 * 0.09f + 2.0f));
                        rid[x] = (int)(std::fabs(std::sin(xs1 * 0.35f)) * 16);
                        const int cell = (int)std::floor(xs2 / 16.0f);
                        tre[x] = ((hsh(cell, 5) & 3) == 0) ? (int)((xs2 - (cell * 16 + 8)) * 4) : 9999;   // dx*4, or none
                    }
                if (kind == 1)
                    for (int x = 0; x < w; x++)
                    {
                        const float xt = x + ws * 0.7f;
                        ht[x] = (int)((hsh((int)std::floor(xt / 12.0f), 1) & 15) * (1.0f - std::fabs(std::fmod(xt, 12.0f) - 6.0f) / 6.0f)) + 4;
                    }
                if (kind == 2)
                    for (int x = 0; x < w; x++)
                    {
                        const int xs = x + (int)(ws * 0.45f);
                        pil[x] = ((xs % 72) + 72) % 72;
                    }
                const int sk = (bgArea == 0) ? 1 : 0;
                const int cs = (int)(ws * 0.10f), cdx = (ws * 4) / 10;
                parRange(h, 12, [&](int ya, int yb)
                {
                for (int y = ya; y < yb; y++)
                {
                    const float t = y / (float)h;
                    const float fl = 1.0f + 0.06f * sinT(tm * 0.17f);
                    for (int x = 0; x < w; x++)
                    {
                        const size_t i = (size_t)y * w + x;
                        int r, g, bl;
                        if (kind == 0)
                        {
                            const uint32_t sb = skyTab[sk][i];
                            r = (sb >> 16) & 255; g = (sb >> 8) & 255; bl = sb & 255;
                            const int cm = cloudTex[(size_t)y * 2048 + (((x + cs) % 2048 + 2048) % 2048)];
                            if (cm) { r += (252 - r) * cm >> 8; g += (252 - g) * cm >> 8; bl += (255 - bl) * cm >> 8; }
                            if (bgArea == 0)
                            {
                                const float cau = sinT(x * 0.21f + tm * 0.05f + sinT(y * 0.17f + tm * 0.04f) * 2.0f) * sinT(y * 0.19f - tm * 0.03f + x * 0.05f);
                                const float cv = std::max(0.0f, cau - 0.62f) * 120.0f;
                                r += (int)(cv * 0.6f); g += (int)cv; bl += (int)cv;
                            }
                            else
                            {
                                if (y >= h1[x])
                                {
                                    const float haze = std::min(1.0f, (y - h1[x]) / 40.0f);
                                    float hr = 124 - 18 * haze, hg = 178 - 8 * haze, hb = 206 - 40 * haze;
                                    const float rg = 1 - rid[x] * 0.0038f;
                                    hr *= rg; hg *= rg; hb *= rg;
                                    if (y < h1[x] + 2) { hr += 40; hg += 30; hb += 20; }
                                    r = (int)hr; g = (int)hg; bl = (int)hb;
                                }
                                if (y >= h2[x])
                                {
                                    const float dk = std::min(1.0f, (y - h2[x]) / 60.0f);
                                    float hr = 90 - 24 * dk, hg = 168 - 40 * dk, hb = 120 - 36 * dk;
                                    if (tre[x] != 9999)
                                    {
                                        const float dx = tre[x] * 0.25f, dy = (float)(y - (h2[x] - 2));
                                        const float d2 = dx * dx + dy * dy;
                                        if (d2 < 30.0f) { hr = 52; hg = 136; hb = 86; if (d2 > 22.0f) { hr -= 14; hg -= 20; hb -= 14; } }
                                    }
                                    if (y < h2[x] + 2) { hr += 30; hg += 30; hb += 20; }
                                    r = (int)hr; g = (int)hg; bl = (int)hb;
                                }
                            }
                        }
                        else if (kind == 1)
                        {
                            const uint32_t ct = caveTex[(size_t)(((y + 8) % 28)) * 192 + ((((x + (int)(ws * 0.5f)) % 192) + 192) % 192)];
                            r = (ct >> 16) & 255; g = (ct >> 8) & 255; bl = ct & 255;
                            if (ct >> 24) { const float p = 0.6f + 0.4f * sinT(tm * 0.06f + (x >> 4)); r = (int)(60 * p); g = (int)(220 * p); bl = (int)(255 * p); }
                            if (y < ht[x]) { r = 6; g = 7; bl = 14; }
                            const float dim = 0.55f + 0.45f * (1.0f - std::fabs(t - 0.5f) * 1.2f);
                            r = (int)(r * dim); g = (int)(g * dim); bl = (int)(bl * dim);
                        }
                        else
                        {
                            const int px2 = pil[x];
                            if (px2 < 20)
                            {
                                r = 38 + (y % 10 == 0 ? -12 : 0) + (int)(30 * t); g = 16; bl = 24;
                                if (px2 < 2) { r += 60; g += 28; bl += 24; }
                            }
                            else if (px2 > 38 && px2 < 54 && y > 46 && y < 110 && (y > 62 || std::abs(px2 - 46) < 8 - (62 - y) * 0.5f))
                            {
                                const float gl = (0.75f + 0.25f * sinT(tm * 0.2f + ((x + (int)(ws * 0.45f)) / 72))) * (1.0f - (y - 46) / 90.0f);
                                r = (int)(255 * gl); g = (int)(140 * gl); bl = (int)(40 * gl);
                                if (std::abs(px2 - 46) < 1 || y % 20 == 0) { r = 30; g = 12; bl = 14; }
                            }
                            else { r = (int)((22 + 90 * t * t) * fl); g = (int)(8 + 22 * t * t); bl = (int)(16 + 8 * t); }
                        }
                        if (kind == 0 && bgArea != 0 && (todN > 0.01f || todD > 0.01f || rainFx > 0.02f))
                        {
                            const float nn = todN, dd = todD, rr = std::min(1.0f, rainFx);
                            r = (int)(r * (1 - 0.72f * nn)); g = (int)(g * (1 - 0.66f * nn)); bl = (int)(bl * (1 - 0.40f * nn));
                            const float hz = 0.35f + 0.65f * (y / (float)h);
                            r += (int)(95 * dd * hz); g += (int)(38 * dd * hz); bl -= (int)(30 * dd * hz);
                            if (rr > 0) { const float gm = 0.55f * rr; r = (int)(r + (118 - r) * gm); g = (int)(g + (128 - g) * gm); bl = (int)(bl + (140 - bl) * gm); }
                            if (nn > 0.3f)
                            {
                                if (y < h * 0.55f && (hsh(x, y + 777) & 255) == 0) { const int sv = (int)(255 * nn); r = std::max(r, sv); g = std::max(g, sv); bl = std::max(bl, sv); }
                                const float mdx = x - w * 0.22f, mdy = y - 38.0f, cdx = x - (w * 0.22f + 4.5f), cdy = y - 36.0f;
                                if (mdx * mdx + mdy * mdy < 64.0f && cdx * cdx + cdy * cdy > 50.0f * (1.0f - 0.0f)) { const float k2 = nn * (1.0f - rr * 0.6f); r += (int)((238 - r) * k2); g += (int)((236 - g) * k2); bl += (int)((200 - bl) * k2); }
                            }
                        }
                        bgBuf[i] = 0xFF000000 | ((uint32_t)std::max(0, std::min(255, r)) << 16) | ((uint32_t)std::max(0, std::min(255, g)) << 8) | (uint32_t)std::max(0, std::min(255, bl));
                    }
                }
                });
                }   // rebuild
                parRange((int)n, 8192, [&](int ia, int ib)
                {
                    for (int i = ia; i < ib; i++)
                    {
                        if (mask[i]) continue;
                        const uint32_t c0 = b[i], bc = bgBuf[i];
                        if ((c0 & 0xFFFFFF) == bd24) { b[i] = bc; continue; }
                        float k = 1.0f;
                        if (gch > 40) k = std::min(1.0f, (float)(((c0 >> 8) & 255) + 1) / (float)(gch + 1));
                        else if (gsh > 40) k = std::min(1.0f, (float)(((c0 >> 16) & 255) + 1) / (float)(gsh + 1));
                        b[i] = 0xFF000000 | ((uint32_t)(((bc >> 16) & 255) * k) << 16) | ((uint32_t)(((bc >> 8) & 255) * k) << 8) | (uint32_t)((bc & 255) * k);
                    }
                });
                // drifting motes / rising embers
                if (kind != 0)
                    for (int n2 = 0; n2 < (kind == 2 ? 28 : 18); n2++)
                    {
                        const float sp = 0.25f + (hsh(n2, 1) & 7) * 0.08f;
                        const float py = h - std::fmod(tm * sp + (hsh(n2, 2) % h), (float)h);
                        const float pxf = (hsh(n2, 3) % w) + sinT(tm * 0.03f + n2) * 7.0f;
                        const int ix = (int)pxf, iy = (int)py;
                        if (ix < 0 || ix >= w || iy < 0 || iy >= h || mask[(size_t)iy * w + ix]) continue;
                        b[(size_t)iy * w + ix] = kind == 2 ? 0xFFFFB040 : 0xFF8AA8D8;
                        if (kind == 2 && iy + 1 < h && !mask[(size_t)(iy + 1) * w + ix]) b[(size_t)(iy + 1) * w + ix] = 0xFFB0481E;
                    }
            }
        }

        PLAP(5);
        // 2c. odd shading: blocks are inflated, glossy and oily; enemies turn into jelly
        {
            if (!shadeReady) buildShadeTables();
            auto shade = [&](int ulx, int uly, int lrx, int lry, bool jelly, int seed)
            {
                const int bw = lrx - ulx + 1, bh = lry - uly + 1;
                const int tmq = frames;
                for (int y = std::max(0, uly); y <= std::min(h - 1, lry); y++)
                    for (int x = std::max(0, ulx); x <= std::min(w - 1, lrx); x++)
                    {
                        const size_t i = (size_t)y * w + x;
                        if (!mask[i]) continue;
                        float lum, add, cr, cg, cb;
                        if (jelly)
                        {
                            const float u = ((x - ulx) + 0.5f) / bw * 2 - 1, v = ((y - uly) + 0.5f) / bh * 2 - 1;
                            lum = 1.14f - 0.40f * (u * u + v * v);
                            const float sx = u + 0.38f, sy = v + 0.48f, q = (sx * sx + sy * sy) * 14.0f;
                            add = q < 6.0f ? std::exp(-q) * 120.0f : 0.0f;
                            const float ph = y * 0.28f + x * 0.12f + tmq * 0.07f + seed;
                            cr = sinT(ph) * 8; cg = sinT(ph + 2.09f) * 8; cb = sinT(ph + 4.18f) * 8;
                            const bool rim = (x > 0 && !mask[i - 1]) || (x < w - 1 && !mask[i + 1]) || (y > 0 && !mask[i - w]) || (y < h - 1 && !mask[i + w]);
                            if (rim) lum *= 0.78f;
                            cb += std::max(0.0f, v) * 8;
                        }
                        else
                        {
                            const int tx = std::min(15, x - ulx), ty = std::min(15, y - uly);
                            lum = shLum[ty * 16 + tx]; add = shAdd[ty * 16 + tx];
                            const float ph = (x + y) * 0.10f + tmq * 0.04f + seed;
                            cr = sinT(ph) * 11; cg = sinT(ph + 2.09f) * 11; cb = sinT(ph + 4.18f) * 11;
                            int band = ((x + scrollAbs) + (y * 4) / 5 - (tmq * 3) / 2) % 170; if (band < 0) band += 170;
                            const int bd2 = std::abs(band - 20);
                            if (bd2 < 10) add += (10 - bd2) * 4.0f;
                        }
                        const uint32_t c = b[i];
                        const float r = ((c >> 16) & 255) * lum + add + cr, g = ((c >> 8) & 255) * lum + add + cg, bl = (c & 255) * lum + add + cb;
                        b[i] = 0xFF000000 | ((uint32_t)std::max(0.0f, std::min(255.0f, r)) << 16) | ((uint32_t)std::max(0.0f, std::min(255.0f, g)) << 8) | (uint32_t)std::max(0.0f, std::min(255.0f, bl));
                    }
            };
            for (const auto& bk : blkList) shade(bk[0], bk[1] - yOff, bk[0] + 15, bk[1] - yOff + 15, false, (bk[2] * 7) & 31);
            for (int k2 = 0; k2 < nShEn; k2++) shade(shEn[k2].ulx, shEn[k2].uly - yOff, shEn[k2].lrx, shEn[k2].lry - yOff, true, k2 * 3);
        }

        fireAndLava(b, w, h, yOff);

        PLAP(6);
        // 3. "AI upscaling": edge-preserving smoothing (kills the pixel dithering), punchier colours
        memcpy(copy.data(), b, n * sizeof(uint32_t));
        static int recipTab[1400];
        if (!recipTab[1]) for (int i = 1; i < 1400; i++) recipTab[i] = 65536 / i;
        parRange(h - 2, 12, [&](int ya, int yb)
        {
            for (int y = 1 + ya; y < 1 + yb; y++)
                for (int x = 1; x < w - 1; x++)
                {
                    const size_t i = (size_t)y * w + x;
                    const uint32_t c = copy[i];
                    const int cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
                    {
                        const uint32_t q0 = copy[i - 1], q1 = copy[i + 1], q2 = copy[i - w], q3 = copy[i + w];
                        auto dd = [&](uint32_t q) { return std::abs((int)((q >> 16) & 255) - cr) + std::abs((int)((q >> 8) & 255) - cg) + std::abs((int)(q & 255) - cb); };
                        if (dd(q0) + dd(q1) + dd(q2) + dd(q3) <= 8)
                        {
                            const int gray = (cr * 77 + cg * 150 + cb * 29) >> 8;
                            const int r2 = std::max(0, std::min(255, gray + (cr - gray) * 5 / 4)), g2 = std::max(0, std::min(255, gray + (cg - gray) * 5 / 4)), b2 = std::max(0, std::min(255, gray + (cb - gray) * 5 / 4));
                            b[i] = 0xFF000000 | ((uint32_t)r2 << 16) | ((uint32_t)g2 << 8) | (uint32_t)b2;
                            continue;
                        }
                    }
                    int wsum = 140, sr = cr * 140, sg = cg * 140, sb = cb * 140;
                    static const int off[8][2] = { { -1, -1 }, { 0, -1 }, { 1, -1 }, { -1, 0 }, { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 } };
                    for (int k = 0; k < 8; k++)
                    {
                        const uint32_t q = copy[(size_t)(y + off[k][1]) * w + (x + off[k][0])];
                        const int qr = (q >> 16) & 255, qg = (q >> 8) & 255, qb = q & 255;
                        const int d = std::abs(qr - cr) + std::abs(qg - cg) + std::abs(qb - cb);
                        const int wt = d < 150 ? (150 - d) : 0;
                        wsum += wt; sr += qr * wt; sg += qg * wt; sb += qb * wt;
                    }
                    const int rc = recipTab[wsum];
                    int r = (int)(((long long)sr * rc) >> 16), g = (int)(((long long)sg * rc) >> 16), bl = (int)(((long long)sb * rc) >> 16);
                    const int gray = (r * 77 + g * 150 + bl * 29) >> 8;
                    r = std::max(0, std::min(255, gray + (r - gray) * 5 / 4));
                    g = std::max(0, std::min(255, gray + (g - gray) * 5 / 4));
                    bl = std::max(0, std::min(255, gray + (bl - gray) * 5 / 4));
                    b[i] = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
                }
        });

        PLAP(7);
        // 4. bloom (half resolution: blur the bright parts and add them back)
        {
            const int w2 = w / 2, h2 = h / 2;
            const size_t n2 = (size_t)w2 * h2;
            if (scratch.size() < n * 3) scratch.assign(n * 3, 0);
            if (bloomTmp.size() < n2 * 3) bloomTmp.assign(n2 * 3, 0);
            std::atomic<int> anyBright{ 0 };
            parRange(h2, 15, [&](int ya, int yb)
            {
                uint16_t* a0 = &scratch[0]; uint16_t* a1 = &scratch[n]; uint16_t* a2 = &scratch[2 * n];
                int found = 0;
                for (int y = ya; y < yb; y++)
                    for (int x = 0; x < w2; x++)
                    {
                        int ar = 0, ag = 0, ab = 0;
                        for (int dy = 0; dy < 2; dy++)
                            for (int dx = 0; dx < 2; dx++)
                            {
                                const uint32_t c = b[(size_t)(2 * y + dy) * w + 2 * x + dx];
                                const int rr = (c >> 16) & 255, gg = (c >> 8) & 255, bb = c & 255;
                                const int luma = (rr * 77 + gg * 150 + bb * 29) >> 8;
                                const int t = std::min(60, std::max(0, luma - 196));
                                if (t) { ar += (rr * t) / 60; ag += (gg * t) / 60; ab += (bb * t) / 60; }
                            }
                        const size_t j = (size_t)y * w2 + x;
                        a0[j] = (uint16_t)(ar >> 2); a1[j] = (uint16_t)(ag >> 2); a2[j] = (uint16_t)(ab >> 2);
                        found |= (ar | ag | ab);
                    }
                if (found) anyBright.store(1);
            });
            if (anyBright.load())
            {
                const int R = 2;
                parRange(3, 1, [&](int c0, int c1)
                {
                    for (int ch = c0; ch < c1; ch++)
                    {
                        uint16_t* a = &scratch[(size_t)ch * n];
                        uint16_t* tmp = &bloomTmp[(size_t)ch * n2];
                        for (int y = 0; y < h2; y++)
                        {
                            int sum = 0;
                            for (int x = -R; x <= R; x++) sum += a[(size_t)y * w2 + std::max(0, std::min(w2 - 1, x))];
                            for (int x = 0; x < w2; x++)
                            {
                                tmp[(size_t)y * w2 + x] = (uint16_t)(sum / (2 * R + 1));
                                sum += a[(size_t)y * w2 + std::min(w2 - 1, x + R + 1)] - a[(size_t)y * w2 + std::max(0, x - R)];
                            }
                        }
                        for (int x = 0; x < w2; x++)
                        {
                            int sum = 0;
                            for (int y = -R; y <= R; y++) sum += tmp[(size_t)std::max(0, std::min(h2 - 1, y)) * w2 + x];
                            for (int y = 0; y < h2; y++)
                            {
                                a[(size_t)y * w2 + x] = (uint16_t)(sum / (2 * R + 1));
                                sum += tmp[(size_t)std::min(h2 - 1, y + R + 1) * w2 + x] - tmp[(size_t)std::max(0, y - R) * w2 + x];
                            }
                        }
                    }
                });
                parRange(h, 16, [&](int ya, int yb)
                {
                    for (int y = ya; y < yb; y++)
                        for (int x = 0; x < w; x++)
                        {
                            const size_t i = (size_t)y * w + x, j = (size_t)std::min(h2 - 1, y / 2) * w2 + std::min(w2 - 1, x / 2);
                            const int sr = scratch[j], sg = scratch[n + j], sb = scratch[2 * n + j];
                            if (!(sr | sg | sb)) continue;
                            const uint32_t c = b[i];
                            int r = (int)((c >> 16) & 255) + sr * 6 / 10;
                            int g = (int)((c >> 8) & 255) + sg * 6 / 10;
                            int bl = (int)(c & 255) + sb * 6 / 10;
                            b[i] = 0xFF000000 | ((uint32_t)std::min(r, 255) << 16) | ((uint32_t)std::min(g, 255) << 8) | (uint32_t)std::min(bl, 255);
                        }
                });
            }
        }

        PLAP(8);
        // 5. "FrameGen": blend in the previous output, so everything leaves a trail
        if (ghostValid)
        {
            // during a lag spike the ghosting gets worse: the old image lingers and smears a little sideways
            const float lagI = lagShow > 0 ? std::min(1.0f, lagShow / 40.0f) : 0.0f;
            const uint32_t wOld = 3 + (uint32_t)(1.0f * lagI), wNew = 8 - wOld;
            const int smear = (int)(0.8f * lagI + 0.5f);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    const size_t i = (size_t)y * w + x;
                    const uint32_t c = b[i], g = ghost[(size_t)y * w + (size_t)std::max(0, x - smear)];
                    uint32_t r = (((c >> 16) & 255) * wNew + ((g >> 16) & 255) * wOld) >> 3;
                    uint32_t gg = (((c >> 8) & 255) * wNew + ((g >> 8) & 255) * wOld) >> 3;
                    uint32_t bb = ((c & 255) * wNew + (g & 255) * wOld) >> 3;
                    b[i] = 0xFF000000 | (r << 16) | (gg << 8) | bb;
                }
        }
        memcpy(ghost.data(), b, n * sizeof(uint32_t));
        ghostValid = true;

        PLAP(9);
        // 6. camera: zoom punches, the heartbeat, screen shake
        float heartI = 0;
        if (heart)
        {
            heartPhase = (heartPhase + 1) % 56;
            heartI = bump(heartPhase, 0, 10) + 0.65f * bump(heartPhase, 15, 24);
            heartI = std::min(1.0f, heartI);
        }
        else heartPhase = 0;
        const float camB = camBug > 0 ? 0.32f + 0.08f * std::sin(camBug * 0.21f) : 0.0f;
        const float zoom = 1.0f + zoomPunch + 0.014f * heartI + camB + zoomExtra;
        const float puMix = std::min(1.0f, zoomExtra * 6.0f);
        int shx = 0, shy = 0;
        if (shake > 0.3f)
        {
            shx = (int)(rnd() % 3) - 1; shy = (int)(rnd() % 3) - 1;
            shx *= (int)std::ceil(shake / 2); shy *= (int)std::ceil(shake / 2);
        }
        if (zoom > 1.0005f || shx || shy)
        {
            memcpy(copy.data(), b, n * sizeof(uint32_t));
            const float cx = w / 2.0f + ((float)puCx - w / 2.0f) * puMix, cy = h / 2.0f + ((float)(puCy - yOffCur) - h / 2.0f) * puMix;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    float sx = cx + (x - cx) / zoom + shx, sy = cy + (y - cy) / zoom + shy;
                    sx = std::max(0.0f, std::min((float)(w - 1) - 0.001f, sx));
                    sy = std::max(0.0f, std::min((float)(h - 1) - 0.001f, sy));
                    const int ix = (int)sx, iy = (int)sy;
                    const int fx = (int)((sx - ix) * 256), fy = (int)((sy - iy) * 256);
                    const uint32_t p00 = copy[(size_t)iy * w + ix], p10 = copy[(size_t)iy * w + ix + 1];
                    const uint32_t p01 = copy[(size_t)(iy + 1) * w + ix], p11 = copy[(size_t)(iy + 1) * w + ix + 1];
                    uint32_t out = 0xFF000000;
                    for (int s2 = 0; s2 <= 16; s2 += 8)
                    {
                        const int a0 = (int)((p00 >> s2) & 255) * (256 - fx) + (int)((p10 >> s2) & 255) * fx;
                        const int a1 = (int)((p01 >> s2) & 255) * (256 - fx) + (int)((p11 >> s2) & 255) * fx;
                        out |= (uint32_t)(((a0 * (256 - fy) + a1 * fy) >> 16) & 255) << s2;
                    }
                    b[(size_t)y * w + x] = out;
                }
        }

        PLAP(10);
        // 7. vignette, heartbeat tint, flashes
        if (bgPlay && bgArea == 0)   // underwater: the whole picture ripples gently
        {
            memcpy(copy.data(), b, n * sizeof(uint32_t));
            for (int y = std::max(0, 33 - yOff); y < h; y++)
            {
                const float sh = sinT(y * 0.11f + frames * 0.07f) * 1.5f + sinT(y * 0.047f - frames * 0.03f) * 0.9f;
                for (int x = 0; x < w; x++)
                {
                    float sx = x + sh; sx = std::max(0.0f, std::min((float)(w - 1) - 0.001f, sx));
                    const int ix = (int)sx, fx = (int)((sx - ix) * 256);
                    const uint32_t p0 = copy[(size_t)y * w + ix], p1 = copy[(size_t)y * w + ix + 1];
                    uint32_t out = 0xFF000000;
                    for (int s2 = 0; s2 <= 16; s2 += 8) out |= (uint32_t)((((p0 >> s2) & 255) * (256 - fx) + ((p1 >> s2) & 255) * fx) >> 8) << s2;
                    b[(size_t)y * w + x] = out;
                }
            }
        }
        if (starFx > 0.01f && !hueLut.size())
        {
            hueLut.resize(360);
            for (int hh = 0; hh < 360; hh++)
            {
                int r, g, bl; hsv(hh / 360.0, 0.85, 1.0, r, g, bl);
                hueLut[(size_t)hh] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        }
        const float starA = 0.27f * starFx;
        const int starOff = (int)(frames * 0.6f);
        const float fireK = fireFxT > 0 ? (fireFxT / 150.0f) * (0.75f + 0.25f * sinT(frames * 0.3f)) : 0.0f;
        const int fr = (int)(flash * flashR + 40 * fireK), fg = (int)(flash * flashG + 14 * fireK), fb = (int)(flash * flashB);
        for (size_t i = 0; i < n; i++)
        {
            const uint32_t c = b[i];
            const uint32_t m = vig[i];
            int r = (int)((((c >> 16) & 255) * m) >> 8), g = (int)((((c >> 8) & 255) * m) >> 8), bl = (int)(((c & 255) * m) >> 8);
            if (heartI > 0.001f)
            {
                const float e = (256 - (int)m) / 106.0f;   // 0 in the middle, 1 at the corners
                r += (int)(heartI * (e * 130.0f + 10.0f));
                g = (int)(g * (1.0f - 0.35f * heartI * (e + 0.2f)));
                bl = (int)(bl * (1.0f - 0.35f * heartI * (e + 0.2f)));
            }
            if (starA > 0.002f)
            {
                const uint32_t hc = hueLut[(size_t)(((int)(i % (size_t)w) * 1 + (int)(i / (size_t)w) * 2 + starOff) % 360)];
                r += (int)((((int)((hc >> 16) & 255)) - r) * starA); g += (int)((((int)((hc >> 8) & 255)) - g) * starA); bl += (int)((((int)(hc & 255)) - bl) * starA);
            }
            r += fr; g += fg; bl += fb;
            b[i] = 0xFF000000 | ((uint32_t)std::max(0, std::min(255, r)) << 16) | ((uint32_t)std::max(0, std::min(255, g)) << 8) | (uint32_t)std::max(0, std::min(255, bl));
        }

        PLAP(11);
        if (glitchT > 0) { glitchFrame(b, w, h); glitchT--; }

        // effects decay with game frames
        zoomPunch *= 0.84f; if (zoomPunch < 0.0008f) zoomPunch = 0;
        shake *= 0.80f; if (shake < 0.2f) shake = 0;
        flash *= 0.86f; if (flash < 0.02f) flash = 0;
    }

    //-----------------------------------------------------------------
    // Overlay at window resolution
    //-----------------------------------------------------------------
    void drawOverlay(int ow, int oh, int gw, int gh, bool showBars)
    {
        canvas.resize(ow, oh);
        canvas.clear();
        sc = std::min(ow / (double)gw, oh / (double)gh);
        vx = (ow - gw * sc) / 2.0;
        vy = (oh - gh * sc) / 2.0;
        gW = gw; gH = gh;

        const bool launcher = launcherActive();
        if (!launcher)
        {
            if (!modalActive()) { drawTrail(); drawMarkers(); }
            drawSparks();
            drawConfetti();
            if (wasted) drawWasted();
            drawRain();
            drawWaterFx();
            drawFireAura();
            drawExtras();
            drawHat();
            drawXTexts();
            if (hud.visible) { drawHud(); drawEvent(); drawComboMeter(); drawBoss(); }
            if (!modalActive()) { drawFriend(); drawCornerAd(); }
            if (showBars) drawBars();
            drawLag();
            if (!modalActive())
            {
                drawBanner();
                drawBugToast();
                drawAchievement();
            }
        }
        if (modalActive()) drawModal(launcher);
    }

    // test hooks
    int debugAchievements() const { return unlockedCount; }
    bool debugUnlocked(int a) const { return unlocked[a]; }
    int debugTutorials() const { return tutorialsShown; }
    const char* debugModalTitle() const { return modals.empty() ? "" : modals.front().title.c_str(); }
    int debugModalId() const { return modals.empty() ? -1 : modals.front().id; }
    void debugBanner(const char* t) { showBanner(t, argb(255, 255, 214, 102)); }
    void debugConfetti() { burst(100, 0); }
    void debugLag() { lagShow = 40; lagPing = 487; }
    void debugWasted(bool w) { wasted = w; }
    void debugPop(int a) { popQueue.push_back(a); }
    int debugPopAge() const { return popAge; }
    bool debugPopActive() const { return popActive; }
    bool debugAlwaysTex = false;
    void debugLevelStart(int idx, int area) { enterCount++; liveLevelStart(idx, area); }
    void debugFinish(int idx) { finishLevel(idx); }
    void debugSetCoins(int c) { pCoins = c; }
    int debugTrail() const { return (int)trail.size(); }
    int debugMarks() const { return nMarks; }
    int debugShadows() const { return nShd; }
    void debugLoot() { lootBox(); }
    void debugIdle() { Modal m; m.id = M_IDLE; m.title = "Are you still here?"; m.lines = { "x" }; m.buttons = { "I'm still here" }; m.minFrames = 20; m.countdown = 3600; pushModal(m); }
    void debugDrawFrame(int ow, int oh, int gw, int gh) { drawOverlay(ow, oh, gw, gh, true); }
    void debugAdvancePop(int n) { for (int i = 0; i < n; i++) advanceTime(); }

    Canvas canvas;

private:
    static const int POP_LIFE = 232;

    struct BugToast { std::string text, sub; int age = 0, life = 0; } bugToast;
    struct Banner { std::string text, sub; u32 color = 0; int age = 0, life = 0; int combo = 0; } banner;
    struct Piece { float x, y, vx, vy; u32 color; int age; float size; };

    HDFont font;
    std::deque<Modal> modals;
    std::vector<std::pair<int, Modal>> reminders;
    std::deque<int> popQueue;
    int popAch = 0, popAge = 0;
    bool popActive = false;
    std::vector<Piece> confetti;
    std::vector<Cmd> cmds;
    int sfxMask = 0;
    bool snapDue = false, snapClear = false;
    bool unlocked[A_COUNT] = {};
    int unlockedCount = 0, tutorialsShown = 0, tutorialsDismissed = 0;
    std::vector<std::string> seenTutorials;

    int frames = 0, playFrames = 0, jumps = 0, runFrames = 0, idle = 0, deaths = 0, coinEvents = 0, lootCount = 0;
    int combo = 0, lastStompFrame = -1000, stompCount = 0, deathCoins = 0, enemies = 0;
    bool seenPlay = false, prevValid = false, hasBeenBig = false, heart = false, wasted = false;
    bool pA = false, pR = false, pL = false, pD = false, pB = false, pS = false;
    int pCoins = 0, pStored = 0, pStatus = 0, pGes = 0, pTime = 0, pWorld = 0, pLevel = 0, pArea = 0, pStar = 0;
    int heartPhase = 0;
    int curLevel = -1;

    // --- cached tables for the backdrop and the shading ---
    int bgTabW = 0, bgTabH = 0; long long bgKey = -1; std::vector<uint32_t> bgBuf;
    std::vector<uint32_t> skyTab[2], caveTex;
    std::vector<uint8_t> cloudTex;
    bool shadeReady = false;
    float shLum[256], shAdd[256];
    static float sinT(float x)
    {
        static float tab[4096]; static bool init = false;
        if (!init) { for (int i = 0; i < 4096; i++) tab[i] = std::sin(i * 6.28318530718f / 4096.0f); init = true; }
        int i = (int)(x * (4096.0f / 6.28318530718f));
        return tab[i & 4095];
    }
    void buildShadeTables()
    {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++)
            {
                const float u = (x + 0.5f) / 16 * 2 - 1, v = (y + 0.5f) / 16 * 2 - 1;
                const float m2 = std::max(std::fabs(u), std::fabs(v));
                shLum[y * 16 + x] = 1.12f - 0.40f * m2 * m2 * m2;
                const float sx = u + 0.40f, sy = v + 0.42f;
                shAdd[y * 16 + x] = std::exp(-(sx * sx + sy * sy) * 10.0f) * 70.0f;
            }
        shadeReady = true;
    }
    void buildBgTables(int w, int h)
    {
        bgTabW = w; bgTabH = h;
        for (int v = 0; v < 2; v++)
        {
            skyTab[v].assign((size_t)w * h, 0);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    const float t = y / (float)h;
                    float r = 66 + 104 * t, g = 122 + 90 * t, bl = 236 + 19 * t;
                    if (v == 1) { r *= 0.55f; g *= 0.85f; bl *= 0.95f; }
                    const float dsx = x - w * 0.78f, dsy = y - 34.0f, gl = std::exp(-(dsx * dsx + dsy * dsy) / 6050.0f);
                    r += 70 * gl; g += 52 * gl; bl += 6 * gl;
                    skyTab[v][(size_t)y * w + x] = ((uint32_t)std::min(255.0f, r) << 16) | ((uint32_t)std::min(255.0f, g) << 8) | (uint32_t)std::min(255.0f, bl);
                }
        }
        cloudTex.assign((size_t)2048 * h, 0);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < 2048; x++)
            {
                const float cn = vnoise(x / 36.0f, y / 18.0f) * 0.65f + vnoise(x / 15.0f + 7, y / 8.0f) * 0.35f;
                const float band = std::max(0.0f, 1.0f - std::fabs(y - 82.0f) / 58.0f);
                cloudTex[(size_t)y * 2048 + x] = (uint8_t)(std::max(0.0f, std::min(1.0f, (cn - 0.50f) / 0.20f)) * band * 0.6f * 255);
            }
        caveTex.assign(192 * 28, 0);
        for (int y = 0; y < 28; y++)
            for (int x = 0; x < 192; x++)
            {
                const int yy = y;   // y + 8 already applied by the caller
                const int row = yy / 14, off = (row & 1) * 12;
                const int col = ((x + off) / 24) % 8 + row * 8, bx = (x + off) % 24, by = yy % 14;
                const int hv = hsh(col, row) & 31;
                int r = 22 + (int)(hv * 0.4f), g = 26 + (int)(hv * 0.5f), bl = 46 + (int)(hv * 0.9f);
                uint32_t flag = 0;
                if (bx < 1 || by < 1) { r = 8; g = 10; bl = 20; }
                else if (by == 1) { r += 16; g += 18; bl += 26; }
                
                caveTex[(size_t)y * 192 + x] = (flag << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
    }
    // friends, events, boss, weather
    struct FriendToast { std::string name, msg; int age = 0, life = 0; u32 col = 0; } frd;
    int evType = -1, evLeft = 0, evTotal = 0, evCool = 1200;
    int bossHp = 0, bossMax = 0, bossHold = 0; double bossDisp = 0; bool bossOn = false;
    int rainLeft = 0; float rainFx = 0, todN = 0, todD = 0;
    double dispScore = 0; int lastHudCoins = -1, coinPulse = 0;
    int enterCount = 0, passTier = 0, lastWellness = 0, adCount = 0;
    bool cloudShown = false, tosShown = false, plusShown = false;
    bool deathPending = false;
    std::string wastedText = "WASTED";
    int lastWord[24] = {};      // index + 1 of the last word used per word set

    // world overlays (all in game pixels; y is the NES scanline unless noted)
    struct Shd { int cx, gy, hw, air; };
    Shd shd[8]; int nShd = 0;
    struct Marker { int cx, top, kind; const char* label; };
    Marker marks[8]; int nMarks = 0;
    std::vector<std::pair<float, float>> trail;   // absolute x, scanline y
    int scrollAbs = 0, plAbsX = 0, plMidY = 0, plUlx = 0, plUly = 0, plLrx = 0, plLry = 0;
    int yOffCur = 0;
    int goalCol = -1, goalKind = 0;
    char distLabel[48] = "OBJECTIVE";
    bool goalMarkOn = false; int goalMarkKind = 0, goalMarkAbsX = 0, goalMarkTop = 0;
    struct BugFx { int type, slot, left, total, y0, id; };
    std::vector<BugFx> bugs;
    bool forceBug = false;
    int lastBugFrame = -100000, camBug = 0, invertLeft = 0;
    bool texSeen[6] = {}, texSlot[6] = {}; float texP[6][4] = {};
    // power-up effects, star, fire, flag, kills, bugs, corner ad
    int puT = -1; double puCx = 128, puCy = 120; float zoomExtra = 0;
    int fireFxT = 0, flagFxT = 0, speedFrames = 0, glitchT = 0, glitchTotal = 1;
    float starFx = 0; bool flagReached = false, climbing = false, titleHideHud = false;
    int killCount[KT_COUNT] = {};
    bool pDef[6] = {}, pFl[6] = {}; int pIdK[6] = {};
    int nFire = 0; Box fireSrc[12];
    int jumbleSlot = -1, jumbleLeft = 0; Box jumbleBox = { 0, 0, 0, 0 };
    int rotSlot = -1, rotLeft = 0; double rotAng = 0; Box rotBox = { 0, 0, 0, 0 };
    struct Brk { int absX, y, left; };
    std::vector<Brk> brks;
    Box actBox[6]; int nAct = 0;   // every live enemy / platform slot
    struct CornerAd { bool on = false; int age = 0, page = 0, corner = 0; bool mic = false; std::string brand, tag; } cad;
    struct XText { double x, y; std::string s; double size; int align; };
public:
    std::vector<XText> xtexts;
    bool introScreen = false, titleScreen = false;
    int speedMult() const { return speedFrames > 0 ? 3 : 1; }
    void startGlitch(int frames) { glitchT = glitchTotal = std::max(1, frames); }
private:
    Box texBox[6]; int nTex = 0;
    Box shEn[8]; int nShEn = 0;
    std::vector<std::array<int, 3>> blkList;
    int bgArea = 1; bool bgPlay = false;
    struct Spark { float x, y, vx, vy; int age, life; u32 color; };
    std::vector<Spark> sparks;
    struct FText { float x, y; int age, life; std::string s; u32 color; };
    std::vector<FText> ftexts;

    // fx
    float zoomPunch = 0, shake = 0, flash = 0;
    int flashR = 255, flashG = 255, flashB = 255;
    int hitStop = 0, lagFrames = 0, lagCooldown = 200, lagShow = 0, lagPing = 400;
    uint32_t rng = 0x12345678u;

    std::vector<uint16_t> scratch, tmpRow, bloomTmp;
    std::vector<uint32_t> hueLut;
    std::vector<uint8_t> mask;
    std::vector<uint32_t> ghost, copy, vig;
    bool ghostValid = false;

    double sc = 3, vx = 0, vy = 0;
    int gW = 256, gH = 240;

    //--- helpers ---
    uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
    static float bump(int t, int a, int b)
    {
        if (t < a || t > b) return 0.0f;
        return std::sin((float)(t - a) / (float)(b - a) * 3.14159265f);
    }

    void buildVignette(int w, int h)
    {
        vig.assign((size_t)w * h, 256);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                double dx = (x - w / 2.0) / (w / 2.0), dy = (y - h / 2.0) / (h / 2.0);
                double d = std::sqrt(dx * dx * 0.7 + dy * dy * 0.7);
                double t = std::max(0.0, d - 0.45) / 0.75;
                double k = 1.0 - 0.34 * t * t;
                vig[(size_t)y * w + x] = (uint32_t)std::max(150.0, std::min(256.0, 256.0 * k));
            }
    }

    void unlock(int a)
    {
        if (unlocked[a]) return;
        unlocked[a] = true;
        unlockedCount++;
        xp += achTable()[a].xp * ((evType == 2 && evLeft > 0) ? 2 : 1);
        popQueue.push_back(a);
        if (unlockedCount == 5) unlock(A_HUNTER);
    }

    void pushModal(const Modal& m) { if (popups) { if (modals.empty()) hits.clear(); modals.push_back(m); } }
    void pushFront(const Modal& m) { if (popups) { hits.clear(); modals.push_front(m); } }

public:
    // mouse: clickable buttons and the ad close button
    struct HitR { double x0, y0, x1, y1; int id; };
    std::vector<HitR> hits;
    double mouseX = -100, mouseY = -100;
    double selX = 0, selW = 0;
    void mouseEvent(double wx, double wy, bool click)
    {
        mouseX = (wx - vx) / sc; mouseY = (wy - vy) / sc;
        if (!modalActive() && cad.on)
        {
            if (click && !cad.mic && mouseX >= cadX.x0 && mouseX <= cadX.x1 && mouseY >= cadX.y0 && mouseY <= cadX.y1) { cad.on = false; unlock(A_AD); }
            return;
        }
        if (!modalActive() || launcherActive()) return;
        Modal& m = modals.front();
        for (const HitR& h : hits)
        {
            if (mouseX < h.x0 || mouseX > h.x1 || mouseY < h.y0 || mouseY > h.y1) continue;
            if (!click) { if (h.id >= 0 && h.id < (int)m.buttons.size()) m.sel = h.id; return; }
            if (m.progressFrames > 0 || m.id == M_SLEEP) return;
            if (m.id == M_AD) { if (m.age >= 6) finishModal(h.id == 100 ? 0 : 1); return; }
            if (h.id >= 0 && h.id < (int)m.buttons.size() && m.age >= m.minFrames) { hits.clear(); finishModal(h.id); }
            return;
        }
        if (click && m.id == M_SLEEP && m.age >= m.minFrames) finishModal(0);
    }
    HitR cadX = { 0, 0, 0, 0, 0 };
    bool wantCursor() const { return (modalActive() && !launcherActive()) || cad.on; }

    int tutorialsQueued() const
    {
        int n = 0;
        for (auto& m : modals) if (m.id == M_TUT) n++;
        return n;
    }

    void tutorial(const char* key)
    {
        for (auto& s : seenTutorials) if (s == key) return;
        if (!popups) return;
        if (tutorialsQueued() >= 2) return;   // try again later instead of burying the player
        const Tut* t = nullptr;
        for (auto& e : tutorials()) if (strcmp(e.key, key) == 0) t = &e;
        if (t == nullptr) return;
        seenTutorials.push_back(key);
        tutorialsShown++;
        Modal m; m.id = M_TUT; m.title = t->title;
        for (auto l : t->lines) m.lines.push_back(l);
        m.buttons = { "Got it", "Remind me later" }; m.faint = { false, true }; m.minFrames = 40;
        char f[64]; snprintf(f, sizeof f, "Tip %d", tutorialsShown);
        m.footer = f;
        pushModal(m);
    }

    void seeEnemy(int id)
    {
        const char* k = nullptr;
        switch (id)
        {
        case 0x06: k = "goomba"; break;
        case 0x00: k = "koopa"; break;
        case 0x03: k = "redkoopa"; break;
        case 0x02: k = "buzzy"; break;
        case 0x12: k = "spiny"; break;
        case 0x11: k = "lakitu"; break;
        case 0x0d: k = "piranha"; break;
        case 0x08: case 0x33: k = "bullet"; break;
        case 0x0e: case 0x0f: case 0x10: k = "para"; break;
        case 0x0a: case 0x0b: case 0x14: k = "cheep"; break;
        case 0x0c: k = "podoboo"; break;
        case 0x07: k = "bloober"; break;
        case 0x05: k = "hammer"; break;
        case 0x2d: k = "bowser"; break;
        case 0x15: k = "flame"; break;
        case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: k = "firebar"; break;
        case 0x32: k = "spring"; break;
        case 0x2f: k = "vine"; break;
        default: break;
        }
        if (k) tutorial(k);
    }

    //--- effects ---
    enum { W_STOMP, W_DOUBLE, W_TRIPLE, W_RAMPAGE, W_SMACK, W_BRICK, W_POWER, W_ONEUP, W_HURT, W_COIN, W_STAR, W_FLAG,
           W_BUMP, W_ITEM, W_FIRE, W_WASTED, W_COUNT };
    int lastFireWord = -1000;

    /** A random phrase from a set, never the same one twice in a row. */
    const char* pickWord(int set)
    {
        static const std::vector<const char*> W[W_COUNT] = {
            { "Brutal!", "Fantastic!", "Splendid!", "Savage!", "Stylish!", "Flawless!", "Ruthless!", "Squashed!", "Deleted!", "Clean!", "Nasty!", "Boom!", "Gotcha!", "Get Rekt!",
              "Flattened!", "Pancaked!", "Yeeted!", "Sent Home!", "Uninstalled!", "Patch Notes: Nerfed", "Ctrl+Alt+Defeat!", "Stomp-o-matic!", "Footwork!", "Sole Survivor!",
              "Heavy Boots!", "Crushed It!", "Mushroom Kingdom Justice!", "No Hard Feelings!", "Booted!", "Rest In Pieces!", "Terms Violated!", "Downsized!", "Hard Reset!",
              "Cease & Desist!", "Eviction Notice!", "Sat On It!", "Gravity Wins!", "Bye Bye!", "Went Splat!", "That Is Gonna Leave A Mark!", "Absolutely Not!", "Delivered!",
              "Free Real Estate!", "Overqualified!", "Tactical Jump!", "Pressure Applied!", "Ten Out Of Ten!", "Bean Counted!", "Footnote!", "Stomped On!", "Trampled!", "Next!" },
            { "Double Kill!", "Two for One!", "Doubled Up!", "Back to Back!", "Combo x2!", "Twice As Nice!", "Buy One Get One!", "Dynamic Duo!", "Pair of Boots!", "Two-Step!",
              "Encore!", "Seconds Please!", "Double Trouble!", "Twofer!", "Another One!" },
            { "Triple Kill!", "Hat Trick!", "Triple Threat!", "Combo x3!", "Three In A Row!", "Trifecta!", "Third Time's Charm!", "Hot Streak!", "Three-peat!", "Trio Cleared!",
              "Triple Stomp!", "Tri-umph!", "Treble!" },
            { "RAMPAGE!", "UNSTOPPABLE!", "KILLING SPREE!", "GODLIKE!", "MEGA KILL!", "DOMINATING!", "LEGENDARY!", "COMBO MASTER!", "MONSTER STOMP!", "BEYOND GODLIKE!",
              "NO SURVIVORS!", "ALL-STAR!", "WRECKING CREW!", "ABSOLUTE UNIT!", "CALL AN AMBULANCE!", "TOO EASY!", "SOMEONE STOP HIM!", "WORLD TOUR!", "CARNAGE!" },
            { "Wham!", "Kapow!", "Thwack!", "Bonk!", "Strike!", "Smack!", "Whomp!", "Clang!", "Direct Hit!", "Bam!", "Nice Kick!", "Shell Shocked!", "Spin Cycle!", "Pinball!",
              "Bowling!", "Ricochet!", "Slapshot!", "Fore!", "Shell Game!", "Kicked!" },
            { "Smashed!", "Shattered!", "Demolition!", "Crumbled!", "Property Damage!", "Wrecked!", "Rubble!", "Brick Break!", "Home Renovation!", "Wall Down!", "Crumbs!",
              "Insurance Claim!", "Structural Failure!", "Demolition Derby!", "Not Load-Bearing!", "Kool-Aid Man!", "Smashing!", "Gone!", "Debris!" },
            { "POWER UP!", "LEVEL UP!", "Glow Up!", "Upgraded!", "Buffed!", "Bigger!", "Mushroom Mode!", "Super Size!", "XL!", "Growth Spurt!", "Now With 100% More Mario!", "Stats Up!",
              "Evolution!", "Biggie Sized!", "Premium Plumber!", "Plus Size!", "Maximum Mario!", "Grew On Me!", "New Phone Who Dis!", "Expanded Edition!" },
            { "1-UP!", "EXTRA LIFE!", "Second Chance!", "Respawn Token!", "Life Hack!", "Bonus Life!", "Continue?", "Free Retry!", "Spare Mario!", "Backup Saved!", "Cat Has Nine Lives!",
              "Life Insurance!", "Plot Armor+!", "Mulligan!", "Extra Plumber!", "Reserve Life!", "Lucky Green!", "Resurrection Pending!" },
            { "Ouch!", "Oof!", "That Hurt!", "Critical Hit!", "Damage Taken!", "Rough!", "Ow!", "Not Great!", "Downgraded!", "Shrinkflation!", "Size Matters!", "Hit Points Down!",
              "Painful!", "Careful!", "Walked Into That One!", "Bruised!", "Ctrl+Z Please!", "That Tickled!", "Hurt Locker!", "Stat Loss!", "Tiny Mistake!" },
            { "Cha-ching!", "Money!", "Pay Day!", "Stonks!", "Cashed Out!", "Rich!", "Big Spender!", "Coin Spree!", "Shiny!", "Gold Rush!", "Make It Rain!", "Treasure!", "Currency!",
              "Bank Run!", "In The Black!", "Tax Free!", "Gold Digger!", "Pocket Full!", "Loose Change!", "Compound Interest!", "Dividends!", "Jackpot!" },
            { "INVINCIBLE!", "RAINBOW MODE!", "UNTOUCHABLE!", "GOD MODE!", "Main Character!", "STARMAN!", "DISCO FEVER!", "UNSTOPPABLE!", "PRISMATIC!", "Immune!", "Shiny Mario!",
              "Cheat Codes Active!", "Big Energy!", "Hold My Star!", "Sparkle Time!", "Legally Distinct From Cheating!" },
            { "VICTORY!", "LEVEL CLEAR!", "Winner Winner!", "GG!", "Flawless Victory!", "Easy!", "Course Complete!", "Flag Captured!", "Pole Position!", "Mission Accomplished!",
              "That's A Wrap!", "Another Day Another Pole!", "Slid Right In!", "Nailed It!", "Touchdown!", "Checkpoint Reached!", "Gold Medal!", "Rated E For Excellent!", "Next Level Unlocked!" },
            { "Bonk!", "Thud!", "Ow, Head!", "Knock Knock!", "Headache!", "Skull Meets Block!", "Hard Hat Required!", "Who's There?", "Wall Check!", "Ceiling Tested!", "Noggin!",
              "Door Knocker!", "Head First!", "Bump!", "Concussion Pending!" },
            { "Surprise!", "Mystery!", "Loot!", "Ooh, Shiny!", "Drop!", "Gift!", "Delivery!", "Special Delivery!", "What's In The Box?", "Unboxing!", "Spoilers!", "Free Sample!", "Prize!",
              "Contents May Vary!", "Mystery Meat!", "Reward!" },
            { "Fire!", "Flame On!", "Hot!", "Pyro!", "Spicy!", "Hot Potato!", "Fireball!", "Burn!", "Scorched!", "Extra Crispy!", "Too Hot To Handle!", "Barbecue!", "Light It Up!",
              "Fire In The Hole!", "Toasty!", "Flambe!", "Heat Wave!" },
            { "WASTED", "YOU DIED", "SKILL ISSUE", "GAME OVER?", "TRY AGAIN", "RIP", "MISSION FAILED", "DEFEATED", "OOPS", "GAME OVER (NOT REALLY)", "LAG DID THIS", "PLUMBING ERROR",
              "NOT LIKE THIS", "UNALIVED", "GIT GUD", "THAT HAPPENED", "REQUIRES REVIVAL", "PRESS F" }
        };
        const std::vector<const char*>& v = W[set];
        int i = (int)(rnd() % (uint32_t)v.size());
        if (i + 1 == lastWord[set]) i = (i + 1) % (int)v.size();
        lastWord[set] = i + 1;
        return v[(size_t)i];
    }

    void finishLevel(int idx)
    {
        if (idx < 0 || idx >= 32) return;
        const bool first = !unlocked[A_FINISH0 + idx];
        unlock(A_FINISH0 + idx);
        if (!first || !popups) return;
        // end of a world: the DLC pitch
        if (idx % 4 == 3 && idx < 31)
        {
            Modal d; d.id = M_WORLD9; d.title = "World 9 is here!";
            d.lines = { "Continue the adventure with the Mushroom Kingdom Reloaded expansion.", "Available now for $4.99." };
            d.buttons = { "Buy DLC", "Not now" }; d.faint = { false, true }; d.minFrames = 60; d.accent = argb(255, 244, 114, 182);
            reminders.push_back({ 900, d });
        }
    }

    void coinFx()
    {
        const float x = (float)((plUlx + plLrx) / 2), y = (float)(plUly - yOffCur) - 6;
        for (int i = 0; i < 7; i++)
        {
            Spark p;
            const float a = 3.14159265f * (1.15f + 0.7f * (i / 6.0f));   // fan upwards
            const float sp = 0.7f + (rnd() % 60) / 100.0f;
            p.x = x; p.y = y; p.vx = std::cos(a) * sp; p.vy = std::sin(a) * sp - 0.2f;
            p.age = 0; p.life = 22 + (int)(rnd() % 10);
            p.color = (i % 3 == 0) ? argb(255, 255, 255, 220) : argb(255, 255, 214, 70);
            sparks.push_back(p);
        }
        FText t; t.x = x; t.y = y - 4; t.age = 0; t.life = 34; t.s = "+1"; t.color = argb(255, 255, 224, 110);
        ftexts.push_back(t);
        if (sparks.size() > 120) sparks.erase(sparks.begin(), sparks.begin() + (long)(sparks.size() - 120));
        if (ftexts.size() > 12) ftexts.erase(ftexts.begin());
        flash = std::max(flash, 0.07f); flashR = 255; flashG = 220; flashB = 90;
    }

    //--- reading the level (block buffer) ---
    static bool solidMT(int v)
    {
        static const int lo[4] = { 0x10, 0x51, 0x88, 0xC0 };
        return v >= lo[(v >> 6) & 3];
    }
    static int mtAt(const std::function<int(int)>& peek, int absCol, int row)
    {
        absCol &= 31;
        return peek(0x0500 + (absCol >> 4) * 0xD0 + row * 16 + (absCol & 15));
    }
    /** Scanline of the top of the first solid block under a point, or -1 (a pit). */
    static int groundBelow(const std::function<int(int)>& peek, int absX, int feetY)
    {
        const int col = (absX >> 4) & 31;
        const int r0 = std::max(0, (feetY - 32) >> 4);
        for (int r = r0; r < 13; r++)
            if (solidMT(mtAt(peek, col, r))) return 32 + 16 * r;
        return -1;
    }

    void addShadow(const std::function<int(int)>& peek, int ulx, int lrx, int lry)
    {
        if (nShd >= 8 || lrx <= ulx) return;
        const int cx = (ulx + lrx) / 2;
        int gy = groundBelow(peek, scrollAbs + cx, lry);
        if (gy < 0) gy = groundBelow(peek, scrollAbs + ulx + 1, lry);
        if (gy < 0) gy = groundBelow(peek, scrollAbs + lrx - 1, lry);
        if (gy < 0) return;
        Shd d; d.cx = cx; d.gy = gy; d.hw = std::max(5, std::min(16, (lrx - ulx) / 2 + 1)); d.air = std::max(0, gy - lry);
        shd[nShd++] = d;
    }

    void addMarker(int cx, int top, int kind, const char* label)
    {
        if (nMarks >= 8) return;
        marks[nMarks++] = { cx, top, kind, label };
    }

    static const char* dangerLabel(int id)
    {
        switch (id)
        {
        case 0x06: case 0x00: case 0x03: case 0x0e: case 0x0f: case 0x10: return "ENEMY";
        case 0x02: return "ENEMY (HARD)";
        case 0x12: return "DANGER: SPIKES";
        case 0x0d: return "DANGER: BITES";
        case 0x05: return "DANGER: HAMMERS";
        case 0x2d: return "BOSS";
        case 0x11: return "PEST";
        case 0x08: case 0x33: return "INCOMING!";
        case 0x0c: return "HOT!";
        case 0x0a: case 0x0b: case 0x14: return "FISH";
        case 0x07: return "SQUID";
        default: return "DANGER";
        }
    }

    /** Blocks, enemies and fire sources for the shading passes. Runs whenever a level is on screen (also after the axe). */
    void collectShade(const std::function<int(int)>& peek, int om)
    {
        nShEn = 0; blkList.clear(); nFire = 0;
        if (om != 1) { jumbleBox = { 0, 0, 0, 0 }; rotBox = { 0, 0, 0, 0 }; return; }
        scrollAbs = peek(0x071a) * 256 + peek(0x071c);
        const int leftCol = scrollAbs >> 4;
        for (int c = 0; c < 17; c++)
            for (int r = 0; r < 13; r++)
            {
                const int v = mtAt(peek, leftCol + c, r);
                if (v == 0x24 || v == 0x25 || !solidMT(v)) continue;
                blkList.push_back({ { (leftCol + c) * 16 - scrollAbs, 32 + r * 16, v } });
            }
        jumbleBox = { 0, 0, 0, 0 }; rotBox = { 0, 0, 0, 0 };
        nAct = 0;
        for (int i = 0; i < 6; i++)
            if (peek(0x0f + i) && peek(0x03d8 + i) == 0)
            {
                const int bq = 0x04ac + 4 * (i + 1);
                actBox[nAct++] = { peek(bq), peek(bq + 1), peek(bq + 2), peek(bq + 3) };
            }
        for (int i = 0; i < 6; i++)
        {
            if (!peek(0x0f + i) || peek(0x03d8 + i) != 0) continue;
            const int id = peek(0x16 + i), b = 0x04ac + 4 * (i + 1);
            const int ulx = peek(b), uly = peek(b + 1), lrx = peek(b + 2), lry = peek(b + 3);
            if (lrx <= ulx || lry <= uly) continue;
            if (nShEn < 8 && (id < 0x15 || id == 0x2d))
            {
                // the sprite is often taller than its collision box: koopas stand 24 px tall
                const int up = (lry - uly) < 18 ? 8 : 2;
                shEn[nShEn++] = { ulx - 1, uly - up, lrx + 1, lry };
            }
            if (i == jumbleSlot) jumbleBox = { ulx - 6, uly - 10, lrx + 6, lry + 4 };
            if (i == rotSlot) rotBox = { ulx - 8, uly - 12, lrx + 8, lry + 6 };
            if ((id == 0x0c || id == 0x15 || (id >= 0x1b && id <= 0x1f)) && nFire < 12)
            {
                const int r2 = (id >= 0x1b && id <= 0x1f) ? 58 : 10;
                const int cx = (ulx + lrx) / 2, cy = (uly + lry) / 2;
                fireSrc[nFire++] = { cx - r2, cy - r2, cx + r2, cy + r2 };
            }
        }
        for (int fb = 0; fb < 2; fb++)
            if ((peek(0x24 + fb) != 0) && nFire < 12)
            {
                const int b = 0x04ac + 4 * (7 + fb);
                const int cx = (peek(b) + peek(b + 2)) / 2, cy = (peek(b + 1) + peek(b + 3)) / 2;
                if (peek(b + 2) > peek(b)) fireSrc[nFire++] = { cx - 9, cy - 9, cx + 9, cy + 9 };
            }
    }

    /** Everything drawn in the world next to the game: shadows, arrows, the objective trail. */
    void collectWorld(const std::function<int(int)>& peek, int ges, int frame)
    {
        nShd = 0; nMarks = 0;
        scrollAbs = peek(0x071a) * 256 + peek(0x071c);
        plUlx = peek(0x04ac); plUly = peek(0x04ad); plLrx = peek(0x04ae); plLry = peek(0x04af);
        plAbsX = scrollAbs + (plUlx + plLrx) / 2;
        plMidY = (plUly + plLry) / 2;
        if (ges != 8 && ges != 9 && ges != 0x0a && ges != 0x0c) { trail.clear(); return; }

        addShadow(peek, plUlx, plLrx, plLry);

        std::vector<std::array<int, 4>> danger;   // boxes the trail keeps away from
        int powerN = 0;
        bool bossMarked = false, bossNow = false;
        nTex = 0;
        for (int i = 0; i < 6; i++)
        {
            if (peek(0x0f + i) == 0) { texSeen[i] = texSlot[i] = false; continue; }
            if (!texSeen[i])
            {
                texSeen[i] = true;
                const int id0 = peek(0x16 + i);
                texSlot[i] = (id0 < 0x15 || id0 == 0x2d) && ((rnd() % 100) == 0 || debugAlwaysTex);   // 1%: a missing texture
                {
                    const float pw = 0.35f + (rnd() % 30) / 100.0f, ph = 0.35f + (rnd() % 30) / 100.0f;
                    texP[i][0] = (rnd() % 100) / 100.0f * (1.0f - pw); texP[i][1] = (rnd() % 100) / 100.0f * (1.0f - ph);
                    texP[i][2] = texP[i][0] + pw; texP[i][3] = texP[i][1] + ph;
                }
            }
            if (peek(0x03d8 + i) != 0) continue;
            const int id = peek(0x16 + i);
            if (id == 0x2d && !(peek(0x1e + i) & 0x20)) bossNow = true;
            const int b = 0x04ac + 4 * (i + 1);
            const int ulx = peek(b), uly = peek(b + 1), lrx = peek(b + 2), lry = peek(b + 3);
            if (lrx <= ulx || lry <= uly) continue;
            if (texSlot[i] && !(peek(0x1e + i) & 0x20)) {
                const int bw2 = lrx - ulx, bh2 = lry - uly;
                (void)bw2; (void)bh2;
                const int up = (lry - uly < 18) ? 8 : 2;
                texBox[nTex++] = { ulx - 1, uly - up, lrx + 1, lry + 1 };
                unlock(A_TEXTURE);
            }
            if (id == 0x2e)
            {
                static const char* const pl[3] = { "POWER-UP", "FREE STUFF", "GET IT" };
                addMarker((ulx + lrx) / 2, uly, 1, pl[(powerN + curLevel + 3) % 3]);
                powerN++;
                continue;
            }
            if (peek(0x1e + i) & 0x20) continue;   // already defeated
            const bool hostile = id < 0x15 || id == 0x2d || id == 0x33 || (id >= 0x1b && id <= 0x1f);
            if (!hostile) continue;
            if (id == 0x2d && bossMarked) { danger.push_back({ { ulx, uly, lrx, lry } }); continue; }   // Bowser uses two slots: one arrow
            if (id == 0x2d) bossMarked = true;
            addMarker((ulx + lrx) / 2, uly, 0, dangerLabel(id));
            danger.push_back({ { ulx, uly, lrx, lry } });
            static const int shadowIds[] = { 0, 2, 3, 5, 6, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x2d };
            for (int sid : shadowIds) if (sid == id) { addShadow(peek, ulx, lrx, lry); break; }
        }
        bossOn = bossNow;
        if (bossNow) { bossHp = std::max(0, peek(0x0483)); bossMax = std::max(bossMax, bossHp); if (bossHold < 40) bossHold++; }
        else { bossHold = 0; }
        if (!guides) { trail.clear(); nMarks = 0; return; }
        trail.clear();
        // the objective: one fixed indicator, middle right of the screen
        if (goalCol >= 0)
        {
            const int metres = (goalCol * 16 + 8 - plAbsX) / 16;
            if (metres > 0)
            {
                snprintf(distLabel, sizeof distLabel, "%s %d m", goalKind == 2 ? "AXE" : "OBJECTIVE", metres);
                addMarker(gW, 0, 3, distLabel);
            }
        }
        else addMarker(gW, 0, 3, "OBJECTIVE");
    }

    /** The "objective trail": a path through the visible part of the level to the flagpole. */
    void computeTrail(const std::function<int(int)>& peek, const std::vector<std::array<int, 4>>& danger)
    {
        trail.clear();
        goalMarkOn = false;
        const int leftCol = scrollAbs >> 4;
        const int NC = 17, NR = 13;
        int poleCol = -1, poleTop = -1, poleBot = -1;
        for (int c = 0; c < NC && poleCol < 0; c++)
            for (int r = 0; r < 11; r++)
                if (mtAt(peek, leftCol + c, r) == 0x24 && mtAt(peek, leftCol + c, r + 1) == 0x25)
                {
                    poleCol = c; poleTop = r; poleBot = r + 1;
                    while (poleBot + 1 < NR && mtAt(peek, leftCol + c, poleBot + 1) == 0x25) poleBot++;
                    break;
                }
        const int mcol = std::max(0, std::min(NC - 1, (plAbsX >> 4) - leftCol));
        const int mrow = std::max(0, std::min(NR - 1, (plMidY - 32) >> 4));
        if (poleCol >= 0 && mcol >= poleCol) return;   // already at the pole
        int gc, gr;
        if (poleCol >= 0)
        {
            gc = poleCol - 1; gr = poleBot;
            goalMarkOn = true; goalMarkKind = 2; goalMarkAbsX = (leftCol + poleCol) * 16 + 8; goalMarkTop = 32 + poleTop * 16;
        }
        else
        {
            gc = NC - 2; gr = mrow;
            for (int r = 0; r < NR; r++) if (solidMT(mtAt(peek, leftCol + gc, r))) { gr = std::max(0, r - 1); break; }
            if (goalCol >= 0)
            {
                const int metres = std::max(0, (goalCol * 16 - plAbsX) / 16);
                snprintf(distLabel, sizeof distLabel, "%s %d m", goalKind == 2 ? "AXE" : "OBJECTIVE", metres);
                goalMarkOn = true; goalMarkKind = 3; goalMarkTop = 32 + gr * 16;
            }
        }
        if (gc <= mcol && poleCol < 0) return;

        bool blocked[17 * 13];
        for (int c = 0; c < NC; c++)
            for (int r = 0; r < NR; r++)
                blocked[c * NR + r] = solidMT(mtAt(peek, leftCol + c, r));
        for (auto& d : danger)
        {
            const int c0 = ((scrollAbs + d[0]) >> 4) - leftCol - 1, c1 = ((scrollAbs + d[2]) >> 4) - leftCol + 1;
            const int r0 = ((d[1] - 32) >> 4) - 1, r1 = ((d[3] - 32) >> 4) + 1;
            for (int c = std::max(0, c0); c <= std::min(NC - 1, c1); c++)
                for (int r = std::max(0, r0); r <= std::min(NR - 1, r1); r++) blocked[c * NR + r] = true;
        }
        blocked[mcol * NR + mrow] = false;
        blocked[gc * NR + gr] = false;

        // A* over the grid (8 neighbours)
        float cost[17 * 13]; int from[17 * 13]; bool closed[17 * 13];
        for (int i = 0; i < NC * NR; i++) { cost[i] = 1e9f; from[i] = -1; closed[i] = false; }
        const int start = mcol * NR + mrow, goal = gc * NR + gr;
        cost[start] = 0;
        bool found = false;
        for (int iter = 0; iter < NC * NR; iter++)
        {
            int cur = -1; float best = 1e18f;
            for (int i = 0; i < NC * NR; i++)
            {
                if (closed[i] || cost[i] >= 1e8f) continue;
                const float h = std::hypot((float)(i / NR - gc), (float)(i % NR - gr));
                if (cost[i] + h < best) { best = cost[i] + h; cur = i; }
            }
            if (cur < 0) break;
            if (cur == goal) { found = true; break; }
            closed[cur] = true;
            const int cc = cur / NR, cr = cur % NR;
            for (int dc = -1; dc <= 1; dc++)
                for (int dr = -1; dr <= 1; dr++)
                {
                    if (!dc && !dr) continue;
                    const int nc = cc + dc, nr = cr + dr;
                    if (nc < 0 || nc >= NC || nr < 0 || nr >= NR) continue;
                    const int ni = nc * NR + nr;
                    if (blocked[ni] || closed[ni]) continue;
                    if (dc && dr && (blocked[(cc + dc) * NR + cr] || blocked[cc * NR + cr + dr])) continue;
                    float step = (dc && dr) ? 1.5f : (dr ? 1.7f : 1.0f);
                    if (nr >= 11) step += 3.0f;                              // the bottom rows are pits unless solid
                    if (nr > 0 && blocked[nc * NR + nr - 1]) step += 0.4f;   // hugging the underside of blocks
                    if (cost[cur] + step < cost[ni]) { cost[ni] = cost[cur] + step; from[ni] = cur; }
                }
        }
        std::vector<std::pair<float, float>> pts;
        if (found)
        {
            for (int i = goal; i >= 0; i = from[i])
            {
                pts.push_back({ (float)((leftCol + i / NR) * 16 + 8), (float)(32 + (i % NR) * 16 + 8) });
                if (i == start) break;
            }
            std::reverse(pts.begin(), pts.end());
        }
        else
        {
            pts.push_back({ (float)plAbsX, (float)plMidY });
            pts.push_back({ (float)((leftCol + gc) * 16 + 8), (float)(32 + gr * 16 + 8) });
        }
        pts.front() = { (float)plAbsX, (float)plMidY };
        for (int it = 0; it < 2; it++)   // corner cutting: smooth curve
        {
            if (pts.size() < 3) break;
            std::vector<std::pair<float, float>> q;
            q.push_back(pts.front());
            for (size_t i = 0; i + 1 < pts.size(); i++)
            {
                q.push_back({ 0.75f * pts[i].first + 0.25f * pts[i + 1].first, 0.75f * pts[i].second + 0.25f * pts[i + 1].second });
                q.push_back({ 0.25f * pts[i].first + 0.75f * pts[i + 1].first, 0.25f * pts[i].second + 0.75f * pts[i + 1].second });
            }
            q.push_back(pts.back());
            pts.swap(q);
        }
        trail.swap(pts);
    }

    //--- random "bugs" ---
    enum { BUG_FLY, BUG_FAST, BUG_SLOW, BUG_SHRINK, BUG_POWER, BUG_MOON, BUG_CLOCK, BUG_CAM, BUG_CRASH, BUG_INVERT, BUG_COINS, BUG_JUMBLE, BUG_SPAWN, BUG_VERT, BUG_BRICK, BUG_ROT, BUG_TIMER, BUG_COUNT };

    static bool walkerId(int id)
    {
        return id == 0 || id == 2 || id == 3 || id == 5 || id == 6 || id == 0x12;
    }

    void startBug(const std::function<int(int)>& peek, int ges)
    {
        const bool forced = forceBug;
        forceBug = false;
        if (ges != 8) return;
        if (!forced && (!bugs.empty() || invertLeft > 0 || camBug > 0)) return;   // one at a time
        if (!pokeFn) return;
        std::vector<int> walkers;
        for (int i = 0; i < 6; i++)
            if (peek(0x0f + i) && peek(0x03d8 + i) == 0 && !(peek(0x1e + i) & 0x20) && walkerId(peek(0x16 + i))) walkers.push_back(i);
        const int status = peek(0x0756);
        const int timeNow = (peek(0x07f8) % 10) * 100 + (peek(0x07f9) % 10) * 10 + (peek(0x07fa) % 10);
        static const char* const fly[] = { "Enemy physics anomaly", "Enemy position error" };
        static const char* const fast[] = { "Enemy speed anomaly", "Enemy timing error" };
        static const char* const slow[] = { "Enemy speed anomaly", "Enemy timing error" };
        for (int tries = 0; tries < 24; tries++)
        {
            const int t = (int)(rnd() % BUG_COUNT);
            const char* what = nullptr;
            switch (t)
            {
            case BUG_FLY:
                if (walkers.empty()) continue;
                { const int sl = walkers[rnd() % walkers.size()]; bugs.push_back({ BUG_FLY, sl, 110, 110, peek(0xcf + sl), peek(0x16 + sl) }); }
                what = fly[rnd() % 2];
                break;
            case BUG_FAST:
                if (walkers.empty()) continue;
                bugs.push_back({ BUG_FAST, 0, 240, 240, 0, 0 });
                what = fast[rnd() % 2];
                break;
            case BUG_SLOW:
                if (walkers.empty()) continue;
                bugs.push_back({ BUG_SLOW, 0, 240, 240, 0, 0 });
                what = slow[rnd() % 2];
                break;
            case BUG_SHRINK:
                if (status == 0) continue;
                cmds.push_back({ CMD_SHRINK, 0 });
                what = "Item state error";
                break;
            case BUG_POWER:
                if (status >= 2) continue;
                cmds.push_back({ CMD_POWER, 0 });
                what = "Item state error";
                break;
            case BUG_MOON:
                bugs.push_back({ BUG_MOON, 0, 300, 300, 0, 0 });
                what = "Physics anomaly";
                break;
            case BUG_CLOCK:
            {
                if (timeNow < 5 || timeNow > 880) continue;
                const int n = timeNow + 100;
                pokeFn(0x07f8, n / 100); pokeFn(0x07f9, (n / 10) % 10); pokeFn(0x07fa, n % 10);
                what = "Timer desync detected";
                break;
            }
            case BUG_CAM:
                camBug = 150;
                what = "Camera anomaly";
                break;
            case BUG_CRASH:
            {
                if (!popups) continue;
                {
                    char addr[2][24]; 
                    snprintf(addr[0], 24, "0x%016llX", 0x00007FF600000000ull + (rnd() % 0x2F0000u) * 4ull + 0x1000ull);
                    snprintf(addr[1], 24, "0x%016llX", (unsigned long long)((rnd() % 4) == 0 ? 0x18ull + (rnd() % 8) * 8 : 0x0000020000000000ull + (rnd() % 0xFFFFFFu) * 16ull));
                    nativeTitle = "SuperMario.exe - Application Error";
                    nativeText = std::string("The instruction at ") + addr[0] + " referenced memory at " + addr[1] +
                                 ". The memory could not be \"read\".\n\nClick on OK to terminate the program";
                    nativePending = true;
                }
                what = "";
                break;
            }
            case BUG_INVERT:
                invertLeft = 150;
                what = "Input mapping error";
                break;
            case BUG_JUMBLE:
            {
                std::vector<int> act;
                for (int i = 0; i < 6; i++) if (peek(0x0f + i) && peek(0x03d8 + i) == 0 && !(peek(0x1e + i) & 0x20) && peek(0x16 + i) < 0x15) act.push_back(i);
                if (act.empty()) continue;
                jumbleSlot = act[rnd() % act.size()]; jumbleLeft = 360;
                what = "Sprite data corrupted";
                break;
            }
            case BUG_ROT:
            {
                std::vector<int> act;
                for (int i = 0; i < 6; i++) if (peek(0x0f + i) && peek(0x03d8 + i) == 0 && !(peek(0x1e + i) & 0x20) && peek(0x16 + i) < 0x15) act.push_back(i);
                if (act.empty()) continue;
                rotSlot = act[rnd() % act.size()]; rotLeft = 420;
                rotAng = ((rnd() % 2) ? 1 : -1) * (0.35 + (rnd() % 100) / 100.0 * 2.6);
                what = "Sprite transform error";
                break;
            }
            case BUG_SPAWN:
            {
                int slot = -1;
                for (int i = 0; i < 5; i++) if (!peek(0x0f + i)) { slot = i; break; }
                if (slot < 0) continue;
                const int ax = scrollAbs + 30 + (int)(rnd() % 190);
                static const int ids[] = { 6, 0, 3, 2, 0x12, 6, 0 };
                const int eid = ids[rnd() % (sizeof ids / sizeof ids[0])];
                pokeFn(0x16 + slot, eid); pokeFn(0x1e + slot, 0);
                pokeFn(0x6e + slot, (ax >> 8) & 255); pokeFn(0x87 + slot, ax & 255);
                pokeFn(0xb6 + slot, 1); pokeFn(0xcf + slot, 40 + (int)(rnd() % 100));
                pokeFn(0x46 + slot, 2); pokeFn(0x58 + slot, 0xF8); pokeFn(0xa0 + slot, 0);
                pokeFn(0x0f + slot, 1);
                what = "Entity spawn error";
                break;
            }
            case BUG_VERT:
            {
                if (walkers.empty()) continue;
                const int sl = walkers[rnd() % walkers.size()];
                bugs.push_back({ BUG_VERT, sl, 420, 420, (rnd() % 2) ? 1 : -1, peek(0x16 + sl) });
                what = "Navigation mesh error";
                break;
            }
            case BUG_BRICK:
            {
                std::vector<int> cand;
                for (size_t k = 0; k < blkList.size(); k++) if ((blkList[k][2] == 0x51 || blkList[k][2] == 0x52) && blkList[k][0] > 8 && blkList[k][0] < gW - 24) cand.push_back((int)k);
                if (cand.empty()) continue;
                const auto& bk = blkList[(size_t)cand[rnd() % cand.size()]];
                cmds.push_back({ CMD_BRICK, ((bk[0] + scrollAbs) & 0xffff) * 256 + bk[1] });
                what = "World geometry error";
                break;
            }
            case BUG_TIMER:
            {
                if (timeNow < 5) continue;
                const int n = 50 + (int)(rnd() % 51);
                pokeFn(0x07f8, n / 100); pokeFn(0x07f9, (n / 10) % 10); pokeFn(0x07fa, n % 10);
                what = "Timer desync detected";
                break;
            }
            default:
                cmds.push_back({ CMD_COIN, 3 });
                what = "Currency sync error";
                break;
            }
            lastBugFrame = playFrames;
            unlock(A_BUG);
            sfxMask |= sfx::SFX_OUCH;
            if (what && what[0])
            {
                char b[24]; snprintf(b, sizeof b, "Bug #%d", 1000 + (int)(rnd() % 9000));
                bugToast.text = what; bugToast.sub = b; bugToast.age = 0; bugToast.life = 240;
            }
            return;
        }
    }

    void applyBugs(const std::function<int(int)>& peek)
    {
        if (camBug > 0) camBug--;
        if (invertLeft > 0) invertLeft--;
        for (size_t k = 0; k < bugs.size();)
        {
            BugFx& b = bugs[k];
            b.left--;
            bool end = b.left <= 0;
            switch (b.type)
            {
            case BUG_FLY:
                // the enemy climbs 5 px a frame, then simply lets go and falls back (or does not)
                if (peek(0x0f + b.slot) == 0 || peek(0x16 + b.slot) != b.id || (peek(0x1e + b.slot) & 0x20)) end = true;   // the slot was reused by something else
                else
                {
                    pokeFn(0xcf + b.slot, std::max(6, b.y0 - 5 * (b.total - b.left)));
                    pokeFn(0xa0 + b.slot, 0);
                }
                break;
            case BUG_FAST: case BUG_SLOW:
            {
                // walkers move at +-8 (1/16 px per frame); x3 faster is 24, a third as fast is 3
                const int mag = end ? 8 : (b.type == BUG_FAST ? 24 : 3);
                for (int i = 0; i < 6; i++)
                {
                    if (!peek(0x0f + i) || !walkerId(peek(0x16 + i))) continue;
                    const int v = peek(0x58 + i);
                    const int av = v < 0x80 ? v : 256 - v;
                    if (av == 0 || av > 28) continue;   // standing still, or a kicked shell
                    pokeFn(0x58 + i, v < 0x80 ? mag : 256 - mag);
                }
                break;
            }
            case BUG_VERT:
                if (peek(0x0f + b.slot) == 0 || peek(0x16 + b.slot) != b.id || (peek(0x1e + b.slot) & 0x20)) end = true;
                else
                {
                    const int y = peek(0xcf + b.slot) + b.y0;   // y0 holds the direction: +1 down, -1 up
                    pokeFn(0xcf + b.slot, std::max(0, std::min(255, y)));
                    pokeFn(0xa0 + b.slot, 0);
                    if (y < 4 || y > 250) end = true;
                }
                break;
            case BUG_MOON:
                if (end) { pokeFn(0x0709, 0x20); pokeFn(0x070a, 0x70); }
                else { pokeFn(0x0709, 14); pokeFn(0x070a, 36); }
                break;
            default: break;
            }
            if (end) bugs.erase(bugs.begin() + (long)k); else k++;
        }
    }

    void showBanner(const std::string& text, u32 color, int comboN = 0, bool low = false)
    {
        if (low && banner.life > 0 && banner.age < banner.life * 2 / 3) return;   // do not talk over a bigger banner
        banner.text = text; banner.sub.clear(); banner.color = color; banner.age = 0; banner.life = 70; banner.combo = comboN;
    }

    /** A bit of style: zoom punch, shake, hit-stop and a big word. */
    void effect(float zoom, int shk, int stop, const char* word, u32 color)
    {
        zoomPunch = std::max(zoomPunch, zoom);
        shake = std::max(shake, (float)shk);
        hitStop = std::max(hitStop, stop);
        if (word) showBanner(word, color);
    }

    void burst(int count, int palette)
    {
        static const u32 pal[4][5] = {
            { 0xFFFF4D4D, 0xFFFFD23F, 0xFF4DD2FF, 0xFF7CFF6B, 0xFFFF7AE0 },   // party
            { 0xFFFFE066, 0xFFFFFFFF, 0xFFFFC107, 0xFFFFF59D, 0xFFFFD54F },   // power-up
            { 0xFF69F0AE, 0xFFB9F6CA, 0xFFFFFFFF, 0xFF00E676, 0xFFCCFF90 },   // 1-up
            { 0xFFFFD700, 0xFFFFC400, 0xFFFFE57F, 0xFFFFAB00, 0xFFFFFFFF } };  // coins
        for (int i = 0; i < count; i++)
        {
            Piece p;
            p.x = (float)(rnd() % (uint32_t)gW);
            p.y = -(float)(rnd() % 60);
            p.vx = ((int)(rnd() % 200) - 100) / 100.0f;
            p.vy = 0.6f + (rnd() % 150) / 100.0f;
            p.color = pal[palette][rnd() % 5];
            p.age = 0;
            p.size = 1.4f + (rnd() % 20) / 10.0f;
            confetti.push_back(p);
        }
        if (confetti.size() > 400) confetti.erase(confetti.begin(), confetti.begin() + (long)(confetti.size() - 400));
    }

    void onStomp()
    {
        unlock(A_STOMP);
        tutorial("stomp");
        stompCount++;
        combo = (playFrames - lastStompFrame <= 150) ? combo + 1 : 1;
        lastStompFrame = playFrames;
        if (combo >= 3) unlock(A_COMBO);
        std::string w;
        if (combo == 1) w = pickWord(W_STOMP);
        else if (combo == 2) w = pickWord(W_DOUBLE);
        else if (combo == 3) w = pickWord(W_TRIPLE);
        else w = pickWord(W_RAMPAGE);
        effect(0.06f + 0.015f * std::min(combo, 4), 2 + std::min(combo, 4), 4, nullptr, 0);
        showBanner(w, combo >= 3 ? argb(255, 255, 90, 90) : argb(255, 255, 214, 102), combo);
        sfxMask |= sfx::SFX_STAB;
        if (combo >= 3) burst(30, 0);
        {
            const float x = (float)((plUlx + plLrx) / 2), y = (float)(plLry - yOffCur) + 2;
            if (rnd() % 100 < 12) { addFText(x, y, "CRIT!", argb(255, 255, 214, 60), 46); addScoreTens(10); }
            else addFText(x, y, "-1", argb(255, 255, 255, 255), 30);
        }
    }

    bool safeSpot(const std::function<int(int)>& peek)
    {
        const int sa = peek(0x071a) * 256 + peek(0x071c);
        const int ulx = peek(0x04ac), uly = peek(0x04ad), lrx = peek(0x04ae), lry = peek(0x04af);
        if (peek(0x1d) != 0 || peek(0x9f) != 0 || lry >= 224 || lry <= uly) return false;
        if (peek(0x074e) != 0)   // not underwater: the feet must stand on something
        {
            const int row = (lry + 1 - 32) >> 4;
            if (row < 0 || row > 12) return false;
            const int cx = (ulx + lrx) / 2;
            const int xs[5] = { cx - 14, ulx, cx, lrx, cx + 14 };
            for (int x : xs)
            {
                const int ax = sa + x;
                if (ax < 0 || !solidMT(mtAt(peek, ax >> 4, row))) return false;
            }
        }
        for (int i = 0; i < 6; i++)
        {
            if (!peek(0x0f + i) || (peek(0x1e + i) & 0x20)) continue;
            const int b = 0x04ac + 4 * (i + 1);
            const int ex = (peek(b) + peek(b + 2)) / 2, ey = (peek(b + 1) + peek(b + 3)) / 2;
            if (std::abs(ex - (ulx + lrx) / 2) < 48 && std::abs(ey - (uly + lry) / 2) < 40) return false;
        }
        return true;
    }

    void lootBox()
    {
        lootCount++;
        Modal m; m.id = M_LOOT; m.title = "LOOT BOX UNLOCKED!";
        m.lines = { "You found a Mystery Box!", "Open it now to reveal your reward." };
        m.buttons = { "Open", "Open" }; m.minFrames = 30;
        pushModal(m);
    }

    void revive(int coins)
    {
        Modal m; m.id = M_REVIVE; m.title = "You died!";
        char b[96];
        snprintf(b, sizeof b, "Revive now for 3 coins? You have %d.", coins);
        m.lines = { b, "This offer expires in 00:09." };
        m.buttons = { "Revive (3 coins)", "No thanks" }; m.faint = { false, true }; m.minFrames = 45;
        pushModal(m);
    }


    //=====================================================================
    // In-game extras: elite enemies, rubber-banding, gold blocks, world events,
    // ghost races, castle skips, the pet, damage numbers
    //=====================================================================
    struct Elite { bool on = false; int id = 0, hp = 0, xs = 0, state = 0, hurt = 0; Box box = { 0, 0, 0, 0 }; };
    Elite elite[6];
    bool eFlP[6] = {};
    std::function<int(int)> peekM;
    int rbT = 0, rbDir = 1, rbCool = 1500, rbShow = 0, lastPlAbs = 0;
    std::vector<std::array<int, 2>> goldNow, goldPrev;
    int envType = -1, envLeft = 0, envTotal = 0, envCool = 2400, envDir = 1;
    int radLeft = 0, radTotal = 0, radCool = 3000, radSeed = 1;
    bool ghostPending = false, ghostOn = false, ghostDone = false;
    int ghostWho = 0, ghostFrames = 0; double ghostX = 0; float ghostSpd = 1.2f;
    std::vector<int16_t> yAt;
    int skipCool = 900, skipTarget = -1;
    struct TP { int x, y; };
    std::deque<TP> ptrail;
    int petCheer = 0, photoT = -1; double progShow = 0;
    int marioW = 0, marioH = 0; uint32_t marioPx[16 * 34] = {};   // Mario's own pixels from the last frame, for the ghosts

    /** Copies Mario's sprite out of the raw game picture (only the colours Mario is drawn with). */
    void captureMario(const uint32_t* b, int w, int h, int yOff)
    {
        const int x0 = plUlx, y0 = plUly - yOff, x1 = plLrx, y1 = plLry - yOff;
        const int mw = x1 - x0 + 1, mh = y1 - y0 + 1;
        if (mw < 4 || mh < 6 || mw > 16 || mh > 34 || x0 < 0 || y0 < 0 || x1 >= w || y1 >= h) return;
        int cnt = 0;
        uint32_t tmp[16 * 34];
        for (int y = 0; y < mh; y++)
            for (int x = 0; x < mw; x++)
            {
                const uint32_t c = b[(size_t)(y0 + y) * w + x0 + x] & 0xFFFFFF;
                const bool mine = c == 0xF83800 || c == 0xAC7C00 || c == 0xFCA044 || c == 0xFCE0A8 || c == 0xB82800 || c == 0x881400;
                tmp[y * 16 + x] = mine ? (0xFF000000 | c) : 0;
                cnt += mine;
            }
        if (cnt < 8) return;
        marioW = mw; marioH = mh;
        memcpy(marioPx, tmp, sizeof tmp);
    }

    /** Mario's sprite, recoloured, with its feet at (cx, feetY). tint < 0: the original colours. */
    void drawMarioSprite(double cx, double feetY, u32 tint, int alpha)
    {
        if (marioW <= 0) return;
        const int tr = (int)((tint >> 16) & 255), tg = (int)((tint >> 8) & 255), tb = (int)(tint & 255);
        const double x0 = cx - marioW / 2.0, y0 = feetY - marioH;
        for (int y = 0; y < marioH; y++)
            for (int x = 0; x < marioW; x++)
            {
                const uint32_t c = marioPx[y * 16 + x];
                if (!c) continue;
                int r2 = (int)((c >> 16) & 255), g2 = (int)((c >> 8) & 255), b2 = (int)(c & 255);
                if (tint != 0)
                {
                    const uint32_t cc = c & 0xFFFFFF;
                    if (cc == 0xF83800 || cc == 0xB82800) { r2 = tr; g2 = tg; b2 = tb; }                                             // the cap and overalls
                    else if (cc == 0xAC7C00 || cc == 0x881400) { r2 = tr * 55 / 100; g2 = tg * 55 / 100; b2 = tb * 55 / 100; }          // hair, shoes
                    else { r2 = (r2 + tr) / 2 + 30; g2 = (g2 + tg) / 2 + 30; b2 = (b2 + tb) / 2 + 30; }                              // skin
                    r2 = std::min(255, r2); g2 = std::min(255, g2); b2 = std::min(255, b2);
                }
                rect(x0 + x, y0 + y, x0 + x + 1.02, y0 + y + 1.02, argb(alpha, r2, g2, b2));
            }
    }

    static const char* friendNameOf(int i)
    {
        static const char* const n[13] = { "Luigi", "Toad", "Peach", "Yoshi", "Toadette", "Wario", "Skye", "Claw", "Dough", "Iccy", "Wawario", "Wawaluigi", "King Julian" };
        return n[((i % 13) + 13) % 13];
    }
    static u32 friendColorOf(int i)
    {
        static const u32 c[13] = { 0xFF38A838, 0xFFD83838, 0xFFF080B0, 0xFF58C858, 0xFFE070A0, 0xFFE8C020, 0xFF3AA0E8, 0xFF8A5A2A, 0xFFD8A860, 0xFF40C8D8, 0xFF9A9A18, 0xFF6A38B8, 0xFFE87818 };
        return c[((i % 13) + 13) % 13];
    }

    void pk(int a, int v) { if (pokeFn) pokeFn(a, v); }

    void addFText(float x, float y, const std::string& str, u32 col, int life)
    {
        FText t; t.x = x; t.y = y; t.age = 0; t.life = life; t.s = str; t.color = col;
        ftexts.push_back(t);
        if (ftexts.size() > 12) ftexts.erase(ftexts.begin());
    }

    /** Adds n * 10 points to the game's own score digits. */
    void addScoreTens(int n)
    {
        if (!peekM || !pokeFn) return;
        int d[6];
        for (int i = 0; i < 6; i++) d[i] = peekM(0x07dd + i) % 10;
        int carry = n;
        for (int i = 5; i >= 0 && carry > 0; i--) { const int v = d[i] + carry; d[i] = v % 10; carry = v / 10; }
        for (int i = 0; i < 6; i++) pokeFn(0x07dd + i, d[i]);
    }

    void toastFriend(int who, const std::string& msg)
    {
        frd.name = friendNameOf(who); frd.col = friendColorOf(who); frd.msg = msg; frd.age = 0; frd.life = 300;
    }

    /** Called when the flagpole is grabbed: the result of a ghost race. */
    void raceFinish()
    {
        if (!ghostOn) return;
        if (ghostDone) toastFriend(ghostWho, "beat you to the flagpole");
        else toastFriend(ghostWho, "lost the race. You finished first!");
        ghostOn = false;
    }

    /** A hazard ahead in a castle (a long pit or a fire bar): where Mario could be put down behind it, or -1. */
    int findHazardTarget(const std::function<int(int)>& peek, int pax)
    {
        const int sa = peek(0x071a) * 256 + peek(0x071c);
        const int rowF = (plLry + 1 - 32) >> 4;
        if (rowF < 2 || rowF > 11) return -1;
        auto landOk = [&](int col)
        {
            return solidMT(mtAt(peek, col, rowF)) && !solidMT(mtAt(peek, col, rowF - 1)) && !solidMT(mtAt(peek, col, rowF - 2));
        };
        // a fire bar ahead of us
        for (int i = 0; i < 6; i++)
        {
            const int id = peek(0x16 + i);
            if (!peek(0x0f + i) || id < 0x1b || id > 0x1f) continue;
            const int ex = peek(0x6e + i) * 256 + peek(0x87 + i);
            if (ex < pax + 24 || ex > pax + 110) continue;
            for (int c = (ex + 56) >> 4; c <= ((ex + 56) >> 4) + 3; c++)
                if (landOk(c) && c * 16 + 4 - sa < 222) return c * 16 + 4;
            return -1;
        }
        // a pit: at least four empty columns with nothing under them
        const int pcol = pax >> 4;
        int start = -1, len = 0;
        for (int c = pcol + 2; c <= pcol + 12; c++)
        {
            const bool hole = !solidMT(mtAt(peek, c, rowF)) && !solidMT(mtAt(peek, c, rowF + 1));
            if (hole) { if (start < 0) start = c; len++; }
            else if (start >= 0) break;
        }
        if (start >= 0 && len >= 4)
        {
            const int land = start + len;
            if (landOk(land) && land * 16 + 4 - sa < 222) return land * 16 + 4;
        }
        return -1;
    }

    void extrasTick(const std::function<int(int)>& peek, int ges)
    {
        peekM = peek;
        const bool play8 = (ges == 8);
        const int pax = peek(0x6d) * 256 + peek(0x86);
        const bool moved = pax != lastPlAbs;
        if (moved) rbDir = pax > lastPlAbs ? 1 : -1;
        lastPlAbs = pax;
        if (yAt.empty()) yAt.assign(4096, -1);
        if (pax >= 0 && (pax >> 2) < 4096 && plLry > plUly) yAt[(size_t)(pax >> 2)] = (int16_t)plLry;
        if (!modalActive())
        {
            ptrail.push_back({ pax, plLry });
            if (ptrail.size() > 40) ptrail.pop_front();
        }
        if (petCheer > 0) petCheer--;
        if (coinsPrevForPet != peek(0x075e)) { if (peek(0x075e) % 10 == 0 && peek(0x075e) > 0) petCheer = 70; coinsPrevForPet = peek(0x075e); }

        // --- elite enemies: a few extra stomps, a coin when they finally go down
        for (int i = 0; i < 6; i++)
        {
            Elite& e = elite[i];
            const bool fl = peek(0x0f + i) != 0;
            const int id = peek(0x16 + i), st = peek(0x1e + i);
            if (fl && !eFlP[i])
            {
                e.on = false;
                if (play8 && (id == 6 || id == 0 || id == 3) && rnd() % 100 < 12)
                { e.on = true; e.id = id; e.hp = 3; e.xs = peek(0x58 + i); e.state = 0; e.hurt = 0; }
            }
            eFlP[i] = fl;
            if (!e.on) continue;
            if (!fl) { e.on = false; continue; }
            const int b = 0x04ac + 4 * (i + 1);
            e.box = { peek(b), peek(b + 1), peek(b + 2), peek(b + 3) };
            if (e.hurt > 0) e.hurt--;
            if (st == 0)
            {
                if (id != e.id) { e.on = false; continue; }
                e.xs = peek(0x58 + i);
                e.state = 0;
                continue;
            }
            if (e.state != 0) continue;
            // it was just hit (stomped, shot, ...)
            e.hp--; e.hurt = 14;
            const float ex = (e.box.ulx + e.box.lrx) / 2.0f, ey = (float)(e.box.uly - yOffCur) - 4.0f;
            if (e.hp > 0)
            {
                pk(0x1e + i, 0); pk(0xa0 + i, 0); pk(0x58 + i, e.xs); pk(0x16 + i, e.id); pk(0x079e, 0x20);
                addFText(ex, ey, "-1", argb(255, 255, 255, 255), 30);
                sfxMask |= sfx::SFX_STAB;
                e.state = 0;
            }
            else
            {
                cmds.push_back({ CMD_COIN, 1 });
                addFText(ex, ey, "ELITE DOWN  +1 coin", argb(255, 255, 214, 60), 60);
                burst(36, 3);
                sfxMask |= sfx::SFX_SPARKLE;
                e.on = false;
            }
        }

        // --- rubber-banding: "the server corrects your position"
        if (rbT > 0) rbT--;
        if (rbShow > 0) rbShow--;
        if (rbCool > 0) { if (play8 && !modalActive()) rbCool--; }
        else if (play8 && moved && !modalActive() && rnd() % 200 == 0)
        {
            rbT = 28; rbShow = 150; rbCool = 1500 + (int)(rnd() % 1500);
        }

        // --- gold mystery blocks: a rare question block that is a loot box
        goldPrev.swap(goldNow);
        goldNow.clear();
        if (play8)
        {
            const int leftCol = scrollAbs >> 4;
            for (int c = 0; c < 17; c++)
                for (int r2 = 0; r2 < 13; r2++)
                {
                    const int v = mtAt(peek, leftCol + c, r2);
                    if ((v == 0xC0 || v == 0xC1) && (hsh(leftCol + c, r2) % 12) == 0) goldNow.push_back({ { leftCol + c, r2 } });
                }
            for (const auto& g : goldPrev)
            {
                bool still = false;
                for (const auto& n : goldNow) if (n[0] == g[0] && n[1] == g[1]) still = true;
                if (still || g[0] <= leftCol + 1 || g[0] >= leftCol + 15) continue;
                const int v = mtAt(peek, g[0], g[1]);
                if (v != 0xC0 && v != 0xC1)
                {
                    showBanner("GOLD BLOCK!", argb(255, 255, 200, 40), 0, true);
                    if (popups) lootBox(); else cmds.push_back({ CMD_COIN, 3 });
                }
            }
        }
        else goldNow.clear();

        // --- world events: low gravity, wind, earthquake
        if (envLeft > 0)
        {
            envLeft--;
            if (envType == 0) { pk(0x0709, 14); pk(0x070a, 36); }
            else if (envType == 1 && play8 && (playFrames % 3) == 0)
            {
                const int v = peek(0x6d) * 256 + peek(0x86) + envDir;
                pk(0x6d, (v >> 8) & 255); pk(0x86, v & 255);
            }
            else if (envType == 2)
            {
                if (playFrames % 4 == 0) shake = std::max(shake, 2.4f);
                if (rnd() % 3 == 0)
                {
                    Spark sp; sp.x = (float)(rnd() % (uint32_t)std::max(1, gW)); sp.y = 0; sp.vx = ((int)(rnd() % 100) - 50) / 160.0f; sp.vy = 0.3f;
                    sp.age = 0; sp.life = 50; sp.color = 0xFFB0A090;
                    sparks.push_back(sp);
                }
            }
            if (envLeft == 0)
            {
                if (envType == 0) { pk(0x0709, 0x20); pk(0x070a, 0x70); }
                showBanner("EVENT ENDED", argb(255, 190, 198, 214), 0, true);
                envType = -1; envCool = 2400 + (int)(rnd() % 1800);
            }
        }
        else
        {
            if (envCool > 0) envCool--;
            else if (play8 && playFrames % 60 == 0 && rnd() % 100 < 6 && !modalActive() && peek(0x074e) != 0)
            {
                static const char* const nm[3] = { "LOW GRAVITY HOUR", "WIND GUST", "EARTHQUAKE" };
                envType = (int)(rnd() % 3); envLeft = envTotal = 600; envDir = (rnd() % 2) ? 1 : -1;
                showBanner(nm[envType], argb(255, 125, 211, 252), 0, true);
                banner.sub = envType == 0 ? "Jumps are floatier for a while." : envType == 1 ? "Expect some resistance." : "Hold on.";
                banner.life = 120;
            }
        }

        // --- "Enemy locator": a radar that pings nothing useful
        if (radLeft > 0) { if (!modalActive()) radLeft--; }
        else
        {
            if (radCool > 0) radCool--;
            else if (play8 && playFrames % 60 == 0 && rnd() % 100 < 7 && !modalActive())
            {
                radLeft = radTotal = 540; radSeed = (int)(rnd() & 0xFFFF) + 1; radCool = 3600 + (int)(rnd() % 2400);
                showBanner("ENEMY LOCATOR", argb(255, 90, 255, 130), 0, true);
                banner.sub = "Scanning for enemies nearby...";
                banner.life = 100;
            }
        }

        // --- ghost race
        if (ghostPending && goalCol >= 0 && play8)
        {
            ghostPending = false; ghostOn = true; ghostDone = false; ghostFrames = 0;
            ghostX = (double)pax; ghostSpd = 1.05f + (rnd() % 50) / 100.0f; ghostWho = (int)(rnd() % 13);
            toastFriend(ghostWho, "is racing you on this level");
        }
        if (ghostOn && !ghostDone && !modalActive() && play8)
        {
            ghostFrames++;
            ghostX += ghostSpd * (0.85 + 0.3 * std::sin(ghostFrames * 0.02));
            if (!flagReached && goalCol >= 0 && ghostX >= goalCol * 16.0)
            {
                ghostDone = true;
                toastFriend(ghostWho, "reached the flagpole first");
            }
        }

        // --- castle: pay to skip a hazard
        if (skipCool > 0) skipCool--;
        else if (play8 && bgArea == 3 && popups && !modalActive() && playFrames % 15 == 0 && peek(0x1d) == 0 && peek(0x9f) == 0 && !flagReached)
        {
            const int tgt = findHazardTarget(peek, pax);
            if (tgt >= 0)
            {
                skipTarget = tgt; skipCool = 1200;
                const int cost = 1 + (int)(rnd() % 10);
                Modal k; k.id = M_HSKIP; k.title = "Skip this section?";
                char b2[96];
                snprintf(b2, sizeof b2, "Skip the hazard ahead for %d coin%s.", cost, cost == 1 ? "" : "s");
                k.lines = { b2, "You have " + std::to_string(peek(0x075e)) + " coins." };
                k.page = cost; k.buttons = { "Skip (" + std::to_string(cost) + " coin" + (cost == 1 ? "" : "s") + ")", "No thanks" }; k.faint = { false, true };
                k.minFrames = 40; k.accent = argb(255, 45, 212, 191);
                pushModal(k);
            }
        }

        // --- fireballs leave an ember trail
        for (int k2 = 0; k2 < 2; k2++)
        {
            if (!peek(0x24 + k2) || (peek(0x24 + k2) & 0x80)) { fbPx[k2] = -1; continue; }   // gone, or just a burst
            const int b = 0x04ac + 4 * (7 + k2);
            const float cx = (peek(b) + peek(b + 2)) / 2.0f, cy = (peek(b + 1) + peek(b + 3)) / 2.0f - (float)yOffCur;
            const bool movedFb = (int)cx != fbPx[k2] || (int)cy != fbPy[k2];
            fbPx[k2] = (int)cx; fbPy[k2] = (int)cy;
            if (!movedFb || cx <= 0 || cx >= 255) continue;   // a fireball that is not moving is a stale entry: no embers
            for (int q = 0; q < 2; q++)
            {
                if (rnd() % 100 > 65) continue;
                Spark sp; sp.x = cx + ((int)(rnd() % 5) - 2); sp.y = cy + ((int)(rnd() % 5) - 2);
                sp.vx = ((int)(rnd() % 100) - 50) / 140.0f; sp.vy = -0.1f - (rnd() % 100) / 260.0f; sp.age = 0; sp.life = 14 + (int)(rnd() % 12);
                static const u32 ec[3] = { 0xFFFF6A1F, 0xFFFFA81C, 0xFFFFD23F };
                sp.color = ec[rnd() % 3];
                sparks.push_back(sp);
            }
        }
        if (sparks.size() > 220) sparks.erase(sparks.begin(), sparks.begin() + (long)(sparks.size() - 220));
    }
    int coinsPrevForPet = 0; int fbPx[2] = { -1, -1 }, fbPy[2] = { -1, -1 };

    //----- drawing of the extras (overlay, game units) -----
    void drawPet()
    {
        if (!hud.visible || wasted || deathPending || ptrail.size() < 20) return;
        const TP& tp = ptrail[ptrail.size() - 18];
        const double px = tp.x - scrollAbs - 10.0 * rbDir, base = tp.y - yOffCur;
        if (px < -10 || px > gW + 10) return;
        const bool cheer = petCheer > 0;
        const bool walking = ptrail.back().x != ptrail[ptrail.size() - 2].x;
        const double hop = cheer ? std::fabs(std::sin(frames * 0.32)) * 4.5 : (walking ? std::fabs(std::sin(frames * 0.25)) * 0.9 : 0.0);
        const double y = base - hop;
        const u32 brown = argb(255, 172, 124, 0), dkb = argb(255, 120, 78, 0), tan = argb(255, 252, 216, 168), blk = argb(255, 24, 12, 8);
        // a goomba at half size
        rect(px - 4.0, y - 8.0, px + 4.0, y - 3.6, brown, 2.6);                 // head
        rect(px - 3.2, y - 8.2, px + 3.2, y - 6.8, dkb, 1.0);
        rect(px - 3.0, y - 5.2, px + 3.0, y - 2.2, tan, 1.0);                   // face
        rect(px - 2.8, y - 5.4, px - 0.3, y - 3.2, argb(255, 255, 255, 255), 0.6);   // eyes
        rect(px + 0.3, y - 5.4, px + 2.8, y - 3.2, argb(255, 255, 255, 255), 0.6);
        rect(px - 1.7 + 0.35 * rbDir, y - 4.8, px - 0.9 + 0.35 * rbDir, y - 3.6, blk);
        rect(px + 0.9 + 0.35 * rbDir, y - 4.8, px + 1.7 + 0.35 * rbDir, y - 3.6, blk);
        rect(px - 2.8, y - 6.2, px - 0.3, y - 5.5, blk);                        // frown
        rect(px + 0.3, y - 6.2, px + 2.8, y - 5.5, blk);
        const double st = walking ? std::sin(frames * 0.3) * 0.9 : 0.0;
        rect(px - 4.0 + st, y - 2.6, px - 0.4 + st, y + 0.2, blk, 0.9);        // feet
        rect(px + 0.4 - st, y - 2.6, px + 4.0 - st, y + 0.2, blk, 0.9);
        if (cheer)
            for (int k = 0; k < 3; k++)
                discAt(px + std::sin(frames * 0.2 + k * 2.1) * 4.5, y - 11 - std::fmod(frames * 0.5 + k * 6.0, 14.0), 1.3, argb(210, 255, 110, 170));
    }

    void drawRadar()
    {
        if (radLeft <= 0) return;
        const double a = std::min(1.0, std::min(radLeft, radTotal - radLeft) / 20.0);
        const double cxu = gW - 32, cyu = 76, ru = 22;
        const int cx = (int)X(cxu), cy = (int)Y(cyu), R = (int)(ru * sc);
        const int t = radTotal - radLeft;
        const double sweep = std::fmod(t * 0.09, 6.2831853);
        const int A = (int)(a * 255);
        for (int y = std::max(0, cy - R - 2); y <= std::min(canvas.h - 1, cy + R + 2); y++)
            for (int x = std::max(0, cx - R - 2); x <= std::min(canvas.w - 1, cx + R + 2); x++)
            {
                const double dx = x - cx, dy = y - cy, d = std::sqrt(dx * dx + dy * dy);
                if (d > R + 1.5) continue;
                const double f = d / R;
                int al = 0, g = 200;
                if (d <= R)
                {
                    al = 120; g = 70;
                    const double ang = std::atan2(dy, dx);
                    double diff = sweep - ang; diff = std::fmod(diff + 12.566370614, 6.2831853);
                    if (diff < 1.6) { const double k = 1.0 - diff / 1.6; al += (int)(110 * k * k); g += (int)(150 * k * k); }
                    const double ringD = std::fabs(f * 4 - std::round(f * 4));
                    if (f > 0.1 && ringD < 0.045 * 4 / 4 + 0.02) { al = std::max(al, 190); g = 200; }
                    if (std::abs(dx) < 0.7 || std::abs(dy) < 0.7) { al = std::max(al, 150); g = 170; }
                }
                else { al = 255; g = 255; }
                if (d > R - 1.2 && d <= R + 1.5) { al = 255; g = 255; }
                canvas.px[(size_t)y * canvas.w + x] = Canvas::over(canvas.px[(size_t)y * canvas.w + x], argb(al * A / 255, 20, g, 60));
            }
        // blips at made-up places, lit up when the sweep passes
        unsigned sd = (unsigned)radSeed * 2654435761u + (unsigned)(t / 70) * 97u;
        for (int k = 0; k < 7; k++)
        {
            sd = sd * 1664525u + 1013904223u; const double ang = (sd >> 8 & 1023) / 1024.0 * 6.2831853;
            sd = sd * 1664525u + 1013904223u; const double rr = 0.15 + 0.8 * ((sd >> 8 & 1023) / 1024.0);
            double diff = sweep - ang; diff = std::fmod(diff + 12.566370614, 6.2831853);
            const double br = std::max(0.0, 1.0 - diff / 4.5);
            if (br < 0.05) continue;
            canvas.fillCircle(cx + (int)(std::cos(ang) * rr * R), cy + (int)(std::sin(ang) * rr * R), std::max(1, (int)(1.3 * sc)), argb((int)(A * br), 230, 255, 120));
        }
        text(cxu, cyu + ru + 6, "ENEMIES: ???", 4.2, argb(A, 120, 255, 150), true, 1);
    }
    void drawExtras()
    {
        if (!hud.visible) return;
        drawRadar();
        // level progress: how far along the way to the goal you are (the ghost of a race shows up on it too)
        if (goalCol > 0 && !flagReached && bgPlay)
        {
            const double goalX = goalCol * 16.0;
            const double me = std::max(0.0, std::min(1.0, (double)lastPlAbs / goalX));
            progShow += (me - progShow) * 0.12;
            const double W = 92, x0 = gW / 2.0 - W / 2 - 8, y0 = 43.5;
            rect(x0 - 1.2, y0 - 2.4, x0 + W + 17.5, y0 + 3.4, argb(135, 10, 12, 26), 2.6);
            rect(x0, y0 - 0.9, x0 + W, y0 + 1.9, argb(190, 40, 46, 70), 1.4);
            if (progShow > 0.004)
            {
                rect(x0, y0 - 0.9, x0 + W * progShow, y0 + 1.9, argb(255, 74, 222, 128), 1.4);
                rect(x0 + 0.5, y0 - 0.6, x0 + std::max(0.6, W * progShow - 0.5), y0 + 0.2, argb(110, 220, 255, 230), 0.6);
            }
            // the finish flag
            rect(x0 + W - 0.4, y0 - 3.2, x0 + W + 0.3, y0 + 2.2, argb(255, 235, 235, 245));
            rect(x0 + W + 0.3, y0 - 3.2, x0 + W + 3.4, y0 - 1.2, argb(255, 255, 196, 40));
            if (ghostOn)
            {
                const double gh = std::max(0.0, std::min(1.0, ghostX / goalX));
                discAt(x0 + W * gh, y0 + 0.5, 2.0, friendColorOf(ghostWho));
            }
            discAt(x0 + W * progShow, y0 + 0.5, 2.1, argb(255, 255, 255, 255));
            char pb[16]; snprintf(pb, sizeof pb, "%d%%", (int)(me * 100.0 + 0.5));
            text(x0 + W + 17.0, y0 + 1.7, pb, 4.8, argb(255, 255, 255, 255), true, 2, true);
        }
        // gold blocks
        for (const auto& g : goldNow)
        {
            const double bx = g[0] * 16.0 - scrollAbs, by = 32.0 + g[1] * 16.0 - yOffCur;
            if (bx < -16 || bx > gW) continue;
            const double pl = 0.5 + 0.5 * std::sin(frames * 0.12 + g[0]);
            glow(bx + 8, by + 8, 15, argb(255, 255, 205, 60), (int)(55 + 45 * pl));
            rect(bx, by, bx + 16, by + 16, argb((int)(44 + 36 * pl), 255, 215, 70));
            const double sp = std::fmod(frames * 0.45 + g[0] * 7, 22.0) - 3;
            if (sp > 0 && sp < 16) { rect(bx + sp - 1.2, by + 2, bx + sp + 0.4, by + 14, argb(150, 255, 255, 235)); }
        }
        // elite enemies: gold glow, name plate, health bar
        for (int i = 0; i < 6; i++)
        {
            const Elite& e = elite[i];
            if (!e.on || e.box.lrx <= e.box.ulx) continue;
            const double cx = (e.box.ulx + e.box.lrx) / 2.0, cy = (e.box.uly + e.box.lry) / 2.0 - yOffCur, top = e.box.uly - yOffCur;
            if (cx < -8 || cx > gW + 8) continue;
            const double pl = 0.7 + 0.3 * std::sin(frames * 0.18 + i);
            glow(cx, cy, 14, argb(255, 255, 196, 40), (int)(85 * pl) + (e.hurt > 0 ? 70 : 0));
            const char* nm = e.id == 6 ? "ELITE GOOMBA" : "ELITE KOOPA";
            text(cx, top - 9.5, nm, 4.4, argb(255, 255, 214, 70), true, 1, true);
            const double bw = 4.4, gap = 0.8, tot = 3 * bw + 2 * gap, x0 = cx - tot / 2;
            for (int k = 0; k < 3; k++)
                rect(x0 + k * (bw + gap), top - 6.6, x0 + k * (bw + gap) + bw, top - 4.6, k < e.hp ? argb(255, 255, 200, 50) : argb(150, 30, 30, 36), 0.5);
        }
        // the ghost of a friend, and the race bar
        if (ghostOn && !flagReached && goalCol > 0)
        {
            const double gx = ghostX - scrollAbs;
            const int idx = (int)(ghostX / 4);
            if (gx > -10 && gx < gW + 10 && idx >= 0 && idx < 4096 && !yAt.empty() && yAt[(size_t)idx] > 0)
            {
                const double gy = yAt[(size_t)idx] - yOffCur + 1;
                const u32 fc = friendColorOf(ghostWho);
                drawMarioSprite(gx, gy, fc | 0xFF000000, 150);
                text(gx, gy - marioH - 3, friendNameOf(ghostWho), 4.4, argb(220, (int)((fc >> 16) & 255), (int)((fc >> 8) & 255), (int)(fc & 255)), true, 1, true);
            }
        }
        // rubber-banding: a second Mario that slides back into place, and the connection notice
        if (rbShow > 0)
        {
            const double a = std::min(1.0, rbShow / 20.0);
            const double x = 8, y = 62;
            for (int i = 0; i < 3; i++)
            {
                const double h = 3 + i * 2.2;
                rect(x + i * 3.4, y - h, x + i * 3.4 + 2.2, y, i == 0 ? argb((int)(255 * a), 255, 190, 60) : argb((int)(100 * a), 255, 190, 60));
            }
            text(x + 13, y - 0.4, "Server connection unstable", 6, argb((int)(255 * a), 255, 200, 90), true, 0, true);
        }
        if (rbT > 0 && plLrx > plUlx)
        {
            const double p = rbT / 28.0, gx = (plUlx + plLrx) / 2.0 - rbDir * 11.0 * p * p;
            drawMarioSprite(gx, plLry - yOffCur + 1, 0, (int)(130 * std::min(1.0, p * 3.0)));
        }
        // world events
        if (envLeft > 0)
        {
            const double a = std::min(1.0, std::min(envLeft, envTotal - envLeft) / 30.0);
            if (envType == 1)
                for (int i = 0; i < 14; i++)
                {
                    const uint32_t h1 = hsh(i, 41);
                    const double y = 20 + (h1 % 1000) / 1000.0 * (gH - 30);
                    const double sp = 3.5 + (h1 >> 10 & 7) * 0.5;
                    const double x = std::fmod(i * 41.0 + frames * sp * envDir + 4096.0, (double)gW + 60) - 30;
                    rect(x, y, x + 18 + (h1 >> 14 & 15), y + 0.7, argb((int)(70 * a), 255, 255, 255));
                }
            else if (envType == 0)
                for (int i = 0; i < 14; i++)
                {
                    const uint32_t h1 = hsh(i, 43);
                    const double x = (h1 % 1000) / 1000.0 * gW + std::sin(frames * 0.03 + i) * 4;
                    const double y = gH - std::fmod((h1 >> 8 & 1023) / 1024.0 * gH + frames * 0.35, (double)gH);
                    discAt(x, y, 1.0 + (h1 >> 4 & 3) * 0.35, argb((int)(90 * a), 190, 220, 255));
                }
        }
        drawPet();
    }

    bool hatOn = false;   // the top hat from a loot box stays on Mario
    int lastReviveFrame = -100000;
    int lootKind = 0;   // 0 coin, 1 coin pouch, 2 power-up, 3 starman, 4 1-UP, 5 hat

    int pickLoot()
    {
        const int r = (int)(rnd() % 100);
        return r < 40 ? 0 : r < 58 ? 1 : r < 76 ? 2 : r < 88 ? 3 : r < 95 ? 4 : 5;
    }
    int lootIconFor(int kind) const
    {
        switch (kind)
        {
        case 0: case 1: return IC_COIN;
        case 2: return pStatus == 0 ? IC_MUSH : IC_FLOWER;
        case 3: return IC_STAR;
        case 4: return IC_ONEUP;
        default: return IC_HAT;
        }
    }

    void rollLoot()
    {
        const int kind = lootKind;
        Modal f; f.id = M_LOOT_RESULT; f.title = "You received:"; f.buttons = { "Claim" }; f.minFrames = 30;
        f.icon = lootIconFor(kind); f.iconCount = (kind == 1) ? 3 : 1;
        const char* rarity; u32 col; int rate; std::string what;
        if (kind == 0) { what = "1x Coin"; rarity = "Common"; col = argb(255, 190, 198, 214); rate = 40; cmds.push_back({ CMD_COIN, 1 }); }
        else if (kind == 1) { what = "Coin Pouch (5 coins)"; rarity = "Common"; col = argb(255, 190, 198, 214); rate = 18; cmds.push_back({ CMD_COIN, 5 }); }
        else if (kind == 2)
        {
            what = (pStatus == 0) ? "Super Mushroom" : (pStatus == 1 ? "Fire Flower" : "Fire Flower (duplicate: +1000 pts)");
            rarity = "Uncommon"; col = argb(255, 90, 220, 120); rate = 18;
            cmds.push_back({ CMD_POWER, 0 });
        }
        else if (kind == 3) { what = "Starman"; rarity = "Rare"; col = argb(255, 90, 160, 255); rate = 12; cmds.push_back({ CMD_STAR, 0 }); unlock(A_JACKPOT); }
        else if (kind == 4) { what = "1-UP Mushroom"; rarity = "Epic"; col = argb(255, 190, 110, 255); rate = 7; cmds.push_back({ CMD_LIFE, 0 }); unlock(A_JACKPOT); }
        else { what = "Cosmetic: Top Hat"; rarity = "Legendary"; col = argb(255, 255, 196, 40); rate = 5; unlock(A_JACKPOT); burst(80, 3); hatOn = true; }
        char b[80];
        snprintf(b, sizeof b, "Rarity: %s (drop rate %d%%)", rarity, rate);
        f.lines = { what, b };
        f.accent = col;
        unlock(A_LOOT);
        sfxMask |= sfx::SFX_LOOT;
        pushFront(f);
    }

    void info(const char* title, const char* l1, const char* l2, const char* btn = "OK")
    {
        Modal f; f.id = M_INFO; f.title = title;
        f.lines = { l1 };
        if (l2 && l2[0]) f.lines.push_back(l2);
        f.buttons = { btn }; f.minFrames = 20;
        pushFront(f);
    }

    /** Things that happen when a level starts: season banners, ads, upsells, shops, fine print. */
    void liveLevelStart(int idx, int areaType)
    {
        bossMax = 0; bossOn = false; bossHold = 0; flagReached = false; brks.clear();
        ghostOn = false; ghostPending = (rnd() % 100) < 25; if (!yAt.empty()) std::fill(yAt.begin(), yAt.end(), (int16_t)-1);
        if (popups && enterCount >= 3 && rnd() % 100 < 22)
        {
            Modal mm; mm.id = M_MATCH; mm.title = "Finding players"; mm.lines = { "Region: Mushroom Kingdom (EU)" };
            mm.progressFrames = 230; mm.accent = argb(255, 45, 212, 191);
            pushModal(mm);
        }
        static const char* const season[8] = { "Rising Sun", "Deep Roots", "Neon Nights", "Golden Hour",
                                               "Skybound", "Ember", "Crossroads", "Finale" };
        char b[64];
        if (idx % 4 == 0)
        {
            snprintf(b, sizeof b, "SEASON %d: %s", idx / 4 + 1, season[idx / 4]);
            showBanner(b, argb(255, 125, 211, 252), 0, true);
            banner.sub = "New content available.";
            banner.life = 120;
        }
        else if (idx % 4 == 3 || areaType == 3)
        {
            showBanner("BOSS ENCOUNTER", argb(255, 252, 165, 165), 0, true);
            banner.sub = "Prepare yourself.";
            banner.life = 120;
        }

        if (!popups || enterCount < 2 || modals.size() >= 2) return;

        if (!tosShown && enterCount == 2)
        {
            tosShown = true;
            Modal t; t.id = M_TOS; t.title = "Terms of Service updated";
            t.lines = { "We have updated our Terms of Service. Please review the changes (1 of 3).", "Section 1: By continuing to play, you agree to the updated terms." };
            t.buttons = { "Scroll down" }; t.minFrames = 60;
            pushModal(t);
            return;
        }
        const int r = (int)(rnd() % 100);
        if (r < 45)
        {
            static const char* const adBrand[5] = { "MushroomCola\xE2\x84\xA2", "WarpPipe VPN", "Koopa Insurance", "Super Mario+", "FireFlower Energy" };
            static const char* const adTag[5] = { "Taste the Growth.", "Stay connected, anywhere.", "Coverage that fits you.", "Play without limits.", "Fuel your game." };
            Modal a; a.id = M_AD; a.title = adBrand[adCount % 5];
            a.lines = { adTag[adCount % 5] };
            a.page = adCount % 5; a.minFrames = 0; a.accent = argb(255, 250, 204, 21); a.mic = (rnd() % 100) < 20;
            adCount++;
            pushModal(a);
        }
        else if (r < 62 && !plusShown)
        {
            plusShown = true;
            Modal u; u.id = M_PLUS; u.title = "Upgrade to Mario+";
            u.lines = { "Get ad-free play, bonus coins and a monthly skin.", "$2.99 per month. Cancel anytime." };
            u.buttons = { "Subscribe", "Not now" }; u.faint = { false, true }; u.minFrames = 60; u.accent = argb(255, 250, 204, 21);
            pushModal(u);
        }
        else if (r < 80)
        {
            static const char* const skins[4] = { "Tuxedo Mario", "Golden Overalls", "Plumber Noir", "Classic Mustache" };
            Modal k; k.id = M_SKIN; k.title = "Skin Shop";
            k.lines = { std::string(skins[enterCount % 4]) + " - 5 coins", "Limited-time offer. Ends in 09:59:00." };
            k.page = enterCount % 4;
            k.buttons = { "Buy (5 coins)", "Not now" }; k.faint = { false, true }; k.minFrames = 60; k.accent = argb(255, 244, 114, 182);
            pushModal(k);
        }
        else if (r < 90 && !cloudShown && enterCount >= 3)
        {
            cloudShown = true;
            Modal c; c.id = M_CLOUD; c.title = "Save conflict detected";
            char l1[80], l2[80];
            snprintf(l1, sizeof l1, "Local save: World %d-%d, %d coins, 0:42", hud.world, hud.level, pCoins);
            snprintf(l2, sizeof l2, "Cloud save: World 1-1, 1 coin, 0:03");
            c.lines = { l1, l2, "Choose which save to keep." };
            c.buttons = { "Keep Local", "Keep Cloud" }; c.minFrames = 60; c.accent = argb(255, 251, 146, 60);
            pushModal(c);
        }
    }

    void finishModal(int btn)
    {
        Modal m = modals.front();
        modals.pop_front();
        hits.clear();
        switch (m.id)
        {
        case M_TUT:
            if (btn == 1 && !m.reminded)
            {
                Modal r = m; r.reminded = true; r.age = 0; r.sel = 0;
                r.buttons = { "Got it" }; r.faint.clear(); r.title = "Reminder: " + m.title;
                reminders.push_back({ 600, r });
            }
            else
            {
                tutorialsDismissed++;
                if (tutorialsDismissed == 5) unlock(A_TUTORIAL);
            }
            break;
        case M_SIGNIN:
            if (btn == 0)
            {
                Modal f; f.id = M_SIGNIN_FAIL; f.title = "Sign-in unavailable";
                f.lines = { "We could not reach the sign-in service.", "Please try again later. (Error 0x80070057)" };
                f.buttons = { "OK" }; f.minFrames = 20;
                pushFront(f);
            }
            break;
        case M_COOKIE:
            if (btn == 1)
            {
                Modal f; f.id = M_COOKIE_MANAGE; f.title = "Manage Preferences";
                f.lines = { "Partner preferences loaded.", "You can review and change each one individually." };
                f.buttons = { "Accept All (Recommended)" }; f.minFrames = 45;
                pushFront(f);
            }
            else if (btn == 2)
            {
                Modal f; f.id = M_COOKIE_REJECT; f.title = "Preferences unavailable";
                f.lines = { "Your privacy choices could not be saved.", "Defaulting to Accept All." };
                f.buttons = { "Accept All" }; f.minFrames = 45;
                pushFront(f);
            }
            break;
        case M_LOOT:
        {
            lootKind = pickLoot();
            Modal r; r.id = M_LOOT_ROLL; r.title = "Opening..."; r.progressFrames = 100; r.minFrames = 0;
            pushFront(r);
            break;
        }
        case M_LOOT_ROLL:
            rollLoot();
            break;
        case M_REVIVE:
            if (btn == 0)
            {
                if (deathCoins >= 3)
                {
                    cmds.push_back({ CMD_REVIVE, 3 });
                }
                else
                {
                    unlock(A_WHALE);
                    Modal f; f.id = M_BUY; f.title = "Not enough coins";
                    char b[64]; snprintf(b, sizeof b, "You need 3 coins. You have %d coins.", deathCoins);
                    f.lines = { b, "Get 1,000 Mario Coins for $0.99.", "Limited-time offer: 80% off." };
                    f.buttons = { "Buy Now", "Maybe later" }; f.faint = { false, true }; f.minFrames = 45;
                    pushFront(f);
                }
            }
            break;
        case M_SKIP:
            if (btn == 0)
            {
                if (pCoins >= m.page && pokeFn) { pokeFn(0x075e, pCoins - m.page); speedFrames = 180; showBanner("FAST FORWARD x3", argb(255, 45, 212, 191), 0, true); }
                else { const std::string need = "You need " + std::to_string(m.page) + " coins to skip."; info("Not enough coins", need.c_str(), ""); }
            }
            break;
        case M_HSKIP:
            if (btn == 0)
            {
                if (pCoins >= m.page && pokeFn && skipTarget >= 0)
                {
                    pokeFn(0x075e, pCoins - m.page);
                    pokeFn(0x6d, (skipTarget >> 8) & 255); pokeFn(0x86, skipTarget & 255); pokeFn(0x9f, 0);
                    showBanner("SECTION SKIPPED", argb(255, 45, 212, 191), 0, true);
                    sfxMask |= sfx::SFX_SPARKLE;
                }
                else { const std::string need = "You need " + std::to_string(m.page) + " coins to skip."; info("Not enough coins", need.c_str(), ""); }
            }
            break;
        case M_SHARE:
            if (btn == 0) info("Shared", "Your score was shared with nobody.", "");
            break;
        case M_MATCH:
            info("No players found", "Starting a solo session.", "");
            break;
        case M_AD:
            unlock(A_AD);
            break;
        case M_PLUS:
            if (btn == 0) info("Subscription unavailable", "We could not process your request.", "Please try again later.");
            break;
        case M_WORLD9:
            if (btn == 0) info("Purchase unavailable", "Payments are temporarily unavailable.", "Please try again later.");
            break;
        case M_TOS:
            if (m.page < 2)
            {
                Modal t; t.id = M_TOS; t.title = "Terms of Service updated"; t.page = m.page + 1; t.minFrames = 45;
                if (m.page == 0)
                {
                    t.lines = { "Section 4.2: Virtual items have no cash value. (2 of 3)", "Section 4.3: Items and currency may be modified at any time." };
                    t.buttons = { "Scroll down" };
                }
                else
                {
                    t.lines = { "Section 9: We may update these terms at any time. (3 of 3)", "Continuing to play means you accept the changes." };
                    t.buttons = { "I Accept" };
                }
                pushFront(t);
            }
            else unlock(A_TOS);
            break;
        case M_SKIN:
            if (btn == 0)
            {
                if (pCoins >= 5)
                {
                    if (pokeFn) pokeFn(0x075e, pCoins - 5);
                    unlock(A_FASHION);
                    info("Purchase complete", "Your new skin has been equipped.", "Thank you for your support.");
                }
                else
                {
                    Modal f; f.id = M_BUY; f.title = "Not enough coins";
                    char b[64]; snprintf(b, sizeof b, "You need 5 coins. You have %d coins.", pCoins);
                    f.lines = { b, "Get 1,000 Mario Coins for $0.99.", "Limited-time offer: 80% off." };
                    f.buttons = { "Buy Now", "Maybe later" }; f.faint = { false, true }; f.minFrames = 45;
                    pushFront(f);
                }
            }
            break;
        case M_SURVEY:
            if (btn == 0) info("Thanks for your feedback", "We will look into it.", "");
            else info("Thanks for your feedback", "Your feedback has been sent.", "");
            break;
        case M_RATE:
            if (btn == 0)
            {
                unlock(A_RATED);
                info("Thanks for rating!", "Your review has been submitted.", "");
            }
            else
            {
                Modal r2 = m; r2.age = 0; r2.sel = 0; r2.title = "Enjoying the game?";
                reminders.push_back({ 1500, r2 });
            }
            break;
        case M_WELLNESS:
            if (btn == 1) info("Reminder set", "We will remind you again in 15 minutes.", "");
            break;
        case M_CLOUD:
            if (btn == 0) info("Save selected", "Your local save has been kept.", "");
            else info("Save selected", "Your cloud save has been restored.", "");
            break;
        case M_DAILY:
            if (btn == 0) cmds.push_back({ CMD_COIN, 1 });
            else info("Streak reset", "Your login streak has been reset.", "Log in tomorrow to start a new one.");
            break;
        case M_CRASH:
            if (btn == 0)
            {
                Modal f; f.id = M_INFO; f.title = "Program not closed";
                f.lines = { "SuperMario.exe could not be closed right now.", "Please wait for the program to respond." };
                f.buttons = { "OK" }; f.minFrames = 20;
                pushFront(f);
            }
            break;
        case M_BUY:
            if (btn == 0)
            {
                Modal f; f.id = M_BUY_FAIL; f.title = "Purchase unavailable";
                f.lines = { "Payments are temporarily unavailable.", "Collect coins in the game to continue." };
                f.buttons = { "OK" }; f.minFrames = 20;
                pushFront(f);
            }
            break;
        default: break;
        }
    }

    //--- drawing ---
    float U(double units) const { return (float)(units * sc); }
    float X(double x) const { return (float)(vx + x * sc); }
    float Y(double y) const { return (float)(vy + y * sc); }

    double uiA = 1.0;   // global opacity for the UI being drawn (open animations)
    void text(double x, double baseline, const std::string& s, double sizeUnits, u32 col, bool bold, int align = 0, bool shadow = true)
    {
        if (uiA < 0.999) col = withAlpha(col, (int)((col >> 24) * uiA));
        float px = std::max(9.0f, U(sizeUnits));
        float wpx = font.measure(s, px, bold);
        float xx = X(x);
        if (align == 1) xx -= wpx / 2; else if (align == 2) xx -= wpx;
        font.draw(canvas, xx, Y(baseline), s, px, col, bold, shadow);
    }
    double textW(const std::string& s, double sizeUnits, bool bold)
    {
        float px = std::max(9.0f, U(sizeUnits));
        return font.measure(s, px, bold) / sc;
    }
    void rect(double x0, double y0, double x1, double y1, u32 c, double radius = 0)
    {
        if (uiA < 0.999) c = withAlpha(c, (int)((c >> 24) * uiA));
        if (radius > 0) canvas.fillRoundRect((int)X(x0), (int)Y(y0), (int)X(x1), (int)Y(y1), (int)U(radius), c);
        else canvas.fillRect((int)X(x0), (int)Y(y0), (int)X(x1), (int)Y(y1), c);
    }

    void fillStar(double cx, double cy, double r, double rot, u32 c)
    {
        double px[10], py[10];
        for (int i = 0; i < 10; i++)
        {
            const double a = rot + i * 3.14159265358979 / 5 - 3.14159265358979 / 2;
            const double rr = (i % 2 == 0) ? r : r * 0.42;
            px[i] = cx + std::cos(a) * rr; py[i] = cy + std::sin(a) * rr;
        }
        const int x0 = (int)(cx - r - 1), x1 = (int)(cx + r + 1), y0 = (int)(cy - r - 1), y1 = (int)(cy + r + 1);
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++)
            {
                bool in = false;
                for (int i = 0, j = 9; i < 10; j = i++)
                    if (((py[i] > y) != (py[j] > y)) && (x < (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i])) in = !in;
                if (in) canvas.blendPx(x, y, c);
            }
    }

    void drawHud()
    {
        const u32 white = argb(255, 255, 255, 255), gray = argb(255, 205, 212, 230);
        char buf[64];
        const double cx[4] = { 32, 96, 160, 224 };
        const double lab = 21, val = 34;
        if (std::fabs(hud.score - dispScore) < 1.0) dispScore = hud.score; else dispScore += (hud.score - dispScore) * 0.16;
        if (hud.coins != lastHudCoins) { if (lastHudCoins >= 0 && hud.coins > lastHudCoins) coinPulse = 16; lastHudCoins = hud.coins; }
        if (coinPulse > 0) coinPulse--;
        const int n = hud.showTime ? 4 : 3;
        for (int i = 0; i < n; i++)
        {
            rect(cx[i] - 26, 11, cx[i] + 26, 39, argb(78, 8, 12, 30), 6);
            rect(cx[i] - 26, 11, cx[i] + 26, 12.4, argb(150, 120, 170, 255), 1);
        }
        text(cx[0], lab, "MARIO", 7.0, gray, false, 1);
        snprintf(buf, sizeof buf, "%06d", (int)(dispScore + 0.5));
        text(cx[0], val, buf, 12.5, white, true, 1);
        text(cx[1], lab, "COINS", 7.0, gray, false, 1);
        drawIcon(IC_COIN, cx[1] - 20, 17.2, 0.5 + coinPulse * 0.012, 230, false);
        snprintf(buf, sizeof buf, "\xC3\x97%02d", hud.coins);
        text(cx[1], val, buf, 12.5 + coinPulse * 0.1, coinPulse > 0 ? argb(255, 255, 224, 110) : white, true, 1);
        text(cx[2], lab, "WORLD", 7.0, gray, false, 1);
        snprintf(buf, sizeof buf, "%d-%d", hud.world, hud.level);
        text(cx[2], val, buf, 12.5, white, true, 1);
        if (hud.showTime)
        {
            const bool low = hud.time < 100;
            text(cx[3], lab, "TIME", 7.0, gray, false, 1);
            snprintf(buf, sizeof buf, "%d", hud.time);
            text(cx[3], val, buf, 12.5 + (low ? 0.6 * std::sin(frames * 0.3) : 0.0), low ? argb(255, 255, 120, 110) : white, true, 1);
        }
    }

    void drawBars()
    {
        const double top = gH - 10;
        rect(0, top, gW, gH, argb(150, 8, 10, 18));
        char buf[96];
        const bool laggy = lagShow > 0;
        snprintf(buf, sizeof buf, "FrameGen\xE2\x84\xA2 ON \xC2\xB7 AI Upscale \xC2\xB7 %s FPS", laggy ? std::to_string(lagPing).c_str() : "240");
        text(4, gH - 3, buf, 5.2, laggy ? argb(255, 255, 110, 100) : argb(255, 120, 230, 160), true, 0, false);
        snprintf(buf, sizeof buf, "XP %d", xp);
        text(gW - 4, gH - 3, buf, 5.2, argb(255, 255, 214, 102), true, 2, false);
        // the XP bar: a thin strip along the very bottom edge that lights up as XP is earned (100 XP per level)
        const double frac = (xp % 100) / 100.0;
        rect(0, gH - 1.2, gW, gH, argb(160, 40, 44, 60));
        rect(0, gH - 1.2, gW * frac, gH, argb(255, 255, 196, 40));
    }

    void drawLag()
    {
        if (lagShow <= 0) return;
        char buf[64];
        snprintf(buf, sizeof buf, "FPS drop \xC2\xB7 %d FPS", lagPing);
        const double x = 8, y = 48;
        for (int i = 0; i < 3; i++)
        {
            const double h = 3 + i * 2.2;
            rect(x + i * 3.4, y - h, x + i * 3.4 + 2.2, y, i == 0 ? argb(255, 255, 90, 80) : argb(110, 255, 90, 80));
        }
        text(x + 13, y - 0.4, buf, 6, argb(255, 255, 110, 100), true, 0, true);
    }

    void fillTri(double x0, double y0, double x1, double y1, double x2, double y2, u32 c)
    {
        const int minx = (int)std::floor(X(std::min(x0, std::min(x1, x2)))), maxx = (int)std::ceil(X(std::max(x0, std::max(x1, x2))));
        const int miny = (int)std::floor(Y(std::min(y0, std::min(y1, y2)))), maxy = (int)std::ceil(Y(std::max(y0, std::max(y1, y2))));
        const double ax = X(x0), ay = Y(y0), bx = X(x1), by = Y(y1), cx = X(x2), cy = Y(y2);
        const double den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
        if (std::fabs(den) < 1e-6) return;
        for (int y = miny; y <= maxy; y++)
            for (int x = minx; x <= maxx; x++)
            {
                const double l1 = ((by - cy) * (x - cx) + (cx - bx) * (y - cy)) / den;
                const double l2 = ((cy - ay) * (x - cx) + (ax - cx) * (y - cy)) / den;
                if (l1 >= 0 && l2 >= 0 && 1 - l1 - l2 >= 0) canvas.blendPx(x, y, c);
            }
    }

    /** The objective trail: dashes that march towards the flagpole. */
    void drawTrail()
    {
        return;   // the dashed trail was removed; only the objective indicator remains
        if (!guides || trail.size() < 2) return;
        double s = 0;
        const double phase = std::fmod(frames * 0.35, 9.0);
        const double r = std::max(1.0, (double)U(0.95));
        double total = 0;
        for (size_t i = 0; i + 1 < trail.size(); i++) total += std::hypot(trail[i + 1].first - trail[i].first, trail[i + 1].second - trail[i].second);
        for (size_t i = 0; i + 1 < trail.size(); i++)
        {
            float x0 = trail[i].first - scrollAbs, y0 = trail[i].second - yOffCur;
            const float x1 = trail[i + 1].first - scrollAbs, y1 = trail[i + 1].second - yOffCur;
            const double len = std::hypot(x1 - x0, y1 - y0);
            if (len < 1e-3) continue;
            for (double d = 0; d < len; d += 0.8)
            {
                const double sd = s + d;
                if (std::fmod(sd - phase + 90.0, 9.0) > 5.5) continue;
                const double px = x0 + (x1 - x0) * d / len, py = y0 + (y1 - y0) * d / len;
                const double fade = 1.0 - 0.55 * std::min(1.0, sd / std::max(60.0, total));
                canvas.fillCircle((int)X(px), (int)Y(py), (int)r, argb((int)(120 * fade), 110, 225, 255));
            }
            s += len;
        }
        // arrow head at the end
        const size_t n = trail.size();
        const double ex = trail[n - 1].first - scrollAbs, ey = trail[n - 1].second - yOffCur;
        const double dx = trail[n - 1].first - trail[n - 2].first, dy = trail[n - 1].second - trail[n - 2].second;
        const double dl = std::max(1e-3, std::hypot(dx, dy)), ux = dx / dl, uy = dy / dl;
        fillTri(ex + ux * 5, ey + uy * 5, ex - uy * 3.5, ey + ux * 3.5, ex + uy * 3.5, ey - ux * 3.5, argb(150, 110, 225, 255));
    }

    void drawMarkers()
    {
        if (!guides) return;
        for (int k = 0; k < nMarks; k++)
        {
            const Marker& m = marks[k];
            if (m.kind == 3 && !modalActive())
            {
                // the goal is further away than the screen: an arrow on the right edge
                const double w = textW(m.label, 5.2, true) + 7;
                const double ty = gH / 2.0;
                const u32 c3 = argb(255, 110, 225, 255);
                rect(gW - 8 - w, ty - 5, gW - 8, ty + 4, argb(190, 14, 16, 26), 3);
                text(gW - 8 - w / 2, ty + 1.2, m.label, 5.2, c3, true, 1, false);
                fillTri(gW - 6.6, ty - 3.2, gW - 6.6, ty + 3.2, gW - 1.2, ty, withAlpha(c3, 230));
                continue;
            }
            u32 col = argb(255, 255, 92, 92);
            if (m.kind == 1) col = argb(255, 120, 240, 150);
            else if (m.kind == 2) col = argb(255, 110, 225, 255);
            const double bob = std::sin(frames * 0.16 + k) * 1.5;
            const double cx = std::max(8, std::min(gW - 8, m.cx));
            const double tipY = m.top - yOffCur - 3 + bob;
            if (tipY < 36 || tipY > gH) continue;
            const double w = textW(m.label, 5.2, true) + 7;
            const double px0 = std::max(2.0, std::min(gW - 2.0 - w, cx - w / 2)), py1 = tipY - 6;
            rect(px0, py1 - 9, px0 + w, py1, argb(190, 14, 16, 26), 3);
            rect(px0, py1 - 9, px0 + w, py1 - 8.2, withAlpha(col, 200), 0);
            text(px0 + w / 2, py1 - 2.6, m.label, 5.2, col, true, 1, false);
            fillTri(cx - 3.2, py1 + 0.3, cx + 3.2, py1 + 0.3, cx, tipY, withAlpha(col, 230));
        }
    }

    void drawSparks()
    {
        for (auto& p : sparks)
        {
            const double a = 1.0 - (double)p.age / p.life;
            const double s = 0.9 + 0.9 * a;
            rect(p.x - s / 2, p.y - s / 2, p.x + s / 2, p.y + s / 2, withAlpha(p.color, (int)(255 * a)));
            if (((p.age / 3) & 1) == 0) rect(p.x - s * 1.4, p.y - 0.25, p.x + s * 1.4, p.y + 0.25, withAlpha(p.color, (int)(160 * a)));
        }
        for (auto& t : ftexts)
        {
            const double a = std::min(1.0, (t.life - t.age) / 12.0);
            text(t.x, t.y, t.s, 6.5, withAlpha(t.color, (int)(255 * a)), true, 1, true);
        }
    }

    //--- little pixel-art icons for the loot boxes (12x12) ---
    enum Icon { IC_COIN, IC_MUSH, IC_FLOWER, IC_STAR, IC_ONEUP, IC_HAT, IC_BLOCK, IC_USED };
    static const char* const* iconRows(int ic)
    {
        static const char* const coin[12] = { "....OOOO....", "...OYYYYO...", "..OYYWYYYO..", "..OYYWYYYO..", "..OYYWYYYO..", "..OYYWYYYO..",
                                            "..OYYWYYYO..", "..OYYWYYYO..", "..OYYYYYYO..", "..OYYYYYYO..", "...OYYYYO...", "....OOOO...." };
        static const char* const mush[12] = { "....RRRR....", "..RRRRRRRR..", ".RRWWRRRWWR.", "RRWWWWRRWWWR", "RRWWWWRRWWWR", "RRRWWRRRWWRR",
                                            ".RRRRRRRRRR.", "...SSSSSS...", "..SSKSSKSS..", "..SSKSSKSS..", "...SSSSSS...", "....SSSS...." };
        static const char* const flower[12] = { "....RRRR....", "..RRYYYYRR..", ".RYYWWWWYYR.", ".RYWKWWKWYR.", ".RYWWWWWWYR.", "..RYYWWYYR..",
                                              "...RRYYRR...", ".....GG.....", "..GG.GG.GG..", "...GGGGGG...", ".....GG.....", "....GGGG...." };
        static const char* const star[12] = { ".....YY.....", ".....YY.....", "....YYYY....", "YYYYYYYYYYYY", ".YYYYYYYYYY.", "..YYKYYKYY..",
                                            "...YYYYYY...", "...YYYYYY...", "..YYYYYYYY..", "..YYY..YYY..", ".YYY....YYY.", ".YY......YY." };
        static const char* const hat[12] = { "............", "............", "...KKKKKK...", "...KKKKKK...", "...KKKKKK...", "...KRRRRK...",
                                           "...KKKKKK...", ".KKKKKKKKKK.", "..KKKKKKKK..", "............", "............", "............" };
        static const char* const block[12] = { "BBBBBBBBBBBB", "BOYYYYYYYYOB", "BYYYBBBBYYYB", "BYYYBYYBYYYB", "BYYYYYYBYYYB", "BYYYYYBBYYYB",
                                             "BYYYYBBYYYYB", "BYYYYBYYYYYB", "BYYYYYYYYYYB", "BYYYYBYYYYYB", "BOYYYYYYYYOB", "BBBBBBBBBBBB" };
        static const char* const used[12] = { "BBBBBBBBBBBB", "BOYYYYYYYYOB", "BYYYYYYYYYYB", "BYYYYYYYYYYB", "BYYYYYYYYYYB", "BYYYYYYYYYYB",
                                            "BYYYYYYYYYYB", "BYYYYYYYYYYB", "BYYYYYYYYYYB", "BYYYYYYYYYYB", "BOYYYYYYYYOB", "BBBBBBBBBBBB" };
        switch (ic)
        {
        case IC_COIN: return coin;
        case IC_MUSH: case IC_ONEUP: return mush;
        case IC_FLOWER: return flower;
        case IC_STAR: return star;
        case IC_HAT: return hat;
        case IC_BLOCK: return block;
        default: return used;
        }
    }
    static u32 iconColor(int ic, char ch, int alpha)
    {
        switch (ch)
        {
        case 'R': return ic == IC_ONEUP ? argb(alpha, 70, 190, 80) : argb(alpha, 226, 52, 44);
        case 'W': return argb(alpha, 255, 255, 255);
        case 'S': return argb(alpha, 250, 218, 176);
        case 'K': return argb(alpha, 54, 28, 24);
        case 'G': return argb(alpha, 60, 190, 70);
        case 'Y': return ic == IC_USED ? argb(alpha, 178, 108, 60) : argb(alpha, 255, 208, 60);
        case 'O': return ic == IC_USED ? argb(alpha, 124, 68, 32) : argb(alpha, 238, 138, 32);
        case 'B': return ic == IC_USED ? argb(alpha, 72, 38, 16) : argb(alpha, 120, 58, 12);
        default: return 0;
        }
    }
    void drawIcon(int ic, double cx, double cy, double pu, int alpha, bool outline = true)
    {
        if (ic < 0 || alpha <= 0) return;
        const char* const* rows = iconRows(ic);
        const double x0 = cx - 6 * pu, y0 = cy - 6 * pu;
        const u32 dark = argb(alpha * 200 / 255, 20, 10, 24);
        if (outline && ic != IC_BLOCK && ic != IC_USED)
            for (int j = 0; j < 12; j++)
                for (int i = 0; i < 12; i++)
                {
                    if (rows[j][i] == '.') continue;
                    rect(x0 + (i - 1) * pu, y0 + j * pu, x0 + (i + 2) * pu, y0 + (j + 1) * pu, dark);
                    rect(x0 + i * pu, y0 + (j - 1) * pu, x0 + (i + 1) * pu, y0 + (j + 2) * pu, dark);
                }
        for (int j = 0; j < 12; j++)
            for (int i = 0; i < 12; i++)
            {
                const char ch = rows[j][i];
                if (ch == '.') continue;
                u32 c = iconColor(ic, ch, ic == IC_HAT ? alpha * 110 / 255 : alpha);
                rect(x0 + i * pu, y0 + j * pu, x0 + (i + 1) * pu, y0 + (j + 1) * pu, c);
            }
    }
    void glow(double cx, double cy, double r, u32 col, int a)
    {
        for (int k = 5; k >= 1; k--)
            canvas.fillCircle((int)X(cx), (int)Y(cy), (int)U(r * k / 5.0), withAlpha(col, a / 2));
    }
    void sparkle4(double cx, double cy, double r, u32 c)
    {
        rect(cx - r, cy - 0.35, cx + r, cy + 0.35, c);
        rect(cx - 0.35, cy - r, cx + 0.35, cy + r, c);
        rect(cx - r * 0.45, cy - r * 0.45, cx + r * 0.45, cy + r * 0.45, withAlpha(c, (int)((c >> 24) * 0.6)));
    }

    /** The loot box artwork (mystery block, the rising power-up, the reveal). */
    void drawLootArt(const Modal& m, double cx, double top, double h)
    {
        const double cy = top + h / 2;
        const double pu = 2.1;
        const double t = m.age;
        if (m.id == M_LOOT)
        {
            const double bob = std::sin(t * 0.09) * 1.6;
            glow(cx, cy + 4, 20 + 2 * std::sin(t * 0.12), argb(255, 255, 200, 60), 34);
            drawIcon(IC_BLOCK, cx, cy + 4 + bob, pu, 255, false);
            for (int i = 0; i < 4; i++)
            {
                const double a = std::fmod(t * 0.04 + i * 0.25, 1.0);
                sparkle4(cx + std::cos(i * 1.7 + t * 0.02) * 22, cy + 2 + std::sin(i * 2.3) * 12 - a * 4, 1.2 + 1.8 * std::sin(a * 3.14159), argb((int)(230 * std::sin(a * 3.14159)), 255, 240, 160));
            }
        }
        else if (m.id == M_LOOT_ROLL)
        {
            const double bcy = cy + 8;
            double dx = 0, dy = 0;
            if (t < 50) { const double amp = 0.3 + 2.4 * (t / 50.0); dx = std::sin(t * 1.9) * amp; dy = std::sin(t * 2.3) * amp * 0.4; }
            else if (t < 60) dy = -std::sin((t - 50) / 10.0 * 3.14159) * 4.5;    // the block bump, like in the game
            glow(cx, bcy, 18 + t * 0.15, argb(255, 255, 210, 80), 30 + (int)std::min(40.0, t * 0.8));
            drawIcon(t < 50 ? IC_BLOCK : IC_USED, cx + dx, bcy + dy, pu, 255, false);
            if (t >= 50)
            {
                const double k = t - 50;
                // rays and sparks from the burst
                const int a0 = (int)std::max(0.0, 220 - k * 6);
                for (int i = 0; i < 14; i++)
                {
                    const double an = i * 6.2831853 / 14 + 0.2, rr = 5 + k * 0.9;
                    sparkle4(cx + std::cos(an) * rr * 1.5, bcy - 4 + std::sin(an) * rr, 1.6, argb(a0, 255, 236, 140));
                }
                // the item rises, cycling like a slot machine, and lands on the real reward
                static const int tt[8] = { 0, 3, 6, 10, 15, 21, 28, 36 };
                int st = 0;
                for (int i = 0; i < 8; i++) if (k >= tt[i]) st = i;
                const int kind = (st >= 7) ? lootKind : (lootKind + 1 + st * 2) % 6;
                const double rise = std::min(1.0, k / 16.0), ease = 1 - (1 - rise) * (1 - rise);
                const double iy = bcy - 8 - 20 * ease;
                const double sc = 0.3 + 0.7 * ease + ((st >= 7) ? 0.08 * std::sin(k * 0.5) : 0.0);
                glow(cx, iy, 15, argb(255, 255, 240, 160), 40);
                drawIcon(lootIconFor(kind), cx, iy, pu * sc, 255);
            }
        }
        else if (m.id == M_LOOT_RESULT)
        {
            const double grow = std::min(1.0, t / 14.0);
            const double bounce = 1.0 + 0.1 * std::sin(t * 0.18);
            const u32 acc = m.accent ? m.accent : argb(255, 255, 255, 255);
            glow(cx, cy, (24 + 3 * std::sin(t * 0.1)) * grow, acc, 46);
            for (int i = 0; i < 6; i++)
            {
                const double an = t * 0.03 + i * 1.0471976, rr = 24;
                sparkle4(cx + std::cos(an) * rr, cy + std::sin(an) * rr * 0.8, 1.4 + 1.2 * std::sin(t * 0.2 + i), withAlpha(acc, 230));
            }
            if (m.icon >= 0)
            {
                if (m.iconCount > 1)
                {
                    drawIcon(m.icon, cx - 11, cy + 3, pu * 0.72 * grow, 255);
                    drawIcon(m.icon, cx + 11, cy + 3, pu * 0.72 * grow, 255);
                    drawIcon(m.icon, cx, cy - 2, pu * 0.86 * grow * bounce, 255);
                }
                else drawIcon(m.icon, cx, cy, pu * 1.1 * grow * bounce, 255);
            }
        }
    }

    void drawSleep(const Modal& m)
    {
        rect(0, 0, gW, gH, argb(255, 4, 6, 14));
        const double t = m.age;
        canvas.fillCircle((int)X(gW * 0.5 - 46), (int)Y(gH * 0.5 - 6), (int)U(15), argb(255, 236, 232, 200));
        canvas.fillCircle((int)X(gW * 0.5 - 40), (int)Y(gH * 0.5 - 10), (int)U(13), argb(255, 4, 6, 14));
        text(gW / 2.0 + 10, gH / 2.0 - 4, "Sleep mode", 17, argb(255, 255, 255, 255), true, 1, false);
        text(gW / 2.0 + 10, gH / 2.0 + 12, "Press Enter to resume.", 6.6, argb(255, 150, 160, 185), false, 1, false);
        for (int i = 0; i < 3; i++)
        {
            const double a = std::fmod(t * 0.012 + i / 3.0, 1.0);
            text(gW / 2.0 + 56 + i * 7 + a * 10, gH / 2.0 - 22 - a * 22, i == 0 ? "z" : "Z", 7 + i * 2.5, argb((int)(230 * std::sin(a * 3.14159)), 180, 200, 255), true, 1, false);
        }
    }

    void drawConfetti()
    {
        for (auto& p : confetti)
        {
            const double s = p.size * ((p.age / 6) % 2 ? 1.0 : 0.55);
            rect(p.x, p.y, p.x + s, p.y + p.size, p.color);
        }
    }

    void drawWasted()
    {
        rect(0, 0, gW, gH, argb(95, 20, 20, 30));
        rect(0, gH / 2.0 - 20, gW, gH / 2.0 + 20, argb(175, 0, 0, 0));
        double sz = 30;
        while (sz > 10 && textW(wastedText, sz, true) > gW - 16) sz -= 2;
        text(gW / 2.0, gH / 2.0 + sz / 3.0, wastedText, sz, argb(255, 205, 28, 28), true, 1, false);
    }

    /** One quiet line at the bottom of the screen: "Bug #1234 Enemy physics anomaly". */
    void drawBugToast()
    {
        if (bugToast.life <= 0) return;
        double alpha = std::min(1.0, bugToast.age / 10.0);
        if (bugToast.age > bugToast.life - 20) alpha = std::max(0.0, (bugToast.life - bugToast.age) / 20.0);
        const int a = (int)(alpha * 200);
        const std::string line = bugToast.sub + "  " + bugToast.text;
        text(gW / 2.0, gH - 13.2, line, 5.0, argb(a, 214, 206, 236), true, 1, true);
    }

    void drawBanner()
    {
        if (banner.life <= 0) return;
        const double t = banner.age;
        double e = std::min(1.0, t / 9.0);
        e = 1.0 - (1.0 - e) * (1.0 - e);
        const double size = 22.0 * (1.0 + 0.9 * (1.0 - e));
        double alpha = 1.0;
        if (banner.age > banner.life - 14) alpha = std::max(0.0, (banner.life - banner.age) / 14.0);
        const int a = (int)(alpha * 255);
        const double y = 78 + (1.0 - e) * 8;
        float px = std::max(9.0f, U(size));
        float wpx = font.measure(banner.text, px, true);
        const float maxW = U(gW - 14);
        if (wpx > maxW) { px *= maxW / wpx; wpx = maxW; }
        const float xx = X(gW / 2.0) - wpx / 2, yy = Y(y);
        const float o = std::max(1.5f, px / 11.0f);
        const u32 dark = argb(a * 230 / 255, 20, 10, 30);
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                if (dx || dy) font.draw(canvas, xx + dx * o, yy + dy * o, banner.text, px, dark, true, false);
        font.draw(canvas, xx, yy, banner.text, px, withAlpha(banner.color, a), true, false);
        if (!banner.sub.empty())
            text(gW / 2.0, y + 11, banner.sub, 6.4, withAlpha(argb(255, 235, 225, 255), a), true, 1, true);
        else if (banner.combo >= 2)
        {
            char b[32]; snprintf(b, sizeof b, "x%d COMBO", banner.combo);
            text(gW / 2.0, y + 11, b, 8, withAlpha(argb(255, 255, 255, 255), a), true, 1, true);
        }
    }

    /** Console-style achievement pop-up, bottom middle: a medal pops in, spins, and unrolls. */


    //-----------------------------------------------------------------
    // friends toast, event pill, combo meter, boss bar, rain
    //-----------------------------------------------------------------
    void drawFriend()
    {
        if (frd.life <= 0) return;
        const double t = frd.age;
        double e = std::min(1.0, t / 14.0); e = 1 - (1 - e) * (1 - e);
        double out = frd.age > frd.life - 16 ? (frd.age - (frd.life - 16)) / 16.0 : 0.0;
        const double W = 128, H = 22, x0 = 4 - (1 - e) * (W + 8) - out * (W + 8), y0 = gH - 52;
        rect(x0, y0, x0 + W, y0 + H, argb(225, 20, 24, 38), 5);
        rect(x0, y0, x0 + 2.2, y0 + H, argb(255, 74, 222, 128), 1);
        discAt(x0 + 13, y0 + H / 2, 7.2, withAlpha(frd.col, 255));
        text(x0 + 13, y0 + H / 2 + 2.6, std::string(1, frd.name[0]), 7.2, argb(255, 255, 255, 255), true, 1, false);
        discAt(x0 + 19.5, y0 + H / 2 + 5.2, 2.0, argb(255, 20, 24, 38)); discAt(x0 + 19.5, y0 + H / 2 + 5.2, 1.4, argb(255, 74, 222, 128));
        text(x0 + 25, y0 + 9.2, frd.name, 6.6, argb(255, 255, 255, 255), true, 0, false);
        std::string m2 = frd.msg;
        double ds = 5.0;
        while (ds > 3.8 && textW(m2, ds, false) > W - 30) ds -= 0.2;
        text(x0 + 25, y0 + 17.2, m2, ds, argb(255, 170, 178, 198), false, 0, false);
    }

    void drawEvent()
    {
        if (evLeft <= 0) return;
        static const char* const evName[3] = { "DOUBLE COINS", "FIREWORKS", "BONUS XP" };
        const double e = std::min(1.0, (evTotal - evLeft) / 14.0);
        const double W = 62, x0 = 5, y0 = 44 - (1 - e) * 10;
        rect(x0, y0, x0 + W, y0 + 17, argb(215, 40, 30, 8), 4);
        rect(x0, y0, x0 + W, y0 + 1.4, argb(255, 255, 196, 40), 1);
        text(x0 + 5, y0 + 7.6, "EVENT", 4.2, argb(255, 255, 214, 102), true, 0, false);
        char b[16]; snprintf(b, sizeof b, "0:%02d", (evLeft + 59) / 60);
        text(x0 + W - 5, y0 + 7.6, b, 4.6, argb(255, 255, 255, 255), true, 2, false);
        text(x0 + 5, y0 + 14.2, evName[std::max(0, std::min(2, evType))], 5.0, argb(255, 255, 255, 255), true, 0, false);
        rect(x0 + 3, y0 + 15.6, x0 + 3 + (W - 6) * (evLeft / (double)evTotal), y0 + 16.6, argb(255, 255, 196, 40), 0.5);
    }

    void drawComboMeter()
    {
        const int since = playFrames - lastStompFrame;
        if (combo < 2 || since > 150) return;
        const double f = 1.0 - since / 150.0;
        const double cx = 224, y0 = 44, W = 52;
        const double pop = since < 8 ? (8 - since) * 0.25 : 0.0;
        const int g = (int)std::max(60.0, 214 - combo * 30.0);
        rect(cx - W / 2, y0 - pop, cx + W / 2, y0 + 17 - pop, argb(220, 40, 14, 10), 4);
        rect(cx - W / 2, y0 - pop, cx + W / 2, y0 + 1.4 - pop, argb(255, 255, g, 60), 1);
        char b[24]; snprintf(b, sizeof b, "COMBO x%d", combo);
        text(cx, y0 + 8.2 - pop, b, 6.2 + std::min(2.0, pop), argb(255, 255, g, 70), true, 1, false);
        rect(cx - W / 2 + 4, y0 + 11.6 - pop, cx + W / 2 - 4, y0 + 13.6 - pop, argb(255, 70, 40, 30), 1);
        rect(cx - W / 2 + 4, y0 + 11.6 - pop, cx - W / 2 + 4 + (W - 8) * f, y0 + 13.6 - pop, argb(255, 255, g, 60), 1);
    }

    void drawBoss()
    {
        if (!bossOn || bossMax <= 0 || bossHold <= 0) return;
        const double e = std::min(1.0, bossHold / 24.0), ee = 1 - (1 - e) * (1 - e);
        const double W = 104, x0 = (gW - W) / 2, y0 = 44 - (1 - ee) * 14;
        bossDisp += (bossHp - bossDisp) * 0.04; if (std::fabs(bossHp - bossDisp) < 0.02) bossDisp = bossHp;
        if (bossDisp < 0 || bossDisp > bossMax + 0.5) bossDisp = bossHp;
        rect(x0, y0, x0 + W, y0 + 20, argb(225, 30, 10, 14), 4);
        rect(x0, y0, x0 + W, y0 + 1.4, argb(255, 239, 68, 68), 1);
        text(x0 + 6, y0 + 8.4, "BOWSER", 6.6, argb(255, 255, 255, 255), true, 0, false);
        text(x0 + W - 6, y0 + 8.4, "Lv. 50", 5.0, argb(255, 255, 190, 120), true, 2, false);
        const double bx0 = x0 + 6, bx1 = x0 + W - 6, by0 = y0 + 12, by1 = y0 + 17;
        rect(bx0, by0, bx1, by1, argb(255, 60, 24, 28), 2);
        rect(bx0, by0, bx0 + (bx1 - bx0) * bossDisp / bossMax, by1, argb(255, 250, 204, 21), 2);
        rect(bx0, by0, bx0 + (bx1 - bx0) * bossHp / bossMax, by1, argb(255, 239, 68, 68), 2);
        rect(bx0, by0, bx0 + (bx1 - bx0) * bossHp / bossMax, by0 + 1.6, argb(90, 255, 255, 255), 1);
        for (int i = 1; i < bossMax; i++) { const double xx = bx0 + (bx1 - bx0) * i / bossMax; rect(xx - 0.3, by0, xx + 0.3, by1, argb(200, 30, 10, 14)); }
    }


    void drawMicAlert(double x0, double y0, double W, double H, int age)
    {
        rect(x0, y0, x0 + W, y0 + H, argb(255, 38, 40, 54), 3);
        rect(x0, y0, x0 + W, y0 + H, argb(0, 0, 0, 0), 3);
        rect(x0, y0, x0 + 1.6, y0 + H, argb(255, 239, 68, 68), 0.8);
        // a little microphone
        const double mx = x0 + 9, my = y0 + H / 2;
        rect(mx - 2, my - 5, mx + 2, my + 1.5, argb(255, 255, 255, 255), 2);
        rect(mx - 3.6, my - 1, mx - 3.0, my + 3, argb(255, 255, 255, 255));
        rect(mx + 3.0, my - 1, mx + 3.6, my + 3, argb(255, 255, 255, 255));
        rect(mx - 3.6, my + 3, mx + 3.6, my + 3.6, argb(255, 255, 255, 255));
        rect(mx - 0.4, my + 3.6, mx + 0.4, my + 6, argb(255, 255, 255, 255));
        text(x0 + 17, y0 + 7.2, "Voice chat", 5.4, argb(255, 255, 255, 255), true, 0, false);
        text(x0 + 17, y0 + 13.6, "Enable your mic in settings", 4.0, argb(255, 190, 198, 214), false, 0, false);
    }

    void drawCornerAd()
    {
        if (!cad.on) return;
        const double e = easeOut(cad.age / 10.0);
        uiA = e;
        const double W = 104, H = 68;
        const double x0 = (cad.corner & 1) ? gW - W - 5 : 5;
        const double y0 = ((cad.corner & 2) ? 64.0 : gH - 12.0 - H) + (1 - e) * 8 * ((cad.corner & 2) ? -1 : 1);
        for (int i = 1; i <= 3; i++) rect(x0 - i, y0 - i + 2, x0 + W + i, y0 + H + i + 2, argb(14, 0, 0, 0), 3 + i);
        rect(x0, y0, x0 + W, y0 + H, argb(255, 247, 248, 251), 3);
        rect(x0, y0, x0 + W, y0 + 11, argb(255, 228, 231, 238), 3);
        rect(x0, y0 + 6, x0 + W, y0 + 11, argb(255, 228, 231, 238));
        text(x0 + 4, y0 + 7.6, "Ad", 4.6, argb(255, 100, 106, 124), true, 0, false);
        const double cx0 = x0 + W - 12.5, cy0 = y0 + 1.3, cx1 = x0 + W - 2.5, cy1 = y0 + 9.7;
        const bool hov = mouseX >= cx0 && mouseX <= cx1 && mouseY >= cy0 && mouseY <= cy1 && !cad.mic;
        rect(cx0, cy0, cx1, cy1, hov ? argb(255, 232, 64, 64) : argb(255, 208, 212, 222), 2);
        text((cx0 + cx1) / 2, cy1 - 1.8, "\xC3\x97", 7.2, hov ? argb(255, 255, 255, 255) : argb(255, 90, 96, 112), true, 1, false);
        cadX = { cx0 - 1, cy0 - 1, cx1 + 1, cy1 + 1, 100 };
        static const int cols[5][6] = { { 190, 40, 50, 250, 120, 90 }, { 30, 120, 90, 90, 210, 150 }, { 20, 110, 70, 120, 200, 90 }, { 90, 50, 170, 220, 110, 200 }, { 220, 90, 20, 255, 190, 60 } };
        const int pg = cad.page % 5;
        const double ax0 = x0 + 4, ax1 = x0 + W - 4, ay0 = y0 + 14, ay1 = ay0 + 30;
        for (int i = 0; i < 6; i++)
        {
            const double f = i / 5.0;
            rect(ax0, ay0 + i * 5.0, ax1, ay0 + (i + 1) * 5.0, argb(255, (int)(cols[pg][0] + (cols[pg][3] - cols[pg][0]) * f), (int)(cols[pg][1] + (cols[pg][4] - cols[pg][1]) * f), (int)(cols[pg][2] + (cols[pg][5] - cols[pg][2]) * f)));
        }
        const double ac = (ax0 + ax1) / 2, am = (ay0 + ay1) / 2, bob = std::sin(cad.age * 0.08) * 1.2;
        static const int ics[5] = { IC_MUSH, IC_COIN, IC_BLOCK, IC_STAR, IC_FLOWER };
        glow(ac, am, 14, argb(255, 255, 255, 255), 26);
        drawIcon(ics[pg], ac, am + bob, 1.7, 255, true);
        drawIcon(IC_COIN, ax0 + 10, am - 4 + std::sin(cad.age * 0.07) * 1.5, 0.6, 200, false);
        drawIcon(IC_COIN, ax1 - 10, am + 4 + std::sin(cad.age * 0.07 + 2) * 1.5, 0.6, 200, false);
        text(x0 + 6, ay1 + 8.6, cad.brand, 6.2, argb(255, 28, 32, 48), true, 0, false);
        text(x0 + 6, ay1 + 15.2, cad.tag, 4.6, argb(255, 100, 106, 124), false, 0, false);
        rect(x0 + 2, y0 + H - 2, x0 + 2 + (W - 4) * std::max(0.0, 1.0 - cad.age / 300.0), y0 + H - 0.8, argb(255, 250, 190, 30));
        if (cad.mic) drawMicAlert(x0 + W - 64, y0 + 1.0, 62, 15, cad.age);
        uiA = 1.0;
    }

    void drawWaterFx()
    {
        if (!bgPlay || bgArea != 0) return;
        const double top = 33.0 - yOffCur;   // the water starts under the status bar
        // slanted light shafts from the surface, fading with depth
        for (int i = 0; i < 4; i++)
        {
            const double x0 = std::fmod(i * 72.0 + frames * (0.10 + i * 0.025) + 4096.0, (double)(gW + 90)) - 50;
            const double wdt = 11 + i * 4;
            for (int j = 0; j < 9; j++)
            {
                const double y0 = top + j * ((gH - top) / 9.0), y1 = y0 + (gH - top) / 9.0 + 0.5;
                const double sh0 = j * 3.2, sh1 = (j + 1) * 3.2;
                const int a = (int)(40 * (1.0 - j / 9.0));
                if (a <= 0) continue;
                fillTri(x0 + sh0, y0, x0 + sh0 + wdt, y0, x0 + sh1, y1, argb(a, 220, 245, 255));
                fillTri(x0 + sh0 + wdt, y0, x0 + sh1 + wdt, y1, x0 + sh1, y1, argb(a, 220, 245, 255));
            }
        }
        // caustics: wavy bright lines drifting across the water
        for (int k = 0; k < 7; k++)
        {
            const double base = top + 10 + k * ((gH - top - 20) / 7.0);
            const int a = (int)(30 * (1.0 - (base - top) / (gH - top)) + 8);
            for (double x = 0; x < gW; x += 2.0)
            {
                const double y = base + std::sin(x * 0.07 + frames * 0.05 * (k % 2 ? 1 : -1) + k * 1.7) * 2.6 + std::sin(x * 0.19 - frames * 0.08) * 0.9;
                rect(x, y, x + 2.2, y + 0.9, argb(a, 200, 240, 255));
            }
        }
        // bubbles rising through the water
        for (int i = 0; i < 24; i++)
        {
            const uint32_t h1 = hsh(i, 21), h2 = hsh(i, 22);
            const double sp = 0.35 + (h2 & 7) * 0.09;
            const double span = gH - top + 8;
            const double y = gH + 4 - std::fmod((h2 >> 4) % 1000 / 1000.0 * span + frames * sp, span);
            if (y < top) continue;
            const double x = (h1 % 1000) / 1000.0 * gW + std::sin(frames * 0.05 + i) * 3.0;
            const double r = 0.9 + (h1 >> 12 & 3) * 0.55;
            discAt(x, y, r + 0.6, argb(110, 230, 248, 255));
            discAt(x, y, r, argb(120, 40, 110, 210));
            discAt(x - r * 0.35, y - r * 0.35, r * 0.35, argb(200, 255, 255, 255));
        }
        // the deeper, the darker
        for (int j = 0; j < 8; j++)
        {
            const double y0 = gH - 56 + j * 7.0;
            rect(0, y0, gW, y0 + 7.2, argb(7 + j * 2, 0, 20, 60));
        }
    }

    void drawXTexts()
    {
        for (const XText& t : xtexts) text(t.x, t.y, t.s, t.size, argb(255, 255, 255, 255), true, t.align, true);
    }


    void drawHat()
    {
        if (!hatOn || !hud.visible || wasted || deathPending) return;
        const double cx = (plUlx + plLrx) / 2.0, top = plUly - yOffCur;
        if (plLrx <= plUlx) return;
        const double by = top + 2.2;   // the brim rests on the head
        const u32 dk = argb(255, 22, 20, 28), hi = argb(255, 64, 62, 76), band = argb(255, 214, 40, 52);
        rect(cx - 7.5, by - 1.6, cx + 7.5, by + 1.0, dk, 0.8);                 // brim
        rect(cx - 4.6, by - 9.4, cx + 4.6, by - 1.2, dk, 0.8);                 // crown
        rect(cx - 4.6, by - 3.6, cx + 4.6, by - 1.9, band);                    // band
        rect(cx - 3.4, by - 8.8, cx - 2.4, by - 4.2, hi);                      // shine
        rect(cx - 8.3, by - 0.6, cx + 8.3, by + 0.4, argb(70, 0, 0, 0));       // soft shadow on the face
    }

    /** Flames burst in from both sides of the screen, flicker, then die down. */
    void drawFireAura()
    {
        if (fireFxT <= 0 || !hud.visible) return;
        const double I = std::min(1.0, (150 - fireFxT) / 14.0) * std::min(1.0, fireFxT / 45.0);
        if (I <= 0.01) return;
        const double t = frames * 0.11;
        for (int side = 0; side < 2; side++)
            for (double y = 0; y < gH; y += 2.0)
            {
                const double n = vnoise((float)(y * 0.09 + side * 17), (float)(t)) * 0.65 + vnoise((float)(y * 0.23 + side * 5), (float)(t * 2.3)) * 0.35;
                const double L = I * (7 + 40 * n * n * 1.6) + I * 6;
                struct Layer { double f; int r, g, b, a; };
                static const Layer ly[4] = { { 1.00, 200, 30, 10, 120 }, { 0.78, 255, 92, 18, 170 }, { 0.52, 255, 170, 40, 210 }, { 0.28, 255, 240, 150, 235 } };
                for (const Layer& l : ly)
                {
                    const double len = L * l.f, a = l.a * std::min(1.0, I * 1.4);
                    if (side == 0) rect(0, y, len, y + 2.2, argb((int)a, l.r, l.g, l.b));
                    else rect(gW - len, y, gW, y + 2.2, argb((int)a, l.r, l.g, l.b));
                }
            }
    }

    void drawRain()
    {
        if (rainFx < 0.05f || !bgPlay || bgArea != 1) return;
        const int N = (int)(110 * rainFx);
        for (int i = 0; i < N; i++)
        {
            const uint32_t h1 = hsh(i, 11), h2 = hsh(i, 12);
            const double sp = 3.2 + (h2 & 7) * 0.35;
            const double x = std::fmod((h1 % 1000) / 1000.0 * gW + frames * 0.5 * (1 + (i & 1) * 0.0), (double)gW);
            const double y = std::fmod((h2 >> 3) % 1000 / 1000.0 * (gH + 12) + frames * sp, (double)(gH + 12)) - 8;
            rect(x, y, x + 0.35, y + 5.0, argb((int)(95 * rainFx), 190, 212, 255));
        }
    }

    //-----------------------------------------------------------------
    // Achievement medals: every achievement has its own icon and colour
    //-----------------------------------------------------------------
    enum Glyph { G_STAR, G_PLAY, G_ARR_R, G_ARR_L, G_ARR_U, G_ARR_D, G_BOLT, G_CLOCK, G_PAUSE, G_HEART, G_SKULL, G_FLAG, G_GEAR, G_TROPHY, G_BAG, G_CHECK,
                 G_BUG, G_FIRE, G_BRICK, G_WIFI, G_DICE, G_BOOK, G_SCREEN, G_PAPER, G_PIPE, G_CASTLE, G_BOOT, G_HOURGLASS, G_GEM, G_CHECKER, G_DOOR,
                 G_COIN, G_MUSH, G_ONEUP, G_BLOCK, G_FLOWER, G_COUNT };

    static int glyphFor(int idx)
    {
        static const int base[38] = { G_STAR, G_PLAY, G_ARR_R, G_ARR_L, G_ARR_U, G_HEART, G_BOLT, G_ARR_D, G_CLOCK, G_PAUSE, G_COIN, G_BAG,
                                      G_DICE, G_MUSH, G_BOOT, G_BOOK, G_SKULL, G_HOURGLASS, G_FLAG, G_GEAR, G_SCREEN, G_TROPHY,
                                      G_PAPER, G_BAG, G_BLOCK, G_BRICK, G_FIRE, G_STAR, G_WIFI, G_ONEUP, G_GEM, G_FLOWER, G_CHECKER, G_BUG, G_SCREEN, G_BAG, G_PAPER, G_CHECK };
        if (idx < 38) return base[idx];
        if (idx < 44) return G_COIN;
        if (idx < 76) return ((idx - 44) % 4 == 3) ? G_CASTLE : G_DOOR;
        if (idx >= 108)
        {
            static const int kg[KT_COUNT] = { G_BOOT, G_SKULL, G_BUG, G_BRICK, G_FIRE, G_BOLT, G_WIFI, G_GEAR, G_HEART, G_DICE, G_STAR };
            return kg[((idx - 108) / 6) % KT_COUNT];
        }
        return ((idx - 76) % 4 == 3) ? G_TROPHY : G_FLAG;
    }
    static void hsv(double h, double sat, double v, int& r, int& g, int& b)
    {
        h = h - std::floor(h);
        const double c = v * sat, hh = h * 6, x = c * (1 - std::fabs(std::fmod(hh, 2.0) - 1)), m = v - c;
        double rr = 0, gg = 0, bb = 0;
        if (hh < 1) { rr = c; gg = x; } else if (hh < 2) { rr = x; gg = c; } else if (hh < 3) { gg = c; bb = x; }
        else if (hh < 4) { gg = x; bb = c; } else if (hh < 5) { rr = x; bb = c; } else { rr = c; bb = x; }
        r = (int)((rr + m) * 255); g = (int)((gg + m) * 255); b = (int)((bb + m) * 255);
    }
    void fillPoly(const double* gx, const double* gy, int n, u32 c)
    {
        double px[16], py[16];
        double minx = 1e9, maxx = -1e9, miny = 1e9, maxy = -1e9;
        for (int i = 0; i < n; i++) { px[i] = X(gx[i]); py[i] = Y(gy[i]); minx = std::min(minx, px[i]); maxx = std::max(maxx, px[i]); miny = std::min(miny, py[i]); maxy = std::max(maxy, py[i]); }
        for (int y = (int)miny; y <= (int)maxy + 1; y++)
            for (int x = (int)minx; x <= (int)maxx + 1; x++)
            {
                bool in = false;
                for (int i = 0, j = n - 1; i < n; j = i++)
                    if (((py[i] > y) != (py[j] > y)) && (x < (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i])) in = !in;
                if (in) canvas.blendPx(x, y, c);
            }
    }
    void polyAt(double cx, double cy, double r, const double* ux, const double* uy, int n, u32 c, double rot = 0)
    {
        double gx[16], gy[16];
        const double cs = std::cos(rot), sn = std::sin(rot);
        for (int i = 0; i < n; i++) { gx[i] = cx + (ux[i] * cs - uy[i] * sn) * r; gy[i] = cy + (ux[i] * sn + uy[i] * cs) * r; }
        fillPoly(gx, gy, n, c);
    }
    void discAt(double cx, double cy, double r, u32 c) { canvas.fillCircle((int)X(cx), (int)Y(cy), std::max(1, (int)U(r)), c); }
    void boxAt(double cx, double cy, double r, double a, double b, double c2, double d, u32 col) { rect(cx + a * r, cy + b * r, cx + c2 * r, cy + d * r, col); }

    /** Draws glyph g inside a medal of radius r (game units); bg is the medal colour (used for cut-outs). */
    void drawGlyph(int g, double cx, double cy, double r, int al, u32 bg, const std::string& label = "")
    {
        const u32 W = argb(al, 255, 255, 255), D = withAlpha(bg, al);
        const double q = r * 0.62;
        switch (g)
        {
        case G_STAR: fillStar(X(cx), Y(cy), U(q * 1.15), 0, W); break;
        case G_PLAY: { const double ux[] = { 0.75, -0.55, -0.55 }, uy[] = { 0, -0.8, 0.8 }; polyAt(cx, cy, q, ux, uy, 3, W); break; }
        case G_ARR_R: case G_ARR_L: case G_ARR_U: case G_ARR_D:
        {
            const double ux[] = { -0.8, 0.1, 0.1, 0.85, 0.1, 0.1, -0.8 }, uy[] = { -0.25, -0.25, -0.65, 0, 0.65, 0.25, 0.25 };
            const double rot = g == G_ARR_R ? 0 : g == G_ARR_L ? 3.14159265 : g == G_ARR_U ? -1.5707963 : 1.5707963;
            polyAt(cx, cy, q, ux, uy, 7, W, rot); break;
        }
        case G_BOLT: { const double ux[] = { 0.25, -0.5, -0.05, -0.25, 0.55, 0.1 }, uy[] = { -0.95, 0.1, 0.1, 0.95, -0.15, -0.15 }; polyAt(cx, cy, q, ux, uy, 6, W); break; }
        case G_CLOCK:
            discAt(cx, cy, q * 0.95, W); discAt(cx, cy, q * 0.72, D);
            boxAt(cx, cy, q, -0.06, -0.55, 0.06, 0.05, W); boxAt(cx, cy, q, -0.06, -0.06, 0.42, 0.06, W); break;
        case G_PAUSE: boxAt(cx, cy, q, -0.6, -0.7, -0.15, 0.7, W); boxAt(cx, cy, q, 0.15, -0.7, 0.6, 0.7, W); break;
        case G_HEART:
        {
            discAt(cx - q * 0.4, cy - q * 0.25, q * 0.52, W); discAt(cx + q * 0.4, cy - q * 0.25, q * 0.52, W);
            const double ux[] = { -0.88, 0.88, 0 }, uy[] = { -0.05, -0.05, 0.92 }; polyAt(cx, cy, q, ux, uy, 3, W); break;
        }
        case G_SKULL:
            discAt(cx, cy - q * 0.2, q * 0.78, W); boxAt(cx, cy, q, -0.42, 0.3, 0.42, 0.85, W);
            discAt(cx - q * 0.3, cy - q * 0.18, q * 0.22, D); discAt(cx + q * 0.3, cy - q * 0.18, q * 0.22, D);
            boxAt(cx, cy, q, -0.14, 0.38, -0.08, 0.85, D); boxAt(cx, cy, q, 0.08, 0.38, 0.14, 0.85, D); break;
        case G_FLAG:
        {
            boxAt(cx, cy, q, -0.7, -0.9, -0.55, 0.9, W);
            const double ux[] = { -0.55, 0.85, -0.55 }, uy[] = { -0.9, -0.45, 0.0 }; polyAt(cx, cy, q, ux, uy, 3, W); break;
        }
        case G_GEAR:
            for (int i = 0; i < 8; i++)
            {
                const double a = i * 0.7853982, ux[] = { -0.16, 0.16, 0.16, -0.16 }, uy[] = { -0.98, -0.98, -0.45, -0.45 };
                polyAt(cx, cy, q, ux, uy, 4, W, a);
            }
            discAt(cx, cy, q * 0.68, W); discAt(cx, cy, q * 0.3, D); break;
        case G_TROPHY:
        {
            const double ux[] = { -0.62, 0.62, 0.42, -0.42 }, uy[] = { -0.8, -0.8, 0.1, 0.1 }; polyAt(cx, cy, q, ux, uy, 4, W);
            discAt(cx - q * 0.72, cy - q * 0.4, q * 0.3, W); discAt(cx - q * 0.72, cy - q * 0.4, q * 0.14, D);
            discAt(cx + q * 0.72, cy - q * 0.4, q * 0.3, W); discAt(cx + q * 0.72, cy - q * 0.4, q * 0.14, D);
            boxAt(cx, cy, q, -0.13, 0.1, 0.13, 0.5, W); boxAt(cx, cy, q, -0.5, 0.5, 0.5, 0.82, W); break;
        }
        case G_BAG:
            rect(cx - q * 0.62, cy - q * 0.2, cx + q * 0.62, cy + q * 0.85, W, q * 0.18);
            discAt(cx, cy - q * 0.3, q * 0.38, W); discAt(cx, cy - q * 0.3, q * 0.2, D);
            discAt(cx, cy + q * 0.3, q * 0.2, D); break;
        case G_CHECK: { const double ux[] = { -0.85, -0.5, -0.15, 0.55, 0.9, -0.15 }, uy[] = { 0.05, -0.3, 0.0, -0.7, -0.35, 0.72 }; polyAt(cx, cy, q, ux, uy, 6, W); break; }
        case G_BUG:
            discAt(cx, cy + q * 0.15, q * 0.55, W); discAt(cx, cy - q * 0.5, q * 0.3, W);
            for (int i = 0; i < 3; i++) { boxAt(cx, cy, q, -0.95, -0.05 + i * 0.35, -0.45, 0.02 + i * 0.35, W); boxAt(cx, cy, q, 0.45, -0.05 + i * 0.35, 0.95, 0.02 + i * 0.35, W); }
            boxAt(cx, cy, q, -0.04, -0.2, 0.04, 0.7, D); break;
        case G_FIRE:
        {
            const double ux[] = { 0.0, 0.5, 0.62, 0.3, -0.3, -0.62, -0.5, -0.12 }, uy[] = { -0.95, -0.25, 0.4, 0.85, 0.85, 0.4, -0.2, -0.4 };
            polyAt(cx, cy, q, ux, uy, 8, W);
            discAt(cx, cy + q * 0.45, q * 0.28, D); break;
        }
        case G_BRICK:
            rect(cx - q * 0.9, cy - q * 0.6, cx + q * 0.9, cy + q * 0.6, W, 0.8);
            boxAt(cx, cy, q, -0.9, -0.05, 0.9, 0.05, D); boxAt(cx, cy, q, -0.05, -0.6, 0.05, 0.0, D); boxAt(cx, cy, q, 0.4, 0.0, 0.5, 0.6, D); boxAt(cx, cy, q, -0.5, 0.0, -0.4, 0.6, D); break;
        case G_WIFI:
            boxAt(cx, cy, q, -0.8, 0.35, -0.5, 0.85, W); boxAt(cx, cy, q, -0.25, 0.05, 0.05, 0.85, W); boxAt(cx, cy, q, 0.3, -0.45, 0.6, 0.85, W);
            boxAt(cx, cy, q, 0.7, -0.85, 1.0, 0.85, withAlpha(W, al / 3)); break;
        case G_DICE:
            rect(cx - q * 0.8, cy - q * 0.8, cx + q * 0.8, cy + q * 0.8, W, q * 0.25);
            discAt(cx - q * 0.4, cy - q * 0.4, q * 0.15, D); discAt(cx + q * 0.4, cy + q * 0.4, q * 0.15, D); discAt(cx, cy, q * 0.15, D);
            discAt(cx + q * 0.4, cy - q * 0.4, q * 0.15, D); discAt(cx - q * 0.4, cy + q * 0.4, q * 0.15, D); break;
        case G_BOOK:
            rect(cx - q * 0.85, cy - q * 0.7, cx + q * 0.85, cy + q * 0.7, W, 0.8);
            boxAt(cx, cy, q, -0.04, -0.7, 0.04, 0.7, D); boxAt(cx, cy, q, -0.65, -0.35, -0.2, -0.27, D); boxAt(cx, cy, q, -0.65, -0.1, -0.2, -0.02, D);
            boxAt(cx, cy, q, 0.2, -0.35, 0.65, -0.27, D); boxAt(cx, cy, q, 0.2, -0.1, 0.65, -0.02, D); break;
        case G_SCREEN:
            for (int sx = -1; sx <= 1; sx += 2)
                for (int sy = -1; sy <= 1; sy += 2)
                {
                    boxAt(cx + sx * q * 0.82, cy + sy * q * 0.82, q, sx > 0 ? -0.5 : 0.0, sy > 0 ? -0.14 : -0.0, sx > 0 ? 0.0 : 0.5, sy > 0 ? 0.0 : 0.14, W);
                    boxAt(cx + sx * q * 0.82, cy + sy * q * 0.82, q, sx > 0 ? -0.14 : 0.0, sy > 0 ? -0.5 : 0.0, sx > 0 ? 0.0 : 0.14, sy > 0 ? 0.0 : 0.5, W);
                }
            break;
        case G_PAPER:
            rect(cx - q * 0.62, cy - q * 0.85, cx + q * 0.62, cy + q * 0.85, W, 0.8);
            for (int i = 0; i < 4; i++) boxAt(cx, cy, q, -0.38, -0.5 + i * 0.28, 0.38 - (i == 3 ? 0.3 : 0.0), -0.42 + i * 0.28, D); break;
        case G_PIPE:
            boxAt(cx, cy, q, -0.5, -0.3, 0.5, 0.85, W); rect(cx - q * 0.72, cy - q * 0.75, cx + q * 0.72, cy - q * 0.25, W, 0.8); boxAt(cx, cy, q, -0.35, -0.3, -0.25, 0.8, D); break;
        case G_CASTLE:
            boxAt(cx, cy, q, -0.8, -0.2, 0.8, 0.85, W);
            for (int i = 0; i < 3; i++) boxAt(cx, cy, q, -0.8 + i * 0.58, -0.6, -0.5 + i * 0.58, -0.2, W);
            discAt(cx, cy + q * 0.35, q * 0.24, D); boxAt(cx, cy, q, -0.24, 0.35, 0.24, 0.85, D); break;
        case G_DOOR:
            rect(cx - q * 0.6, cy - q * 0.85, cx + q * 0.6, cy + q * 0.85, W, q * 0.5);
            rect(cx - q * 0.4, cy - q * 0.62, cx + q * 0.4, cy + q * 0.85, D, q * 0.4); discAt(cx + q * 0.22, cy + q * 0.2, q * 0.08, W); break;
        case G_BOOT:
        {
            const double ux[] = { -0.5, 0.2, 0.2, 0.85, 0.85, -0.5 }, uy[] = { -0.85, -0.85, 0.0, 0.25, 0.85, 0.85 }; polyAt(cx, cy, q, ux, uy, 6, W);
            boxAt(cx, cy, q, -0.5, 0.55, 0.85, 0.7, D); break;
        }
        case G_HOURGLASS:
        {
            const double ux[] = { -0.6, 0.6, 0.0 }, uy[] = { -0.85, -0.85, 0.0 }, vy[] = { 0.85, 0.85, 0.0 }; polyAt(cx, cy, q, ux, uy, 3, W); polyAt(cx, cy, q, ux, vy, 3, W);
            boxAt(cx, cy, q, -0.7, -0.95, 0.7, -0.8, W); boxAt(cx, cy, q, -0.7, 0.8, 0.7, 0.95, W); break;
        }
        case G_GEM:
        {
            const double ux[] = { -0.5, 0.5, 0.9, 0, -0.9 }, uy[] = { -0.7, -0.7, -0.1, 0.9, -0.1 }; polyAt(cx, cy, q, ux, uy, 5, W);
            const double vx[] = { -0.5, 0.5, 0.25, -0.25 }, vy[] = { -0.7, -0.7, -0.1, -0.1 }; polyAt(cx, cy, q, vx, vy, 4, withAlpha(D, al * 2 / 5)); break;
        }
        case G_CHECKER:
            for (int i = 0; i < 4; i++) boxAt(cx, cy, q, -0.8 + (i % 2) * 0.8, -0.8 + (i / 2) * 0.8, (i % 2) * 0.8, (i / 2) * 0.8, ((i % 2) ^ (i / 2)) ? argb(al, 20, 20, 20) : argb(al, 255, 0, 255));
            break;
        case G_COIN: drawIcon(IC_COIN, cx, cy, q * 0.17, al, true); break;
        case G_MUSH: drawIcon(IC_MUSH, cx, cy, q * 0.17, al, true); break;
        case G_ONEUP: drawIcon(IC_ONEUP, cx, cy, q * 0.17, al, true); break;
        case G_BLOCK: drawIcon(IC_BLOCK, cx, cy, q * 0.17, al, false); break;
        case G_FLOWER: drawIcon(IC_FLOWER, cx, cy, q * 0.17, al, true); break;
        default: fillStar(X(cx), Y(cy), U(q), 0, W); break;
        }
        if (!label.empty()) text(cx, cy + r * 0.92, label, 3.8, argb(al, 255, 255, 255), true, 1, false);
    }
    /** Medal body + glyph for achievement idx. */
    void drawMedal(int idx, double cx, double cy, double r, int al)
    {
        int cr, cg, cb;
        hsv(idx * 0.61803398875 + 0.07, 0.62, 0.55, cr, cg, cb);
        int rr, rg, rb;
        hsv(idx * 0.61803398875 + 0.07, 0.40, 0.95, rr, rg, rb);
        const u32 body = argb(255, cr, cg, cb);
        canvas.fillCircle((int)X(cx), (int)Y(cy), (int)U(r + 0.8), argb(al, rr, rg, rb));
        canvas.fillCircle((int)X(cx), (int)Y(cy), (int)U(r), withAlpha(body, al));
        std::string label;
        const int g = glyphFor(idx);
        double gy = cy;
        if (idx >= 44 && idx < 76) { char b[8]; snprintf(b, sizeof b, "%d-%d", (idx - 44) / 4 + 1, (idx - 44) % 4 + 1); label = b; gy = cy - r * 0.18; }
        else if (idx >= 108) { char b[8]; snprintf(b, sizeof b, "%d", KILL_TIERS[(idx - 108) % 6]); label = b; gy = cy - r * 0.18; }
        else if (idx >= 76) { char b[8]; snprintf(b, sizeof b, "%d-%d", (idx - 76) / 4 + 1, (idx - 76) % 4 + 1); label = b; gy = cy - r * 0.18; }
        else if (idx >= 38 && idx < 44) { static const char* const n[6] = { "25", "50", "100", "250", "500", "1K" }; label = n[idx - 38]; gy = cy - r * 0.18; }
        drawGlyph(g, cx, gy, r, al, body, label);
    }

    void drawAchievement()
    {
        if (!popActive) return;
        const double t = popAge;
        const double R = 14, W = 184, cx = gW / 2.0, cy = gH - 32;
        // timeline
        double popScale = 1.0;
        if (t < 14) { const double k = t / 14.0; popScale = k < 0.7 ? (k / 0.7) * 1.2 : 1.2 - 0.2 * ((k - 0.7) / 0.3); }
        double e = 0;
        if (t >= 22 && t < 48) { const double k = (t - 22) / 26.0; e = 1 - (1 - k) * (1 - k); }
        else if (t >= 48 && t < 192) e = 1;
        else if (t >= 192 && t < 218) { const double k = (t - 192) / 26.0; e = 1 - k * k; }
        double endScale = 1.0;
        if (t >= 218) endScale = std::max(0.0, 1.0 - (t - 218) / 14.0);
        const double scl = popScale * endScale;
        if (scl <= 0.01) return;

        const double x0 = cx - W / 2;
        const double circleX = cx + (x0 + R - cx) * e;       // the medal slides to the left end
        const double rightEdge = circleX + R + (W - 2 * R) * e;
        if (e > 0.01)
        {
            rect(circleX - R * 0.6, cy - R * scl, rightEdge, cy + R * scl, argb(240, 32, 34, 40), R * scl);
            rect(circleX - R * 0.6, cy - R * scl, rightEdge, cy - R * scl + 0.7, argb(80, 255, 255, 255));
            // shine sweeping across
            if (t >= 48 && t < 76)
            {
                const double sx = x0 + 20 + (W - 40) * ((t - 48) / 28.0);
                rect(sx, cy - R + 2, sx + 6, cy + R - 2, argb(18, 255, 255, 255));
            }
            const double ta = std::min(1.0, std::max(0.0, (e - 0.55) / 0.45));
            const int al = (int)(ta * 255);
            const double tx = circleX + R + 6;
            char buf[48]; snprintf(buf, sizeof buf, "%dG", achTable()[popAch].xp);
            text(tx, cy - 6.4, "Achievement unlocked", 5.0, argb(al, 150, 240, 150), true, 0, false);
            text(rightEdge - 6, cy - 6.4, buf, 5.0, argb(al, 255, 255, 255), true, 2, false);
            text(tx, cy + 3.2, achTable()[popAch].title, 7.4, argb(al, 255, 255, 255), true, 0, false);
            // description: shrink it until it fits on one line
            const std::string& desc = achTable()[popAch].desc;
            const double maxW = rightEdge - 6 - tx;
            double ds = 5.2;
            while (ds > 3.6 && textW(desc, ds, false) > maxW) ds -= 0.2;
            text(tx, cy + 10.6, desc, ds, argb((int)(al * 0.8), 190, 198, 214), false, 0, false);
        }
        // the medal: its own icon and colour for every achievement
        drawMedal(popAch, circleX, cy, R * scl, 255);
        if (t < 24)
        {
            const double k = t / 24.0;     // expanding ring flash
            const int ring = (int)U(R * (1.0 + 1.6 * k));
            const int a = (int)(160 * (1.0 - k));
            for (int i = 0; i < 360; i += 2)
            {
                const double an = i * 3.14159265 / 180;
                canvas.fillCircle((int)(X(circleX) + std::cos(an) * ring), (int)(Y(cy) + std::sin(an) * ring), 1, argb(a, 190, 255, 160));
            }
        }
    }

    std::vector<std::string> wrap(const std::string& s, double sizeUnits, double maxW, bool bold)
    {
        std::vector<std::string> out;
        std::string line, word;
        auto flush = [&]() { if (!line.empty()) out.push_back(line); line.clear(); };
        for (size_t i = 0; i <= s.size(); i++)
        {
            if (i == s.size() || s[i] == ' ')
            {
                if (!word.empty())
                {
                    std::string t = line.empty() ? word : line + " " + word;
                    if (!line.empty() && textW(t, sizeUnits, bold) > maxW) { flush(); line = word; } else line = t;
                    word.clear();
                }
            }
            else word += s[i];
        }
        flush();
        return out;
    }

    static double easeOut(double k) { k = std::max(0.0, std::min(1.0, k)); return 1 - (1 - k) * (1 - k) * (1 - k); }

    /** The sponsored pop-up: a small window with a real, clickable close button. Closes itself after 5 s. */
    void drawAd(const Modal& m)
    {
        const double e = easeOut(m.age / 12.0);
        uiA = e;
        rect(0, 0, gW, gH, argb(100, 0, 0, 0));
        const double PW = 196, H = 112;
        static const double ox[5] = { -14, 16, -22, 10, -6 }, oy[5] = { -8, 6, 10, -12, 4 };
        const int pg = m.page % 5;
        const double x0 = (gW - PW) / 2 + ox[pg], y0 = (gH - H) / 2 + oy[pg] + (1 - e) * 12;
        for (int i = 1; i <= 5; i++) rect(x0 - i, y0 - i + 3, x0 + PW + i, y0 + H + i + 3, argb(13, 0, 0, 0), 4 + i);
        rect(x0, y0, x0 + PW, y0 + H, argb(255, 247, 248, 251), 4);
        rect(x0, y0, x0 + PW, y0 + 14, argb(255, 228, 231, 238), 4);
        rect(x0, y0 + 8, x0 + PW, y0 + 14, argb(255, 228, 231, 238));
        text(x0 + 6, y0 + 9.8, "Advertisement", 5.2, argb(255, 100, 106, 124), true, 0, false);
        // the close button
        const double cx0 = x0 + PW - 18, cy0 = y0 + 1.6, cx1 = x0 + PW - 3, cy1 = y0 + 12.4;
        const bool hov = mouseX >= cx0 && mouseX <= cx1 && mouseY >= cy0 && mouseY <= cy1;
        rect(cx0, cy0, cx1, cy1, hov ? argb(255, 232, 64, 64) : argb(255, 208, 212, 222), 2.5);
        text((cx0 + cx1) / 2, cy1 - 2.4, "\xC3\x97", 9.0, hov ? argb(255, 255, 255, 255) : argb(255, 90, 96, 112), true, 1, false);
        hits.clear();
        if (!m.mic) hits.push_back({ cx0 - 1, cy0 - 1, cx1 + 1, cy1 + 1, 100 });

        // artwork
        const double ax0 = x0 + 6, ax1 = x0 + PW - 6, ay0 = y0 + 18, ay1 = ay0 + 60, am = (ay0 + ay1) / 2, ac = (ax0 + ax1) / 2;
        static const int cols[5][6] = { { 190, 40, 50, 250, 120, 90 }, { 30, 120, 90, 90, 210, 150 }, { 20, 110, 70, 120, 200, 90 }, { 90, 50, 170, 220, 110, 200 }, { 220, 90, 20, 255, 190, 60 } };
        for (int i = 0; i < 12; i++)
        {
            const double f = i / 11.0;
            rect(ax0, ay0 + i * 5.0, ax1, ay0 + (i + 1) * 5.0, argb(255, (int)(cols[pg][0] + (cols[pg][3] - cols[pg][0]) * f), (int)(cols[pg][1] + (cols[pg][4] - cols[pg][1]) * f), (int)(cols[pg][2] + (cols[pg][5] - cols[pg][2]) * f)));
        }
        const double t = m.age;
        glow(ac, am, 30, argb(255, 255, 255, 255), 30);
        // floating coins and blocks on every ad
        for (int i = 0; i < 4; i++)
        {
            const double fx = ax0 + 14 + i * ((ax1 - ax0 - 28) / 3.0) * (i % 2 ? 1.0 : 1.0);
            drawIcon(i % 2 ? IC_COIN : IC_BLOCK, fx, ay0 + 10 + (i % 2) * 38 + std::sin(t * 0.07 + i * 1.7) * 2.2, 0.62, 200, false);
        }
        const double bob = std::sin(t * 0.08) * 1.8;
        switch (pg)
        {
        case 0:   // a bottle with a mushroom label
            rect(ac - 11, am - 16 + bob, ac + 11, am + 24 + bob, argb(255, 140, 24, 30), 6);
            rect(ac - 4.5, am - 24 + bob, ac + 4.5, am - 14 + bob, argb(255, 230, 230, 236), 2);
            rect(ac - 9, am - 7 + bob, ac + 9, am + 13 + bob, argb(255, 250, 244, 230), 3);
            drawIcon(IC_MUSH, ac, am + 3 + bob, 1.2, 255, false);
            for (int i = 0; i < 6; i++) { const double a = std::fmod(t * 0.02 + i * 0.17, 1.0); discAt(ac + std::sin(i * 2.1 + t * 0.03) * 22, am + 22 - a * 44, 1.0 + (i % 3) * 0.4, argb((int)(170 * std::sin(a * 3.14159)), 255, 255, 255)); }
            break;
        case 1:   // a warp pipe with a swirl
            for (int r = 0; r < 4; r++) discAt(ac, am - 14, 6 + std::fmod(t * 0.25 + r * 6, 24), argb((int)(90 * (1 - std::fmod(t * 0.25 + r * 6, 24) / 24)), 255, 255, 255));
            rect(ac - 13, am - 8, ac + 13, ay1, argb(255, 40, 150, 60), 0);
            rect(ac - 13, am - 8, ac - 7, ay1, argb(255, 110, 220, 110));
            rect(ac - 17, am - 17, ac + 17, am - 6, argb(255, 60, 180, 70), 2.5);
            rect(ac - 17, am - 17, ac - 10, am - 6, argb(255, 130, 230, 120), 2.5);
            rect(ac - 12, am - 15, ac + 12, am - 9, argb(255, 10, 40, 24), 2);
            break;
        case 2:   // a shell
            discAt(ac, am + 3 + bob, 21, argb(255, 250, 240, 200)); discAt(ac, am + bob, 19, argb(255, 20, 140, 70)); discAt(ac, am + bob, 15, argb(255, 40, 175, 90));
            for (int i = 0; i < 5; i++)
            {
                const double a = i * 1.2566 - 1.5708;
                rect(ac + std::cos(a) * 10 - 3.5, am + bob + std::sin(a) * 10 - 3.5, ac + std::cos(a) * 10 + 3.5, am + bob + std::sin(a) * 10 + 3.5, argb(255, 250, 240, 200), 1.5);
            }
            rect(ac - 4, am + bob - 4, ac + 4, am + bob + 4, argb(255, 250, 240, 200), 1.5);
            break;
        case 3:   // a star
            fillStar(X(ac), Y(am + bob), U(22), t * 0.02, argb(255, 255, 220, 70)); fillStar(X(ac), Y(am + bob), U(14), t * 0.02, argb(255, 255, 245, 160));
            for (int i = 0; i < 5; i++) sparkle4(ac + std::cos(i * 1.26 + t * 0.03) * 32, am + std::sin(i * 1.26 + t * 0.03) * 18, 2 + std::sin(t * 0.1 + i) * 1.2, argb(220, 255, 255, 255));
            break;
        default:  // a fire flower
            for (int i = 0; i < 7; i++) { const double a = std::fmod(t * 0.03 + i * 0.14, 1.0); discAt(ac + std::sin(i * 2.7 + t * 0.05) * 18, am + 22 - a * 46, 2.5 - a * 1.5, argb((int)(190 * (1 - a)), 255, 200 - (int)(a * 120), 60)); }
            drawIcon(IC_FLOWER, ac, am + bob, 3.0, 255, true);
            break;
        }
        // copy
        text(x0 + 9, ay1 + 13, m.title, 10.4, argb(255, 28, 32, 48), true, 0, false);
        text(x0 + 9, ay1 + 22, m.lines.empty() ? "" : m.lines[0], 6.4, argb(255, 100, 106, 124), false, 0, false);
        // call to action (does nothing but close the ad)
        const double bx1 = x0 + PW - 8, bx0 = bx1 - 52, by0 = ay1 + 7, by1 = by0 + 15;
        const bool hov2 = mouseX >= bx0 && mouseX <= bx1 && mouseY >= by0 && mouseY <= by1;
        rect(bx0, by0, bx1, by1, hov2 ? argb(255, 34, 160, 80) : argb(255, 22, 140, 66), 3.5);
        text((bx0 + bx1) / 2, by0 + 10.3, "Learn more", 6.0, argb(255, 255, 255, 255), true, 1, false);
        hits.push_back({ bx0, by0, bx1, by1, 101 });
        if (m.mic) drawMicAlert(x0 + PW - 84, y0 + 1.2, 82, 17, m.age);
        // countdown
        const int secs = std::max(0, (300 - m.age + 59) / 60);
        char b[32]; snprintf(b, sizeof b, "Closing in %d", secs);
        text(x0 + 9, y0 + H - 5, b, 4.8, argb(255, 130, 136, 154), false, 0, false);
        rect(x0 + 3, y0 + H - 2.2, x0 + 3 + (PW - 6) * std::max(0.0, 1.0 - m.age / 300.0), y0 + H - 0.8, argb(255, 250, 190, 30));
        uiA = 1.0;
    }

    void drawModal(bool launcher)
    {
        const Modal& m = modals.front();
        if (m.id == M_SLEEP) { drawSleep(m); return; }
        if (m.id == M_AD) { drawAd(m); return; }
        const bool lootArt = (m.id == M_LOOT || m.id == M_LOOT_ROLL || m.id == M_LOOT_RESULT);
        const bool plainProgress = m.progressFrames > 0 && m.id != M_LOOT_ROLL;
        const double e = easeOut(m.age / 14.0);
        if (launcher) rect(0, 0, gW, gH, argb(255, 12, 14, 24));
        else rect(0, 0, gW, gH, argb((int)(150 * e), 0, 0, 0));
        uiA = launcher ? 1.0 : e;
        hits.clear();

        const u32 accent = m.accent ? m.accent : argb(255, 59, 130, 246);
        const double PW = 212, pad = 10;
        std::vector<std::string> body;
        std::vector<std::string> srcLines = m.lines;
        if (m.id == M_IDLE)
        {
            const int secs = std::max(0, (m.countdown - m.age + 59) / 60);
            char b[64];
            snprintf(b, sizeof b, "Entering sleep mode in %d second%s.", secs, secs == 1 ? "" : "s");
            srcLines = { b, "Press any button to keep playing." };
        }
        if (m.id != M_LOOT_ROLL)
            for (auto& l : srcLines)
            {
                auto w = wrap(l, 6.6, PW - 2 * pad, false);
                body.insert(body.end(), w.begin(), w.end());
            }
        std::string phase;
        double frac = 0;
        if (plainProgress)
        {
            const double p = std::min(1.0, m.age / (double)m.progressFrames);
            frac = std::min(0.99, p / 0.85 * 0.99);
            char b[96];
            if (m.id == M_LAUNCHER)
            {
                if (p < 0.2) phase = "Checking for updates...";
                else if (p < 0.5) { snprintf(b, sizeof b, "Compiling shaders (%d/1247)...", (int)(1247 * (p - 0.2) / 0.3)); phase = b; }
                else if (p < 0.75) phase = "Connecting to MarioOnline\xE2\x84\xA2 services...";
                else if (p < 0.9) phase = "Optimizing for your hardware...";
                else phase = "Almost there...";
            }
            else if (m.id == M_MATCH)
            {
                if (p < 0.35) phase = "Searching for players...";
                else if (p < 0.7) phase = "Waiting for lobby (0/4)...";
                else phase = "Connecting to server...";
            }
            else phase = "Downloading update 1.0.1...";
        }
        const double titleH = 16, lineH = 9.4, btnH = 15;
        double H = pad + titleH + body.size() * lineH + pad;
        if (plainProgress) H += 24;
        if (m.id == M_IDLE) H += 12;
        if (lootArt) H += 46;
        if (!m.buttons.empty()) H += btnH + 6;
        H += 10;   // footer
        const double x0 = (gW - PW) / 2, y0 = (gH - H) / 2 + (1 - e) * 10;

        u32 accentUse = accent;
        if (m.id == M_IDLE && m.countdown - m.age < 600) accentUse = argb(255, 239, 68, 68);
        // soft shadow, border, panel, header glow
        for (int i = 1; i <= 6; i++) rect(x0 - i, y0 - i + 3, x0 + PW + i, y0 + H + i + 3, argb(12, 0, 0, 0), 5 + i);
        rect(x0 - 0.8, y0 - 0.8, x0 + PW + 0.8, y0 + H + 0.8, withAlpha(accentUse, 210), 5);
        rect(x0, y0, x0 + PW, y0 + H, argb(250, 22, 26, 40), 5);
        rect(x0, y0, x0 + PW, y0 + 26, argb(26, (accentUse >> 16) & 255, (accentUse >> 8) & 255, accentUse & 255), 5);
        // shimmer travelling along the top edge
        {
            const double sx = x0 + std::fmod(m.age * 2.2, PW + 60) - 30;
            const double l = std::max(x0 + 5, sx), r = std::min(x0 + PW - 5, sx + 30);
            if (r > l) rect(l, y0, r, y0 + 1.5, argb(140, 255, 255, 255));
        }
        double y = y0 + pad + 8;
        rect(x0 + pad, y - 6.2, x0 + pad + 2.2, y + 0.6, accentUse, 1.1);
        text(x0 + pad + 6, y, m.title, 9.5, argb(255, 255, 255, 255), true, 0, false);
        y += titleH - 8 + lineH - 1;
        if (lootArt)
        {
            drawLootArt(m, x0 + PW / 2, y - lineH + 2, 46);
            y += 46;
        }
        bool first = true;
        for (auto& l : body)
        {
            const bool hi = (m.id == M_LOOT_RESULT && first);
            text(x0 + pad, y, l, hi ? 8.5 : 6.6, hi ? accent : argb(255, 205, 212, 228), hi, 0, false);
            y += lineH;
            first = false;
        }
        if (m.id == M_IDLE)
        {
            const double f = std::max(0.0, std::min(1.0, 1.0 - m.age / (double)m.countdown));
            const double bx0 = x0 + pad, bx1 = x0 + PW - pad, by = y + 1;
            rect(bx0, by, bx1, by + 4, argb(255, 50, 56, 78), 2);
            rect(bx0, by, bx0 + (bx1 - bx0) * f, by + 4, f > 0.17 ? argb(255, 59, 130, 246) : argb(255, 239, 68, 68), 2);
            y += 10;
        }
        if (plainProgress)
        {
            y += 2;
            text(x0 + pad, y + 3, phase, 5.6, argb(255, 160, 170, 190), false, 0, false);
            const double bx0 = x0 + pad, bx1 = x0 + PW - pad, by = y + 8;
            rect(bx0, by, bx1, by + 5, argb(255, 50, 56, 78), 2.5);
            rect(bx0, by, bx0 + (bx1 - bx0) * frac, by + 5, argb(255, 59, 130, 246), 2.5);
            rect(bx0 + (bx1 - bx0) * frac - 6, by, bx0 + (bx1 - bx0) * frac, by + 5, argb(110, 255, 255, 255), 2.5);
            char pc[16]; snprintf(pc, sizeof pc, "%d%%", (int)(frac * 100));
            text(bx1, y + 3, pc, 5.6, argb(255, 160, 170, 190), true, 2, false);
            y += 20;
        }
        if (!m.buttons.empty())
        {
            const int nb = (int)m.buttons.size();
            std::vector<double> bw(nb), bxs(nb);
            double total = 0;
            for (int i = 0; i < nb; i++) { bw[i] = std::max(52.0, textW(m.buttons[i], 6.6, true) + 16); total += bw[i] + (i ? 6 : 0); }
            double bx = x0 + (PW - total) / 2;
            const double by = y0 + H - 10 - btnH - 3;
            for (int i = 0; i < nb; i++) { bxs[i] = bx; bx += bw[i] + 6; }
            // the selection highlight glides between buttons
            if (m.age < 2 || selW < 0.5) { selX = bxs[m.sel]; selW = bw[m.sel]; }
            selX += (bxs[m.sel] - selX) * 0.28; selW += (bw[m.sel] - selW) * 0.28;
            for (int i = 0; i < nb; i++)
            {
                const bool faint = i < (int)m.faint.size() && m.faint[i];
                rect(bxs[i], by, bxs[i] + bw[i], by + btnH, faint ? argb(255, 30, 34, 50) : argb(255, 44, 50, 72), 4);
                hits.push_back({ bxs[i], by, bxs[i] + bw[i], by + btnH, i });
            }
            const bool ready = m.age >= m.minFrames;
            rect(selX, by, selX + selW, by + btnH, argb(ready ? 255 : 110, (accent >> 16) & 255 ? 59 : 59, 130, 246), 4);
            rect(selX + 2, by + 0.6, selX + selW - 2, by + 1.6, argb(ready ? 70 : 25, 255, 255, 255), 1);
            for (int i = 0; i < nb; i++)
            {
                const bool sel = (i == m.sel);
                const bool faint = i < (int)m.faint.size() && m.faint[i];
                u32 col = sel ? argb(255, 255, 255, 255) : (faint ? argb(255, 96, 104, 124) : argb(255, 190, 198, 214));
                std::string label = m.buttons[i];
                if (!ready && sel)
                {
                    char c[16]; snprintf(c, sizeof c, " (%d)", (m.minFrames - m.age) / 60 + 1);
                    label += c;
                }
                text(bxs[i] + bw[i] / 2, by + btnH / 2 + 2.4, label, faint && !sel ? 5.2 : 6.6, col, true, 1, false);
            }
        }
        if (!m.footer.empty()) text(x0 + pad, y0 + H - 3.4, m.footer, 4.6, argb(255, 110, 118, 140), false, 0, false);
        text(x0 + PW - pad, y0 + H - 3.4, "F3: disable pop-ups", 4.6, argb(255, 110, 118, 140), false, 2, false);
        uiA = 1.0;
    }
};

} // namespace modern

#endif
