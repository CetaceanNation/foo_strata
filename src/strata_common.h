#pragma once
#include "stdafx.h"
#include "ui_extension.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <gdiplus.h>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace strata {

extern const GUID guid_esplaylist_panel;
extern const GUID guid_behaviour_preferences;
extern const GUID guid_panel_preferences;
extern const GUID guid_grouping_presets;
extern const GUID guid_active_grouping_preset;
extern const GUID guid_grouping_preferences_page;
extern const GUID guid_saved_scroll;
extern const GUID guid_saved_search;
extern const GUID guid_saved_nav_state;
extern const GUID guid_tile_scale;
extern const GUID guid_rep_overrides;
extern const GUID guid_advanced_preferences;

constexpr UINT_PTR search_timer = 1;
constexpr UINT search_delay_ms = 250;
constexpr UINT artwork_timer = 2;
constexpr UINT artwork_delay_ms = 25;
constexpr size_t max_parallel_artwork = 6;
constexpr size_t main_art_lru_limit = 250;
constexpr size_t drawer_art_lru_limit = 100;
constexpr UINT library_retry_timer = 3;
constexpr UINT scroll_save_timer = 4;
constexpr UINT library_update_timer = 5;
constexpr UINT scroll_save_delay_ms = 650;
constexpr UINT library_update_delay_ms = 350;
constexpr UINT playlist_send_base = 100;
constexpr UINT playlist_add_base = 1000;
constexpr UINT native_context_base = 10000;
constexpr int base_tile_width = 390;
constexpr int base_tile_height = 200;
constexpr int base_tile_gap = 12;
constexpr int base_tile_pad = 10;
constexpr int min_tile_scale = 60;
constexpr int max_tile_scale = 220;
constexpr int tile_scale_step = 10;
constexpr UINT search_result_message = WM_APP + 71;
constexpr UINT artwork_result_message = WM_APP + 72;
constexpr UINT grouping_config_changed_message = WM_APP + 73;
constexpr UINT library_changed_message = WM_APP + 74;
constexpr UINT rebuild_result_message = WM_APP + 75;
constexpr int preferences_command = 4;

extern std::vector<HWND> g_open_panels;

struct panel_preferences {
    int32_t version{ 2 };
    int32_t source_mode{ 1 }; // 0 = active playlist, 1 = library
    int32_t columns{ 0 }; // 0 = automatic
    int32_t single_click{ 0 }; // 0 = select, 1 = send to active playlist
    int32_t double_click{ 0 }; // 0 = replace active playlist, 1 = append, 2 = select, 3 = no action
};

struct grouping_layer {
    std::string name;
    std::string grouping;
    std::string title;
    std::string side;
    int artwork{ 1 }; // none, front, back, artist, disc
    int display_mode{ 0 }; // 0 = focused group only, 1 = all groups with headers, 2 = drawer
    std::string rep_sort; // optional titleformat expression to pick the representative track (lowest sorts first)
};

struct grouping_preset {
    std::string name;
    std::vector<grouping_layer> layers;
};

enum class click_action : int32_t {
    none = 0,
    select_group = 1,
    open_group = 2,
    replace_active_playlist = 3,
    append_active_playlist = 4,
    add_to_playback_queue = 5
};

struct behaviour_preferences {
    int32_t version{ 1 };
    int32_t lib_single_click{ static_cast<int32_t>(click_action::select_group) };
    int32_t lib_double_click{ static_cast<int32_t>(click_action::replace_active_playlist) };
    int32_t lib_middle_click{ static_cast<int32_t>(click_action::append_active_playlist) };
    int32_t lib_middle_toggles_group{ 0 };
    int32_t pl_single_click{ static_cast<int32_t>(click_action::select_group) };
    int32_t pl_double_click{ static_cast<int32_t>(click_action::select_group) };
    int32_t pl_middle_click{ static_cast<int32_t>(click_action::add_to_playback_queue) };
    int32_t pl_middle_toggles_group{ 0 };

    bool operator==(const behaviour_preferences& other) const = default;
};

struct advanced_preferences {
    int32_t version{ 1 };
    int32_t worker_threads{ 8 };
    int32_t lru_limit{ 250 };
    int32_t max_disk_cache_mb{ 200 }; // 0 = unlimited

    bool operator==(const advanced_preferences& other) const = default;
};

struct saved_nav_entry {
    std::string key;
    int scroll_y{};
};

struct saved_nav_state {
    int preset_index{};
    int scroll_y{};
    std::vector<saved_nav_entry> path;
};

struct artwork_result {
    int group_index{};
    uint64_t generation{};
    bool is_drawer{};
    fb2k::imageRef image;
};

struct library_group {
    std::string key;
    std::string title;
    std::string side;
    std::string search_blob;
    std::vector<metadb_handle_ptr> tracks;
    metadb_handle_ptr rep_track;
    int section_index{ 0 };
};

struct group_section {
    std::string parent_key;
    std::string header_title;
    bool has_header{};
    std::vector<int> visible_indices;
    int header_y{};
    int tiles_y{};
    int bottom_y{};
};

struct rebuild_result {
    uint64_t generation{};
    int preset_index{};
    std::string preset_name;
    std::vector<std::string> layer_names;
    std::string layer_name;
    int artwork{ 1 };
    int display_mode{ 0 };
    std::vector<library_group> groups;
    std::vector<group_section> sections;
    std::vector<std::vector<library_group>> group_stack;
    std::vector<std::vector<group_section>> section_stack;
    std::vector<int> display_mode_stack;
    std::vector<std::string> group_key_path;
    std::vector<std::string> group_path;
    std::vector<int> scroll_stack;
    bool preserve_state{};
    int saved_current_scroll{};
};

extern cfg_var_modern::cfg_struct_t<behaviour_preferences> g_behaviour_preferences;
extern cfg_var_modern::cfg_struct_t<panel_preferences> g_panel_preferences;
extern cfg_var_modern::cfg_string g_grouping_presets;
extern cfg_int g_active_grouping_preset;
extern cfg_var_modern::cfg_int g_saved_scroll;
extern cfg_var_modern::cfg_string g_saved_search;
extern cfg_var_modern::cfg_string g_saved_nav_state;
extern cfg_var_modern::cfg_int g_tile_scale;
extern cfg_var_modern::cfg_string g_rep_overrides;
extern cfg_var_modern::cfg_struct_t<advanced_preferences> g_advanced_preferences;

// strata_config.cpp
std::string make_rep_override_id(int preset_index, size_t parent_layer_index, const std::string& parent_key);
std::unordered_map<std::string, std::string> get_rep_overrides();
void set_rep_overrides(const std::unordered_map<std::string, std::string>& overrides);
std::string encode_nav_state(const saved_nav_state& state);
bool decode_nav_state(const std::string& data, saved_nav_state& out);
std::vector<grouping_preset> default_grouping_presets();
std::string encode_presets(const std::vector<grouping_preset>& presets);
std::vector<grouping_preset> get_grouping_presets();
void set_grouping_presets(const std::vector<grouping_preset>& presets);

// strata_titleformat.cpp
std::wstring widen(const char* value);
std::string strip_titleformat_colors(const char* value);
std::string collapse_catno_range(const std::string& raw);
int draw_titleformat_text(HDC dc, const std::string& formatted, RECT bounds, bool wrap, COLORREF fallback,
    bool dry_run = false, int max_lines = 0, bool* out_truncated = nullptr);

class group_titleformat_hook final : public titleformat_hook {
public:
    group_titleformat_hook(const library_group& group, size_t child_group_count);
    bool process_field(titleformat_text_out* out, const char* name, t_size length, bool& found) override;
    bool process_function(titleformat_text_out* out, const char* name, t_size length,
        titleformat_hook_function_params* params, bool& found) override;
    void collect_text_summary(const service_ptr_t<titleformat_object>& script, const std::string& source);

private:
    static std::string get_parameter(titleformat_hook_function_params* params, t_size index);
    const library_group& m_group;
    pfc::string8 m_count;
    pfc::string8 m_length;
    pfc::string8 m_group_count;
    bool m_collecting{};
    std::vector<std::string> m_compound_keys;
    std::vector<std::string> m_text_values;
    std::string m_summary;
};

// strata_cache.cpp
void post_library_refresh();
std::string get_strata_cache_dir();
int art_size_bucket(int req_size);
std::string strata_cache_base_path(const GUID& art_type, const char* track_path, int bucket);
bool save_resized_thumbnail(Gdiplus::Image* src, int max_dim, bool use_png, const std::wstring& out_path);
void evict_strata_cache_entry(const GUID& art_type, const char* track_path);
void clear_strata_cache();
void enforce_strata_cache_limit();
void enqueue_art_task(std::function<void()> task);
void stop_art_pool();

} // namespace strata
