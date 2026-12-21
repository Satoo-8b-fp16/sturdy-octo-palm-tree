#include "stdafx.h"
#include "SosciPanel.h"

namespace {
const GUID guid_sosci = {0x8b1b61d2,0x9b4f,0x4d77,{0x91,0x43,0x3a,0x6e,0x22,0x70,0x4c,0x51}};
constexpr UINT_PTR kTimer = 1;
constexpr double kWindow = 0.045;

void stroke(HDC dc, const std::vector<POINT>& pts, COLORREF colour, int width) {
    if (pts.size() < 2) return;
    HPEN pen = CreatePen(PS_SOLID, width, colour);
    HGDIOBJ old = SelectObject(dc, pen);
    Polyline(dc, pts.data(), static_cast<int>(pts.size()));
    SelectObject(dc, old);
    DeleteObject(pen);
}
}

sosci_panel::sosci_panel(ui_element_config::ptr, ui_element_instance_callback::ptr cb) : m_callback(cb) {}
sosci_panel::~sosci_panel() { if (m_timerRunning && m_hWnd) KillTimer(kTimer); }

void sosci_panel::initialize_window(HWND parent) {
    WIN32_OP(Create(parent,nullptr,nullptr,WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|WS_CLIPCHILDREN,0)!=nullptr);
    AcquireAudio();
    SetTimer(kTimer,33);
    m_timerRunning = true;
}
void sosci_panel::AcquireAudio() {
    m_stream.release();
    try {
        static_api_ptr_t<visualisation_manager> manager;
        manager->create_stream(m_stream,0);
        if (m_stream.is_valid()) {
            m_stream->request_backlog(1.0);
            m_stream->set_channel_mode(visualisation_stream_v2::channel_mode_default);
        }
    } catch (...) { m_stream.release(); }
}
HWND sosci_panel::get_wnd(){return m_hWnd;}
ui_element_min_max_info sosci_panel::get_min_max_info(){return {};}
GUID sosci_panel::g_get_guid(){return guid_sosci;}
GUID sosci_panel::g_get_subclass(){return ui_element_subclass_playback_information;}
void sosci_panel::g_get_name(pfc::string_base& out){out="SOSCI Visualiser";}
const char* sosci_panel::g_get_description(){return "Oscilloscope visualiser panel: stereo waveform and XY/Lissajous.";}
ui_element_config::ptr sosci_panel::g_get_default_configuration(){return ui_element_config::g_create(g_get_guid(),nullptr,0);}
void sosci_panel::set_configuration(ui_element_config::ptr){}
ui_element_config::ptr sosci_panel::get_configuration(){return ui_element_config::g_create(g_get_guid(),nullptr,0);}
void sosci_panel::notify(const GUID& what,t_size,const void*,t_size){
    if(what==ui_element_notify_colors_changed||what==ui_element_notify_font_changed) if(m_hWnd) Invalidate(FALSE);
}
BOOL sosci_panel::OnEraseBackground(CDCHandle){return TRUE;}
void sosci_panel::OnSize(UINT,CSize){if(m_hWnd)Invalidate(FALSE);}

void sosci_panel::OnTimer(UINT_PTR id) {
    if(id!=kTimer)return;
    if(!m_stream.is_valid()){AcquireAudio();return;}
    double now=0;
    if(!m_stream->get_absolute_time(now))return;
    audio_chunk_impl chunk;
    if(m_stream->get_chunk_absolute(chunk,(std::max)(0.0,now-kWindow),kWindow)) {
        const auto channels=chunk.get_channels(), count=chunk.get_sample_count();
        const auto* data=chunk.get_data();
        if(data&&channels&&count) {
            m_left.clear();m_right.clear();m_left.reserve(count);m_right.reserve(count);
            for(t_size i=0;i<count;++i) {
                const t_size base=i*channels;
                float l=static_cast<float>(data[base]);
                float r=channels>1?static_cast<float>(data[base+1]):l;
                m_left.push_back((std::clamp)(l,-1.0f,1.0f));
                m_right.push_back((std::clamp)(r,-1.0f,1.0f));
            }
            Invalidate(FALSE);
        }
    }
}

void sosci_panel::DrawWaveform(HDC dc,const RECT& rc) {
    int w=rc.right-rc.left,h=rc.bottom-rc.top;
    if(w<4||h<4)return;
    int lane=h/2, c1=rc.top+lane/2, c2=rc.top+lane+lane/2, amp=(std::max)(2,lane*42/100);
    HPEN grid=CreatePen(PS_SOLID,1,RGB(27,48,43));HGDIOBJ old=SelectObject(dc,grid);
    MoveToEx(dc,rc.left,c1,nullptr);LineTo(dc,rc.right,c1);
    MoveToEx(dc,rc.left,c2,nullptr);LineTo(dc,rc.right,c2);
    MoveToEx(dc,rc.left,rc.top+lane,nullptr);LineTo(dc,rc.right,rc.top+lane);
    SelectObject(dc,old);DeleteObject(grid);
    auto points=[&](const std::vector<float>& v,int centre){
        std::vector<POINT> p;if(v.empty())return p;p.reserve(w);
        for(int x=0;x<w;++x){size_t i=v.size()==1?0:static_cast<size_t>((double(x)/(w-1))*(v.size()-1));p.push_back({rc.left+x,centre-int(v[i]*amp)});}return p;
    };
    auto l=points(m_left,c1),r=points(m_right,c2);
    stroke(dc,l,RGB(20,92,62),5);stroke(dc,l,RGB(37,220,133),2);
    stroke(dc,r,RGB(20,82,104),5);stroke(dc,r,RGB(65,190,235),2);
}
void sosci_panel::DrawXY(HDC dc,const RECT& rc) {
    int w=rc.right-rc.left,h=rc.bottom-rc.top;if(w<4||h<4||m_left.empty())return;
    int cx=rc.left+w/2,cy=rc.top+h/2,scale=(std::min)(w,h)*43/100;
    HPEN grid=CreatePen(PS_SOLID,1,RGB(27,48,43));HGDIOBJ old=SelectObject(dc,grid);
    MoveToEx(dc,cx,rc.top,nullptr);LineTo(dc,cx,rc.bottom);MoveToEx(dc,rc.left,cy,nullptr);LineTo(dc,rc.right,cy);
    SelectObject(dc,old);DeleteObject(grid);
    size_t n=(std::min)(m_left.size(),m_right.size());std::vector<POINT> p;p.reserve(n);
    for(size_t i=0;i<n;++i)p.push_back({cx+int(m_left[i]*scale),cy-int(m_right[i]*scale)});
    stroke(dc,p,RGB(20,92,62),5);stroke(dc,p,RGB(68,235,150),2);
}
void sosci_panel::OnPaint(CDCHandle) {
    CPaintDC dc(m_hWnd);RECT rc{};GetClientRect(&rc);
    HBRUSH bg=CreateSolidBrush(RGB(5,9,10));FillRect(dc,&rc,bg);DeleteObject(bg);
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(111,143,132));
    const wchar_t* title=m_mode?L"XY / LISSAJOUS":L"STEREO WAVEFORM";
    TextOutW(dc,10,8,title,lstrlenW(title));
    RECT graph=rc;graph.top+=28;if(m_mode)DrawXY(dc,graph);else DrawWaveform(dc,graph);
    if(m_left.empty()){const wchar_t* msg=L"Waiting for audio...";TextOutW(dc,10,36,msg,lstrlenW(msg));}
}
void sosci_panel::OnContextMenu(CWindow,CPoint pt) {
    if(pt.x==-1&&pt.y==-1)GetCursorPos(&pt);
    HMENU menu=CreatePopupMenu();if(!menu)return;
    AppendMenuW(menu,MF_STRING|(m_mode==0?MF_CHECKED:0),1,L"Stereo waveform");
    AppendMenuW(menu,MF_STRING|(m_mode==1?MF_CHECKED:0),2,L"XY / Lissajous");
    int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,m_hWnd,nullptr);DestroyMenu(menu);
    if(cmd==1||cmd==2){m_mode=cmd-1;Invalidate(FALSE);}
}
void sosci_panel::OnDestroy(){if(m_timerRunning){KillTimer(kTimer);m_timerRunning=false;}m_stream.release();SetMsgHandled(FALSE);}
namespace { using sosci_element_impl=ui_element_impl<sosci_panel>; static service_factory_single_t<sosci_element_impl> g_sosci_element_factory; }
