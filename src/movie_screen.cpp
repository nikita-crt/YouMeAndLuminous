#include "movie_screen.hpp"

#include "mpeg_player.hpp"

#include <SDL2/SDL_image.h>
#include <zlib.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>

LrmvReader::~LrmvReader() {
    close();
}

std::uint32_t LrmvReader::rd32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

void LrmvReader::close() {
    if (fp != nullptr) {
        std::fclose(fp);
        fp = nullptr;
    }
    offsets.clear();
    sizes.clear();
    comp_buf.clear();
    raw_buf.clear();
    width = height = frames = 0;
    cur_pos = -1;
}

bool LrmvReader::open(const std::string &path) {
    close();
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr)
        return false;
    std::uint8_t hdr[24];
    if (std::fread(hdr, 1, sizeof hdr, f) != sizeof hdr || std::memcmp(hdr, "LRMV", 4) != 0) {
        std::fclose(f);
        return false;
    }
    const std::uint32_t ver = rd32(hdr + 4);
    const std::uint32_t w = rd32(hdr + 8);
    const std::uint32_t h = rd32(hdr + 12);
    const std::uint32_t fps_v = rd32(hdr + 16);
    const std::uint32_t n = rd32(hdr + 20);
    if (ver != 1u || w == 0 || h == 0 || w > 640 || h > 480 || fps_v == 0 || n == 0 || n > 100000u) {
        std::fclose(f);
        return false;
    }
    offsets.resize(n);
    sizes.resize(n);
    std::uint8_t idx[8];
    for (std::uint32_t i = 0; i < n; ++i) {
        if (std::fread(idx, 1, 8, f) != 8) {
            close();
            std::fclose(f);
            return false;
        }
        offsets[i] = rd32(idx);
        sizes[i] = rd32(idx + 4);
    }
    fp = f;
    width = static_cast<int>(w);
    height = static_cast<int>(h);
    fps = static_cast<int>(fps_v);
    frames = static_cast<int>(n);
    raw_buf.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 2u);
    cur_pos = static_cast<long>(24u + n * 8u);
    return true;
}

bool LrmvReader::read_frame(int frame_idx_1based) {
    if (fp == nullptr || frame_idx_1based < 1 || frame_idx_1based > frames)
        return false;
    const std::size_t i = static_cast<std::size_t>(frame_idx_1based - 1);
    const std::uint32_t off = offsets[i];
    const std::uint32_t csz = sizes[i];
    if (csz == 0 || csz > 4u * 1024u * 1024u)
        return false;
    if (cur_pos != static_cast<long>(off)) {
        if (std::fseek(fp, static_cast<long>(off), SEEK_SET) != 0) {
            cur_pos = -1;
            return false;
        }
        cur_pos = static_cast<long>(off);
    }
    comp_buf.resize(csz);
    if (std::fread(comp_buf.data(), 1, csz, fp) != csz) {
        cur_pos = -1;
        return false;
    }
    cur_pos += static_cast<long>(csz);
    uLongf dest_len = static_cast<uLongf>(raw_buf.size());
    return uncompress(raw_buf.data(), &dest_len, comp_buf.data(), static_cast<uLong>(csz)) == Z_OK &&
           dest_len == raw_buf.size();
}

int SDLCALL movie_prefetch_worker(void *arg) {
    MoviePrefetchJob *job = static_cast<MoviePrefetchJob *>(arg);
    SDL_Surface *surf = IMG_Load(job->path.c_str());
    if (surf != nullptr) {
        const int bpp = SDL_BYTESPERPIXEL(job->tex_fmt);
        const int pitch = surf->w * bpp;
        std::vector<std::uint8_t> pix(static_cast<std::size_t>(pitch) * static_cast<std::size_t>(surf->h));
        if (SDL_ConvertPixels(surf->w, surf->h, surf->format->format, surf->pixels, surf->pitch, job->tex_fmt,
                              pix.data(), pitch) == 0) {
            SDL_LockMutex(job->mtx);
            *job->out_pixels = std::move(pix);
            *job->out_w = surf->w;
            *job->out_h = surf->h;
            *job->out_frame = job->target_frame;
            SDL_UnlockMutex(job->mtx);
        }
        SDL_FreeSurface(surf);
    }
    delete job;
    return 0;
}

std::vector<MovieInfo> scan_movies(const std::string &data_dir) {
    static const struct {
        const char *id;
        const char *title;
    } kKnown[] = {
        {"opening", "Opening Movie"},
    };
    std::vector<MovieInfo> out;
    for (const auto &k : kKnown) {
        const std::string dir = data_dir + "/movies/" + k.id;
        MovieInfo info;
        info.id = k.id;
        info.title = k.title;
        info.dir = dir;

        MpegPlayer mpg_probe;
        if (mpg_probe.open(dir + "/video.mpg")) {
            info.fps = mpg_probe.fps;
            info.frames = mpg_probe.frames;
            info.has_mpg = true;
            mpg_probe.close();
            if (info.frames <= 0) {
                std::ifstream m(dir + "/meta.txt");
                for (std::string ml; std::getline(m, ml);) {
                    if (ml.rfind("frames=", 0) == 0)
                        info.frames = std::max(0, std::atoi(ml.c_str() + 7));
                }
            }
            if (info.frames > 0) {
                out.push_back(std::move(info));
                continue;
            }
        }
        LrmvReader probe;
        if (probe.open(dir + "/video.lrmv")) {
            info.fps = probe.fps;
            info.frames = probe.frames;
            info.has_lrmv = true;
            out.push_back(std::move(info));
            continue;
        }
        std::ifstream meta(dir + "/meta.txt");
        if (!meta)
            continue;
        for (std::string line; std::getline(meta, line);) {
            if (line.rfind("fps=", 0) == 0)
                info.fps = std::max(1, std::atoi(line.c_str() + 4));
            else if (line.rfind("frames=", 0) == 0)
                info.frames = std::max(0, std::atoi(line.c_str() + 7));
        }
        if (info.frames > 0)
            out.push_back(std::move(info));
    }
    return out;
}
