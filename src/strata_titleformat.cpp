#include "strata_common.h"

namespace strata {

std::wstring widen(const char* value) {
    if (!value || !*value) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value, -1, nullptr, 0);
    if (count <= 1) return {};
    std::wstring result(static_cast<size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value, -1, result.data(), count);
    result.resize(static_cast<size_t>(count - 1));
    return result;
}

std::string strip_titleformat_colors(const char* value) {
    pfc::string8 clean;
    titleformat_compiler::remove_color_marks(value ? value : "", clean);
    return std::string(clean.c_str());
}

bool is_break_after_char(wchar_t ch) {
    switch (ch) {
    case L' ': case L'\t':
    case L'\x3001': // ã€
    case L'\x3002': // ã€‚
    case L'\xFF0C': // ï¼Œ
    case L'\xFF0E': // ï¼Ž
    case L'\xFF1B': // ï¼›
    case L'\xFF1A': // ï¼š
    case L'\xFF01': // ï¼
    case L'\xFF1F': // ï¼Ÿ
    case L'\x30FB': // ãƒ»
    case L'\x300D': // ã€
    case L'\x300F': // ã€
    case L'\xFF09': // ï¼‰
    case L'\x3011': // ã€‘
    case L'/':
        return true;
    default:
        return false;
    }
}

int draw_titleformat_text(HDC dc, const std::string& formatted, RECT bounds, bool wrap, COLORREF fallback,
    bool dry_run, int max_lines, bool* out_truncated) {
    if (out_truncated) *out_truncated = false;
    struct styled_char { wchar_t ch; COLORREF colour; };
    std::vector<styled_char> chars;
    chars.reserve(formatted.size());
    COLORREF active = fallback;
    size_t start = 0;
    auto append = [&](const char* text, size_t length) {
        if (!length) return;
        const std::wstring wide = widen(std::string(text, length).c_str());
        for (const wchar_t ch : wide) {
            if (ch != L'\r') chars.push_back({ ch, active });
        }
    };
    for (size_t i = 0; i < formatted.size();) {
        if (static_cast<unsigned char>(formatted[i]) != 3) { ++i; continue; }
        append(formatted.data() + start, i - start);
        const size_t end = formatted.find(static_cast<char>(3), i + 1);
        if (end == std::string::npos) { start = formatted.size(); i = formatted.size(); break; }
        const auto mark = formatted.substr(i + 1, end - i - 1);
        if (mark.size() == 6 && std::all_of(mark.begin(), mark.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) {
            const auto hex = [&mark](size_t at) { return static_cast<unsigned>(std::strtoul(mark.substr(at, 2).c_str(), nullptr, 16)); };
            // TitleFormat color marks serialize COLORREF as hex, whose byte
            // order is BGR even though $rgb() takes red, green, blue arguments.
            active = RGB(hex(4), hex(2), hex(0));
        } else active = fallback;
        i = end + 1;
        start = i;
    }
    append(formatted.data() + start, formatted.size() - start);

    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    const int line_height = std::max(1, static_cast<int>(metrics.tmHeight + metrics.tmExternalLeading));
    const wchar_t ellipsis_ch = L'\x2026';
    SIZE ellipsis_sz{};
    GetTextExtentPoint32W(dc, &ellipsis_ch, 1, &ellipsis_sz);
    const int ellipsis_w = ellipsis_sz.cx;

    auto measure_range = [&](size_t from, size_t to) {
        int w = 0;
        for (size_t i = from; i < to; ++i) {
            SIZE extent{};
            GetTextExtentPoint32W(dc, &chars[i].ch, 1, &extent);
            w += extent.cx;
        }
        return w;
    };

    auto has_more_visible = [&](size_t idx) {
        while (idx < chars.size()) {
            const wchar_t c = chars[idx].ch;
            if (c != L' ' && c != L'\t' && c != L'\n') return true;
            ++idx;
        }
        return false;
    };

    const int saved = dry_run ? 0 : SaveDC(dc);
    if (!dry_run) IntersectClipRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);

    int x = bounds.left;
    int y = bounds.top;
    int line_num = 1;
    int max_y_used = bounds.top;
    COLORREF last_colour = fallback;

    auto is_last_line = [&]() {
        if (max_lines > 0 && line_num >= max_lines) return true;
        return y + 2 * line_height > bounds.bottom;
    };

    auto draw_ellipsis = [&]() {
        if (y + line_height <= bounds.bottom && !dry_run) {
            SetTextColor(dc, last_colour);
            const int ex = std::min<int>(x, std::max<int>(bounds.left, bounds.right - ellipsis_w));
            TextOutW(dc, ex, y, &ellipsis_ch, 1);
            max_y_used = std::max(max_y_used, y + line_height);
        }
        if (out_truncated) *out_truncated = true;
    };

    auto draw_range = [&](size_t from, size_t to) {
        if (y + line_height > bounds.bottom || from >= to) return;
        max_y_used = std::max(max_y_used, y + line_height);
        size_t run_start = from;
        while (run_start < to) {
            const COLORREF colour = chars[run_start].colour;
            last_colour = colour;
            std::wstring run;
            size_t run_end = run_start;
            while (run_end < to && chars[run_end].colour == colour) {
                run.push_back(chars[run_end].ch);
                ++run_end;
            }
            SIZE extent{};
            GetTextExtentPoint32W(dc, run.c_str(), static_cast<int>(run.size()), &extent);
            if (!dry_run) {
                SetTextColor(dc, colour);
                TextOutW(dc, x, y, run.c_str(), static_cast<int>(run.size()));
            }
            x += extent.cx;
            run_start = run_end;
        }
    };

    auto draw_truncated_tail = [&](size_t from, size_t to) {
        const int limit = std::max<int>(bounds.left, bounds.right - ellipsis_w);
        size_t i = from;
        while (i < to) {
            SIZE extent{};
            GetTextExtentPoint32W(dc, &chars[i].ch, 1, &extent);
            if (x > bounds.left && x + extent.cx > limit) break;
            if (x + extent.cx > limit && i == from) break;
            draw_range(i, i + 1);
            ++i;
        }
        draw_ellipsis();
    };

    size_t pos = 0;
    while (pos < chars.size() && y + line_height <= bounds.bottom) {
        if (chars[pos].ch == L'\n') {
            if (is_last_line()) {
                if (has_more_visible(pos + 1)) {
                    draw_ellipsis();
                    break;
                }
                ++pos;
                continue;
            }
            x = bounds.left;
            y += line_height;
            ++line_num;
            max_y_used = std::max(max_y_used, std::min<int>(y, bounds.bottom));
            ++pos;
            continue;
        }

        // Collect a single breakable token (ends after space or break-after punctuation).
        size_t tok_end = pos;
        while (tok_end < chars.size() && chars[tok_end].ch != L'\n') {
            const wchar_t c = chars[tok_end].ch;
            ++tok_end;
            if (is_break_after_char(c)) break;
        }

        // Trim leading spaces when we are already at the start of a wrapped line.
        if (x == bounds.left) {
            while (pos < tok_end && chars[pos].ch == L' ') ++pos;
            if (pos >= tok_end) continue;
        }

        const int tok_w = measure_range(pos, tok_end);
        // Ignore trailing spaces when checking whether a word fits on the current line.
        size_t vis_end = tok_end;
        while (vis_end > pos && chars[vis_end - 1].ch == L' ') --vis_end;
        const int vis_w = (vis_end == tok_end) ? tok_w : measure_range(pos, vis_end);

        if (wrap && x > bounds.left && x + vis_w > bounds.right) {
            if (is_last_line()) {
                // On the last allowed line: draw as much as fits with ellipsis.
                draw_truncated_tail(pos, vis_end);
                break;
            }
            x = bounds.left;
            y += line_height;
            ++line_num;
            if (y + line_height > bounds.bottom) break;
            // Re-trim leading spaces on the new line.
            while (pos < tok_end && chars[pos].ch == L' ') ++pos;
            if (pos >= tok_end) continue;
        }

        if (x + vis_w <= bounds.right) {
            draw_range(pos, wrap ? vis_end : tok_end);
            if (wrap && vis_end < tok_end) {
                const int space_w = tok_w - vis_w;
                if (x + space_w <= bounds.right) x += space_w;
            }
            pos = tok_end;
        } else if (!wrap || is_last_line()) {
            draw_truncated_tail(pos, vis_end);
            break;
        } else {
            // Single token is wider than an entire line: fall back to char-level wrap.
            while (pos < tok_end && y + line_height <= bounds.bottom) {
                SIZE extent{};
                GetTextExtentPoint32W(dc, &chars[pos].ch, 1, &extent);
                if (x > bounds.left && x + extent.cx > bounds.right) {
                    if (is_last_line()) {
                        draw_ellipsis();
                        pos = chars.size();
                        break;
                    }
                    x = bounds.left;
                    y += line_height;
                    ++line_num;
                    if (y + line_height > bounds.bottom) break;
                }
                draw_range(pos, pos + 1);
                ++pos;
            }
        }
    }

    if (!dry_run) RestoreDC(dc, saved);
    return max_y_used - bounds.top;
}

std::string collapse_catno_range(const std::string& raw) {
    auto trim = [](std::string s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
        return s;
    };
    std::vector<std::string> tokens;
    size_t start = 0;
    for (size_t i = 0; i <= raw.size(); ++i) {
        if (i == raw.size() || raw[i] == ';' || raw[i] == ',') {
            std::string tok = trim(raw.substr(start, i - start));
            start = i + 1;
            if (tok.empty() || pfc::stricmp_ascii(tok.c_str(), "[none]") == 0) continue;
            const bool dup = std::any_of(tokens.begin(), tokens.end(), [&tok](const std::string& existing) {
                return pfc::stricmp_ascii(existing.c_str(), tok.c_str()) == 0;
            });
            if (!dup) tokens.push_back(std::move(tok));
        }
    }
    if (tokens.size() <= 1) return tokens.empty() ? std::string{} : tokens.front();

    struct parsed_catno {
        std::string orig;
        std::string prefix;
        std::string digits;
        long long num{};
        bool has_num{};
    };
    std::vector<parsed_catno> items;
    items.reserve(tokens.size());
    for (const auto& t : tokens) {
        parsed_catno p;
        p.orig = t;
        size_t end_digits = t.size();
        while (end_digits > 0 && std::isdigit(static_cast<unsigned char>(t[end_digits - 1]))) --end_digits;
        if (end_digits < t.size() && (t.size() - end_digits) <= 12) {
            p.prefix = t.substr(0, end_digits);
            p.digits = t.substr(end_digits);
            try {
                p.num = std::stoll(p.digits);
                p.has_num = true;
            } catch (...) {
                p.has_num = false;
            }
        }
        items.push_back(std::move(p));
    }

    auto format_range_suffix = [](const std::string& a, const std::string& b) -> std::string {
        if (a.size() != b.size()) return b;
        size_t common = 0;
        while (common < a.size() && a[common] == b[common]) ++common;
        // Keep the full suffix when leading zeros/tens change (e.g. 09~11 instead of 09~11->11).
        if (common == 0) return b;
        // If there are leading zeros right before the diff, keep it unambiguous.
        return b.substr(common);
    };

    std::string out;
    size_t i = 0;
    while (i < items.size()) {
        size_t j = i;
        if (items[i].has_num) {
            while (j + 1 < items.size() && items[j + 1].has_num
                && pfc::stricmp_ascii(items[j + 1].prefix.c_str(), items[i].prefix.c_str()) == 0
                && items[j + 1].digits.size() == items[i].digits.size()
                && items[j + 1].num == items[j].num + 1) {
                ++j;
            }
        }
        if (!out.empty()) out += ", ";
        if (j > i) {
            out += items[i].orig + "~" + format_range_suffix(items[i].digits, items[j].digits);
        } else {
            out += items[i].orig;
        }
        i = j + 1;
    }
    return out;
}


group_titleformat_hook::group_titleformat_hook(const library_group& group, size_t child_group_count) : m_group(group) {
    double seconds = 0;
    for (const auto& item : group.tracks) seconds += std::max(0.0, item->get_length());
    m_length = pfc::format_time_ex(seconds, 0);
    m_count = pfc::format_uint(group.tracks.size());
    m_group_count = pfc::format_uint(child_group_count);
}

bool group_titleformat_hook::process_field(titleformat_text_out* out, const char* name, t_size length, bool& found) {
        if (pfc::stricmp_ascii_ex(name, length, "es_subgroup_count", SIZE_MAX) == 0) {
            out->write(titleformat_inputtypes::unknown, m_count);
        } else if (pfc::stricmp_ascii_ex(name, length, "es_subgroup_length", SIZE_MAX) == 0) {
            out->write(titleformat_inputtypes::unknown, m_length);
        } else if (pfc::stricmp_ascii_ex(name, length, "es_group_count", SIZE_MAX) == 0) {
            out->write(titleformat_inputtypes::unknown, m_group_count);
        } else return false;
        found = true;
        return true;
    }

bool group_titleformat_hook::process_function(titleformat_text_out* out, const char* name, t_size length,
    titleformat_hook_function_params* params, bool& found) {
        if (pfc::stricmp_ascii_ex(name, length, "es_catno_range", SIZE_MAX) == 0 && params && params->get_param_count() == 1) {
            const auto raw = get_parameter(params, 0);
            const auto collapsed = collapse_catno_range(raw);
            out->write(titleformat_inputtypes::unknown, collapsed.c_str());
            found = true;
            return true;
        }
        if (pfc::stricmp_ascii_ex(name, length, "es_count_text", SIZE_MAX) != 0 || !params) return false;
        if (params->get_param_count() == 2) {
            const auto text = get_parameter(params, 0);
            const auto key = get_parameter(params, 1);
            if (m_collecting) {
                auto label = text;
                while (!label.empty() && std::isspace(static_cast<unsigned char>(label.front()))) label.erase(label.begin());
                while (!label.empty() && std::isspace(static_cast<unsigned char>(label.back()))) label.pop_back();
                if (!label.empty()) {
                    auto compound = key + "\x1f" + label;
                    std::transform(compound.begin(), compound.end(), compound.begin(), [](unsigned char c) {
                        return static_cast<char>(c < 128 ? std::tolower(c) : c);
                    });
                    if (std::find(m_compound_keys.begin(), m_compound_keys.end(), compound) == m_compound_keys.end()) {
                        m_compound_keys.push_back(compound);
                        m_text_values.push_back(std::move(label));
                    }
                }
                out->write(titleformat_inputtypes::unknown, "", 0);
            } else out->write(titleformat_inputtypes::unknown, m_summary.c_str());
            found = true;
            return true;
        }
        if (params->get_param_count() != 1) return false;
        const char* field = nullptr;
        t_size field_length = 0;
        params->get_param(0, field, field_length);
        std::string field_name(field, field_length);
        while (!field_name.empty() && std::isspace(static_cast<unsigned char>(field_name.front()))) field_name.erase(field_name.begin());
        while (!field_name.empty() && std::isspace(static_cast<unsigned char>(field_name.back()))) field_name.pop_back();
        if (field_name.size() >= 2 && field_name.front() == '%' && field_name.back() == '%')
            field_name = field_name.substr(1, field_name.size() - 2);
        if (field_name.empty()) return false;
        if (!std::all_of(field_name.begin(), field_name.end(), [](unsigned char c) {
            return std::isalnum(c) || c == '_' || c == ' ';
        })) {
            const auto fallback = "1 " + field_name;
            out->write(titleformat_inputtypes::unknown, fallback.c_str());
            found = true;
            return true;
        }

        auto script = titleformat_compiler::get()->compile(("[%" + field_name + "%]").c_str());
        if (script.is_empty()) return false;
        std::vector<std::string> distinct_values;
        for (const auto& item : m_group.tracks) {
            pfc::string8 value;
            item->format_title(nullptr, value, script, nullptr);
            std::string label(value.c_str());
            if (label.empty()) continue;
            const bool exists = std::any_of(distinct_values.begin(), distinct_values.end(), [&label](const auto& entry) {
                return pfc::stricmp_ascii(entry.c_str(), label.c_str()) == 0;
            });
            if (!exists) distinct_values.push_back(std::move(label));
        }
        std::sort(distinct_values.begin(), distinct_values.end(), [](const auto& a, const auto& b) {
            return pfc::stricmp_ascii(a.c_str(), b.c_str()) < 0;
        });
        std::string summary;
        const bool show_counts = distinct_values.size() > 1;
        for (const auto& label : distinct_values) {
            if (!summary.empty()) summary += ", ";
            summary += show_counts ? ("1x " + label) : label;
        }
        if (summary.empty()) summary = field_name;
        out->write(titleformat_inputtypes::unknown, summary.c_str());
        found = true;
        return true;
    }

void group_titleformat_hook::collect_text_summary(const service_ptr_t<titleformat_object>& script, const std::string& source) {
        const auto marker = source.find("$es_count_text(");
        if (marker == std::string::npos || m_group.tracks.empty()) return;
        m_collecting = true;
        m_compound_keys.clear();
        m_text_values.clear();
        for (const auto& item : m_group.tracks) {
            pfc::string8 ignored;
            item->format_title(this, ignored, script, nullptr);
        }
        m_collecting = false;
        m_summary.clear();
        std::vector<std::pair<std::string, size_t>> counts;
        for (const auto& text : m_text_values) {
            auto it = std::find_if(counts.begin(), counts.end(), [&text](const auto& item) {
                return pfc::stricmp_ascii(item.first.c_str(), text.c_str()) == 0;
            });
            if (it == counts.end()) counts.emplace_back(text, 1);
            else ++it->second;
        }
        const bool show_counts = counts.size() > 1 || (counts.size() == 1 && counts.front().second > 1);
        for (const auto& [text, count] : counts) {
            if (!m_summary.empty()) m_summary += ", ";
            m_summary += show_counts ? (std::to_string(count) + "x " + text) : text;
        }
    }

std::string group_titleformat_hook::get_parameter(titleformat_hook_function_params* params, t_size index) {
        const char* text = nullptr;
        t_size length = 0;
        params->get_param(index, text, length);
        return text ? std::string(text, length) : std::string();
    }


} // namespace strata
