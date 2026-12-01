#ifndef APU_HPP
#define APU_HPP

#include <atomic>
#include <cstdint>

/**
 * Audio processing unit emulator (NTSC 2A03).
 *
 * The game thread calls writeRegister() and stepFrame(); stepFrame() runs the
 * chip for one video frame, CPU cycle by CPU cycle, and pushes the resulting
 * mono 16-bit samples into a lock-free ring buffer. The audio device thread
 * calls output() to pull samples out of that ring buffer.
 */
class APU
{
public:
    APU();
    ~APU();

    /**
     * Step the APU by one video frame and generate the audio for it.
     */
    void stepFrame();

    /**
     * Fill an audio device buffer with signed 16-bit mono samples.
     * @param buffer destination
     * @param len size of the destination in bytes
     * Called from the audio thread.
     */
    void output(uint8_t* buffer, int len);

    void writeRegister(uint16_t address, uint8_t value);

    /** Output sample rate in Hz (default: from the configuration). */
    void setSampleRate(int hz);

    /** Video frame rate the game runs at (default: from the configuration). */
    void setFrameRate(int fps);

    /** Master volume, 0..100. Safe to call from any thread. */
    void setVolume(int percent);

    /** Test hook: called for every register write. */
    static void (*writeHook)(uint16_t address, uint8_t value);

    /** Test hook: current timer period of pulse channel 1 or 2. */
    int debugPulsePeriod(int channel) const;

    /** Test hook: number of samples waiting in the ring buffer. */
    int debugBuffered() const;

private:
    struct Pulse;
    struct Triangle;
    struct Noise;

    Pulse* pulse1;
    Pulse* pulse2;
    Triangle* triangle;
    Noise* noise;

    // Frame sequencer
    bool fiveStepMode;
    int frameCycle;
    bool oddCycle;

    // DMC output level ($4011); the game ramps it for its bass-boost effect
    int dmcLevel;

    // Mixing / sample generation (game thread)
    int sampleRate;
    int frameRate;
    double cycleRemainder;
    int64_t samplePhase;
    double mixSum;
    int mixCount;
    double hpPrevIn;
    double hpPrevOut;

    // Ring buffer between the game thread and the audio thread
    static const uint32_t RING_SIZE = 16384;
    int16_t ring[RING_SIZE];
    std::atomic<uint32_t> ringWrite;
    std::atomic<uint32_t> ringRead;
    std::atomic<int> volume;

    // Audio-thread state
    double readFrac;
    double lastOut;
    bool primed;

    void clockQuarterFrame();
    void clockHalfFrame();
    void stepCpuCycle();
    void pushSample(int16_t sample);
    void writeControl(uint8_t value);
};

#endif // APU_HPP
