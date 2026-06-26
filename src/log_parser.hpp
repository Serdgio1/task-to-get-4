#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <ctime>

constexpr uint8_t LEVEL_INFO = 0;
constexpr uint8_t LEVEL_WARN = 1;
constexpr uint8_t LEVEL_ERROR = 2;
constexpr uint8_t LEVEL_DEBUG = 3;
constexpr uint8_t LEVEL_INVALID = 0xFF;

constexpr const char* LEVEL_NAMES[4] = {"INFO", "WARN", "ERROR", "DEBUG"};

inline uint8_t level_from_string(std::string_view sv) {
    if (sv == "INFO") {
        return LEVEL_INFO;
    }
    if (sv == "WARN") {
        return LEVEL_WARN;
    }
    if (sv == "ERROR") {
        return LEVEL_ERROR;
    }
    if (sv == "DEBUG") {
        return LEVEL_DEBUG;
    }
    return LEVEL_INVALID;
}

inline int64_t parse_ts(const char* s) noexcept {
    auto d2 = [&](int o) {
        return (s[o] - '0') * 10 + (s[o + 1] - '0');
    };
    auto d4 = [&](int o) {
        return (s[o] - '0') * 1000 + (s[o + 1] - '0') * 100 + (s[o + 2] - '0') * 10 + (s[o + 3] - '0');
    };
    struct tm t{};
    t.tm_year = d4(0) - 1900;
    t.tm_mon = d2(5) - 1;
    t.tm_mday = d2(8);
    t.tm_hour = d2(11);
    t.tm_min = d2(14);
    t.tm_sec = d2(17);
    return static_cast<int64_t>(timegm(&t));
}

inline int64_t parse_ts(std::string_view sv) noexcept {
    return parse_ts(sv.data());
}

inline int64_t parse_ts_str(const std::string& s) noexcept {
    if (s.size() < 19) {
        return 0;
    }
    return parse_ts(s.c_str());
}

inline std::string ts_to_iso(int64_t epoch) {
    time_t t = static_cast<time_t>(epoch);
    struct tm tm{};
    gmtime_r(&t, &tm);
    char buf[25]{};
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return {buf};
}

struct ParsedLine {
    int64_t timestamp{0};
    uint8_t level{LEVEL_INVALID};
    std::string_view message{};
};

inline bool parse_log_line(std::string_view sv, ParsedLine& out) noexcept {
    if (sv.size() < 27) {
        return false;
    }
    if (sv[4] != '-' || sv[7] != '-' || sv[10] != 'T' ||
        sv[13] != ':' || sv[16] != ':' || sv[19] != 'Z') {
        return false;
    }

    out.timestamp = parse_ts(sv.data());

    size_t pos = 20;
    while (pos < sv.size() && sv[pos] == ' ') {
        ++pos;
    }

    if (pos + 5 <= sv.size() && sv.substr(pos, 5) == "ERROR") {
        out.level = LEVEL_ERROR;
        pos += 5;
    } else if (pos + 5 <= sv.size() && sv.substr(pos, 5) == "DEBUG") {
        out.level = LEVEL_DEBUG;
        pos += 5;
    } else if (pos + 4 <= sv.size() && sv.substr(pos, 4) == "INFO") {
        out.level = LEVEL_INFO;
        pos += 4;
    } else if (pos + 4 <= sv.size() && sv.substr(pos, 4) == "WARN") {
        out.level = LEVEL_WARN;
        pos += 4;
    } else {
        return false;
    }

    while (pos < sv.size() && sv[pos] == ' ') {
        ++pos;
    }
    out.message = sv.substr(pos);
    return true;
}
