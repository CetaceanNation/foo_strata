#include "stdafx.h"
#include <libPPUI/win32_op.h>
#include <helpers/BumpableElem.h>

namespace {
static const GUID guid_esplaylist = { 0x7d0548f1, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x30 } };

class esplaylist_element : public ui_element_instance, public CWindowImpl<esplaylist_element> {
public:
    DECLARE_WND_CLASS_EX(TEXT("{7D0548F1-9515-43B0-9422-EA631EC9D930}"), CS_VREDRAW | CS_HREDRAW, -1);
    BEGIN_MSG_MAP_EX(esplaylist_element)
        MSG_WM_ERASEBKGND(on_erase_bkgnd)
        MSG_WM_PAINT(on_paint)
    END_MSG_MAP()

    esplaylist_element(ui_element_config::ptr config, ui_element_instance_callback_ptr callback)
        : config_(config), m_callback(callback) {}
    void initialize_window(HWND parent) { WIN32_OP(Create(parent) != nullptr); }
    HWND get_wnd() { return *this; }
    void set_configuration(ui_element_config::ptr config) { config_ = config; }
    ui_element_config::ptr get_configuration() { return config_; }
    void notify(const GUID& what, t_size, const void*, t_size) {
        if (what == ui_element_notify_colors_changed || what == ui_element_notify_font_changed) Invalidate();
    }
    static GUID g_get_guid() { return guid_esplaylist; }
    static GUID g_get_subclass() { return ui_element_subclass_playlist_renderers; }
    static void g_get_name(pfc::string_base& out) { out = "Strata"; }
    static ui_element_config::ptr g_get_default_configuration() { return ui_element_config::g_create_empty(g_get_guid()); }
    static const char* g_get_description() { return "Native layered album and playlist view."; }

private:
    BOOL on_erase_bkgnd(CDCHandle dc) {
        CRect rc; GetClientRect(&rc);
        CBrush brush;
        WIN32_OP_D(brush.CreateSolidBrush(m_callback->query_std_color(ui_color_background)) != nullptr);
        dc.FillRect(&rc, brush);
        return TRUE;
    }
    void on_paint(CDCHandle) {
        CPaintDC dc(*this);
        CRect rc; GetClientRect(&rc);
        dc.SetBkMode(TRANSPARENT);
        dc.SetTextColor(m_callback->query_std_color(ui_color_text));
        SelectObjectScope font(dc, m_callback->query_font_ex(ui_font_default));
        dc.DrawText(_T("Strata - UI Element scaffold"), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    ui_element_config::ptr config_;
protected:
    const ui_element_instance_callback_ptr m_callback;
};

class esplaylist_element_impl : public ui_element_impl_withpopup<esplaylist_element> {};
static service_factory_single_t<esplaylist_element_impl> factory;
}
