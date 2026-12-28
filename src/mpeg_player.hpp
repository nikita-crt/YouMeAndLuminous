#pragma once
// Lightweight MPEG-1 video reader using pl_mpeg (MIT) with integer YUV420 -> RGB565LE.
// Designed for 333 MHz PSP: ~14x smaller than LRMV v1 RGB565 zlib, 24 fps, ~65 KB/s I/O.

#include <cstdint>
#include <string>
#include <vector>

struct plm_t;

struct MpegPlayer {
    plm_t *plm{};
    int width{};
    int height{};
    int fps{24};
    int frames{};
    int decoded_frame{}; // 1-based index of last decoded frame in raw_buf
    std::vector<std::uint8_t> raw_buf; // RGB565LE (width * height * 2 bytes)

    MpegPlayer() = default;
    ~MpegPlayer();

    MpegPlayer(const MpegPlayer &) = delete;
    MpegPlayer &operator=(const MpegPlayer &) = delete;

    bool open(const std::string &path);
    void close();
    // Advance/decode up to 1-based target_frame; skips stale frames cleanly if behind clock.
    bool read_frame(int target_frame_1based);
    bool is_open() const { return plm != nullptr; }
};
