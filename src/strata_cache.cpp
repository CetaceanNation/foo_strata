#include "strata_common.h"

namespace strata {

void post_library_refresh() {
    for (const auto wnd : g_open_panels) ::PostMessageW(wnd, library_changed_message, 0, 0);
}

std::string get_strata_cache_dir() {
    static std::mutex mu;
    static std::string cached_dir;
    std::lock_guard<std::mutex> lock(mu);
    if (!cached_dir.empty()) return cached_dir;
    pfc::string8 profile = core_api::get_profile_path();
    std::string path(profile.c_str());
    constexpr const char* file_prefix = "file://";
    if (path.rfind(file_prefix, 0) == 0) path.erase(0, 7);
    if (!path.empty() && path.back() != '\\' && path.back() != '/') path.push_back('\\');
    path += "strata_cache";
    const std::wstring wide_dir = widen(path.c_str());
    if (!wide_dir.empty()) ::CreateDirectoryW(wide_dir.c_str(), nullptr);
    cached_dir = std::move(path);
    return cached_dir;
}

static uint64_t fnv1a_64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

int art_size_bucket(int req_size) {
    return req_size <= 256 ? 256 : 512;
}

std::string strata_cache_base_path(const GUID& art_type, const char* track_path, int bucket) {
    const std::string dir = get_strata_cache_dir();
    char guid_buf[64]{};
    std::snprintf(guid_buf, sizeof(guid_buf), "%08lX%04X%04X",
        static_cast<unsigned long>(art_type.Data1),
        static_cast<unsigned>(art_type.Data2),
        static_cast<unsigned>(art_type.Data3));
    std::string key = std::string(guid_buf) + "|" + std::to_string(bucket) + "|" + (track_path ? track_path : "");
    char hex_buf[32]{};
    std::snprintf(hex_buf, sizeof(hex_buf), "%016llx", static_cast<unsigned long long>(fnv1a_64(key)));
    return dir + "\\" + hex_buf;
}

bool save_resized_thumbnail(Gdiplus::Image* src, int max_dim, bool use_png, const std::wstring& out_path) {
    if (!src || max_dim <= 0 || out_path.empty()) return false;
    const UINT sw = src->GetWidth();
    const UINT sh = src->GetHeight();
    if (sw == 0 || sh == 0) return false;
    const double ratio = std::min(1.0, std::min(static_cast<double>(max_dim) / sw, static_cast<double>(max_dim) / sh));
    const int dw = std::max(1, static_cast<int>(std::lround(sw * ratio)));
    const int dh = std::max(1, static_cast<int>(std::lround(sh * ratio)));

    Gdiplus::Bitmap dst(dw, dh, use_png ? PixelFormat32bppARGB : PixelFormat24bppRGB);
    if (dst.GetLastStatus() != Gdiplus::Ok) return false;
    {
        Gdiplus::Graphics g(&dst);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.DrawImage(src, 0, 0, dw, dh);
    }

    const wchar_t* mime = use_png ? L"image/png" : L"image/jpeg";
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return false;
    std::vector<BYTE> buf(size);
    auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    Gdiplus::GetImageEncoders(num, size, encoders);
    CLSID clsid{};
    bool found = false;
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(encoders[i].MimeType, mime) == 0) {
            clsid = encoders[i].Clsid;
            found = true;
            break;
        }
    }
    if (!found) return false;

    if (use_png) {
        return dst.Save(out_path.c_str(), &clsid, nullptr) == Gdiplus::Ok;
    }
    ULONG quality = 85;
    Gdiplus::EncoderParameters params{};
    params.Count = 1;
    params.Parameter[0].Guid = Gdiplus::EncoderQuality;
    params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
    params.Parameter[0].NumberOfValues = 1;
    params.Parameter[0].Value = &quality;
    return dst.Save(out_path.c_str(), &clsid, &params) == Gdiplus::Ok;
}

void evict_strata_cache_entry(const GUID& art_type, const char* track_path) {
    if (!track_path || !*track_path) return;
    for (int bucket : { 256, 512 }) {
        const std::string base = strata_cache_base_path(art_type, track_path, bucket);
        for (const char* ext : { ".jpg", ".png" }) {
            const std::wstring wide_file = widen((base + ext).c_str());
            if (!wide_file.empty()) ::DeleteFileW(wide_file.c_str());
        }
    }
}

void clear_strata_cache() {
    const std::string dir = get_strata_cache_dir();
    if (dir.empty()) return;
    const std::wstring pattern = widen((dir + "\\*").c_str());
    WIN32_FIND_DATAW fd{};
    HANDLE h = ::FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            const std::wstring full = widen((dir + "\\").c_str()) + fd.cFileName;
            ::DeleteFileW(full.c_str());
        }
    } while (::FindNextFileW(h, &fd));
    ::FindClose(h);
}

void enforce_strata_cache_limit() {
    const int32_t max_mb = g_advanced_preferences.get().max_disk_cache_mb;
    if (max_mb <= 0) return;
    const uint64_t limit_bytes = static_cast<uint64_t>(max_mb) * 1024ULL * 1024ULL;
    const std::string dir = get_strata_cache_dir();
    if (dir.empty()) return;
    struct cache_file { std::wstring path; uint64_t size; FILETIME mtime; };
    std::vector<cache_file> files;
    uint64_t total = 0;
    const std::wstring pattern = widen((dir + "\\*").c_str());
    WIN32_FIND_DATAW fd{};
    HANDLE h = ::FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            const uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            total += sz;
            files.push_back({ widen((dir + "\\").c_str()) + fd.cFileName, sz, fd.ftLastWriteTime });
        }
    } while (::FindNextFileW(h, &fd));
    ::FindClose(h);
    if (total <= limit_bytes) return;
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        return ::CompareFileTime(&a.mtime, &b.mtime) < 0;
    });
    for (const auto& f : files) {
        if (total <= limit_bytes) break;
        if (::DeleteFileW(f.path.c_str())) total -= f.size;
    }
}

namespace {

class strata_art_pool {
public:
    ~strata_art_pool() { stop(); }

    void enqueue(std::function<void()> task) {
        std::lock_guard<std::mutex> lock(m_mu);
        ensure_started_locked();
        if (m_stopping) return;
        m_queue.push_back(std::move(task));
        m_cv.notify_one();
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(m_mu);
            if (m_stopping) return;
            m_stopping = true;
            m_queue.clear();
        }
        m_cv.notify_all();
        for (auto& t : m_workers) {
            if (t.joinable()) t.join();
        }
        m_workers.clear();
    }

private:
    void ensure_started_locked() {
        if (!m_workers.empty() || m_stopping) return;
        const size_t count = static_cast<size_t>(std::clamp(static_cast<int>(g_advanced_preferences.get().worker_threads), 1, 32));
        m_workers.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            m_workers.emplace_back([this]() {
                for (;;) {
                    std::function<void()> job;
                    {
                        std::unique_lock<std::mutex> lock(m_mu);
                        m_cv.wait(lock, [this]() { return m_stopping || !m_queue.empty(); });
                        if (m_stopping && m_queue.empty()) return;
                        // LIFO: most recently requested visible tiles load first.
                        job = std::move(m_queue.back());
                        m_queue.pop_back();
                    }
                    if (job) job();
                }
            });
        }
    }

    std::mutex m_mu;
    std::condition_variable m_cv;
    std::vector<std::function<void()>> m_queue;
    std::vector<std::thread> m_workers;
    bool m_stopping{};
};

strata_art_pool g_art_pool;

// Evict asynchronously so library callbacks never stall the UI thread or startup.
void evict_strata_cache_async(metadb_handle_list_cref items) {
    const t_size count = items.get_count();
    if (count == 0) return;
    // Skip massive bulk events (e.g. initial startup scan) to avoid disk syscall storms.
    if (count > 500) return;
    std::vector<std::string> paths;
    paths.reserve(count);
    for (t_size i = 0; i < count; ++i) {
        const char* p = items[i]->get_path();
        if (p && *p) paths.emplace_back(p);
    }
    if (paths.empty()) return;
    enqueue_art_task([paths = std::move(paths)]() {
        static const GUID art_types[] = {
            album_art_ids::cover_front,
            album_art_ids::cover_back,
            album_art_ids::artist,
            album_art_ids::disc
        };
        for (const auto& p : paths) {
            for (const auto& id : art_types) evict_strata_cache_entry(id, p.c_str());
        }
    });
}

class strata_initquit : public initquit {
public:
    void on_quit() override {
        stop_art_pool();
        enforce_strata_cache_limit();
    }
};
initquit_factory_t<strata_initquit> g_strata_initquit_factory;

class strata_library_callback : public library_callback_v2 {
public:
    void on_items_added(metadb_handle_list_cref) override { post_library_refresh(); }
    void on_items_removed(metadb_handle_list_cref items) override { evict_strata_cache_async(items); post_library_refresh(); }
    void on_items_modified(metadb_handle_list_cref items) override { evict_strata_cache_async(items); post_library_refresh(); }
    void on_items_modified_v2(metadb_handle_list_cref items, metadb_io_callback_v2_data&) override { evict_strata_cache_async(items); post_library_refresh(); }
    void on_library_initialized() override { post_library_refresh(); }
};
library_callback_factory_t<strata_library_callback> g_strata_library_callback_factory;

} // namespace

void enqueue_art_task(std::function<void()> task) {
    g_art_pool.enqueue(std::move(task));
}

void stop_art_pool() {
    g_art_pool.stop();
}

} // namespace strata
