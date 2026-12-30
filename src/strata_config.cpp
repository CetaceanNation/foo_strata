#include "strata_common.h"

namespace strata {

const GUID guid_esplaylist_panel = { 0x7d0548f2, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x31 } };
const GUID guid_behaviour_preferences = { 0x7d0548fb, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x3a } };
const GUID guid_panel_preferences = { 0x7d0548f3, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x32 } };
const GUID guid_grouping_presets = { 0x7d0548f5, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x34 } };
const GUID guid_active_grouping_preset = { 0x7d0548f6, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x35 } };
const GUID guid_grouping_preferences_page = { 0x7d0548f7, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x36 } };
const GUID guid_saved_scroll = { 0x7d0548f4, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x33 } };
const GUID guid_saved_search = { 0x7d0548f8, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x37 } };
const GUID guid_saved_nav_state = { 0x7d0548f9, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x38 } };
const GUID guid_tile_scale = { 0x7d0548fa, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x39 } };
const GUID guid_rep_overrides = { 0x7d0548fc, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x3b } };
const GUID guid_advanced_preferences = { 0x7d0548fd, 0x9515, 0x43b0, { 0x94, 0x22, 0xea, 0x63, 0x1e, 0xc9, 0xd9, 0x3c } };

std::vector<HWND> g_open_panels;
cfg_var_modern::cfg_struct_t<behaviour_preferences> g_behaviour_preferences(guid_behaviour_preferences, behaviour_preferences{});
cfg_var_modern::cfg_struct_t<panel_preferences> g_panel_preferences(guid_panel_preferences, panel_preferences{});
cfg_var_modern::cfg_string g_grouping_presets(guid_grouping_presets, "");
cfg_int g_active_grouping_preset(guid_active_grouping_preset, 0);
cfg_var_modern::cfg_int g_saved_scroll(guid_saved_scroll, 0);
cfg_var_modern::cfg_string g_saved_search(guid_saved_search, "");
cfg_var_modern::cfg_string g_saved_nav_state(guid_saved_nav_state, "");
cfg_var_modern::cfg_int g_tile_scale(guid_tile_scale, 100);
cfg_var_modern::cfg_string g_rep_overrides(guid_rep_overrides, "");
cfg_var_modern::cfg_struct_t<advanced_preferences> g_advanced_preferences(guid_advanced_preferences, advanced_preferences{});

std::string make_rep_override_id(int preset_index, size_t parent_layer_index, const std::string& parent_key) {
    return std::to_string(preset_index) + "\x1f" + std::to_string(parent_layer_index) + "\x1f" + parent_key;
}

std::unordered_map<std::string, std::string> get_rep_overrides() {
    std::unordered_map<std::string, std::string> out;
    const pfc::string8 stored = g_rep_overrides.get();
    const std::string data(stored.c_str());
    if (data.rfind("R1;", 0) != 0) return out;
    size_t pos = 3;
    const auto read_num = [&data, &pos](char term, size_t& val) {
        const size_t end = data.find(term, pos);
        if (end == std::string::npos || end == pos) return false;
        try { val = static_cast<size_t>(std::stoull(data.substr(pos, end - pos))); }
        catch (...) { return false; }
        pos = end + 1;
        return true;
    };
    size_t count = 0;
    if (!read_num(';', count) || count > 4096) return out;
    for (size_t i = 0; i < count; ++i) {
        size_t klen = 0, vlen = 0;
        if (!read_num(':', klen) || klen > data.size() - pos) break;
        std::string key = data.substr(pos, klen); pos += klen;
        if (!read_num(':', vlen) || vlen > data.size() - pos) break;
        std::string val = data.substr(pos, vlen); pos += vlen;
        out[std::move(key)] = std::move(val);
    }
    return out;
}

void set_rep_overrides(const std::unordered_map<std::string, std::string>& overrides) {
    std::string out = "R1;" + std::to_string(overrides.size()) + ";";
    for (const auto& [k, v] : overrides) {
        out += std::to_string(k.size()) + ":" + k;
        out += std::to_string(v.size()) + ":" + v;
    }
    g_rep_overrides = out.c_str();
}


std::string encode_nav_state(const saved_nav_state& state) {
    std::string out = "N1;" + std::to_string(state.preset_index) + ";" + std::to_string(state.scroll_y)
        + ";" + std::to_string(state.path.size()) + ";";
    for (const auto& entry : state.path) {
        out += std::to_string(entry.key.size()) + ":" + entry.key;
        out += std::to_string(entry.scroll_y) + ";";
    }
    return out;
}

bool decode_nav_state(const std::string& data, saved_nav_state& out) {
    if (data.rfind("N1;", 0) != 0) return false;
    size_t pos = 3;
    const auto read_number = [&data, &pos](char terminator, long long& value) {
        const size_t end = data.find(terminator, pos);
        if (end == std::string::npos || end == pos) return false;
        try { value = std::stoll(data.substr(pos, end - pos)); }
        catch (...) { return false; }
        pos = end + 1;
        return true;
    };
    long long preset_index = 0, scroll_y = 0, count = 0;
    if (!read_number(';', preset_index) || !read_number(';', scroll_y) || !read_number(';', count)) return false;
    if (count < 0 || count > 64) return false;
    saved_nav_state decoded;
    decoded.preset_index = static_cast<int>(std::max(0LL, preset_index));
    decoded.scroll_y = static_cast<int>(std::max(0LL, scroll_y));
    decoded.path.reserve(static_cast<size_t>(count));
    for (long long i = 0; i < count; ++i) {
        long long key_len = 0, entry_scroll = 0;
        if (!read_number(':', key_len) || key_len < 0 || static_cast<size_t>(key_len) > data.size() - pos) return false;
        std::string key = data.substr(pos, static_cast<size_t>(key_len));
        pos += static_cast<size_t>(key_len);
        if (!read_number(';', entry_scroll)) return false;
        decoded.path.push_back({ std::move(key), static_cast<int>(std::max(0LL, entry_scroll)) });
    }
    if (pos != data.size()) return false;
    out = std::move(decoded);
    return true;
}

std::vector<grouping_preset> default_grouping_presets() {
    return { { "Album", { { "Album", "%album%", "$if2(%album%,%title%)", "$if2(%album artist%,%artist%)  -  %date%  -  %totaltracks% tracks" } } } };
}

std::string encode_presets(const std::vector<grouping_preset>& presets) {
    std::string out = "P4;" + std::to_string(presets.size()) + ";";
    for (const auto& preset : presets) {
        out += std::to_string(preset.name.size()) + ":" + preset.name;
        out += std::to_string(preset.layers.size()) + ";";
        for (const auto& layer : preset.layers) {
            for (const auto* field : { &layer.name, &layer.grouping, &layer.title, &layer.side }) {
                out += std::to_string(field->size()) + ":" + *field;
            }
            const auto artwork = std::to_string(layer.artwork);
            out += std::to_string(artwork.size()) + ":" + artwork;
            const auto display_mode = std::to_string(layer.display_mode);
            out += std::to_string(display_mode.size()) + ":" + display_mode;
            out += std::to_string(layer.rep_sort.size()) + ":" + layer.rep_sort;
        }
    }
    return out;
}

bool decode_presets_v2_or_v3(const std::string& data, std::vector<grouping_preset>& out) {
    const bool is_v4 = data.rfind("P4;", 0) == 0;
    const bool is_v3 = data.rfind("P3;", 0) == 0;
    const bool is_v2 = data.rfind("P2;", 0) == 0;
    if (!is_v4 && !is_v3 && !is_v2) return false;
    size_t pos = 3;
    const auto read_number = [&data, &pos](char terminator, size_t& value) {
        const size_t end = data.find(terminator, pos);
        if (end == std::string::npos || end == pos) return false;
        try { value = static_cast<size_t>(std::stoull(data.substr(pos, end - pos))); }
        catch (...) { return false; }
        pos = end + 1;
        return true;
    };
    size_t count = 0;
    if (!read_number(';', count) || count > 256) return false;
    std::vector<grouping_preset> decoded;
    decoded.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        grouping_preset preset;
        size_t length = 0, layer_count = 0;
        if (!read_number(':', length) || length > data.size() - pos) return false;
        preset.name = data.substr(pos, length); pos += length;
        if (!read_number(';', layer_count) || layer_count > 256) return false;
        for (size_t l = 0; l < layer_count; ++l) {
            grouping_layer layer;
            for (auto* field : { &layer.name, &layer.grouping, &layer.title, &layer.side }) {
                if (!read_number(':', length) || length > data.size() - pos) return false;
                *field = data.substr(pos, length); pos += length;
            }
            std::string artwork;
            if (!read_number(':', length) || length > data.size() - pos) return false;
            artwork = data.substr(pos, length); pos += length;
            try { layer.artwork = std::clamp(std::stoi(artwork), 0, 4); } catch (...) { layer.artwork = 1; }
            if (is_v3 || is_v4) {
                std::string mode;
                if (!read_number(':', length) || length > data.size() - pos) return false;
                mode = data.substr(pos, length); pos += length;
                try { layer.display_mode = std::clamp(std::stoi(mode), 0, 2); } catch (...) { layer.display_mode = 0; }
            }
            if (is_v4) {
                if (!read_number(':', length) || length > data.size() - pos) return false;
                layer.rep_sort = data.substr(pos, length); pos += length;
            }
            preset.layers.push_back(std::move(layer));
        }
        decoded.push_back(std::move(preset));
    }
    if (pos != data.size()) return false;
    out = std::move(decoded);
    return true;
}

bool decode_presets_legacy(const std::string& data, std::vector<grouping_preset>& out) {
    size_t pos = 0;
    const auto read_number = [&data, &pos](char terminator, size_t& value) {
        const size_t end = data.find(terminator, pos);
        if (end == std::string::npos || end == pos) return false;
        try { value = static_cast<size_t>(std::stoull(data.substr(pos, end - pos))); }
        catch (...) { return false; }
        pos = end + 1;
        return true;
    };
    size_t count = 0;
    if (!read_number(';', count) || count > 256) return false;
    std::vector<grouping_preset> decoded;
    for (size_t i = 0; i < count; ++i) {
        grouping_layer layer;
        for (auto* field : { &layer.name, &layer.grouping, &layer.title, &layer.side }) {
            size_t length = 0;
            if (!read_number(':', length) || length > data.size() - pos) return false;
            *field = data.substr(pos, length); pos += length;
        }
        decoded.push_back({ layer.name, { std::move(layer) } });
    }
    if (pos != data.size()) return false;
    out = std::move(decoded);
    return true;
}

std::vector<grouping_preset> get_grouping_presets() {
    const pfc::string8 stored = g_grouping_presets.get();
    std::vector<grouping_preset> presets;
    if (stored.is_empty() || !(decode_presets_v2_or_v3(stored.c_str(), presets) || decode_presets_legacy(stored.c_str(), presets)) || presets.empty()) presets = default_grouping_presets();
    // Repair the original starter entry if an earlier editor build saved it while
    // its expression controls were still being populated.
    const auto defaults = default_grouping_presets();
    for (auto& preset : presets) {
        if (preset.name == "Album" && !preset.layers.empty() && preset.layers.front().grouping.empty()
            && preset.layers.front().title.empty() && preset.layers.front().side.empty()) {
            preset.layers.front() = defaults.front().layers.front();
        }
    }
    return presets;
}

void set_grouping_presets(const std::vector<grouping_preset>& presets) {
    g_grouping_presets = encode_presets(presets).c_str();
}


} // namespace strata
