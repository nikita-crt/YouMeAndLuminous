#include "pak_archive.hpp"

#include <algorithm>
#include <cstring>

namespace lr {
namespace {

std::uint16_t read_u16_le(const std::uint8_t *p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t read_u32_le(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t read_u64_le(const std::uint8_t *p) {
    return static_cast<std::uint64_t>(read_u32_le(p)) |
           (static_cast<std::uint64_t>(read_u32_le(p + 4)) << 32);
}

bool seek_abs(std::FILE *fp, std::uint64_t pos) {
#if defined(_WIN32)
    return _fseeki64(fp, static_cast<__int64>(pos), SEEK_SET) == 0;
#elif defined(__PSP__)
    return std::fseek(fp, static_cast<long>(pos), SEEK_SET) == 0;
#else
    return fseeko(fp, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
}

} // namespace

PakArchive::~PakArchive() {
    close();
}

void PakArchive::close() {
    if (fp_ != nullptr) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
    path_.clear();
    name_pool_.clear();
    entries_.clear();
}

bool PakArchive::open(const std::string &path) {
    close();
    std::FILE *fp = std::fopen(path.c_str(), "rb");
    if (fp == nullptr)
        return false;

    std::uint8_t hdr[24];
    if (std::fread(hdr, 1, sizeof hdr, fp) != sizeof hdr) {
        std::fclose(fp);
        return false;
    }
    if (std::memcmp(hdr, "LRPK", 4) != 0) {
        std::fclose(fp);
        return false;
    }
    const std::uint32_t version = read_u32_le(hdr + 4);
    const std::uint32_t count = read_u32_le(hdr + 8);
    const std::uint64_t index_off = read_u64_le(hdr + 16);
    if (version != 1 || count > 200000u) {
        std::fclose(fp);
        return false;
    }
    if (!seek_abs(fp, index_off)) {
        std::fclose(fp);
        return false;
    }

    entries_.reserve(count);
    name_pool_.reserve(static_cast<std::size_t>(count) * 12u);

    std::uint8_t buf[16];
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint8_t len_b[2];
        if (std::fread(len_b, 1, 2, fp) != 2) {
            close();
            std::fclose(fp);
            return false;
        }
        const std::uint16_t name_len = read_u16_le(len_b);
        if (name_len == 0 || name_len > 256) {
            close();
            std::fclose(fp);
            return false;
        }
        const std::uint32_t name_off = static_cast<std::uint32_t>(name_pool_.size());
        name_pool_.resize(name_pool_.size() + name_len);
        if (std::fread(&name_pool_[name_off], 1, name_len, fp) != name_len) {
            close();
            std::fclose(fp);
            return false;
        }
        if (std::fread(buf, 1, 12, fp) != 12) {
            close();
            std::fclose(fp);
            return false;
        }
        PakEntry e;
        e.name_off = name_off;
        e.name_len = name_len;
        e.offset = read_u64_le(buf);
        e.size = read_u32_le(buf + 8);
        entries_.push_back(e);
    }

    path_ = path;
    fp_ = fp;
    return true;
}

bool PakArchive::reopen() const {
    if (path_.empty())
        return false;
    if (fp_ != nullptr) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
    fp_ = std::fopen(path_.c_str(), "rb");
    return fp_ != nullptr;
}

bool PakArchive::read(const std::string &lower_stem, std::vector<std::uint8_t> &out) const {
    if (fp_ == nullptr || entries_.empty() || lower_stem.empty())
        return false;

    std::size_t lo = 0;
    std::size_t hi = entries_.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        const PakEntry &e = entries_[mid];
        const int cmp = std::memcmp(name_pool_.data() + e.name_off, lower_stem.data(),
                                    std::min<std::size_t>(e.name_len, lower_stem.size()));
        const int full_cmp =
            (cmp != 0) ? cmp
                       : (e.name_len < lower_stem.size() ? -1 : (e.name_len > lower_stem.size() ? 1 : 0));
        if (full_cmp == 0) {
            if (e.size == 0 || e.size > 16u * 1024u * 1024u)
                return false;
            out.resize(e.size);
            for (int attempt = 0; attempt < 2; ++attempt) {
                if (fp_ != nullptr && seek_abs(fp_, e.offset) &&
                    std::fread(out.data(), 1, e.size, fp_) == e.size) {
                    return true;
                }
                // After PSP suspend/resume, ms0: FILE* handles go stale — reopen once.
                if (attempt == 0 && !reopen())
                    break;
            }
            out.clear();
            return false;
        }
        if (full_cmp < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return false;
}

} // namespace lr
