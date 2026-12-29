#pragma once

// BeatClock - finds the beats in a stream of audio with BTrack, for the
// beat-triggered sweep. Portable like SosciCore.

#include <memory>

class BTrack;

namespace sosci {

class BeatClock {
public:
    explicit BeatClock(double sampleRate);
    ~BeatClock();

    BeatClock(const BeatClock&) = delete;
    BeatClock& operator=(const BeatClock&) = delete;

    // push() reports a beat about this long after it is heard (the analysis
    // window has to see it first); measured on click tracks.
    static constexpr double kLatencySeconds = 0.016;

    double sample_rate() const { return m_sampleRate; }

    // Feeds one mono sample. Returns true when a beat falls on it.
    bool push(float sample);

    // Length of one beat in seconds. 0.5 (120 BPM) until there is something
    // better; it takes a few seconds of music to settle.
    double period_seconds() const { return m_period; }

private:
    bool process_hop();
    void update_period();

    static constexpr int kHop = 512;
    static constexpr int kHistory = 8;  // beat intervals averaged

    double m_sampleRate;
    std::unique_ptr<BTrack> m_track;

    // BTrack assumes 44.1 kHz audio, so the input is resampled to that.
    double m_step;          // output samples covered by one input sample
    double m_fill = 0.0;    // how much of the next output sample is covered
    double m_acc = 0.0;
    double m_frame[kHop] = {};
    int m_count = 0;

    int m_intervals[kHistory] = {};  // in hops
    int m_numIntervals = 0;
    int m_nextInterval = 0;
    int m_hopsSinceBeat = -1;        // -1 before the first beat
    double m_period = 0.5;
};

}  // namespace sosci
