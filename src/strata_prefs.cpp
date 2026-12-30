#include "strata_common.h"

namespace strata {

class grouping_preferences_instance : public CWindowImpl<grouping_preferences_instance>, public preferences_page_instance {
public:
    explicit grouping_preferences_instance(preferences_page_callback::ptr callback)
        : m_callback(std::move(callback)), m_presets(get_grouping_presets()), m_original(encode_presets(m_presets)),
          m_behaviour(g_behaviour_preferences.get()), m_original_behaviour(m_behaviour),
          m_advanced(g_advanced_preferences.get()), m_original_advanced(m_advanced) {
        m_selected = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(m_presets.size()) - 1);
    }

    DECLARE_WND_CLASS_EX(L"StrataPreferences", CS_DBLCLKS, COLOR_WINDOW)

    fb2k::hwnd_t get_wnd() override { return m_hWnd; }
    t_uint32 get_state() override {
        t_uint32 state = preferences_state::resettable | preferences_state::dark_mode_supported;
        if (encode_presets(m_presets) != m_original || !(m_behaviour == m_original_behaviour) || !(m_advanced == m_original_advanced)) state |= preferences_state::changed;
        return state;
    }
    void apply() override {
        save_current();
        read_behaviour();
        read_advanced();
        if (m_presets.empty()) m_presets = default_grouping_presets();
        set_grouping_presets(m_presets);
        g_behaviour_preferences.set(m_behaviour);
        m_original_behaviour = m_behaviour;
        g_advanced_preferences.set(m_advanced);
        m_original_advanced = m_advanced;
        const int clamped_active = std::clamp(static_cast<int>(g_active_grouping_preset.get()), 0, static_cast<int>(m_presets.size()) - 1);
        g_active_grouping_preset = clamped_active;
        m_original = encode_presets(m_presets);
        for (const auto wnd : g_open_panels) ::PostMessageW(wnd, grouping_config_changed_message, 0, 0);
        notify_changed();
    }
    void reset() override {
        m_presets = default_grouping_presets();
        m_behaviour = behaviour_preferences{};
        m_advanced = advanced_preferences{};
        m_selected = 0;
        m_selected_layer = 0;
        refresh_lists();
        load_current();
        load_behaviour();
        load_advanced();
        notify_changed();
    }

    BEGIN_MSG_MAP(grouping_preferences_instance)
        MESSAGE_HANDLER(WM_CREATE, on_create)
        MESSAGE_HANDLER(WM_COMMAND, on_command)
        MESSAGE_HANDLER(WM_NOTIFY, on_notify)
        MESSAGE_HANDLER(WM_SIZE, on_size)
        MESSAGE_HANDLER(WM_ERASEBKGND, on_erase_background)
    END_MSG_MAP()

private:
    enum {
        id_tab = 99,
        id_preset_combo = 100, id_grouping = 102, id_title = 103, id_side = 104,
        id_group_list = 105, id_group_name = 106, id_artwork = 107, id_display_mode = 108, id_rep_sort = 109,
        id_new_preset = 201, id_delete_preset = 202,
        id_new_group = 203, id_delete_group = 204, id_up = 205, id_down = 206, id_rename_preset = 207,
        id_lib_single = 301, id_lib_double = 302, id_lib_middle = 303, id_lib_mid_toggle = 304,
        id_pl_single = 305, id_pl_double = 306, id_pl_middle = 307, id_pl_mid_toggle = 308,
        id_adv_threads = 401, id_adv_lru = 402, id_adv_disk_mb = 403, id_adv_clear_cache = 404
    };

    HWND control(const wchar_t* type, const wchar_t* text, DWORD style, int id) {
        const DWORD ex_style = _wcsicmp(type, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0;
        HWND result = CreateWindowExW(ex_style, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, m_hWnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), core_api::get_my_instance(), nullptr);
        if (result) SendMessageW(result, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return result;
    }
    HWND create_action_combo(int id) {
        HWND combo = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, id);
        for (const wchar_t* label : {
            L"None",
            L"Select group",
            L"Open group",
            L"Send to Active Playlist (Replace)",
            L"Add to Active Playlist",
            L"Add to Playback Queue"
        }) {
            ::SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        return combo;
    }
    LRESULT on_create(UINT, WPARAM, LPARAM, BOOL&) {
        m_tab = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP,
            8, 6, 400, 26, m_hWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id_tab)), core_api::get_my_instance(), nullptr);
        if (m_tab) {
            ::SendMessageW(m_tab, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            TCITEMW item{};
            item.mask = TCIF_TEXT;
            item.pszText = const_cast<LPWSTR>(L"Grouping");
            ::SendMessageW(m_tab, TCM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
            item.pszText = const_cast<LPWSTR>(L"Behaviour");
            ::SendMessageW(m_tab, TCM_INSERTITEMW, 1, reinterpret_cast<LPARAM>(&item));
            item.pszText = const_cast<LPWSTR>(L"Advanced");
            ::SendMessageW(m_tab, TCM_INSERTITEMW, 2, reinterpret_cast<LPARAM>(&item));
        }

        // Grouping tab controls
        m_preset_combo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL,
            12, 38, 260, 220, m_hWnd, reinterpret_cast<HMENU>(id_preset_combo), core_api::get_my_instance(), nullptr);
        m_group_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | LBS_NOTIFY | WS_VSCROLL,
            12, 116, 200, 250, m_hWnd, reinterpret_cast<HMENU>(id_group_list), core_api::get_my_instance(), nullptr);
        if (m_group_list) ::SendMessageW(m_group_list, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        if (m_preset_combo) ::SendMessageW(m_preset_combo, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        m_grouping = control(L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP, id_grouping);
        m_title = control(L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP, id_title);
        m_side = control(L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP, id_side);
        m_group_name = control(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, id_group_name);
        m_artwork = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, id_artwork);
        for (const wchar_t* type : { L"None", L"Front", L"Back", L"Artist", L"Disc" })
            ::SendMessageW(m_artwork, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(type));
        m_display_mode = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, id_display_mode);
        for (const wchar_t* mode : { L"Focused group only", L"All groups with headers", L"Drawer (expand under tile)" })
            ::SendMessageW(m_display_mode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(mode));
        m_rep_sort = control(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, id_rep_sort);
        m_labels[0] = control(L"STATIC", L"Group name", SS_LEFT, 0);
        m_labels[1] = control(L"STATIC", L"Grouping expression", SS_LEFT, 0);
        m_labels[2] = control(L"STATIC", L"Title expression", SS_LEFT, 0);
        m_labels[3] = control(L"STATIC", L"Side info expression", SS_LEFT, 0);
        m_labels[4] = control(L"STATIC", L"Artwork", SS_LEFT, 0);
        m_labels[5] = control(L"STATIC", L"Display mode (when entered)", SS_LEFT, 0);
        m_labels[6] = control(L"STATIC", L"Representative sort (lowest wins, optional)", SS_LEFT, 0);
        m_new_preset = control(L"BUTTON", L"New Preset", BS_PUSHBUTTON | WS_TABSTOP, id_new_preset);
        m_rename_preset = control(L"BUTTON", L"Rename", BS_PUSHBUTTON | WS_TABSTOP, id_rename_preset);
        m_delete_preset = control(L"BUTTON", L"Delete Preset", BS_PUSHBUTTON | WS_TABSTOP, id_delete_preset);
        m_new_group = control(L"BUTTON", L"New Group", BS_PUSHBUTTON | WS_TABSTOP, id_new_group);
        m_delete_group = control(L"BUTTON", L"Delete Group", BS_PUSHBUTTON | WS_TABSTOP, id_delete_group);
        m_up = control(L"BUTTON", L"Up", BS_PUSHBUTTON | WS_TABSTOP, id_up);
        m_down = control(L"BUTTON", L"Down", BS_PUSHBUTTON | WS_TABSTOP, id_down);

        // Behaviour tab controls
        m_beh_groups[0] = control(L"BUTTON", L"Browse library action", BS_GROUPBOX, 0);
        m_beh_labels[0] = control(L"STATIC", L"Single click:", SS_LEFT, 0);
        m_lib_single = create_action_combo(id_lib_single);
        m_beh_labels[1] = control(L"STATIC", L"Double click:", SS_LEFT, 0);
        m_lib_double = create_action_combo(id_lib_double);
        m_beh_labels[2] = control(L"STATIC", L"Middle button:", SS_LEFT, 0);
        m_lib_middle = create_action_combo(id_lib_middle);
        m_lib_mid_toggle = control(L"BUTTON", L"Open group with middle button click instead of double click", BS_AUTOCHECKBOX | WS_TABSTOP, id_lib_mid_toggle);

        m_beh_groups[1] = control(L"BUTTON", L"Browse playlist action", BS_GROUPBOX, 0);
        m_beh_labels[3] = control(L"STATIC", L"Single click:", SS_LEFT, 0);
        m_pl_single = create_action_combo(id_pl_single);
        m_beh_labels[4] = control(L"STATIC", L"Double click:", SS_LEFT, 0);
        m_pl_double = create_action_combo(id_pl_double);
        m_beh_labels[5] = control(L"STATIC", L"Middle button:", SS_LEFT, 0);
        m_pl_middle = create_action_combo(id_pl_middle);
        m_pl_mid_toggle = control(L"BUTTON", L"Open group with middle button click instead of double click", BS_AUTOCHECKBOX | WS_TABSTOP, id_pl_mid_toggle);

        // Advanced tab controls
        m_adv_group = control(L"BUTTON", L"Artwork & Cache Performance", BS_GROUPBOX, 0);
        m_adv_labels[0] = control(L"STATIC", L"Artwork worker threads (1-32, restart to apply):", SS_LEFT, 0);
        m_adv_threads = control(L"EDIT", L"", ES_AUTOHSCROLL | ES_NUMBER | WS_TABSTOP, id_adv_threads);
        m_adv_labels[1] = control(L"STATIC", L"In-memory thumbnail cache limit (50-2000 tiles):", SS_LEFT, 0);
        m_adv_lru = control(L"EDIT", L"", ES_AUTOHSCROLL | ES_NUMBER | WS_TABSTOP, id_adv_lru);
        m_adv_labels[2] = control(L"STATIC", L"Max disk cache size in MB (0 = unlimited, trimmed on exit):", SS_LEFT, 0);
        m_adv_disk_mb = control(L"EDIT", L"", ES_AUTOHSCROLL | ES_NUMBER | WS_TABSTOP, id_adv_disk_mb);
        m_adv_clear_btn = control(L"BUTTON", L"Clear Disk Cache Now", BS_PUSHBUTTON | WS_TABSTOP, id_adv_clear_cache);

        m_dark.AddDialog(m_hWnd, m_dark.Param().GetSysColor(COLOR_WINDOW));
        m_dark.AddControls(m_hWnd);
        refresh_lists();
        load_current();
        load_behaviour();
        load_advanced();
        update_tab_visibility();
        layout();
        return 0;
    }
    LRESULT on_notify(UINT, WPARAM, LPARAM lp, BOOL& handled) {
        const auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr && hdr->idFrom == id_tab && hdr->code == TCN_SELCHANGE) {
            m_active_tab = static_cast<int>(::SendMessageW(m_tab, TCM_GETCURSEL, 0, 0));
            update_tab_visibility();
            layout();
            return 0;
        }
        handled = FALSE;
        return 0;
    }
    LRESULT on_size(UINT, WPARAM, LPARAM, BOOL&) { layout(); return 0; }
    LRESULT on_erase_background(UINT, WPARAM wp, LPARAM, BOOL&) {
        RECT rc{}; ::GetClientRect(m_hWnd, &rc);
        const COLORREF background = m_dark.Param().GetSysColor(COLOR_WINDOW);
        HBRUSH brush = ::CreateSolidBrush(background);
        ::FillRect(reinterpret_cast<HDC>(wp), &rc, brush);
        ::DeleteObject(brush);
        return 1;
    }
    LRESULT on_command(UINT, WPARAM wp, LPARAM, BOOL& handled) {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if ((id == id_lib_single || id == id_lib_double || id == id_lib_middle
            || id == id_pl_single || id == id_pl_double || id == id_pl_middle) && code == CBN_SELCHANGE) {
            if (!m_loading) { read_behaviour(); notify_changed(); }
            return 0;
        }
        if ((id == id_adv_threads || id == id_adv_lru || id == id_adv_disk_mb) && code == EN_CHANGE) {
            if (!m_loading) { read_advanced(); notify_changed(); }
            return 0;
        }
        if (id == id_adv_clear_cache && code == BN_CLICKED) {
            clear_strata_cache();
            for (const auto wnd : g_open_panels) ::PostMessageW(wnd, grouping_config_changed_message, 0, 0);
            ::MessageBoxW(m_hWnd, L"Strata disk thumbnail cache cleared.", L"Strata", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if ((id == id_lib_mid_toggle || id == id_pl_mid_toggle) && code == BN_CLICKED) {
            if (!m_loading) { read_behaviour(); notify_changed(); }
            return 0;
        }
        if (id == id_preset_combo && code == CBN_SELCHANGE) {
            const int next = static_cast<int>(::SendMessageW(m_preset_combo, CB_GETCURSEL, 0, 0));
            read_current(false);
            m_selected = next;
            m_selected_layer = 0;
            load_current();
            notify_changed();
            return 0;
        }
        if (id == id_preset_combo && code == CBN_EDITCHANGE) {
            if (!m_loading) { read_current(); notify_changed(); }
            return 0;
        }
        if (id == id_group_list && code == LBN_SELCHANGE) {
            const int next = static_cast<int>(::SendMessageW(m_group_list, LB_GETCURSEL, 0, 0));
            save_current();
            m_selected_layer = next;
            load_current();
            notify_changed();
            return 0;
        }
        if ((id == id_artwork || id == id_display_mode) && code == CBN_SELCHANGE) {
            if (m_loading) return 0;
            read_current(); notify_changed(); return 0;
        }
        if ((id == id_group_name || id == id_grouping || id == id_title || id == id_side || id == id_rep_sort) && code == EN_CHANGE) {
            if (m_loading) return 0;
            read_current();
            if (id == id_group_name) refresh_group_list();
            notify_changed(); return 0;
        }
        if (code != BN_CLICKED) { handled = FALSE; return 0; }
        save_current();
        if (id == id_new_preset) {
            std::string name = "New Preset";
            for (int serial = 2; std::any_of(m_presets.begin(), m_presets.end(), [&name](const auto& p) { return p.name == name; }); ++serial)
                name = "New Preset " + std::to_string(serial);
            m_presets.push_back({ name, { { "New Group", "%album%", "$if2(%album%,%title%)", "$if2(%album artist%,%artist%)  -  %date%  -  %totaltracks% tracks" } } });
            m_selected = static_cast<int>(m_presets.size()) - 1;
            m_selected_layer = 0;
        } else if (id == id_rename_preset) {
            refresh_lists(); load_current();
            ::SetFocus(m_preset_combo);
            ::SendMessageW(m_preset_combo, CB_SETEDITSEL, 0, MAKELPARAM(0, -1));
            notify_changed();
            return 0;
        } else if (id == id_delete_preset && m_presets.size() > 1) {
            const int deleted = m_selected;
            int active = static_cast<int>(g_active_grouping_preset.get());
            m_presets.erase(m_presets.begin() + deleted);
            m_selected = std::min(deleted, static_cast<int>(m_presets.size()) - 1);
            m_selected_layer = 0;
            if (active == deleted || active >= static_cast<int>(m_presets.size())) active = m_selected;
            else if (active > deleted) --active;
            g_active_grouping_preset = active;
        } else if (id == id_new_group) {
            auto& layers = m_presets[m_selected].layers;
            std::string name = "New Group";
            for (int serial = 2; std::any_of(layers.begin(), layers.end(), [&name](const auto& layer) { return layer.name == name; }); ++serial)
                name = "New Group " + std::to_string(serial);
            layers.push_back({ name, "%album%", "$if2(%album%,%title%)", "$if2(%album artist%,%artist%)  -  %date%  -  %totaltracks% tracks" });
            m_selected_layer = static_cast<int>(layers.size()) - 1;
        } else if (id == id_delete_group && m_presets[m_selected].layers.size() > 1) {
            auto& layers = m_presets[m_selected].layers;
            layers.erase(layers.begin() + m_selected_layer);
            m_selected_layer = std::min(m_selected_layer, static_cast<int>(layers.size()) - 1);
        } else if (id == id_up && m_selected_layer > 0) {
            auto& layers = m_presets[m_selected].layers;
            std::swap(layers[m_selected_layer], layers[m_selected_layer - 1]); --m_selected_layer;
        } else if (id == id_down && m_selected_layer + 1 < static_cast<int>(m_presets[m_selected].layers.size())) {
            auto& layers = m_presets[m_selected].layers;
            std::swap(layers[m_selected_layer], layers[m_selected_layer + 1]); ++m_selected_layer;
        } else { handled = FALSE; return 0; }
        refresh_lists(); load_current(); notify_changed(); return 0;
    }
    void update_tab_visibility() {
        const int show_grp = m_active_tab == 0 ? SW_SHOW : SW_HIDE;
        const int show_beh = m_active_tab == 1 ? SW_SHOW : SW_HIDE;
        const int show_adv = m_active_tab == 2 ? SW_SHOW : SW_HIDE;
        for (HWND w : { m_preset_combo, m_group_list, m_group_name, m_grouping, m_title, m_side, m_artwork, m_display_mode, m_rep_sort,
            m_new_preset, m_rename_preset, m_delete_preset, m_new_group, m_delete_group, m_up, m_down }) {
            if (w) ::ShowWindow(w, show_grp);
        }
        for (HWND w : m_labels) if (w) ::ShowWindow(w, show_grp);
        for (HWND w : m_beh_groups) if (w) ::ShowWindow(w, show_beh);
        for (HWND w : m_beh_labels) if (w) ::ShowWindow(w, show_beh);
        for (HWND w : { m_lib_single, m_lib_double, m_lib_middle, m_lib_mid_toggle,
            m_pl_single, m_pl_double, m_pl_middle, m_pl_mid_toggle }) {
            if (w) ::ShowWindow(w, show_beh);
        }
        if (m_adv_group) ::ShowWindow(m_adv_group, show_adv);
        for (HWND w : m_adv_labels) if (w) ::ShowWindow(w, show_adv);
        for (HWND w : { m_adv_threads, m_adv_lru, m_adv_disk_mb, m_adv_clear_btn }) {
            if (w) ::ShowWindow(w, show_adv);
        }
    }
    void load_advanced() {
        m_loading = true;
        if (m_adv_threads) ::SetWindowTextW(m_adv_threads, std::to_wstring(m_advanced.worker_threads).c_str());
        if (m_adv_lru) ::SetWindowTextW(m_adv_lru, std::to_wstring(m_advanced.lru_limit).c_str());
        if (m_adv_disk_mb) ::SetWindowTextW(m_adv_disk_mb, std::to_wstring(m_advanced.max_disk_cache_mb).c_str());
        m_loading = false;
    }
    void read_advanced() {
        auto read_int = [](HWND edit, int32_t fallback, int32_t lo, int32_t hi) -> int32_t {
            if (!edit) return fallback;
            wchar_t buf[32]{};
            ::GetWindowTextW(edit, buf, 31);
            if (!buf[0]) return fallback;
            try { return static_cast<int32_t>(std::clamp(std::stoi(buf), static_cast<int>(lo), static_cast<int>(hi))); }
            catch (...) { return fallback; }
        };
        m_advanced.worker_threads = read_int(m_adv_threads, m_advanced.worker_threads, 1, 32);
        m_advanced.lru_limit = read_int(m_adv_lru, m_advanced.lru_limit, 50, 2000);
        m_advanced.max_disk_cache_mb = read_int(m_adv_disk_mb, m_advanced.max_disk_cache_mb, 0, 4096);
    }
    void load_behaviour() {
        m_loading = true;
        auto set_cb = [](HWND combo, int32_t value) {
            if (combo) ::SendMessageW(combo, CB_SETCURSEL, std::clamp(static_cast<int>(value), 0, 5), 0);
        };
        set_cb(m_lib_single, m_behaviour.lib_single_click);
        set_cb(m_lib_double, m_behaviour.lib_double_click);
        set_cb(m_lib_middle, m_behaviour.lib_middle_click);
        if (m_lib_mid_toggle) ::SendMessageW(m_lib_mid_toggle, BM_SETCHECK, m_behaviour.lib_middle_toggles_group ? BST_CHECKED : BST_UNCHECKED, 0);
        set_cb(m_pl_single, m_behaviour.pl_single_click);
        set_cb(m_pl_double, m_behaviour.pl_double_click);
        set_cb(m_pl_middle, m_behaviour.pl_middle_click);
        if (m_pl_mid_toggle) ::SendMessageW(m_pl_mid_toggle, BM_SETCHECK, m_behaviour.pl_middle_toggles_group ? BST_CHECKED : BST_UNCHECKED, 0);
        m_loading = false;
    }
    void read_behaviour() {
        auto get_cb = [](HWND combo, int32_t fallback) {
            if (!combo) return fallback;
            const int sel = static_cast<int>(::SendMessageW(combo, CB_GETCURSEL, 0, 0));
            return sel >= 0 ? static_cast<int32_t>(std::clamp(sel, 0, 5)) : fallback;
        };
        m_behaviour.lib_single_click = get_cb(m_lib_single, m_behaviour.lib_single_click);
        m_behaviour.lib_double_click = get_cb(m_lib_double, m_behaviour.lib_double_click);
        m_behaviour.lib_middle_click = get_cb(m_lib_middle, m_behaviour.lib_middle_click);
        if (m_lib_mid_toggle) m_behaviour.lib_middle_toggles_group = ::SendMessageW(m_lib_mid_toggle, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
        m_behaviour.pl_single_click = get_cb(m_pl_single, m_behaviour.pl_single_click);
        m_behaviour.pl_double_click = get_cb(m_pl_double, m_behaviour.pl_double_click);
        m_behaviour.pl_middle_click = get_cb(m_pl_middle, m_behaviour.pl_middle_click);
        if (m_pl_mid_toggle) m_behaviour.pl_middle_toggles_group = ::SendMessageW(m_pl_mid_toggle, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
    }
    void layout() {
        RECT rc{}; GetClientRect(&rc);
        const int tab_top = 6;
        const int tab_h = 26;
        if (m_tab) ::MoveWindow(m_tab, 8, tab_top, std::max(200, static_cast<int>(rc.right) - 16), tab_h, TRUE);
        const int page_top = tab_top + tab_h + 10;

        const int width = std::max(600, static_cast<int>(rc.right) - 24);
        const int combo_width = std::max(180, width - 390);
        const int group_width = std::min(220, std::max(170, width / 4));
        const int right = 12 + group_width + 18;
        const int edit_width = std::max(220, static_cast<int>(rc.right) - right - 12);
        const int body_top = page_top + 72;
        const int body_height = std::max(240, static_cast<int>(rc.bottom) - body_top - 16);
        ::MoveWindow(m_preset_combo, 12, page_top + 2, combo_width, 240, TRUE);
        ::MoveWindow(m_new_preset, 24 + combo_width, page_top, 100, 30, TRUE);
        ::MoveWindow(m_rename_preset, 130 + combo_width, page_top, 88, 30, TRUE);
        ::MoveWindow(m_delete_preset, 224 + combo_width, page_top, 112, 30, TRUE);
        ::MoveWindow(m_new_group, 12, page_top + 37, 105, 30, TRUE);
        ::MoveWindow(m_delete_group, 123, page_top + 37, 105, 30, TRUE);
        ::MoveWindow(m_up, 234, page_top + 37, 78, 30, TRUE);
        ::MoveWindow(m_down, 318, page_top + 37, 78, 30, TRUE);
        ::MoveWindow(m_group_list, 12, body_top, group_width, body_height, TRUE);

        const int label_h = 18;
        int y = body_top;
        ::MoveWindow(m_labels[0], right, y, edit_width, label_h, TRUE);
        ::MoveWindow(m_group_name, right, y + label_h, edit_width, 28, TRUE);
        y += 52;
        const int grouping_h = std::max(58, body_height / 7);
        ::MoveWindow(m_labels[1], right, y, edit_width, label_h, TRUE);
        ::MoveWindow(m_grouping, right, y + label_h, edit_width, grouping_h, TRUE);
        y += label_h + grouping_h + 8;
        const int title_h = std::max(58, body_height / 7);
        ::MoveWindow(m_labels[2], right, y, edit_width, label_h, TRUE);
        ::MoveWindow(m_title, right, y + label_h, edit_width, title_h, TRUE);
        y += label_h + title_h + 8;
        const int rep_h = 26;
        const int rep_top = body_top + body_height - rep_h - label_h;
        const int artwork_h = 26;
        const int artwork_top = rep_top - artwork_h - label_h - 8;
        const int side_h = std::max(56, artwork_top - y - label_h - 8);
        ::MoveWindow(m_labels[3], right, y, edit_width, label_h, TRUE);
        ::MoveWindow(m_side, right, y + label_h, edit_width, side_h, TRUE);
        const int half_w = std::max(100, (edit_width - 12) / 2);
        ::MoveWindow(m_labels[4], right, artwork_top, half_w, label_h, TRUE);
        ::MoveWindow(m_artwork, right, artwork_top + label_h, half_w, artwork_h + 100, TRUE);
        ::MoveWindow(m_labels[5], right + half_w + 12, artwork_top, half_w, label_h, TRUE);
        ::MoveWindow(m_display_mode, right + half_w + 12, artwork_top + label_h, half_w, artwork_h + 100, TRUE);
        ::MoveWindow(m_labels[6], right, rep_top, edit_width, label_h, TRUE);
        ::MoveWindow(m_rep_sort, right, rep_top + label_h, edit_width, rep_h, TRUE);

        // Behaviour tab layout
        const int bx = 16;
        const int bw = std::max(380, static_cast<int>(rc.right) - 32);
        const int combo_x = bx + 130;
        const int combo_w = std::min(320, std::max(200, bw - 154));
        int by = page_top + 6;
        ::MoveWindow(m_beh_groups[0], bx, by, bw, 158, TRUE);
        ::MoveWindow(m_beh_labels[0], bx + 16, by + 28, 108, 22, TRUE);
        ::MoveWindow(m_lib_single, combo_x, by + 24, combo_w, 200, TRUE);
        ::MoveWindow(m_beh_labels[1], bx + 16, by + 60, 108, 22, TRUE);
        ::MoveWindow(m_lib_double, combo_x, by + 56, combo_w, 200, TRUE);
        ::MoveWindow(m_beh_labels[2], bx + 16, by + 92, 108, 22, TRUE);
        ::MoveWindow(m_lib_middle, combo_x, by + 88, combo_w, 200, TRUE);
        ::MoveWindow(m_lib_mid_toggle, bx + 16, by + 122, bw - 32, 24, TRUE);

        by += 174;
        ::MoveWindow(m_beh_groups[1], bx, by, bw, 158, TRUE);
        ::MoveWindow(m_beh_labels[3], bx + 16, by + 28, 108, 22, TRUE);
        ::MoveWindow(m_pl_single, combo_x, by + 24, combo_w, 200, TRUE);
        ::MoveWindow(m_beh_labels[4], bx + 16, by + 60, 108, 22, TRUE);
        ::MoveWindow(m_pl_double, combo_x, by + 56, combo_w, 200, TRUE);
        ::MoveWindow(m_beh_labels[5], bx + 16, by + 92, 108, 22, TRUE);
        ::MoveWindow(m_pl_middle, combo_x, by + 88, combo_w, 200, TRUE);
        ::MoveWindow(m_pl_mid_toggle, bx + 16, by + 122, bw - 32, 24, TRUE);

        // Advanced tab layout (right-align numeric boxes so full label text is always visible).
        const int input_w = 88;
        const int input_x = bx + bw - 16 - input_w;
        const int label_w = std::max(180, input_x - (bx + 16) - 12);
        int ay = page_top + 6;
        ::MoveWindow(m_adv_group, bx, ay, bw, 190, TRUE);
        ::MoveWindow(m_adv_labels[0], bx + 16, ay + 30, label_w, 22, TRUE);
        ::MoveWindow(m_adv_threads, input_x, ay + 26, input_w, 24, TRUE);
        ::MoveWindow(m_adv_labels[1], bx + 16, ay + 66, label_w, 22, TRUE);
        ::MoveWindow(m_adv_lru, input_x, ay + 62, input_w, 24, TRUE);
        ::MoveWindow(m_adv_labels[2], bx + 16, ay + 102, label_w, 22, TRUE);
        ::MoveWindow(m_adv_disk_mb, input_x, ay + 98, input_w, 24, TRUE);
        ::MoveWindow(m_adv_clear_btn, bx + 16, ay + 140, 180, 30, TRUE);
    }
    void refresh_lists() {
        if (!m_preset_combo || !m_group_list) return;
        ::SendMessageW(m_preset_combo, CB_RESETCONTENT, 0, 0);
        for (const auto& preset : m_presets) ::SendMessageW(m_preset_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(preset.name.c_str()).c_str()));
        if (!m_presets.empty()) {
            m_selected = std::clamp(m_selected, 0, static_cast<int>(m_presets.size()) - 1);
            ::SendMessageW(m_preset_combo, CB_SETCURSEL, m_selected, 0);
        }
        refresh_group_list();
    }
    void refresh_group_list() {
        if (!m_group_list) return;
        ::SendMessageW(m_group_list, LB_RESETCONTENT, 0, 0);
        if (!m_presets.empty()) {
            const auto& layers = m_presets[m_selected].layers;
            for (const auto& layer : layers) ::SendMessageW(m_group_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(layer.name.c_str()).c_str()));
            if (!layers.empty()) {
                m_selected_layer = std::clamp(m_selected_layer, 0, static_cast<int>(layers.size()) - 1);
                ::SendMessageW(m_group_list, LB_SETCURSEL, m_selected_layer, 0);
            }
        }
    }
    void save_current() {
        read_current();
        refresh_lists();
    }
    void read_current(bool read_preset_name = true) {
        if (m_presets.empty() || m_selected < 0 || m_selected >= static_cast<int>(m_presets.size()) || !m_preset_combo) return;
        auto read = [this](HWND edit) {
            const int len = ::GetWindowTextLengthW(edit); std::wstring text(static_cast<size_t>(len + 1), L'\0');
            ::GetWindowTextW(edit, text.data(), len + 1); text.resize(static_cast<size_t>(len));
            if (text.empty()) return std::string{};
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
            std::string result(static_cast<size_t>(bytes), '\0'); WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, result.data(), bytes, nullptr, nullptr); result.resize(static_cast<size_t>(bytes - 1)); return result;
        };
        auto& preset = m_presets[m_selected];
        if (read_preset_name) {
            const int len = ::GetWindowTextLengthW(m_preset_combo);
            std::wstring text(static_cast<size_t>(len + 1), L'\0');
            ::GetWindowTextW(m_preset_combo, text.data(), len + 1); text.resize(static_cast<size_t>(len));
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
            std::string name(static_cast<size_t>(bytes), '\0');
            WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, name.data(), bytes, nullptr, nullptr); name.resize(static_cast<size_t>(bytes - 1));
            preset.name = name.empty() ? "Preset" : name;
        }
        if (preset.layers.empty()) preset.layers.push_back({ "New Group", "%album%", "$if2(%album%,%title%)", "" });
        auto& layer = preset.layers[std::clamp(m_selected_layer, 0, static_cast<int>(preset.layers.size()) - 1)];
        layer.name = read(m_group_name);
        if (layer.name.empty()) layer.name = "Group";
        layer.grouping = read(m_grouping); layer.title = read(m_title); layer.side = read(m_side);
        layer.rep_sort = read(m_rep_sort);
        layer.artwork = std::clamp(static_cast<int>(::SendMessageW(m_artwork, CB_GETCURSEL, 0, 0)), 0, 4);
        layer.display_mode = std::clamp(static_cast<int>(::SendMessageW(m_display_mode, CB_GETCURSEL, 0, 0)), 0, 2);
    }
    void load_current() {
        if (!m_preset_combo || m_presets.empty()) return;
        m_selected = std::clamp(m_selected, 0, static_cast<int>(m_presets.size()) - 1);
        const auto& preset = m_presets[m_selected];
        auto write = [](HWND edit, const std::string& value) { const auto text = widen(value.c_str()); ::SetWindowTextW(edit, text.c_str()); };
        m_loading = true;
        const auto preset_name = widen(preset.name.c_str());
        ::SetWindowTextW(m_preset_combo, preset_name.c_str());
        if (!preset.layers.empty()) {
            m_selected_layer = std::clamp(m_selected_layer, 0, static_cast<int>(preset.layers.size()) - 1);
            const auto& layer = preset.layers[m_selected_layer];
            write(m_group_name, layer.name); write(m_grouping, layer.grouping); write(m_title, layer.title); write(m_side, layer.side);
            write(m_rep_sort, layer.rep_sort);
            ::SendMessageW(m_artwork, CB_SETCURSEL, std::clamp(layer.artwork, 0, 4), 0);
            ::SendMessageW(m_display_mode, CB_SETCURSEL, std::clamp(layer.display_mode, 0, 2), 0);
        }
        ::SendMessageW(m_preset_combo, CB_SETCURSEL, m_selected, 0);
        ::SendMessageW(m_group_list, LB_SETCURSEL, m_selected_layer, 0);
        m_loading = false;
    }
    void notify_changed() { if (m_callback.is_valid()) m_callback->on_state_changed(); }

    preferences_page_callback::ptr m_callback;
    std::vector<grouping_preset> m_presets;
    std::string m_original;
    behaviour_preferences m_behaviour{};
    behaviour_preferences m_original_behaviour{};
    advanced_preferences m_advanced{};
    advanced_preferences m_original_advanced{};
    int m_selected{};
    int m_selected_layer{};
    int m_active_tab{};
    bool m_loading{};
    HWND m_tab{};
    HWND m_preset_combo{}, m_group_list{}, m_group_name{}, m_grouping{}, m_title{}, m_side{}, m_artwork{}, m_display_mode{}, m_rep_sort{};
    HWND m_new_preset{}, m_rename_preset{}, m_delete_preset{}, m_new_group{}, m_delete_group{}, m_up{}, m_down{};
    HWND m_labels[7]{};
    HWND m_beh_groups[2]{};
    HWND m_beh_labels[6]{};
    HWND m_lib_single{}, m_lib_double{}, m_lib_middle{}, m_lib_mid_toggle{};
    HWND m_pl_single{}, m_pl_double{}, m_pl_middle{}, m_pl_mid_toggle{};
    HWND m_adv_group{}, m_adv_labels[3]{}, m_adv_threads{}, m_adv_lru{}, m_adv_disk_mb{}, m_adv_clear_btn{};
    fb2k::CDarkModeHooks m_dark;
};

class grouping_preferences_page : public preferences_page_impl<grouping_preferences_instance> {
public:
    const char* get_name() override { return "Strata"; }
    GUID get_guid() override { return guid_grouping_preferences_page; }
    GUID get_parent_guid() override { return preferences_page::guid_tools; }
};

preferences_page_factory_t<grouping_preferences_page> g_grouping_preferences_factory;


} // namespace strata
