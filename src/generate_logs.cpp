#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <random>
#include <string>
#include <vector>
#include <sys/stat.h>

static const char* LEVELS[] = {"INFO", "WARN", "ERROR", "DEBUG"};
static const int CUM[] = {55, 70, 80, 100};

static const char* TEMPLATES[] = {
    "Request processed successfully in %dms",
    "Connection established to database %s",
    "Cache miss for key: %s",
    "User %s authenticated successfully",
    "Processing batch of %d items",
    "Memory usage: %dMB",
    "Response time: %dms for endpoint /api/%s",
    "Failed to connect to upstream service: %s",
    "Retry attempt %d of 3 for %s",
    "Transaction %s committed successfully",
    "Shutting down worker %s",
    "Config reloaded from %s",
    "Health check passed for instance %s",
    "Rate limit exceeded for client %s",
    "Queue depth: %d messages pending",
    "Disk usage at %d%% on volume %s",
    "Authentication failed for user %s",
    "SSL certificate for %s expires in %d days",
    "Backup completed: %d files archived",
    "Worker %s started, PID %d",
    "Timeout after %dms waiting for %s",
    "Index rebuild triggered for %s",
    "Session %s expired after %d seconds",
    "Dispatching event %s to %d subscribers",
};

static const char* WORDS[] = {
    "user123", "db-primary", "svc-auth", "svc-payment", "redis-cache",
    "worker-1", "worker-2", "instance-a3", "api-gateway", "queue-main",
    "prod-vol1", "backup-vol", "config.yaml", "orders", "session-789",
    "batch-001", "node-42", "svc-metrics", "topic-events",
};
static const int N_WORDS = static_cast<int>(sizeof(WORDS) / sizeof(WORDS[0]));
static const int N_TEMPLATES = static_cast<int>(sizeof(TEMPLATES) / sizeof(TEMPLATES[0]));

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "usage: " << argv[0] << " <count> [-o file.log]\n";
        return 1;
    }

    long long count = std::stoll(argv[1]);
    std::string out_path = "generated.log";
    for (int i = 2; i < argc; ++i) {
        if (std::string(argv[i]) == "-o" && i + 1 < argc) {
            out_path = argv[++i];
        }
    }

    std::mt19937_64 rng(42);
    std::exponential_distribution<double> inter(0.5);

    struct tm t0{};
    t0.tm_year = 126;
    t0.tm_mon = 0;
    t0.tm_mday = 1;
    int64_t cur_ts = static_cast<int64_t>(timegm(&t0));

    FILE* fp = fopen(out_path.c_str(), "wb");
    if (!fp) {
        std::cerr << "cannot open " << out_path << "\n";
        return 1;
    }

    static const size_t WBUF = 1 << 20;
    std::vector<char> wbuf(WBUF);
    size_t wpos = 0;
    auto flush = [&] {
        fwrite(wbuf.data(), 1, wpos, fp);
        wpos = 0;
    };

    char line[512];

    for (long long i = 0; i < count; ++i) {
        cur_ts += static_cast<int64_t>(std::max(1.0, inter(rng)));

        int r = static_cast<int>(rng() % 100);
        int lvl = 0;
        for (int j = 0; j < 4; ++j) {
            if (r < CUM[j]) {
                lvl = j;
                break;
            }
        }

        const char* tmpl = TEMPLATES[rng() % N_TEMPLATES];
        const char* w1 = WORDS[rng() % N_WORDS];
        const char* w2 = WORDS[rng() % N_WORDS];
        int n1 = static_cast<int>(rng() % 1000 + 1);
        int n2 = static_cast<int>(rng() % 100 + 1);

        char msg[256];
        char* mp = msg;
        int ph = 0;
        for (const char* p = tmpl; *p && mp < msg + 240;) {
            if (*p == '%') {
                ++p;
                if (*p == 'd') {
                    mp += snprintf(mp, 12, "%d", ph++ == 0 ? n1 : n2);
                } else if (*p == 's') {
                    mp += snprintf(mp, 64, "%s", ph++ == 0 ? w1 : w2);
                } else {
                    *mp++ = '%';
                    *mp++ = *p;
                }
                ++p;
            } else {
                *mp++ = *p++;
            }
        }
        *mp = '\0';

        struct tm tm{};
        gmtime_r(reinterpret_cast<time_t*>(&cur_ts), &tm);
        char ts[22];
        strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &tm);

        int len = snprintf(line, sizeof(line), "%s %s \"%s\"\n", ts, LEVELS[lvl], msg);
        if (len < 0) {
            continue;
        }
        if (wpos + static_cast<size_t>(len) > WBUF) {
            flush();
        }
        memcpy(wbuf.data() + wpos, line, len);
        wpos += len;
    }
    flush();
    fclose(fp);

    struct stat st{};
    stat(out_path.c_str(), &st);
    fprintf(stderr, "generated %lld lines -> %s (%.1f MB)\n",
            count, out_path.c_str(), st.st_size / 1024.0 / 1024.0);
    return 0;
}
