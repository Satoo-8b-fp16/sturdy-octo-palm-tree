#pragma once

#include "stdafx.h"
#include "resource.h"
#include "SosciCore.h"

class sosci_panel;

// Modal settings dialog of one panel. Every change is applied live so the
// scope can be tuned while watching it; "Cancel" restores what the panel had
// when the dialog opened. The controls are generated from a parameter table.
class CConfigDialog : public CDialogImpl<CConfigDialog> {
public:
    enum { IDD = IDD_CONFIG };

    explicit CConfigDialog(sosci_panel& panel);

    BEGIN_MSG_MAP_EX(CConfigDialog)
        MSG_WM_INITDIALOG(OnInitDialog)
        MESSAGE_HANDLER_EX(WM_HSCROLL, OnScroll)
        COMMAND_ID_HANDLER_EX(IDOK, OnOk)
        COMMAND_ID_HANDLER_EX(IDCANCEL, OnCancel)
        COMMAND_ID_HANDLER_EX(IDC_RESET, OnReset)
        MSG_WM_TIMER(OnTimer)
        COMMAND_RANGE_HANDLER_EX(IDC_PARAM_BASE, IDC_PARAM_BASE + 199, OnParamCommand)
    END_MSG_MAP()

private:
    struct Param {
        enum Kind { Header, Slider, Check, Combo } kind = Slider;
        std::wstring label;
        double lo = 0.0, hi = 1.0;
        int decimals = 2;
        std::vector<std::wstring> options;
        std::function<double(const sosci::Settings&)> get;
        std::function<void(sosci::Settings&, double)> set;
        int column = 0;
        // The beat trigger checkbox, and the level-trigger controls it replaces.
        enum Role { Other, BeatTrigger, LevelTrigger } role = Other;
        HWND control = nullptr;
        HWND valueText = nullptr;
    };

    BOOL OnInitDialog(CWindow focus, LPARAM param);
    LRESULT OnScroll(UINT msg, WPARAM wParam, LPARAM lParam);
    void OnOk(UINT code, int id, CWindow control);
    void OnCancel(UINT code, int id, CWindow control);
    void OnReset(UINT code, int id, CWindow control);
    void OnParamCommand(UINT code, int id, CWindow control);

    void BuildParams();
    void CreateControls();
    void LoadControls();
    void UpdateValueText(const Param& p);
    void Commit();
    void OnTimer(UINT_PTR timerId);
    void UpdateBeatControls();

    sosci_panel& m_panel;
    const sosci::Settings m_original;
    sosci::Settings m_current;
    std::vector<Param> m_params;
};
