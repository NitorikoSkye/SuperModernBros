#include <algorithm>
#include <cmath>
#include <cstring>

#include "../Configuration.hpp"

#include "APU.hpp"

// NTSC CPU clock in Hz
static const int CPU_HZ = 1789773;

static const uint8_t lengthTable[32] = {
    10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
    12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30
};

static const uint8_t dutyTable[4][8] = {
    {0, 1, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 0, 0, 0, 0, 0},
    {0, 1, 1, 1, 1, 0, 0, 0},
    {1, 0, 0, 1, 1, 1, 1, 1}
};

static const uint8_t triangleTable[32] = {
    15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
};

// Noise timer periods, in CPU cycles
static const uint16_t noiseTable[16] = {
    4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068
};

/**
 * Lookup tables for the console's non-linear mixer.
 */
struct MixerTables
{
    double pulse[31];
    double tnd[203];

    MixerTables()
    {
        pulse[0] = 0.0;
        for (int i = 1; i < 31; i++)
        {
            pulse[i] = 95.52 / (8128.0 / i + 100.0);
        }
        tnd[0] = 0.0;
        for (int i = 1; i < 203; i++)
        {
            tnd[i] = 163.67 / (24329.0 / i + 100.0);
        }
    }
};

static const MixerTables& mixer()
{
    static const MixerTables tables;
    return tables;
}

//---------------------------------------------------------------------
// Channels
//---------------------------------------------------------------------

struct APU::Pulse
{
    int channel;       // 1 or 2 (differs in the sweep unit's negate behaviour)
    bool enabled;
    int duty;
    int seq;
    bool halt;         // length counter halt / envelope loop
    bool constantVolume;
    int volume;
    bool envStart;
    int envDivider;
    int envDecay;
    bool sweepEnabled;
    bool sweepNegate;
    bool sweepReload;
    int sweepPeriod;
    int sweepShift;
    int sweepDivider;
    int timerPeriod;
    int timer;
    int length;

    explicit Pulse(int ch) :
        channel(ch), enabled(false), duty(0), seq(0), halt(false), constantVolume(false), volume(0),
        envStart(false), envDivider(0), envDecay(0), sweepEnabled(false), sweepNegate(false),
        sweepReload(false), sweepPeriod(0), sweepShift(0), sweepDivider(0), timerPeriod(0),
        timer(0), length(0)
    {
    }

    int targetPeriod() const
    {
        int delta = timerPeriod >> sweepShift;
        if (sweepNegate)
        {
            // pulse 1 uses one's complement, pulse 2 two's complement
            return timerPeriod - delta - (channel == 1 ? 1 : 0);
        }
        return timerPeriod + delta;
    }

    bool sweepMuting() const
    {
        return timerPeriod < 8 || targetPeriod() > 0x7ff;
    }

    void writeControl(uint8_t v)
    {
        duty = v >> 6;
        halt = (v & 0x20) != 0;
        constantVolume = (v & 0x10) != 0;
        volume = v & 15;
        // note: unlike a write to the timer-high register, this does NOT restart the envelope
    }

    void writeSweep(uint8_t v)
    {
        sweepEnabled = (v & 0x80) != 0;
        sweepPeriod = (v >> 4) & 7;
        sweepNegate = (v & 0x08) != 0;
        sweepShift = v & 7;
        sweepReload = true;
    }

    void writeTimerLow(uint8_t v)
    {
        timerPeriod = (timerPeriod & 0x700) | v;
    }

    void writeTimerHigh(uint8_t v)
    {
        timerPeriod = (timerPeriod & 0x0ff) | ((v & 7) << 8);
        if (enabled)
        {
            length = lengthTable[v >> 3];
        }
        seq = 0;
        envStart = true;
    }

    void stepTimer() // every other CPU cycle
    {
        if (timer == 0)
        {
            timer = timerPeriod;
            seq = (seq + 1) & 7;
        }
        else
        {
            timer--;
        }
    }

    void clockEnvelope()
    {
        if (envStart)
        {
            envStart = false;
            envDecay = 15;
            envDivider = volume;
        }
        else if (envDivider == 0)
        {
            envDivider = volume;
            if (envDecay > 0)
            {
                envDecay--;
            }
            else if (halt)
            {
                envDecay = 15;
            }
        }
        else
        {
            envDivider--;
        }
    }

    void clockLength()
    {
        if (!halt && length > 0)
        {
            length--;
        }
    }

    void clockSweep()
    {
        if (sweepDivider == 0 && sweepEnabled && sweepShift != 0 && !sweepMuting())
        {
            timerPeriod = targetPeriod();
        }
        if (sweepDivider == 0 || sweepReload)
        {
            sweepDivider = sweepPeriod;
            sweepReload = false;
        }
        else
        {
            sweepDivider--;
        }
    }

    int output() const
    {
        if (length == 0 || dutyTable[duty][seq] == 0 || sweepMuting())
        {
            return 0;
        }
        return constantVolume ? volume : envDecay;
    }
};

struct APU::Triangle
{
    bool enabled;
    bool control;      // length counter halt / linear counter control
    bool reloadFlag;
    int linearReload;
    int linearCounter;
    int length;
    int timerPeriod;
    int timer;
    int seq;

    Triangle() :
        enabled(false), control(false), reloadFlag(false), linearReload(0), linearCounter(0),
        length(0), timerPeriod(0), timer(0), seq(0)
    {
    }

    void writeControl(uint8_t v)
    {
        control = (v & 0x80) != 0;
        linearReload = v & 0x7f;
    }

    void writeTimerLow(uint8_t v)
    {
        timerPeriod = (timerPeriod & 0x700) | v;
    }

    void writeTimerHigh(uint8_t v)
    {
        timerPeriod = (timerPeriod & 0x0ff) | ((v & 7) << 8);
        if (enabled)
        {
            length = lengthTable[v >> 3];
        }
        reloadFlag = true;
    }

    void stepTimer() // every CPU cycle
    {
        if (timer == 0)
        {
            timer = timerPeriod;
            if (length > 0 && linearCounter > 0)
            {
                seq = (seq + 1) & 31;
            }
        }
        else
        {
            timer--;
        }
    }

    void clockLinear()
    {
        if (reloadFlag)
        {
            linearCounter = linearReload;
        }
        else if (linearCounter > 0)
        {
            linearCounter--;
        }
        if (!control)
        {
            reloadFlag = false;
        }
    }

    void clockLength()
    {
        if (!control && length > 0)
        {
            length--;
        }
    }

    // The triangle holds its last level when silenced (no click).
    int output() const
    {
        return triangleTable[seq];
    }
};

struct APU::Noise
{
    bool enabled;
    bool halt;
    bool constantVolume;
    bool mode;
    int volume;
    bool envStart;
    int envDivider;
    int envDecay;
    int period;
    int timer;
    uint16_t shift;
    int length;

    Noise() :
        enabled(false), halt(false), constantVolume(false), mode(false), volume(0),
        envStart(false), envDivider(0), envDecay(0), period(noiseTable[0]), timer(noiseTable[0]),
        shift(1), length(0)
    {
    }

    void writeControl(uint8_t v)
    {
        halt = (v & 0x20) != 0;
        constantVolume = (v & 0x10) != 0;
        volume = v & 15;
    }

    void writePeriod(uint8_t v)
    {
        mode = (v & 0x80) != 0;
        period = noiseTable[v & 15];
    }

    void writeLength(uint8_t v)
    {
        if (enabled)
        {
            length = lengthTable[v >> 3];
        }
        envStart = true;
    }

    void stepTimer() // every CPU cycle (the period table is in CPU cycles)
    {
        if (--timer <= 0)
        {
            timer = period;
            int feedback = (shift & 1) ^ ((shift >> (mode ? 6 : 1)) & 1);
            shift = static_cast<uint16_t>((shift >> 1) | (feedback << 14));
        }
    }

    void clockEnvelope()
    {
        if (envStart)
        {
            envStart = false;
            envDecay = 15;
            envDivider = volume;
        }
        else if (envDivider == 0)
        {
            envDivider = volume;
            if (envDecay > 0)
            {
                envDecay--;
            }
            else if (halt)
            {
                envDecay = 15;
            }
        }
        else
        {
            envDivider--;
        }
    }

    void clockLength()
    {
        if (!halt && length > 0)
        {
            length--;
        }
    }

    int output() const
    {
        if (length == 0 || (shift & 1))
        {
            return 0;
        }
        return constantVolume ? volume : envDecay;
    }
};

//---------------------------------------------------------------------
// APU
//---------------------------------------------------------------------

void (*APU::writeHook)(uint16_t, uint8_t) = nullptr;

APU::APU() :
    fiveStepMode(false),
    frameCycle(0),
    oddCycle(false),
    dmcLevel(0),
    sampleRate(Configuration::getAudioFrequency() > 0 ? Configuration::getAudioFrequency() : 48000),
    frameRate(Configuration::getFrameRate() > 0 ? Configuration::getFrameRate() : 60),
    cycleRemainder(0.0),
    samplePhase(0),
    mixSum(0.0),
    mixCount(0),
    hpPrevIn(0.0),
    hpPrevOut(0.0),
    ringWrite(0),
    ringRead(0),
    volume(100),
    readFrac(0.0),
    lastOut(0.0),
    primed(false)
{
    pulse1 = new Pulse(1);
    pulse2 = new Pulse(2);
    triangle = new Triangle();
    noise = new Noise();
    memset(ring, 0, sizeof ring);
}

APU::~APU()
{
    delete pulse1;
    delete pulse2;
    delete triangle;
    delete noise;
}

void APU::setSampleRate(int hz)
{
    if (hz >= 8000 && hz <= 192000)
    {
        sampleRate = hz;
    }
}

void APU::setFrameRate(int fps)
{
    if (fps >= 10 && fps <= 1000)
    {
        frameRate = fps;
    }
}

void APU::setVolume(int percent)
{
    volume.store(std::max(0, std::min(100, percent)));
}

int APU::debugPulsePeriod(int channel) const
{
    return (channel == 1 ? pulse1 : pulse2)->timerPeriod;
}

int APU::debugBuffered() const
{
    return static_cast<int>(ringWrite.load() - ringRead.load());
}

void APU::clockQuarterFrame()
{
    pulse1->clockEnvelope();
    pulse2->clockEnvelope();
    triangle->clockLinear();
    noise->clockEnvelope();
}

void APU::clockHalfFrame()
{
    pulse1->clockLength();
    pulse2->clockLength();
    triangle->clockLength();
    noise->clockLength();
    pulse1->clockSweep();
    pulse2->clockSweep();
}

void APU::stepCpuCycle()
{
    // pulse timers run at half the CPU rate; triangle and noise at the full rate
    if (oddCycle)
    {
        pulse1->stepTimer();
        pulse2->stepTimer();
    }
    oddCycle = !oddCycle;
    triangle->stepTimer();
    noise->stepTimer();

    // frame sequencer (NTSC cycle counts)
    frameCycle++;
    switch (frameCycle)
    {
    case 7457:
        clockQuarterFrame();
        break;
    case 14913:
        clockQuarterFrame();
        clockHalfFrame();
        break;
    case 22371:
        clockQuarterFrame();
        break;
    case 29829:
        if (!fiveStepMode)
        {
            clockQuarterFrame();
            clockHalfFrame();
        }
        break;
    case 37281:
        if (fiveStepMode)
        {
            clockQuarterFrame();
            clockHalfFrame();
        }
        break;
    default:
        break;
    }
    if (frameCycle >= (fiveStepMode ? 37282 : 29830))
    {
        frameCycle = 0;
    }
}

void APU::pushSample(int16_t sample)
{
    uint32_t w = ringWrite.load(std::memory_order_relaxed);
    uint32_t r = ringRead.load(std::memory_order_acquire);
    if (w - r >= RING_SIZE - 2)
    {
        return; // buffer full (nobody is listening): drop instead of overflowing
    }
    ring[w & (RING_SIZE - 1)] = sample;
    ringWrite.store(w + 1, std::memory_order_release);
}

void APU::stepFrame()
{
    const MixerTables& mt = mixer();

    cycleRemainder += static_cast<double>(CPU_HZ) / static_cast<double>(frameRate);
    int cycles = static_cast<int>(cycleRemainder);
    cycleRemainder -= cycles;

    // one-pole high-pass (about 40 Hz) removes the DC offset of the mixer output
    const double hpAlpha = 1.0 - (2.0 * 3.14159265358979 * 40.0) / static_cast<double>(sampleRate);

    for (int i = 0; i < cycles; i++)
    {
        stepCpuCycle();

        int pulses = pulse1->output() + pulse2->output();
        int tnd = 3 * triangle->output() + 2 * noise->output() + dmcLevel;
        mixSum += mt.pulse[pulses] + mt.tnd[tnd];
        mixCount++;

        samplePhase += sampleRate;
        if (samplePhase >= CPU_HZ)
        {
            samplePhase -= CPU_HZ;

            // average of every CPU cycle in this sample period (cheap band-limiting)
            double in = mixSum / static_cast<double>(mixCount);
            mixSum = 0.0;
            mixCount = 0;

            double out = in - hpPrevIn + hpAlpha * hpPrevOut;
            hpPrevIn = in;
            hpPrevOut = out;

            double scaled = out * 30000.0;
            if (scaled > 32767.0) scaled = 32767.0;
            if (scaled < -32768.0) scaled = -32768.0;
            pushSample(static_cast<int16_t>(scaled));
        }
    }
}

void APU::output(uint8_t* buffer, int len)
{
    int16_t* out = reinterpret_cast<int16_t*>(buffer);
    const int count = len / 2;

    uint32_t r = ringRead.load(std::memory_order_relaxed);
    const uint32_t w = ringWrite.load(std::memory_order_acquire);

    const double perFrame = static_cast<double>(sampleRate) / static_cast<double>(frameRate);
    const double target = perFrame * 3.0;   // aim to keep about three frames buffered
    const double prime = perFrame * 2.0;

    // Gently speed up / slow down reading so the buffer level stays put even if the
    // game and the audio device clocks differ slightly. At most +-0.5% (about 9 cents).
    double fill = static_cast<double>(w - r);
    double error = (fill - target) / target;
    double rate = 1.0 + std::max(-0.005, std::min(0.005, error * 0.005));

    const int vol = volume.load();
    const double gain = (vol * vol) / 10000.0;

    for (int n = 0; n < count; n++)
    {
        double sample;
        uint32_t avail = w - r;

        if (!primed)
        {
            if (static_cast<double>(avail) >= prime)
            {
                primed = true;
                readFrac = 0.0;
            }
        }

        if (primed && avail >= 2)
        {
            double s0 = ring[r & (RING_SIZE - 1)];
            double s1 = ring[(r + 1) & (RING_SIZE - 1)];
            sample = s0 + (s1 - s0) * readFrac;
            readFrac += rate;
            while (readFrac >= 1.0 && w - r >= 2)
            {
                readFrac -= 1.0;
                r++;
            }
            lastOut = sample;
        }
        else
        {
            // not enough data: fade out smoothly instead of clicking, then wait to refill
            if (primed)
            {
                primed = false;
            }
            lastOut *= 0.97;
            sample = lastOut;
        }

        double v = sample * gain;
        if (v > 32767.0) v = 32767.0;
        if (v < -32768.0) v = -32768.0;
        out[n] = static_cast<int16_t>(v);
    }

    ringRead.store(r, std::memory_order_release);
}

void APU::writeControl(uint8_t value)
{
    pulse1->enabled = (value & 1) != 0;
    pulse2->enabled = (value & 2) != 0;
    triangle->enabled = (value & 4) != 0;
    noise->enabled = (value & 8) != 0;
    if (!pulse1->enabled) pulse1->length = 0;
    if (!pulse2->enabled) pulse2->length = 0;
    if (!triangle->enabled) triangle->length = 0;
    if (!noise->enabled) noise->length = 0;
}

void APU::writeRegister(uint16_t address, uint8_t value)
{
    if (writeHook != nullptr)
    {
        writeHook(address, value);
    }

    switch (address)
    {
    case 0x4000: pulse1->writeControl(value); break;
    case 0x4001: pulse1->writeSweep(value); break;
    case 0x4002: pulse1->writeTimerLow(value); break;
    case 0x4003: pulse1->writeTimerHigh(value); break;
    case 0x4004: pulse2->writeControl(value); break;
    case 0x4005: pulse2->writeSweep(value); break;
    case 0x4006: pulse2->writeTimerLow(value); break;
    case 0x4007: pulse2->writeTimerHigh(value); break;
    case 0x4008: triangle->writeControl(value); break;
    case 0x400a: triangle->writeTimerLow(value); break;
    case 0x400b: triangle->writeTimerHigh(value); break;
    case 0x400c: noise->writeControl(value); break;
    case 0x400e: noise->writePeriod(value); break;
    case 0x400f: noise->writeLength(value); break;
    case 0x4011:
        dmcLevel = value & 0x7f;
        break;
    case 0x4015:
        writeControl(value);
        break;
    case 0x4017:
        // Restarts the frame sequencer. In 5-step mode (bit 7) the quarter- and
        // half-frame units are also clocked immediately, which Super Mario Bros. does
        // at the start of every frame.
        fiveStepMode = (value & 0x80) != 0;
        frameCycle = 0;
        if (fiveStepMode)
        {
            clockQuarterFrame();
            clockHalfFrame();
        }
        break;
    default:
        break;
    }
}
