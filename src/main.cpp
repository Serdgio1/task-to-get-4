#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <shared_mutex>
#include <string>

#include <httplib.h>
#include <nlohmann/json.hpp>

#include "benchmark.hpp"
#include "indexers.hpp"
#include "log_parser.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

static const fs::path UPLOAD_PATH = "/tmp/log_searcher/current.log";
static const fs::path STATIC_DIR = STATIC_DIR_MACRO;

static std::shared_mutex g_rw;
static OffsetIndexSearcher g_searcher;
static json g_file_meta;
static bool g_loaded = false;

static void json_ok(httplib::Response& res, const json& j) {
    res.set_content(j.dump(), "application/json");
}

static void json_err(httplib::Response& res, const std::string& msg, int code = 400) {
    res.status = code;
    res.set_content(json{{"error", msg}}.dump(), "application/json");
}

static std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

static json do_index(const std::string& name, double upload_ms) {
    auto t0 = std::chrono::steady_clock::now();
    BuildStats st = g_searcher.build(UPLOAD_PATH.string());
    double build_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    int64_t fsize = static_cast<int64_t>(fs::file_size(UPLOAD_PATH));
    return {
        {"loaded", true},
        {"filename", name},
        {"file_size_bytes", fsize},
        {"file_size_mb", round(fsize / 1024.0 / 1024.0 * 100) / 100.0},
        {"line_count", st.line_count},
        {"indexed_count", st.indexed_count},
        {"index_size_bytes", st.index_size_bytes},
        {"upload_ms", round(upload_ms * 10) / 10.0},
        {"build_ms", round(build_ms * 10) / 10.0},
        {"min_time", st.min_ts ? ts_to_iso(st.min_ts) : ""},
        {"max_time", st.max_ts ? ts_to_iso(st.max_ts) : ""},
    };
}

static uint8_t parse_level_mask(const httplib::Request& req) {
    auto it = req.params.find("level");
    if (it == req.params.end()) {
        return 0xFF;
    }
    uint8_t mask = 0;
    auto range = req.params.equal_range("level");
    for (auto i = range.first; i != range.second; ++i) {
        uint8_t lv = level_from_string(i->second);
        if (lv != LEVEL_INVALID) {
            mask |= (1u << lv);
        }
    }
    return mask ? mask : 0xFF;
}

int main(int argc, char* argv[]) {
    int port = 8080;
    if (argc > 1) {
        port = std::stoi(argv[1]);
    }

    fs::create_directories(UPLOAD_PATH.parent_path());

    httplib::Server svr;
    svr.set_payload_max_length(size_t{4} << 30);

    svr.Get("/", [](const httplib::Request&, httplib::Response& res) {
        try {
            res.set_content(read_file(STATIC_DIR / "index.html"), "text/html; charset=utf-8");
        } catch (...) {
            res.status = 500;
        }
    });

    svr.Get("/api/status", [](const httplib::Request&, httplib::Response& res) {
        std::shared_lock lock(g_rw);
        json_ok(res, g_loaded ? g_file_meta : json{{"loaded", false}});
    });

    svr.Post("/api/upload", [](const httplib::Request& req, httplib::Response& res) {
        if (!req.has_file("file")) {
            json_err(res, "No 'file' field");
            return;
        }
        const auto& f = req.get_file_value("file");
        if (f.content.empty()) {
            json_err(res, "Empty file");
            return;
        }

        auto t0 = std::chrono::steady_clock::now();
        fs::create_directories(UPLOAD_PATH.parent_path());
        {
            std::ofstream out(UPLOAD_PATH, std::ios::binary | std::ios::trunc);
            out.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
        }
        double upload_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();

        std::unique_lock lock(g_rw);
        try {
            g_file_meta = do_index(f.filename, upload_ms);
            g_loaded = true;
            json_ok(res, g_file_meta);
        } catch (const std::exception& e) {
            json_err(res, e.what(), 500);
        }
    });

    svr.Post("/api/load_path", [](const httplib::Request& req, httplib::Response& res) {
        auto body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.contains("path")) {
            json_err(res, "Body must be {\"path\": \"...\"}");
            return;
        }
        std::string path = body["path"];
        if (!fs::exists(path)) {
            json_err(res, "File not found: " + path);
            return;
        }

        fs::create_directories(UPLOAD_PATH.parent_path());
        std::error_code ec;
        fs::remove(UPLOAD_PATH, ec);
        fs::copy_file(path, UPLOAD_PATH, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            fs::create_symlink(path, UPLOAD_PATH, ec);
        }

        std::unique_lock lock(g_rw);
        try {
            g_file_meta = do_index(fs::path(path).filename().string(), 0.0);
            g_loaded = true;
            json_ok(res, g_file_meta);
        } catch (const std::exception& e) {
            json_err(res, e.what(), 500);
        }
    });

    svr.Get("/api/search", [](const httplib::Request& req, httplib::Response& res) {
        std::shared_lock lock(g_rw);
        if (!g_loaded) {
            json_err(res, "No file loaded");
            return;
        }

        auto get = [&](const std::string& k) {
            auto it = req.params.find(k);
            if (it != req.params.end()) {
                return it->second;
            }
            return std::string{};
        };

        SearchParams p{};
        std::string st = get("start_time");
        std::string et = get("end_time");
        if (!st.empty()) {
            p.start_ts = parse_ts_str(st);
        }
        if (!et.empty()) {
            p.end_ts = parse_ts_str(et);
        }
        p.level_mask = parse_level_mask(req);
        p.query = get("query");
        std::string ls = get("limit");
        p.limit = ls.empty() ? 500 : std::min(std::stoi(ls), 5000);

        auto t0 = std::chrono::steady_clock::now();
        auto results = g_searcher.search(UPLOAD_PATH.string(), p);
        double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();

        json arr = json::array();
        for (const auto& r : results) {
            arr.push_back({{"timestamp", r.timestamp}, {"level", LEVEL_NAMES[r.level]}, {"message", r.message}});
        }

        json_ok(res, {{"results", arr}, {"count", static_cast<int>(results.size())}, {"limit", p.limit}, {"search_ms", round(ms * 100) / 100.0}});
    });

    svr.Post("/api/benchmark", [](const httplib::Request&, httplib::Response& res) {
        if (!fs::exists(UPLOAD_PATH)) {
            json_err(res, "No file loaded");
            return;
        }
        try {
            std::unique_lock lock(g_rw);
            json_ok(res, run_benchmark(UPLOAD_PATH.string()));
        } catch (const std::exception& e) {
            json_err(res, e.what(), 500);
        }
    });

    std::cout << "http://localhost:" << port << "\n";
    svr.listen("0.0.0.0", port);
    return 0;
}
