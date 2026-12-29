#include "BeatClock.h"

#include <algorithm>
#include <cmath>

#include "BTrack.h"

namespace sosci {

BeatClock::BeatClock(double sampleRate)
    : m_sampleRate(std::max(8000.0, sampleRate)),
      m_track(std::make_unique<BTrack>(kHop, 2 * kHop)),
      m_step(44100.0 / m_sampleRate) {}

BeatClock::~BeatClock() = default;

bool BeatClock::push(float sample) {
    // Area resampling: averages when the input rate is above 44.1 kHz, holds
    // samples when it is below.
    bool beat = false;
    double remaining = m_step;
    while (remaining > 1e-12) {
        const double take = std::min(remaining, 1.0 - m_fill);
        m_acc += sample * take;
        m_fill += take;
        remaining -= take;
        if (m_fill >= 1.0 - 1e-9) {
            m_frame[m_count++] = m_acc;
            m_acc = 0.0;
            m_fill = 0.0;
            if (m_count == kHop) {
                m_count = 0;
                beat = process_hop() || beat;
            }
        }
    }
    return beat;
}

bool BeatClock::process_hop() {
    m_track->processAudioFrame(m_frame);
    if (m_hopsSinceBeat >= 0) ++m_hopsSinceBeat;
    if (!m_track->beatDueInCurrentFrame()) return false;

    if (m_hopsSinceBeat > 0) {
        m_intervals[m_nextInterval] = m_hopsSinceBeat;
        m_nextInterval = (m_nextInterval + 1) % kHistory;
        m_numIntervals = std::min(m_numIntervals + 1, kHistory);
    }
    m_hopsSinceBeat = 0;
    update_period();
    return true;
}

// BTrack's own tempo is rounded to whole hops (about 2 BPM steps), so the
// average of the recent beat intervals is used once there are enough of them.
// Intervals far from the median (the tracker changing its mind) are ignored.
void BeatClock::update_period() {
    const double hopSeconds = kHop / 44100.0;
    double period = 0.0;
    if (m_numIntervals >= 4) {
        int sorted[kHistory];
        std::copy(m_intervals, m_intervals + m_numIntervals, sorted);
        std::sort(sorted, sorted + m_numIntervals);
        const double median = sorted[m_numIntervals / 2];
        double sum = 0.0;
        int used = 0;
        for (int i = 0; i < m_numIntervals; ++i) {
            if (std::fabs(sorted[i] - median) <= 0.15 * median) {
                sum += sorted[i];
                ++used;
            }
        }
        period = sum / used * hopSeconds;  // the median itself always counts
    } else {
        const double bpm = m_track->getCurrentTempoEstimate();
        if (bpm > 0.0) period = 60.0 / bpm;
    }
    // The same range as the manual sweep time allows, minus the very short end.
    if (period > 0.0) m_period = std::clamp(period, 0.25, 1.0);
}

}  // namespace sosci
