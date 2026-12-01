// Sfx.hpp - tiny synthesizer for the Modern Experience sound effects (no sample files).
#ifndef SMB_SFX_HPP
#define SMB_SFX_HPP

#include <cmath>
#include <cstdint>
#include <vector>

namespace sfx
{

typedef std::vector<int16_t> Buf;

enum { SFX_ACH = 1, SFX_STAB = 2, SFX_SPARKLE = 4, SFX_REVIVE = 8, SFX_LOOT = 16, SFX_OUCH = 32, SFX_COUNT = 6 };

static const double PI = 3.14159265358979323846;

struct Mix
{
    std::vector<float> b;
    int sr;
    Mix(int rate, double seconds) : b((size_t)(rate * seconds) + 1, 0.0f), sr(rate) {}

    /** A decaying tone with a few harmonics. */
    void tone(double t0, double f, double dur, double amp, double tau, int harmonics = 3, double f1 = -1)
    {
        size_t i0 = (size_t)(t0 * sr);
        size_t n = (size_t)(dur * sr);
        double ph = 0;
        for (size_t i = 0; i < n && i0 + i < b.size(); i++)
        {
            double t = (double)i / sr;
            double fr = f1 > 0 ? f + (f1 - f) * (t / dur) : f;
            ph += 2 * PI * fr / sr;
            double env = std::exp(-t / tau) * std::min(1.0, t / 0.004) * std::min(1.0, (dur - t) / 0.01);
            double v = 0;
            for (int h = 1; h <= harmonics; h++) v += std::sin(ph * h) / (h * h);
            b[i0 + i] += (float)(v * amp * env);
        }
    }

    /** Brass-like stab (sawtooth-ish). */
    void saw(double t0, double f, double dur, double amp)
    {
        size_t i0 = (size_t)(t0 * sr);
        size_t n = (size_t)(dur * sr);
        double ph = 0;
        for (size_t i = 0; i < n && i0 + i < b.size(); i++)
        {
            double t = (double)i / sr;
            ph += f / sr;
            double s = 0;
            for (int h = 1; h <= 8; h++) s += std::sin(2 * PI * ph * h) / h;
            double env = std::min(1.0, t / 0.01) * std::exp(-t / 0.14);
            b[i0 + i] += (float)(s * 0.5 * amp * env);
        }
    }

    Buf finish(double peak = 0.5) const
    {
        float m = 0.0001f;
        for (float v : b) m = std::max(m, std::fabs(v));
        Buf out(b.size());
        const float g = (float)(peak * 32767.0) / m;
        for (size_t i = 0; i < b.size(); i++) out[i] = (int16_t)std::lround(b[i] * g);
        return out;
    }
};

/** Console-style achievement chime. */
inline Buf achievement(int sr)
{
    Mix m(sr, 1.5);
    m.tone(0.00, 659.3, 0.9, 0.6, 0.28);    // E5
    m.tone(0.10, 987.8, 0.9, 0.55, 0.30);   // B5
    m.tone(0.20, 1318.5, 1.1, 0.55, 0.38);  // E6
    m.tone(0.34, 2637.0, 0.7, 0.20, 0.22, 2);
    m.tone(0.46, 3951.1, 0.6, 0.12, 0.16, 1);
    return m.finish(0.55);
}

/** Big "style" stab with a thump. */
inline Buf stab(int sr)
{
    Mix m(sr, 0.6);
    m.saw(0.0, 261.6, 0.4, 0.8);
    m.saw(0.0, 329.6, 0.4, 0.6);
    m.saw(0.0, 392.0, 0.4, 0.6);
    m.tone(0.0, 140.0, 0.25, 1.2, 0.07, 1, 45.0);
    return m.finish(0.5);
}

inline Buf sparkle(int sr)
{
    Mix m(sr, 0.9);
    static const double notes[] = { 1046.5, 1318.5, 1568.0, 2093.0, 2637.0, 3136.0 };
    for (int i = 0; i < 6; i++) m.tone(0.05 * i, notes[i], 0.5, 0.35, 0.12, 2);
    return m.finish(0.45);
}

/** Rewind swoosh then a rising "power on". */
inline Buf revive(int sr)
{
    Mix m(sr, 1.0);
    m.tone(0.0, 1400.0, 0.35, 0.5, 0.5, 2, 180.0);
    m.tone(0.30, 220.0, 0.45, 0.5, 0.4, 2, 880.0);
    m.tone(0.62, 880.0, 0.35, 0.4, 0.2, 2);
    m.tone(0.62, 1318.5, 0.35, 0.3, 0.2, 2);
    return m.finish(0.5);
}

inline Buf loot(int sr)
{
    Mix m(sr, 1.0);
    static const double notes[] = { 523.3, 659.3, 784.0, 1046.5, 1318.5 };
    for (int i = 0; i < 5; i++) m.tone(0.07 * i, notes[i], 0.5, 0.45, 0.16, 3);
    m.tone(0.40, 2093.0, 0.5, 0.3, 0.2, 1);
    return m.finish(0.5);
}

inline Buf ouch(int sr)
{
    Mix m(sr, 0.5);
    m.tone(0.0, 300.0, 0.3, 0.9, 0.15, 3, 90.0);
    m.tone(0.04, 150.0, 0.25, 0.6, 0.1, 2, 60.0);
    return m.finish(0.5);
}

inline Buf make(int which, int sr)
{
    switch (which)
    {
    case SFX_ACH: return achievement(sr);
    case SFX_STAB: return stab(sr);
    case SFX_SPARKLE: return sparkle(sr);
    case SFX_REVIVE: return revive(sr);
    case SFX_LOOT: return loot(sr);
    case SFX_OUCH: return ouch(sr);
    default: return Buf();
    }
}

} // namespace sfx

#endif
