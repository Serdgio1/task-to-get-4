#pragma once

#include <chrono>
#include <string>
#include <sys/stat.h>

#ifdef __APPLE__
#include <mach/mach.h>
#endif

#include <nlohmann/json.hpp>
#include "indexers.hpp"
#include "log_parser.hpp"

using json = nlohmann::json;

static size_t rss_bytes() {
#ifdef __APPLE__
    mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
        return static_cast<size_t>(info.resident_size);
    }
#elif defined(__linux__)
    FILE* f = fopen("/proc/self/status", "r");
    if (f) {
        char buf[256];
        size_t kb = 0;
        while (fgets(buf, sizeof(buf), f)) {
            if (sscanf(buf, "VmRSS: %zu kB", &kb) == 1) {
                break;
            }
        }
        fclose(f);
        return kb * 1024;
    }
#endif
    return 0;
}

struct Measurement {
    double elapsed_ms = 0;
    long rss_delta_kb = 0;
};

template <typename Fn>
static Measurement measure(Fn&& fn) {
    size_t before = rss_bytes();
    auto t0 = std::chrono::steady_clock::now();
    fn();
    auto t1 = std::chrono::steady_clock::now();
    size_t after = rss_bytes();
    return {
        std::chrono::duration<double, std::milli>(t1 - t0).count(),
        (static_cast<long>(after) - static_cast<long>(before)) / 1024
    };
}

inline json run_benchmark(const std::string& path) {
    struct stat st{};
    stat(path.c_str(), &st);
    int64_t file_size = st.st_size;

    OffsetIndexSearcher ref;
    ref.build(path, OffsetIndexSearcher::Reader::BUFFERED);
    const BuildStats& rs = ref.stats();

    int64_t span = rs.max_ts - rs.min_ts;
    int64_t narrow_end = rs.min_ts + span / 20;

    SearchParams full_p{};
    full_p.limit = 100;

    SearchParams narrow_p{};
    narrow_p.start_ts = rs.min_ts;
    narrow_p.end_ts = narrow_end;
    narrow_p.limit = 100;

    SearchParams filter_p{};
    filter_p.level_mask = (1u << LEVEL_ERROR);
    filter_p.query = "Failed";
    filter_p.limit = 100;

    json indexers_json = json::array();

    auto bench_indexer = [&](const std::string& name, const std::string& desc, auto& s) {
        auto bld = measure([&] { s.build(path); });
        auto sf = measure([&] { s.search(path, full_p); });
        auto sn = measure([&] { s.search(path, narrow_p); });
        auto sfr = measure([&] { s.search(path, filter_p); });
        indexers_json.push_back({
            {"name", name},
            {"description", desc},
            {"build_ms", round(bld.elapsed_ms * 10) / 10.0},
            {"build_rss_kb", bld.rss_delta_kb},
            {"index_size_bytes", s.stats().index_size_bytes},
            {"search_full_ms", round(sf.elapsed_ms * 10) / 10.0},
            {"search_narrow_ms", round(sn.elapsed_ms * 10) / 10.0},
            {"search_filter_ms", round(sfr.elapsed_ms * 10) / 10.0},
        });
    };

    {
        NoIndexSearcher s;
        bench_indexer(NoIndexSearcher::NAME, NoIndexSearcher::DESC, s);
    }
    {
        OffsetIndexSearcher s;
        bench_indexer(OffsetIndexSearcher::NAME, OffsetIndexSearcher::DESC, s);
    }
    {
        BlockIndexSearcher s;
        bench_indexer(BlockIndexSearcher::NAME, BlockIndexSearcher::DESC, s);
    }
    {
        LevelPartitionedIndex s;
        bench_indexer(LevelPartitionedIndex::NAME, LevelPartitionedIndex::DESC, s);
    }

    json readers_json = json::array();

    auto bench_reader = [&](const std::string& name, OffsetIndexSearcher::Reader r) {
        OffsetIndexSearcher s;
        auto m = measure([&] { s.build(path, r); });
        readers_json.push_back({
            {"reader", name},
            {"build_ms", round(m.elapsed_ms * 10) / 10.0},
            {"build_rss_kb", m.rss_delta_kb},
        });
    };

    bench_reader("fread (1MB buf)", OffsetIndexSearcher::Reader::BUFFERED);
    bench_reader("mmap + memchr", OffsetIndexSearcher::Reader::MMAP);
    bench_reader("chunks 64KB", OffsetIndexSearcher::Reader::CHUNKS);

    return {
        {"file_path", path},
        {"file_size_bytes", file_size},
        {"file_size_mb", round(file_size / 1024.0 / 1024.0 * 100) / 100.0},
        {"line_count", rs.line_count},
        {"time_range", {{"min", ts_to_iso(rs.min_ts)}, {"max", ts_to_iso(rs.max_ts)}}},
        {"narrow_pct", 5},
        {"search_limit", 100},
        {"indexers", indexers_json},
        {"readers", readers_json},
    };
}
