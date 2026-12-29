// Native test for SosciCore: renders a few scenes to PPM files and checks
// basic invariants. Build with tests/run_core_test.sh.

#include "../src/SosciCore.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace sosci;

static int g_failures = 0;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            ++g_failures;                                 \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);                     \
            std::printf("\n");                            \
        }                                                 \
    } while (0)

static void write_ppm(const Renderer& r, const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%d %d\n255\n", r.width(), r.height());
    const uint32_t* p = r.pixels();
    for (int i = 0; i < r.width() * r.height(); ++i) {
        unsigned char rgb[3] = {static_cast<unsigned char>(p[i] >> 16), static_cast<unsigned char>(p[i] >> 8),
                                static_cast<unsigned char>(p[i])};
        std::fwrite(rgb, 1, 3, f);
    }
    std::fclose(f);
}

static double luma_sum(const Renderer& r) {
    double s = 0;
    const uint32_t* p = r.pixels();
    for (int i = 0; i < r.width() * r.height(); ++i) {
        s += ((p[i] >> 16) & 255) + ((p[i] >> 8) & 255) + (p[i] & 255);
    }
    return s / 255.0;
}

struct Signal {
    double rate = 44100.0;
    long long pos = 0;
    int scene = 0;
    // Fills n samples of 2..3 channels.
    void fill(int n, std::vector<float>* ch) {
        for (int c = 0; c < 3; ++c) ch[c].resize(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i, ++pos) {
            const double t = pos / rate;
            double x = 0, y = 0, z = 1;
            if (scene == 0) {  // Lissajous
                x = 0.7 * std::sin(2 * 3.14159265 * 220.0 * t);
                y = 0.7 * std::sin(2 * 3.14159265 * 330.0 * t + 0.6);
            } else if (scene == 1) {  // star / rose
                const double a = 2 * 3.14159265 * 110.0 * t;
                const double rr = 0.8 * std::cos(5.0 * a / 2.0);
                x = rr * std::cos(a);
                y = rr * std::sin(a);
            } else if (scene == 2) {  // 440Hz sine for sweep mode
                x = 0.6 * std::sin(2 * 3.14159265 * 440.0 * t);
                y = x;
            } else if (scene == 3) {  // square-ish figure, sharp corners + blanking via z
                const double ph = std::fmod(t * 55.0, 1.0);
                const double side = ph * 4.0;
                const int s = static_cast<int>(side);
                const double f = side - s;
                const double cx[4] = {-0.6, 0.6, 0.6, -0.6}, cy[4] = {-0.6, -0.6, 0.6, 0.6};
                const int n2 = (s + 1) & 3;
                x = cx[s & 3] + (cx[n2] - cx[s & 3]) * f;
                y = cy[s & 3] + (cy[n2] - cy[s & 3]) * f;
                z = f < 0.5 ? 1.0 : 0.25;
            }
            ch[0][static_cast<size_t>(i)] = static_cast<float>(x);
            ch[1][static_cast<size_t>(i)] = static_cast<float>(y);
            ch[2][static_cast<size_t>(i)] = static_cast<float>(z);
        }
    }
};

static void run_scene(const char* name, Settings s, int scene, int W, int H, int frames,
                      double rate = 44100.0, double* msPerFrame = nullptr) {
    Renderer r;
    std::vector<uint8_t> smudge(256 * 256);
    if (FILE* f = std::fopen("../src/smudge_256.bin", "rb")) {
        if (std::fread(smudge.data(), 1, smudge.size(), f) == smudge.size()) {
            r.set_smudge_texture(smudge.data(), 256, 256);
        }
        std::fclose(f);
    }
    r.set_settings(s);
    r.resize(W, H);
    Signal sig;
    sig.rate = rate;
    sig.scene = scene;
    std::vector<float> ch[3];
    const int n = static_cast<int>(rate / 60.0);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) {
        sig.fill(n, ch);
        const float* ptrs[3] = {ch[0].data(), ch[1].data(), ch[2].data()};
        r.render(ptrs, 3, n, rate, 1.0 / 60.0);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count() / frames;
    if (msPerFrame) *msPerFrame = ms;
    write_ppm(r, std::string("/tmp/sosci_") + name + ".ppm");
    std::printf("%-16s %dx%d  %.2f ms/frame  luma=%.1f energy=%.3f\n", name, r.width(), r.height(), ms,
                luma_sum(r), r.stored_energy());
}

int main() {
    // --- Settings round trip --------------------------------------------
    {
        Settings a;
        a.persistence = 2.25f; a.hue = 200; a.sweep = true; a.overlay = kOverlaySmudgedGraticule;
        a.mode = kModeXYZ; a.resolution = 768; a.triggerSlope = 1;
        const auto blob = a.serialize();
        Settings b;
        CHECK(Settings::deserialize(blob.data(), blob.size(), b), "deserialize");
        CHECK(b.persistence == 2.25f && b.hue == 200 && b.sweep && b.overlay == kOverlaySmudgedGraticule &&
                  b.mode == kModeXYZ && b.resolution == 768 && b.triggerSlope == 1, "round trip values");
        Settings c;
        CHECK(!Settings::deserialize(blob.data(), 3, c), "short blob rejected");
        // swapChannels round trips, and a blob from before it existed (11 ints) still loads.
        Settings sw;
        sw.swapChannels = true;
        const auto swBlob = sw.serialize();
        Settings swBack;
        CHECK(Settings::deserialize(swBlob.data(), swBlob.size(), swBack) && swBack.swapChannels, "swap round trip");
        // Rebuild an old-style blob: same header, 18 floats, then 11 ints.
        {
            std::vector<uint8_t> old(blob.begin(), blob.end() - 8);
            const size_t intsAt = 4 + 4 + 21 * 4;       // version, float count, floats
            old[intsAt] = 11;                           // int count (little endian)
            Settings o;
            o.swapChannels = true;                      // must be reset to the default
            o.smoothing = o.stereo = 0.5f;
            CHECK(Settings::deserialize(old.data(), old.size(), o), "old blob loads");
            CHECK(!o.swapChannels && o.persistence == 2.25f && o.resolution == 768, "old blob values");
            CHECK(o.smoothing == 0.0f && o.stereo == 0.0f, "effects take their saved values");
        }
        Settings bs;
        bs.sweep = true; bs.beatSync = true;
        const auto bsBlob = bs.serialize();
        Settings bsBack;
        CHECK(Settings::deserialize(bsBlob.data(), bsBlob.size(), bsBack) && bsBack.beatSync, "beat sync round trip");
        Settings d;
        d.intensity = 1e9f; d.focus = -5; d.mode = 77;
        d.sanitize();
        CHECK(d.intensity == 50.0f && d.focus == 0.3f && d.mode == kModeXYRGB, "sanitize");
    }

    // --- Swapping the channels mirrors the picture across the anti-diagonal (screen Y points down) ------
    {
        auto render_ellipse = [](bool swap) {
            Settings s;
            s.swapChannels = swap;
            s.glow = 0.0f;
            Renderer r;
            r.set_settings(s);
            r.resize(256, 256);
            const int n = 800;
            std::vector<float> L(n), R(n);
            for (int f = 0; f < 20; ++f) {
                for (int i = 0; i < n; ++i) {
                    const double p = 2 * 3.14159265 * (i % 400) / 400.0;
                    L[static_cast<size_t>(i)] = static_cast<float>(0.8 * std::cos(p));   // wide in X
                    R[static_cast<size_t>(i)] = static_cast<float>(0.3 * std::sin(p));   // low in Y
                }
                const float* ch[2] = {L.data(), R.data()};
                r.render(ch, 2, n, 48000.0, 1.0 / 60.0);
            }
            std::vector<double> img(256 * 256);
            for (int i = 0; i < 256 * 256; ++i) img[static_cast<size_t>(i)] = (r.pixels()[i] >> 8) & 255;
            return img;
        };
        const auto a = render_ellipse(false), b = render_ellipse(true);
        double err = 0, tot = 0;
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                err += std::fabs(a[static_cast<size_t>(y) * 256 + x] - b[static_cast<size_t>(255 - x) * 256 + (255 - y)]);
                tot += a[static_cast<size_t>(y) * 256 + x];
            }
        // Wide ellipse stays wide in the plain render and becomes tall when swapped.
        CHECK(tot > 1000.0 && err / tot < 0.05, "swap mirrors the image (err %.4f)", err / tot);
    }

    // --- Saved Smoothing / Stereo ----------------------------------------
    {
        Settings a, b;
        a.smoothing = 0.25f;
        a.stereo = 0.75f;
        const auto blob = a.serialize();
        CHECK(Settings::deserialize(blob.data(), blob.size(), b) && b.smoothing == 0.25f && b.stereo == 0.75f,
              "smoothing + stereo round trip");
    }

    // --- Smoothing and Stereo effects ----------------------------------------
    {
        auto lit = [](float smoothing, float stereo, bool noisy, int& offDiag) {
            Settings s;
            s.smoothing = smoothing;
            s.stereo = stereo;
            s.glow = 0.0f;
            Renderer r;
            r.set_settings(s);
            r.resize(256, 256);
            const int n = 800;
            std::vector<float> L(static_cast<size_t>(n)), R(static_cast<size_t>(n));
            long total = 0;
            offDiag = 0;
            for (int f = 0; f < 40; ++f) {
                for (int i = 0; i < n; ++i) {
                    const long k = static_cast<long>(f) * n + i;
                    float v;
                    if (noisy) {
                        v = (k % 2 ? 0.8f : -0.8f);      // fastest possible wobble
                    } else {
                        v = static_cast<float>(0.7 * std::sin(2 * 3.14159265 * 25.0 * k / 48000.0));
                    }
                    L[static_cast<size_t>(i)] = v;
                    R[static_cast<size_t>(i)] = noisy ? 0.0f : v;   // mono-like: X == Y
                }
                const float* chn[2] = {L.data(), R.data()};
                r.render(chn, 2, n, 48000.0, 1.0 / 60.0);
            }
            for (int y = 0; y < 256; ++y)
                for (int x = 0; x < 256; ++x) {
                    const int g = (r.pixels()[y * 256 + x] >> 8) & 255;
                    if (g > 60) {
                        ++total;
                        // distance from the X == Y diagonal (screen y points down)
                        if (std::abs((x - 128) + (y - 128)) > 12) ++offDiag;
                    }
                }
            return total;
        };
        int od0 = 0, od1 = 0;
        // Wobbling +-0.8 each sample: a long horizontal line, smoothed away to a dot.
        const long wide = lit(0.0f, 0.0f, true, od0);
        const long narrow = lit(0.9f, 0.0f, true, od1);
        CHECK(wide > 100 && narrow * 3 < wide, "smoothing shrinks fast wobble (%ld -> %ld lit pixels)", wide, narrow);
        // A mono-like signal (X == Y) is a diagonal line; Stereo delays Y into an ellipse.
        lit(0.0f, 0.0f, false, od0);
        lit(0.0f, 1.0f, false, od1);
        CHECK(od0 < 20 && od1 > 200, "stereo opens a diagonal line into an ellipse (%d -> %d off-diagonal)", od0, od1);
    }

    // --- Sweep: upsampling must not shift the trace ----------------------
    {
        auto spikeColumn = [](bool upsample) {
            Settings s;
            s.sweep = true;
            s.upsample = upsample;
            s.sweepMs = 2.0f;        // 96 samples per sweep, so a small lag shows
            s.triggerSource = 1;     // right: a pulse ahead of the spike on the left
            s.triggerValue = 0.5f;
            s.glow = 0.0f;
            Renderer r;
            r.set_settings(s);
            r.resize(512, 512);
            const int n = 800;
            std::vector<float> L(static_cast<size_t>(n)), R(static_cast<size_t>(n));
            for (int f = 0; f < 40; ++f) {
                for (int i = 0; i < n; ++i) {
                    const long k = (static_cast<long>(f) * n + i) % 240;
                    const double d = (k - 50) / 4.0;
                    L[static_cast<size_t>(i)] = static_cast<float>(0.8 * std::exp(-0.5 * d * d));
                    R[static_cast<size_t>(i)] = (k >= 10 && k < 20) ? 1.0f : 0.0f;
                }
                const float* chn[2] = {L.data(), R.data()};
                r.render(chn, 2, n, 48000.0, 1.0 / 60.0);
            }
            // Brightness-weighted column of the upper half of the spike.
            double sum = 0, weight = 0;
            for (int y = 0; y < 150; ++y)
                for (int x = 0; x < 512; ++x) {
                    const int g = (r.pixels()[y * 512 + x] >> 8) & 255;
                    if (g > 20) { sum += static_cast<double>(g) * x; weight += g; }
                }
            return weight > 0 ? sum / weight : -1000.0;
        };
        const double plain = spikeColumn(false), up = spikeColumn(true);
        CHECK(plain >= 0 && std::fabs(plain - up) < 6.0,
              "upsampled sweep draws the spike in the same place (%.1f vs %.1f)", plain, up);
    }

    // --- Upsampler: DC preserved, smooth sine reconstructed -------------
    {
        LanczosUpsampler up;
        std::vector<float> in(400), out;
        for (int i = 0; i < 400; ++i) in[static_cast<size_t>(i)] = std::sin(2 * 3.14159265 * i / 40.0);
        up.process(in.data(), 200, out);
        up.process(in.data() + 200, 200, out);
        CHECK(out.size() == (400 - 8) * 6, "upsampler output count %zu", out.size());
        // Output m corresponds to input position m/6; check against the sine.
        double maxErr = 0;
        for (size_t m = 100; m < out.size() - 100; ++m) {
            const double ref = std::sin(2 * 3.14159265 * (m / 6.0) / 40.0);
            maxErr = std::max(maxErr, std::fabs(out[m] - ref));
        }
        CHECK(maxErr < 0.01, "upsampler error %.4f", maxErr);
    }

    Settings base;
    double ms = 0;

    run_scene("lissajous", base, 0, 512, 512, 90, 44100.0, &ms);
    CHECK(ms < 25.0, "512 lissajous too slow: %.1f ms", ms);

    Settings sweep = base;
    sweep.sweep = true; sweep.sweepMs = 10.0f; sweep.persistence = 1.0f;
    run_scene("sweep", sweep, 2, 640, 360, 90);

    Settings gratS = base;
    gratS.overlay = kOverlaySmudgedGraticule; gratS.ambient = 1.0f; gratS.noise = 0.2f;
    run_scene("smudge_grat", gratS, 1, 512, 512, 90);

    Settings xyz = base;
    xyz.mode = kModeXYZ; xyz.hue = 20; xyz.glow = 0.5f; xyz.persistence = 1.5f;
    run_scene("xyz_square", xyz, 3, 512, 512, 120);

    Settings hd = base;
    hd.hue = 200; hd.focus = 2.0f; hd.overlay = kOverlayGraticule;
    run_scene("wide_grat", hd, 0, 960, 540, 90, 48000.0, &ms);

    Settings big = base;
    big.resolution = 1024;
    run_scene("res1024_96k", big, 1, 1024, 1024, 60, 96000.0, &ms);
    std::printf("   (1024^2 @96kHz: %.1f ms/frame)\n", ms);

    // --- Brightness invariants ------------------------------------------
    {
        Settings dim = base; dim.intensity = 1.0f;
        Settings bright = base; bright.intensity = 20.0f;
        Renderer a, b;
        a.set_settings(dim); b.set_settings(bright);
        a.resize(256, 256); b.resize(256, 256);
        Signal sig; std::vector<float> ch[3];
        for (int i = 0; i < 40; ++i) {
            sig.fill(735, ch);
            const float* p[3] = {ch[0].data(), ch[1].data(), ch[2].data()};
            a.render(p, 3, 735, 44100.0, 1.0 / 60.0);
            b.render(p, 3, 735, 44100.0, 1.0 / 60.0);
        }
        CHECK(luma_sum(b) > luma_sum(a) * 1.5, "intensity should brighten: %.1f vs %.1f", luma_sum(a), luma_sum(b));
    }

    // --- Persistence: image fades to black and the renderer goes idle ----
    {
        Settings s = base; s.persistence = 0.0f;
        Renderer r; r.set_settings(s); r.resize(256, 256);
        Signal sig; std::vector<float> ch[3];
        for (int i = 0; i < 30; ++i) {
            sig.fill(735, ch);
            const float* p[3] = {ch[0].data(), ch[1].data(), ch[2].data()};
            r.render(p, 3, 735, 44100.0, 1.0 / 60.0);
        }
        const double lit = luma_sum(r);
        CHECK(lit > 50.0, "scene should be visible: %.1f", lit);
        int produced = 0;
        for (int i = 0; i < 600; ++i) produced += r.render(nullptr, 0, 0, 44100.0, 1.0 / 60.0) ? 1 : 0;
        CHECK(luma_sum(r) < 0.5, "should fade to black, got %.2f", luma_sum(r));
        CHECK(produced < 600 && produced > 5, "renderer should go idle, produced=%d", produced);
        CHECK(r.stored_energy() == 0.0f, "energy flushed");
    }

    // --- Beat detection: tempo and alignment on a kick drum track -------
    for (double rate : {44100.0, 48000.0, 96000.0, 22050.0}) {
        for (double bpm : {90.0, 120.0, 128.0, 150.0}) {
            BeatClock clock(rate);
            const double beat = 60.0 / bpm;
            const long long total = static_cast<long long>(rate * 30.0);
            int beats = 0;
            double worst = 0.0, sum = 0.0;
            uint32_t seed = 1;
            for (long long i = 0; i < total; ++i) {
                const double t = i / rate, since = std::fmod(t, beat);
                seed = seed * 1664525u + 1013904223u;
                const double hiss = (static_cast<double>(seed >> 8) / 16777216.0 - 0.5) * 0.01;
                const double kick = std::exp(-since * 30.0) * std::sin(2 * 3.14159265 * 60.0 * since);
                if (clock.push(static_cast<float>(0.8 * kick + hiss)) && t > 12.0) {
                    const double off = since > beat / 2 ? since - beat : since;
                    worst = std::max(worst, std::fabs(off));
                    sum += off;
                    ++beats;
                }
            }
            const double detected = 60.0 / clock.period_seconds();
            std::printf("beat %6.0f Hz %3.0f BPM -> %6.2f BPM, offset mean %+5.1f ms, worst %4.1f ms\n", rate, bpm,
                        detected, beats ? 1000.0 * sum / beats : 0.0, 1000.0 * worst);
            CHECK(std::fabs(detected - bpm) < 1.0, "tempo %.2f, wanted %.0f", detected, bpm);
            CHECK(std::abs(beats - static_cast<int>(18.0 / beat)) <= 1, "beat count %d", beats);
            CHECK(worst < 0.05, "beats off by %.1f ms", 1000.0 * worst);
        }
    }

    // --- Beat sync in the renderer ----------------------------------------
    {
        Settings s = base; s.sweep = true; s.beatSync = true; s.persistence = 3.0f;
        Renderer r; r.set_settings(s); r.resize(640, 360);
        CHECK(r.beat_sweep_ms() == 0.0f, "no tempo before audio");
        const double rate = 44100.0, beat = 60.0 / 128.0;
        const int n = 735;
        std::vector<float> a(n);
        long long pos = 0;
        double worstPhase = 0.0;
        for (int f = 0; f < 900; ++f) {
            for (int i = 0; i < n; ++i, ++pos) {
                const double since = std::fmod(pos / rate, beat);
                a[static_cast<size_t>(i)] = static_cast<float>(0.8 * std::exp(-since * 12.0) * std::sin(2 * 3.14159265 * 60.0 * since));
            }
            const float* p[2] = {a.data(), a.data()};
            r.render(p, 2, n, rate, 1.0 / 60.0);
            // Where the beam is compared with where the music is, once locked.
            const double beats = std::fmod(pos / rate / beat, 1.0);
            if (f > 700) {
                double off = r.beat_phase() - beats;
                off -= std::floor(off + 0.5);
                worstPhase = std::max(worstPhase, std::fabs(off));
            }
        }
        std::printf("beat sync sweep: worst phase error %.1f%% of a beat\n", 100.0 * worstPhase);
        CHECK(worstPhase < 0.06, "sweep out of phase by %.3f", worstPhase);
        write_ppm(r, "/tmp/sosci_beatsync.ppm");
        CHECK(std::fabs(r.beat_sweep_ms() - 468.75f) < 5.0f, "sweep time %.1f ms", r.beat_sweep_ms());
        s.beatSync = false;
        r.set_settings(s);
        CHECK(r.beat_sweep_ms() == 0.0f, "tracker dropped when off");
    }

    // --- Garbage input must not crash ------------------------------------
    {
        Renderer r; r.resize(200, 120);
        std::vector<float> a(500), b(500);
        for (size_t i = 0; i < 500; ++i) {
            a[i] = (i % 7 == 0) ? NAN : (i % 11 == 0 ? INFINITY : 1e9f * std::sin(i * 0.3f));
            b[i] = -a[i];
        }
        const float* p[2] = {a.data(), b.data()};
        for (int i = 0; i < 5; ++i) r.render(p, 2, 500, 44100.0, 1.0 / 60.0);
        r.render(p, 1, 2, 8000.0, 0.5);
        r.render(p, 2, 1, 44100.0, 0.016);
        CHECK(r.width() > 0, "survived garbage");
    }

    // --- Tiny and odd window sizes ---------------------------------------
    for (int w : {1, 17, 40, 3000}) {
        Renderer r; r.resize(w, 33);
        std::vector<float> a(735, 0.3f), b(735, -0.2f);
        const float* p[2] = {a.data(), b.data()};
        r.render(p, 2, 735, 44100.0, 1.0 / 60.0);
        CHECK(r.width() >= 16 && r.height() >= 16, "size %d", w);
    }

    std::printf(g_failures ? "\n%d FAILURES\n" : "\nALL CHECKS PASSED\n", g_failures);
    return g_failures ? 1 : 0;
}
