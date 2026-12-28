#include "mpeg_player.hpp"

#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"

#include <algorithm>
#include <cmath>

namespace {

inline std::uint16_t clamp_u8(int v) {
    if (v < 0)
        return 0;
    if (v > 255)
        return 255;
    return static_cast<std::uint16_t>(v);
}

// Fast pure-integer BT.601 limited-range YUV420p -> RGB565LE (zero floating point on PSP!).
void yuv420_to_rgb565(const plm_frame_t *frame, std::uint16_t *dst, int w, int h) {
    const std::uint8_t *y_plane = frame->y.data;
    const std::uint8_t *cb_plane = frame->cb.data;
    const std::uint8_t *cr_plane = frame->cr.data;
    const int y_stride = static_cast<int>(frame->y.width);
    const int c_stride = static_cast<int>(frame->cb.width);

    for (int y = 0; y < h; ++y) {
        const std::uint8_t *yp = y_plane + y * y_stride;
        const std::uint8_t *cbp = cb_plane + (y >> 1) * c_stride;
        const std::uint8_t *crp = cr_plane + (y >> 1) * c_stride;
        std::uint16_t *out = dst + y * w;
        for (int x = 0; x < w; x += 2) {
            const int cb = static_cast<int>(cbp[x >> 1]) - 128;
            const int cr = static_cast<int>(crp[x >> 1]) - 128;
            const int r_off = (359 * cr) >> 8;
            const int g_off = (88 * cb + 183 * cr) >> 8;
            const int b_off = (454 * cb) >> 8;

            const int y0 = static_cast<int>(yp[x]);
            const std::uint16_t r0 = clamp_u8(y0 + r_off);
            const std::uint16_t g0 = clamp_u8(y0 - g_off);
            const std::uint16_t b0 = clamp_u8(y0 + b_off);
            out[x] = static_cast<std::uint16_t>(((r0 & 0xF8u) << 8) | ((g0 & 0xFCu) << 3) | (b0 >> 3));

            if (x + 1 < w) {
                const int y1 = static_cast<int>(yp[x + 1]);
                const std::uint16_t r1 = clamp_u8(y1 + r_off);
                const std::uint16_t g1 = clamp_u8(y1 - g_off);
                const std::uint16_t b1 = clamp_u8(y1 + b_off);
                out[x + 1] =
                    static_cast<std::uint16_t>(((r1 & 0xF8u) << 8) | ((g1 & 0xFCu) << 3) | (b1 >> 3));
            }
        }
    }
}

} // namespace

MpegPlayer::~MpegPlayer() {
    close();
}

void MpegPlayer::close() {
    if (plm != nullptr) {
        plm_destroy(plm);
        plm = nullptr;
    }
    raw_buf.clear();
    width = 0;
    height = 0;
    fps = 24;
    frames = 0;
    decoded_frame = 0;
}

bool MpegPlayer::open(const std::string &path) {
    close();
    plm_t *p = plm_create_with_filename(path.c_str());
    if (p == nullptr)
        return false;
    plm_set_audio_enabled(p, 0);
    plm_set_video_enabled(p, 1);

    const int w = plm_get_width(p);
    const int h = plm_get_height(p);
    const double fr = plm_get_framerate(p);
    const double dur = plm_get_duration(p);
    if (w <= 0 || h <= 0 || w > 640 || h > 480) {
        plm_destroy(p);
        return false;
    }

    plm = p;
    width = w;
    height = h;
    fps = std::max(1, static_cast<int>(std::lround(fr > 1.0 ? fr : 24.0)));
    frames = (dur > 0.0) ? std::max(1, static_cast<int>(std::lround(dur * fps))) : 0;
    raw_buf.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 2u);
    decoded_frame = 0;
    return true;
}

bool MpegPlayer::read_frame(int target_frame_1based) {
    if (plm == nullptr || target_frame_1based < 1)
        return false;
    if (target_frame_1based == decoded_frame)
        return true;

    plm_frame_t *frame = nullptr;
    // Cap catch-up per tick so heavy frames never freeze the PSP UI loop.
    int steps = 0;
    while (decoded_frame < target_frame_1based && steps < 6) {
        frame = plm_decode_video(plm);
        if (frame == nullptr)
            return false;
        ++decoded_frame;
        ++steps;
    }
    if (frame == nullptr)
        return false;

    yuv420_to_rgb565(frame, reinterpret_cast<std::uint16_t *>(raw_buf.data()), width, height);
    return true;
}
