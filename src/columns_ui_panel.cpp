#include "strata_common.h"
#pragma comment(lib, "gdiplus.lib")

namespace strata {

class esplaylist_group_drop_source final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == IID_IDropSource) {
            *out = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = static_cast<ULONG>(InterlockedDecrement(&m_refs));
        if (!refs) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape) return DRAGDROP_S_CANCEL;
        return (keys & MK_LBUTTON) ? S_OK : DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    LONG m_refs{ 1 };
};


class esplaylist_columns_panel : public uie::container_uie_window_v3 {
public:
    const GUID& get_extension_guid() const override { return guid_esplaylist_panel; }
    void get_name(pfc::string_base& out) const override { out = "Strata"; }
    void get_category(pfc::string_base& out) const override { out = "Playlist views"; }
    unsigned get_type() const override { return uie::type_panel | uie::type_playlist; }
    uie::container_window_v3_config get_window_config() override {
        uie::container_window_v3_config config{ L"{7D0548F2-9515-43B0-9422-EA631EC9D931}", false, CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS };
        config.window_styles |= WS_VSCROLL;
        return config;
    }

    LRESULT on_message(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_CREATE: {
            g_open_panels.push_back(wnd);
            m_settings = g_panel_preferences.get();
            if (m_settings.version < 2) {
                // Version 1 used 0=send, 1=select, 2=no action. The new default
                // replaces the active playlist; append remains an explicit setting.
                m_settings.double_click = m_settings.double_click == 0 ? 0 : (m_settings.double_click == 1 ? 2 : 3);
                m_settings.version = 2;
                g_panel_preferences.set(m_settings);
            }
            m_browse_library = m_settings.source_mode != 0;
            {
                const auto presets = get_grouping_presets();
                m_current_preset = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(presets.size()) - 1);
            }
            m_search_text = g_saved_search.get().c_str();
            saved_nav_state nav;
            if (decode_nav_state(g_saved_nav_state.get().c_str(), nav) && nav.preset_index == m_current_preset) {
                m_pending_restore_keys.clear();
                m_pending_restore_scrolls.clear();
                for (const auto& entry : nav.path) {
                    m_pending_restore_keys.push_back(entry.key);
                    m_pending_restore_scrolls.push_back(entry.scroll_y);
                }
                m_pending_restore_scroll_y = std::max(0, nav.scroll_y);
                m_scroll_y = m_pending_restore_scroll_y;
            } else {
                m_pending_restore_keys.clear();
                m_pending_restore_scrolls.clear();
                m_pending_restore_scroll_y = std::max(0, static_cast<int>(g_saved_scroll.get()));
                m_scroll_y = m_pending_restore_scroll_y;
            }
            m_tile_scale = std::clamp(static_cast<int>(g_tile_scale.get()), min_tile_scale, max_tile_scale);
            rebuild_tile_font();
            m_restore_state_pending = true;
            m_pending_scroll_apply = true;
            m_search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                10, 8, 240, 26, wnd, reinterpret_cast<HMENU>(100), core_api::get_my_instance(), nullptr);
            if (m_search) {
                SendMessageW(m_search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search tags or enter a query"));
                if (!m_search_text.empty()) {
                    m_setting_search_text = true;
                    SetWindowTextW(m_search, widen(m_search_text.c_str()).c_str());
                    m_setting_search_text = false;
                }
            }
            m_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                wnd, nullptr, core_api::get_my_instance(), nullptr);
            if (m_tooltip) {
                TOOLINFOW ti{ sizeof(ti) };
                ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                ti.hwnd = wnd;
                ti.uId = reinterpret_cast<UINT_PTR>(wnd);
                ti.lpszText = const_cast<LPWSTR>(L"");
                ::SendMessageW(m_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
                ::SendMessageW(m_tooltip, TTM_SETMAXTIPWIDTH, 0, 420);
                ::SendMessageW(m_tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 350);
            }
            apply_window_theme(wnd);
            m_rebuilding = true;
            // Defer initial library query/grouping so foobar2000 finishes painting immediately.
            SetTimer(wnd, library_retry_timer, 50, nullptr);
            return 0;
        }
        case WM_SIZE:
            if (m_search) MoveWindow(m_search, 10, 8, std::max(100, LOWORD(lp) - 20), 26, TRUE);
            rebuild_layout(wnd);
            if (m_pending_scroll_apply && !m_restore_state_pending && HIWORD(lp) > 64 && LOWORD(lp) > 20) {
                m_scroll_y = std::clamp(m_pending_restore_scroll_y, 0, std::max(0, m_content_height - m_view_height));
                m_pending_scroll_apply = false;
            }
            update_scrollbar(wnd);
            InvalidateRect(wnd, nullptr, FALSE);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == 100 && HIWORD(wp) == EN_CHANGE) {
                if (m_setting_search_text) return 0;
                m_keep_scroll_on_search_result = false;
                KillTimer(wnd, search_timer);
                SetTimer(wnd, search_timer, search_delay_ms, nullptr);
            }
            return 0;
        case WM_CTLCOLOREDIT:
            if (reinterpret_cast<HWND>(lp) == m_search) {
                cui::colours::helper colours;
                const auto background = colours.get_colour(cui::colours::colour_background);
                const auto foreground = colours.get_colour(cui::colours::colour_text);
                SetTextColor(reinterpret_cast<HDC>(wp), foreground);
                SetBkColor(reinterpret_cast<HDC>(wp), background);
                SetBkMode(reinterpret_cast<HDC>(wp), OPAQUE);
                if (!m_search_brush || background != m_search_brush_color) {
                    if (m_search_brush) DeleteObject(m_search_brush);
                    m_search_brush = CreateSolidBrush(background);
                    m_search_brush_color = background;
                }
                return reinterpret_cast<LRESULT>(m_search_brush);
            }
            break;
        case WM_CONTEXTMENU: {
            POINT point{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (point.x == -1 && point.y == -1) {
                if (m_selected_group >= 0) {
                    RECT rc{}; GetClientRect(wnd, &rc); point = { rc.left + 20, rc.top + 80 }; ClientToScreen(wnd, &point);
                } else {
                    RECT rc{}; GetClientRect(wnd, &rc); point = { rc.left + 20, rc.top + 40 }; ClientToScreen(wnd, &point);
                }
            }
            POINT client_point = point;
            ScreenToClient(wnd, &client_point);
            const int drawer_index = drawer_group_at_point(wnd, client_point);
            if (drawer_index >= 0) {
                if (!is_drawer_selected(drawer_index)) {
                    clear_selection();
                    set_single_drawer_selection(drawer_index);
                } else {
                    m_drawer_selected = drawer_index;
                }
                show_group_context_for(wnd, m_drawer_groups[drawer_index], point, true, drawer_index);
                return 0;
            }
            const int group_index = group_at_point(wnd, client_point);
            if (group_index >= 0) show_group_context(wnd, group_index, point);
            else show_panel_context(wnd, point);
            return 0;
        }
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && wp == 'A') {
                if (m_drawer_open && !m_drawer_selected_set.empty()) {
                    m_drawer_selected_set.clear();
                    for (size_t i = 0; i < m_drawer_groups.size(); ++i) m_drawer_selected_set.insert(static_cast<int>(i));
                    if (!m_drawer_groups.empty() && m_drawer_selected < 0) m_drawer_selected = 0;
                } else {
                    m_selected_groups.clear();
                    for (int idx : m_visible_groups) m_selected_groups.insert(idx);
                    if (!m_visible_groups.empty() && m_selected_group < 0) m_selected_group = m_visible_groups.front();
                }
                InvalidateRect(wnd, nullptr, FALSE);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (!m_selected_groups.empty() || !m_drawer_selected_set.empty()) {
                    clear_selection();
                    clear_drawer_selection();
                    InvalidateRect(wnd, nullptr, FALSE);
                    return 0;
                }
            }
            break;
        }
        case WM_TIMER:
            if (wp == artwork_timer) {
                KillTimer(wnd, artwork_timer);
                schedule_visible_art(wnd);
                return 0;
            }
            if (wp == library_retry_timer) {
                if (!m_browse_library || library_is_initialized()) {
                    KillTimer(wnd, library_retry_timer);
                    if (m_groups.empty()) rebuild_library(true);
                } else {
                    SetTimer(wnd, library_retry_timer, 250, nullptr);
                }
                return 0;
            }
            if (wp == library_update_timer) {
                KillTimer(wnd, library_update_timer);
                if (m_browse_library) rebuild_library(true);
                return 0;
            }
            if (wp == scroll_save_timer) {
                KillTimer(wnd, scroll_save_timer);
                save_view_state();
                return 0;
            }
            if (wp == search_timer) {
                KillTimer(wnd, search_timer);
                m_search_text = read_search_box();
                g_saved_search = m_search_text.c_str();
                if (m_search_worker.joinable()) m_search_worker.join();
                std::vector<std::pair<int, std::string>> snapshot;
                snapshot.reserve(m_groups.size());
                for (size_t i = 0; i < m_groups.size(); ++i) snapshot.emplace_back(static_cast<int>(i), m_groups[i].search_blob);
                const auto generation = ++m_search_generation;
                const auto query = fold_for_search(m_search_text);
                m_search_worker = std::thread([wnd, generation, query, snapshot = std::move(snapshot)]() mutable {
                    auto* result = new std::vector<int>();
                    result->reserve(snapshot.size());
                    for (const auto& item : snapshot) {
                        if (query.empty() || item.second.find(query) != std::string::npos) result->push_back(item.first);
                    }
                    if (!PostMessageW(wnd, search_result_message, static_cast<WPARAM>(generation), reinterpret_cast<LPARAM>(result))) delete result;
                });
                return 0;
            }
            break;
        case search_result_message: {
            std::unique_ptr<std::vector<int>> result(reinterpret_cast<std::vector<int>*>(lp));
            if (static_cast<uint64_t>(wp) == m_search_generation) {
                cancel_pending_art();
                const int focused_group = m_selected_group;
                m_visible_groups = std::move(*result);
                if (m_drawer_open) {
                    if (std::find(m_visible_groups.begin(), m_visible_groups.end(), m_drawer_parent_index) == m_visible_groups.end())
                        close_drawer_state();
                }
                rebuild_sections_from_visible();
                rebuild_layout(wnd);
                const bool selection_still_visible = focused_group >= 0
                    && std::find(m_visible_groups.begin(), m_visible_groups.end(), focused_group) != m_visible_groups.end();
                if (selection_still_visible) {
                    scroll_to_group(wnd, focused_group, true);
                } else if (!m_keep_scroll_on_search_result) {
                    m_scroll_y = 0;
                }
                m_keep_scroll_on_search_result = false;
                update_scrollbar(wnd);
                invalidate_content(wnd);
                RECT header{ 0, 36, 5000, 64 };
                InvalidateRect(wnd, &header, FALSE);
                schedule_artwork_timer(wnd);
            }
            return 0;
        }
        case grouping_config_changed_message:
            rebuild_library(true);
            return 0;
        case rebuild_result_message: {
            std::unique_ptr<rebuild_result> res(reinterpret_cast<rebuild_result*>(lp));
            if (!res || res->generation != m_rebuild_generation) return 0;
            m_rebuilding = false;
            m_groups = std::move(res->groups);
            m_sections = std::move(res->sections);
            m_group_stack = std::move(res->group_stack);
            m_section_stack = std::move(res->section_stack);
            m_display_mode_stack = std::move(res->display_mode_stack);
            m_group_key_path = std::move(res->group_key_path);
            m_group_path = std::move(res->group_path);
            m_scroll_stack = std::move(res->scroll_stack);
            m_current_preset = res->preset_index;
            m_current_preset_name = std::move(res->preset_name);
            m_layer_names = std::move(res->layer_names);
            m_current_layer_name = std::move(res->layer_name);
            m_current_artwork = res->artwork;
            m_current_display_mode = res->display_mode;
            m_restore_state_pending = false;
            m_scroll_y = res->preserve_state ? res->saved_current_scroll : 0;
            if (res->preserve_state) {
                m_pending_restore_scroll_y = res->saved_current_scroll;
                m_pending_scroll_apply = true;
            } else {
                m_pending_scroll_apply = false;
            }
            close_drawer_state();
            cancel_pending_art();
            m_art.clear(); m_art_lru.clear(); m_art_missing.clear();
            clear_selection();
            filter_groups_now();
            RECT rc{}; GetClientRect(wnd, &rc);
            rebuild_layout(wnd);
            if (rc.bottom > 64 && rc.right > 20 && m_pending_scroll_apply) {
                m_scroll_y = std::clamp(m_pending_restore_scroll_y, 0, std::max(0, m_content_height - m_view_height));
                m_pending_scroll_apply = false;
            }
            update_scrollbar(wnd);
            InvalidateRect(wnd, nullptr, FALSE);
            schedule_visible_art(wnd);
            save_view_state();
            return 0;
        }
        case library_changed_message:
            if (m_browse_library) {
                KillTimer(wnd, library_update_timer);
                SetTimer(wnd, library_update_timer, library_update_delay_ms, nullptr);
            }
            return 0;
        case artwork_result_message: {
            std::unique_ptr<artwork_result> result(reinterpret_cast<artwork_result*>(lp));
            if (result->is_drawer) {
                if (result->generation != m_drawer_art_generation) return 0;
                m_drawer_art_pending.erase(result->group_index);
                m_drawer_art_loaders.erase(result->group_index);
                if (result->image.is_valid()) {
                    m_drawer_art[result->group_index] = result->image;
                    m_drawer_art_lru.push_back(result->group_index);
                    while (m_drawer_art_lru.size() > drawer_art_lru_limit) {
                        const int expired = m_drawer_art_lru.front();
                        m_drawer_art_lru.pop_front();
                        if (expired != result->group_index) m_drawer_art.erase(expired);
                    }
                } else m_drawer_art_missing.insert(result->group_index);
                RECT tile{};
                if (drawer_tile_rect(wnd, result->group_index, tile)) {
                    RECT client{}; GetClientRect(wnd, &client);
                    if (tile.bottom > 64 && tile.top < client.bottom) {
                        tile.top = std::max<LONG>(tile.top, 64);
                        InvalidateRect(wnd, &tile, FALSE);
                    }
                }
                schedule_visible_art(wnd);
                return 0;
            }
            if (result->generation != m_art_generation) return 0;
            m_art_pending.erase(result->group_index);
            m_art_loaders.erase(result->group_index);
            if (result->image.is_valid()) {
                m_art[result->group_index] = result->image;
                m_art_lru.push_back(result->group_index);
                const size_t max_lru = static_cast<size_t>(std::clamp(static_cast<int>(g_advanced_preferences.get().lru_limit), 50, 2000));
                while (m_art_lru.size() > max_lru) {
                    const int expired = m_art_lru.front();
                    m_art_lru.pop_front();
                    if (expired != result->group_index) m_art.erase(expired);
                }
            } else m_art_missing.insert(result->group_index);
            RECT tile{};
            if (tile_rect_for_group(wnd, result->group_index, tile)) {
                RECT client{}; GetClientRect(wnd, &client);
                if (tile.bottom > 64 && tile.top < client.bottom) {
                    tile.top = std::max<LONG>(tile.top, 64);
                    InvalidateRect(wnd, &tile, FALSE);
                }
            }
            schedule_visible_art(wnd);
            return 0;
        }
        case WM_VSCROLL: {
            SCROLLINFO si{ sizeof(si), SIF_ALL };
            GetScrollInfo(wnd, SB_VERT, &si);
            switch (LOWORD(wp)) {
            case SB_LINEUP: si.nTrackPos = std::max(0, m_scroll_y - 96); break;
            case SB_LINEDOWN: si.nTrackPos = m_scroll_y + 96; break;
            case SB_PAGEUP: si.nTrackPos = std::max(0, m_scroll_y - static_cast<int>(si.nPage)); break;
            case SB_PAGEDOWN: si.nTrackPos = m_scroll_y + static_cast<int>(si.nPage); break;
            case SB_THUMBPOSITION: case SB_THUMBTRACK: si.nTrackPos = si.nTrackPos; break;
            default: return 0;
            }
            const int old_scroll_y = m_scroll_y;
            m_scroll_y = std::clamp(si.nTrackPos, 0, std::max(0, m_content_height - m_view_height));
            update_scrollbar(wnd);
            scroll_content(wnd, old_scroll_y);
            SetTimer(wnd, artwork_timer, artwork_delay_ms, nullptr);
            SetTimer(wnd, scroll_save_timer, scroll_save_delay_ms, nullptr);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
                const int steps = delta / WHEEL_DELTA;
                if (steps != 0) {
                    const int next_scale = std::clamp(m_tile_scale + steps * tile_scale_step, min_tile_scale, max_tile_scale);
                    if (next_scale != m_tile_scale) {
                        const double ratio = m_content_height > 0 ? static_cast<double>(m_scroll_y) / m_content_height : 0.0;
                        const int prev_art = m_art_loaded_size;
                        m_tile_scale = next_scale;
                        g_tile_scale.set(m_tile_scale);
                        rebuild_tile_font();
                        cancel_pending_art();
                        if (cur_art_max() > prev_art) {
                            m_art.clear();
                            m_art_lru.clear();
                            m_art_missing.clear();
                            m_drawer_art.clear();
                            m_drawer_art_lru.clear();
                            m_drawer_art_missing.clear();
                            m_art_loaded_size = std::clamp(cur_art_max(), 180, 512);
                        }
                        rebuild_layout(wnd);
                        update_scrollbar(wnd);
                        m_scroll_y = std::clamp(static_cast<int>(std::lround(ratio * m_content_height)), 0, std::max(0, m_content_height - m_view_height));
                        update_scrollbar(wnd);
                        invalidate_content(wnd);
                        schedule_artwork_timer(wnd);
                        SetTimer(wnd, scroll_save_timer, scroll_save_delay_ms, nullptr);
                    }
                }
                return 0;
            }
            const int old_scroll_y = m_scroll_y;
            const int scroll_step = std::max(72, static_cast<int>(std::lround(140.0 * tile_scale_factor())));
            m_scroll_y = std::clamp(m_scroll_y - delta / WHEEL_DELTA * scroll_step, 0, std::max(0, m_content_height - m_view_height));
            update_scrollbar(wnd);
            scroll_content(wnd, old_scroll_y);
            SetTimer(wnd, artwork_timer, artwork_delay_ms, nullptr);
            SetTimer(wnd, scroll_save_timer, scroll_save_delay_ms, nullptr);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const POINT client_point{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (client_point.y >= 38 && client_point.y < 64) {
                for (const auto& crumb : m_breadcrumb_hits) {
                    if (client_point.x >= crumb.first.left && client_point.x < crumb.first.right) {
                        navigate_to_depth(crumb.second);
                        return 0;
                    }
                }
                return 0;
            }
            SetFocus(wnd);
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            m_pending_collapse_click = false;
            if (m_drawer_open && client_point.y >= 64) {
                if (PtInRect(&m_drawer_close_hit, client_point)) {
                    close_drawer(wnd);
                    return 0;
                }
                const int drawer_index = drawer_group_at_point(wnd, client_point);
                if (drawer_index >= 0) {
                    clear_selection();
                    if (shift) {
                        const int anchor = (m_drawer_selection_anchor >= 0) ? m_drawer_selection_anchor
                            : (m_drawer_selected >= 0 ? m_drawer_selected : drawer_index);
                        if (!ctrl) m_drawer_selected_set.clear();
                        const int lo = std::min(anchor, drawer_index);
                        const int hi = std::max(anchor, drawer_index);
                        for (int i = lo; i <= hi; ++i) m_drawer_selected_set.insert(i);
                        m_drawer_selected = drawer_index;
                        m_drawer_selection_anchor = anchor;
                    } else if (ctrl) {
                        if (is_drawer_selected(drawer_index)) {
                            m_drawer_selected_set.erase(drawer_index);
                            m_drawer_selected = m_drawer_selected_set.empty() ? -1 : *m_drawer_selected_set.begin();
                        } else {
                            m_drawer_selected_set.insert(drawer_index);
                            m_drawer_selected = drawer_index;
                            m_drawer_selection_anchor = drawer_index;
                        }
                    } else if (is_drawer_selected(drawer_index) && m_drawer_selected_set.size() > 1) {
                        m_drawer_selected = drawer_index;
                        m_pending_collapse_click = true;
                        m_pending_collapse_drawer = true;
                        m_pending_collapse_index = drawer_index;
                    } else {
                        set_single_drawer_selection(drawer_index);
                    }
                    m_drag_group_index = drawer_index;
                    m_drag_in_drawer = true;
                    m_drag_start = client_point;
                    m_drag_candidate = true;
                    SetCapture(wnd);
                    if (!ctrl && !shift && !m_pending_collapse_click) {
                        const auto beh = g_behaviour_preferences.get();
                        const auto action = static_cast<click_action>(m_browse_library ? beh.lib_single_click : beh.pl_single_click);
                        if (action != click_action::none && action != click_action::select_group)
                            execute_click_action_on(wnd, m_drawer_groups[drawer_index], action, true, drawer_index);
                    }
                    InvalidateRect(wnd, nullptr, FALSE);
                    return 0;
                }
            }
            const int group_index = group_at_point(wnd, client_point);
            if (group_index >= 0) {
                clear_drawer_selection();
                if (shift) {
                    const int anchor = (m_selection_anchor >= 0) ? m_selection_anchor
                        : (m_selected_group >= 0 ? m_selected_group : group_index);
                    if (!ctrl) m_selected_groups.clear();
                    select_range_in_view(anchor, group_index);
                    m_selected_group = group_index;
                    m_selection_anchor = anchor;
                } else if (ctrl) {
                    if (is_group_selected(group_index)) {
                        m_selected_groups.erase(group_index);
                        m_selected_group = m_selected_groups.empty() ? -1 : *m_selected_groups.begin();
                    } else {
                        m_selected_groups.insert(group_index);
                        m_selected_group = group_index;
                        m_selection_anchor = group_index;
                    }
                } else if (is_group_selected(group_index) && m_selected_groups.size() > 1) {
                    m_selected_group = group_index;
                    m_pending_collapse_click = true;
                    m_pending_collapse_drawer = false;
                    m_pending_collapse_index = group_index;
                } else {
                    set_single_selection(group_index);
                }
                m_drag_group_index = group_index;
                m_drag_in_drawer = false;
                m_drag_start = client_point;
                m_drag_candidate = true;
                SetCapture(wnd);
                if (!ctrl && !shift && !m_pending_collapse_click) {
                    const auto beh = g_behaviour_preferences.get();
                    const auto action = static_cast<click_action>(m_browse_library ? beh.lib_single_click : beh.pl_single_click);
                    if (action != click_action::none && action != click_action::select_group)
                        execute_click_action(wnd, group_index, action);
                }
                InvalidateRect(wnd, nullptr, FALSE);
            } else {
                const int header_index = section_header_at_point(wnd, client_point);
                if (header_index >= 0) {
                    const auto& sec = m_sections[header_index];
                    clear_drawer_selection();
                    const bool all_selected = std::all_of(sec.visible_indices.begin(), sec.visible_indices.end(),
                        [this](int idx) { return is_group_selected(idx); });
                    if (shift) {
                        const int anchor = (m_selection_anchor >= 0) ? m_selection_anchor
                            : (m_selected_group >= 0 ? m_selected_group : sec.visible_indices.front());
                        if (!ctrl) m_selected_groups.clear();
                        select_range_in_view(anchor, sec.visible_indices.front());
                        select_range_in_view(anchor, sec.visible_indices.back());
                        m_selected_group = sec.visible_indices.front();
                        m_selection_anchor = anchor;
                    } else if (ctrl) {
                        if (all_selected) {
                            for (int idx : sec.visible_indices) m_selected_groups.erase(idx);
                            m_selected_group = m_selected_groups.empty() ? -1 : *m_selected_groups.begin();
                        } else {
                            for (int idx : sec.visible_indices) m_selected_groups.insert(idx);
                            m_selected_group = sec.visible_indices.front();
                            m_selection_anchor = sec.visible_indices.front();
                        }
                    } else {
                        m_selected_groups.clear();
                        for (int idx : sec.visible_indices) m_selected_groups.insert(idx);
                        m_selected_group = sec.visible_indices.front();
                        m_selection_anchor = sec.visible_indices.front();
                    }
                    if (!m_browse_library && m_selected_group >= 0) {
                        select_tracks_in_playlist(collect_tracks_for_selection(false, m_groups[m_selected_group]));
                    }
                    InvalidateRect(wnd, nullptr, FALSE);
                } else if (client_point.y >= 64 && (!m_selected_groups.empty() || m_selected_group >= 0 || !m_drawer_selected_set.empty() || m_drawer_selected >= 0)) {
                    clear_selection();
                    clear_drawer_selection();
                    InvalidateRect(wnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_MBUTTONDOWN: {
            const POINT client_point{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (client_point.y < 64) return 0;
            const int drawer_index = drawer_group_at_point(wnd, client_point);
            if (drawer_index >= 0) {
                if (!is_drawer_selected(drawer_index)) {
                    clear_selection();
                    set_single_drawer_selection(drawer_index);
                } else {
                    m_drawer_selected = drawer_index;
                }
                const auto beh = g_behaviour_preferences.get();
                const bool mid_opens = m_browse_library ? (beh.lib_middle_toggles_group != 0) : (beh.pl_middle_toggles_group != 0);
                if (mid_opens && m_drawer_selected_set.size() <= 1 && enter_from_drawer(wnd, drawer_index)) return 0;
                const auto action = static_cast<click_action>(m_browse_library ? beh.lib_middle_click : beh.pl_middle_click);
                execute_click_action_on(wnd, m_drawer_groups[drawer_index], action, true, drawer_index);
                InvalidateRect(wnd, nullptr, FALSE);
                return 0;
            }
            const int group_index = group_at_point(wnd, client_point);
            if (group_index >= 0) {
                if (!is_group_selected(group_index)) {
                    clear_drawer_selection();
                    set_single_selection(group_index);
                } else {
                    m_selected_group = group_index;
                }
                const auto beh = g_behaviour_preferences.get();
                const bool mid_opens = m_browse_library ? (beh.lib_middle_toggles_group != 0) : (beh.pl_middle_toggles_group != 0);
                if (mid_opens && m_selected_groups.size() <= 1 && enter_group(group_index)) return 0;
                const auto action = static_cast<click_action>(m_browse_library ? beh.lib_middle_click : beh.pl_middle_click);
                execute_click_action(wnd, group_index, action);
                InvalidateRect(wnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            const POINT point{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (!m_tracking_mouse) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, wnd, 0 };
                TrackMouseEvent(&tme);
                m_tracking_mouse = true;
            }
            int next_hovered = -1;
            if (point.y >= 38 && point.y < 64) {
                for (size_t i = 0; i < m_breadcrumb_hits.size(); ++i) {
                    const auto& r = m_breadcrumb_hits[i].first;
                    if (point.x >= r.left && point.x < r.right && point.y >= r.top && point.y < r.bottom) {
                        next_hovered = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (next_hovered != m_hovered_crumb) {
                m_hovered_crumb = next_hovered;
                RECT header{ 0, 36, 5000, 64 };
                InvalidateRect(wnd, &header, FALSE);
            }
            update_title_tooltip(wnd, point);
            if (m_drag_candidate && (wp & MK_LBUTTON)) {
                if (std::abs(point.x - m_drag_start.x) >= GetSystemMetrics(SM_CXDRAG)
                    || std::abs(point.y - m_drag_start.y) >= GetSystemMetrics(SM_CYDRAG)) {
                    const int group_index = m_drag_group_index;
                    const bool in_drawer = m_drag_in_drawer;
                    m_drag_candidate = false;
                    m_pending_collapse_click = false;
                    m_drag_in_drawer = false;
                    if (GetCapture() == wnd) ReleaseCapture();
                    if (in_drawer) start_drawer_group_drag(wnd, group_index);
                    else start_group_drag(wnd, group_index);
                    return 0;
                }
            }
            break;
        }
        case WM_MOUSELEAVE:
            m_tracking_mouse = false;
            if (m_hovered_crumb != -1) {
                m_hovered_crumb = -1;
                RECT header{ 0, 36, 5000, 64 };
                InvalidateRect(wnd, &header, FALSE);
            }
            update_title_tooltip(wnd, { -1, -1 });
            return 0;
        case WM_SETCURSOR:
            if (reinterpret_cast<HWND>(wp) == wnd && LOWORD(lp) == HTCLIENT && m_hovered_crumb >= 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_LBUTTONUP:
            if (m_pending_collapse_click) {
                m_pending_collapse_click = false;
                if (m_pending_collapse_drawer) {
                    if (m_pending_collapse_index >= 0 && static_cast<size_t>(m_pending_collapse_index) < m_drawer_groups.size())
                        set_single_drawer_selection(m_pending_collapse_index);
                } else {
                    if (m_pending_collapse_index >= 0 && static_cast<size_t>(m_pending_collapse_index) < m_groups.size())
                        set_single_selection(m_pending_collapse_index);
                }
                InvalidateRect(wnd, nullptr, FALSE);
            }
            m_drag_candidate = false;
            m_drag_group_index = -1;
            if (GetCapture() == wnd) ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            m_drag_candidate = false;
            m_pending_collapse_click = false;
            return 0;
        case WM_LBUTTONDBLCLK: {
            m_drag_candidate = false;
            m_drag_group_index = -1;
            m_drag_in_drawer = false;
            const POINT client_point{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (client_point.y >= 38 && client_point.y < 64) return 0;
            const int drawer_index = drawer_group_at_point(wnd, client_point);
            if (drawer_index >= 0) {
                m_drawer_selected = drawer_index;
                const auto beh = g_behaviour_preferences.get();
                const bool mid_opens = m_browse_library ? (beh.lib_middle_toggles_group != 0) : (beh.pl_middle_toggles_group != 0);
                const auto action = static_cast<click_action>(m_browse_library ? beh.lib_double_click : beh.pl_double_click);
                if (!mid_opens && enter_from_drawer(wnd, drawer_index)) return 0;
                execute_click_action_on(wnd, m_drawer_groups[drawer_index], action, true, drawer_index);
                InvalidateRect(wnd, nullptr, FALSE);
                return 0;
            }
            const int group_index = group_at_point(wnd, client_point);
            if (group_index >= 0) {
                const auto beh = g_behaviour_preferences.get();
                const bool mid_opens = m_browse_library ? (beh.lib_middle_toggles_group != 0) : (beh.pl_middle_toggles_group != 0);
                const auto action = static_cast<click_action>(m_browse_library ? beh.lib_double_click : beh.pl_double_click);
                if (!mid_opens && enter_group(group_index)) return 0;
                execute_click_action(wnd, group_index, action);
                InvalidateRect(wnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_ERASEBKGND: {
            // WM_PAINT supplies a complete back-buffer, so erase on screen only causes flicker.
            return 1;
        }
        case WM_PAINT:
            paint(wnd);
            return 0;
        case WM_SYSCOLORCHANGE: case WM_SETTINGCHANGE:
            apply_window_theme(wnd);
            InvalidateRect(wnd, nullptr, FALSE);
            break;
        case WM_DESTROY:
            g_open_panels.erase(std::remove(g_open_panels.begin(), g_open_panels.end(), wnd), g_open_panels.end());
            KillTimer(wnd, scroll_save_timer);
            KillTimer(wnd, library_update_timer);
            KillTimer(wnd, search_timer);
            KillTimer(wnd, artwork_timer);
            if (m_search) m_search_text = read_search_box();
            if (!m_restore_state_pending) save_view_state();
            if (m_tooltip) { DestroyWindow(m_tooltip); m_tooltip = nullptr; }
            if (m_search_worker.joinable()) m_search_worker.join();
            {
                MSG queued{};
                while (PeekMessageW(&queued, wnd, search_result_message, search_result_message, PM_REMOVE))
                    delete reinterpret_cast<std::vector<int>*>(queued.lParam);
            }
            {
                MSG queued{};
                while (PeekMessageW(&queued, wnd, artwork_result_message, artwork_result_message, PM_REMOVE))
                    delete reinterpret_cast<artwork_result*>(queued.lParam);
            }
            {
                MSG queued{};
                while (PeekMessageW(&queued, wnd, rebuild_result_message, rebuild_result_message, PM_REMOVE))
                    delete reinterpret_cast<rebuild_result*>(queued.lParam);
            }
            m_art_loaders.clear();
            m_art_pending.clear();
            m_art.clear();
            m_drawer_art_loaders.clear();
            m_drawer_art_pending.clear();
            m_drawer_art.clear();
            if (m_search) { DestroyWindow(m_search); m_search = nullptr; }
            if (m_search_brush) { DeleteObject(m_search_brush); m_search_brush = nullptr; }
            if (m_tile_font) { DeleteObject(m_tile_font); m_tile_font = nullptr; }
            if (m_title_font) { DeleteObject(m_title_font); m_title_font = nullptr; }
            if (m_back_dc) {
                if (m_back_old_bmp) { SelectObject(m_back_dc, m_back_old_bmp); m_back_old_bmp = nullptr; }
                if (m_back_bmp) { DeleteObject(m_back_bmp); m_back_bmp = nullptr; }
                DeleteDC(m_back_dc);
                m_back_dc = nullptr;
            }
            m_back_w = 0; m_back_h = 0;
            return 0;
        }
        return DefWindowProc(wnd, msg, wp, lp);
    }

private:
    static std::vector<library_group> build_groups_static(const pfc::list_t<metadb_handle_ptr>& items,
        const grouping_layer& layer, size_t layer_index, const grouping_preset& preset, int preset_index,
        const std::unordered_map<std::string, std::string>& rep_overrides) {
        std::vector<library_group> groups;
        auto key_script = titleformat_compiler::get()->compile(layer.grouping.empty() ? "%album%" : layer.grouping.c_str());
        auto title_script = titleformat_compiler::get()->compile(layer.title.empty() ? "$if2(%album%,%title%)" : layer.title.c_str());
        auto side_script = titleformat_compiler::get()->compile(layer.side.empty() ? "''" : layer.side.c_str());
        auto search_script = titleformat_compiler::get()->compile("%album% %album artist% %artist% %title% %genre% %date% %label% %composer% %performer%");
        if (key_script.is_empty() || title_script.is_empty() || side_script.is_empty() || search_script.is_empty()) return groups;

        titleformat_object::ptr child_key_script;
        if (layer_index + 1 < preset.layers.size()) {
            const auto& child_layer = preset.layers[layer_index + 1];
            child_key_script = titleformat_compiler::get()->compile(child_layer.grouping.empty() ? "%album%" : child_layer.grouping.c_str());
        }
        std::unordered_map<std::string, std::unordered_set<std::string>> child_group_keys;

        std::unordered_map<std::string, size_t> indices;
        indices.reserve(items.get_count());
        for (t_size i = 0; i < items.get_count(); ++i) {
            const auto& item = items[i];
            pfc::string8 key, searchable;
            item->format_title(nullptr, key, key_script, nullptr);
            item->format_title(nullptr, searchable, search_script, nullptr);
            if (key.is_empty()) key = "Unknown group";
            const std::string key_text(key);
            auto found = indices.find(key_text);
            if (found == indices.end()) {
                const size_t index = groups.size();
                indices.emplace(key_text, index);
                library_group group;
                group.key = key_text;
                groups.push_back(std::move(group));
                found = indices.find(key_text);
            }
            auto& group = groups[found->second];
            group.tracks.push_back(item);
            if (child_key_script.is_valid()) {
                pfc::string8 child_key;
                item->format_title(nullptr, child_key, child_key_script, nullptr);
                child_group_keys[key_text].emplace(child_key.is_empty() ? "Unknown group" : child_key.c_str());
            }
            group.search_blob += fold_for_search(std::string(searchable.c_str()));
            group.search_blob.push_back(' ');
        }
        std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
            const int order = pfc::stricmp_ascii(a.key.c_str(), b.key.c_str());
            return order != 0 ? order < 0 : a.key < b.key;
        });
        const auto disc_script = titleformat_compiler::get()->compile("%discnumber%");
        const auto track_script = titleformat_compiler::get()->compile("%tracknumber%");
        auto number_for = [](const metadb_handle_ptr& item, const service_ptr_t<titleformat_object>& script) {
            pfc::string8 text;
            item->format_title(nullptr, text, script, nullptr);
            const char* start = text.c_str();
            while (*start && !std::isdigit(static_cast<unsigned char>(*start)) && *start != '-') ++start;
            return *start ? std::strtol(start, nullptr, 10) : 0L;
        };
        titleformat_object::ptr rep_sort_script;
        if (!layer.rep_sort.empty()) {
            rep_sort_script = titleformat_compiler::get()->compile(layer.rep_sort.c_str());
        }
        for (size_t group_index = 0; group_index < groups.size(); ++group_index) {
            auto& group = groups[group_index];
            std::vector<std::pair<metadb_handle_ptr, std::pair<long, long>>> ordered;
            ordered.reserve(group.tracks.size());
            for (const auto& item : group.tracks)
                ordered.emplace_back(item, std::make_pair(number_for(item, disc_script), number_for(item, track_script)));
            std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
                if (a.second.first != b.second.first) return a.second.first < b.second.first;
                return a.second.second < b.second.second;
            });
            group.tracks.clear();
            group.tracks.reserve(ordered.size());
            for (auto& item : ordered) group.tracks.push_back(std::move(item.first));
            if (!group.tracks.empty()) {
                // Pick representative track: manual pin > rep_sort (lowest wins) > first track.
                metadb_handle_ptr rep = group.tracks.front();
                bool pinned = false;
                if (child_key_script.is_valid()) {
                    const std::string ov_id = make_rep_override_id(preset_index, layer_index, group.key);
                    const auto ov_it = rep_overrides.find(ov_id);
                    if (ov_it != rep_overrides.end()) {
                        for (const auto& item : group.tracks) {
                            pfc::string8 ck;
                            item->format_title(nullptr, ck, child_key_script, nullptr);
                            const std::string ck_str = ck.is_empty() ? "Unknown group" : ck.c_str();
                            if (ck_str == ov_it->second) {
                                rep = item;
                                pinned = true;
                                break;
                            }
                        }
                    }
                }
                if (!pinned && rep_sort_script.is_valid()) {
                    std::string best_key;
                    bool have_best = false;
                    for (const auto& item : group.tracks) {
                        pfc::string8 sort_val;
                        item->format_title(nullptr, sort_val, rep_sort_script, nullptr);
                        std::string candidate(sort_val.c_str());
                        if (!have_best || pfc::stricmp_ascii(candidate.c_str(), best_key.c_str()) < 0) {
                            best_key = std::move(candidate);
                            rep = item;
                            have_best = true;
                        }
                    }
                }
                group.rep_track = rep;

                const auto child_keys = child_group_keys.find(group.key);
                const size_t child_count = child_keys == child_group_keys.end() ? 0 : child_keys->second.size();
                group_titleformat_hook hook(group, child_count);
                pfc::string8 title, side;
                hook.collect_text_summary(title_script, layer.title.empty() ? "$if2(%album%,%title%)" : layer.title);
                rep->format_title(&hook, title, title_script, nullptr);
                hook.collect_text_summary(side_script, layer.side.empty() ? "''" : layer.side);
                rep->format_title(&hook, side, side_script, nullptr);
                group.title = title.is_empty() ? strip_titleformat_colors(group.key.c_str()) : title.c_str();
                group.side = side.c_str();
            } else {
                group.title = strip_titleformat_colors(group.key.c_str());
            }
        }
        return groups;
    }

    std::vector<library_group> build_groups(const pfc::list_t<metadb_handle_ptr>& items, const grouping_layer& layer, size_t layer_index) {
        const auto presets = get_grouping_presets();
        const int preset_index = std::clamp(m_current_preset, 0, static_cast<int>(presets.size()) - 1);
        const auto rep_overrides = get_rep_overrides();
        return build_groups_static(items, layer, layer_index, presets[preset_index], preset_index, rep_overrides);
    }

    std::string read_search_box() const {
        if (!m_search) return {};
        const int len = ::GetWindowTextLengthW(m_search);
        if (len <= 0) return {};
        std::wstring buffer(static_cast<size_t>(len + 1), L'\0');
        ::GetWindowTextW(m_search, buffer.data(), len + 1);
        buffer.resize(static_cast<size_t>(len));
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, buffer.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (bytes <= 1) return {};
        std::string result(static_cast<size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, buffer.c_str(), -1, result.data(), bytes, nullptr, nullptr);
        result.resize(static_cast<size_t>(bytes - 1));
        return result;
    }

    void update_title_tooltip(HWND wnd, POINT point) {
        if (!m_tooltip) return;
        std::wstring next_text;
        for (const auto& hit : m_title_tooltip_hits) {
            if (point.x >= hit.first.left && point.x < hit.first.right
                && point.y >= hit.first.top && point.y < hit.first.bottom) {
                next_text = hit.second;
                break;
            }
        }
        if (next_text == m_tooltip_text) return;
        m_tooltip_text = next_text;
        TOOLINFOW ti{ sizeof(ti) };
        ti.uFlags = TTF_IDISHWND;
        ti.hwnd = wnd;
        ti.uId = reinterpret_cast<UINT_PTR>(wnd);
        ti.lpszText = const_cast<LPWSTR>(m_tooltip_text.c_str());
        ::SendMessageW(m_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
        if (m_tooltip_text.empty()) {
            ::SendMessageW(m_tooltip, TTM_POP, 0, 0);
        } else {
            ::SendMessageW(m_tooltip, TTM_ACTIVATE, TRUE, 0);
        }
    }

    int cur_section_header_height() const {
        return std::max(24, static_cast<int>(std::lround(28.0 * tile_scale_factor())));
    }

    static void build_sectioned_groups_static(const std::vector<library_group>& parents, const grouping_layer& layer,
        size_t layer_index, const grouping_preset& preset, int preset_index,
        const std::unordered_map<std::string, std::string>& rep_overrides,
        std::vector<library_group>& out_groups, std::vector<group_section>& out_sections) {
        out_groups.clear();
        out_sections.clear();
        out_sections.reserve(parents.size());
        for (const auto& parent : parents) {
            pfc::list_t<metadb_handle_ptr> items;
            for (const auto& track : parent.tracks) items.add_item(track);
            auto children = build_groups_static(items, layer, layer_index, preset, preset_index, rep_overrides);
            if (children.empty()) continue;
            const int sec_idx = static_cast<int>(out_sections.size());
            group_section sec;
            sec.parent_key = parent.key;
            sec.header_title = parent.title;
            sec.has_header = true;
            out_sections.push_back(std::move(sec));
            for (auto& child : children) {
                child.section_index = sec_idx;
                out_groups.push_back(std::move(child));
            }
        }
    }

    void build_sectioned_groups(const std::vector<library_group>& parents, const grouping_layer& layer, size_t layer_index,
        std::vector<library_group>& out_groups, std::vector<group_section>& out_sections) {
        const auto presets = get_grouping_presets();
        const int preset_index = std::clamp(m_current_preset, 0, static_cast<int>(presets.size()) - 1);
        const auto rep_overrides = get_rep_overrides();
        build_sectioned_groups_static(parents, layer, layer_index, presets[preset_index], preset_index, rep_overrides, out_groups, out_sections);
    }

    void rebuild_sections_from_visible() {
        if (m_current_display_mode == 1 && !m_group_stack.empty()) {
            for (auto& sec : m_sections) sec.visible_indices.clear();
            for (const int gi : m_visible_groups) {
                if (gi >= 0 && static_cast<size_t>(gi) < m_groups.size()) {
                    const int si = m_groups[gi].section_index;
                    if (si >= 0 && static_cast<size_t>(si) < m_sections.size())
                        m_sections[si].visible_indices.push_back(gi);
                }
            }
        } else {
            m_sections.clear();
            group_section sec;
            sec.has_header = false;
            sec.visible_indices = m_visible_groups;
            m_sections.push_back(std::move(sec));
        }
    }

    void close_drawer_state() {
        m_drawer_open = false;
        m_drawer_parent_index = -1;
        m_drawer_parent_key.clear();
        m_drawer_groups.clear();
        clear_drawer_selection();
        m_drawer_section_index = -1;
        m_drawer_after_row = -1;
        m_drawer_y = 0;
        m_drawer_height = 0;
        m_drawer_close_hit = {};
        ++m_drawer_art_generation;
        if (m_drawer_art_gen_atomic) m_drawer_art_gen_atomic->store(m_drawer_art_generation, std::memory_order_relaxed);
        m_drawer_art_loaders.clear();
        m_drawer_art_pending.clear();
        m_drawer_art.clear();
        m_drawer_art_missing.clear();
        m_drawer_art_lru.clear();
    }

    void close_drawer(HWND wnd) {
        close_drawer_state();
        if (wnd) {
            rebuild_layout(wnd);
            update_scrollbar(wnd);
            InvalidateRect(wnd, nullptr, FALSE);
            schedule_artwork_timer(wnd);
        }
    }

    int cur_drawer_pointer_height() const {
        return std::clamp(static_cast<int>(std::lround(10.0 * tile_scale_factor())), 8, 16);
    }

    int cur_drawer_header_height() const {
        return cur_drawer_pointer_height();
    }

    int drawer_tile_width_for(HWND wnd, int& out_cols) const {
        RECT rc{}; GetClientRect(wnd, &rc);
        const int pad = cur_tile_pad();
        const int gap = cur_tile_gap();
        const int inner_w = std::max(160, static_cast<int>(rc.right) - 20 - pad * 2);
        const int tw = std::max(160, static_cast<int>(std::lround(cur_tile_width() * 0.9)));
        out_cols = std::max(1, (inner_w + gap) / (tw + gap));
        return std::max(140, (inner_w - (out_cols - 1) * gap) / out_cols);
    }

    int drawer_tile_height() const {
        return std::max(100, static_cast<int>(std::lround(cur_tile_height() * 0.9)));
    }

    bool drawer_tile_rect(HWND wnd, int drawer_index, RECT& out) const {
        if (!m_drawer_open || !wnd || drawer_index < 0 || static_cast<size_t>(drawer_index) >= m_drawer_groups.size()) return false;
        int cols = 1;
        const int dw = drawer_tile_width_for(wnd, cols);
        const int dh = drawer_tile_height();
        const int gap = cur_tile_gap();
        const int pad = cur_tile_pad();
        const int hdr_h = cur_drawer_header_height();
        const int col = drawer_index % cols;
        const int row = drawer_index / cols;
        const int x = 10 + pad + col * (dw + gap);
        const int y = 70 + m_drawer_y + hdr_h + pad + row * (dh + gap) - m_scroll_y;
        out = { x, y, x + dw, y + dh };
        return true;
    }

    int drawer_group_at_point(HWND wnd, POINT point) const {
        if (!m_drawer_open || !wnd || point.y < 64) return -1;
        const int content_y = point.y + m_scroll_y - 70;
        if (content_y < m_drawer_y || content_y >= m_drawer_y + m_drawer_height) return -1;
        const int hdr_h = cur_drawer_header_height();
        const int pad = cur_tile_pad();
        const int gap = cur_tile_gap();
        const int local_y = content_y - (m_drawer_y + hdr_h + pad);
        if (local_y < 0) return -1;
        int cols = 1;
        const int dw = drawer_tile_width_for(wnd, cols);
        const int dh = drawer_tile_height();
        const int local_x = point.x - (10 + pad);
        if (local_x < 0) return -1;
        const int col = local_x / (dw + gap);
        if (col >= cols || (local_x % (dw + gap)) >= dw) return -1;
        const int row = local_y / (dh + gap);
        if ((local_y % (dh + gap)) >= dh) return -1;
        const int idx = row * cols + col;
        return (idx >= 0 && static_cast<size_t>(idx) < m_drawer_groups.size()) ? idx : -1;
    }

    bool open_drawer_for(HWND wnd, int group_index) {
        const auto presets = get_grouping_presets();
        const int preset_index = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(presets.size()) - 1);
        const auto& preset = presets[preset_index];
        const size_t next_layer = m_group_stack.size() + 1;
        if (next_layer >= preset.layers.size() || group_index < 0 || static_cast<size_t>(group_index) >= m_groups.size()) return false;
        if (m_drawer_open && m_drawer_parent_index == group_index) {
            close_drawer(wnd);
            return true;
        }
        pfc::list_t<metadb_handle_ptr> items;
        for (const auto& track : m_groups[group_index].tracks) items.add_item(track);
        auto child_groups = build_groups(items, preset.layers[next_layer], next_layer);
        if (child_groups.empty()) return false;
        close_drawer_state();
        m_drawer_open = true;
        m_drawer_parent_index = group_index;
        m_drawer_parent_key = m_groups[group_index].key;
        m_drawer_parent_title = m_groups[group_index].title;
        m_drawer_layer_index = next_layer;
        m_drawer_layer_name = preset.layers[next_layer].name;
        m_drawer_artwork = preset.layers[next_layer].artwork;
        m_drawer_groups = std::move(child_groups);
        set_single_selection(group_index);
        if (wnd) {
            rebuild_layout(wnd);
            // Scroll just enough so the bottom of the drawer aligns with the bottom of the view,
            // while ensuring the parent tile doesn't get scrolled off the top.
            const int drawer_bot = m_drawer_y + m_drawer_height;
            const int parent_top = std::max(0, m_drawer_y - cur_tile_height() - cur_tile_gap());
            if (drawer_bot > m_scroll_y + m_view_height) {
                const int target_y = std::min(parent_top, drawer_bot - m_view_height);
                m_scroll_y = std::clamp(target_y, 0, std::max(0, m_content_height - m_view_height));
            } else if (parent_top < m_scroll_y) {
                m_scroll_y = std::clamp(parent_top, 0, std::max(0, m_content_height - m_view_height));
            }
            update_scrollbar(wnd);
            InvalidateRect(wnd, nullptr, FALSE);
            schedule_visible_art(wnd);
        }
        return true;
    }

    bool enter_from_drawer(HWND wnd, int drawer_index) {
        if (!m_drawer_open || drawer_index < 0 || static_cast<size_t>(drawer_index) >= m_drawer_groups.size()) return false;
        const auto presets = get_grouping_presets();
        const int preset_index = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(presets.size()) - 1);
        const auto& preset = presets[preset_index];
        const size_t deeper_layer = m_drawer_layer_index + 1;
        if (deeper_layer >= preset.layers.size()) return false;
        const auto& target_layer = preset.layers[deeper_layer];
        const auto parent_key = m_drawer_parent_key;
        const auto parent_title = strip_titleformat_colors(m_drawer_parent_title.c_str());
        const auto selected_key = m_drawer_groups[drawer_index].key;
        const auto selected_title = strip_titleformat_colors(m_drawer_groups[drawer_index].title.c_str());

        std::vector<library_group> child_groups;
        std::vector<group_section> child_sections;
        if (target_layer.display_mode == 1) {
            build_sectioned_groups(m_drawer_groups, target_layer, deeper_layer, child_groups, child_sections);
        } else {
            pfc::list_t<metadb_handle_ptr> items;
            for (const auto& track : m_drawer_groups[drawer_index].tracks) items.add_item(track);
            child_groups = build_groups(items, target_layer, deeper_layer);
        }
        if (child_groups.empty()) return false;

        // Push current layer and drawer layer onto stacks so breadcrumb back-navigation works seamlessly.
        auto drawer_groups_copy = m_drawer_groups;
        close_drawer_state();
        m_group_stack.push_back(std::move(m_groups));
        m_section_stack.push_back(std::move(m_sections));
        m_display_mode_stack.push_back(m_current_display_mode);
        m_group_key_path.push_back(parent_key);
        m_group_path.push_back(parent_title);
        m_scroll_stack.push_back(m_scroll_y);

        std::vector<group_section> mid_sections;
        group_section mid_sec;
        mid_sec.has_header = false;
        mid_sections.push_back(std::move(mid_sec));
        m_group_stack.push_back(std::move(drawer_groups_copy));
        m_section_stack.push_back(std::move(mid_sections));
        m_display_mode_stack.push_back(0);
        m_group_key_path.push_back(selected_key);
        m_group_path.push_back(selected_title);
        m_scroll_stack.push_back(0);

        m_current_layer_name = target_layer.name;
        m_current_artwork = target_layer.artwork;
        m_current_display_mode = target_layer.display_mode;
        m_groups = std::move(child_groups);
        m_sections = std::move(child_sections);
        clear_selection();
        m_scroll_y = 0;
        filter_groups_now();
        cancel_pending_art();
        m_art.clear(); m_art_lru.clear(); m_art_missing.clear();
        if (wnd) {
            KillTimer(wnd, scroll_save_timer);
            rebuild_layout(wnd);
            if (target_layer.display_mode == 1) m_scroll_y = scroll_y_for_section(selected_key);
            update_scrollbar(wnd);
            InvalidateRect(wnd, nullptr, FALSE);
            schedule_artwork_timer(wnd);
        }
        save_view_state();
        return true;
    }

    int find_group_index_by_key(const std::string& key) const {
        for (size_t i = 0; i < m_groups.size(); ++i) {
            if (m_groups[i].key == key) return static_cast<int>(i);
        }
        return -1;
    }

    std::string section_parent_key_for_group(int group_index) const {
        if (group_index < 0 || static_cast<size_t>(group_index) >= m_groups.size()) return {};
        const int si = m_groups[group_index].section_index;
        if (si >= 0 && static_cast<size_t>(si) < m_sections.size()) return m_sections[si].parent_key;
        return {};
    }

    void scroll_to_group(HWND wnd, int group_index, bool center = true) {
        if (!wnd || group_index < 0) return;
        RECT tile{};
        if (!tile_rect_for_group(wnd, group_index, tile)) return;
        // Convert tile screen rect back to content Y.
        const int content_top = tile.top + m_scroll_y - 70;
        const int tile_h = tile.bottom - tile.top;
        const int view_h = std::max(1, m_view_height);
        const int target_y = center
            ? (content_top - (view_h - tile_h) / 2)
            : content_top;
        m_scroll_y = std::clamp(target_y, 0, std::max(0, m_content_height - view_h));
    }

    void rebuild_layout(HWND wnd) {
        if (!wnd) return;
        const int columns = tile_columns(wnd);
        const int th = cur_tile_height();
        const int gap = cur_tile_gap();
        const int hdr_h = cur_section_header_height();
        m_drawer_section_index = -1;
        m_drawer_after_row = -1;
        m_drawer_y = 0;
        m_drawer_height = 0;
        int drawer_box_h = 0;
        if (m_drawer_open) {
            int d_cols = 1;
            drawer_tile_width_for(wnd, d_cols);
            const int d_th = drawer_tile_height();
            const int d_pad = cur_tile_pad();
            const int d_hdr_h = cur_drawer_header_height();
            const int d_rows = (static_cast<int>(m_drawer_groups.size()) + d_cols - 1) / d_cols;
            drawer_box_h = d_hdr_h + d_pad * 2 + d_rows * d_th + std::max(0, d_rows - 1) * gap;
        }
        int y = 0;
        for (size_t si = 0; si < m_sections.size(); ++si) {
            auto& sec = m_sections[si];
            if (sec.visible_indices.empty()) {
                sec.header_y = y;
                sec.tiles_y = y;
                sec.bottom_y = y;
                continue;
            }
            if (sec.has_header) {
                if (y > 0) y += gap;
                sec.header_y = y;
                y += hdr_h + std::max(4, gap / 2);
            } else {
                sec.header_y = y;
            }
            sec.tiles_y = y;
            const int count = static_cast<int>(sec.visible_indices.size());
            const int rows = (count + columns - 1) / columns;
            for (int r = 0; r < rows; ++r) {
                y += th + gap;
                if (m_drawer_open && m_drawer_section_index < 0) {
                    const int start_i = r * columns;
                    const int end_i = std::min(count, start_i + columns);
                    for (int k = start_i; k < end_i; ++k) {
                        if (sec.visible_indices[k] == m_drawer_parent_index) {
                            m_drawer_section_index = static_cast<int>(si);
                            m_drawer_after_row = r;
                            m_drawer_y = y;
                            m_drawer_height = drawer_box_h;
                            y += drawer_box_h + gap;
                            break;
                        }
                    }
                }
            }
            sec.bottom_y = y;
        }
        m_content_height = std::max(0, y + 10);
    }

    bool tile_rect_for_group(HWND wnd, int group_index, RECT& out) const {
        if (!wnd) return false;
        const int columns = tile_columns(wnd);
        const int item_width = tile_width_for(wnd);
        const int th = cur_tile_height();
        const int gap = cur_tile_gap();
        for (size_t si = 0; si < m_sections.size(); ++si) {
            const auto& sec = m_sections[si];
            if (sec.visible_indices.empty()) continue;
            for (size_t i = 0; i < sec.visible_indices.size(); ++i) {
                if (sec.visible_indices[i] == group_index) {
                    const int col = static_cast<int>(i) % columns;
                    const int row = static_cast<int>(i) / columns;
                    int y_offset = sec.tiles_y + row * (th + gap);
                    if (m_drawer_open && static_cast<int>(si) == m_drawer_section_index && row > m_drawer_after_row) {
                        y_offset += m_drawer_height + gap;
                    }
                    const int x = 10 + col * (item_width + gap);
                    const int y = 70 + y_offset - m_scroll_y;
                    out = { x, y, x + item_width, y + th };
                    return true;
                }
            }
        }
        return false;
    }

    int scroll_y_for_section(const std::string& parent_key) const {
        for (const auto& sec : m_sections) {
            if (sec.has_header && sec.parent_key == parent_key && !sec.visible_indices.empty())
                return sec.header_y;
        }
        return 0;
    }

    void filter_groups_now() {
        ++m_search_generation;
        m_visible_groups.clear();
        m_visible_groups.reserve(m_groups.size());
        const auto query = fold_for_search(m_search_text);
        for (size_t i = 0; i < m_groups.size(); ++i) {
            if (query.empty() || m_groups[i].search_blob.find(query) != std::string::npos)
                m_visible_groups.push_back(static_cast<int>(i));
        }
        rebuild_sections_from_visible();
    }

    void save_view_state() const {
        if (m_restore_state_pending) return;
        g_saved_search = m_search_text.c_str();
        if (m_group_stack.empty()) g_saved_scroll.set(m_scroll_y);
        saved_nav_state state;
        state.preset_index = m_current_preset;
        state.scroll_y = std::max(0, m_scroll_y);
        const size_t depth = std::min(m_group_key_path.size(), m_scroll_stack.size());
        state.path.reserve(depth);
        for (size_t i = 0; i < depth; ++i)
            state.path.push_back({ m_group_key_path[i], std::max(0, m_scroll_stack[i]) });
        g_saved_nav_state = encode_nav_state(state).c_str();
    }

    bool enter_group(int group_index) {
        const auto presets = get_grouping_presets();
        const int preset_index = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(presets.size()) - 1);
        const auto& preset = presets[preset_index];
        const size_t next_layer = m_group_stack.size() + 1;
        if (next_layer >= preset.layers.size() || group_index < 0 || static_cast<size_t>(group_index) >= m_groups.size()) return false;
        const auto& target_layer = preset.layers[next_layer];
        const int target_mode = target_layer.display_mode;
        if (target_mode == 2) {
            return open_drawer_for(get_wnd(), group_index);
        }
        close_drawer_state();
        const auto selected_key = m_groups[group_index].key;
        const auto selected_title = strip_titleformat_colors(m_groups[group_index].title.c_str());

        std::vector<library_group> child_groups;
        std::vector<group_section> child_sections;
        if (target_mode == 1) {
            build_sectioned_groups(m_groups, target_layer, next_layer, child_groups, child_sections);
        } else {
            pfc::list_t<metadb_handle_ptr> items;
            for (const auto& track : m_groups[group_index].tracks) items.add_item(track);
            child_groups = build_groups(items, target_layer, next_layer);
        }
        if (child_groups.empty()) return false;

        m_group_stack.push_back(std::move(m_groups));
        m_section_stack.push_back(std::move(m_sections));
        m_display_mode_stack.push_back(m_current_display_mode);
        m_group_key_path.push_back(selected_key);
        m_group_path.push_back(selected_title);
        m_scroll_stack.push_back(m_scroll_y);
        m_current_layer_name = target_layer.name;
        m_current_artwork = target_layer.artwork;
        m_current_display_mode = target_mode;
        m_groups = std::move(child_groups);
        m_sections = std::move(child_sections);
        clear_selection();
        m_scroll_y = 0;
        filter_groups_now();
        m_keep_scroll_on_search_result = false;
        cancel_pending_art();
        m_art.clear(); m_art_lru.clear(); m_art_missing.clear();
        if (get_wnd()) {
            KillTimer(get_wnd(), scroll_save_timer);
            rebuild_layout(get_wnd());
            if (target_mode == 1) {
                m_scroll_y = scroll_y_for_section(selected_key);
            }
            update_scrollbar(get_wnd());
            InvalidateRect(get_wnd(), nullptr, FALSE);
            schedule_artwork_timer(get_wnd());
        }
        save_view_state();
        return true;
    }

    bool leave_group() {
        if (m_group_stack.empty()) return false;
        close_drawer_state();
        // Determine which parent group to focus when returning up a layer:
        // if a subgroup was selected in sectioned mode, prefer its parent section key;
        // otherwise fall back to the group we originally entered.
        std::string focus_key;
        if (m_current_display_mode == 1 && m_selected_group >= 0) {
            focus_key = section_parent_key_for_group(m_selected_group);
        }
        if (focus_key.empty() && !m_group_key_path.empty()) {
            focus_key = m_group_key_path.back();
        }
        m_groups = std::move(m_group_stack.back());
        m_group_stack.pop_back();
        if (!m_section_stack.empty()) {
            m_sections = std::move(m_section_stack.back());
            m_section_stack.pop_back();
        }
        if (!m_display_mode_stack.empty()) {
            m_current_display_mode = m_display_mode_stack.back();
            m_display_mode_stack.pop_back();
        } else {
            m_current_display_mode = 0;
        }
        if (!m_group_key_path.empty()) m_group_key_path.pop_back();
        if (!m_group_path.empty()) m_group_path.pop_back();
        const int fallback_scroll = m_scroll_stack.empty() ? 0 : m_scroll_stack.back();
        if (!m_scroll_stack.empty()) m_scroll_stack.pop_back();
        const auto presets = get_grouping_presets();
        const int preset_index = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(presets.size()) - 1);
        const size_t layer_index = std::min(m_group_stack.size(), !presets[preset_index].layers.empty() ? presets[preset_index].layers.size() - 1 : 0);
        if (!presets[preset_index].layers.empty()) {
            m_current_layer_name = presets[preset_index].layers[layer_index].name;
            m_current_artwork = presets[preset_index].layers[layer_index].artwork;
            m_current_display_mode = presets[preset_index].layers[layer_index].display_mode;
        }
        clear_selection();
        if (!focus_key.empty()) {
            const int found = find_group_index_by_key(focus_key);
            if (found >= 0) set_single_selection(found);
        }
        filter_groups_now();
        m_keep_scroll_on_search_result = false;
        cancel_pending_art();
        m_art.clear(); m_art_lru.clear(); m_art_missing.clear();
        if (HWND wnd = get_wnd()) {
            KillTimer(wnd, scroll_save_timer);
            rebuild_layout(wnd);
            if (m_selected_group >= 0 && std::find(m_visible_groups.begin(), m_visible_groups.end(), m_selected_group) != m_visible_groups.end()) {
                scroll_to_group(wnd, m_selected_group, true);
            } else {
                m_scroll_y = fallback_scroll;
            }
            update_scrollbar(wnd);
            InvalidateRect(wnd, nullptr, FALSE);
            schedule_artwork_timer(wnd);
        } else {
            m_scroll_y = fallback_scroll;
        }
        save_view_state();
        return true;
    }

    void navigate_to_depth(size_t depth) {
        while (m_group_stack.size() > depth) leave_group();
    }

    void rebuild_library(bool preserve_state = false) {
        const bool restoring = preserve_state && m_restore_state_pending;
        const std::vector<std::string> saved_keys = restoring ? m_pending_restore_keys : (preserve_state ? m_group_key_path : std::vector<std::string>{});
        const std::vector<int> saved_scrolls = restoring ? m_pending_restore_scrolls : (preserve_state ? m_scroll_stack : std::vector<int>{});
        const int saved_current_scroll = restoring ? m_pending_restore_scroll_y : (preserve_state ? m_scroll_y : 0);

        pfc::list_t<metadb_handle_ptr> items;
        try {
            if (m_browse_library) library_manager::get()->get_all_items(items);
            else playlist_manager::get()->activeplaylist_get_all_items(items);
        } catch (const std::exception&) {
            items.remove_all();
        }

        // During startup the library can briefly report 0 items before finishing init.
        // Do NOT wipe pending restore state or overwrite saved cfg vars until items arrive.
        if (restoring && m_browse_library && (!library_is_initialized() || items.get_count() == 0)) {
            return;
        }

        const auto presets = get_grouping_presets();
        const int preset_index = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(presets.size()) - 1);
        const grouping_preset preset = presets[preset_index];
        const auto rep_overrides = get_rep_overrides();
        const uint64_t generation = ++m_rebuild_generation;
        m_rebuilding = true;

        HWND wnd = get_wnd();
        if (wnd) InvalidateRect(wnd, nullptr, FALSE);

        // Move all heavy TitleFormat grouping off the UI thread so foobar2000 launches immediately.
        std::vector<metadb_handle_ptr> item_vec;
        item_vec.reserve(items.get_count());
        for (t_size i = 0; i < items.get_count(); ++i) item_vec.push_back(items[i]);

        std::thread([wnd, generation, preset, preset_index, rep_overrides, item_vec = std::move(item_vec),
            saved_keys, saved_scrolls, saved_current_scroll, preserve_state]() mutable {
            auto* res = new rebuild_result();
            res->generation = generation;
            res->preset_index = preset_index;
            res->preset_name = preset.name;
            res->preserve_state = preserve_state;
            res->saved_current_scroll = saved_current_scroll;
            for (const auto& layer : preset.layers) res->layer_names.push_back(layer.name);
            res->layer_name = preset.layers.empty() ? "" : preset.layers.front().name;
            res->artwork = preset.layers.empty() ? 0 : preset.layers.front().artwork;
            res->display_mode = 0;

            try {
                pfc::list_t<metadb_handle_ptr> list;
                list.prealloc(item_vec.size());
                for (const auto& item : item_vec) list.add_item(item);

                if (!preset.layers.empty()) {
                    res->groups = build_groups_static(list, preset.layers.front(), 0, preset, preset_index, rep_overrides);
                    if (preserve_state && !saved_keys.empty()) {
                        for (size_t depth = 0; depth < saved_keys.size() && depth + 1 < preset.layers.size(); ++depth) {
                            const auto& target_key = saved_keys[depth];
                            const auto it = std::find_if(res->groups.begin(), res->groups.end(), [&target_key](const auto& group) {
                                return group.key == target_key;
                            });
                            if (it == res->groups.end()) break;
                            const auto selected_title = strip_titleformat_colors(it->title.c_str());
                            const auto& next_layer = preset.layers[depth + 1];
                            std::vector<library_group> child_groups;
                            std::vector<group_section> child_sections;
                            if (next_layer.display_mode == 1) {
                                build_sectioned_groups_static(res->groups, next_layer, depth + 1, preset, preset_index, rep_overrides, child_groups, child_sections);
                            } else {
                                pfc::list_t<metadb_handle_ptr> child_items;
                                for (const auto& track : it->tracks) child_items.add_item(track);
                                child_groups = build_groups_static(child_items, next_layer, depth + 1, preset, preset_index, rep_overrides);
                            }
                            if (child_groups.empty()) break;
                            res->group_stack.push_back(std::move(res->groups));
                            res->section_stack.push_back(std::move(res->sections));
                            res->display_mode_stack.push_back(res->display_mode);
                            res->group_key_path.push_back(target_key);
                            res->group_path.push_back(selected_title);
                            res->scroll_stack.push_back(depth < saved_scrolls.size() ? saved_scrolls[depth] : 0);
                            res->layer_name = next_layer.name;
                            res->artwork = next_layer.artwork;
                            res->display_mode = next_layer.display_mode;
                            res->groups = std::move(child_groups);
                            res->sections = std::move(child_sections);
                        }
                    }
                }
            } catch (...) {
                res->groups.clear();
                res->sections.clear();
            }

            if (!wnd || !PostMessageW(wnd, rebuild_result_message, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        }).detach();
    }

    bool library_is_initialized() const {
        try { return library_manager_v4::get()->is_initialized(); }
        catch (...) { return true; }
    }

    int section_header_at_point(HWND wnd, POINT point) const {
        if (point.y < 64) return -1;
        const int hdr_h = cur_section_header_height();
        for (size_t si = 0; si < m_sections.size(); ++si) {
            const auto& sec = m_sections[si];
            if (sec.visible_indices.empty() || !sec.has_header) continue;
            const int hy = 70 + sec.header_y - m_scroll_y;
            if (point.y >= hy && point.y < hy + hdr_h) return static_cast<int>(si);
        }
        return -1;
    }

    int group_at_point(HWND wnd, POINT point) const {
        if (point.y < 64 || point.x < 10) return -1;
        const int columns = tile_columns(wnd);
        const int width = tile_width_for(wnd);
        const int th = cur_tile_height();
        const int gap = cur_tile_gap();
        const int stride_x = width + gap;
        const int relative_x = point.x - 10;
        const int column = relative_x / stride_x;
        if (column >= columns || relative_x % stride_x >= width) return -1;
        const int content_y = point.y + m_scroll_y - 70;
        if (content_y < 0) return -1;
        const int stride_y = th + gap;
        for (size_t si = 0; si < m_sections.size(); ++si) {
            const auto& sec = m_sections[si];
            if (sec.visible_indices.empty()) continue;
            if (content_y < sec.tiles_y || content_y >= sec.bottom_y) continue;
            int local_y = content_y - sec.tiles_y;
            if (m_drawer_open && static_cast<int>(si) == m_drawer_section_index) {
                const int drawer_local_top = (m_drawer_after_row + 1) * stride_y;
                const int drawer_local_bot = drawer_local_top + m_drawer_height + gap;
                if (local_y >= drawer_local_top && local_y < drawer_local_bot) return -1;
                if (local_y >= drawer_local_bot) local_y -= (m_drawer_height + gap);
            }
            if (local_y % stride_y >= th) return -1;
            const size_t slot = static_cast<size_t>(local_y / stride_y) * columns + column;
            return slot < sec.visible_indices.size() ? sec.visible_indices[slot] : -1;
        }
        return -1;
    }

    bool is_group_selected(int group_index) const {
        return m_selected_groups.count(group_index) != 0;
    }

    bool is_drawer_selected(int drawer_index) const {
        return m_drawer_selected_set.count(drawer_index) != 0;
    }

    void clear_selection() {
        m_selected_group = -1;
        m_selection_anchor = -1;
        m_selected_groups.clear();
    }

    void clear_drawer_selection() {
        m_drawer_selected = -1;
        m_drawer_selection_anchor = -1;
        m_drawer_selected_set.clear();
    }

    void set_single_selection(int group_index) {
        m_selected_groups.clear();
        if (group_index >= 0 && static_cast<size_t>(group_index) < m_groups.size()) {
            m_selected_groups.insert(group_index);
            m_selected_group = group_index;
            m_selection_anchor = group_index;
        } else {
            m_selected_group = -1;
            m_selection_anchor = -1;
        }
    }

    void set_single_drawer_selection(int drawer_index) {
        m_drawer_selected_set.clear();
        if (drawer_index >= 0 && static_cast<size_t>(drawer_index) < m_drawer_groups.size()) {
            m_drawer_selected_set.insert(drawer_index);
            m_drawer_selected = drawer_index;
            m_drawer_selection_anchor = drawer_index;
        } else {
            m_drawer_selected = -1;
            m_drawer_selection_anchor = -1;
        }
    }

    void select_range_in_view(int from_group, int to_group) {
        std::vector<int> ordered;
        for (const auto& sec : m_sections) {
            for (int idx : sec.visible_indices) ordered.push_back(idx);
        }
        int a = -1, b = -1;
        for (int i = 0; i < static_cast<int>(ordered.size()); ++i) {
            if (ordered[i] == from_group) a = i;
            if (ordered[i] == to_group) b = i;
        }
        if (a < 0 || b < 0) {
            m_selected_groups.insert(to_group);
            return;
        }
        if (a > b) std::swap(a, b);
        for (int i = a; i <= b; ++i) m_selected_groups.insert(ordered[i]);
    }

    std::vector<metadb_handle_ptr> collect_tracks_for_selection(bool is_drawer, const library_group& fallback) const {
        std::vector<metadb_handle_ptr> tracks;
        if (is_drawer) {
            if (m_drawer_selected_set.size() <= 1) return fallback.tracks;
            for (size_t i = 0; i < m_drawer_groups.size(); ++i) {
                if (!is_drawer_selected(static_cast<int>(i))) continue;
                for (const auto& t : m_drawer_groups[i].tracks) tracks.push_back(t);
            }
        } else {
            if (m_selected_groups.size() <= 1) return fallback.tracks;
            for (const auto& sec : m_sections) {
                for (int idx : sec.visible_indices) {
                    if (!is_group_selected(idx) || idx < 0 || static_cast<size_t>(idx) >= m_groups.size()) continue;
                    for (const auto& t : m_groups[idx].tracks) tracks.push_back(t);
                }
            }
        }
        return tracks.empty() ? fallback.tracks : tracks;
    }

    void select_tracks_in_playlist(const std::vector<metadb_handle_ptr>& tracks) {
        if (m_browse_library || tracks.empty()) return;
        auto playlists = playlist_manager::get();
        const auto active = playlists->get_active_playlist();
        if (active == pfc::infinite_size) return;
        playlists->playlist_clear_selection(active);
        t_size first = pfc::infinite_size;
        for (const auto& track : tracks) {
            t_size index = pfc::infinite_size;
            if (playlists->playlist_find_item(active, track, index)) {
                playlists->playlist_set_selection_single(active, index, true);
                if (first == pfc::infinite_size) first = index;
            }
        }
        if (first != pfc::infinite_size) playlists->playlist_set_focus_item(active, first);
    }

    void select_group_in_playlist(const library_group& group) {
        select_tracks_in_playlist(group.tracks);
    }

    void copy_group_title(HWND owner, const library_group& group) {
        if (!OpenClipboard(owner)) return;
        EmptyClipboard();
        const auto text = widen(group.title.c_str());
        const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory) {
            void* destination = GlobalLock(memory);
            memcpy(destination, text.c_str(), bytes);
            GlobalUnlock(memory);
            if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
        }
        CloseClipboard();
    }

    void populate_playlist_menu(HMENU menu, bool send, const library_group& group) {
        auto playlists = playlist_manager::get();
        const t_size count = playlists->get_playlist_count();
        const UINT base = send ? playlist_send_base : playlist_add_base;
        if (count == 0) {
            AppendMenuW(menu, MF_STRING | MF_GRAYED, base, L"No playlists");
            return;
        }
        for (t_size i = 0; i < count; ++i) {
            pfc::string8 name;
            playlists->playlist_get_name(i, name);
            AppendMenuW(menu, MF_STRING, base + static_cast<UINT>(i), widen(name.c_str()).c_str());
        }
        (void)group;
    }

    void send_tracks_to_playlist(const std::vector<metadb_handle_ptr>& tracks, t_size playlist, bool append) {
        auto playlists = playlist_manager::get();
        if (playlist >= playlists->get_playlist_count() || tracks.empty()) return;
        pfc::list_t<metadb_handle_ptr> items;
        for (const auto& track : tracks) items.add_item(track);
        if (!append) {
            playlists->playlist_clear(playlist);
            playlists->playlist_add_items(playlist, items, bit_array_true());
            playlists->set_active_playlist(playlist);
        } else {
            playlists->playlist_insert_items(playlist, playlists->playlist_get_item_count(playlist), items, bit_array_true());
        }
    }

    void send_group_to_playlist(const library_group& group, t_size playlist, bool append) {
        send_tracks_to_playlist(group.tracks, playlist, append);
    }

    void show_panel_context(HWND wnd, POINT point) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | (m_browse_library ? MF_CHECKED : 0), 1, L"Browse Library");
        AppendMenuW(menu, MF_STRING | (!m_browse_library ? MF_CHECKED : 0), 2, L"Browse Active Playlist");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 3, L"Refresh");
        AppendMenuW(menu, MF_STRING, preferences_command, L"Preferences...");
        const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, wnd, nullptr);
        DestroyMenu(menu);
        if (command == 1 || command == 2) set_source(wnd, command == 1);
        else if (command == 3) rebuild_library(true);
        else if (command == preferences_command) show_preferences(wnd);
    }

    void show_group_context(HWND wnd, int group_index, POINT point) {
        if (!is_group_selected(group_index)) {
            clear_drawer_selection();
            set_single_selection(group_index);
        } else {
            m_selected_group = group_index;
        }
        show_group_context_for(wnd, m_groups[group_index], point, false, group_index);
    }

    void show_group_context_for(HWND wnd, const library_group& group, POINT point, bool is_drawer, int item_index) {
        const size_t selection_count = is_drawer ? m_drawer_selected_set.size() : m_selected_groups.size();
        const bool multi_selected = selection_count > 1;
        const auto target_tracks = collect_tracks_for_selection(is_drawer, group);
        select_tracks_in_playlist(target_tracks);
        InvalidateRect(wnd, nullptr, FALSE);

        HMENU menu = CreatePopupMenu();
        HMENU grouping = CreatePopupMenu();
        AppendMenuW(grouping, MF_STRING, preferences_command, L"Preferences...");
        AppendMenuW(grouping, MF_SEPARATOR, 0, nullptr);
        const auto presets = get_grouping_presets();
        constexpr UINT preset_base = 3000;
        const int active_preset = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(presets.size()) - 1);
        for (size_t i = 0; i < presets.size() && i < 100; ++i) {
            AppendMenuW(grouping, MF_STRING | (static_cast<int>(i) == active_preset ? MF_CHECKED : 0),
                preset_base + static_cast<UINT>(i), widen(presets[i].name.c_str()).c_str());
        }
        AppendMenuW(grouping, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(grouping, MF_STRING, 3100, L"New Group");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(grouping), L"Grouping");

        HMENU browse = CreatePopupMenu();
        AppendMenuW(browse, MF_STRING | (m_browse_library ? MF_CHECKED : 0), 20, L"Browse Library");
        AppendMenuW(browse, MF_STRING | (!m_browse_library ? MF_CHECKED : 0), 21, L"Browse Active Playlist");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(browse), L"Browse");

        HMENU send = CreatePopupMenu();
        populate_playlist_menu(send, true, group);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(send), L"Send to Playlist");
        HMENU add = CreatePopupMenu();
        populate_playlist_menu(add, false, group);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(add), L"Add to Playlist");

        // Allow pinning this child group as the representative cover/title for its parent group.
        constexpr UINT pin_rep_cmd = 3200;
        constexpr UINT reset_rep_cmd = 3201;
        constexpr UINT reload_art_cmd = 3202;
        std::string rep_parent_key;
        size_t rep_parent_layer = 0;
        bool can_pin_rep = false;
        if (is_drawer && m_drawer_open && !m_drawer_parent_key.empty() && !multi_selected) {
            rep_parent_key = m_drawer_parent_key;
            rep_parent_layer = m_group_stack.size();
            can_pin_rep = true;
        } else if (!is_drawer && !m_group_stack.empty() && !multi_selected) {
            rep_parent_layer = m_group_stack.size() - 1;
            if (m_current_display_mode == 1) rep_parent_key = section_parent_key_for_group(item_index);
            if (rep_parent_key.empty() && !m_group_key_path.empty()) rep_parent_key = m_group_key_path.back();
            can_pin_rep = !rep_parent_key.empty();
        }
        if (can_pin_rep) {
            const auto ov_map = get_rep_overrides();
            const std::string ov_id = make_rep_override_id(m_current_preset, rep_parent_layer, rep_parent_key);
            const auto ov_it = ov_map.find(ov_id);
            const bool is_pinned = ov_it != ov_map.end() && ov_it->second == group.key;
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | (is_pinned ? MF_CHECKED : 0), pin_rep_cmd, L"Use as parent group cover");
            if (ov_it != ov_map.end()) {
                AppendMenuW(menu, MF_STRING, reset_rep_cmd, L"Reset parent group cover");
            }
        }

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, reload_art_cmd, L"Reload Artwork");

        service_ptr_t<contextmenu_manager> native;
        contextmenu_manager::g_create(native);
        if (native.is_valid()) {
            const unsigned flags = contextmenu_manager::flag_show_shortcuts
                | ((GetKeyState(VK_SHIFT) & 0x8000) ? contextmenu_manager::flag_view_full : contextmenu_manager::flag_view_reduced);
            pfc::list_t<metadb_handle_ptr> context_items;
            for (const auto& track : target_tracks) context_items.add_item(track);
            native->init_context(context_items, flags);
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            contextmenu_manager::win32_build_menu(menu, native->get_root(), native_context_base, 50000);
        }

        const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, wnd, nullptr);
        DestroyMenu(menu);
        const UINT playlist_count = static_cast<UINT>(playlist_manager::get()->get_playlist_count());
        if (command == 20) set_source(wnd, true);
        else if (command == 21) set_source(wnd, false);
        else if (command == preferences_command) show_preferences(wnd);
        else if (command == 3100) {
            auto editable = get_grouping_presets();
            const int active = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(editable.size()) - 1);
            auto& layers = editable[active].layers;
            std::string name = "New Group";
            for (int serial = 2; std::any_of(layers.begin(), layers.end(), [&name](const auto& layer) { return layer.name == name; }); ++serial)
                name = "New Group " + std::to_string(serial);
            layers.push_back({ name, "%album%", "$if2(%album%,%title%)", "$if2(%album artist%,%artist%)  -  %date%  -  %totaltracks% tracks" });
            set_grouping_presets(editable);
            m_current_preset = active;
            rebuild_library(true);
            show_preferences(wnd);
        }
        else if (command == 3200 && can_pin_rep) {
            auto ov_map = get_rep_overrides();
            ov_map[make_rep_override_id(m_current_preset, rep_parent_layer, rep_parent_key)] = group.key;
            set_rep_overrides(ov_map);
            const metadb_handle_ptr new_rep = group.rep_track.is_valid() ? group.rep_track : (group.tracks.empty() ? metadb_handle_ptr{} : group.tracks.front());
            if (new_rep.is_valid()) {
                if (is_drawer && m_drawer_open && m_drawer_parent_index >= 0 && static_cast<size_t>(m_drawer_parent_index) < m_groups.size()) {
                    auto& parent = m_groups[m_drawer_parent_index];
                    parent.rep_track = new_rep;
                    invalidate_group_art_cache(wnd, parent, false, m_drawer_parent_index);
                } else if (!m_group_stack.empty()) {
                    for (auto& parent : m_group_stack.back()) {
                        if (parent.key == rep_parent_key) {
                            parent.rep_track = new_rep;
                            break;
                        }
                    }
                }
            }
        }
        else if (command == 3201 && can_pin_rep) {
            auto ov_map = get_rep_overrides();
            ov_map.erase(make_rep_override_id(m_current_preset, rep_parent_layer, rep_parent_key));
            set_rep_overrides(ov_map);
            auto reset_parent_rep = [&](library_group& parent, size_t p_layer) {
                if (parent.tracks.empty()) return;
                metadb_handle_ptr rep = parent.tracks.front();
                const auto presets_now = get_grouping_presets();
                if (m_current_preset >= 0 && m_current_preset < static_cast<int>(presets_now.size())
                    && p_layer < presets_now[m_current_preset].layers.size()) {
                    const auto& rs = presets_now[m_current_preset].layers[p_layer].rep_sort;
                    if (!rs.empty()) {
                        auto script = titleformat_compiler::get()->compile(rs.c_str());
                        if (script.is_valid()) {
                            std::string best;
                            bool have = false;
                            for (const auto& t : parent.tracks) {
                                pfc::string8 val;
                                t->format_title(nullptr, val, script, nullptr);
                                if (!have || pfc::stricmp_ascii(val.c_str(), best.c_str()) < 0) {
                                    best = val.c_str();
                                    rep = t;
                                    have = true;
                                }
                            }
                        }
                    }
                }
                parent.rep_track = rep;
            };
            if (is_drawer && m_drawer_open && m_drawer_parent_index >= 0 && static_cast<size_t>(m_drawer_parent_index) < m_groups.size()) {
                auto& parent = m_groups[m_drawer_parent_index];
                reset_parent_rep(parent, rep_parent_layer);
                invalidate_group_art_cache(wnd, parent, false, m_drawer_parent_index);
            } else if (!m_group_stack.empty()) {
                for (auto& parent : m_group_stack.back()) {
                    if (parent.key == rep_parent_key) {
                        reset_parent_rep(parent, rep_parent_layer);
                        break;
                    }
                }
            }
        }
        else if (command == reload_art_cmd) {
            invalidate_group_art_cache(wnd, group, is_drawer, item_index);
        }
        else if (command >= 3000 && command < 3100) {
            const int selected = static_cast<int>(command - 3000);
            if (selected < static_cast<int>(presets.size())) {
                g_active_grouping_preset = selected;
                m_current_preset = selected;
                m_scroll_y = 0;
                g_saved_scroll.set(0);
                rebuild_library(false);
            }
        }
        else if (command >= playlist_send_base && command < playlist_send_base + playlist_count)
            send_tracks_to_playlist(target_tracks, command - playlist_send_base, false);
        else if (command >= playlist_add_base && command < playlist_add_base + playlist_count)
            send_tracks_to_playlist(target_tracks, command - playlist_add_base, true);
        else if (command >= native_context_base && command < native_context_base + 50000 && native.is_valid())
            native->execute_by_id(command - native_context_base);
    }

    void set_source(HWND wnd, bool library) {
        m_browse_library = library;
        m_settings.source_mode = library ? 1 : 0;
        g_panel_preferences.set(m_settings);
        m_scroll_y = 0;
        m_restore_state_pending = false;
        g_saved_scroll.set(0);
        if (!library) KillTimer(wnd, library_retry_timer);
        rebuild_library(false);
    }

    double tile_scale_factor() const { return static_cast<double>(m_tile_scale) / 100.0; }
    int cur_tile_width() const { return std::max(180, static_cast<int>(std::lround(base_tile_width * tile_scale_factor()))); }
    int cur_tile_height() const { return std::max(110, static_cast<int>(std::lround(base_tile_height * tile_scale_factor()))); }
    int cur_tile_gap() const { return std::max(6, static_cast<int>(std::lround(base_tile_gap * tile_scale_factor()))); }
    int cur_tile_pad() const { return std::max(6, static_cast<int>(std::lround(base_tile_pad * tile_scale_factor()))); }
    int cur_art_max() const { return std::max(64, cur_tile_height() - 2 * cur_tile_pad()); }

    void rebuild_tile_font() {
        if (m_tile_font) { DeleteObject(m_tile_font); m_tile_font = nullptr; }
        if (m_title_font) { DeleteObject(m_title_font); m_title_font = nullptr; }
        LOGFONTW lf{};
        if (GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(lf), &lf) > 0) {
            const int base_h = lf.lfHeight != 0 ? lf.lfHeight : -12;
            const int scaled = static_cast<int>(std::lround(base_h * tile_scale_factor()));
            lf.lfHeight = base_h < 0 ? std::min(-8, scaled) : std::max(8, scaled);
            m_tile_font = CreateFontIndirectW(&lf);
            lf.lfWeight = FW_BOLD;
            m_title_font = CreateFontIndirectW(&lf);
        }
    }

    void execute_click_action(HWND wnd, int group_index, click_action action) {
        if (group_index < 0 || static_cast<size_t>(group_index) >= m_groups.size()) return;
        execute_click_action_on(wnd, m_groups[group_index], action, false, group_index);
    }

    void execute_click_action_on(HWND wnd, const library_group& group, click_action action, bool is_drawer, int item_index) {
        switch (action) {
        case click_action::none:
            break;
        case click_action::select_group:
            if (is_drawer) m_drawer_selected = item_index;
            else m_selected_group = item_index;
            if (!m_browse_library) select_tracks_in_playlist(collect_tracks_for_selection(is_drawer, group));
            break;
        case click_action::open_group:
            if (is_drawer) enter_from_drawer(wnd, item_index);
            else enter_group(item_index);
            break;
        case click_action::replace_active_playlist:
            add_tracks_to_playlist(collect_tracks_for_selection(is_drawer, group), true);
            break;
        case click_action::append_active_playlist:
            add_tracks_to_playlist(collect_tracks_for_selection(is_drawer, group), false);
            break;
        case click_action::add_to_playback_queue: {
            auto playlists = playlist_manager::get();
            for (const auto& track : collect_tracks_for_selection(is_drawer, group)) playlists->queue_add_item(track);
            break;
        }
        }
    }

    int tile_columns(HWND wnd) const {
        RECT rc{}; GetClientRect(wnd, &rc);
        const int gap = cur_tile_gap();
        const int tw = cur_tile_width();
        return std::max(1, (std::max(1, static_cast<int>(rc.right) - 20) + gap) / (tw + gap));
    }

    int tile_width_for(HWND wnd) const {
        RECT rc{}; GetClientRect(wnd, &rc);
        const int columns = tile_columns(wnd);
        const int gap = cur_tile_gap();
        return std::max(140, (static_cast<int>(rc.right) - 20 - (columns - 1) * gap) / columns);
    }

    void show_preferences(HWND wnd) {
        (void)wnd;
        ui_control::get()->show_preferences(guid_grouping_preferences_page);
    }

    static std::string fold_for_search(const std::string& input) {
        if (input.empty()) return {};
        const std::wstring wide = widen(input.c_str());
        if (wide.empty()) return {};
        const int needed = FoldStringW(MAP_COMPOSITE, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0);
        std::wstring decomposed;
        if (needed > 0) {
            decomposed.resize(static_cast<size_t>(needed));
            FoldStringW(MAP_COMPOSITE, wide.c_str(), static_cast<int>(wide.size()), decomposed.data(), needed);
        } else {
            decomposed = wide;
        }
        std::wstring out;
        out.reserve(decomposed.size());
        for (wchar_t ch : decomposed) {
            // Skip combining diacritical marks.
            if ((ch >= 0x0300 && ch <= 0x036F)
                || (ch >= 0x1AB0 && ch <= 0x1AFF)
                || (ch >= 0x1DC0 && ch <= 0x1DFF)
                || (ch >= 0x20D0 && ch <= 0x20FF)
                || (ch >= 0xFE20 && ch <= 0xFE2F)) {
                continue;
            }
            // Fullwidth ASCII -> standard ASCII.
            if (ch >= 0xFF01 && ch <= 0xFF5E) {
                ch = static_cast<wchar_t>(ch - 0xFEE0);
            } else if (ch == 0x3000) {
                ch = L' ';
            }
            switch (ch) {
            case 0x00DF: case 0x1E9E: out += L"ss"; continue; // ß, ẞ
            case 0x00C6: case 0x00E6: out += L"ae"; continue; // Æ, æ
            case 0x0152: case 0x0153: out += L"oe"; continue; // Œ, œ
            case 0x00D8: case 0x00F8: out.push_back(L'o'); continue; // Ø, ø
            case 0x0110: case 0x0111: case 0x00D0: case 0x00F0: out.push_back(L'd'); continue; // Đ, đ, Ð, ð
            case 0x0141: case 0x0142: out.push_back(L'l'); continue; // Ł, ł
            case 0x00DE: case 0x00FE: out += L"th"; continue; // Þ, þ
            case 0x0131: out.push_back(L'i'); continue; // ı
            case 0x0126: case 0x0127: out.push_back(L'h'); continue; // Ħ, ħ
            case 0x0166: case 0x0167: out.push_back(L't'); continue; // Ŧ, ŧ
            case 0x014A: case 0x014B: out.push_back(L'n'); continue; // Ŋ, ŋ
            case 0x2018: case 0x2019: case 0x02BC: out.push_back(L'\''); continue; // curly quotes
            case 0x201C: case 0x201D: out.push_back(L'"'); continue;
            case 0x2013: case 0x2014: case 0x2212: out.push_back(L'-'); continue; // en/em/minus dash
            default: out.push_back(ch); break;
            }
        }
        if (!out.empty()) CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
        const int utf8_len = WideCharToMultiByte(CP_UTF8, 0, out.c_str(), static_cast<int>(out.size()), nullptr, 0, nullptr, nullptr);
        if (utf8_len <= 0) return {};
        std::string result(static_cast<size_t>(utf8_len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, out.c_str(), static_cast<int>(out.size()), result.data(), utf8_len, nullptr, nullptr);
        return result;
    }

    static bool contains_case_insensitive(const std::string& text, const std::string& query) {
        if (query.empty()) return true;
        const std::string folded_query = fold_for_search(query);
        if (folded_query.empty()) return true;
        const std::string folded_text = fold_for_search(text);
        return folded_text.find(folded_query) != std::string::npos;
    }

    int visible_group_at(int visible_index) const {
        return visible_index >= 0 && static_cast<size_t>(visible_index) < m_visible_groups.size() ? m_visible_groups[visible_index] : -1;
    }

    int visible_group_count() const { return static_cast<int>(m_visible_groups.size()); }

    void update_scrollbar(HWND wnd) {
        RECT rc{}; GetClientRect(wnd, &rc);
        m_view_height = std::max(1, static_cast<int>(rc.bottom) - 64);
        SCROLLINFO si{ sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS };
        si.nMin = 0; si.nMax = std::max(0, m_content_height - 1); si.nPage = static_cast<UINT>(m_view_height);
        if (!m_restore_state_pending && !m_pending_scroll_apply && rc.bottom > 64) {
            m_scroll_y = std::clamp(m_scroll_y, 0, std::max(0, m_content_height - m_view_height));
        }
        si.nPos = std::clamp(m_scroll_y, 0, std::max(0, m_content_height - m_view_height));
        SetScrollInfo(wnd, SB_VERT, &si, TRUE);
    }

    void invalidate_content(HWND wnd) {
        RECT rc{}; GetClientRect(wnd, &rc);
        RECT content{ 0, 64, rc.right, rc.bottom };
        InvalidateRect(wnd, &content, FALSE);
    }

    void scroll_content(HWND wnd, int old_scroll_y) {
        if (old_scroll_y == m_scroll_y) return;
        const int delta = old_scroll_y - m_scroll_y;
        RECT rc{}; GetClientRect(wnd, &rc);
        RECT content{ 0, 64, rc.right, rc.bottom };
        const int height = content.bottom - content.top;
        if (std::abs(delta) >= height) {
            invalidate_content(wnd);
            return;
        }
        ScrollWindowEx(wnd, 0, delta, &content, &content, nullptr, nullptr, SW_INVALIDATE);
    }

    void add_tracks_to_playlist(const std::vector<metadb_handle_ptr>& tracks, bool replace = false) {
        if (tracks.empty()) return;
        auto playlists = playlist_manager::get();
        const t_size active = playlists->get_active_playlist();
        if (active == pfc::infinite_size) return;
        if (!m_browse_library) {
            select_tracks_in_playlist(tracks);
            return;
        }
        pfc::list_t<metadb_handle_ptr> items;
        for (const auto& track : tracks) items.add_item(track);
        if (replace) {
            playlists->playlist_clear(active);
            playlists->playlist_add_items(active, items, bit_array_true());
        } else {
            playlists->playlist_insert_items(active, playlists->playlist_get_item_count(active), items, bit_array_true());
        }
    }

    void add_group_to_playlist(const library_group& group, bool replace = false) {
        add_tracks_to_playlist(group.tracks, replace);
    }

    void start_group_drag(HWND wnd, int group_index) {
        if (group_index < 0 || static_cast<size_t>(group_index) >= m_groups.size()) return;
        start_drag_for_tracks(wnd, collect_tracks_for_selection(false, m_groups[group_index]));
    }

    void start_drawer_group_drag(HWND wnd, int drawer_index) {
        if (drawer_index < 0 || static_cast<size_t>(drawer_index) >= m_drawer_groups.size()) return;
        start_drag_for_tracks(wnd, collect_tracks_for_selection(true, m_drawer_groups[drawer_index]));
    }

    void start_drag_for_tracks(HWND wnd, const std::vector<metadb_handle_ptr>& tracks) {
        if (tracks.empty()) return;
        pfc::list_t<metadb_handle_ptr> items;
        for (const auto& track : tracks) items.add_item(track);
        auto data = playlist_incoming_item_filter::get()->create_dataobject_ex(items);
        if (data.is_empty()) return;
        auto* source = new esplaylist_group_drop_source();
        DWORD effect = DROPEFFECT_NONE;
        DoDragDrop(data.get_ptr(), source, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
        source->Release();
        (void)wnd;
    }

    void draw_text(HDC dc, const std::wstring& text, RECT& rc, UINT flags, COLORREF colour) {
        SetTextColor(dc, colour);
        DrawTextW(dc, text.c_str(), -1, &rc, flags | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    void request_art(HWND wnd, int group_index) {
        request_art_impl(wnd, group_index, false);
    }

    void request_drawer_art(HWND wnd, int drawer_index) {
        request_art_impl(wnd, drawer_index, true);
    }

    void request_art_impl(HWND wnd, int group_index, bool is_drawer) {
        auto& art_map = is_drawer ? m_drawer_art : m_art;
        auto& pending = is_drawer ? m_drawer_art_pending : m_art_pending;
        auto& missing = is_drawer ? m_drawer_art_missing : m_art_missing;
        const auto& groups = is_drawer ? m_drawer_groups : m_groups;
        const int art_setting = is_drawer ? m_drawer_artwork : m_current_artwork;
        const uint64_t generation = is_drawer ? m_drawer_art_generation : m_art_generation;
        const auto gen_token = is_drawer ? m_drawer_art_gen_atomic : m_art_gen_atomic;

        if (art_map.contains(group_index) || pending.contains(group_index) || missing.contains(group_index) || group_index < 0
            || static_cast<size_t>(group_index) >= groups.size() || groups[group_index].tracks.empty()) return;
        if (art_setting == 0) { missing.insert(group_index); return; }

        GUID art_type = album_art_ids::cover_front;
        if (art_setting == 2) art_type = album_art_ids::cover_back;
        else if (art_setting == 3) art_type = album_art_ids::artist;
        else if (art_setting == 4) art_type = album_art_ids::disc;

        const metadb_handle_ptr art_track = groups[group_index].rep_track.is_valid()
            ? groups[group_index].rep_track : groups[group_index].tracks.front();
        const int req_size = std::clamp(cur_art_max(), 180, 512);
        const int bucket = art_size_bucket(req_size);
        m_art_loaded_size = std::max(m_art_loaded_size, bucket);
        const std::string cache_base = strata_cache_base_path(art_type, art_track->get_path(), bucket);

        pending.insert(group_index);
        enqueue_art_task([wnd, art_track, art_type, group_index, generation, gen_token, is_drawer, bucket, cache_base]() {
            if (gen_token && gen_token->load(std::memory_order_relaxed) != generation) return;
            auto* result = new artwork_result();
            result->group_index = group_index;
            result->generation = generation;
            result->is_drawer = is_drawer;
            try {
                abort_callback_dummy aborter;
                // 1) Fast path: load tiny cached thumbnail directly from Strata's disk cache.
                for (const char* ext : { ".jpg", ".png" }) {
                    const std::string file_path = cache_base + ext;
                    const std::wstring wide_file = widen(file_path.c_str());
                    if (!wide_file.empty() && ::GetFileAttributesW(wide_file.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        result->image = fb2k::imageCreator::get()->loadImageFromFile(file_path.c_str(), aborter);
                        if (result->image.is_valid()) break;
                    }
                }
                // 2) Cache miss: read live artwork via album_art_manager_v2, ACTUALLY resize to bucket,
                // save tiny thumbnail to disk, and reload the tiny thumbnail into memory for fast painting.
                if (!result->image.is_valid() && (!gen_token || gen_token->load(std::memory_order_relaxed) == generation)) {
                    pfc::list_t<metadb_handle_ptr> items;
                    items.add_item(art_track);
                    pfc::list_t<GUID> ids;
                    ids.add_item(art_type);
                    auto mgr = album_art_manager_v2::get();
                    auto extractor = mgr->open(items, ids, aborter);
                    if (extractor.is_valid()) {
                        album_art_data::ptr data;
                        if (extractor->query(art_type, data, aborter) && data.is_valid() && data->get_size() > 0) {
                            fb2k::imageCreator::arg_t arg{};
                            arg.inWantSize = fb2k::imageSizeMake(bucket, bucket);
                            auto decoded = fb2k::imageCreator::get()->loadImageData2(
                                data->get_ptr(), data->get_size(), nullptr, arg);
                            if (decoded.is_valid()) {
                                const bool use_png = decoded->hasAlpha();
                                const std::string out_file = cache_base + (use_png ? ".png" : ".jpg");
                                const std::wstring wide_out = widen(out_file.c_str());
                                auto* native = static_cast<Gdiplus::Image*>(decoded->getNative());
                                if (native && save_resized_thumbnail(native, bucket, use_png, wide_out)) {
                                    // Load the tiny resized thumbnail back so memory & paint stay fast.
                                    auto small_img = fb2k::imageCreator::get()->loadImageFromFile(out_file.c_str(), aborter);
                                    result->image = small_img.is_valid() ? small_img : decoded;
                                } else {
                                    result->image = decoded;
                                }
                            }
                        }
                    }
                }
            } catch (...) {}
            if (gen_token && gen_token->load(std::memory_order_relaxed) != generation) {
                delete result;
                return;
            }
            if (!PostMessageW(wnd, artwork_result_message, 0, reinterpret_cast<LPARAM>(result)))
                delete result;
        });
    }

    void cancel_pending_art() {
        ++m_art_generation;
        if (m_art_gen_atomic) m_art_gen_atomic->store(m_art_generation, std::memory_order_relaxed);
        m_art_loaders.clear();
        m_art_pending.clear();
        ++m_drawer_art_generation;
        if (m_drawer_art_gen_atomic) m_drawer_art_gen_atomic->store(m_drawer_art_generation, std::memory_order_relaxed);
        m_drawer_art_loaders.clear();
        m_drawer_art_pending.clear();
    }

    void invalidate_group_art_cache(HWND wnd, const library_group& group, bool is_drawer, int item_index) {
        if (group.tracks.empty()) return;
        const int art_setting = is_drawer ? m_drawer_artwork : m_current_artwork;
        GUID art_type = album_art_ids::cover_front;
        if (art_setting == 2) art_type = album_art_ids::cover_back;
        else if (art_setting == 3) art_type = album_art_ids::artist;
        else if (art_setting == 4) art_type = album_art_ids::disc;
        if (art_setting != 0) {
            const metadb_handle_ptr& art_track = group.rep_track.is_valid() ? group.rep_track : group.tracks.front();
            evict_strata_cache_entry(art_type, art_track->get_path());
        }
        auto& art_map = is_drawer ? m_drawer_art : m_art;
        auto& missing = is_drawer ? m_drawer_art_missing : m_art_missing;
        auto& pending = is_drawer ? m_drawer_art_pending : m_art_pending;
        auto& loaders = is_drawer ? m_drawer_art_loaders : m_art_loaders;
        art_map.erase(item_index);
        missing.erase(item_index);
        pending.erase(item_index);
        loaders.erase(item_index);
        if (wnd) {
            RECT tr{};
            if (is_drawer ? drawer_tile_rect(wnd, item_index, tr) : tile_rect_for_group(wnd, item_index, tr))
                InvalidateRect(wnd, &tr, FALSE);
            request_art_impl(wnd, item_index, is_drawer);
        }
    }

    void schedule_artwork_timer(HWND wnd) {
        if (!wnd) return;
        const size_t in_flight = m_art_pending.size() + m_drawer_art_pending.size();
        if (in_flight >= max_parallel_artwork) return;
        RECT client{}; GetClientRect(wnd, &client);
        const int columns = tile_columns(wnd);
        const int th = cur_tile_height();
        const int gap = cur_tile_gap();
        if (m_current_artwork != 0) {
            for (size_t si = 0; si < m_sections.size(); ++si) {
                const auto& sec = m_sections[si];
                if (sec.visible_indices.empty()) continue;
                if (70 + sec.bottom_y - m_scroll_y <= 64) continue;
                if (70 + sec.tiles_y - m_scroll_y >= client.bottom) break;
                for (size_t i = 0; i < sec.visible_indices.size(); ++i) {
                    const int row = static_cast<int>(i) / columns;
                    int y_off = sec.tiles_y + row * (th + gap);
                    if (m_drawer_open && static_cast<int>(si) == m_drawer_section_index && row > m_drawer_after_row)
                        y_off += m_drawer_height + gap;
                    const int y = 70 + y_off - m_scroll_y;
                    if (y + th <= 64 || y >= client.bottom) continue;
                    const int group_index = sec.visible_indices[i];
                    if (!m_art.contains(group_index) && !m_art_missing.contains(group_index) && !m_art_pending.contains(group_index)) {
                        SetTimer(wnd, artwork_timer, artwork_delay_ms, nullptr);
                        return;
                    }
                }
            }
        }
        if (m_drawer_open && m_drawer_artwork != 0) {
            for (size_t i = 0; i < m_drawer_groups.size(); ++i) {
                RECT tr{};
                if (!drawer_tile_rect(wnd, static_cast<int>(i), tr)) continue;
                if (tr.bottom <= 64 || tr.top >= client.bottom) continue;
                const int di = static_cast<int>(i);
                if (!m_drawer_art.contains(di) && !m_drawer_art_missing.contains(di) && !m_drawer_art_pending.contains(di)) {
                    SetTimer(wnd, artwork_timer, artwork_delay_ms, nullptr);
                    return;
                }
            }
        }
    }

    void schedule_visible_art(HWND wnd) {
        RECT client{}; GetClientRect(wnd, &client);
        const int columns = tile_columns(wnd);
        const int th = cur_tile_height();
        const int gap = cur_tile_gap();
        if (m_drawer_open && m_drawer_artwork != 0) {
            for (size_t i = 0; i < m_drawer_groups.size() && (m_art_pending.size() + m_drawer_art_pending.size()) < max_parallel_artwork; ++i) {
                RECT tr{};
                if (!drawer_tile_rect(wnd, static_cast<int>(i), tr)) continue;
                if (tr.bottom <= 64 || tr.top >= client.bottom) continue;
                const int di = static_cast<int>(i);
                if (!m_drawer_art.contains(di) && !m_drawer_art_missing.contains(di)) request_drawer_art(wnd, di);
            }
        }
        if (m_current_artwork != 0) {
            for (size_t si = 0; si < m_sections.size(); ++si) {
                if ((m_art_pending.size() + m_drawer_art_pending.size()) >= max_parallel_artwork) break;
                const auto& sec = m_sections[si];
                if (sec.visible_indices.empty()) continue;
                if (70 + sec.bottom_y - m_scroll_y <= 64) continue;
                if (70 + sec.tiles_y - m_scroll_y >= client.bottom) break;
                for (size_t i = 0; i < sec.visible_indices.size() && (m_art_pending.size() + m_drawer_art_pending.size()) < max_parallel_artwork; ++i) {
                    const int row = static_cast<int>(i) / columns;
                    int y_off = sec.tiles_y + row * (th + gap);
                    if (m_drawer_open && static_cast<int>(si) == m_drawer_section_index && row > m_drawer_after_row)
                        y_off += m_drawer_height + gap;
                    const int y = 70 + y_off - m_scroll_y;
                    if (y + th <= 64 || y >= client.bottom) continue;
                    const int group_index = sec.visible_indices[i];
                    if (!m_art.contains(group_index) && !m_art_missing.contains(group_index)) request_art(wnd, group_index);
                }
            }
        }
    }

    void apply_window_theme(HWND wnd) {
        const bool dark = cui::colours::is_dark_mode_active();
        SetWindowTheme(wnd, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        if (m_search) SetWindowTheme(m_search, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
    }

    void paint(HWND wnd) {
        PAINTSTRUCT ps{}; HDC dc = BeginPaint(wnd, &ps);
        RECT client{}; GetClientRect(wnd, &client);
        const int cw = std::max(1, static_cast<int>(client.right));
        const int ch = std::max(1, static_cast<int>(client.bottom));
        if (!m_back_dc) m_back_dc = CreateCompatibleDC(dc);
        if (!m_back_bmp || m_back_w != cw || m_back_h != ch) {
            if (m_back_old_bmp) { SelectObject(m_back_dc, m_back_old_bmp); m_back_old_bmp = nullptr; }
            if (m_back_bmp) { DeleteObject(m_back_bmp); m_back_bmp = nullptr; }
            m_back_bmp = CreateCompatibleBitmap(dc, cw, ch);
            m_back_old_bmp = SelectObject(m_back_dc, m_back_bmp);
            m_back_w = cw; m_back_h = ch;
        }
        HDC buffer = m_back_dc;
        const int saved_dc = SaveDC(buffer);
        cui::colours::helper colours;
        const COLORREF background = colours.get_colour(cui::colours::colour_background);
        const COLORREF foreground = colours.get_colour(cui::colours::colour_text);
        HBRUSH background_brush = CreateSolidBrush(background);
        FillRect(buffer, &client, background_brush); DeleteObject(background_brush);
        IntersectClipRect(buffer, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right, ps.rcPaint.bottom);
        SetBkMode(buffer, TRANSPARENT);
        HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HGDIOBJ old_font = SelectObject(buffer, font);
        const int count_num = visible_group_count();
        const std::wstring count_text = std::to_wstring(count_num) + (count_num == 1 ? L" group" : L" groups");
        SIZE count_size{};
        GetTextExtentPoint32W(buffer, count_text.c_str(), static_cast<int>(count_text.size()), &count_size);
        const int count_left = std::max<int>(10, static_cast<int>(client.right) - 12 - count_size.cx);
        RECT count_rect{ count_left, 38, client.right - 12, 62 };
        draw_text(buffer, count_text, count_rect, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, foreground);

        const bool dark = cui::colours::is_dark_mode_active();
        const COLORREF pill_bg = dark
            ? RGB(std::min(255, GetRValue(background) + 20), std::min(255, GetGValue(background) + 20), std::min(255, GetBValue(background) + 20))
            : RGB(std::max(0, GetRValue(background) - 16), std::max(0, GetGValue(background) - 16), std::max(0, GetBValue(background) - 16));
        const COLORREF pill_hover_bg = dark
            ? RGB(std::min(255, GetRValue(background) + 46), std::min(255, GetGValue(background) + 46), std::min(255, GetBValue(background) + 46))
            : RGB(std::max(0, GetRValue(background) - 36), std::max(0, GetGValue(background) - 36), std::max(0, GetBValue(background) - 36));
        const COLORREF sep_colour = dark
            ? RGB(std::min(255, GetRValue(background) + 120), std::min(255, GetGValue(background) + 120), std::min(255, GetBValue(background) + 120))
            : RGB(std::max(0, GetRValue(background) - 110), std::max(0, GetGValue(background) - 110), std::max(0, GetBValue(background) - 110));

        RECT header{ 10, 38, std::max<int>(10, count_left - 12), 62 };
        m_breadcrumb_hits.clear();
        int crumb_x = header.left;
        auto draw_crumb = [&](const std::wstring& label, size_t depth) {
            if (crumb_x >= header.right) return;
            SIZE size{};
            GetTextExtentPoint32W(buffer, label.c_str(), static_cast<int>(label.size()), &size);
            const int pill_pad_x = 7;
            const int pill_w = size.cx + pill_pad_x * 2;
            const int pill_idx = static_cast<int>(m_breadcrumb_hits.size());
            RECT hit{ crumb_x, header.top + 1, std::min<LONG>(header.right, crumb_x + pill_w), header.bottom - 1 };
            const bool hovered = (pill_idx == m_hovered_crumb);
            HBRUSH pbrush = CreateSolidBrush(hovered ? pill_hover_bg : pill_bg);
            HPEN ppen = CreatePen(PS_NULL, 0, 0);
            HGDIOBJ old_pbrush = SelectObject(buffer, pbrush);
            HGDIOBJ old_ppen = SelectObject(buffer, ppen);
            RoundRect(buffer, hit.left, hit.top, hit.right, hit.bottom, 6, 6);
            SelectObject(buffer, old_pbrush);
            SelectObject(buffer, old_ppen);
            DeleteObject(pbrush);
            DeleteObject(ppen);
            RECT text_rc{ hit.left + pill_pad_x, hit.top, std::max<LONG>(hit.left + pill_pad_x, hit.right - pill_pad_x), hit.bottom };
            draw_text(buffer, label, text_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE, foreground);
            m_breadcrumb_hits.emplace_back(hit, depth);
            crumb_x += pill_w + 2;
        };
        auto draw_separator = [&](const wchar_t* label) {
            if (crumb_x >= header.right) return;
            SIZE size{}; GetTextExtentPoint32W(buffer, label, static_cast<int>(wcslen(label)), &size);
            RECT part{ crumb_x, header.top, std::min<LONG>(header.right, crumb_x + size.cx + 2), header.bottom };
            draw_text(buffer, label, part, DT_LEFT | DT_VCENTER | DT_SINGLELINE, sep_colour);
            crumb_x += size.cx + 2;
        };
        auto draw_plain_label = [&](const std::wstring& label) {
            if (crumb_x >= header.right) return;
            SIZE size{};
            GetTextExtentPoint32W(buffer, label.c_str(), static_cast<int>(label.size()), &size);
            RECT part{ crumb_x, header.top, std::min<LONG>(header.right, crumb_x + size.cx + 2), header.bottom };
            draw_text(buffer, label, part, DT_LEFT | DT_VCENTER | DT_SINGLELINE, sep_colour);
            crumb_x += size.cx + 2;
        };
        // Source and preset names are plain non-clickable labels; only layer segments are clickable pills.
        draw_plain_label(m_browse_library ? L"Library" : L"Playlist");
        draw_separator(L" / ");
        draw_plain_label(widen(m_current_preset_name.c_str()));
        if (!m_layer_names.empty()) {
            draw_separator(L" / ");
            draw_crumb(widen(m_layer_names[0].c_str()), 0);
        } else {
            draw_separator(L" / ");
            draw_crumb(widen(m_current_layer_name.c_str()), 0);
        }
        for (size_t i = 0; i < m_group_path.size(); ++i) {
            if (i + 1 < m_layer_names.size()) {
                draw_separator(L"/");
                draw_crumb(widen(m_layer_names[i + 1].c_str()), i + 1);
            }
        }

        IntersectClipRect(buffer, 0, 64, client.right, client.bottom);
        if (m_rebuilding && m_groups.empty()) {
            RECT msg_rc{ 10, 64, client.right - 10, client.bottom - 10 };
            draw_text(buffer, L"Loading library...", msg_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE, sep_colour);
            SelectObject(buffer, old_font);
            RestoreDC(buffer, saved_dc);
            BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
                ps.rcPaint.bottom - ps.rcPaint.top, buffer, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            EndPaint(wnd, &ps);
            return;
        }
        const int columns = tile_columns(wnd);
        const int item_width = tile_width_for(wnd);
        const int th = cur_tile_height();
        const int gap = cur_tile_gap();
        const int pad = cur_tile_pad();
        const int art_max = cur_art_max();
        const int hdr_h = cur_section_header_height();
        const COLORREF selected_bg = dark
            ? RGB(std::min(255, GetRValue(background) + 32), std::min(255, GetGValue(background) + 32), std::min(255, GetBValue(background) + 32))
            : RGB(std::max(0, GetRValue(background) - 24), std::max(0, GetGValue(background) - 24), std::max(0, GetBValue(background) - 24));
        const COLORREF divider_colour = dark
            ? RGB(std::min(255, GetRValue(background) + 54), std::min(255, GetGValue(background) + 54), std::min(255, GetBValue(background) + 54))
            : RGB(std::max(0, GetRValue(background) - 54), std::max(0, GetGValue(background) - 54), std::max(0, GetBValue(background) - 54));
        const COLORREF drawer_bg = dark
            ? RGB(std::max(0, GetRValue(background) - 8), std::max(0, GetGValue(background) - 8), std::max(0, GetBValue(background) - 8))
            : RGB(std::max(0, GetRValue(background) - 10), std::max(0, GetGValue(background) - 10), std::max(0, GetBValue(background) - 10));
        HFONT body_font = m_tile_font ? m_tile_font : font;
        HFONT title_font = m_title_font ? m_title_font : body_font;
        m_title_tooltip_hits.clear();
        m_drawer_close_hit = {};

        auto draw_single_tile = [&](const library_group& group, const RECT& tile, bool is_selected,
            const std::unordered_map<int, fb2k::imageRef>& art_map, int art_key, int local_pad, int local_art_max) {
            if (is_selected) {
                HBRUSH tile_brush = CreateSolidBrush(selected_bg);
                FillRect(buffer, &tile, tile_brush); DeleteObject(tile_brush);
            }
            const int tw = tile.right - tile.left;
            const int th_local = tile.bottom - tile.top;
            const int art_size = std::min(local_art_max, std::max(48, (tw - 2 * local_pad) / 2));
            const int art_top = tile.top + (th_local - art_size) / 2;
            RECT art{ tile.left + local_pad, art_top, tile.left + local_pad + art_size, art_top + art_size };
            const auto image = art_map.find(art_key);
            Gdiplus::Image* native_image = (image != art_map.end() && image->second.is_valid())
                ? static_cast<Gdiplus::Image*>(image->second->getNative()) : nullptr;
            if (native_image && native_image->GetWidth() > 0 && native_image->GetHeight() > 0) {
                const double img_w = static_cast<double>(native_image->GetWidth());
                const double img_h = static_cast<double>(native_image->GetHeight());
                const double box_w = static_cast<double>(art.right - art.left);
                const double box_h = static_cast<double>(art.bottom - art.top);
                const double ratio = std::min(box_w / img_w, box_h / img_h);
                const int draw_w = std::max(1, static_cast<int>(std::lround(img_w * ratio)));
                const int draw_h = std::max(1, static_cast<int>(std::lround(img_h * ratio)));
                const int draw_x = art.left + ((art.right - art.left) - draw_w) / 2;
                const int draw_y = art.top + ((art.bottom - art.top) - draw_h) / 2;
                Gdiplus::Graphics graphics(buffer);
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
                graphics.DrawImage(native_image, draw_x, draw_y, draw_w, draw_h);
            } else {
                HBRUSH placeholder = CreateSolidBrush(RGB(GetRValue(background) * 9 / 10, GetGValue(background) * 9 / 10, GetBValue(background) * 9 / 10));
                FillRect(buffer, &art, placeholder); DeleteObject(placeholder);
                RECT art_label = art;
                SelectObject(buffer, body_font);
                draw_text(buffer, L"ARTWORK", art_label, DT_CENTER | DT_VCENTER | DT_SINGLELINE, GetSysColor(COLOR_GRAYTEXT));
            }
            const int text_left = tile.left + local_pad + art_size + std::max(8, local_pad + 2);
            const int text_right = tile.right - local_pad;
            RECT title_bounds{ text_left, art_top, text_right, art_top + art_size };
            SelectObject(buffer, title_font);
            bool title_truncated = false;
            const int title_used = draw_titleformat_text(buffer, group.title, title_bounds, true, foreground, false, 2, &title_truncated);
            if (title_truncated) {
                RECT tip_rect{ text_left, art_top, text_right, art_top + title_used };
                m_title_tooltip_hits.emplace_back(tip_rect, widen(strip_titleformat_colors(group.title.c_str()).c_str()));
            }
            const int side_top = std::min<int>(art_top + art_size, art_top + title_used + std::max(4, local_pad / 2));
            RECT side_bounds{ text_left, side_top, text_right, art_top + art_size };
            SelectObject(buffer, body_font);
            draw_titleformat_text(buffer, group.side, side_bounds, true, foreground);
        };

        for (size_t si = 0; si < m_sections.size(); ++si) {
            const auto& sec = m_sections[si];
            if (sec.visible_indices.empty()) continue;
            if (70 + sec.bottom_y - m_scroll_y <= 64) continue;
            if (70 + sec.header_y - m_scroll_y >= client.bottom) break;

            if (sec.has_header) {
                const int hy = 70 + sec.header_y - m_scroll_y;
                if (hy + hdr_h > 64 && hy < client.bottom) {
                    const std::string plain_hdr = strip_titleformat_colors(sec.header_title.c_str());
                    const std::wstring wide_hdr = widen(plain_hdr.c_str());
                    SelectObject(buffer, title_font);
                    SIZE hdr_sz{};
                    GetTextExtentPoint32W(buffer, wide_hdr.c_str(), static_cast<int>(wide_hdr.size()), &hdr_sz);
                    const int hdr_right = std::max<int>(10, static_cast<int>(client.right) - 12);
                    RECT hdr_rc{ 10, hy, hdr_right, hy + hdr_h };
                    draw_titleformat_text(buffer, sec.header_title, hdr_rc, false, foreground, false, 1, nullptr);
                    const int line_x = std::min<int>(hdr_right, 10 + hdr_sz.cx + 10);
                    if (line_x < hdr_right) {
                        const int mid_y = hy + hdr_h / 2;
                        HPEN div_pen = CreatePen(PS_SOLID, 1, divider_colour);
                        HGDIOBJ old_div = SelectObject(buffer, div_pen);
                        MoveToEx(buffer, line_x, mid_y, nullptr);
                        LineTo(buffer, hdr_right, mid_y);
                        SelectObject(buffer, old_div);
                        DeleteObject(div_pen);
                    }
                }
            }

            for (size_t i = 0; i < sec.visible_indices.size(); ++i) {
                const int group_index = sec.visible_indices[i];
                const auto& group = m_groups[group_index];
                const int col = static_cast<int>(i) % columns;
                const int row = static_cast<int>(i) / columns;
                int y_off = sec.tiles_y + row * (th + gap);
                if (m_drawer_open && static_cast<int>(si) == m_drawer_section_index && row > m_drawer_after_row)
                    y_off += m_drawer_height + gap;
                const int x = 10 + col * (item_width + gap);
                const int y = 70 + y_off - m_scroll_y;
                if (y + th <= 64 || y >= client.bottom) continue;
                const bool is_selected = is_group_selected(group_index)
                    || (m_drawer_open && m_drawer_parent_index == group_index);
                RECT tile{ x, y, x + item_width, y + th };
                draw_single_tile(group, tile, is_selected, m_art, group_index, pad, art_max);
            }

            // Render the expanded drawer directly underneath the row containing its parent tile,
            // with a speech-bubble pointer originating from the opened tile.
            if (m_drawer_open && static_cast<int>(si) == m_drawer_section_index) {
                const int dy = 70 + m_drawer_y - m_scroll_y;
                const int d_bot = dy + m_drawer_height;
                if (d_bot > 64 && dy < client.bottom) {
                    const int d_left = 10;
                    const int d_right = std::max<int>(d_left + 120, static_cast<int>(client.right) - 10);
                    const int tri_h = cur_drawer_pointer_height();
                    const int tri_half_w = tri_h + 2;
                    const int body_top = dy + tri_h;

                    RECT drawer_rc{ d_left, body_top, d_right, d_bot };
                    HBRUSH d_brush = CreateSolidBrush(drawer_bg);
                    HPEN d_pen = CreatePen(PS_SOLID, 1, divider_colour);
                    HGDIOBJ old_db = SelectObject(buffer, d_brush);
                    HGDIOBJ old_dp = SelectObject(buffer, d_pen);
                    RoundRect(buffer, drawer_rc.left, drawer_rc.top, drawer_rc.right, drawer_rc.bottom, 6, 6);

                    // Compute the horizontal center of the parent tile for the pointer apex.
                    int apex_x = d_left + item_width / 2;
                    RECT parent_rc{};
                    if (tile_rect_for_group(wnd, m_drawer_parent_index, parent_rc)) {
                        apex_x = (parent_rc.left + parent_rc.right) / 2;
                    }
                    apex_x = std::clamp(apex_x, d_left + tri_half_w + 8, d_right - tri_half_w - 8);

                    // Fill the pointer triangle seamlessly (overlapping body_top by 1px to erase the seam).
                    POINT tri[3]{
                        { apex_x - tri_half_w, body_top + 1 },
                        { apex_x, dy },
                        { apex_x + tri_half_w, body_top + 1 }
                    };
                    HPEN null_pen = CreatePen(PS_NULL, 0, 0);
                    SelectObject(buffer, null_pen);
                    Polygon(buffer, tri, 3);
                    SelectObject(buffer, d_pen);
                    MoveToEx(buffer, apex_x - tri_half_w, body_top, nullptr);
                    LineTo(buffer, apex_x, dy);
                    LineTo(buffer, apex_x + tri_half_w, body_top);

                    SelectObject(buffer, old_db);
                    SelectObject(buffer, old_dp);
                    DeleteObject(null_pen);
                    DeleteObject(d_brush);
                    DeleteObject(d_pen);

                    const int close_sz = std::max(18, static_cast<int>(std::lround(20.0 * tile_scale_factor())));
                    RECT close_rc{ d_right - close_sz - 4, body_top + 4, d_right - 4, body_top + close_sz + 4 };
                    m_drawer_close_hit = close_rc;
                    SelectObject(buffer, body_font);
                    draw_text(buffer, L"\x00D7", close_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE, sep_colour);

                    int d_cols = 1;
                    const int dw = drawer_tile_width_for(wnd, d_cols);
                    const int dh = drawer_tile_height();
                    const int d_art_max = std::max(48, dh - 2 * pad);
                    for (size_t di = 0; di < m_drawer_groups.size(); ++di) {
                        const int col = static_cast<int>(di) % d_cols;
                        const int row = static_cast<int>(di) / d_cols;
                        const int tx = d_left + pad + col * (dw + gap);
                        const int ty = body_top + pad + row * (dh + gap);
                        if (ty + dh <= 64 || ty >= client.bottom) continue;
                        RECT d_tile{ tx, ty, tx + dw, ty + dh };
                        draw_single_tile(m_drawer_groups[di], d_tile, is_drawer_selected(static_cast<int>(di)) || m_drawer_selected == static_cast<int>(di),
                            m_drawer_art, static_cast<int>(di), pad, d_art_max);
                    }
                }
            }
        }
        schedule_artwork_timer(wnd);
        SelectObject(buffer, old_font);
        RestoreDC(buffer, saved_dc);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
            ps.rcPaint.bottom - ps.rcPaint.top, buffer, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        EndPaint(wnd, &ps);
    }

    HWND m_search{};
    HWND m_tooltip{};
    std::wstring m_tooltip_text;
    std::vector<std::pair<RECT, std::wstring>> m_title_tooltip_hits;
    HBRUSH m_search_brush{};
    COLORREF m_search_brush_color{};
    HDC m_back_dc{};
    HBITMAP m_back_bmp{};
    HGDIOBJ m_back_old_bmp{};
    int m_back_w{};
    int m_back_h{};
    HFONT m_tile_font{};
    HFONT m_title_font{};
    int m_tile_scale{ 100 };
    int m_art_loaded_size{ 180 };
    int m_hovered_crumb{ -1 };
    bool m_tracking_mouse{};
    std::vector<std::string> m_layer_names;
    std::vector<std::pair<RECT, size_t>> m_breadcrumb_hits;
    std::vector<library_group> m_groups;
    std::vector<group_section> m_sections;
    std::vector<std::vector<library_group>> m_group_stack;
    std::vector<std::vector<group_section>> m_section_stack;
    std::vector<int> m_display_mode_stack;
    std::vector<std::string> m_group_key_path;
    std::vector<std::string> m_group_path;
    std::vector<int> m_scroll_stack;
    std::vector<std::string> m_pending_restore_keys;
    std::vector<int> m_pending_restore_scrolls;
    int m_pending_restore_scroll_y{};
    bool m_pending_scroll_apply{};
    std::vector<int> m_visible_groups;
    std::string m_search_text;
    std::thread m_search_worker;
    uint64_t m_search_generation{};
    uint64_t m_rebuild_generation{};
    bool m_rebuilding{};
    uint64_t m_art_generation{};
    std::shared_ptr<std::atomic<uint64_t>> m_art_gen_atomic{ std::make_shared<std::atomic<uint64_t>>(0) };
    std::unordered_map<int, fb2k::imageRef> m_art;
    std::unordered_map<int, fb2k::objRef> m_art_loaders;
    std::unordered_set<int> m_art_pending;
    std::unordered_set<int> m_art_missing;
    std::deque<int> m_art_lru;
    int m_scroll_y{};
    int m_content_height{};
    int m_view_height{};
    int m_selected_group{ -1 };
    int m_selection_anchor{ -1 };
    std::unordered_set<int> m_selected_groups;
    bool m_pending_collapse_click{};
    bool m_pending_collapse_drawer{};
    int m_pending_collapse_index{ -1 };
    bool m_restore_state_pending{};
    bool m_setting_search_text{};
    bool m_keep_scroll_on_search_result{};
    bool m_browse_library{};
    bool m_drag_candidate{};
    bool m_drag_in_drawer{};
    int m_drag_group_index{ -1 };
    POINT m_drag_start{};
    bool m_drawer_open{};
    int m_drawer_parent_index{ -1 };
    std::string m_drawer_parent_key;
    std::string m_drawer_parent_title;
    std::string m_drawer_layer_name;
    size_t m_drawer_layer_index{};
    int m_drawer_artwork{ 1 };
    std::vector<library_group> m_drawer_groups;
    std::unordered_map<int, fb2k::imageRef> m_drawer_art;
    std::unordered_map<int, fb2k::objRef> m_drawer_art_loaders;
    std::unordered_set<int> m_drawer_art_pending;
    std::unordered_set<int> m_drawer_art_missing;
    std::deque<int> m_drawer_art_lru;
    uint64_t m_drawer_art_generation{};
    std::shared_ptr<std::atomic<uint64_t>> m_drawer_art_gen_atomic{ std::make_shared<std::atomic<uint64_t>>(0) };
    int m_drawer_selected{ -1 };
    int m_drawer_selection_anchor{ -1 };
    std::unordered_set<int> m_drawer_selected_set;
    int m_drawer_section_index{ -1 };
    int m_drawer_after_row{ -1 };
    int m_drawer_y{};
    int m_drawer_height{};
    RECT m_drawer_close_hit{};
    panel_preferences m_settings{};
    int m_current_preset{};
    int m_current_artwork{ 1 };
    int m_current_display_mode{ 0 };
    std::string m_current_preset_name;
    std::string m_current_layer_name;
};

uie::window_factory<esplaylist_columns_panel> g_columns_ui_factory;
}
