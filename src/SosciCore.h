#pragma once

// SosciCore - a portable CPU port of the sosci (osci-render) visualiser
// pipeline. It has no Windows or foobar2000 dependency so it can be unit
// tested anywhere.
//
// Pipeline (mirrors osci_gui/visualiser/osci_VisualiserRenderer.cpp):
//   audio -> effects (scale/offset/flip/goniometer or sweep+trigger)
//         -> optional 6x Lanczos upsampling
//         -> analytic Gaussian beam segments accumulated additively
//            into a float "line texture" that persists between frames
//            (afterglow-dependent fade, see AfterglowFragmentShader)
//         -> tight + wide Gaussian glow
//         -> OutputFragmentShader: tone map, overexposure, saturation,
//            ambient light, noise.
//
// Not thread safe: use one Renderer from one thread at a time.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "BeatClock.h"

namespace sosci {

enum RenderMode {
    kModeXY = 1,    // channels 1+2 = X,Y
    kModeXYZ = 2,   // channel 3 = beam brightness
    kModeXYRGB = 3  // channels 4..6 = beam colour
};

enum ScreenOverlay {
    kOverlayEmpty = 1,
    kOverlayGraticule = 2,
    kOverlaySmudged = 3,
    kOverlaySmudgedGraticule = 4
};

// Every user-visible option. Ranges are the ones used by sosci.
struct Settings {
    // Light
    float persistence = 0.5f;    // 0..6
    float intensity = 5.0f;      // 0..50
    float focus = 1.0f;          // 0.3..10
    float glow = 0.3f;           // 0..1
    float afterglow = 1.0f;      // 0..10
    float overexposure = 0.5f;   // 0..1
    float noise = 0.0f;          // 0..1
    float ambient = 0.0f;        // 0..5
    // Colour
    float hue = 125.0f;          // 0..359
    float lineSaturation = 1.0f; // 0..5
    float screenHue = 0.0f;      // 0..359
    float screenSaturation = 1.0f; // 0..5
    // Signal
    float smoothing = 0.0f;      // 0..1, low-pass on the signal (sosci Smoothing)
    float stereo = 0.0f;         // 0..1, delays Y against X (sosci Stereo), up to 10 ms
    float xScale = 1.0f;         // -3..3
    float yScale = 1.0f;
    float xOffset = 0.0f;        // -1..1
    float yOffset = 0.0f;
    float sweepMs = 10.0f;       // 1..1000
    float triggerValue = 0.0f;   // -1..1
    int triggerSource = 0;       // 0 = left, 1 = right
    int triggerSlope = 0;        // 0 = rising, 1 = falling
    bool sweep = false;
    bool beatSync = false;       // sweep: one pass per detected beat (no level trigger)
    bool upsample = true;
    bool flipH = false;
    bool flipV = false;
    bool swapChannels = false;   // X <- right, Y <- left (with the flips: 90 degree turns)
    bool goniometer = false;
    bool shutterSync = false;
    int mode = kModeXY;
    int overlay = kOverlayEmpty;
    int resolution = 512;        // longest side of the internal canvas, px

    void sanitize();

    std::vector<uint8_t> serialize() const;
    static bool deserialize(const void* data, size_t size, Settings& out);
};

// Streaming Lanczos upsampler (ratio 6, 8 lobes) for one channel.
class LanczosUpsampler {
public:
    static constexpr int kRatio = 6;
    static constexpr int kLobes = 8;

    LanczosUpsampler();
    void reset();
    // Appends kRatio * k output samples for the k inputs that are fully
    // available (the filter needs kLobes future samples, so the output lags
    // the input by that many samples).
    void process(const float* in, int n, std::vector<float>& out);

private:
    std::vector<float> m_buf;  // inputs starting at absolute index m_base
    long long m_base = 0;
    long long m_next = 0;      // next input index to produce output for
    float m_kernel[kRatio][2 * kLobes];
};

class Renderer {
public:
    Renderer();
    ~Renderer();

    void set_settings(const Settings& settings);
    const Settings& settings() const { return m_settings; }

    // Supplies the 256x256 8-bit smudge texture (sosci's noise.jpg).
    void set_smudge_texture(const uint8_t* gray, int width, int height);

    // Chooses the internal canvas for a window of the given size. The
    // longest side is capped by Settings::resolution.
    void resize(int clientWidth, int clientHeight);

    // Renders one frame. `channels` holds `numChannels` arrays of
    // `numSamples` samples (may be empty). `dt` is the time this frame
    // stands for, in seconds, and drives persistence. Returns true when
    // pixels() holds a new image.
    bool render(const float* const* channels, int numChannels, int numSamples,
                double sampleRate, double dt);

    int width() const { return m_w; }
    int height() const { return m_h; }
    // Top-down 0xAARRGGBB pixels, width() * height().
    const uint32_t* pixels() const { return m_out.data(); }

    // Total beam energy currently stored (for idle detection and tests).
    float stored_energy() const { return m_energy; }

    // Beat-synced beam position, 0 = left edge to 1 = right edge.
    double beat_phase() const { return m_beatPhase; }

    // The sweep time chosen by the beat detector, in ms; 0 when beat sync is
    // off or no audio has arrived yet.
    float beat_sweep_ms() const {
        return m_beat ? static_cast<float>(m_beat->period_seconds() * 1000.0) : 0.0f;
    }

private:
    void allocate();
    void rebuild_screen();
    void build_graticule(std::vector<uint8_t>& mask);

    void prepare_samples(const float* const* ch, int nch, int n, double sr);
    void fade(double dt);
    void draw_lines(double sampleRate);
    void rasterize(float sx, float sy, float ex, float ey, float wS, float wE,
                   const float* cS, const float* cE, bool vertexColour);
    void finish();

    static void resize_area(const std::vector<float>& src, int sw, int sh,
                            std::vector<float>& dst, int dw, int dh);
    static void gaussian_blur(std::vector<float>& img, std::vector<float>& tmp,
                              int w, int h, float sigma, int radius);

    Settings m_settings;
    bool m_settingsDirty = true;
    bool m_forceOutput = true;

    int m_clientW = 512, m_clientH = 512;
    int m_w = 512, m_h = 512;
    float m_u = 256.0f;  // pixels per canvas unit

    // Persistent beam texture, RGB float, row 0 = top.
    std::vector<float> m_line;
    // Glow textures.
    int m_tw = 0, m_th = 0, m_ww = 0, m_wh = 0;
    std::vector<float> m_tight, m_tightTmp, m_wide, m_wideTmp;
    // Screen texture channels and graticule mask (1 on grid lines).
    std::vector<float> m_screenR, m_screenG;
    // Signal effects (smoothing low-pass state, stereo delay line).
    float m_smooth[3] = {0, 0, 0};
    bool m_smoothInit = false;
    std::vector<float> m_stereoBuf;
    int m_stereoHead = 0;
    double m_effectRate = 0.0;

    std::vector<uint8_t> m_grid;
    std::vector<uint8_t> m_smudge;
    int m_smudgeW = 0, m_smudgeH = 0;
    int m_screenOverlay = 0, m_screenW = 0, m_screenH = 0;

    std::vector<float> m_toneLut;  // 1 - exp(-0.18 x), built on first use
    std::vector<uint32_t> m_out;
    float m_energy = 0.0f;

    // Per-frame sample arrays (after effects / sweep / upsampling).
    std::vector<float> m_in[6];
    std::vector<float> m_xs, m_ys, m_zs, m_rs, m_gs, m_bs;
    std::vector<float> m_tmpUp;
    std::vector<float> m_sweepX;  // sweep positions waiting for the upsampled signal
    LanczosUpsampler m_up[6];
    double m_upRate = -1.0;
    int m_upMode = -1;
    bool m_upSweep = false;
    bool m_upOn = false;

    // Sweep state.
    long long m_sampleCount = 0;
    long long m_lastTrigger = 0;
    std::unique_ptr<BeatClock> m_beat;
    double m_beatPhase = 0.0;  // 0..1 across the screen

    // Frame constants for the rasteriser.
    float m_fade = 0.0f;
    float m_sizePx = 1.0f, m_sigmaE = 1.0f, m_ext = 5.0f, m_corr = 1.0f;
    float m_lineColour[3] = {0, 1, 0};
    uint32_t m_noiseSeed = 1;
};

}  // namespace sosci
