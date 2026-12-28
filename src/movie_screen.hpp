#pragma once

#include <SDL2/SDL.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// Single-file zlib-compressed RGB565LE video reader (legacy LRMV v1).
struct LrmvReader {
    std::FILE *fp{};
    int width{};
    int height{};
    int fps{15};
    int frames{};
    std::vector<std::uint32_t> offsets;
    std::vector<std::uint32_t> sizes;
    std::vector<std::uint8_t> comp_buf;
    std::vector<std::uint8_t> raw_buf;
    long cur_pos{-1};

    ~LrmvReader();

    void close();
    bool open(const std::string &path);
    bool read_frame(int frame_idx_1based);

  private:
    static std::uint32_t rd32(const std::uint8_t *p);
};

struct MoviePrefetchJob {
    std::string path;
    std::vector<std::uint8_t> *out_pixels{};
    int *out_w{};
    int *out_h{};
    int *out_frame{};
    int target_frame{};
    std::uint32_t tex_fmt{};
    SDL_mutex *mtx{};
};

int SDLCALL movie_prefetch_worker(void *arg);

struct MovieInfo {
    std::string id;
    std::string title;
    std::string dir;
    int fps{15};
    int frames{0};
    bool has_mpg{false};
    bool has_lrmv{false};
};

std::vector<MovieInfo> scan_movies(const std::string &data_dir);
