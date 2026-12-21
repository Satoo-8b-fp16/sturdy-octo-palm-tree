#pragma once
#include "stdafx.h"

class sosci_panel : public ui_element_instance, public CWindowImpl<sosci_panel> {
public:
    DECLARE_WND_CLASS_EX(TEXT("foo_sosci_visualiser"), CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)
    sosci_panel(ui_element_config::ptr config, ui_element_instance_callback::ptr callback);
    ~sosci_panel();
    void initialize_window(HWND parent);
    HWND get_wnd() override;
    ui_element_min_max_info get_min_max_info() override;
    void set_configuration(ui_element_config::ptr config) override;
    ui_element_config::ptr get_configuration() override;
    void notify(const GUID& what, t_size p1, const void* p2, t_size p2s) override;
    static GUID g_get_guid();
    static GUID g_get_subclass();
    static void g_get_name(pfc::string_base& out);
    static const char* g_get_description();
    static ui_element_config::ptr g_get_default_configuration();
    BEGIN_MSG_MAP_EX(sosci_panel)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_SIZE(OnSize)
        MSG_WM_TIMER(OnTimer)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_CONTEXTMENU(OnContextMenu)
    END_MSG_MAP()
private:
    void OnPaint(CDCHandle dc);
    BOOL OnEraseBackground(CDCHandle dc);
    void OnSize(UINT type, CSize size);
    void OnTimer(UINT_PTR id);
    void OnDestroy();
    void OnContextMenu(CWindow wnd, CPoint point);
    void AcquireAudio();
    void DrawWaveform(HDC dc, const RECT& rc);
    void DrawXY(HDC dc, const RECT& rc);
    ui_element_instance_callback::ptr m_callback;
    visualisation_stream_v2::ptr m_stream;
    std::vector<float> m_left, m_right;
    int m_mode = 0;
    bool m_timerRunning = false;
};
