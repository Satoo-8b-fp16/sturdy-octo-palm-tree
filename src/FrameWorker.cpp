#include "stdafx.h"
#include "FrameWorker.h"
#include "resource.h"

FrameWorker::FrameWorker(HWND notify) : m_notify(notify) {
    m_thread = std::thread([this] { Run(); });
}

FrameWorker::~FrameWorker() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void FrameWorker::SetSettings(const sosci::Settings& settings) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingSettings = settings;
        m_settingsDirty = true;
    }
    m_wake.notify_one();
}

void FrameWorker::Resize(int width, int height) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingW = std::max(1, width);
        m_pendingH = std::max(1, height);
        m_sizeDirty = true;
    }
    m_wake.notify_one();
}

void FrameWorker::SubmitAudio(const audio_sample* data, int channels, int frames, double sampleRate,
                              double dt) {
    if (!data || channels <= 0 || frames <= 0 || sampleRate <= 0.0) {
        SubmitIdle(dt);
        return;
    }
    const int used = std::min(channels, 6);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // A sample-rate or channel change starts a fresh frame; so does a
        // backlog of more than a quarter second (the renderer fell behind).
        if (m_pendingFrames > 0 &&
            (m_pendingRate != sampleRate || m_pendingChannels != used ||
             m_pendingFrames > static_cast<int>(sampleRate * 0.25))) {
            for (auto& v : m_pending) v.clear();
            m_pendingFrames = 0;
        }
        for (int c = 0; c < used; ++c) {
            std::vector<float>& dst = m_pending[c];
            const size_t base = dst.size();
            dst.resize(base + static_cast<size_t>(frames));
            for (int i = 0; i < frames; ++i) {
                dst[base + static_cast<size_t>(i)] = static_cast<float>(data[static_cast<size_t>(i) * channels + c]);
            }
        }
        m_pendingChannels = used;
        m_pendingRate = sampleRate;
        m_pendingFrames += frames;
        m_pendingDt += std::max(0.0, dt);
    }
    m_wake.notify_one();
}

void FrameWorker::SubmitIdle(double dt) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingDt += std::max(0.0, dt);
    }
    m_wake.notify_one();
}

bool FrameWorker::CopyFrame(std::vector<uint32_t>& bits, int& width, int& height) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_front.empty() || m_frontW <= 0 || m_frontH <= 0) return false;
    bits = m_front;
    width = m_frontW;
    height = m_frontH;
    return true;
}

void FrameWorker::Run() {
    sosci::Renderer renderer;
    {
        // The smudge texture ships as an RCDATA resource (see foo_sosci.rc).
        HMODULE module = core_api::get_my_instance();
        auto loadResource = [module](int id, DWORD expectedSize) -> const uint8_t* {
            HRSRC res = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
            if (!res) return nullptr;
            HGLOBAL mem = LoadResource(module, res);
            const DWORD size = SizeofResource(module, res);
            const void* data = mem ? LockResource(mem) : nullptr;
            return data && size == expectedSize ? static_cast<const uint8_t*>(data) : nullptr;
        };
        if (const uint8_t* smudge = loadResource(IDR_SMUDGE, 256u * 256u)) {
            renderer.set_smudge_texture(smudge, 256, 256);
        }
        // Real / Vector display pictures: raw RGB, screens 1024^2, reflections 512^2.
        const DWORD screenBytes = 1024u * 1024u * 3u, reflectionBytes = 512u * 512u * 3u;
        if (const uint8_t* screen = loadResource(IDR_REAL_SCREEN, screenBytes)) {
            if (const uint8_t* refl = loadResource(IDR_REAL_REFLECTION, reflectionBytes)) {
                renderer.set_device_images(sosci::kOverlayReal, screen, 1024, refl, 512);
            }
        }
        if (const uint8_t* screen = loadResource(IDR_VECTOR_SCREEN, screenBytes)) {
            if (const uint8_t* refl = loadResource(IDR_VECTOR_REFLECTION, reflectionBytes)) {
                renderer.set_device_images(sosci::kOverlayVectorDisplay, screen, 1024, refl, 512);
            }
        }
    }

    std::vector<float> channels[6];
    for (;;) {
        sosci::Settings settings;
        bool haveSettings = false, haveSize = false;
        int w = 0, h = 0, nch = 0, frames = 0;
        double rate = 0.0, dt = 0.0;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this] {
                return m_stop || m_settingsDirty || m_sizeDirty || m_pendingFrames > 0 || m_pendingDt > 0.0;
            });
            if (m_stop) return;
            if (m_settingsDirty) {
                settings = m_pendingSettings;
                haveSettings = true;
                m_settingsDirty = false;
            }
            if (m_sizeDirty) {
                w = m_pendingW;
                h = m_pendingH;
                haveSize = true;
                m_sizeDirty = false;
            }
            nch = m_pendingChannels;
            frames = m_pendingFrames;
            rate = m_pendingRate;
            dt = m_pendingDt;
            for (int c = 0; c < 6; ++c) channels[c].swap(m_pending[c]);
            for (auto& v : m_pending) v.clear();
            m_pendingFrames = 0;
            m_pendingChannels = 0;
            m_pendingDt = 0.0;
        }

        if (haveSettings) renderer.set_settings(settings);
        if (haveSize) renderer.resize(w, h);

        const float* ptrs[6] = {};
        for (int c = 0; c < nch && c < 6; ++c) ptrs[c] = channels[c].data();
        const bool produced = renderer.render(ptrs, nch, frames, rate, dt);
        for (auto& v : channels) v.clear();

        if (produced) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                const size_t count = static_cast<size_t>(renderer.width()) * renderer.height();
                m_front.assign(renderer.pixels(), renderer.pixels() + count);
                m_frontW = renderer.width();
                m_frontH = renderer.height();
            }
            if (!m_notified.exchange(true)) {
                PostMessage(m_notify, kFrameReady, 0, 0);
            }
        }
    }
}
