#pragma once

#include "stdafx.h"
#include "SosciCore.h"

// Runs the CPU renderer on its own thread so the UI thread only has to fetch
// audio and blit. Audio is queued (capped), rendered as one frame, and the
// finished image is published for the panel's WM_PAINT.
class FrameWorker {
public:
    // Posted to `notify` when a new frame is ready.
    static constexpr UINT kFrameReady = WM_APP + 0x51;

    explicit FrameWorker(HWND notify);
    ~FrameWorker();

    FrameWorker(const FrameWorker&) = delete;
    FrameWorker& operator=(const FrameWorker&) = delete;

    void SetSettings(const sosci::Settings& settings);
    void Resize(int width, int height);

    // Interleaved samples as delivered by foobar2000. `dt` = wall-clock
    // seconds since the previous submission (drives persistence).
    void SubmitAudio(const audio_sample* interleaved, int channels, int frames, double sampleRate,
                     double dt);
    // No new audio: let the picture decay.
    void SubmitIdle(double dt);

    // Copies the latest frame into `bits` (resized as needed). Returns false
    // before the first frame exists.
    bool CopyFrame(std::vector<uint32_t>& bits, int& width, int& height);

    // Called by the panel after it handled kFrameReady.
    void FrameConsumed() { m_notified.store(false); }

    // Sweep time picked by the beat detector (Renderer::beat_sweep_ms).
    float BeatSweepMs() const { return m_beatMs.load(); }

private:
    void Run();

    HWND m_notify;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false;

    // Pending work, guarded by m_mutex.
    bool m_settingsDirty = false;
    sosci::Settings m_pendingSettings;
    bool m_sizeDirty = false;
    int m_pendingW = 512, m_pendingH = 512;
    std::vector<float> m_pending[6];
    int m_pendingChannels = 0;
    int m_pendingFrames = 0;
    double m_pendingRate = 0.0;
    double m_pendingDt = 0.0;

    // Latest finished image, guarded by m_mutex.
    std::vector<uint32_t> m_front;
    int m_frontW = 0, m_frontH = 0;

    std::atomic<bool> m_notified{false};
    std::atomic<float> m_beatMs{0.0f};
};
