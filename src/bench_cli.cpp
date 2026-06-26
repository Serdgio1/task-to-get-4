#include <cstdio>
#include <string>
#include <sys/stat.h>
#include "benchmark.hpp"

static std::string fmt_ms(double ms) {
    char buf[32];
    if (ms >= 1000) {
        snprintf(buf, sizeof(buf), "%.2f s", ms / 1000.0);
    } else {
        snprintf(buf, sizeof(buf), "%.1f ms", ms);
    }
    return buf;
}

static std::string fmt_bytes(long long b) {
    char buf[32];
    if (b >= 1 << 20) {
        snprintf(buf, sizeof(buf), "%.1f MB", b / 1048576.0);
    } else if (b >= 1 << 10) {
        snprintf(buf, sizeof(buf), "%lld KB", b >> 10);
    } else {
        snprintf(buf, sizeof(buf), "%lld B", b);
    }
    return buf;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <log_file>\n", argv[0]);
        return 1;
    }

    struct stat st{};
    if (stat(argv[1], &st)) {
        fprintf(stderr, "file not found: %s\n", argv[1]);
        return 1;
    }

    fprintf(stderr, "benchmarking %s (%.1f MB)...\n", argv[1], st.st_size / 1024.0 / 1024.0);

    json r = run_benchmark(argv[1]);

    printf("\n=== %s  %.1f MB  %lld lines ===\n\n",
           argv[1], r["file_size_mb"].get<double>(), r["line_count"].get<long long>());

    printf("%-18s %10s %10s %14s %12s %12s %12s\n",
           "indexer", "build", "rss d", "index", "full scan", "narrow 5%", "err+substr");
    for (const auto& row : r["indexers"]) {
        printf("%-18s %10s %10s %14s %12s %12s %12s\n",
               row["name"].get<std::string>().c_str(),
               fmt_ms(row["build_ms"]).c_str(),
               fmt_bytes(row["build_rss_kb"].get<long long>() * 1024).c_str(),
               fmt_bytes(row["index_size_bytes"]).c_str(),
               fmt_ms(row["search_full_ms"]).c_str(),
               fmt_ms(row["search_narrow_ms"]).c_str(),
               fmt_ms(row["search_filter_ms"]).c_str());
    }

    printf("\n%-20s %12s\n", "reader", "build");
    for (const auto& row : r["readers"]) {
        printf("%-20s %12s\n",
               row["reader"].get<std::string>().c_str(),
               fmt_ms(row["build_ms"]).c_str());
    }
    printf("\n");
    return 0;
}
