#include "SosciCore.h"

#include <cstring>
#include <utility>
#include <thread>
#ifdef SOSCI_PROFILE
#include <chrono>
#include <cstdio>
static double g_prof[8];
struct ProfTimer { int i; std::chrono::steady_clock::time_point t=std::chrono::steady_clock::now(); ~ProfTimer(){ g_prof[i]+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count(); } };
struct ProfPrint { ~ProfPrint(){ std::printf("fade %.1f draw %.1f prep %.1f down %.1f blur %.1f out %.1f (total ms)\n",g_prof[0],g_prof[1],g_prof[2],g_prof[3],g_prof[4],g_prof[5]); } } g_profPrint;
#define PROF(i) ProfTimer _pt{i}
#else
#define PROF(i)
#endif

namespace sosci {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kSignalGain = 450.0f / 512.0f;  // VisualiserGeometry::signalGain
constexpr float kIdleEnergy = 1e-3f;
constexpr float kDenormalFloor = 2e-5f;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float sanitise_sample(float v) {
    if (!(v == v)) return 0.0f;
    return clampf(v, -16.0f, 16.0f);
}

// The erf approximation used by LineFragmentShader.glsl.
inline float erf_approx(float x) {
    const float s = x < 0.0f ? -1.0f : 1.0f;
    const float a = std::fabs(x);
    float q = 1.0f + (0.278393f + (0.230389f + 0.078108f * (a * a)) * a) * a;
    q *= q;
    return s - s / (q * q);
}

inline float fast_tanh(float x) {
    // x >= 0 in all uses
    const float e = std::exp(-2.0f * x);
    return (1.0f - e) / (1.0f + e);
}

// Juce::Colour::fromHSV(h, 1, 1)
void hue_to_rgb(float hueDegrees, float out[3]) {
    float h = hueDegrees / 360.0f;
    h = h - std::floor(h);
    const float h6 = h * 6.0f;
    const int i = static_cast<int>(h6);
    const float f = h6 - static_cast<float>(i);
    const float q = 1.0f - f;
    switch (i % 6) {
        case 0: out[0] = 1; out[1] = f; out[2] = 0; break;
        case 1: out[0] = q; out[1] = 1; out[2] = 0; break;
        case 2: out[0] = 0; out[1] = 1; out[2] = f; break;
        case 3: out[0] = 0; out[1] = q; out[2] = 1; break;
        case 4: out[0] = f; out[1] = 0; out[2] = 1; break;
        default: out[0] = 1; out[1] = 0; out[2] = q; break;
    }
}

// Bilinear lookup with a zero border, like GL_CLAMP_TO_BORDER. (tx, ty) are
// texel coordinates (u * w - 0.5).
inline void bilinear_border(const float* img, int w, int h, float tx, float ty, float out[3]) {
    const float fx0 = std::floor(tx), fy0 = std::floor(ty);
    const int x0 = static_cast<int>(fx0), y0 = static_cast<int>(fy0);
    const float fx = tx - fx0, fy = ty - fy0;
    float acc[3] = {0, 0, 0};
    for (int j = 0; j < 2; ++j) {
        const int yy = y0 + j;
        if (yy < 0 || yy >= h) continue;
        const float wy = j ? fy : 1.0f - fy;
        for (int i = 0; i < 2; ++i) {
            const int xx = x0 + i;
            if (xx < 0 || xx >= w) continue;
            const float wgt = wy * (i ? fx : 1.0f - fx);
            const float* p = img + (static_cast<size_t>(yy) * w + xx) * 3;
            acc[0] += wgt * p[0]; acc[1] += wgt * p[1]; acc[2] += wgt * p[2];
        }
    }
    out[0] = acc[0]; out[1] = acc[1]; out[2] = acc[2];
}

// OutputFragmentShader.glsl hueShift(): rotate around the grey axis.
void hue_shift(const float c[3], float shift, float out[3]) {
    const float k = 0.55735f;
    const float d = k * (c[0] + c[1] + c[2]);
    const float p[3] = {k * d, k * d, k * d};
    const float u[3] = {c[0] - p[0], c[1] - p[1], c[2] - p[2]};
    // cross(vec3(k), u)
    const float v[3] = {k * u[2] - k * u[1], k * u[0] - k * u[2], k * u[1] - k * u[0]};
    const float cs = std::cos(shift * 6.2832f);
    const float sn = std::sin(shift * 6.2832f);
    for (int i = 0; i < 3; ++i) out[i] = u[i] * cs + v[i] * sn + p[i];
}

inline void desaturate(float c[3], float factor) {
    const float gray = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    for (int i = 0; i < 3; ++i) c[i] = c[i] * (1.0f - factor) + gray * factor;
}

struct ByteWriter {
    std::vector<uint8_t> bytes;
    void U32(uint32_t v) {
        for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
    }
    void F32(float f) {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        U32(v);
    }
    void I32(int v) { U32(static_cast<uint32_t>(v)); }
};

struct ByteReader {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;
    bool ok = true;
    ByteReader(const void* d, size_t s) : data(static_cast<const uint8_t*>(d)), size(s) {}
    uint32_t U32() {
        if (!ok || size - pos < 4) {
            ok = false;
            return 0;
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(data[pos + i]) << (8 * i);
        pos += 4;
        return v;
    }
    float F32() {
        const uint32_t v = U32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    int I32() { return static_cast<int>(U32()); }
};

constexpr uint32_t kSettingsVersion = 1;

// Splits [0, n) into contiguous ranges run on up to 4 threads.
template <class F>
void parallel_rows(int n, F&& body) {
    static const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const int threads = static_cast<int>(std::min<unsigned>(4u, hw));
    if (threads <= 1 || n < 64) {
        body(0, n);
        return;
    }
    std::vector<std::thread> pool;
    const int chunk = (n + threads - 1) / threads;
    for (int t = 1; t < threads; ++t) {
        const int a = t * chunk, b = std::min(n, a + chunk);
        if (a < b) pool.emplace_back([&body, a, b] { body(a, b); });
    }
    body(0, std::min(n, chunk));
    for (auto& th : pool) th.join();
}

}  // namespace

// ---------------------------------------------------------------- Settings

void Settings::sanitize() {
    auto fix = [](float& v, float lo, float hi, float def) {
        if (!(v == v)) v = def;
        v = clampf(v, lo, hi);
    };
    fix(persistence, 0.0f, 6.0f, 0.5f);
    fix(intensity, 0.0f, 50.0f, 5.0f);
    fix(focus, 0.3f, 10.0f, 1.0f);
    fix(glow, 0.0f, 1.0f, 0.3f);
    fix(afterglow, 0.0f, 10.0f, 1.0f);
    fix(overexposure, 0.0f, 1.0f, 0.5f);
    fix(noise, 0.0f, 1.0f, 0.0f);
    fix(ambient, 0.0f, 5.0f, 0.0f);
    fix(deviceLight, 0.0f, 5.0f, 1.0f);
    fix(hue, 0.0f, 359.0f, 125.0f);
    fix(lineSaturation, 0.0f, 5.0f, 1.0f);
    fix(screenHue, 0.0f, 359.0f, 0.0f);
    fix(screenSaturation, 0.0f, 5.0f, 1.0f);
    fix(smoothing, 0.0f, 1.0f, 0.0f);
    fix(stereo, 0.0f, 1.0f, 0.0f);
    fix(xScale, -3.0f, 3.0f, 1.0f);
    fix(yScale, -3.0f, 3.0f, 1.0f);
    fix(xOffset, -1.0f, 1.0f, 0.0f);
    fix(yOffset, -1.0f, 1.0f, 0.0f);
    fix(sweepMs, 1.0f, 1000.0f, 10.0f);
    fix(triggerValue, -1.0f, 1.0f, 0.0f);
    triggerSource = clampi(triggerSource, 0, 1);
    triggerSlope = clampi(triggerSlope, 0, 1);
    mode = clampi(mode, kModeXY, kModeXYRGB);
    overlay = clampi(overlay, kOverlayEmpty, kOverlayVectorDisplay);
    resolution = clampi(resolution, 128, 1536);
}

std::vector<uint8_t> Settings::serialize() const {
    ByteWriter w;
    w.U32(kSettingsVersion);
    const float floats[] = {persistence, intensity, focus, glow, afterglow, overexposure,
                            noise, ambient, hue, lineSaturation, screenHue, screenSaturation,
                            xScale, yScale, xOffset, yOffset, sweepMs, triggerValue,
                            deviceLight, smoothing, stereo};  // new floats go at the end: older blobs lack them
    w.U32(static_cast<uint32_t>(sizeof(floats) / sizeof(floats[0])));
    for (float f : floats) w.F32(f);
    const int ints[] = {triggerSource, triggerSlope, mode, overlay, resolution,
                        sweep, upsample, flipH, flipV, goniometer, shutterSync,
                        swapChannels};
    w.U32(static_cast<uint32_t>(sizeof(ints) / sizeof(ints[0])));
    for (int i : ints) w.I32(i);
    return w.bytes;
}

bool Settings::deserialize(const void* data, size_t size, Settings& out) {
    ByteReader r(data, size);
    if (r.U32() != kSettingsVersion) return false;
    Settings s;
    float* floats[] = {&s.persistence, &s.intensity, &s.focus, &s.glow, &s.afterglow,
                       &s.overexposure, &s.noise, &s.ambient, &s.hue, &s.lineSaturation,
                       &s.screenHue, &s.screenSaturation, &s.xScale, &s.yScale, &s.xOffset,
                       &s.yOffset, &s.sweepMs, &s.triggerValue, &s.deviceLight, &s.smoothing, &s.stereo};
    const uint32_t nf = r.U32();
    if (nf > 64) return false;
    for (uint32_t i = 0; i < nf; ++i) {
        const float v = r.F32();
        if (i < sizeof(floats) / sizeof(floats[0])) *floats[i] = v;
    }
    // Older blobs have 11 ints; the ones they lack keep their defaults.
    int ints[12] = {s.triggerSource, s.triggerSlope, s.mode, s.overlay, s.resolution,
                    s.sweep, s.upsample, s.flipH, s.flipV, s.goniometer, s.shutterSync,
                    s.swapChannels};
    const uint32_t ni = r.U32();
    if (ni > 64) return false;
    for (uint32_t i = 0; i < ni; ++i) {
        const int v = r.I32();
        if (i < 12) ints[i] = v;
    }
    if (!r.ok) return false;
    s.triggerSource = ints[0];
    s.triggerSlope = ints[1];
    s.mode = ints[2];
    s.overlay = ints[3];
    s.resolution = ints[4];
    s.sweep = ints[5] != 0;
    s.upsample = ints[6] != 0;
    s.flipH = ints[7] != 0;
    s.flipV = ints[8] != 0;
    s.goniometer = ints[9] != 0;
    s.shutterSync = ints[10] != 0;
    s.swapChannels = ints[11] != 0;
    s.sanitize();
    out = s;
    return true;
}

// ------------------------------------------------------- LanczosUpsampler

LanczosUpsampler::LanczosUpsampler() {
    auto sinc = [](double x) {
        if (std::fabs(x) < 1e-9) return 1.0;
        const double px = 3.14159265358979323846 * x;
        return std::sin(px) / px;
    };
    for (int p = 0; p < kRatio; ++p) {
        double sum = 0.0;
        double tmp[2 * kLobes];
        for (int i = 0; i < 2 * kLobes; ++i) {
            const int k = i - (kLobes - 1);  // input n + k
            const double x = static_cast<double>(p) / kRatio - k;
            tmp[i] = std::fabs(x) < kLobes ? sinc(x) * sinc(x / kLobes) : 0.0;
            sum += tmp[i];
        }
        for (int i = 0; i < 2 * kLobes; ++i) m_kernel[p][i] = static_cast<float>(tmp[i] / sum);
    }
    reset();
}

void LanczosUpsampler::reset() {
    m_buf.assign(kLobes - 1, 0.0f);
    m_base = -(kLobes - 1);
    m_next = 0;
}

void LanczosUpsampler::process(const float* in, int n, std::vector<float>& out) {
    m_buf.insert(m_buf.end(), in, in + n);
    const long long total = m_base + static_cast<long long>(m_buf.size());
    out.reserve(out.size() + static_cast<size_t>(n) * kRatio);
    while (m_next + kLobes <= total - 1) {
        const float* src = m_buf.data() + (m_next - (kLobes - 1) - m_base);
        for (int p = 0; p < kRatio; ++p) {
            const float* k = m_kernel[p];
            float acc = 0.0f;
            for (int i = 0; i < 2 * kLobes; ++i) acc += k[i] * src[i];
            out.push_back(acc);
        }
        ++m_next;
    }
    const long long keepFrom = m_next - (kLobes - 1);
    const long long drop = keepFrom - m_base;
    if (drop > 0) {
        m_buf.erase(m_buf.begin(), m_buf.begin() + static_cast<size_t>(drop));
        m_base += drop;
    }
}

// ---------------------------------------------------------------- Renderer

Renderer::Renderer() {
    m_settings.sanitize();
    allocate();
}

void Renderer::set_settings(const Settings& s) {
    Settings next = s;
    next.sanitize();
    const bool reallocate = next.resolution != m_settings.resolution;
    const bool screenChanged = next.overlay != m_settings.overlay;
    m_settings = next;
    m_settingsDirty = true;
    if (reallocate || screenChanged) {
        // The realistic overlays use a square canvas, so the size may change too.
        allocate();
        rebuild_screen();
    }
}

void Renderer::set_device_images(int overlay, const uint8_t* screenRGB, int screenSize,
                                 const uint8_t* reflectionRGB, int reflectionSize) {
    if (overlay != kOverlayReal && overlay != kOverlayVectorDisplay) return;
    if (!screenRGB || !reflectionRGB || screenSize <= 0 || reflectionSize <= 0) return;
    DeviceImage& d = m_device[overlay == kOverlayReal ? 0 : 1];
    d.screen = screenRGB;
    d.screenSize = screenSize;
    d.reflection = reflectionRGB;
    d.reflectionSize = reflectionSize;
    if (m_settings.overlay == overlay) {
        allocate();
        m_screenOverlay = 0;
        rebuild_screen();
        m_forceOutput = true;
    }
}

int Renderer::effective_overlay() const {
    const int ov = m_settings.overlay;
    if (ov == kOverlayReal || ov == kOverlayVectorDisplay) {
        const DeviceImage& d = m_device[ov == kOverlayReal ? 0 : 1];
        return d.screen && d.reflection ? ov : kOverlaySmudgedGraticule;
    }
    return ov;
}

bool Renderer::realistic() const {
    const int ov = effective_overlay();
    return ov == kOverlayReal || ov == kOverlayVectorDisplay;
}

// Where the physical screen window sits (OsciVisualiserRenderer.h): the beam
// canvas is shrunk by `scale` and moved by `off` to land inside the picture.
void Renderer::device_transform(float& offX, float& offY, float& scale, float& fish) const {
    if (effective_overlay() == kOverlayVectorDisplay) {
        offX = 0.075f; offY = -0.045f; scale = 0.6f; fish = 0.5f;
    } else {
        offX = 0.02f; offY = -0.15f; scale = 0.6f; fish = 0.0f;
    }
}

void Renderer::set_smudge_texture(const uint8_t* gray, int width, int height) {
    if (!gray || width <= 0 || height <= 0) return;
    m_smudge.assign(gray, gray + static_cast<size_t>(width) * height);
    m_smudgeW = width;
    m_smudgeH = height;
    m_screenOverlay = 0;  // force rebuild
    rebuild_screen();
    m_forceOutput = true;
}

void Renderer::resize(int clientWidth, int clientHeight) {
    m_clientW = std::max(1, clientWidth);
    m_clientH = std::max(1, clientHeight);
    allocate();
}

void Renderer::allocate() {
    // Like sosci, the Real and Vector display pictures are square: the canvas
    // is then the largest square that fits the window (the panel letterboxes it).
    const int clientW = realistic() ? std::min(m_clientW, m_clientH) : m_clientW;
    const int clientH = realistic() ? std::min(m_clientW, m_clientH) : m_clientH;
    const int longSide = std::max(clientW, clientH);
    const float scale = std::min(1.0f, static_cast<float>(m_settings.resolution) / longSide);
    const int w = std::max(16, static_cast<int>(std::lround(clientW * scale)));
    const int h = std::max(16, static_cast<int>(std::lround(clientH * scale)));
    if (w == m_w && h == m_h && !m_line.empty()) return;

    m_w = w;
    m_h = h;
    m_u = 0.5f * static_cast<float>(std::min(w, h));
    m_line.assign(static_cast<size_t>(w) * h * 3, 0.0f);
    m_out.assign(static_cast<size_t>(w) * h, 0xFF000000u);

    const int tightLong = std::min(512, std::max(w, h));
    const float ts = static_cast<float>(tightLong) / std::max(w, h);
    m_tw = std::max(8, static_cast<int>(std::lround(w * ts)));
    m_th = std::max(8, static_cast<int>(std::lround(h * ts)));
    const int wideLong = clampi(std::max(w, h) / 4, 32, 128);
    const float ws = static_cast<float>(wideLong) / std::max(w, h);
    m_ww = std::max(8, static_cast<int>(std::lround(w * ws)));
    m_wh = std::max(8, static_cast<int>(std::lround(h * ws)));
    m_tight.assign(static_cast<size_t>(m_tw) * m_th * 3, 0.0f);
    m_tightTmp = m_tight;
    m_wide.assign(static_cast<size_t>(m_ww) * m_wh * 3, 0.0f);
    m_wideTmp = m_wide;
    m_screenGlow.clear();

    m_screenOverlay = 0;
    rebuild_screen();
    m_energy = 0.0f;
    m_forceOutput = true;
}

// Graticule lines are all axis aligned, so they are filled as rectangles.
void Renderer::build_graticule(std::vector<uint8_t>& mask) {
    mask.assign(static_cast<size_t>(m_w) * m_h, 0);
    const int shortSide = std::min(m_w, m_h);
    const float virtualScale = shortSide / 512.0f;
    const float cell = 45.0f * virtualScale;
    const float aspect = static_cast<float>(m_w) / m_h;

    auto roundUpEven = [](int v) { return v + (v % 2); };
    auto fit = [&](int divisions, int dimension) {
        divisions = roundUpEven(std::max(10, divisions));
        while (divisions > 10 && divisions * cell > dimension) divisions -= 2;
        return divisions;
    };
    int xDiv = 10, yDiv = 10;
    if (aspect >= 1.0f) {
        xDiv = fit(static_cast<int>(std::ceil(10 * aspect)), m_w);
    } else {
        yDiv = fit(static_cast<int>(std::ceil(10 / aspect)), m_h);
    }
    const float x0 = (m_w - xDiv * cell) * 0.5f;
    const float y0 = (m_h - yDiv * cell) * 0.5f;
    const float lineW = std::max(1.0f, 4.0f * shortSide / 2048.0f);
    const float tickScale = cell / 45.0f;
    const float shortTick = 1.5f * tickScale;
    const float centreTick = 4.5f * tickScale;
    const float quarterTick = 2.0f * tickScale;
    const int minor = 5;

    auto fillRect = [&](float ax, float ay, float bx, float by) {
        int ix0 = static_cast<int>(std::floor(std::min(ax, bx) + 0.5f));
        int ix1 = static_cast<int>(std::floor(std::max(ax, bx) + 0.5f));
        int iy0 = static_cast<int>(std::floor(std::min(ay, by) + 0.5f));
        int iy1 = static_cast<int>(std::floor(std::max(ay, by) + 0.5f));
        ix0 = clampi(ix0, 0, m_w - 1);
        ix1 = clampi(ix1, 0, m_w);
        iy0 = clampi(iy0, 0, m_h - 1);
        iy1 = clampi(iy1, 0, m_h);
        for (int y = iy0; y < iy1; ++y)
            for (int x = ix0; x < ix1; ++x) mask[static_cast<size_t>(y) * m_w + x] = 1;
    };
    const float half = lineW * 0.5f;
    auto hline = [&](float x1, float x2, float y) { fillRect(x1, y - half, x2, y + half); };
    auto vline = [&](float x, float y1, float y2) { fillRect(x - half, y1, x + half, y2); };

    const float xMax = x0 + cell * xDiv;
    const float yMax = y0 + cell * yDiv;
    for (int i = 0; i <= yDiv; ++i) hline(x0, xMax, y0 + cell * i);
    for (int i = 0; i <= xDiv; ++i) vline(x0 + cell * i, y0, yMax);
    for (int i = 1; i < yDiv; ++i) {
        const float y = y0 + cell * i;
        const float t = (i == yDiv / 2) ? centreTick : shortTick;
        for (int j = 0; j <= xDiv * minor; ++j) {
            const float tx = x0 + cell * j / minor;
            vline(tx, y - t, y + t);
        }
    }
    for (int i = 1; i < xDiv; ++i) {
        const float x = x0 + cell * i;
        const float t = (i == xDiv / 2) ? centreTick : shortTick;
        for (int j = 0; j <= yDiv * minor; ++j) {
            const float ty = y0 + cell * j / minor;
            hline(x - t, x + t, ty);
        }
    }
    const float q1 = y0 + cell * yDiv * 0.25f;
    const float q2 = y0 + cell * yDiv * 0.75f;
    for (int j = 0; j <= xDiv * minor; ++j) {
        if (j % minor != 0) {
            const float x = x0 + cell * j / minor;
            hline(x - quarterTick, x + quarterTick, q1);
            hline(x - quarterTick, x + quarterTick, q2);
        }
    }
}

void Renderer::rebuild_screen() {
    const int overlay = effective_overlay();
    if (m_screenOverlay == overlay && m_screenW == m_w && m_screenH == m_h &&
        !m_screenR.empty()) {
        return;
    }
    m_screenOverlay = overlay;
    m_screenW = m_w;
    m_screenH = m_h;
    const size_t count = static_cast<size_t>(m_w) * m_h;
    m_screenB.clear();
    m_reflection.clear();
    m_lumaMap.clear();

    if (realistic()) {
        const DeviceImage& dev = m_device[effective_overlay() == kOverlayReal ? 0 : 1];
        // Fit an 8-bit RGB picture to the canvas (area average down, bilinear up).
        auto fit = [&](const uint8_t* src, int n, std::vector<float>& dst) {
            std::vector<float> f(static_cast<size_t>(n) * n * 3);
            for (size_t i = 0; i < f.size(); ++i) f[i] = src[i] * (1.0f / 255.0f);
            if (m_w <= n && m_h <= n) {
                resize_area(f, n, n, dst, m_w, m_h);
            } else {
                dst.assign(count * 3, 0.0f);
                for (int y = 0; y < m_h; ++y) {
                    for (int x = 0; x < m_w; ++x) {
                        float px[3];
                        const float tx = (x + 0.5f) / m_w * n - 0.5f, ty = (y + 0.5f) / m_h * n - 0.5f;
                        bilinear_border(f.data(), n, n, clampf(tx, 0.0f, n - 1.0f), clampf(ty, 0.0f, n - 1.0f), px);
                        float* o = &dst[(static_cast<size_t>(y) * m_w + x) * 3];
                        o[0] = px[0]; o[1] = px[1]; o[2] = px[2];
                    }
                }
            }
        };
        std::vector<float> screen, refl;
        fit(dev.screen, dev.screenSize, screen);
        fit(dev.reflection, dev.reflectionSize, refl);
        m_screenR.resize(count);
        m_screenG.resize(count);
        m_screenB.resize(count);
        for (size_t i = 0; i < count; ++i) {
            m_screenR[i] = screen[i * 3];
            m_screenG[i] = screen[i * 3 + 1];
            m_screenB[i] = screen[i * 3 + 2];
        }
        m_reflection = std::move(refl);
        m_grid.assign(count, 0);

        // The beam shader (LineFragmentShader) multiplies the beam by the screen
        // luma found where this canvas pixel ends up on the device: fisheye
        // first, then the screen window transform.
        float offX, offY, sc, fish;
        device_transform(offX, offY, sc, fish);
        m_lumaMap.resize(count);
        for (int y = 0; y < m_h; ++y) {
            for (int x = 0; x < m_w; ++x) {
                float dx = (x + 0.5f) / m_w - 0.5f;
                float dy = (1.0f - (y + 0.5f) / m_h) - 0.5f;
                const float k = 1.0f - fish * (dx * dx + dy * dy);
                dx *= k;
                dy *= k;
                const float u = (dx - offX) * sc + 0.5f;
                const float v = (dy - offY) * sc + 0.5f;
                // Screen picture is top-down; v is bottom-up.
                const float tx = u * m_w - 0.5f, ty = (1.0f - v) * m_h - 0.5f;
                const float fx0 = std::floor(tx), fy0 = std::floor(ty);
                const int x0 = static_cast<int>(fx0), y0 = static_cast<int>(fy0);
                const float fx = tx - fx0, fy = ty - fy0;
                float acc = 0.0f;  // zero border
                for (int j = 0; j < 2; ++j) {
                    const int yy = y0 + j;
                    if (yy < 0 || yy >= m_h) continue;
                    for (int i = 0; i < 2; ++i) {
                        const int xx = x0 + i;
                        if (xx < 0 || xx >= m_w) continue;
                        acc += (j ? fy : 1.0f - fy) * (i ? fx : 1.0f - fx) *
                               m_screenG[static_cast<size_t>(yy) * m_w + xx];
                    }
                }
                m_lumaMap[static_cast<size_t>(y) * m_w + x] = acc;
            }
        }
        return;
    }
    const float baseGrey = 136.0f / 255.0f;  // sosci's empty.jpg is a flat 136/255
    m_screenR.assign(count, baseGrey);
    m_screenG.assign(count, baseGrey);
    m_grid.assign(count, 0);

    const bool smudged = overlay == kOverlaySmudged || overlay == kOverlaySmudgedGraticule;
    const bool graticule = overlay == kOverlayGraticule || overlay == kOverlaySmudgedGraticule;

    if (smudged) {
        if (m_smudge.empty()) {
            // Fallback when the real texture is unavailable: smooth value noise.
            const int n = 64;
            std::vector<float> grid(static_cast<size_t>(n) * n);
            uint32_t seed = 0x504d5343u;
            for (auto& g : grid) {
                seed = seed * 1664525u + 1013904223u;
                g = 0.42f + 0.22f * static_cast<float>(seed >> 8) / 16777216.0f;
            }
            m_smudge.resize(256 * 256);
            for (int y = 0; y < 256; ++y) {
                for (int x = 0; x < 256; ++x) {
                    const float gx = x * (n - 1) / 255.0f, gy = y * (n - 1) / 255.0f;
                    const int ix = std::min(n - 2, static_cast<int>(gx));
                    const int iy = std::min(n - 2, static_cast<int>(gy));
                    const float fx = gx - ix, fy = gy - iy;
                    auto at = [&](int xx, int yy) { return grid[static_cast<size_t>(yy) * n + xx]; };
                    const float v = (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) +
                                    (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy;
                    m_smudge[static_cast<size_t>(y) * 256 + x] = static_cast<uint8_t>(clampf(v, 0, 1) * 255.0f + 0.5f);
                }
            }
            m_smudgeW = m_smudgeH = 256;
        }
        // drawImageCropToFill: the square texture fills the canvas.
        const float aspect = static_cast<float>(m_w) / m_h;
        const float cropU = aspect > 1.0f ? 1.0f : aspect;
        const float cropV = aspect > 1.0f ? 1.0f / aspect : 1.0f;
        for (int y = 0; y < m_h; ++y) {
            const float v = 0.5f + ((y + 0.5f) / m_h - 0.5f) * cropV;
            const float ty = v * m_smudgeH - 0.5f;
            const int y0 = clampi(static_cast<int>(std::floor(ty)), 0, m_smudgeH - 1);
            const int y1 = std::min(y0 + 1, m_smudgeH - 1);
            const float fy = clampf(ty - y0, 0.0f, 1.0f);
            for (int x = 0; x < m_w; ++x) {
                const float uu = 0.5f + ((x + 0.5f) / m_w - 0.5f) * cropU;
                const float tx = uu * m_smudgeW - 0.5f;
                const int x0 = clampi(static_cast<int>(std::floor(tx)), 0, m_smudgeW - 1);
                const int x1 = std::min(x0 + 1, m_smudgeW - 1);
                const float fx = clampf(tx - x0, 0.0f, 1.0f);
                auto at = [&](int xx, int yy) {
                    return m_smudge[static_cast<size_t>(yy) * m_smudgeW + xx] * (1.0f / 255.0f);
                };
                const float val = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) +
                                  (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                const size_t idx = static_cast<size_t>(y) * m_w + x;
                m_screenR[idx] = val;
                m_screenG[idx] = val;
            }
        }
    }

    if (graticule) {
        build_graticule(m_grid);
        for (size_t i = 0; i < count; ++i) {
            if (m_grid[i]) m_screenR[i] = 0.01f;  // red channel only, as in createScreenTexture()
        }
    }
}

// ------------------------------------------------------------- sample prep

void Renderer::prepare_samples(const float* const* ch, int nch, int n, double sr) {
    PROF(2);
    const Settings& s = m_settings;
    for (int c = 0; c < 6; ++c) m_in[c].assign(static_cast<size_t>(n), 0.0f);
    float* X = m_in[0].data();
    float* Y = m_in[1].data();
    float* Z = m_in[2].data();
    float* R = m_in[3].data();
    float* G = m_in[4].data();
    float* B = m_in[5].data();

    // Smoothing and Stereo come first in sosci's effect chain, before scale, offset and
    // flips (SmoothEffect, StereoEffect in osci_render_core).
    if (sr != m_effectRate) {
        m_effectRate = sr;
        m_stereoBuf.assign(static_cast<size_t>(std::max(0.0, 0.1 * sr)), 0.0f);
        m_stereoHead = 0;
    }
    float smoothWeight = 0.0f;
    if (s.smoothing > 0.0f) {
        float w = std::max(s.smoothing, 0.00001f) * 0.95f;
        const float strength = 10.0f;
        w = std::log(strength * w + 1.0f) / std::log(strength + 1.0f);
        smoothWeight = std::pow(w, 48000.0f / static_cast<float>(std::max(sr, 1.0)));
    }
    const int stereoSize = static_cast<int>(m_stereoBuf.size());
    const int stereoOffset = static_cast<int>(
        clampf(s.stereo / 10.0f, 0.0f, 1.0f) * static_cast<float>(stereoSize));

    for (int i = 0; i < n; ++i) {
        float x = (nch > 0 && ch[0]) ? sanitise_sample(ch[0][i]) : 0.0f;
        float y = (nch > 1 && ch[1]) ? sanitise_sample(ch[1][i]) : x;
        if (s.swapChannels) std::swap(x, y);
        float z = (nch > 2 && ch[2]) ? sanitise_sample(ch[2][i]) : 1.0f;
        {
            float in[3] = {x, y, z};
            if (!m_smoothInit || smoothWeight <= 0.0f) {
                for (int k = 0; k < 3; ++k) m_smooth[k] = in[k];
                m_smoothInit = true;
            } else {
                for (int k = 0; k < 3; ++k) {
                    m_smooth[k] = smoothWeight * m_smooth[k] + (1.0f - smoothWeight) * in[k];
                }
            }
            x = m_smooth[0];
            y = m_smooth[1];
            z = m_smooth[2];
        }
        if (stereoSize > 0) {
            if (++m_stereoHead >= stereoSize) m_stereoHead = 0;
            m_stereoBuf[static_cast<size_t>(m_stereoHead)] = y;
            int readHead = m_stereoHead - stereoOffset;
            if (readHead < 0) readHead += stereoSize;
            y = m_stereoBuf[static_cast<size_t>(readHead)];
        }
        Z[i] = z;
        R[i] = (nch > 3 && ch[3]) ? sanitise_sample(ch[3][i]) : -1.0f;
        G[i] = (nch > 4 && ch[4]) ? sanitise_sample(ch[4][i]) : -1.0f;
        B[i] = (nch > 5 && ch[5]) ? sanitise_sample(ch[5][i]) : -1.0f;
        x = x * s.xScale + s.xOffset;
        y = y * s.yScale + s.yOffset;
        if (s.flipH) x = -x;
        if (s.flipV) y = -y;
        X[i] = x;
        Y[i] = y;
    }

    const bool wantZ = s.mode == kModeXYZ;
    const bool wantRGB = s.mode == kModeXYRGB;
    std::vector<float> xs, ys, zs, rs, gs, bs;
    xs.resize(static_cast<size_t>(n));
    ys.resize(static_cast<size_t>(n));

    if (s.sweep) {
        const float aspect = static_cast<float>(m_w) / m_h;
        const float worldToClipX = aspect >= 1.0f ? 1.0f / aspect : 1.0f;
        const double startPoint = 1.135 / worldToClipX;
        const double sweepSeconds = std::max(1e-3, static_cast<double>(s.sweepMs) / 1000.0);
        const double increment = 1.0 / (sr * sweepSeconds);
        const float* trig = s.triggerSource == 0 ? X : Y;
        const bool rising = s.triggerSlope == 0;
        const double triggerValue = s.triggerValue;
        bool havePrev = false;
        float prev = 0.0f;
        for (int i = 0; i < n; ++i) {
            const long long position = m_sampleCount - m_lastTrigger;
            const float sweep = static_cast<float>(position * increment * 2.0 * startPoint - startPoint);
            const float cur = trig[i];
            const bool crossed = havePrev && (rising ? (prev < triggerValue && cur >= triggerValue)
                                                      : (prev > triggerValue && cur <= triggerValue));
            if (sweep > startPoint && crossed) m_lastTrigger = m_sampleCount;
            prev = cur;
            havePrev = true;
            xs[static_cast<size_t>(i)] = sweep;
            ys[static_cast<size_t>(i)] = X[i];
            ++m_sampleCount;
        }
        if (wantZ) zs.assign(static_cast<size_t>(n), 1.0f);
    } else {
        if (s.goniometer) {
            const float xScale = -1.0f / std::sqrt(2.0f);
            const float yScale = 1.0f / std::sqrt(2.0f);
            const float a = -kPi / 4.0f;
            const float ca = std::cos(a), sa = std::sin(a);
            for (int i = 0; i < n; ++i) {
                const float sx = X[i] * xScale;
                const float sy = Y[i] * yScale;
                xs[static_cast<size_t>(i)] = sx * ca - sy * sa;
                ys[static_cast<size_t>(i)] = sx * sa + sy * ca;
            }
        } else {
            std::copy(X, X + n, xs.begin());
            std::copy(Y, Y + n, ys.begin());
        }
        if (wantZ) zs.assign(Z, Z + n);
    }
    if (wantRGB) {
        rs.assign(R, R + n);
        gs.assign(G, G + n);
        bs.assign(B, B + n);
    }

    if (s.upsample) {
        if (!m_upOn || m_upRate != sr || m_upMode != s.mode || m_upSweep != s.sweep) {
            for (auto& u : m_up) u.reset();
            m_upOn = true;
            m_upRate = sr;
            m_upMode = s.mode;
            m_upSweep = s.sweep;
        }
        m_xs.clear(); m_ys.clear(); m_zs.clear(); m_rs.clear(); m_gs.clear(); m_bs.clear();
        m_up[1].process(ys.data(), n, m_ys);
        if (!s.sweep) m_up[0].process(xs.data(), n, m_xs);
        if (wantZ) m_up[2].process(zs.data(), n, m_zs);
        if (wantRGB) {
            m_up[3].process(rs.data(), n, m_rs);
            m_up[4].process(gs.data(), n, m_gs);
            m_up[5].process(bs.data(), n, m_bs);
        }
        if (s.sweep) {
            // Keep sweep resets sharp rather than filtering across them.
            const int ratio = LanczosUpsampler::kRatio;
            m_xs.resize(m_ys.size());
            for (size_t i = 0; i < m_xs.size(); ++i) {
                const int index = std::min(static_cast<int>(i) / ratio, n - 1);
                if (index < n - 1) {
                    const float a = xs[static_cast<size_t>(index)];
                    const float b = xs[static_cast<size_t>(index) + 1];
                    m_xs[i] = b > a ? a + static_cast<float>(i % ratio) * (b - a) / ratio : a;
                } else {
                    m_xs[i] = xs[static_cast<size_t>(index)];
                }
            }
        }
    } else {
        m_upOn = false;
        m_xs.swap(xs);
        m_ys.swap(ys);
        m_zs.swap(zs);
        m_rs.swap(rs);
        m_gs.swap(gs);
        m_bs.swap(bs);
    }
}

// -------------------------------------------------------------------- fade

// AfterglowFragmentShader.glsl, with the black-quad blend dst *= (1 - fade).
void Renderer::fade(double /*dt*/) {
    PROF(0);
    const float fadeAmount = m_fade;
    const float adj = m_settings.afterglow * 1.5f;
    const float minFade = 0.1f * (1.0f - clampf(adj / 10.0f, 0.0f, 1.0f));
    float* p = m_line.data();
    const size_t count = static_cast<size_t>(m_w) * m_h;
    for (size_t i = 0; i < count; ++i, p += 3) {
        const float lum = std::max(p[0], std::max(p[1], p[2]));
        if (lum <= 0.0f) continue;
        if (lum < kDenormalFloor) {
            p[0] = p[1] = p[2] = 0.0f;
            continue;
        }
        const float x = adj > 1e-6f ? std::min(lum / adj, 10.0f) : 10.0f;
        float f = fadeAmount * ((1.0f - minFade) * fast_tanh(x) + minFade);
        f = clampf(f, 0.0f, fadeAmount);
        const float keep = 1.0f - f;
        p[0] *= keep;
        p[1] *= keep;
        p[2] *= keep;
    }
}

// ------------------------------------------------------------------- beam

void Renderer::rasterize(float sx, float sy, float ex, float ey, float wS, float wE,
                         const float* cS, const float* cE, bool vertexColour) {
    const float dx = ex - sx, dy = ey - sy;
    const float len = std::sqrt(dx * dx + dy * dy);
    const bool dot = len < 1e-3f;
    float ux = 1.0f, uy = 0.0f;
    if (!dot) {
        ux = dx / len;
        uy = dy / len;
    }
    const float ext = m_ext;
    const float sigma = m_sigmaE;
    const float invS = 1.0f / (1.41421356f * sigma);
    const float inv2s2 = 1.0f / (2.0f * sigma * sigma);
    const float invLen2 = dot ? 0.0f : m_u / (2.0f * len);
    const float dotNorm = m_u / (2.5066283f * sigma);
    const float corr = m_corr;

    // Bounding box of the quad.
    const float nx = -uy, ny = ux;
    const float ax = sx - ext * ux, ay = sy - ext * uy;
    const float bx = ex + ext * ux, by = ey + ext * uy;
    const float ys[4] = {ay + ext * ny, ay - ext * ny, by + ext * ny, by - ext * ny};
    const float xs[4] = {ax + ext * nx, ax - ext * nx, bx + ext * nx, bx - ext * nx};
    float minY = ys[0], maxY = ys[0], minX = xs[0], maxX = xs[0];
    for (int i = 1; i < 4; ++i) {
        minY = std::min(minY, ys[i]);
        maxY = std::max(maxY, ys[i]);
        minX = std::min(minX, xs[i]);
        maxX = std::max(maxX, xs[i]);
    }
    if (maxX < 0.0f || minX > static_cast<float>(m_w) || maxY < 0.0f || minY > static_cast<float>(m_h)) {
        return;
    }
    const int yStart = std::max(0, static_cast<int>(std::ceil(minY - 0.5f)));
    const int yEnd = std::min(m_h - 1, static_cast<int>(std::floor(maxY - 0.5f)));

    const float span = len + 2.0f * ext;
    for (int y = yStart; y <= yEnd; ++y) {
        const float py = y + 0.5f;
        const float ry0 = py - sy;
        const float ty = ry0 * uy;      // t = rx*ux + ty
        const float dyv = ry0 * ux;     // d = -rx*uy + dyv
        float lo = -1e30f, hi = 1e30f;
        // t in [-ext, len+ext]
        if (std::fabs(ux) > 1e-6f) {
            float a = (-ext - ty) / ux, b = (len + ext - ty) / ux;
            if (a > b) std::swap(a, b);
            lo = std::max(lo, a);
            hi = std::min(hi, b);
        } else if (ty < -ext || ty > len + ext) {
            continue;
        }
        // d in [-ext, ext]
        if (std::fabs(uy) > 1e-6f) {
            float a = (dyv - ext) / uy, b = (dyv + ext) / uy;
            if (a > b) std::swap(a, b);
            lo = std::max(lo, a);
            hi = std::min(hi, b);
        } else if (std::fabs(dyv) > ext) {
            continue;
        }
        if (lo > hi) continue;
        const int xStart = std::max(0, static_cast<int>(std::ceil(sx + lo - 0.5f)));
        const int xEnd = std::min(m_w - 1, static_cast<int>(std::floor(sx + hi - 0.5f)));
        float* row = m_line.data() + (static_cast<size_t>(y) * m_w) * 3;
        const float* luma = (m_lumaMap.empty() ? m_screenG.data() : m_lumaMap.data()) + static_cast<size_t>(y) * m_w;
        if (dot) {
            for (int x = xStart; x <= xEnd; ++x) {
                const float rx = x + 0.5f - sx;
                const float B = dotNorm * std::exp(-(rx * rx + ry0 * ry0) * inv2s2);
                const float k = B * corr * wS * clampf(luma[x], 0.1f, 1.0f);
                float* px = row + static_cast<size_t>(x) * 3;
                px[0] += k * m_lineColour[0];
                px[1] += k * m_lineColour[1];
                px[2] += k * m_lineColour[2];
            }
            continue;
        }
        // The cross-section exp(-d^2 / 2 sigma^2) is a Gaussian in x along the
        // scanline (d is linear in x), so step it with two multiplies instead of
        // calling exp for every pixel.
        const float dd = -uy;                       // d += dd per pixel
        const float rx0 = xStart + 0.5f - sx;
        float d = -rx0 * uy + dyv;
        float g = std::exp(-d * d * inv2s2);
        float stepR = std::exp(-(2.0f * d * dd + dd * dd) * inv2s2);
        const float stepQ = std::exp(-2.0f * dd * dd * inv2s2);
        float t = rx0 * ux + ty;
        for (int x = xStart; x <= xEnd; ++x) {
            if (t >= -ext && t <= len + ext && std::fabs(d) <= ext) {
                const float a = t * invS;
                const float b = (len - t) * invS;
                // erf is 1 (to 1e-5) beyond 3 sigma from either end.
                const float ea = a > 3.0f ? 1.0f : erf_approx(a);
                const float eb = b > 3.0f ? 1.0f : erf_approx(b);
                const float B = (ea + eb) * g * invLen2;
                const float sPos = (t + ext) / span;
                const float w = wS + (wE - wS) * sPos;
                const float k = B * corr * w * clampf(luma[x], 0.1f, 1.0f);
                float* px = row + static_cast<size_t>(x) * 3;
                if (vertexColour) {
                    const float sc = clampf(sPos, 0.0f, 1.0f);
                    px[0] += k * (cS[0] + (cE[0] - cS[0]) * sc);
                    px[1] += k * (cS[1] + (cE[1] - cS[1]) * sc);
                    px[2] += k * (cS[2] + (cE[2] - cS[2]) * sc);
                } else {
                    px[0] += k * m_lineColour[0];
                    px[1] += k * m_lineColour[1];
                    px[2] += k * m_lineColour[2];
                }
            }
            g *= stepR;
            stepR *= stepQ;
            d += dd;
            t += ux;
        }
    }
}

void Renderer::draw_lines(double sampleRate) {
    PROF(1);
    const Settings& s = m_settings;
    const size_t N = m_ys.size();
    if (N < 2 || m_xs.size() < N) return;
    const bool wantZ = s.mode == kModeXYZ && m_zs.size() >= N;
    const bool wantRGB = s.mode == kModeXYRGB && m_rs.size() >= N && m_gs.size() >= N && m_bs.size() >= N;

    const float sizeCanvas = 0.8f * s.focus / 100.0f;
    m_sizePx = sizeCanvas * m_u;
    const float sigmaPx = m_sizePx / 5.0f;
    // Prefilter by the pixel footprint (box filter variance 1/12 px^2) so a
    // sub-pixel beam does not shimmer; the energy is kept constant via m_corr.
    m_sigmaE = std::sqrt(sigmaPx * sigmaPx + 1.0f / 12.0f);
    m_corr = sigmaPx / m_sigmaE;
    m_ext = std::max(m_sizePx, 5.0f * m_sigmaE);

    float intensity = (s.intensity / 100.0f) * static_cast<float>(41000.0 / sampleRate);
    if (!s.upsample) intensity *= 6.0f * 1.5f;
    const float w0 = 0.015f * intensity / sizeCanvas;

    const int nEdges = static_cast<int>(N) - 1;
    const float avgScale = std::floor(nEdges / 4.0f + 0.5f) / nEdges;
    const float cx = 0.5f * m_w, cy = 0.5f * m_h;
    const float k = kSignalGain * m_u;

    auto vertexBrightness = [&](size_t i) {
        if (wantZ) return clampf(m_zs[i], 0.0f, 1.0f);
        if (wantRGB && !(m_rs[i] < 0.0f)) {
            return clampf(std::max(m_rs[i], std::max(m_gs[i], m_bs[i])), 0.0f, 1.0f);
        }
        return 1.0f;
    };
    auto fadeFactor = [&](float scale) { return (1.0f - m_fade) + m_fade * scale; };

    auto px = [&](size_t i) { return cx + m_xs[i] * k; };
    auto py = [&](size_t i) { return cy - m_ys[i] * k; };
    auto hasColour = [&](size_t i) { return wantRGB && !(m_rs[i] < 0.0f); };
    auto edgeWeights = [&](size_t i, float& wS, float& wE) {
        const float sScale = s.shutterSync ? avgScale : static_cast<float>(i) / nEdges;
        const float eScale = s.shutterSync ? avgScale : static_cast<float>(i + 1) / nEdges;
        wS = vertexBrightness(i) * w0 * fadeFactor(sScale);
        wE = vertexBrightness(i + 1) * w0 * fadeFactor(eScale);
    };
    // Vertices that may share one merged segment: same brightness and colour.
    auto compatible = [&](size_t a, size_t c) {
        if (wantZ && std::fabs(m_zs[a] - m_zs[c]) > 0.1f) return false;
        if (wantRGB) {
            if (hasColour(a) != hasColour(c)) return false;
            if (hasColour(a) && (std::fabs(m_rs[a] - m_rs[c]) > 0.1f ||
                                 std::fabs(m_gs[a] - m_gs[c]) > 0.1f ||
                                 std::fabs(m_bs[a] - m_bs[c]) > 0.1f)) return false;
        }
        return true;
    };

    // A wide beam costs (segment length + 2 * extent) * 2 * extent pixels per
    // segment, while the samples are only a pixel or two apart. Merging
    // near-collinear neighbours into chords of about 2.5 sigma keeps the picture
    // (a segment's energy depends on its weight only, the 1/length cancels) and
    // makes high Focus cheap. Narrow beams are not merged at all.
    const float minChord = 2.5f * m_sigmaE;

    float cS[3], cE[3];
    size_t a = 0;
    while (a + 1 < N) {
        size_t b = a + 1;
        float wS, wE;
        edgeWeights(a, wS, wE);
        float wsum = 0.5f * (wS + wE);
        float path = std::hypot(px(b) - px(a), py(b) - py(a));
        while (b + 1 < N && std::hypot(px(b) - px(a), py(b) - py(a)) < minChord &&
               compatible(a, b + 1)) {
            const float newPath = path + std::hypot(px(b + 1) - px(b), py(b + 1) - py(b));
            const float newChord = std::hypot(px(b + 1) - px(a), py(b + 1) - py(a));
            if (newPath > 1.03f * newChord + 0.25f) break;
            float eS, eE;
            edgeWeights(b, eS, eE);
            wsum += 0.5f * (eS + eE);
            wE = eE;
            path = newPath;
            ++b;
        }
        if (b > a + 1) {
            const float ends = 0.5f * (wS + wE);
            const float gain = ends > 1e-20f ? wsum / ends : 0.0f;
            wS *= gain;
            wE *= gain;
        }
        bool vc = false;
        if (hasColour(a) && hasColour(b)) {
            vc = true;
            cS[0] = clampf(m_rs[a], 0, 1); cS[1] = clampf(m_gs[a], 0, 1); cS[2] = clampf(m_bs[a], 0, 1);
            cE[0] = clampf(m_rs[b], 0, 1); cE[1] = clampf(m_gs[b], 0, 1); cE[2] = clampf(m_bs[b], 0, 1);
        }
        rasterize(px(a), py(a), px(b), py(b), wS, wE, cS, cE, vc);
        a = b;
    }
}

// ------------------------------------------------------------ post process

void Renderer::resize_area(const std::vector<float>& src, int sw, int sh,
                           std::vector<float>& dst, int dw, int dh) {
    if (sw == dw && sh == dh) {
        dst = src;
        return;
    }
    std::vector<float> tmp(static_cast<size_t>(dw) * sh * 3, 0.0f);
    const double fx = static_cast<double>(sw) / dw;
    for (int x = 0; x < dw; ++x) {
        const double a = x * fx, b = (x + 1) * fx;
        const int i0 = static_cast<int>(std::floor(a));
        const int i1 = std::min(sw - 1, static_cast<int>(std::ceil(b)) - 1);
        for (int y = 0; y < sh; ++y) {
            double acc[3] = {0, 0, 0};
            for (int i = i0; i <= i1; ++i) {
                const double wgt = std::min<double>(i + 1, b) - std::max<double>(i, a);
                const float* p = &src[(static_cast<size_t>(y) * sw + i) * 3];
                acc[0] += wgt * p[0]; acc[1] += wgt * p[1]; acc[2] += wgt * p[2];
            }
            float* o = &tmp[(static_cast<size_t>(y) * dw + x) * 3];
            o[0] = static_cast<float>(acc[0] / fx);
            o[1] = static_cast<float>(acc[1] / fx);
            o[2] = static_cast<float>(acc[2] / fx);
        }
    }
    dst.assign(static_cast<size_t>(dw) * dh * 3, 0.0f);
    const double fy = static_cast<double>(sh) / dh;
    for (int y = 0; y < dh; ++y) {
        const double a = y * fy, b = (y + 1) * fy;
        const int j0 = static_cast<int>(std::floor(a));
        const int j1 = std::min(sh - 1, static_cast<int>(std::ceil(b)) - 1);
        for (int x = 0; x < dw; ++x) {
            double acc[3] = {0, 0, 0};
            for (int j = j0; j <= j1; ++j) {
                const double wgt = std::min<double>(j + 1, b) - std::max<double>(j, a);
                const float* p = &tmp[(static_cast<size_t>(j) * dw + x) * 3];
                acc[0] += wgt * p[0]; acc[1] += wgt * p[1]; acc[2] += wgt * p[2];
            }
            float* o = &dst[(static_cast<size_t>(y) * dw + x) * 3];
            o[0] = static_cast<float>(acc[0] / fy);
            o[1] = static_cast<float>(acc[1] / fy);
            o[2] = static_cast<float>(acc[2] / fy);
        }
    }
}

// Separable Gaussian, zero padded like the GL_CLAMP_TO_BORDER textures.
// Both passes accumulate whole shifted rows so the compiler can vectorise.
void Renderer::gaussian_blur(std::vector<float>& img, std::vector<float>& tmp, int w, int h,
                             float sigma, int radius) {
    std::vector<float> k(static_cast<size_t>(radius) * 2 + 1);
    float sum = 0.0f;
    for (int i = -radius; i <= radius; ++i) {
        const float v = std::exp(-(i * i) / (2.0f * sigma * sigma));
        k[static_cast<size_t>(i + radius)] = v;
        sum += v;
    }
    for (auto& v : k) v /= sum;
    tmp.assign(img.size(), 0.0f);
    const int rowLen = w * 3;
    // Horizontal: tmp[row][j] = sum_i k[i] * img[row][j + 3*i]
    parallel_rows(h, [&](int ya, int yb) {
      for (int y = ya; y < yb; ++y) {
        const float* src = &img[static_cast<size_t>(y) * rowLen];
        float* dst = &tmp[static_cast<size_t>(y) * rowLen];
        for (int i = -radius; i <= radius; ++i) {
            const float wgt = k[static_cast<size_t>(i + radius)];
            const int shift = i * 3;
            const int j0 = std::max(0, -shift), j1 = std::min(rowLen, rowLen - shift);
            for (int j = j0; j < j1; ++j) dst[j] += wgt * src[j + shift];
        }
      }
    });
    // Vertical: img[y] = sum_i k[i] * tmp[y + i]
    std::fill(img.begin(), img.end(), 0.0f);
    parallel_rows(h, [&](int ya, int yb) {
      for (int y = ya; y < yb; ++y) {
        float* dst = &img[static_cast<size_t>(y) * rowLen];
        const int lo = std::max(-radius, -y), hi = std::min(radius, h - 1 - y);
        for (int i = lo; i <= hi; ++i) {
            const float wgt = k[static_cast<size_t>(i + radius)];
            const float* src = &tmp[static_cast<size_t>(y + i) * rowLen];
            for (int j = 0; j < rowLen; ++j) dst[j] += wgt * src[j];
        }
      }
    });
}

void Renderer::finish() {
    const Settings& s = m_settings;
    const size_t count = static_cast<size_t>(m_w) * m_h;

    double energy = 0.0;
    for (size_t i = 0; i < count * 3; ++i) energy += m_line[i];
    m_energy = static_cast<float>(energy);

    // Tight + wide glow (blur1/blur2 and blur3/blur4 in drawCRT()).
    { PROF(3);
    resize_area(m_line, m_w, m_h, m_tight, m_tw, m_th); }
    { PROF(4);
    gaussian_blur(m_tight, m_tightTmp, m_tw, m_th, 2.0f * m_tw / 512.0f,
                  std::max(2, static_cast<int>(std::ceil(8.0f * m_tw / 512.0f))));
    resize_area(m_tight, m_tw, m_th, m_wide, m_ww, m_wh);
    gaussian_blur(m_wide, m_wideTmp, m_ww, m_wh, 5.67f * m_ww / 128.0f,
                  std::max(4, static_cast<int>(std::ceil(32.0f * m_ww / 128.0f)))); }

    const bool real = realistic();
    float offX = 0, offY = 0, devScale = 1, fish = 0;
    if (real) {
        device_transform(offX, offY, devScale, fish);
        build_screen_glow();
    }

    PROF(5);
    const float uGlow = s.glow * 3.0f;
    const float glowAmt = 1.75f * std::pow(uGlow, 1.5f);
    const float exposure = 0.18f;
    const float uOver = s.overexposure;
    const float lineSat = s.lineSaturation;
    const float noiseAmt = s.noise / 5.0f;
    const float ambient = exposure * std::max(s.ambient, 0.0f);

    float beam[3];
    hue_to_rgb(s.hue, beam);
    float bgCol[3];
    hue_shift(beam, s.screenHue / 360.0f, bgCol);
    desaturate(bgCol, 1.0f - s.screenSaturation);

    // Bilinear lookup tables for the two glow textures.
    struct Tap { int i0, i1; float f; };
    auto makeTaps = [](int dstN, int srcN) {
        std::vector<Tap> taps(static_cast<size_t>(dstN));
        for (int i = 0; i < dstN; ++i) {
            const float t = (i + 0.5f) / dstN * srcN - 0.5f;
            const int i0 = static_cast<int>(std::floor(t));
            taps[static_cast<size_t>(i)] = {std::max(0, i0), std::min(srcN - 1, i0 + 1),
                                            t - i0};
            if (i0 < 0) taps[static_cast<size_t>(i)].f = 0.0f;
        }
        return taps;
    };
    const auto txT = makeTaps(m_w, m_tw), tyT = makeTaps(m_h, m_th);
    const auto txW = makeTaps(m_w, m_ww), tyW = makeTaps(m_h, m_wh);
    auto sample = [](const std::vector<float>& img, int w, const Tap& tx, const Tap& ty, float out[3]) {
        const float* a = &img[(static_cast<size_t>(ty.i0) * w + tx.i0) * 3];
        const float* b = &img[(static_cast<size_t>(ty.i0) * w + tx.i1) * 3];
        const float* c = &img[(static_cast<size_t>(ty.i1) * w + tx.i0) * 3];
        const float* d = &img[(static_cast<size_t>(ty.i1) * w + tx.i1) * 3];
        for (int k = 0; k < 3; ++k) {
            const float top = a[k] + (b[k] - a[k]) * tx.f;
            const float bot = c[k] + (d[k] - c[k]) * tx.f;
            out[k] = top + (bot - top) * ty.f;
        }
    };

    // 1 - exp(-exposure * light) via a table; light >= 128 saturates to 1.
    std::vector<float>& toneLut = m_toneLut;
    constexpr int kLut = 8192;
    constexpr float kLutMax = 128.0f;
    if (toneLut.empty()) {
        toneLut.resize(kLut + 2);
        for (int i = 0; i < kLut + 2; ++i) {
            toneLut[static_cast<size_t>(i)] = 1.0f - std::exp(-exposure * kLutMax * i / kLut);
        }
    }
    auto tone = [&](float v) {
        if (v <= 0.0f) return 0.0f;
        if (v >= kLutMax) return 1.0f;
        const float f = v * (kLut / kLutMax);
        const int i = static_cast<int>(f);
        const float fr = f - i;
        return toneLut[static_cast<size_t>(i)] + (toneLut[static_cast<size_t>(i) + 1] - toneLut[static_cast<size_t>(i)]) * fr;
    };

    m_noiseSeed = m_noiseSeed * 1664525u + 1013904223u;
    const float rnd = static_cast<float>(m_noiseSeed >> 8) / 16777216.0f;

    parallel_rows(m_h, [&](int ya, int yb) {
    for (int y = ya; y < yb; ++y) {
        for (int x = 0; x < m_w; ++x) {
            const size_t idx = static_cast<size_t>(y) * m_w + x;
            const float* line = &m_line[idx * 3];
            float tight[3], wide[3];
            float lineReal[3];
            if (real) {
                // OutputFragmentShader.glsl: map this screen pixel to the beam
                // canvas (scale, offset, fisheye bulge), then sample the textures.
                const float su = (x + 0.5f) / m_w, sv = 1.0f - (y + 0.5f) / m_h;
                float px = (su - 0.5f) / devScale + offX;
                float py = (sv - 0.5f) / devScale + offY;
                const float bulge = 1.0f + fish * (px * px + py * py);
                px *= bulge;
                py *= bulge;
                const float lu = px + 0.5f, lv = py + 0.5f;
                bilinear_border(m_line.data(), m_w, m_h, lu * m_w - 0.5f, (1.0f - lv) * m_h - 0.5f, lineReal);
                bilinear_border(m_tight.data(), m_tw, m_th, lu * m_tw - 0.5f, (1.0f - lv) * m_th - 0.5f, tight);
                bilinear_border(m_wide.data(), m_ww, m_wh, lu * m_ww - 0.5f, (1.0f - lv) * m_wh - 0.5f, wide);
                // Light the device's own glass: screen glow haze times reflection map.
                float haze[3];
                bilinear_border(m_screenGlow.data(), m_ww, m_wh, su * m_ww - 0.5f, (1.0f - sv) * m_wh - 0.5f, haze);
                const float amb = std::max(1.0f - 0.5f * s.ambient, 0.0f) * s.deviceLight;
                for (int k = 0; k < 3; ++k) {
                    wide[k] += std::max(haze[k] * m_reflection[idx * 3 + k] * amb, 0.0f);
                }
                line = lineReal;
            } else {
                sample(m_tight, m_tw, txT[static_cast<size_t>(x)], tyT[static_cast<size_t>(y)], tight);
                sample(m_wide, m_ww, txW[static_cast<size_t>(x)], tyW[static_cast<size_t>(y)], wide);
            }
            const float sr = m_screenR[idx], sg = m_screenG[idx];
            const float scatterScalar = 0.3f * (2.0f + 1.0f * sg + 0.5f * sr);
            const float screenFactor = clampf(sr * 4.0f, 0.1f, 1.0f);
            float col[3] = {0, 0, 0};
            float light[3];
            bool any = false;
            for (int k = 0; k < 3; ++k) {
                const float bloom = glowAmt * ((0.25f * sr + 0.75f * sg) * tight[k] + wide[k] * scatterScalar);
                light[k] = screenFactor * line[k] + bloom;
                any = any || light[k] > 1e-7f;
            }
            if (any) {
                float tl[3];
                float sMax = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    tl[k] = tone(light[k]);
                    sMax = std::max(sMax, tl[k]);
                }
                if (sMax > 1e-6f) {
                    const float whiteMix = clampf(0.3f + sMax * sMax * sMax * uOver, 0.0f, 1.0f);
                    for (int k = 0; k < 3; ++k) {
                        const float base = tl[k] / sMax;
                        col[k] = (base + (1.0f - base) * whiteMix) * sMax;
                    }
                }
                desaturate(col, 1.0f - lineSat);
            }
            if (ambient > 0.0f && real) {
                // Real screens: the ambient light shows the device picture itself.
                float scr[3] = {m_screenR[idx], m_screenG[idx], m_screenB[idx]};
                float shifted[3];
                hue_shift(scr, s.screenHue / 360.0f, shifted);
                for (int k = 0; k < 3; ++k) shifted[k] *= ambient;
                desaturate(shifted, 1.0f - s.screenSaturation);
                for (int k = 0; k < 3; ++k) col[k] += shifted[k];
            } else if (ambient > 0.0f) {
                const float gridMask = m_grid[idx] ? 1.0f : 0.0f;
                const float ambientMask = 0.15f + 0.85f * clampf(sg, 0.0f, 1.0f);
                const float masked = ambientMask * (1.0f - 0.15f * gridMask);
                for (int k = 0; k < 3; ++k) col[k] += ambient * masked * bgCol[k];
            }
            if (noiseAmt > 0.0f) {
                const float seed = (x + 0.5f) * 0.01f * 12.9898f + (m_h - y - 0.5f) * 0.01f * 78.233f + rnd * 100.0f;
                float n = std::sin(seed) * 43758.5453f;
                n = n - std::floor(n) - 0.5f;
                for (int k = 0; k < 3; ++k) col[k] += noiseAmt * n;
            }
            const uint32_t r = static_cast<uint32_t>(clampf(col[0], 0.0f, 1.0f) * 255.0f + 0.5f);
            const uint32_t g = static_cast<uint32_t>(clampf(col[1], 0.0f, 1.0f) * 255.0f + 0.5f);
            const uint32_t b = static_cast<uint32_t>(clampf(col[2], 0.0f, 1.0f) * 255.0f + 0.5f);
            m_out[idx] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    });
}

// GlowFragmentShader.glsl: a haze over the whole device made of five scaled
// copies of the wide glow, strongest in the middle. Stored at the wide-glow size
// (it is very smooth), top-down, aligned with the screen picture.
void Renderer::build_screen_glow() {
    float offX, offY, sc, fish;
    device_transform(offX, offY, sc, fish);
    m_screenGlow.assign(static_cast<size_t>(m_ww) * m_wh * 3, 0.0f);
    static const float kScale[5] = {0.875f, 1.125f, 1.375f, 1.625f, 1.875f};
    parallel_rows(m_wh, [&](int ya, int yb) {
        for (int gy = ya; gy < yb; ++gy) {
            for (int gx = 0; gx < m_ww; ++gx) {
                const float su = (gx + 0.5f) / m_ww, sv = 1.0f - (gy + 0.5f) / m_wh;
                const float cx = (su - 0.5f) / sc + offX;  // texCoord - 0.5
                const float cy = (sv - 0.5f) / sc + offY;
                const float decay = 1.0f - (cx * cx + cy * cy);
                const float d2 = decay * decay;
                const float wgt = 3.0f * d2 * d2;
                float sum[3] = {0, 0, 0};
                for (float s : kScale) {
                    const float pu = cx / s + 0.5f, pv = cy / s + 0.5f;
                    float t[3];
                    bilinear_border(m_wide.data(), m_ww, m_wh, pu * m_ww - 0.5f,
                                    (1.0f - pv) * m_wh - 0.5f, t);
                    sum[0] += t[0]; sum[1] += t[1]; sum[2] += t[2];
                }
                float* o = &m_screenGlow[(static_cast<size_t>(gy) * m_ww + gx) * 3];
                o[0] = sum[0] * wgt; o[1] = sum[1] * wgt; o[2] = sum[2] * wgt;
            }
        }
    });
}

bool Renderer::render(const float* const* channels, int numChannels, int numSamples,
                      double sampleRate, double dt) {
    const bool changed = m_settingsDirty || m_forceOutput;
    const bool haveAudio = numSamples >= 2 && sampleRate > 0.0;
    if (!haveAudio && m_energy <= kIdleEnergy && !changed) return false;

    const double persistence = std::pow(0.5, static_cast<double>(m_settings.persistence) - 1.33) * 0.4;
    m_fade = static_cast<float>(std::min(1.0, persistence * 60.0 * std::max(0.0, dt)));
    hue_to_rgb(m_settings.hue, m_lineColour);

    if (m_energy > 0.0f) fade(dt);
    if (haveAudio) {
        prepare_samples(channels, numChannels, numSamples, sampleRate);
        draw_lines(sampleRate);
    }
    finish();
    m_settingsDirty = false;
    m_forceOutput = false;
    return true;
}

}  // namespace sosci
