#pragma once
// Lean read-only LRPK v1 archive reader for Luminous Rabbit (PSP & host).
// Lets 17,555 voice lines live inside ONE contiguous data/voice.pak file:
//   - Drops USB copy time from ~1 hour to a few minutes
//   - Eliminates FAT32 32 KB cluster slack (~200-400 MB saved on Memory Stick)
//   - O(log N) binary-search lookup with ~380 KB RAM overhead
//
// Format (little-endian):
//   Header (24 bytes):
//     char     magic[4]     = "LRPK"
//     uint32_t version      = 1
//     uint32_t entry_count  = N
//     uint32_t reserved     = 0
//     uint64_t index_offset = byte offset to sorted index table
//   Data region: raw concatenated payloads (no recompression)
//   Index table (sorted ascending by lowercase name without extension):
//     uint16_t name_len
//     char     name[name_len]
//     uint64_t offset
//     uint32_t size

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace lr {

struct PakEntry {
    std::uint32_t name_off{};
    std::uint16_t name_len{};
    std::uint64_t offset{};
    std::uint32_t size{};
};

class PakArchive {
  public:
    PakArchive() = default;
    ~PakArchive();

    PakArchive(const PakArchive &) = delete;
    PakArchive &operator=(const PakArchive &) = delete;

    bool open(const std::string &path);
    bool reopen() const;
    void close();

    [[nodiscard]] bool is_open() const {
        return fp_ != nullptr;
    }
    [[nodiscard]] std::size_t size() const {
        return entries_.size();
    }

    // Reads entry payload (lowercase stem, e.g. "sor_0001") into `out`.
    // Returns false if archive is closed, entry not found, or I/O fails.
    bool read(const std::string &lower_stem, std::vector<std::uint8_t> &out) const;

  private:
    mutable std::FILE *fp_{};
    std::string path_;
    std::string name_pool_;
    std::vector<PakEntry> entries_;
};

} // namespace lr
