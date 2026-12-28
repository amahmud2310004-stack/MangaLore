// Include httplib BEFORE windows.h so winsock2.h order is always clean on Windows.
#include "../third_party/httplib.h"

#ifdef _WIN32
#include <bcrypt.h>
#include <psapi.h>
#include "window_capture.hpp"
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "engine_server.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "book_reader.hpp"
#include "gemini_client.hpp"
#include "image.hpp"
#include "local_ocr.hpp"
#include "models.hpp"
#include "ort_runtime.hpp"
#include "panel_detector.hpp"
#include "panel_vision.hpp"
#include "paths.hpp"
#include "platform_hooks.hpp"
#include "sysinfo.hpp"
#include "tts_kokoro.hpp"
#include "voice_casting.hpp"
#include "web_fetcher.hpp"

namespace koma {

namespace {

std::string trim_s(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string to_lower_s(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            char hex[3] = {s[i + 1], s[i + 2], 0};
            char* end = nullptr;
            long val = std::strtol(hex, &end, 16);
            if (end && *end == 0) {
                out.push_back(static_cast<char>(val));
                i += 2;
                continue;
            }
        } else if (s[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string fnv1a_hex64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << h;
    return oss.str();
}

void load_dotenv_file(const fs::path& p, std::unordered_map<std::string, std::string>& kv) {
    std::ifstream in(p);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        std::string t = trim_s(line);
        if (t.empty() || t[0] == '#') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim_s(t.substr(0, eq));
        std::string v = trim_s(t.substr(eq + 1));
        if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') || (v.front() == '\'' && v.back() == '\''))) {
            v = v.substr(1, v.size() - 2);
        }
        if (!kv.count(k) || kv[k].empty()) kv[k] = v;
    }
}

/** 192-bit random per-launch secret: only our own app WebView may talk to the engine. */
std::string make_session_token() {
    unsigned char buf[24]{};
    bool ok = false;
#ifdef _WIN32
    ok = (BCryptGenRandom(nullptr, buf, sizeof(buf), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0);
#else
    std::ifstream ur("/dev/urandom", std::ios::binary);
    if (ur && ur.read(reinterpret_cast<char*>(buf), sizeof(buf))) ok = true;
#endif
    if (!ok) {
        std::mt19937_64 rng(std::random_device{}() ^
                            static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
        for (auto& b : buf) b = static_cast<unsigned char>(rng());
    }
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(48);
    for (unsigned char b : buf) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 15]);
    }
    return out;
}

std::string random_id(size_t len = 12) {
    static thread_local std::mt19937_64 rng(
        std::random_device{}() ^
        static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
    static const char kHex[] = "0123456789abcdef";
    std::string out(len, '0');
    for (size_t i = 0; i < len; ++i) out[i] = kHex[rng() & 15];
    return out;
}

std::string iso_now_utc() {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm gmt{};
#ifdef _WIN32
    gmtime_s(&gmt, &t);
#else
    gmtime_r(&t, &gmt);
#endif
    std::ostringstream oss;
    oss << std::put_time(&gmt, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

bool valid_safe_id(const std::string& id) {
    if (id.empty() || id.size() > 80 || id.find("..") != std::string::npos) return false;
    for (unsigned char c : id) {
        if (!std::isalnum(c) && c != '_' && c != '-' && c != '.') return false;
    }
    return true;
}

double process_ram_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return std::round((static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0)) * 10.0) / 10.0;
    }
    return 0.0;
#else
    std::ifstream f("/proc/self/statm");
    unsigned long long size = 0, resident = 0;
    if (f >> size >> resident) {
        long page_sz = sysconf(_SC_PAGESIZE);
        if (page_sz <= 0) page_sz = 4096;
        double mb = (static_cast<double>(resident) * static_cast<double>(page_sz)) / (1024.0 * 1024.0);
        return std::round(mb * 10.0) / 10.0;
    }
    return 0.0;
#endif
}

uint64_t dir_size_bytes(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) return 0;
    uint64_t total = 0;
    for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec)) total += entry.file_size(ec);
    }
    return total;
}

struct CleanupResult {
    int deleted_pages = 0;
    uint64_t freed_bytes = 0;
    double freed_mb() const {
        return std::round((static_cast<double>(freed_bytes) / (1024.0 * 1024.0)) * 100.0) / 100.0;
    }
};

// -------------------- Disk JSON Storage --------------------
class Storage {
public:
    explicit Storage(fs::path root) : root_(std::move(root)) {}

    fs::path page_dir(const std::string& page_id) const { return root_ / "pages" / page_id; }
    fs::path book_dir(const std::string& book_id) const { return root_ / "books" / book_id; }
    fs::path cast_path(const std::string& series_id) const { return root_ / "casts" / (series_id + ".json"); }
    fs::path collection_path(const std::string& col_id) const { return root_ / "collections" / (col_id + ".json"); }
    fs::path collections_dir() const { return root_ / "collections"; }
    fs::path previews_dir() const { return root_ / "voice_previews"; }

    void save_json(const fs::path& p, const json& j) {
        std::lock_guard<std::mutex> lk(mu_);
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        fs::path tmp = p;
        tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary);
            out << j.dump();
        }
        fs::rename(tmp, p, ec);
        if (ec) {
            fs::remove(p, ec);
            fs::rename(tmp, p, ec);
        }
    }

    std::optional<json> load_json(const fs::path& p) {
        std::lock_guard<std::mutex> lk(mu_);
        std::ifstream in(p, std::ios::binary);
        if (!in) return std::nullopt;
        try {
            return json::parse(in);
        } catch (...) {
            return std::nullopt;
        }
    }

    void save_page(const PageDoc& doc) { save_json(page_dir(doc.page_id) / "page.json", json(doc)); }
    std::optional<PageDoc> load_page(const std::string& page_id) {
        if (!valid_safe_id(page_id)) return std::nullopt;
        auto j = load_json(page_dir(page_id) / "page.json");
        if (!j) return std::nullopt;
        return j->get<PageDoc>();
    }

    uint64_t delete_page_dir(const std::string& page_id) {
        if (!valid_safe_id(page_id)) return 0;
        std::lock_guard<std::mutex> lk(mu_);
        fs::path p = page_dir(page_id);
        uint64_t bytes = dir_size_bytes(p);
        std::error_code ec;
        fs::remove_all(p, ec);
        return bytes;
    }

    void save_book(const BookDoc& doc) { save_json(book_dir(doc.book_id) / "book.json", json(doc)); }
    std::optional<BookDoc> load_book(const std::string& book_id) {
        if (!valid_safe_id(book_id)) return std::nullopt;
        auto j = load_json(book_dir(book_id) / "book.json");
        if (!j) return std::nullopt;
        return j->get<BookDoc>();
    }

    int count_parsed_pages(const BookDoc& book) {
        int done = 0;
        for (const auto& [_, pid] : book.page_ids) {
            auto p = load_page(pid);
            if (p && p->script_status == "done") ++done;
        }
        return done;
    }

    CleanupResult purge_book_phases(const std::string& book_id) {
        CleanupResult res;
        auto book = load_book(book_id);
        if (!book) return res;
        for (const auto& [_, pid] : book->page_ids) {
            res.freed_bytes += delete_page_dir(pid);
            ++res.deleted_pages;
        }
        book->page_ids.clear();
        save_book(*book);
        return res;
    }

    Cast load_cast(const std::string& series_id) {
        Cast c;
        c.series_id = series_id;
        if (!valid_safe_id(series_id)) return c;
        auto j = load_json(cast_path(series_id));
        if (j) return j->get<Cast>();
        return c;
    }
    void save_cast(const Cast& c) { save_json(cast_path(c.series_id), json(c)); }
    void delete_cast(const std::string& series_id) {
        std::lock_guard<std::mutex> lk(mu_);
        std::error_code ec;
        fs::remove(cast_path(series_id), ec);
    }

    void save_collection(const CollectionDoc& c) { save_json(collection_path(c.collection_id), json(c)); }
    std::optional<CollectionDoc> load_collection(const std::string& col_id) {
        if (!valid_safe_id(col_id)) return std::nullopt;
        auto j = load_json(collection_path(col_id));
        if (!j) return std::nullopt;
        return j->get<CollectionDoc>();
    }
    void delete_collection(const std::string& col_id) {
        if (!valid_safe_id(col_id)) return;
        std::lock_guard<std::mutex> lk(mu_);
        std::error_code ec;
        fs::remove(collection_path(col_id), ec);
    }
    std::vector<CollectionDoc> list_collections() {
        std::vector<CollectionDoc> out;
        std::error_code ec;
        if (!fs::exists(collections_dir(), ec)) return out;
        std::vector<fs::path> files;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (const auto& e : fs::directory_iterator(collections_dir(), ec)) {
                if (e.is_regular_file(ec) && e.path().extension() == ".json") files.push_back(e.path());
            }
        }
        for (const auto& f : files) {
            if (auto j = load_json(f)) {
                try { out.push_back(j->get<CollectionDoc>()); } catch (...) {}
            }
        }
        std::sort(out.begin(), out.end(), [](const CollectionDoc& a, const CollectionDoc& b) {
            return a.updated_at > b.updated_at;
        });
        return out;
    }

private:
    fs::path root_;
    std::mutex mu_;
};

std::pair<PanelScript, std::vector<std::string>> postprocess_panel(const PanelScript& raw, int panel_index, Cast& cast) {
    PanelScript ps;
    ps.panel_index = panel_index;
    ps.panel_mood = raw.panel_mood.empty() ? "neutral" : trim_s(raw.panel_mood);
    ps.panel_ambience = raw.panel_ambience.empty() ? "quiet_indoor" : trim_s(raw.panel_ambience);
    ps.sfx_events = raw.sfx_events;

    std::vector<std::string> new_members;
    for (const auto& ln : raw.lines) {
        std::string txt = trim_s(ln.text);
        if (txt.empty()) continue;
        std::string spk = normalize_speaker(ln.speaker, ln.type);
        auto [member, created] = ensure_member(cast, spk, trim_s(ln.speaker_archetype), panel_index);
        member->line_count += 1;
        if (created) new_members.push_back(member->name);

        ScriptLine out;
        out.speaker = member->name;
        out.speaker_archetype = !ln.speaker_archetype.empty() ? trim_s(ln.speaker_archetype) : member->archetype;
        out.type = ln.type.empty() ? "dialogue" : ln.type;
        out.text = txt;
        std::string emo = to_lower_s(trim_s(ln.emotion));
        size_t sp = emo.find(' ');
        if (sp != std::string::npos) emo = emo.substr(0, sp);
        out.emotion = emo.empty() ? "neutral" : emo;
        out.intensity = std::round(std::clamp(ln.intensity, 0.0, 1.0) * 100.0) / 100.0;
        out.delivery = trim_s(ln.delivery);
        if (ln.sfx_cue && !ln.sfx_cue->empty() && *ln.sfx_cue != "null" && *ln.sfx_cue != "none") {
            out.sfx_cue = *ln.sfx_cue;
        }
        ps.lines.push_back(std::move(out));
    }
    return {ps, new_members};
}

PageDoc create_page_from_bgr(Storage& store, const ImageBGR& img, const std::string& filename,
                             const std::string& direction, const std::string& series) {
    std::string pid = random_id(12);
    fs::path pdir = store.page_dir(pid);
    std::error_code ec;
    fs::create_directories(pdir / "panels", ec);
    save_jpeg(img, (pdir / "page.jpg").string(), 95);

    std::vector<Panel> panels;
    auto layout = run_panel_pipeline(img, direction, (pdir / "panels").string(),
                                     "/files/pages/" + pid + "/panels", panels);

    PageDoc doc;
    doc.page_id = pid;
    doc.series_id = series;
    doc.filename = filename;
    doc.width = layout.width;
    doc.height = layout.height;
    doc.reading_direction = direction;
    doc.is_spread = layout.is_spread;
    doc.detector = layout.detector;
    doc.image_url = "/files/pages/" + pid + "/page.jpg";
    doc.panels = std::move(panels);
    doc.created_at = iso_now_utc();
    store.save_page(doc);
    return doc;
}

std::mutex g_book_open_mu;

PageDoc open_book_page_sync(Storage& store, BookDoc& book, int page_index, const std::string& direction) {
    if (page_index < 0 || page_index >= book.page_count) {
        throw std::out_of_range("page_index out of range");
    }
    {
        std::lock_guard<std::mutex> lk(g_book_open_mu);
        if (auto fresh = store.load_book(book.book_id)) book = *fresh;
        auto it = book.page_ids.find(page_index);
        if (it != book.page_ids.end()) {
            if (auto existing = store.load_page(it->second)) {
                if (existing->reading_direction == direction) return *existing;
                fs::path pdir = store.page_dir(existing->page_id);
                ImageBGR img = decode_image_file((pdir / "page.jpg").string());
                if (!img.empty()) {
                    std::vector<Panel> panels;
                    auto layout = run_panel_pipeline(img, direction, (pdir / "panels").string(),
                                                     "/files/pages/" + existing->page_id + "/panels", panels);
                    existing->reading_direction = direction;
                    existing->is_spread = layout.is_spread;
                    existing->detector = layout.detector;
                    existing->panels = std::move(panels);
                    existing->scripts.clear();
                    existing->script_status = "none";
                    store.save_page(*existing);
                    return *existing;
                }
            }
        }
    }

    ImageBGR img;
    if (book.kind == "web") {
        if (page_index >= static_cast<int>(book.web_image_urls.size())) {
            throw std::out_of_range("web page index out of range");
        }
        img = fetch_web_page_image(book.web_image_urls[page_index], book.source_url);
    } else {
        fs::path src = store.book_dir(book.book_id) / ("source." + book.kind);
        if (!fs::exists(src)) throw std::runtime_error("book source archive missing");
        if (book.kind == "cbz") {
            img = extract_cbz_page(src.string(), book.entries[page_index]);
        } else {
            img = render_pdf_page(src.string(), page_index);
        }
    }
    if (img.empty()) throw std::runtime_error("Failed to load page " + std::to_string(page_index + 1));

    std::string page_name = book.title + " — p." + std::to_string(page_index + 1);
    PageDoc doc = create_page_from_bgr(store, img, page_name, direction, book.series_id);

    {
        std::lock_guard<std::mutex> lk(g_book_open_mu);
        if (auto fresh = store.load_book(book.book_id)) book = *fresh;
        book.page_ids[page_index] = doc.page_id;
        book.reading_direction = direction;
        store.save_book(book);
    }
    return doc;
}

class PreparseManager {
public:
    PreparseManager(Storage& store, std::atomic<int>& fg_busy, int max_ahead = 0)
        : store_(store), fg_busy_(fg_busy), max_ahead_(max_ahead) {
        worker_ = std::thread([this]() { run_loop(); });
    }
    ~PreparseManager() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            shutdown_ = true;
            ++generation_;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    void schedule(const std::string& book_id, int current_page, bool enabled = true) {
        std::lock_guard<std::mutex> lk(mu_);
        enabled_ = enabled;
        if (!enabled) {
            ++generation_;
            return;
        }
        target_book_id_ = book_id;
        start_page_ = std::max(0, current_page);
        ++generation_;
        cv_.notify_all();
    }

    void cancel_book(const std::string& book_id) {
        std::unique_lock<std::mutex> lk(mu_);
        if (target_book_id_ == book_id) {
            target_book_id_.clear();
            ++generation_;
        }
        cv_.notify_all();
        done_cv_.wait(lk, [&]() { return active_book_id_ != book_id; });
    }

    json status_for(const std::string& book_id) {
        auto book = store_.load_book(book_id);
        int total = book ? book->page_count : 0;
        int parsed = book ? store_.count_parsed_pages(*book) : 0;
        std::lock_guard<std::mutex> lk(mu_);
        bool is_running = (active_book_id_ == book_id && working_);
        int cur_p = is_running ? active_page_ : -1;
        return {
            {"book_id", book_id},
            {"total_pages", total},
            {"parsed_pages", parsed},
            {"running", is_running},
            {"current_page", cur_p},
            {"enabled", enabled_},
            {"complete", total > 0 && parsed >= total},
        };
    }

private:
    void run_loop() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#else
        setpriority(PRIO_PROCESS, 0, 8);
#endif
        uint64_t seen_gen = 0;

        while (true) {
            std::string bid;
            int start_p = 0;
            {
                std::unique_lock<std::mutex> lk(mu_);
                working_ = false;
                active_book_id_.clear();
                active_page_ = -1;
                done_cv_.notify_all();

                cv_.wait(lk, [&]() { return shutdown_ || (enabled_ && !target_book_id_.empty() && generation_ != seen_gen); });
                if (shutdown_) return;
                seen_gen = generation_;
                bid = target_book_id_;
                start_p = start_page_;
                active_book_id_ = bid;
                working_ = true;
            }

            auto book_opt = store_.load_book(bid);
            if (!book_opt || book_opt->page_count <= 0) continue;
            BookDoc book = *book_opt;

            std::vector<int> order;
            order.reserve(book.page_count);
            const int ahead_limit = max_ahead_ > 0 ? std::min(book.page_count, start_p + 1 + max_ahead_) : book.page_count;
            for (int i = start_p + 1; i < ahead_limit; ++i) order.push_back(i);
            if (max_ahead_ <= 0) {
                for (int i = 0; i <= std::min(start_p, book.page_count - 1); ++i) order.push_back(i);
            }

            for (int idx : order) {
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (shutdown_ || !enabled_ || generation_ != seen_gen || target_book_id_ != bid) break;
                    active_page_ = idx;
                }
                while (fg_busy_.load() > 0) {
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        if (shutdown_ || !enabled_ || generation_ != seen_gen) break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(60));
                }
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (shutdown_ || !enabled_ || generation_ != seen_gen) break;
                }

                auto cur_book = store_.load_book(bid);
                if (!cur_book) break;
                auto pit = cur_book->page_ids.find(idx);
                if (pit != cur_book->page_ids.end()) {
                    auto pdoc = store_.load_page(pit->second);
                    if (pdoc && pdoc->script_status == "done") continue;
                }

                try {
                    PageDoc doc = open_book_page_sync(store_, *cur_book, idx, cur_book->reading_direction);
                    if (doc.script_status == "done") continue;

                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        if (shutdown_ || !enabled_ || generation_ != seen_gen) break;
                    }

                    fs::path pdir = store_.page_dir(doc.page_id);
                    ImageBGR page_bgr = decode_image_file((pdir / "page.jpg").string());
                    if (page_bgr.empty()) continue;

                    Cast cast = store_.load_cast(doc.series_id);
                    std::vector<PanelScript> scripts;
                    scripts.reserve(doc.panels.size());
                    run_ocr_page_streaming(page_bgr, doc.panels, doc.reading_direction, [&](const PanelScript& raw) {
                        auto [ps, _] = postprocess_panel(raw, raw.panel_index, cast);
                        scripts.push_back(std::move(ps));
                    });

                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        if (shutdown_ || generation_ != seen_gen || target_book_id_ != bid) break;
                    }

                    doc.scripts = std::move(scripts);
                    doc.script_status = "done";
                    doc.vlm_mode = "ocr";
                    store_.save_page(doc);
                    store_.save_cast(cast);
                    std::cout << "[Preparse] " << cur_book->title << " p." << (idx + 1) << "/" << cur_book->page_count
                              << " ready (" << doc.panels.size() << " panels)\n" << std::flush;
                } catch (const std::exception& e) {
                    std::cerr << "[Preparse] Skip p." << (idx + 1) << ": " << e.what() << "\n";
                }
            }
        }
    }

    Storage& store_;
    std::atomic<int>& fg_busy_;
    int max_ahead_ = 0;
    std::mutex mu_;
    std::condition_variable cv_;
    std::condition_variable done_cv_;
    std::thread worker_;
    bool shutdown_ = false;
    bool enabled_ = true;
    bool working_ = false;
    std::string target_book_id_;
    std::string active_book_id_;
    int start_page_ = 0;
    int active_page_ = -1;
    uint64_t generation_ = 0;
};

struct FgGuard {
    std::atomic<int>& c;
    explicit FgGuard(std::atomic<int>& x) : c(x) { c.fetch_add(1); }
    ~FgGuard() { c.fetch_sub(1); }
};

void send_json(httplib::Response& res, const json& j, int status = 200) {
    res.status = status;
    res.set_content(j.dump(), "application/json; charset=utf-8");
}

void send_error(httplib::Response& res, int status, const std::string& detail) {
    send_json(res, {{"detail", detail}}, status);
}

bool send_file_bytes(httplib::Response& res, const fs::path& path, const std::string& mime,
                     const std::string& cache_control = "") {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!cache_control.empty()) res.set_header("Cache-Control", cache_control);
    res.set_content(std::move(body), mime);
    return true;
}

std::string sse_frame(const std::string& event, const json& payload) {
    return "event: " + event + "\ndata: " + payload.dump() + "\n\n";
}

json enrich_collection_json(Storage&, PreparseManager& preparser, const CollectionDoc& col) {
    json j = json(col);
    for (size_t i = 0; i < col.chapters.size(); ++i) {
        const auto& ch = col.chapters[i];
        auto st = preparser.status_for(ch.book_id);
        j["chapters"][i]["parsed_pages"] = st["parsed_pages"];
        j["chapters"][i]["preparse_running"] = st["running"];
    }
    return j;
}

BookDoc create_uploaded_book(Storage& store, const std::string& fname, const std::string& bytes,
                             const std::string& dir, const std::string& series_override, bool pdf_ready) {
    std::string ext = to_lower_s(fs::path(fname).extension().string());
    std::string kind;
    if (ext == ".cbz") kind = "cbz";
    else if (ext == ".pdf") kind = "pdf";
    else throw std::runtime_error("Unsupported archive format; upload a .pdf or .cbz file");
    if (kind == "pdf" && !pdf_ready) throw std::runtime_error("PDF engine not available");

    std::string bid = random_id(12);
    fs::path bdir = store.book_dir(bid);
    std::error_code ec;
    fs::create_directories(bdir, ec);
    fs::path src = bdir / ("source." + kind);
    {
        std::ofstream out(src, std::ios::binary);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }

    std::vector<std::string> entries;
    int page_count = 0;
    try {
        if (kind == "cbz") {
            entries = inspect_cbz(src.string());
            page_count = static_cast<int>(entries.size());
        } else {
            page_count = inspect_pdf(src.string());
        }
        if (page_count <= 0) throw std::runtime_error("Archive contains no readable manga pages");
    } catch (...) {
        fs::remove(src, ec);
        throw;
    }

    std::string title = fs::path(fname).stem().string();
    if (title.empty()) title = "Manga";
    std::string series = (!series_override.empty() && series_override != "default" && valid_safe_id(series_override))
                             ? series_override
                             : slugify_series(title, "book_" + bid);

    BookDoc book;
    book.book_id = bid;
    book.series_id = series;
    book.title = title;
    book.filename = fname;
    book.kind = kind;
    book.page_count = page_count;
    book.reading_direction = dir;
    book.entries = std::move(entries);
    book.created_at = iso_now_utc();
    store.save_book(book);
    return book;
}

std::string mask_api_key(const std::string& k) {
    if (k.empty()) return "";
    if (k.size() <= 8) return "••••••••";
    return k.substr(0, 4) + "••••" + k.substr(k.size() - 4);
}

std::string synthesize_android_tts_cached(const ScriptLine& line, const CastMember& member, const fs::path& out_dir) {
    if (!platform_hooks().android_tts_to_wav) {
        throw std::runtime_error("Android native TTS bridge unavailable");
    }
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    std::string spoken = prepare_spoken_text(line.text);
    std::ostringstream key_ss;
    key_ss << "android_tts_v1|" << member.voice_id << "|" << member.gender << "|" << member.age_group
           << "|" << line.emotion << "|" << std::fixed << std::setprecision(2) << line.intensity << "|" << spoken;
    std::string key = fnv1a_hex64(key_ss.str());
    fs::path out_path = out_dir / (key + ".wav");
    if (fs::exists(out_path, ec) && fs::file_size(out_path, ec) > 44) return out_path.string();

    bool ok = platform_hooks().android_tts_to_wav(spoken, member.gender, member.age_group, line.emotion,
                                                  line.intensity, out_path.string());
    if (!ok || !fs::exists(out_path, ec)) {
        throw std::runtime_error("Android TextToSpeech synthesis failed");
    }
    return out_path.string();
}

}  // namespace

EngineConfig build_default_engine_config(const fs::path& data_root, bool require_token, bool is_mobile) {
    std::unordered_map<std::string, std::string> env;
    for (const auto& cand : {
             data_root / ".env",
             exe_dir() / ".env",
             exe_dir().parent_path() / ".env",
             exe_dir().parent_path().parent_path() / "backend" / ".env",
             fs::current_path() / ".env",
             fs::current_path() / "backend" / ".env",
         }) {
        std::error_code ec;
        if (!cand.empty() && fs::exists(cand, ec)) load_dotenv_file(cand, env);
    }
    auto get_var = [&](const char* key, const std::string& def) -> std::string {
        if (const char* v = std::getenv(key); v && *v) return std::string(v);
        auto it = env.find(key);
        if (it != env.end() && !it->second.empty()) return it->second;
        return def;
    };

    EngineConfig c;
    c.host = get_var("HOST", "127.0.0.1");
    c.port = require_token ? 0 : 8080;
    if (!require_token) {
        try { c.port = std::stoi(get_var("PORT", "8080")); } catch (...) { c.port = 8080; }
    }
    c.require_token = require_token;
    c.is_mobile = is_mobile;
    c.gemini_api_key = get_var("GEMINI_API_KEY", "");
    c.gemini_model = get_var("GEMINI_MODEL", "gemini-2.5-flash");
    c.gemini_tts_model = get_var("GEMINI_TTS_MODEL", "gemini-2.5-flash-preview-tts");
    c.vlm_mode = to_lower_s(get_var("VLM_MODE", "auto"));
    c.tts_mode = to_lower_s(get_var("TTS_MODE", "auto"));
    c.script_language = get_var("SCRIPT_LANGUAGE", "English");

    c.ui_html_path = find_resource({"ui/index.html", "cpp/ui/index.html"});
    c.ui_dir = c.ui_html_path.empty() ? fs::path{} : c.ui_html_path.parent_path();
    c.data_root = data_root;
    c.data_dir = c.data_root / "data";

    // Apply persisted UI settings.json if present (overrides .env for in-app settings!)
    std::error_code ec;
    fs::path settings_path = c.data_root / "settings.json";
    if (fs::exists(settings_path, ec)) {
        try {
            std::ifstream in(settings_path, std::ios::binary);
            json sj = json::parse(in);
            if (sj.contains("gemini_api_key") && sj["gemini_api_key"].is_string()) {
                c.gemini_api_key = trim_s(sj["gemini_api_key"].get<std::string>());
            }
            if (sj.contains("vlm_mode") && sj["vlm_mode"].is_string()) c.vlm_mode = to_lower_s(sj["vlm_mode"].get<std::string>());
            if (sj.contains("tts_mode") && sj["tts_mode"].is_string()) c.tts_mode = to_lower_s(sj["tts_mode"].get<std::string>());
            if (sj.contains("gemini_model") && sj["gemini_model"].is_string() && !sj["gemini_model"].get<std::string>().empty()) {
                c.gemini_model = sj["gemini_model"].get<std::string>();
            }
            if (sj.contains("gemini_tts_model") && sj["gemini_tts_model"].is_string() && !sj["gemini_tts_model"].get<std::string>().empty()) {
                c.gemini_tts_model = sj["gemini_tts_model"].get<std::string>();
            }
            if (sj.contains("script_language") && sj["script_language"].is_string() && !sj["script_language"].get<std::string>().empty()) {
                c.script_language = sj["script_language"].get<std::string>();
            }
        } catch (...) {}
    }

    fs::create_directories(c.data_dir / "pages", ec);
    fs::create_directories(c.data_dir / "books", ec);
    fs::create_directories(c.data_dir / "casts", ec);
    fs::create_directories(c.data_dir / "collections", ec);
    fs::create_directories(c.data_dir / "voice_previews", ec);
    return c;
}

struct EngineServer::Impl {
    EngineConfig cfg;
    std::mutex cfg_mu;
    std::unique_ptr<Storage> store;
    std::atomic<int> fg_busy{0};
    std::unique_ptr<PreparseManager> preparser;
    std::unique_ptr<GeminiClient> gemini;
    httplib::Server svr;
    std::thread server_thr;
    std::atomic<bool> running{false};
    std::atomic<bool> warmup_done{false};
    bool pdf_ready = false;
    int bound_port = 0;
    std::string session_token;

    std::string effective_vlm_mode() {
        std::lock_guard<std::mutex> lk(cfg_mu);
        if ((cfg.vlm_mode == "gemini" || cfg.vlm_mode == "auto") && gemini->enabled()) return "gemini";
        return "ocr";
    }

    std::string effective_tts_mode() {
        std::string mode;
        {
            std::lock_guard<std::mutex> lk(cfg_mu);
            mode = cfg.tts_mode;
        }
        if (mode == "browser") return "browser";
        if ((mode == "gemini" || mode == "auto") && gemini->enabled()) return "gemini";
        if ((mode == "kokoro" || mode == "auto") && KokoroTTS::instance().available()) return "kokoro";
        if ((mode == "android" || mode == "auto" || mode == "kokoro") && platform_hooks().android_tts_to_wav) {
            return "android";
        }
        return "browser";
    }

    void save_settings_file() {
        json sj;
        fs::path p;
        {
            std::lock_guard<std::mutex> lk(cfg_mu);
            p = cfg.data_root / "settings.json";
            sj = {
                {"gemini_api_key", cfg.gemini_api_key},
                {"vlm_mode", cfg.vlm_mode},
                {"tts_mode", cfg.tts_mode},
                {"gemini_model", cfg.gemini_model},
                {"gemini_tts_model", cfg.gemini_tts_model},
                {"script_language", cfg.script_language},
            };
        }
        store->save_json(p, sj);
    }

    void warmup_async() {
        warmup_done = false;
        std::thread([this]() {
            auto w0 = std::chrono::steady_clock::now();
            OrtRuntime::instance().init();
            init_local_ocr();
            init_panel_vision();
            KokoroTTS::instance().init();
            warmup_done = true;
            auto wms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - w0).count();
            std::cout << "[MangaLore] Models warm in " << wms << " ms (tier=" << sysinfo().tier_name()
                      << ", RAM=" << process_ram_mb() << " MB)\n" << std::flush;
        }).detach();
    }
};

EngineServer::EngineServer() : impl_(std::make_unique<Impl>()) {}
EngineServer::~EngineServer() { stop(); }

bool EngineServer::start(const EngineConfig& cfg_in) {
    if (impl_->running.load()) return true;
    impl_->cfg = cfg_in;
    auto& cfg = impl_->cfg;
    const SysInfo& hw = sysinfo();

    const int preparse_ahead = cfg.is_mobile
                                   ? (hw.tier == PerfTier::Low ? 1 : 3)
                                   : (hw.tier == PerfTier::Low ? 2 : (hw.tier == PerfTier::Mid ? 5 : 0));

    impl_->store = std::make_unique<Storage>(cfg.data_dir);
    impl_->preparser = std::make_unique<PreparseManager>(*impl_->store, impl_->fg_busy, preparse_ahead);
    impl_->gemini = std::make_unique<GeminiClient>(cfg.gemini_api_key, cfg.gemini_model, cfg.gemini_tts_model, cfg.script_language);

#ifdef _WIN32
    fs::path pdfium_dll = find_resource({"pdfium.dll", "third_party/pdfium/pdfium.dll", "cpp/third_party/pdfium/pdfium.dll"});
    impl_->pdf_ready = !pdfium_dll.empty() && init_pdfium(pdfium_dll.string());
#else
    impl_->pdf_ready = init_pdfium("");
#endif

    impl_->session_token = make_session_token();
    auto& svr = impl_->svr;
    auto& store = *impl_->store;
    auto& preparser = *impl_->preparser;
    auto& gemini = *impl_->gemini;
    auto& fg_busy = impl_->fg_busy;
    const std::string session_token = impl_->session_token;

    svr.set_payload_max_length(cfg.max_book_upload_mb * 1024 * 1024);
    svr.set_read_timeout(120, 0);
    svr.set_write_timeout(300, 0);

    if (cfg.require_token) {
        svr.set_pre_routing_handler([session_token](const httplib::Request& req, httplib::Response& res) {
            auto has_valid_token = [&]() -> bool {
                if (req.has_param("t") && req.get_param_value("t") == session_token) return true;
                if (req.has_header("X-MangaLore-Token") && req.get_header_value("X-MangaLore-Token") == session_token) return true;
                if (req.has_header("Cookie")) {
                    std::string ck = req.get_header_value("Cookie");
                    if (ck.find("ml_tok=" + session_token) != std::string::npos) return true;
                }
                return false;
            };
            if (req.path == "/" || req.path.rfind("/assets/", 0) == 0 || has_valid_token()) {
                return httplib::Server::HandlerResponse::Unhandled;
            }
            res.status = 403;
            res.set_content(R"({"detail":"Forbidden"})", "application/json");
            return httplib::Server::HandlerResponse::Handled;
        });
    } else {
        svr.set_default_headers({
            {"Access-Control-Allow-Origin", "*"},
            {"Access-Control-Allow-Methods", "GET, POST, PUT, PATCH, DELETE, OPTIONS"},
            {"Access-Control-Allow-Headers", "Content-Type, Authorization"},
        });
        svr.Options(R"(/.*)", [](const httplib::Request&, httplib::Response& res) { res.status = 204; });
    }

    svr.set_mount_point("/files", cfg.data_dir.string());
    if (!cfg.ui_dir.empty() && fs::exists(cfg.ui_dir / "assets")) {
        svr.set_mount_point("/assets", (cfg.ui_dir / "assets").string());
    }

    // ---------------- UI Entry ----------------
    svr.Get("/", [this, session_token](const httplib::Request& req, httplib::Response& res) {
        if (impl_->cfg.require_token) {
            if (req.has_param("t") && req.get_param_value("t") == session_token) {
                res.set_header("Set-Cookie", "ml_tok=" + session_token + "; Path=/; HttpOnly; SameSite=Strict");
            } else if (!req.has_header("Cookie") ||
                       req.get_header_value("Cookie").find("ml_tok=" + session_token) == std::string::npos) {
                res.status = 403;
                res.set_content("MangaLore App only.", "text/plain");
                return;
            }
        }
        if (!impl_->cfg.ui_html_path.empty() &&
            send_file_bytes(res, impl_->cfg.ui_html_path, "text/html; charset=utf-8", "no-cache")) {
            return;
        }
        send_json(res, {{"app", "MangaLore C++20 Engine"}, {"health", "/api/health"}});
    });

    // ---------------- Health, Hardware Tier, Settings & Models ----------------
    svr.Get("/api/health", [this, &hw](const httplib::Request&, httplib::Response& res) {
        std::string vm = impl_->effective_vlm_mode();
        std::string tm = impl_->effective_tts_mode();
        std::string vlm_model = (vm == "gemini") ? impl_->gemini->vlm_model() : "pp-ocrv5-cpp";
        std::string tts_model = (tm == "gemini") ? impl_->gemini->tts_model()
                                : (tm == "kokoro") ? "kokoro-82m-int8-cpp"
                                : (tm == "android") ? "android-native-tts"
                                : "web-speech-api";
        send_json(res, {
            {"status", "ok"},
            {"engine", impl_->cfg.is_mobile ? "cpp20-android-ndk" : "cpp20-native"},
            {"desktop_mode", impl_->cfg.require_token && !impl_->cfg.is_mobile},
            {"mobile_mode", impl_->cfg.is_mobile},
            {"hw_tier", hw.tier_name()},
            {"hw_cores", hw.logical_cores},
            {"hw_ram_gb", std::round((static_cast<double>(hw.ram_mb) / 1024.0) * 10.0) / 10.0},
            {"panel_detector", "cpp_native"},
            {"panel_detector_requested", "cpp_native"},
            {"panel_detector_error", nullptr},
            {"vlm_mode", vm},
            {"vlm_model", vlm_model},
            {"tts_mode", tm},
            {"tts_model", tts_model},
            {"pdf_ready", impl_->pdf_ready},
            {"models_warm", impl_->warmup_done.load()},
            {"kokoro_ready", KokoroTTS::instance().available()},
            {"vision_ready", !find_resource({"models/wd_vit_v3/model.int8.onnx", "models/wd_vit_v3/model.onnx"}).empty()},
            {"jp_sfx_ready", japanese_sfx_ocr_available()},
            {"ram_mb", process_ram_mb()},
        });
    });

    svr.Get("/api/settings", [this](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lk(impl_->cfg_mu);
        send_json(res, {
            {"gemini_api_key_set", !impl_->cfg.gemini_api_key.empty()},
            {"gemini_api_key_masked", mask_api_key(impl_->cfg.gemini_api_key)},
            {"vlm_mode", impl_->cfg.vlm_mode},
            {"tts_mode", impl_->cfg.tts_mode},
            {"gemini_model", impl_->cfg.gemini_model},
            {"gemini_tts_model", impl_->cfg.gemini_tts_model},
            {"script_language", impl_->cfg.script_language},
        });
    });

    svr.Put("/api/settings", [this](const httplib::Request& req, httplib::Response& res) {
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }
        {
            std::lock_guard<std::mutex> lk(impl_->cfg_mu);
            if (body.contains("gemini_api_key") && body["gemini_api_key"].is_string()) {
                impl_->cfg.gemini_api_key = trim_s(body["gemini_api_key"].get<std::string>());
            }
            if (body.contains("vlm_mode") && body["vlm_mode"].is_string()) {
                std::string v = to_lower_s(trim_s(body["vlm_mode"].get<std::string>()));
                if (v == "auto" || v == "gemini" || v == "ocr") impl_->cfg.vlm_mode = v;
            }
            if (body.contains("tts_mode") && body["tts_mode"].is_string()) {
                std::string t = to_lower_s(trim_s(body["tts_mode"].get<std::string>()));
                if (t == "auto" || t == "gemini" || t == "kokoro" || t == "android" || t == "browser") impl_->cfg.tts_mode = t;
            }
            if (body.contains("gemini_model") && body["gemini_model"].is_string()) {
                std::string m = trim_s(body["gemini_model"].get<std::string>());
                if (!m.empty()) impl_->cfg.gemini_model = m;
            }
            if (body.contains("gemini_tts_model") && body["gemini_tts_model"].is_string()) {
                std::string m = trim_s(body["gemini_tts_model"].get<std::string>());
                if (!m.empty()) impl_->cfg.gemini_tts_model = m;
            }
            if (body.contains("script_language") && body["script_language"].is_string()) {
                std::string l = trim_s(body["script_language"].get<std::string>());
                if (!l.empty()) impl_->cfg.script_language = l;
            }
            impl_->gemini->reconfigure(impl_->cfg.gemini_api_key, impl_->cfg.gemini_model,
                                       impl_->cfg.gemini_tts_model, impl_->cfg.script_language);
        }
        impl_->save_settings_file();
        send_json(res, {
            {"ok", true},
            {"vlm_mode", impl_->effective_vlm_mode()},
            {"tts_mode", impl_->effective_tts_mode()},
            {"gemini_api_key_set", impl_->gemini->enabled()},
        });
    });

    svr.Get("/api/models", [this](const httplib::Request&, httplib::Response& res) {
        if (platform_hooks().get_models_status_json) {
            try {
                json mj = json::parse(platform_hooks().get_models_status_json());
                mj["effective_vlm"] = impl_->effective_vlm_mode();
                mj["effective_tts"] = impl_->effective_tts_mode();
                return send_json(res, mj);
            } catch (...) {}
        }
        send_json(res, {
            {"packs", json::array({
                {{"id", "ocr_mobile"}, {"name", "PP-OCRv5 Mobile (English)"}, {"installed", !find_resource({"models/ocr/ch_PP-OCRv5_det_mobile.onnx"}).empty()}, {"bundled", true}},
                {{"id", "kokoro"}, {"name", "Kokoro-82M Anime Voices"}, {"installed", KokoroTTS::instance().available()}, {"bundled", false}},
                {{"id", "wd_vit"}, {"name", "WD-ViT-Tagger-v3 Gender & Scene"}, {"installed", !find_resource({"models/wd_vit_v3/model.int8.onnx", "models/wd_vit_v3/model.onnx"}).empty()}, {"bundled", false}},
                {{"id", "jp_sfx"}, {"name", "Japanese Katakana SFX OCR"}, {"installed", japanese_sfx_ocr_available()}, {"bundled", false}},
            })},
            {"effective_vlm", impl_->effective_vlm_mode()},
            {"effective_tts", impl_->effective_tts_mode()},
        });
    });

    svr.Post("/api/models/download", [](const httplib::Request& req, httplib::Response& res) {
        if (!platform_hooks().start_model_download) return send_error(res, 501, "Model downloads managed on mobile");
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }
        std::string pid = trim_s(body.value("pack_id", std::string{}));
        bool ok = platform_hooks().start_model_download(pid);
        send_json(res, {{"ok", ok}, {"pack_id", pid}}, ok ? 200 : 400);
    });

    svr.Post("/api/models/cancel", [](const httplib::Request& req, httplib::Response& res) {
        if (!platform_hooks().cancel_model_download) return send_error(res, 501, "Not supported");
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }
        std::string pid = trim_s(body.value("pack_id", std::string{}));
        bool ok = platform_hooks().cancel_model_download(pid);
        send_json(res, {{"ok", ok}, {"pack_id", pid}});
    });

    svr.Delete(R"(/api/models/([A-Za-z0-9_-]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!platform_hooks().delete_model_pack) return send_error(res, 501, "Not supported");
        std::string pid = req.matches[1];
        bool ok = platform_hooks().delete_model_pack(pid);
        reload_models();
        send_json(res, {{"ok", ok}, {"pack_id", pid}});
    });

    svr.Post("/api/models/reload", [this](const httplib::Request&, httplib::Response& res) {
        reload_models();
        send_json(res, {
            {"ok", true},
            {"vlm_mode", impl_->effective_vlm_mode()},
            {"tts_mode", impl_->effective_tts_mode()},
        });
    });

    // ---------------- Native Desktop Window Capture (Windows only) ----------------
#ifdef _WIN32
    svr.Get("/api/capture/windows", [](const httplib::Request&, httplib::Response& res) {
        auto wins = list_capture_windows();
        json arr = json::array();
        arr.push_back({{"id", "0"}, {"title", "Primary Monitor (Full Screen)"}, {"app", "Screen"},
                       {"width", GetSystemMetrics(SM_CXSCREEN)}, {"height", GetSystemMetrics(SM_CYSCREEN)},
                       {"browser", false}});
        for (const auto& w : wins) {
            arr.push_back({
                {"id", std::to_string(w.id)}, {"title", w.title}, {"app", w.app},
                {"width", w.width}, {"height", w.height}, {"browser", w.browser},
            });
        }
        send_json(res, arr);
    });

    svr.Get("/api/capture/thumb", [](const httplib::Request& req, httplib::Response& res) {
        uint64_t hwnd_id = 0;
        if (req.has_param("hwnd")) { try { hwnd_id = std::stoull(req.get_param_value("hwnd")); } catch (...) {} }
        int crop_top = -1;
        if (req.has_param("crop_top")) { try { crop_top = std::stoi(req.get_param_value("crop_top")); } catch (...) {} }
        std::string err;
        ImageBGR img = capture_window(hwnd_id, crop_top, &err);
        if (img.empty()) return send_error(res, 400, err.empty() ? "Capture failed" : err);

        ImageBGR tiny = resize_bgr_area(img, 16, 9);
        std::ostringstream sig;
        for (size_t i = 0; i < tiny.data.size(); i += 3) {
            int luma = (tiny.data[i] + tiny.data[i + 1] * 2 + tiny.data[i + 2]) >> 4;
            sig << std::hex << std::setw(2) << std::setfill('0') << luma;
        }
        int tw = std::min(360, img.width);
        int th = std::max(1, static_cast<int>(std::round(static_cast<double>(img.height) * tw / std::max(1, img.width))));
        ImageBGR thumb = resize_bgr_area(img, tw, th);
        auto jpg = encode_jpeg_memory(thumb, 72);
        res.set_header("Cache-Control", "no-store");
        res.set_header("X-Frame-Sig", sig.str());
        res.set_content(reinterpret_cast<const char*>(jpg.data()), jpg.size(), "image/jpeg");
    });

    svr.Post("/api/capture/read", [&](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }
        uint64_t hwnd_id = 0;
        if (body.contains("hwnd")) {
            try {
                if (body["hwnd"].is_string()) hwnd_id = std::stoull(body["hwnd"].get<std::string>());
                else if (body["hwnd"].is_number_unsigned()) hwnd_id = body["hwnd"].get<uint64_t>();
            } catch (...) {}
        }
        int crop_top = body.value("crop_top", -1);
        std::string dir = body.value("reading_direction", std::string("rtl"));
        if (dir != "rtl" && dir != "ltr") dir = "rtl";
        std::string series = trim_s(body.value("series_id", std::string("live_tab")));
        if (series.empty() || !valid_safe_id(series)) series = "live_tab";
        std::string prev_pid = trim_s(body.value("replace_page_id", std::string{}));

        std::string err;
        ImageBGR img = capture_window(hwnd_id, crop_top, &err);
        if (img.empty()) return send_error(res, 400, err.empty() ? "Capture failed" : err);

        PageDoc doc = create_page_from_bgr(store, img, "live_window_capture.jpg", dir, series);
        if (!prev_pid.empty() && prev_pid != doc.page_id) store.delete_page_dir(prev_pid);
        send_json(res, json(doc));
    });
#else
    svr.Get("/api/capture/windows", [](const httplib::Request&, httplib::Response& res) {
        send_json(res, json::array());
    });
#endif

    // ---------------- Voices Catalog & Audition ----------------
    svr.Get("/api/voices", [](const httplib::Request&, httplib::Response& res) {
        send_json(res, voices_catalog_json());
    });

    svr.Get(R"(/api/voices/([A-Za-z]+)/preview)", [this, &store, &gemini, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        std::string vid = req.matches[1];
        if (!is_known_voice(vid)) return send_error(res, 400, "unknown voice");
        std::string tm = impl_->effective_tts_mode();
        if (tm == "browser") return send_error(res, 409, "Server TTS disabled");
        try {
            std::string wav_path;
            CastMember m;
            m.name = vid; m.voice_id = vid; m.gender = voice_gender(vid); m.archetype = m.gender + " anime character";
            ScriptLine ln;
            ln.speaker = vid; ln.type = "dialogue"; ln.emotion = "excited"; ln.intensity = 0.75;
            ln.text = "Wait! Don't give up yet—we're pushing past our limits right here!";
            if (tm == "gemini") {
                wav_path = gemini.synthesize_tts_to_file(ln, m, store.previews_dir().string(), "energetic");
            } else if (tm == "kokoro") {
                wav_path = KokoroTTS::instance().preview_voice_to_file(vid, store.previews_dir().string());
            } else {
                wav_path = synthesize_android_tts_cached(ln, m, store.previews_dir());
            }
            if (!send_file_bytes(res, wav_path, "audio/wav", "public, max-age=86400")) {
                send_error(res, 500, "failed to read preview audio");
            }
        } catch (const std::exception& e) {
            send_error(res, 502, std::string("Voice preview failed: ") + e.what());
        }
    });

    // ---------------- Single Page / Live Browser Capture Upload ----------------
    svr.Post("/api/pages", [this, &store, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        if (!req.has_file("file")) return send_error(res, 400, "missing file");
        const auto& f = req.get_file_value("file");
        std::string dir = req.has_file("reading_direction") ? req.get_file_value("reading_direction").content : "rtl";
        if (dir != "rtl" && dir != "ltr") dir = "rtl";
        std::string series = req.has_file("series_id") ? trim_s(req.get_file_value("series_id").content) : "default";
        if (series.empty()) series = "default";
        if (!valid_safe_id(series)) return send_error(res, 400, "invalid series_id");

        std::string prev_pid = req.has_file("replace_page_id") ? trim_s(req.get_file_value("replace_page_id").content) : "";
        if (f.content.size() > impl_->cfg.max_upload_mb * 1024 * 1024) return send_error(res, 413, "File too large");
        ImageBGR img = decode_image_memory(reinterpret_cast<const uint8_t*>(f.content.data()), f.content.size());
        if (img.empty()) return send_error(res, 400, "Could not decode image (use PNG, JPG, or WebP)");

        PageDoc doc = create_page_from_bgr(store, img, f.filename.empty() ? "page.jpg" : f.filename, dir, series);
        if (!prev_pid.empty() && prev_pid != doc.page_id) store.delete_page_dir(prev_pid);
        send_json(res, json(doc));
    });

    svr.Post("/api/pages/sample", [&store, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        auto get_param = [&](const char* k, const std::string& def) -> std::string {
            if (req.has_file(k)) return req.get_file_value(k).content;
            if (req.has_param(k)) return req.get_param_value(k);
            return def;
        };
        std::string kind = get_param("kind", "single");
        std::string dir = get_param("reading_direction", "rtl");
        if (dir != "rtl" && dir != "ltr") dir = "rtl";
        std::string series = trim_s(get_param("series_id", "default"));
        if (series.empty()) series = "default";
        if (!valid_safe_id(series)) return send_error(res, 400, "invalid series_id");

        ImageBGR img = (kind == "spread") ? make_demo_manga_spread() : make_demo_manga_page();
        std::string fname = (kind == "spread") ? "sample_spread.png" : "sample_manga_page.png";
        PageDoc doc = create_page_from_bgr(store, img, fname, dir, series);
        send_json(res, json(doc));
    });

    svr.Get(R"(/api/pages/([A-Za-z0-9_-]+))", [&store](const httplib::Request& req, httplib::Response& res) {
        auto doc = store.load_page(req.matches[1]);
        if (!doc) return send_error(res, 404, "page not found");
        send_json(res, json(*doc));
    });

    svr.Delete(R"(/api/pages/([A-Za-z0-9_-]+))", [&store](const httplib::Request& req, httplib::Response& res) {
        uint64_t freed = store.delete_page_dir(req.matches[1]);
        send_json(res, {{"ok", true}, {"freed_bytes", freed}});
    });

    svr.Post(R"(/api/pages/([A-Za-z0-9_-]+)/redetect)", [&store, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        auto doc = store.load_page(req.matches[1]);
        if (!doc) return send_error(res, 404, "page not found");
        std::string dir = "rtl";
        if (req.has_file("reading_direction")) dir = req.get_file_value("reading_direction").content;
        else if (req.has_param("reading_direction")) dir = req.get_param_value("reading_direction");
        if (dir != "rtl" && dir != "ltr") dir = "rtl";

        fs::path pdir = store.page_dir(doc->page_id);
        ImageBGR img = decode_image_file((pdir / "page.jpg").string());
        if (img.empty()) return send_error(res, 404, "page image missing");

        std::vector<Panel> panels;
        auto layout = run_panel_pipeline(img, dir, (pdir / "panels").string(),
                                         "/files/pages/" + doc->page_id + "/panels", panels);
        doc->reading_direction = dir;
        doc->is_spread = layout.is_spread;
        doc->detector = layout.detector;
        doc->panels = std::move(panels);
        doc->scripts.clear();
        doc->script_status = "none";
        store.save_page(*doc);
        send_json(res, json(*doc));
    });

    // ---------------- Stream Manga Chapter Directly From Web URL ----------------
    svr.Post("/api/web/open", [this, &store, &preparser, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }
        std::string url = trim_s(body.value("url", std::string{}));
        std::string dir = body.value("reading_direction", std::string("rtl"));
        if (dir != "rtl" && dir != "ltr") dir = "rtl";
        std::string series_req = trim_s(body.value("series_id", std::string{}));
        std::string col_id = trim_s(body.value("collection_id", std::string{}));
        std::string custom_title = trim_s(body.value("title", std::string{}));

        try {
            WebChapterInfo info = resolve_web_chapter(url);
            std::string bid = random_id(12);
            std::string title = !custom_title.empty() ? custom_title : info.title;
            std::string series = (!series_req.empty() && series_req != "default" && valid_safe_id(series_req))
                                     ? series_req
                                     : slugify_series(title, "web_" + bid);

            std::optional<CollectionDoc> col;
            if (!col_id.empty()) {
                col = store.load_collection(col_id);
                if (col) series = col->series_id;
            }

            BookDoc book;
            book.book_id = bid;
            book.series_id = series;
            book.title = title;
            book.filename = url;
            book.kind = "web";
            book.page_count = static_cast<int>(info.image_urls.size());
            book.reading_direction = dir;
            book.web_image_urls = std::move(info.image_urls);
            book.source_url = info.source_url;
            book.created_at = iso_now_utc();

            if (col) {
                ChapterItem ch;
                ch.chapter_id = random_id(10);
                ch.book_id = bid;
                ch.title = title;
                ch.filename = url;
                ch.kind = "web";
                ch.page_count = book.page_count;
                ch.status = "reading";
                ch.updated_at = iso_now_utc();
                book.collection_id = col->collection_id;
                book.chapter_id = ch.chapter_id;
                col->chapters.push_back(ch);
                col->updated_at = iso_now_utc();
                store.save_collection(*col);
            }
            store.save_book(book);

            PageDoc first_page = open_book_page_sync(store, book, 0, dir);
            if (impl_->effective_vlm_mode() == "ocr") preparser.schedule(book.book_id, 0, true);

            json out = {{"book", book}, {"page_index", 0}, {"page", first_page}};
            if (col) out["collection"] = enrich_collection_json(store, preparser, *col);
            send_json(res, out);
        } catch (const std::exception& e) {
            send_error(res, 400, e.what());
        }
    });

    // ---------------- Multi-Page Books (CBZ / PDF) ----------------
    svr.Post("/api/books", [this, &store, &preparser, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        if (!req.has_file("file")) return send_error(res, 400, "missing file");
        const auto& f = req.get_file_value("file");
        std::string fname = f.filename.empty() ? "manga.cbz" : f.filename;
        std::string dir = req.has_file("reading_direction") ? req.get_file_value("reading_direction").content : "rtl";
        if (dir != "rtl" && dir != "ltr") dir = "rtl";
        std::string series_req = req.has_file("series_id") ? trim_s(req.get_file_value("series_id").content) : "";

        try {
            BookDoc book = create_uploaded_book(store, fname, f.content, dir, series_req, impl_->pdf_ready);
            PageDoc first_page = open_book_page_sync(store, book, 0, dir);
            if (impl_->effective_vlm_mode() == "ocr") preparser.schedule(book.book_id, 0, true);
            send_json(res, {{"book", book}, {"page_index", 0}, {"page", first_page}});
        } catch (const std::exception& e) {
            send_error(res, 400, e.what());
        }
    });

    svr.Get(R"(/api/books/([A-Za-z0-9_-]+))", [&store](const httplib::Request& req, httplib::Response& res) {
        auto book = store.load_book(req.matches[1]);
        if (!book) return send_error(res, 404, "book not found");
        send_json(res, json(*book));
    });

    svr.Post(R"(/api/books/([A-Za-z0-9_-]+)/pages/(\d+))",
             [this, &store, &preparser, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        auto book = store.load_book(req.matches[1]);
        if (!book) return send_error(res, 404, "book not found");
        int idx = 0;
        try { idx = std::stoi(req.matches[2]); } catch (...) { return send_error(res, 400, "invalid page index"); }
        std::string dir = book->reading_direction;
        if (req.has_file("reading_direction")) dir = req.get_file_value("reading_direction").content;
        else if (req.has_param("reading_direction")) dir = req.get_param_value("reading_direction");
        if (dir != "rtl" && dir != "ltr") dir = book->reading_direction;

        try {
            PageDoc page = open_book_page_sync(store, *book, idx, dir);
            if (impl_->effective_vlm_mode() == "ocr") preparser.schedule(book->book_id, idx, true);
            send_json(res, {{"book", *book}, {"page_index", idx}, {"page", page}});
        } catch (const std::out_of_range& e) {
            send_error(res, 404, e.what());
        } catch (const std::exception& e) {
            send_error(res, 400, e.what());
        }
    });

    svr.Get(R"(/api/books/([A-Za-z0-9_-]+)/preparse-status)", [&store, &preparser](const httplib::Request& req, httplib::Response& res) {
        std::string bid = req.matches[1];
        if (!store.load_book(bid)) return send_error(res, 404, "book not found");
        send_json(res, preparser.status_for(bid));
    });

    svr.Post(R"(/api/books/([A-Za-z0-9_-]+)/preparse)", [&store, &preparser](const httplib::Request& req, httplib::Response& res) {
        std::string bid = req.matches[1];
        if (!store.load_book(bid)) return send_error(res, 404, "book not found");
        int start_p = 0;
        bool enabled = true;
        if (!req.body.empty()) {
            try {
                json b = json::parse(req.body);
                start_p = b.value("start_page", 0);
                enabled = b.value("enabled", true);
            } catch (...) {}
        }
        preparser.schedule(bid, start_p, enabled);
        send_json(res, preparser.status_for(bid));
    });

    svr.Post(R"(/api/books/([A-Za-z0-9_-]+)/complete)", [&store, &preparser](const httplib::Request& req, httplib::Response& res) {
        std::string bid = req.matches[1];
        auto book = store.load_book(bid);
        if (!book) return send_error(res, 404, "book not found");

        preparser.cancel_book(bid);
        CleanupResult cr = store.purge_book_phases(bid);

        std::optional<CollectionDoc> updated_col;
        if (!book->collection_id.empty()) {
            if (auto col = store.load_collection(book->collection_id)) {
                for (auto& ch : col->chapters) {
                    if (ch.book_id == bid || ch.chapter_id == book->chapter_id) {
                        ch.status = "completed";
                        ch.phase_cleaned = true;
                        ch.last_page_index = std::max(0, book->page_count - 1);
                        ch.completed_at = iso_now_utc();
                        ch.updated_at = ch.completed_at;
                    }
                }
                col->updated_at = iso_now_utc();
                store.save_collection(*col);
                updated_col = *col;
            }
        }
        json out = {
            {"ok", true}, {"book_id", bid}, {"deleted_pages", cr.deleted_pages},
            {"freed_bytes", cr.freed_bytes}, {"freed_mb", cr.freed_mb()},
        };
        if (updated_col) out["collection"] = enrich_collection_json(store, preparser, *updated_col);
        send_json(res, out);
    });

    // ---------------- Collections & Saved Progress ----------------
    svr.Get("/api/collections", [&store, &preparser](const httplib::Request&, httplib::Response& res) {
        auto cols = store.list_collections();
        json arr = json::array();
        for (const auto& c : cols) arr.push_back(enrich_collection_json(store, preparser, c));
        send_json(res, arr);
    });

    svr.Post("/api/collections", [&store, &preparser](const httplib::Request& req, httplib::Response& res) {
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }
        std::string name = trim_s(body.value("name", std::string{}));
        if (name.empty()) return send_error(res, 400, "Collection name is required");
        std::string dir = body.value("reading_direction", std::string("rtl"));
        if (dir != "rtl" && dir != "ltr") dir = "rtl";

        CollectionDoc col;
        col.collection_id = random_id(10);
        col.name = name;
        col.series_id = slugify_series(name, "col_" + col.collection_id);
        col.reading_direction = dir;
        col.created_at = iso_now_utc();
        col.updated_at = col.created_at;
        store.save_collection(col);
        send_json(res, enrich_collection_json(store, preparser, col));
    });

    svr.Delete(R"(/api/collections/([A-Za-z0-9_-]+))", [&store, &preparser](const httplib::Request& req, httplib::Response& res) {
        std::string cid = req.matches[1];
        auto col = store.load_collection(cid);
        if (!col) return send_error(res, 404, "collection not found");
        for (const auto& ch : col->chapters) {
            preparser.cancel_book(ch.book_id);
            store.purge_book_phases(ch.book_id);
        }
        store.delete_collection(cid);
        send_json(res, {{"ok", true}});
    });

    svr.Post(R"(/api/collections/([A-Za-z0-9_-]+)/chapters)",
             [this, &store, &preparser, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        std::string cid = req.matches[1];
        auto col = store.load_collection(cid);
        if (!col) return send_error(res, 404, "collection not found");

        try {
            BookDoc book;
            std::string custom_title;

            if (req.has_file("file")) {
                const auto& f = req.get_file_value("file");
                std::string fname = f.filename.empty() ? "chapter.cbz" : f.filename;
                custom_title = req.has_file("title") ? trim_s(req.get_file_value("title").content) : "";
                book = create_uploaded_book(store, fname, f.content, col->reading_direction, col->series_id, impl_->pdf_ready);
            } else {
                json body = json::parse(req.body);
                custom_title = trim_s(body.value("title", std::string{}));
                std::string existing_bid = trim_s(body.value("book_id", std::string{}));
                std::string web_url = trim_s(body.value("url", std::string{}));

                if (!existing_bid.empty()) {
                    auto bopt = store.load_book(existing_bid);
                    if (!bopt) return send_error(res, 404, "book not found");
                    book = *bopt;
                    book.series_id = col->series_id;
                } else if (!web_url.empty()) {
                    WebChapterInfo info = resolve_web_chapter(web_url);
                    book.book_id = random_id(12);
                    book.series_id = col->series_id;
                    book.title = !custom_title.empty() ? custom_title : info.title;
                    book.filename = web_url;
                    book.kind = "web";
                    book.page_count = static_cast<int>(info.image_urls.size());
                    book.reading_direction = col->reading_direction;
                    book.web_image_urls = std::move(info.image_urls);
                    book.source_url = info.source_url;
                    book.created_at = iso_now_utc();
                } else {
                    return send_error(res, 400, "Provide a file (.cbz/.pdf), book_id, or url");
                }
            }

            if (!custom_title.empty()) book.title = custom_title;

            ChapterItem* existing_ch = nullptr;
            for (auto& c : col->chapters) {
                if (c.book_id == book.book_id) { existing_ch = &c; break; }
            }
            ChapterItem ch;
            if (existing_ch) {
                ch = *existing_ch;
            } else {
                ch.chapter_id = random_id(10);
                ch.book_id = book.book_id;
                ch.title = book.title;
                ch.filename = book.filename;
                ch.kind = book.kind;
                ch.page_count = book.page_count;
                ch.status = "unread";
                ch.updated_at = iso_now_utc();
                col->chapters.push_back(ch);
            }

            book.collection_id = col->collection_id;
            book.chapter_id = ch.chapter_id;
            store.save_book(book);
            col->updated_at = iso_now_utc();
            store.save_collection(*col);

            send_json(res, {
                {"collection", enrich_collection_json(store, preparser, *col)},
                {"chapter", ch},
                {"book", book},
            });
        } catch (const std::exception& e) {
            send_error(res, 400, e.what());
        }
    });

    svr.Delete(R"(/api/collections/([A-Za-z0-9_-]+)/chapters/([A-Za-z0-9_-]+))",
               [&store, &preparser](const httplib::Request& req, httplib::Response& res) {
        std::string cid = req.matches[1];
        std::string chid = req.matches[2];
        auto col = store.load_collection(cid);
        if (!col) return send_error(res, 404, "collection not found");
        auto it = std::find_if(col->chapters.begin(), col->chapters.end(),
                               [&](const ChapterItem& c) { return c.chapter_id == chid; });
        if (it == col->chapters.end()) return send_error(res, 404, "chapter not found");
        std::string bid = it->book_id;
        col->chapters.erase(it);
        col->updated_at = iso_now_utc();
        store.save_collection(*col);
        preparser.cancel_book(bid);
        auto cr = store.purge_book_phases(bid);
        send_json(res, {
            {"ok", true},
            {"freed_mb", cr.freed_mb()},
            {"collection", enrich_collection_json(store, preparser, *col)},
        });
    });

    svr.Post(R"(/api/collections/([A-Za-z0-9_-]+)/chapters/([A-Za-z0-9_-]+)/open)",
             [this, &store, &preparser, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        std::string cid = req.matches[1];
        std::string chid = req.matches[2];
        auto col = store.load_collection(cid);
        if (!col) return send_error(res, 404, "collection not found");

        ChapterItem* ch = nullptr;
        for (auto& item : col->chapters) {
            if (item.chapter_id == chid) { ch = &item; break; }
        }
        if (!ch) return send_error(res, 404, "chapter not found");
        auto book = store.load_book(ch->book_id);
        if (!book) return send_error(res, 404, "chapter book data not found");

        int resume_page = (ch->status == "completed") ? 0 : std::clamp(ch->last_page_index, 0, std::max(0, book->page_count - 1));
        int resume_panel = (ch->status == "completed") ? 0 : std::max(0, ch->last_panel_index);
        int resume_line = (ch->status == "completed") ? 0 : std::max(0, ch->last_line_index);

        try {
            PageDoc page = open_book_page_sync(store, *book, resume_page, col->reading_direction);
            ch->status = "reading";
            ch->phase_cleaned = false;
            ch->last_page_index = resume_page;
            ch->updated_at = iso_now_utc();
            col->updated_at = ch->updated_at;
            store.save_collection(*col);

            if (impl_->effective_vlm_mode() == "ocr") preparser.schedule(book->book_id, resume_page, true);

            send_json(res, {
                {"collection", enrich_collection_json(store, preparser, *col)},
                {"chapter", *ch}, {"book", *book},
                {"page_index", resume_page}, {"panel_index", resume_panel}, {"line_index", resume_line},
                {"page", page},
            });
        } catch (const std::exception& e) {
            send_error(res, 400, e.what());
        }
    });

    svr.Put(R"(/api/collections/([A-Za-z0-9_-]+)/chapters/([A-Za-z0-9_-]+)/progress)",
            [&store, &preparser](const httplib::Request& req, httplib::Response& res) {
        std::string cid = req.matches[1];
        std::string chid = req.matches[2];
        auto col = store.load_collection(cid);
        if (!col) return send_error(res, 404, "collection not found");

        ChapterItem* ch = nullptr;
        for (auto& item : col->chapters) {
            if (item.chapter_id == chid) { ch = &item; break; }
        }
        if (!ch) return send_error(res, 404, "chapter not found");

        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }

        if (body.contains("page_index") && body["page_index"].is_number_integer()) {
            ch->last_page_index = std::clamp(body["page_index"].get<int>(), 0, std::max(0, ch->page_count - 1));
        }
        if (body.contains("panel_index") && body["panel_index"].is_number_integer()) {
            ch->last_panel_index = std::max(0, body["panel_index"].get<int>());
        }
        if (body.contains("line_index") && body["line_index"].is_number_integer()) {
            ch->last_line_index = std::max(0, body["line_index"].get<int>());
        }
        std::string new_status = body.value("status", ch->status);
        if (new_status == "unread" || new_status == "reading" || new_status == "completed") {
            ch->status = new_status;
        }
        ch->updated_at = iso_now_utc();
        col->updated_at = ch->updated_at;

        CleanupResult cr;
        if (ch->status == "completed") {
            ch->completed_at = ch->updated_at;
            preparser.cancel_book(ch->book_id);
            cr = store.purge_book_phases(ch->book_id);
            ch->phase_cleaned = true;
        }
        store.save_collection(*col);

        send_json(res, {
            {"collection", enrich_collection_json(store, preparser, *col)},
            {"chapter", *ch},
            {"cleanup", {{"deleted_pages", cr.deleted_pages}, {"freed_mb", cr.freed_mb()}}},
        });
    });

    // ---------------- Streaming SSE Script Transcription ----------------
    svr.Post(R"(/api/pages/([A-Za-z0-9_-]+)/script)", [this, &store, &gemini, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        std::string page_id = req.matches[1];
        auto doc_opt = store.load_page(page_id);
        if (!doc_opt) return send_error(res, 404, "page not found");

        std::string vmode = impl_->effective_vlm_mode();
        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");

        res.set_chunked_content_provider("text/event-stream", [&store, &gemini, &fg_busy, page_id, vmode](size_t, httplib::DataSink& sink) {
            FgGuard fg(fg_busy);
            auto doc = store.load_page(page_id);
            if (!doc) { sink.done(); return false; }
            Cast cast = store.load_cast(doc->series_id);

            if (doc->script_status == "done" && !doc->scripts.empty()) {
                std::string start_ev = sse_frame("start", {
                    {"panels", doc->panels.size()},
                    {"vlm_mode", doc->vlm_mode.empty() ? vmode : doc->vlm_mode},
                    {"cast", cast}, {"preparsed_hit", true},
                });
                if (!sink.write(start_ev.data(), start_ev.size())) return false;
                for (const auto& ps : doc->scripts) {
                    std::string ev = sse_frame("panel", {
                        {"script", ps}, {"new_cast", json::array()}, {"cast", cast}, {"error", nullptr},
                    });
                    if (!sink.write(ev.data(), ev.size())) return false;
                }
                std::string done_ev = sse_frame("done", {{"page", *doc}, {"errors", 0}, {"preparsed_hit", true}});
                sink.write(done_ev.data(), done_ev.size());
                sink.done();
                return true;
            }

            doc->scripts.clear();
            doc->script_status = "running";
            doc->vlm_mode = vmode;
            store.save_page(*doc);

            std::string start_ev = sse_frame("start", {
                {"panels", doc->panels.size()}, {"vlm_mode", vmode}, {"cast", cast},
            });
            if (!sink.write(start_ev.data(), start_ev.size())) return false;

            fs::path pdir = store.page_dir(page_id);
            int errors = 0;

            auto emit_panel = [&](const PanelScript& raw_ps, int idx, const std::optional<std::string>& err) -> bool {
                auto [ps, new_names] = postprocess_panel(raw_ps, idx, cast);
                doc->scripts.push_back(ps);
                store.save_page(*doc);
                store.save_cast(cast);
                std::string ev = sse_frame("panel", {
                    {"script", ps}, {"new_cast", new_names}, {"cast", cast},
                    {"error", err.has_value() ? json(*err) : json(nullptr)},
                });
                return sink.write(ev.data(), ev.size());
            };

            try {
                if (vmode == "gemini" && gemini.enabled()) {
                    std::vector<PanelScript> prev;
                    for (size_t i = 0; i < doc->panels.size(); ++i) {
                        std::ostringstream fname;
                        fname << "panel_" << std::setfill('0') << std::setw(2) << doc->panels[i].index << ".jpg";
                        fs::path crop_path = pdir / "panels" / fname.str();
                        PanelScript raw;
                        std::optional<std::string> err;
                        try {
                            raw = gemini.generate_panel_script(crop_path.string(), doc->panels[i].index,
                                                               static_cast<int>(doc->panels.size()),
                                                               doc->reading_direction, prev, cast);
                        } catch (const std::exception& e) {
                            ++errors;
                            err = e.what();
                            raw.panel_index = doc->panels[i].index;
                            raw.panel_mood = "unknown";
                        }
                        prev.push_back(raw);
                        if (!emit_panel(raw, doc->panels[i].index, err)) return false;
                    }
                } else {
                    ImageBGR page_bgr = decode_image_file((pdir / "page.jpg").string());
                    if (page_bgr.empty()) throw std::runtime_error("page image missing");
                    bool ok = true;
                    run_ocr_page_streaming(page_bgr, doc->panels, doc->reading_direction, [&](const PanelScript& raw) {
                        if (!ok) return;
                        ok = emit_panel(raw, raw.panel_index, std::nullopt);
                    });
                    if (!ok) return false;
                }

                doc->script_status = (errors < std::max(1, static_cast<int>(doc->panels.size()))) ? "done" : "error";
                store.save_page(*doc);
                std::string done_ev = sse_frame("done", {{"page", *doc}, {"errors", errors}});
                sink.write(done_ev.data(), done_ev.size());
            } catch (const std::exception& e) {
                doc->script_status = "error";
                store.save_page(*doc);
                std::string err_ev = sse_frame("error", {{"message", e.what()}});
                sink.write(err_ev.data(), err_ev.size());
            }
            sink.done();
            return true;
        });
    });

    // ---------------- Line Edit PATCH ----------------
    svr.Patch(R"(/api/pages/([A-Za-z0-9_-]+)/panels/(\d+)/lines/(\d+))",
              [&store](const httplib::Request& req, httplib::Response& res) {
        auto doc = store.load_page(req.matches[1]);
        if (!doc) return send_error(res, 404, "page not found");
        int pi = std::stoi(req.matches[2]);
        int li = std::stoi(req.matches[3]);
        PanelScript* script = nullptr;
        for (auto& s : doc->scripts) {
            if (s.panel_index == pi) { script = &s; break; }
        }
        if (!script || li < 0 || li >= static_cast<int>(script->lines.size())) {
            return send_error(res, 404, "line not found");
        }
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }

        auto& line = script->lines[li];
        if (body.contains("text") && body["text"].is_string()) line.text = body["text"].get<std::string>();
        if (body.contains("speaker") && body["speaker"].is_string()) {
            line.speaker = body["speaker"].get<std::string>();
            Cast cast = store.load_cast(doc->series_id);
            ensure_member(cast, line.speaker, line.speaker_archetype, pi);
            store.save_cast(cast);
        }
        if (body.contains("emotion") && body["emotion"].is_string()) line.emotion = body["emotion"].get<std::string>();
        if (body.contains("intensity") && body["intensity"].is_number()) {
            line.intensity = std::clamp(body["intensity"].get<double>(), 0.0, 1.0);
        }
        if (body.contains("delivery") && body["delivery"].is_string()) line.delivery = body["delivery"].get<std::string>();
        if (body.contains("type") && body["type"].is_string()) line.type = body["type"].get<std::string>();
        if (body.contains("sfx_cue")) {
            if (body["sfx_cue"].is_string()) line.sfx_cue = body["sfx_cue"].get<std::string>();
            else line.sfx_cue.reset();
        }
        store.save_page(*doc);
        send_json(res, json(*doc));
    });

    // ---------------- Cast Management ----------------
    svr.Get(R"(/api/series/([A-Za-z0-9._-]+)/cast)", [&store](const httplib::Request& req, httplib::Response& res) {
        std::string sid = req.matches[1];
        if (!valid_safe_id(sid)) return send_error(res, 400, "invalid series id");
        send_json(res, json(store.load_cast(sid)));
    });

    svr.Put(R"(/api/series/([A-Za-z0-9._-]+)/cast/([^/]+)/voice)",
            [&store](const httplib::Request& req, httplib::Response& res) {
        std::string sid = req.matches[1];
        std::string name = url_decode(req.matches[2]);
        if (!valid_safe_id(sid)) return send_error(res, 400, "invalid series id");
        json body;
        try { body = json::parse(req.body); } catch (...) { return send_error(res, 400, "invalid json"); }
        std::string vid = body.value("voice_id", std::string{});
        if (!is_known_voice(vid)) return send_error(res, 400, "unknown voice");

        Cast cast = store.load_cast(sid);
        auto* member = find_member(cast, name);
        if (!member) return send_error(res, 404, "character not in cast");
        member->voice_id = vid;
        member->voice_locked = true;
        store.save_cast(cast);
        send_json(res, json(cast));
    });

    svr.Delete(R"(/api/series/([A-Za-z0-9._-]+)/cast)", [&store](const httplib::Request& req, httplib::Response& res) {
        std::string sid = req.matches[1];
        if (!valid_safe_id(sid)) return send_error(res, 400, "invalid series id");
        store.delete_cast(sid);
        send_json(res, {{"ok", true}});
    });

    // ---------------- TTS Audio Synthesis (Gemini / Kokoro-82M / Android Native TTS) ----------------
    svr.Get(R"(/api/pages/([A-Za-z0-9_-]+)/audio/(\d+)/(\d+))",
            [this, &store, &gemini, &fg_busy](const httplib::Request& req, httplib::Response& res) {
        FgGuard fg(fg_busy);
        std::string tm = impl_->effective_tts_mode();
        if (tm == "browser") return send_error(res, 409, "Server TTS disabled; use browser speech");
        auto doc = store.load_page(req.matches[1]);
        if (!doc) return send_error(res, 404, "page not found");
        int pi = std::stoi(req.matches[2]);
        int li = std::stoi(req.matches[3]);
        const PanelScript* script = nullptr;
        for (const auto& s : doc->scripts) {
            if (s.panel_index == pi) { script = &s; break; }
        }
        if (!script || li < 0 || li >= static_cast<int>(script->lines.size())) {
            return send_error(res, 404, "line not found");
        }
        const auto& line = script->lines[li];
        Cast cast = store.load_cast(doc->series_id);
        auto [member, created] = ensure_member(cast, line.speaker, line.speaker_archetype, pi);
        if (created) store.save_cast(cast);

        try {
            fs::path out_dir = store.page_dir(doc->page_id) / "audio";
            std::string wav_path;
            if (tm == "gemini") {
                wav_path = gemini.synthesize_tts_to_file(line, *member, out_dir.string(), script->panel_mood);
            } else if (tm == "kokoro") {
                wav_path = KokoroTTS::instance().synthesize_to_file(line, *member, out_dir.string(), script->panel_mood);
            } else {
                wav_path = synthesize_android_tts_cached(line, *member, out_dir);
            }
            if (!send_file_bytes(res, wav_path, "audio/wav", "public, max-age=86400")) {
                send_error(res, 500, "failed to read wav file");
            }
        } catch (const std::exception& e) {
            send_error(res, 502, std::string("TTS failed: ") + e.what());
        }
    });

    // Bind loopback port
    if (cfg.port <= 0) {
        impl_->bound_port = svr.bind_to_any_port(cfg.host.c_str());
        if (impl_->bound_port <= 0) return false;
    } else {
        if (!svr.bind_to_port(cfg.host.c_str(), cfg.port)) return false;
        impl_->bound_port = cfg.port;
    }

    impl_->running = true;
    impl_->server_thr = std::thread([this]() {
        impl_->svr.listen_after_bind();
        impl_->running = false;
    });

    if (hw.tier != PerfTier::Low || !cfg.require_token) {
        impl_->warmup_async();
    }
    return true;
}

void EngineServer::wait() {
    if (impl_->server_thr.joinable()) impl_->server_thr.join();
}

void EngineServer::stop() {
    if (impl_->running.load()) {
        impl_->svr.stop();
    }
    if (impl_->server_thr.joinable()) impl_->server_thr.join();
    impl_->preparser.reset();
    impl_->running = false;
}

void EngineServer::reload_models() {
    reset_local_ocr();
    reset_panel_vision();
    KokoroTTS::instance().reload();
    impl_->warmup_async();
}

bool EngineServer::running() const { return impl_->running.load(); }
int EngineServer::bound_port() const { return impl_->bound_port; }
std::string EngineServer::session_token() const { return impl_->session_token; }
std::string EngineServer::base_url() const {
    return "http://" + impl_->cfg.host + ":" + std::to_string(impl_->bound_port);
}
std::string EngineServer::launch_url() const {
    if (impl_->cfg.require_token) {
        return base_url() + "/?t=" + impl_->session_token;
    }
    return base_url() + "/";
}
bool EngineServer::models_warm() const { return impl_->warmup_done.load(); }

}  // namespace koma
