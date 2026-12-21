#include "stdafx.h"
#include "SosciPanel.h"
#include "ConfigDialog.h"

namespace {
    // Unique identifier for this DUI element.
    const GUID guid_sosci_panel = {
        0x9b6a1f42, 0x5c3d, 0x4a8e,
        { 0xb7, 0x21, 0x0e, 0xd4, 0x6f, 0x93, 0xa8, 0x5c }
    };

    constexpr UINT_PTR kTimerId = 1;
    constexpr UINT kTimerMs = 15;

    constexpr UINT kMenuSweep = 1;
    constexpr UINT kMenuGoniometer = 2;
    constexpr UINT kMenuUpsample = 3;
    constexpr UINT kMenuConfigure = 4;
    constexpr UINT kMenuSwap = 5;
}

sosci_panel::sosci_panel(
    ui_element_config::ptr config,
    ui_element_instance_callback::ptr callback
) :
    m_callback(callback)
{
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    m_tickFrequency = std::max<LONGLONG>(1, freq.QuadPart);
    set_configuration(config);
}

sosci_panel::~sosci_panel() = default;

void sosci_panel::initialize_window(HWND parent)
{
    WIN32_OP(Create(
        parent,
        nullptr,
        nullptr,
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        0
    ) != nullptr);

    m_worker = std::make_unique<FrameWorker>(m_hWnd);
    m_worker->SetSettings(m_settings);

    RECT client{};
    GetClientRect(&client);
    m_worker->Resize(client.right - client.left, client.bottom - client.top);

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    m_lastTick = now.QuadPart;

    EnsureStream();
    StartTimer();
}

HWND sosci_panel::get_wnd()
{
    return m_hWnd;
}

ui_element_min_max_info sosci_panel::get_min_max_info()
{
    ui_element_min_max_info info;
    return info;
}

GUID sosci_panel::g_get_guid()
{
    return guid_sosci_panel;
}

GUID sosci_panel::g_get_subclass()
{
    return ui_element_subclass_playback_visualisation;
}

void sosci_panel::g_get_name(pfc::string_base& out)
{
    out = "sosci Oscilloscope";
}

const char* sosci_panel::g_get_description()
{
    return "XY oscilloscope visualiser, a port of osci-render's sosci.";
}

ui_element_config::ptr sosci_panel::g_get_default_configuration()
{
    const std::vector<uint8_t> blob = sosci::Settings().serialize();
    return ui_element_config::g_create(g_get_guid(), blob.data(), blob.size());
}

void sosci_panel::set_configuration(ui_element_config::ptr config)
{
    sosci::Settings loaded;
    if (config.is_valid()) {
        if (!sosci::Settings::deserialize(config->get_data(), config->get_data_size(), loaded)) {
            loaded = sosci::Settings();
        }
    }
    ApplySettings(loaded);
}

ui_element_config::ptr sosci_panel::get_configuration()
{
    const std::vector<uint8_t> blob = m_settings.serialize();
    return ui_element_config::g_create(g_get_guid(), blob.data(), blob.size());
}

void sosci_panel::ApplySettings(const sosci::Settings& settings)
{
    m_settings = settings;
    m_settings.sanitize();

    if (m_worker) {
        m_worker->SetSettings(m_settings);
        if (m_hWnd != nullptr) {
            // A changed resolution cap needs the canvas recomputed.
            RECT client{};
            GetClientRect(&client);
            m_worker->Resize(client.right - client.left, client.bottom - client.top);
        }
    }
}

void sosci_panel::notify(const GUID&, t_size, const void*, t_size)
{
}

void sosci_panel::EnsureStream()
{
    if (m_stream.is_valid()) return;
    try {
        visualisation_manager::get()->create_stream(m_stream, 0);
    } catch (...) {
        m_stream.release();
    }
}

void sosci_panel::StartTimer()
{
    if (m_hWnd != nullptr && !m_timerRunning) {
        SetTimer(kTimerId, kTimerMs);
        m_timerRunning = true;
    }
}

// Fetches the audio that was played since the previous tick and hands it to
// the render thread. Runs on the UI thread (the visualisation stream needs it).
void sosci_panel::PumpAudio()
{
    if (!m_worker) return;

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    double wallDt = static_cast<double>(now.QuadPart - m_lastTick) / static_cast<double>(m_tickFrequency);
    m_lastTick = now.QuadPart;
    wallDt = std::clamp(wallDt, 0.0, 0.25);

    EnsureStream();

    bool submitted = false;
    bool active = false;
    double streamTime = 0.0;

    if (m_stream.is_valid()) {
        playback_control::ptr control = playback_control::get();
        if (control->is_playing() && !control->is_paused()) {
            try {
                active = m_stream->get_absolute_time(streamTime);
            } catch (...) {
                active = false;
            }
        }
    }

    if (active) {
        if (m_haveTime && streamTime > m_lastStreamTime && streamTime - m_lastStreamTime < 0.5) {
            const double length = streamTime - m_lastStreamTime;
            audio_chunk_impl chunk;
            bool ok = false;
            try {
                ok = m_stream->get_chunk_absolute(chunk, m_lastStreamTime, length);
            } catch (...) {
                ok = false;
            }
            if (ok && chunk.get_sample_count() > 0) {
                m_worker->SubmitAudio(
                    chunk.get_data(),
                    static_cast<int>(chunk.get_channel_count()),
                    static_cast<int>(chunk.get_sample_count()),
                    static_cast<double>(chunk.get_sample_rate()),
                    wallDt
                );
                submitted = true;
            }
        }
        // Only move forward; a smaller time means a seek or a new track.
        if (!m_haveTime || streamTime != m_lastStreamTime) {
            m_lastStreamTime = streamTime;
        }
        m_haveTime = true;
    } else {
        m_haveTime = false;
    }

    if (!submitted) m_worker->SubmitIdle(wallDt);
}

BOOL sosci_panel::OnEraseBackground(CDCHandle)
{
    return TRUE;
}

void sosci_panel::OnSize(UINT, CSize size)
{
    if (m_worker) m_worker->Resize(size.cx, size.cy);
    Invalidate(FALSE);
}

void sosci_panel::OnTimer(UINT_PTR timerId)
{
    if (timerId != kTimerId) return;
    PumpAudio();
}

LRESULT sosci_panel::OnFrameReady(UINT, WPARAM, LPARAM)
{
    if (m_worker) m_worker->FrameConsumed();
    Invalidate(FALSE);
    return 0;
}

void sosci_panel::OnDestroy()
{
    if (m_timerRunning) {
        KillTimer(kTimerId);
        m_timerRunning = false;
    }
    m_worker.reset();  // joins the render thread
    m_stream.release();
    SetMsgHandled(FALSE);
}

void sosci_panel::OnContextMenu(CWindow, CPoint point)
{
    if (point.x == -1 && point.y == -1) {
        GetCursorPos(&point);
    }

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) return;

    AppendMenuW(menu, MF_STRING | (m_settings.sweep ? MF_CHECKED : 0), kMenuSweep, L"Sweep mode");
    AppendMenuW(menu, MF_STRING | (m_settings.goniometer ? MF_CHECKED : 0), kMenuGoniometer,
                L"Goniometer (45\u00B0 rotation)");
    AppendMenuW(menu, MF_STRING | (m_settings.swapChannels ? MF_CHECKED : 0), kMenuSwap,
                L"Swap left/right channels");
    AppendMenuW(menu, MF_STRING | (m_settings.upsample ? MF_CHECKED : 0), kMenuUpsample,
                L"Upsample (smooth lines)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuConfigure, L"Configure...");

    const int command = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, m_hWnd, nullptr);
    DestroyMenu(menu);

    sosci::Settings updated = m_settings;
    if (command == static_cast<int>(kMenuSweep)) {
        updated.sweep = !updated.sweep;
        ApplySettings(updated);
    } else if (command == static_cast<int>(kMenuGoniometer)) {
        updated.goniometer = !updated.goniometer;
        ApplySettings(updated);
    } else if (command == static_cast<int>(kMenuSwap)) {
        updated.swapChannels = !updated.swapChannels;
        ApplySettings(updated);
    } else if (command == static_cast<int>(kMenuUpsample)) {
        updated.upsample = !updated.upsample;
        ApplySettings(updated);
    } else if (command == static_cast<int>(kMenuConfigure)) {
        CConfigDialog dialog(*this);
        dialog.DoModal(m_hWnd);
    }
}

void sosci_panel::OnPaint(CDCHandle)
{
    CPaintDC paintDC(m_hWnd);

    RECT client{};
    GetClientRect(&client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;

    bool have = false;
    if (m_worker) {
        have = m_worker->CopyFrame(m_paintBits, m_paintW, m_paintH);
    }
    if (!have || m_paintW <= 0 || m_paintH <= 0 ||
        m_paintBits.size() < static_cast<size_t>(m_paintW) * m_paintH) {
        FillRect(paintDC, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = m_paintW;
    info.bmiHeader.biHeight = -m_paintH;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    // The Real and Vector display pictures are square: keep their shape and
    // fill the rest of the panel with black. Other overlays follow the panel.
    int destX = 0, destY = 0, destW = width, destH = height;
    const double frameAspect = static_cast<double>(m_paintW) / m_paintH;
    const double clientAspect = static_cast<double>(width) / height;
    if (std::fabs(frameAspect / clientAspect - 1.0) > 0.02) {
        if (frameAspect > clientAspect) {
            destH = std::max(1, static_cast<int>(std::lround(width / frameAspect)));
        } else {
            destW = std::max(1, static_cast<int>(std::lround(height * frameAspect)));
        }
        destX = (width - destW) / 2;
        destY = (height - destH) / 2;
        FillRect(paintDC, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    }

    if (m_paintW != destW || m_paintH != destH) {
        SetStretchBltMode(paintDC, HALFTONE);
        SetBrushOrgEx(paintDC, 0, 0, nullptr);
    }
    StretchDIBits(paintDC, destX, destY, destW, destH, 0, 0, m_paintW, m_paintH,
                  m_paintBits.data(), &info, DIB_RGB_COLORS, SRCCOPY);
}

// Register the element with the foobar2000 Default User Interface.
namespace {
    using sosci_element_impl = ui_element_impl<sosci_panel>;
    static service_factory_single_t<sosci_element_impl> g_sosci_element_factory;
}
