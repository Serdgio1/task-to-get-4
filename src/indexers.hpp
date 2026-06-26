#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "log_parser.hpp"

struct SearchResult {
    std::string timestamp;
    uint8_t level;
    std::string message;
};

struct BuildStats {
    int64_t line_count = 0;
    int64_t indexed_count = 0;
    int64_t index_size_bytes = 0;
    int64_t min_ts = 0;
    int64_t max_ts = 0;
};

struct SearchParams {
    int64_t start_ts = 0;
    int64_t end_ts = 0;
    uint8_t level_mask = 0xFF;
    std::string query;
    int limit = 500;
};

#pragma pack(push, 1)
struct IndexEntry {
    int64_t timestamp;
    uint8_t level;
    int64_t offset;
};
#pragma pack(pop)
static_assert(sizeof(IndexEntry) == 17);

struct BlockEntry {
    int64_t min_ts;
    int64_t max_ts;
    int64_t file_offset;
};

struct PartEntry {
    int64_t timestamp;
    int64_t offset;
};

static bool level_in_mask(uint8_t level, uint8_t mask) {
    return (mask >> level) & 1u;
}

static std::string_view strip_eol(std::string_view sv) {
    while (!sv.empty() && (sv.back() == '\n' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return sv;
}

static bool icontains(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    std::string nl(needle);
    for (auto& c : nl) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    auto eq = [](char a, char b) {
        return tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b);
    };
    return std::search(haystack.begin(), haystack.end(), nl.begin(), nl.end(), eq) != haystack.end();
}

class NoIndexSearcher {
public:
    static constexpr const char* NAME = "NoIndex";
    static constexpr const char* DESC = "Full sequential scan, no index";

    BuildStats build(const std::string& path) {
        path_ = path;
        stats_ = {};
        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return stats_;
        }
        char line[8192];
        bool first = true;
        while (fgets(line, sizeof(line), fp)) {
            ParsedLine pl;
            if (parse_log_line(strip_eol(std::string_view(line)), pl)) {
                if (first) {
                    stats_.min_ts = pl.timestamp;
                    first = false;
                }
                stats_.max_ts = pl.timestamp;
                ++stats_.line_count;
            }
        }
        fclose(fp);
        return stats_;
    }

    std::vector<SearchResult> search(const std::string& path, const SearchParams& p) const {
        std::vector<SearchResult> out;
        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return out;
        }
        char line[8192];
        while (fgets(line, sizeof(line), fp)) {
            ParsedLine pl;
            if (!parse_log_line(strip_eol(std::string_view(line)), pl)) {
                continue;
            }
            if (p.start_ts && pl.timestamp < p.start_ts) {
                continue;
            }
            if (p.end_ts && pl.timestamp > p.end_ts) {
                break;
            }
            if (!level_in_mask(pl.level, p.level_mask)) {
                continue;
            }
            if (!p.query.empty() && !icontains(pl.message, p.query)) {
                continue;
            }
            out.push_back({ts_to_iso(pl.timestamp), pl.level, std::string(pl.message)});
            if (static_cast<int>(out.size()) >= p.limit) {
                break;
            }
        }
        fclose(fp);
        return out;
    }

    const BuildStats& stats() const {
        return stats_;
    }

private:
    std::string path_;
    BuildStats stats_;
};

class OffsetIndexSearcher {
public:
    static constexpr const char* NAME = "OffsetIndex";
    static constexpr const char* DESC = "Full per-line offset index, binary search on timestamps";

    enum class Reader { BUFFERED, MMAP, CHUNKS };

    BuildStats build(const std::string& path, Reader reader = Reader::BUFFERED) {
        path_ = path;
        entries_.clear();
        stats_ = {};
        switch (reader) {
            case Reader::BUFFERED:
                build_fread(path);
                break;
            case Reader::MMAP:
                build_mmap(path);
                break;
            case Reader::CHUNKS:
                build_chunks(path);
                break;
        }
        stats_.indexed_count = static_cast<int64_t>(entries_.size());
        stats_.index_size_bytes = static_cast<int64_t>(entries_.size() * sizeof(IndexEntry));
        return stats_;
    }

    std::vector<SearchResult> search(const std::string& path, const SearchParams& p) const {
        std::vector<SearchResult> out;
        if (entries_.empty()) {
            return out;
        }

        auto lo = entries_.begin();
        if (p.start_ts) {
            lo = std::lower_bound(entries_.begin(), entries_.end(), p.start_ts,
                [](const IndexEntry& e, int64_t v) { return e.timestamp < v; });
        }
        auto hi = entries_.end();
        if (p.end_ts) {
            hi = std::upper_bound(entries_.begin(), entries_.end(), p.end_ts,
                [](int64_t v, const IndexEntry& e) { return v < e.timestamp; });
        }

        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return out;
        }

        char line[8192];
        for (auto it = lo; it != hi && static_cast<int>(out.size()) < p.limit; ++it) {
            if (!level_in_mask(it->level, p.level_mask)) {
                continue;
            }
            fseeko(fp, static_cast<off_t>(it->offset), SEEK_SET);
            if (!fgets(line, sizeof(line), fp)) {
                continue;
            }
            ParsedLine pl;
            if (!parse_log_line(strip_eol(std::string_view(line)), pl)) {
                continue;
            }
            if (!p.query.empty() && !icontains(pl.message, p.query)) {
                continue;
            }
            out.push_back({ts_to_iso(pl.timestamp), pl.level, std::string(pl.message)});
        }
        fclose(fp);
        return out;
    }

    const BuildStats& stats() const {
        return stats_;
    }

private:
    std::string path_;
    std::vector<IndexEntry> entries_;
    BuildStats stats_;

    void update_ts(int64_t ts) {
        if (stats_.line_count == 0) {
            stats_.min_ts = ts;
        }
        stats_.max_ts = ts;
    }

    void build_fread(const std::string& path) {
        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return;
        }
        static char fbuf[1 << 20];
        setvbuf(fp, fbuf, _IOFBF, sizeof(fbuf));
        char line[8192];
        int64_t off = 0;
        while (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            ParsedLine pl;
            if (parse_log_line(strip_eol(std::string_view(line, len)), pl)) {
                entries_.push_back({pl.timestamp, pl.level, off});
                update_ts(pl.timestamp);
                ++stats_.line_count;
            }
            off += static_cast<int64_t>(len);
        }
        fclose(fp);
    }

    void build_mmap(const std::string& path) {
        int fd = open(path.c_str(), O_RDONLY);
        if (fd < 0) {
            return;
        }
        struct stat st{};
        fstat(fd, &st);
        size_t fsize = static_cast<size_t>(st.st_size);
        if (!fsize) {
            close(fd);
            return;
        }
        char* data = static_cast<char*>(mmap(nullptr, fsize, PROT_READ, MAP_PRIVATE, fd, 0));
        close(fd);
        if (data == MAP_FAILED) {
            return;
        }
        madvise(data, fsize, MADV_SEQUENTIAL);
        const char* p = data;
        const char* end = data + fsize;
        while (p < end) {
            const char* nl = static_cast<const char*>(memchr(p, '\n', static_cast<size_t>(end - p)));
            const char* line_end = nl ? nl : end;
            ParsedLine pl;
            if (parse_log_line(strip_eol(std::string_view(p, line_end - p)), pl)) {
                entries_.push_back({pl.timestamp, pl.level, static_cast<int64_t>(p - data)});
                update_ts(pl.timestamp);
                ++stats_.line_count;
            }
            p = nl ? nl + 1 : end;
        }
        munmap(data, fsize);
    }

    void build_chunks(const std::string& path) {
        static const size_t CHUNK = 64 * 1024;
        static const size_t MAX_LINE = 8192;
        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return;
        }
        std::vector<char> buf(CHUNK + MAX_LINE);
        size_t rem_size = 0;
        int64_t rem_off = 0;
        while (true) {
            size_t nr = fread(buf.data() + rem_size, 1, CHUNK, fp);
            size_t total = rem_size + nr;
            if (!nr) {
                if (rem_size) {
                    ParsedLine pl;
                    if (parse_log_line(strip_eol(std::string_view(buf.data(), rem_size)), pl)) {
                        entries_.push_back({pl.timestamp, pl.level, rem_off});
                        update_ts(pl.timestamp);
                        ++stats_.line_count;
                    }
                }
                break;
            }
            size_t start = 0;
            for (size_t i = 0; i < total; ++i) {
                if (buf[i] == '\n') {
                    size_t e = i;
                    if (e > start && buf[e - 1] == '\r') {
                        --e;
                    }
                    ParsedLine pl;
                    if (parse_log_line(std::string_view(buf.data() + start, e - start), pl)) {
                        entries_.push_back({pl.timestamp, pl.level, rem_off + static_cast<int64_t>(start)});
                        update_ts(pl.timestamp);
                        ++stats_.line_count;
                    }
                    start = i + 1;
                }
            }
            size_t new_rem = total - start;
            if (new_rem && start) {
                memmove(buf.data(), buf.data() + start, new_rem);
            }
            rem_off += static_cast<int64_t>(start);
            rem_size = new_rem;
        }
        fclose(fp);
    }
};

class BlockIndexSearcher {
public:
    static constexpr const char* NAME = "BlockIndex";
    static constexpr const char* DESC = "Sparse checkpoint every 500 lines, seek then sequential scan";

    static constexpr int BLOCK_SIZE = 500;

    BuildStats build(const std::string& path) {
        path_ = path;
        blocks_.clear();
        stats_ = {};

        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return stats_;
        }

        char line[8192];
        int64_t byte_off = 0;
        int64_t blk_start_off = 0;
        int64_t blk_min = 0;
        int64_t blk_max = 0;
        int blk_count = 0;
        bool blk_started = false;

        while (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            ParsedLine pl;
            if (parse_log_line(strip_eol(std::string_view(line, len)), pl)) {
                if (!blk_started) {
                    blk_min = pl.timestamp;
                    blk_start_off = byte_off;
                    blk_started = true;
                }
                blk_max = pl.timestamp;
                if (stats_.line_count == 0) {
                    stats_.min_ts = pl.timestamp;
                }
                stats_.max_ts = pl.timestamp;
                ++stats_.line_count;
                if (++blk_count >= BLOCK_SIZE) {
                    blocks_.push_back({blk_min, blk_max, blk_start_off});
                    blk_count = 0;
                    blk_started = false;
                }
            }
            byte_off += static_cast<int64_t>(len);
        }
        if (blk_started) {
            blocks_.push_back({blk_min, blk_max, blk_start_off});
        }
        fclose(fp);

        stats_.indexed_count = static_cast<int64_t>(blocks_.size());
        stats_.index_size_bytes = static_cast<int64_t>(blocks_.size() * sizeof(BlockEntry));
        return stats_;
    }

    std::vector<SearchResult> search(const std::string& path, const SearchParams& p) const {
        std::vector<SearchResult> out;
        if (blocks_.empty()) {
            return out;
        }

        size_t start_blk = 0;
        if (p.start_ts) {
            auto it = std::upper_bound(blocks_.begin(), blocks_.end(), p.start_ts,
                [](int64_t v, const BlockEntry& b) { return v < b.min_ts; });
            if (it != blocks_.begin()) {
                --it;
            }
            start_blk = static_cast<size_t>(it - blocks_.begin());
        }

        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return out;
        }

        char line[8192];
        bool done = false;

        for (size_t bi = start_blk; bi < blocks_.size() && !done; ++bi) {
            const BlockEntry& blk = blocks_[bi];
            if (p.end_ts && blk.min_ts > p.end_ts) {
                break;
            }

            int64_t next_off = std::numeric_limits<int64_t>::max();
            if (bi + 1 < blocks_.size()) {
                next_off = blocks_[bi + 1].file_offset;
            }

            fseeko(fp, static_cast<off_t>(blk.file_offset), SEEK_SET);

            while (!done) {
                if (static_cast<int64_t>(ftello(fp)) >= next_off) {
                    break;
                }
                if (!fgets(line, sizeof(line), fp)) {
                    done = true;
                    break;
                }
                ParsedLine pl;
                if (!parse_log_line(strip_eol(std::string_view(line)), pl)) {
                    continue;
                }
                if (p.start_ts && pl.timestamp < p.start_ts) {
                    continue;
                }
                if (p.end_ts && pl.timestamp > p.end_ts) {
                    done = true;
                    break;
                }
                if (!level_in_mask(pl.level, p.level_mask)) {
                    continue;
                }
                if (!p.query.empty() && !icontains(pl.message, p.query)) {
                    continue;
                }
                out.push_back({ts_to_iso(pl.timestamp), pl.level, std::string(pl.message)});
                if (static_cast<int>(out.size()) >= p.limit) {
                    done = true;
                    break;
                }
            }
        }
        fclose(fp);
        return out;
    }

    const BuildStats& stats() const {
        return stats_;
    }

private:
    std::string path_;
    std::vector<BlockEntry> blocks_;
    BuildStats stats_;
};

class LevelPartitionedIndex {
public:
    static constexpr const char* NAME = "LevelPartitioned";
    static constexpr const char* DESC = "One sorted offset array per level, iterates only matching levels";

    BuildStats build(const std::string& path) {
        path_ = path;
        for (auto& v : parts_) {
            v.clear();
        }
        stats_ = {};

        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return stats_;
        }
        static char fbuf[1 << 20];
        setvbuf(fp, fbuf, _IOFBF, sizeof(fbuf));

        char line[8192];
        int64_t off = 0;
        while (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            ParsedLine pl;
            if (parse_log_line(strip_eol(std::string_view(line, len)), pl)) {
                parts_[pl.level].push_back({pl.timestamp, off});
                if (stats_.line_count == 0) {
                    stats_.min_ts = pl.timestamp;
                }
                stats_.max_ts = pl.timestamp;
                ++stats_.line_count;
            }
            off += static_cast<int64_t>(len);
        }
        fclose(fp);

        int64_t total = 0;
        for (const auto& v : parts_) {
            total += static_cast<int64_t>(v.size());
        }
        stats_.indexed_count = total;
        stats_.index_size_bytes = total * static_cast<int64_t>(sizeof(PartEntry));
        return stats_;
    }

    std::vector<SearchResult> search(const std::string& path, const SearchParams& p) const {
        std::vector<SearchResult> out;

        struct Cursor {
            const PartEntry* it;
            const PartEntry* end;
            uint8_t level;
        };
        std::vector<Cursor> cursors;
        for (uint8_t lv = 0; lv < 4; ++lv) {
            if (!level_in_mask(lv, p.level_mask) || parts_[lv].empty()) {
                continue;
            }
            const PartEntry* begin = parts_[lv].data();
            const PartEntry* end = begin + parts_[lv].size();
            if (p.start_ts) {
                begin = std::lower_bound(begin, end, p.start_ts,
                    [](const PartEntry& e, int64_t v) { return e.timestamp < v; });
            }
            if (begin != end) {
                cursors.push_back({begin, end, lv});
            }
        }
        if (cursors.empty()) {
            return out;
        }

        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) {
            return out;
        }

        char line[8192];
        while (static_cast<int>(out.size()) < p.limit) {
            int best = -1;
            int64_t best_ts = std::numeric_limits<int64_t>::max();
            for (size_t i = 0; i < cursors.size(); ++i) {
                if (cursors[i].it != cursors[i].end && cursors[i].it->timestamp < best_ts) {
                    best_ts = cursors[i].it->timestamp;
                    best = static_cast<int>(i);
                }
            }
            if (best < 0) {
                break;
            }
            if (p.end_ts && best_ts > p.end_ts) {
                break;
            }

            Cursor& c = cursors[best];
            fseeko(fp, static_cast<off_t>(c.it->offset), SEEK_SET);
            ++c.it;

            if (!fgets(line, sizeof(line), fp)) {
                continue;
            }
            ParsedLine pl;
            if (!parse_log_line(strip_eol(std::string_view(line)), pl)) {
                continue;
            }
            if (!p.query.empty() && !icontains(pl.message, p.query)) {
                continue;
            }
            out.push_back({ts_to_iso(pl.timestamp), pl.level, std::string(pl.message)});
        }
        fclose(fp);
        return out;
    }

    const BuildStats& stats() const {
        return stats_;
    }

private:
    std::string path_;
    std::array<std::vector<PartEntry>, 4> parts_;
    BuildStats stats_;
};
