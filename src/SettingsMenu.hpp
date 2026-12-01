// SettingsMenu.hpp - in-game settings overlay for SuperMarioBros-C.
// Pure C++11, no SDL dependency. Text is drawn with the game's own font,
// read from the CHR data of the ROM.
#ifndef SMB_SETTINGS_MENU_HPP
#define SMB_SETTINGS_MENU_HPP

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace smbmenu
{

static const uint32_t COLOR_WHITE = 0xFFFCFCFC;
static const uint32_t COLOR_GOLD  = 0xFFF8B800;

/** The game's 8x8 text font, taken from the ROM's CHR data. */
class Font
{
public:
    Font() : chr_(nullptr), base_(0), ready_(false) {}

    /** chr = start of the 8 KiB CHR data. Finds the pattern table that holds
     *  the text tiles (0-9, A-Z at tiles 0x00-0x23, blank at 0x24). */
    void init(const uint8_t* chr)
    {
        chr_ = chr;
        ready_ = false;
        if (!chr)
        {
            return;
        }
        const int bases[2] = { 0x1000, 0x0000 };
        for (int b = 0; b < 2 && !ready_; b++)
        {
            bool ok = isBlank(bases[b], 0x24);
            for (int t = 0; t < 0x24 && ok; t++)
            {
                if (isBlank(bases[b], t))
                {
                    ok = false;
                }
            }
            if (ok)
            {
                base_ = bases[b];
                ready_ = true;
            }
        }
    }

    bool ready() const { return ready_; }

    void drawChar(uint32_t* buf, int bw, int bh, int x, int y, char c, uint32_t color) const
    {
        if (!ready_)
        {
            if (c != ' ')
            {
                for (int i = 0; i < 6; i++)
                {
                    put(buf, bw, bh, x + i, y, color);
                    put(buf, bw, bh, x + i, y + 5, color);
                    put(buf, bw, bh, x, y + i, color);
                    put(buf, bw, bh, x + 5, y + i, color);
                }
            }
            return;
        }
        const uint8_t* t = chr_ + base_ + glyph(c) * 16;
        for (int r = 0; r < 8; r++)
        {
            for (int col = 0; col < 8; col++)
            {
                int bit = 7 - col;
                int v = ((t[r] >> bit) & 1) | (((t[r + 8] >> bit) & 1) << 1);
                if (v)
                {
                    put(buf, bw, bh, x + col, y + r, color);
                }
            }
        }
    }

    /** True if pixel (col,row) of the glyph for character c is set. */
    bool on(char c, int col, int row) const
    {
        if (!ready_)
        {
            return false;
        }
        const uint8_t* t = chr_ + base_ + glyph(c) * 16;
        int bit = 7 - col;
        return (((t[row] >> bit) & 1) | (((t[row + 8] >> bit) & 1) << 1)) != 0;
    }

    void drawText(uint32_t* buf, int bw, int bh, int x, int y, const std::string& s, uint32_t color) const
    {
        for (size_t i = 0; i < s.size(); i++)
        {
            drawChar(buf, bw, bh, x + int(i) * 8, y, s[i], color);
        }
    }

    static void put(uint32_t* buf, int bw, int bh, int x, int y, uint32_t color)
    {
        if (x >= 0 && y >= 0 && x < bw && y < bh)
        {
            buf[y * bw + x] = color;
        }
    }

private:
    bool isBlank(int base, int tile) const
    {
        const uint8_t* t = chr_ + base + tile * 16;
        for (int i = 0; i < 16; i++)
        {
            if (t[i])
            {
                return false;
            }
        }
        return true;
    }

    static int glyph(char c)
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'Z') return 0x0A + (c - 'A');
        if (c >= 'a' && c <= 'z') return 0x0A + (c - 'a');
        if (c == '-') return 0x28;
        return 0x24;
    }

    const uint8_t* chr_;
    int base_;
    bool ready_;
};

/** Small solid triangle (7 rows) used as cursor / arrows. */
inline void drawTriangle(uint32_t* buf, int bw, int bh, int x, int y, bool pointRight, uint32_t color)
{
    for (int r = 0; r < 7; r++)
    {
        int w = (r < 4) ? (r + 1) : (7 - r);
        for (int i = 0; i < w; i++)
        {
            Font::put(buf, bw, bh, pointRight ? x + i : x + 3 - i, y + r, color);
        }
    }
}

static const int AUDIO_DRIVER_COUNT = 3;

/** Name SDL knows the driver by. */
inline const char* audioDriverSdlName(int i)
{
    static const char* const names[AUDIO_DRIVER_COUNT] = { "directsound", "winmm", "wasapi" };
    return names[(i >= 0 && i < AUDIO_DRIVER_COUNT) ? i : 0];
}

/** Name shown in the menu (the game font has no lower-case letters). */
inline const char* audioDriverLabel(int i)
{
    static const char* const names[AUDIO_DRIVER_COUNT] = { "DIRECTSOUND", "WINMM", "WASAPI" };
    return names[(i >= 0 && i < AUDIO_DRIVER_COUNT) ? i : 0];
}

struct Settings
{
    int  scale;
    bool fullscreen;
    bool scanlines;
    bool vsync;
    bool sound;
    int  volume;   // 0..100
    int  audioDriver;   // 0 = DirectSound, 1 = WinMM, 2 = WASAPI
    bool modern;        // "Modern Experience" satire mode
};

enum Result { RES_NONE = 0, RES_CHANGED, RES_RESUME, RES_SAVE, RES_EXPORT, RES_RESET, RES_QUIT };

class Menu
{
public:
    enum { I_SCALE, I_FULLSCREEN, I_SCANLINES, I_VSYNC, I_SOUND, I_VOLUME, I_DRIVER, I_MODERN,
           I_RESUME, I_SAVE, I_EXPORT, I_RESET, I_QUIT, I_COUNT };

    Settings s;
    Font font;

    Menu() : sel_(0)
    {
        s.scale = 3; s.fullscreen = false; s.scanlines = true; s.vsync = true;
        s.sound = true; s.volume = 100; s.audioDriver = 0; s.modern = true;
        clearState();
    }

    /** Call when the menu opens, so keys already held are not treated as new presses. */
    void sync(bool up, bool down, bool left, bool right, bool confirm, bool back)
    {
        clearState();
        pu_ = up; pd_ = down; pl_ = left; pr_ = right; pc_ = confirm; pb_ = back;
        sel_ = 0;
    }

    Result update(bool up, bool down, bool left, bool right, bool confirm, bool back)
    {
        bool fu = fire(up, pu_, hu_, true);
        bool fd = fire(down, pd_, hd_, true);
        bool fl = fire(left, pl_, hl_, true);
        bool fr = fire(right, pr_, hr_, true);
        bool fc = fire(confirm, pc_, hc_, false);
        bool fb = fire(back, pb_, hb_, false);

        if (fb)
        {
            return RES_RESUME;
        }
        if (fu) sel_ = (sel_ + I_COUNT - 1) % I_COUNT;
        if (fd) sel_ = (sel_ + 1) % I_COUNT;

        int dir = (fr ? 1 : 0) - (fl ? 1 : 0);
        if (sel_ < I_RESUME)
        {
            if (dir != 0 || fc)
            {
                change(sel_, dir != 0 ? dir : 1, dir == 0);
                return RES_CHANGED;
            }
            return RES_NONE;
        }
        if (fc)
        {
            switch (sel_)
            {
            case I_RESUME: return RES_RESUME;
            case I_SAVE:   return RES_SAVE;
            case I_EXPORT: return RES_EXPORT;
            case I_RESET:  return RES_RESET;
            case I_QUIT:   return RES_QUIT;
            default: break;
            }
        }
        return RES_NONE;
    }

    /** Draws the menu over a dimmed copy of 'frame' into 'out' (both w*h ARGB). */
    void draw(uint32_t* out, const uint32_t* frame, int w, int h) const
    {
        for (int i = 0; i < w * h; i++)
        {
            out[i] = 0xFF000000 | ((frame[i] >> 1) & 0x7F7F7F);
        }
        center(out, w, h, 16, "SETTINGS", COLOR_WHITE);

        for (int i = 0; i < I_COUNT; i++)
        {
            int y = (i < I_RESUME) ? (40 + 12 * i) : (142 + 10 * (i - I_RESUME));
            uint32_t color = (i == sel_) ? COLOR_GOLD : COLOR_WHITE;
            font.drawText(out, w, h, 32, y, label(i), color);
            if (i == sel_)
            {
                drawTriangle(out, w, h, 18, y, true, COLOR_GOLD);
            }
            if (i < I_RESUME)
            {
                std::string v = value(i);
                int vx = w - 32 - int(v.size()) * 8;
                font.drawText(out, w, h, vx, y, v, color);
                if (i == sel_)
                {
                    drawTriangle(out, w, h, vx - 12, y, false, COLOR_GOLD);
                    drawTriangle(out, w, h, w - 28, y, true, COLOR_GOLD);
                }
            }
        }
        center(out, w, h, h - 28, "ARROWS MOVE AND CHANGE", COLOR_WHITE);
        center(out, w, h, h - 16, "ENTER OK  ESC CLOSE", COLOR_WHITE);
    }

private:
    static const char* label(int i)
    {
        static const char* names[I_COUNT] = {
            "WINDOW SCALE", "FULLSCREEN", "SCANLINES", "VSYNC", "SOUND", "VOLUME",
            "AUDIO DRIVER", "MODERN MODE", "RESUME", "SAVE SETTINGS", "SAVE EXE WITH ROM", "RESET GAME", "QUIT GAME" };
        return names[i];
    }

    std::string value(int i) const
    {
        switch (i)
        {
        case I_SCALE:      return num(s.scale) + "X";
        case I_FULLSCREEN: return s.fullscreen ? "ON" : "OFF";
        case I_SCANLINES:  return s.scanlines ? "ON" : "OFF";
        case I_VSYNC:      return s.vsync ? "ON" : "OFF";
        case I_SOUND:      return s.sound ? "ON" : "OFF";
        case I_VOLUME:     return num(s.volume);
        case I_DRIVER:     return audioDriverLabel(s.audioDriver);
        case I_MODERN:     return s.modern ? "ON" : "OFF";
        default:           return "";
        }
    }

    static std::string num(int v)
    {
        char b[16];
        snprintf(b, sizeof b, "%d", v);
        return b;
    }

    void change(int item, int dir, bool wrap)
    {
        switch (item)
        {
        case I_SCALE:
            s.scale += dir;
            if (s.scale > 6) s.scale = wrap ? 1 : 6;
            if (s.scale < 1) s.scale = wrap ? 6 : 1;
            break;
        case I_FULLSCREEN: s.fullscreen = !s.fullscreen; break;
        case I_SCANLINES:  s.scanlines = !s.scanlines; break;
        case I_VSYNC:      s.vsync = !s.vsync; break;
        case I_SOUND:      s.sound = !s.sound; break;
        case I_VOLUME:
            s.volume += 10 * dir;
            if (s.volume > 100) s.volume = wrap ? 0 : 100;
            if (s.volume < 0) s.volume = 0;
            break;
        case I_DRIVER:
            s.audioDriver = (s.audioDriver + dir + AUDIO_DRIVER_COUNT) % AUDIO_DRIVER_COUNT;
            break;
        default: break;
        }
    }

    static bool fire(bool cur, bool& prev, int& hold, bool repeat)
    {
        bool f = false;
        if (cur)
        {
            if (!prev)
            {
                f = true;
                hold = 0;
            }
            else
            {
                hold++;
                if (repeat && hold >= 18 && ((hold - 18) % 4) == 0)
                {
                    f = true;
                }
            }
        }
        else
        {
            hold = 0;
        }
        prev = cur;
        return f;
    }

    void center(uint32_t* out, int w, int h, int y, const std::string& t, uint32_t color) const
    {
        font.drawText(out, w, h, (w - int(t.size()) * 8) / 2, y, t, color);
    }

    void clearState()
    {
        pu_ = pd_ = pl_ = pr_ = pc_ = pb_ = false;
        hu_ = hd_ = hl_ = hr_ = hc_ = hb_ = 0;
    }

    int sel_;
    bool pu_, pd_, pl_, pr_, pc_, pb_;
    int hu_, hd_, hl_, hr_, hc_, hb_;
};

// Where the game draws its title menu (pixels, in NES scanlines, when not scrolled).
static const int TITLE_ICON_X = 72;
static const int TITLE_TEXT_X = 88;
static const int TITLE_ROW1   = 144;   // "1 PLAYER GAME"
static const int TITLE_ROW2   = 160;   // "2 PLAYER GAME"
// The game's "TOP- 000000" line is fixed on row 184, right below where a third entry
// would go. To keep every line the same distance apart (16 px, like the original
// 1P/2P pair), the 1P/2P block is lifted by 8 px and SETTINGS takes the freed slot:
//   (c) 1985 NINTENDO 120 | 1P 136 | 2P 152 | SETTINGS 168 | TOP 184
static const int TITLE_LIFT   = 8;
static const int TITLE_ROW3   = 168;
static const int TITLE_MAX_SHIFT = 170;

/** Does the 8x8 tile at (x,y) of the frame look like character c drawn in the game font? */
inline bool tileLooksLike(const uint32_t* f, int w, int h, int x, int y, char c, const Font& font)
{
    if (x < 0 || y < 2 || x + 8 > w || y + 8 > h)
    {
        return false;
    }
    const uint32_t bg = f[(y - 2) * w + x + 3];   // empty space just above the text line
    int mismatches = 0;
    for (int r = 0; r < 8; r++)
    {
        for (int col = 0; col < 8; col++)
        {
            bool lit = f[(y + r) * w + x + col] != bg;
            if (lit != font.on(c, col, r))
            {
                mismatches++;
            }
        }
    }
    return mismatches <= 10;
}

/** Do all the visible letters of 'text' match the frame when the scene is scrolled left by 'shift'? */
inline bool lineMatches(const uint32_t* f, int w, int h, int y, const char* text, int shift, const Font& font)
{
    int checked = 0;
    for (int i = 0; text[i] != 0; i++)
    {
        if (text[i] == ' ')
        {
            continue;
        }
        int x = TITLE_TEXT_X - shift + 8 * i;
        if (x < 0 || x + 8 > w)
        {
            continue;   // off screen: cannot be checked
        }
        if (!tileLooksLike(f, w, h, x, y, text[i], font))
        {
            return false;
        }
        checked++;
    }
    return checked >= 2;
}

/**
 * Finds how far the title scene is scrolled to the left, by looking for the game's own
 * "1 PLAYER GAME" and "2 PLAYER GAME" lines in the frame. Returns -1 if they are not
 * on screen (title not showing, or scrolled away). If several scroll values fit, the one
 * closest to 'hint' (last frame's value) wins.
 * yOff = number of NES scanlines cropped from the top of the frame buffer.
 */
inline int findTitleShift(const uint32_t* f, int w, int h, int yOff, const Font& font, int hint)
{
    if (!font.ready() || w < 256)
    {
        return -1;
    }
    int best = -1, bestDist = 1 << 30;
    for (int s = 0; s <= TITLE_MAX_SHIFT; s++)
    {
        if (lineMatches(f, w, h, TITLE_ROW1 - yOff, "1 PLAYER GAME", s, font)
            && lineMatches(f, w, h, TITLE_ROW2 - yOff, "2 PLAYER GAME", s, font))
        {
            int d = s > hint ? s - hint : hint - s;
            if (d < bestDist)
            {
                bestDist = d;
                best = s;
            }
        }
    }
    return best;
}

/**
 * Moves the game's "1 PLAYER GAME" / "2 PLAYER GAME" block (and the mushroom cursor)
 * up by TITLE_LIFT pixels, following the scene's horizontal scroll 'shift'.
 * Only touches that block: the "?" block, hills, bushes and the TOP line stay as they are.
 */
inline void liftTitleMenu(uint32_t* f, int w, int h, int yOff, int shift)
{
    const int top = TITLE_ROW1 - yOff;
    const int rows = 24;                       // 1P line, blank row, 2P line
    int x0 = TITLE_ICON_X - shift;
    int x1 = TITLE_TEXT_X - shift + 13 * 8;
    if (x0 < 0) x0 = 0;
    if (x1 > w) x1 = w;
    if (x1 <= x0 || top - TITLE_LIFT < 0 || top + rows > h)
    {
        return;
    }
    const uint32_t bg = f[(top - 4) * w + (x1 - 1)];   // empty sky just above the menu
    for (int y = 0; y < rows; y++)
    {
        for (int x = x0; x < x1; x++)
        {
            f[(top - TITLE_LIFT + y) * w + x] = f[(top + y) * w + x];
        }
    }
    for (int y = rows - TITLE_LIFT; y < rows; y++)
    {
        for (int x = x0; x < x1; x++)
        {
            f[(top + y) * w + x] = bg;
        }
    }
}

/**
 * Adds a third entry, "SETTINGS", under "2 PLAYER GAME" on the title screen, scrolling
 * left together with the rest of the scene (shift = value from findTitleShift()).
 * Call liftTitleMenu() on the same buffer first.
 * The mushroom cursor is moved by copying pixels, so it keeps the game's own art; it is
 * only moved while the scene is not scrolled. fgCache holds the text colour: sampled
 * once from the game's own text, then reused.
 */
inline void drawTitleOption(uint32_t* f, int w, int h, int yOff, bool selected, int players,
                            const Font& font, uint32_t& fgCache, int shift)
{
    const int row1   = TITLE_ROW1 - TITLE_LIFT - yOff;   // where "1 PLAYER GAME" is now
    const int curY   = row1 + 16 * players;
    const int otherY = row1 + 16 * (1 - players);
    const int thirdY = TITLE_ROW3 - yOff;
    const int textX  = TITLE_TEXT_X - shift;
    if (thirdY + 8 > h)
    {
        return;
    }

    if (fgCache == 0 && textX >= 0 && textX + 8 <= w)
    {
        int bestLum = -1;
        uint32_t best = COLOR_WHITE;
        for (int y = 0; y < 8; y++)
        {
            for (int x = 0; x < 8; x++)
            {
                uint32_t p = f[(row1 + y) * w + textX + x];
                int lum = int((p >> 16) & 0xFF) + int((p >> 8) & 0xFF) + int(p & 0xFF);
                if (lum > bestLum)
                {
                    bestLum = lum;
                    best = p | 0xFF000000;
                }
            }
        }
        fgCache = best;
    }

    if (selected && shift == 0)
    {
        uint32_t icon[64], blank[64];
        for (int y = 0; y < 8; y++)
        {
            for (int x = 0; x < 8; x++)
            {
                icon[y * 8 + x]  = f[(curY + y) * w + TITLE_ICON_X + x];
                blank[y * 8 + x] = f[(otherY + y) * w + TITLE_ICON_X + x];
            }
        }
        for (int y = 0; y < 8; y++)
        {
            for (int x = 0; x < 8; x++)
            {
                f[(curY + y) * w + TITLE_ICON_X + x]   = blank[y * 8 + x];
                f[(thirdY + y) * w + TITLE_ICON_X + x] = icon[y * 8 + x];
            }
        }
    }
    font.drawText(f, w, h, textX, thirdY, "SETTINGS", fgCache != 0 ? fgCache : COLOR_WHITE);
}

} // namespace smbmenu

#endif
