#pragma once

#include "stdafx.h"
#include "SosciCore.h"
#include "FrameWorker.h"

// Default UI element: an XY oscilloscope driven by foobar2000's visualisation
// stream and rendered with the sosci (osci-render) beam model.
class sosci_panel :
    public ui_element_instance,
    public CWindowImpl<sosci_panel>
{
public:
    DECLARE_WND_CLASS_EX(
        TEXT("{3C0E5B7A-8B1D-4E52-9D43-6A1F2C7E9B05}"),
        CS_HREDRAW | CS_VREDRAW,
        COLOR_WINDOW
    );

    sosci_panel(ui_element_config::ptr config, ui_element_instance_callback::ptr callback);
    ~sosci_panel();

    void initialize_window(HWND parent);
    HWND get_wnd() override;
    ui_element_min_max_info get_min_max_info() override;

    void set_configuration(ui_element_config::ptr config) override;
    ui_element_config::ptr get_configuration() override;

    static GUID g_get_guid();
    static GUID g_get_subclass();
    static void g_get_name(pfc::string_base& out);
    static const char* g_get_description();
    static ui_element_config::ptr g_get_default_configuration();

    void notify(const GUID& what, t_size param1, const void* param2, t_size param2Size) override;

    // Used by the settings dialog.
    const sosci::Settings& GetSettings() const { return m_settings; }
    void ApplySettings(const sosci::Settings& settings);
    float BeatSweepMs() const { return m_worker ? m_worker->BeatSweepMs() : 0.0f; }

    BEGIN_MSG_MAP_EX(sosci_panel)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_SIZE(OnSize)
        MSG_WM_TIMER(OnTimer)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_CONTEXTMENU(OnContextMenu)
        MESSAGE_HANDLER_EX(FrameWorker::kFrameReady, OnFrameReady)
    END_MSG_MAP()

private:
    void PumpAudio();
    void EnsureStream();
    void StartTimer();

    void OnPaint(CDCHandle dc);
    BOOL OnEraseBackground(CDCHandle dc);
    void OnSize(UINT type, CSize size);
    void OnTimer(UINT_PTR timerId);
    void OnDestroy();
    void OnContextMenu(CWindow wnd, CPoint point);
    LRESULT OnFrameReady(UINT msg, WPARAM wParam, LPARAM lParam);

    const ui_element_instance_callback::ptr m_callback;
    sosci::Settings m_settings;

    std::unique_ptr<FrameWorker> m_worker;
    service_ptr_t<visualisation_stream> m_stream;
    bool m_timerRunning = false;

    bool m_haveTime = false;
    double m_lastStreamTime = 0.0;
    LONGLONG m_lastTick = 0;
    LONGLONG m_tickFrequency = 1;

    std::vector<uint32_t> m_paintBits;
    int m_paintW = 0, m_paintH = 0;
};
