#include "stdafx.h"
#include <commctrl.h>
#include "ConfigDialog.h"
#include "SosciPanel.h"

#pragma comment(lib, "comctl32.lib")

namespace {
    constexpr int kTrackSteps = 1000;
    const int kResolutions[] = {256, 384, 512, 768, 1024};
}

CConfigDialog::CConfigDialog(sosci_panel& panel) :
    m_panel(panel),
    m_original(panel.GetSettings()),
    m_current(panel.GetSettings())
{
}

void CConfigDialog::BuildParams()
{
    using S = sosci::Settings;
    m_params.clear();

    auto header = [&](const wchar_t* text, int column) {
        Param p;
        p.kind = Param::Header;
        p.label = text;
        p.column = column;
        m_params.push_back(std::move(p));
    };
    auto slider = [&](const wchar_t* label, int column, double lo, double hi, int decimals,
                      std::function<double(const S&)> get, std::function<void(S&, double)> set) {
        Param p;
        p.kind = Param::Slider;
        p.label = label;
        p.column = column;
        p.lo = lo;
        p.hi = hi;
        p.decimals = decimals;
        p.get = std::move(get);
        p.set = std::move(set);
        m_params.push_back(std::move(p));
    };
    auto check = [&](const wchar_t* label, int column, std::function<double(const S&)> get,
                     std::function<void(S&, double)> set) {
        Param p;
        p.kind = Param::Check;
        p.label = label;
        p.column = column;
        p.get = std::move(get);
        p.set = std::move(set);
        m_params.push_back(std::move(p));
    };
    auto combo = [&](const wchar_t* label, int column, std::vector<std::wstring> options,
                     std::function<double(const S&)> get, std::function<void(S&, double)> set) {
        Param p;
        p.kind = Param::Combo;
        p.label = label;
        p.column = column;
        p.options = std::move(options);
        p.get = std::move(get);
        p.set = std::move(set);
        m_params.push_back(std::move(p));
    };

#define FSLIDER(label, col, lo, hi, dec, field) \
    slider(label, col, lo, hi, dec, [](const S& s) { return static_cast<double>(s.field); }, \
           [](S& s, double v) { s.field = static_cast<float>(v); })
#define BCHECK(label, col, field) \
    check(label, col, [](const S& s) { return s.field ? 1.0 : 0.0; }, \
          [](S& s, double v) { s.field = v > 0.5; })

    header(L"Light", 0);
    FSLIDER(L"Persistence", 0, 0.0, 6.0, 2, persistence);
    FSLIDER(L"Intensity", 0, 0.0, 50.0, 1, intensity);
    FSLIDER(L"Focus", 0, 0.3, 10.0, 2, focus);
    FSLIDER(L"Glow", 0, 0.0, 1.0, 2, glow);
    FSLIDER(L"Afterglow", 0, 0.0, 10.0, 1, afterglow);
    FSLIDER(L"Overexposure", 0, 0.0, 1.0, 2, overexposure);
    FSLIDER(L"Noise", 0, 0.0, 1.0, 2, noise);
    FSLIDER(L"Ambient light", 0, 0.0, 5.0, 2, ambient);
    header(L"Colour", 0);
    FSLIDER(L"Beam hue", 0, 0.0, 359.0, 0, hue);
    FSLIDER(L"Beam saturation", 0, 0.0, 5.0, 2, lineSaturation);
    FSLIDER(L"Screen hue", 0, 0.0, 359.0, 0, screenHue);
    FSLIDER(L"Screen saturation", 0, 0.0, 5.0, 2, screenSaturation);
    header(L"Display", 0);
    combo(L"Mode", 0,
          {L"XY", L"XYZ (channel 3 = brightness)", L"XYRGB (channels 4-6 = colour)"},
          [](const S& s) { return static_cast<double>(s.mode - 1); },
          [](S& s, double v) { s.mode = static_cast<int>(v) + 1; });
    combo(L"Screen overlay", 0, {L"Empty", L"Graticule", L"Smudged", L"Smudged graticule"},
          [](const S& s) { return static_cast<double>(s.overlay - 1); },
          [](S& s, double v) { s.overlay = static_cast<int>(v) + 1; });
    combo(L"Render size (px)", 0, {L"256", L"384", L"512", L"768", L"1024"},
          [](const S& s) {
              int best = 0;
              for (int i = 0; i < 5; ++i) {
                  if (std::abs(kResolutions[i] - s.resolution) < std::abs(kResolutions[best] - s.resolution)) best = i;
              }
              return static_cast<double>(best);
          },
          [](S& s, double v) { s.resolution = kResolutions[std::clamp(static_cast<int>(v), 0, 4)]; });

    header(L"Signal", 1);
    FSLIDER(L"Smoothing", 1, 0.0, 1.0, 2, smoothing);
    FSLIDER(L"Stereo (Y delay)", 1, 0.0, 1.0, 2, stereo);
    FSLIDER(L"X scale", 1, -3.0, 3.0, 2, xScale);
    FSLIDER(L"Y scale", 1, -3.0, 3.0, 2, yScale);
    FSLIDER(L"X offset", 1, -1.0, 1.0, 2, xOffset);
    FSLIDER(L"Y offset", 1, -1.0, 1.0, 2, yOffset);
    BCHECK(L"Upsample (6x Lanczos, smooth lines)", 1, upsample);
    BCHECK(L"Swap left/right channels (X <-> Y)", 1, swapChannels);
    BCHECK(L"Flip horizontally", 1, flipH);
    BCHECK(L"Flip vertically", 1, flipV);
    BCHECK(L"Goniometer (45 degree rotation)", 1, goniometer);
    BCHECK(L"Shutter sync (even brightness over a frame)", 1, shutterSync);
    header(L"Sweep (classic oscilloscope trace)", 1);
    BCHECK(L"Sweep mode", 1, sweep);
    BCHECK(L"Beat sync (one sweep per beat)", 1, beatSync);
    m_params.back().role = Param::BeatSync;
    FSLIDER(L"Sweep time (ms)", 1, 1.0, 1000.0, 0, sweepMs);
    m_params.back().role = Param::SweepTime;
    FSLIDER(L"Trigger level", 1, -1.0, 1.0, 2, triggerValue);
    m_params.back().role = Param::Trigger;
    combo(L"Trigger channel", 1, {L"Left (channel 1)", L"Right (channel 2)"},
          [](const S& s) { return static_cast<double>(s.triggerSource); },
          [](S& s, double v) { s.triggerSource = static_cast<int>(v); });
    m_params.back().role = Param::Trigger;
    combo(L"Trigger slope", 1, {L"Rising", L"Falling"},
          [](const S& s) { return static_cast<double>(s.triggerSlope); },
          [](S& s, double v) { s.triggerSlope = static_cast<int>(v); });
    m_params.back().role = Param::Trigger;

#undef FSLIDER
#undef BCHECK
}

BOOL CConfigDialog::OnInitDialog(CWindow, LPARAM)
{
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    BuildParams();
    CreateControls();
    LoadControls();
    SetTimer(1, 250);  // follows the detected tempo
    return TRUE;
}

void CConfigDialog::CreateControls()
{
    HDC screen = ::GetDC(nullptr);
    const int dpi = ::GetDeviceCaps(screen, LOGPIXELSX);
    ::ReleaseDC(nullptr, screen);
    const double scale = dpi / 96.0;
    auto px = [&](int v) { return static_cast<int>(v * scale + 0.5); };

    const HFONT font = reinterpret_cast<HFONT>(SendMessage(WM_GETFONT, 0, 0));
    const HINSTANCE instance = core_api::get_my_instance();

    const int columnWidth = px(330);
    const int labelWidth = px(120);
    const int controlWidth = px(150);
    const int valueWidth = px(46);
    const int rowHeight = px(25);
    const int margin = px(12);

    int rowOfColumn[2] = {0, 0};
    for (size_t i = 0; i < m_params.size(); ++i) {
        Param& p = m_params[i];
        const int id = IDC_PARAM_BASE + static_cast<int>(i);
        const int x = margin + p.column * columnWidth;
        const int y = margin + rowOfColumn[p.column] * rowHeight;
        ++rowOfColumn[p.column];

        auto makeLabel = [&](const wchar_t* text, int lx, int ly, int w) {
            HWND h = ::CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                                       lx, ly + px(3), w, px(16), m_hWnd, nullptr, instance, nullptr);
            ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            return h;
        };

        switch (p.kind) {
        case Param::Header: {
            HWND h = makeLabel(p.label.c_str(), x, y + px(4), columnWidth - px(12));
            // Bold-ish separation: draw the header text in upper case.
            std::wstring upper = p.label;
            for (auto& c : upper) c = static_cast<wchar_t>(std::towupper(c));
            ::SetWindowTextW(h, upper.c_str());
            break;
        }
        case Param::Slider:
            makeLabel(p.label.c_str(), x, y, labelWidth);
            p.control = ::CreateWindowExW(0, TRACKBAR_CLASSW, L"",
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
                                          x + labelWidth, y, controlWidth, px(22), m_hWnd,
                                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
            ::SendMessageW(p.control, TBM_SETRANGE, TRUE, MAKELPARAM(0, kTrackSteps));
            ::SendMessageW(p.control, TBM_SETPAGESIZE, 0, kTrackSteps / 10);
            p.valueText = makeLabel(L"", x + labelWidth + controlWidth + px(4), y, valueWidth);
            break;
        case Param::Check:
            p.control = ::CreateWindowExW(0, L"BUTTON", p.label.c_str(),
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                          x, y + px(2), columnWidth - px(16), px(18), m_hWnd,
                                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
            ::SendMessageW(p.control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            break;
        case Param::Combo:
            makeLabel(p.label.c_str(), x, y, labelWidth);
            p.control = ::CreateWindowExW(0, L"COMBOBOX", L"",
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                                          x + labelWidth, y, controlWidth + valueWidth, px(160), m_hWnd,
                                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
            ::SendMessageW(p.control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            for (const auto& option : p.options) {
                ::SendMessageW(p.control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option.c_str()));
            }
            break;
        }
    }

    const int rows = std::max(rowOfColumn[0], rowOfColumn[1]);
    const int clientW = margin * 2 + columnWidth * 2 - px(10);
    const int buttonH = px(24);
    const int clientH = margin + rows * rowHeight + px(10) + buttonH + margin;

    RECT rect = {0, 0, clientW, clientH};
    const DWORD style = static_cast<DWORD>(GetWindowLongPtr(GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtr(GWL_EXSTYLE));
    ::AdjustWindowRectEx(&rect, style, FALSE, exStyle);
    SetWindowPos(nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    // Bottom-right button row.
    const int buttonW = px(80);
    const int buttonY = clientH - margin - buttonH;
    const int ids[3] = {IDC_RESET, IDCANCEL, IDOK};
    for (int i = 0; i < 3; ++i) {
        HWND b = GetDlgItem(ids[i]);
        if (b) {
            ::SetWindowPos(b, nullptr, clientW - margin - buttonW * (i + 1) - px(6) * i, buttonY,
                           buttonW, buttonH, SWP_NOZORDER);
            ::SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
    }
    CenterWindow(GetParent());
}

void CConfigDialog::UpdateValueText(const Param& p)
{
    if (!p.valueText || !p.get) return;
    wchar_t text[32];
    swprintf_s(text, L"%.*f", p.decimals, p.get(m_current));
    ::SetWindowTextW(p.valueText, text);
}

void CConfigDialog::LoadControls()
{
    for (const Param& p : m_params) {
        if (!p.control || !p.get) continue;
        const double v = p.get(m_current);
        switch (p.kind) {
        case Param::Slider: {
            const double t = (v - p.lo) / (p.hi - p.lo);
            ::SendMessageW(p.control, TBM_SETPOS, TRUE,
                           static_cast<LPARAM>(std::lround(std::clamp(t, 0.0, 1.0) * kTrackSteps)));
            UpdateValueText(p);
            break;
        }
        case Param::Check:
            ::SendMessageW(p.control, BM_SETCHECK, v > 0.5 ? BST_CHECKED : BST_UNCHECKED, 0);
            break;
        case Param::Combo:
            ::SendMessageW(p.control, CB_SETCURSEL, static_cast<WPARAM>(v), 0);
            break;
        default:
            break;
        }
    }
    UpdateBeatControls();
}

// While beat sync drives the sweep, the manual sweep time and trigger controls
// are greyed out and the sweep time shows what the detector picked.
void CConfigDialog::UpdateBeatControls()
{
    const bool active = m_current.sweep && m_current.beatSync;
    const float detected = active ? m_panel.BeatSweepMs() : 0.0f;
    for (const Param& p : m_params) {
        if (!p.control) continue;
        if (p.role == Param::BeatSync) {
            wchar_t text[96];
            if (detected > 0.0f) {
                swprintf_s(text, L"%s: %.0f BPM", p.label.c_str(), 60000.0 / detected);
            } else {
                swprintf_s(text, L"%s", p.label.c_str());
            }
            wchar_t old[96] = {};
            ::GetWindowTextW(p.control, old, 96);
            if (wcscmp(old, text) != 0) ::SetWindowTextW(p.control, text);
        } else if (p.role == Param::SweepTime || p.role == Param::Trigger) {
            ::EnableWindow(p.control, !active);
        }
        if (p.role == Param::SweepTime) {
            const double ms = detected > 0.0f ? detected : p.get(m_current);
            const double t = (ms - p.lo) / (p.hi - p.lo);
            ::SendMessageW(p.control, TBM_SETPOS, TRUE,
                           static_cast<LPARAM>(std::lround(std::clamp(t, 0.0, 1.0) * kTrackSteps)));
            wchar_t value[32];
            swprintf_s(value, L"%.0f", ms);
            ::SetWindowTextW(p.valueText, value);
        }
    }
}

void CConfigDialog::OnTimer(UINT_PTR)
{
    UpdateBeatControls();
}

void CConfigDialog::Commit()
{
    m_current.sanitize();
    m_panel.ApplySettings(m_current);
    UpdateBeatControls();
}

LRESULT CConfigDialog::OnScroll(UINT, WPARAM, LPARAM lParam)
{
    const HWND source = reinterpret_cast<HWND>(lParam);
    for (Param& p : m_params) {
        if (p.kind != Param::Slider || p.control != source) continue;
        const LRESULT pos = ::SendMessageW(p.control, TBM_GETPOS, 0, 0);
        const double v = p.lo + (p.hi - p.lo) * static_cast<double>(pos) / kTrackSteps;
        p.set(m_current, v);
        UpdateValueText(p);
        Commit();
        break;
    }
    return 0;
}

void CConfigDialog::OnParamCommand(UINT code, int id, CWindow)
{
    const size_t index = static_cast<size_t>(id - IDC_PARAM_BASE);
    if (index >= m_params.size()) return;
    Param& p = m_params[index];
    if (p.kind == Param::Check && code == BN_CLICKED) {
        const bool on = ::SendMessageW(p.control, BM_GETCHECK, 0, 0) == BST_CHECKED;
        p.set(m_current, on ? 1.0 : 0.0);
        Commit();
    } else if (p.kind == Param::Combo && code == CBN_SELCHANGE) {
        const LRESULT sel = ::SendMessageW(p.control, CB_GETCURSEL, 0, 0);
        if (sel != CB_ERR) {
            p.set(m_current, static_cast<double>(sel));
            Commit();
        }
    }
}

void CConfigDialog::OnOk(UINT, int, CWindow)
{
    EndDialog(IDOK);
}

void CConfigDialog::OnCancel(UINT, int, CWindow)
{
    m_panel.ApplySettings(m_original);
    EndDialog(IDCANCEL);
}

void CConfigDialog::OnReset(UINT, int, CWindow)
{
    m_current = sosci::Settings();
    LoadControls();
    Commit();
}
