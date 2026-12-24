#include "museum.hpp"

#include <SDL2/SDL_image.h>

#include <dirent.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <initializer_list>

namespace lr {
namespace {

std::string to_lower(std::string s) {
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool has_ext(const std::string &name, std::initializer_list<const char *> exts) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos)
        return false;
    const std::string ext = to_lower(name.substr(dot));
    for (const char *wanted : exts) {
        if (ext == wanted)
            return true;
    }
    return false;
}

std::vector<MuseumEntry> scan_dir(const std::string &dir_path, std::initializer_list<const char *> exts,
                                  bool is_se) {
    std::vector<MuseumEntry> out;
    DIR *dir = opendir(dir_path.c_str());
    if (dir == nullptr)
        return out;
    while (struct dirent *ent = readdir(dir)) {
        if (ent->d_name[0] == '.')
            continue;
        const std::string fname = ent->d_name;
        if (!has_ext(fname, exts))
            continue;
        const std::size_t dot = fname.rfind('.');
        const std::string stem = (dot == std::string::npos) ? fname : fname.substr(0, dot);
        out.push_back(MuseumEntry{stem, dir_path + "/" + fname, is_se});
    }
    closedir(dir);
    std::sort(out.begin(), out.end(),
              [](const MuseumEntry &a, const MuseumEntry &b) { return to_lower(a.name) < to_lower(b.name); });
    return out;
}

std::size_t count_order_scripts(const std::string &order_path) {
    std::ifstream in(order_path);
    if (!in)
        return 0;
    std::size_t n = 0;
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
            line.pop_back();
        if (!line.empty())
            ++n;
    }
    return n;
}

} // namespace

void clamp_scroll(int sel, int &scroll, int count, int visible_rows) {
    if (count <= visible_rows) {
        scroll = 0;
        return;
    }
    if (sel < scroll)
        scroll = sel;
    if (sel >= scroll + visible_rows)
        scroll = sel - visible_rows + 1;
    scroll = std::max(0, std::min(scroll, count - visible_rows));
}

Museum::Museum(SDL_Renderer *renderer, std::string data_dir, std::string collection_dir)
    : renderer_(renderer), data_dir_(std::move(data_dir)), collection_dir_(std::move(collection_dir)) {
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    refresh();
}

Museum::~Museum() {
    destroy_preview();
}

void Museum::destroy_preview() {
    if (preview_tex_ != nullptr) {
        SDL_DestroyTexture(preview_tex_);
        preview_tex_ = nullptr;
    }
    preview_path_.clear();
    pending_path_.clear();
    pending_since_ms_ = 0;
    preview_tex_w_ = 0;
    preview_tex_h_ = 0;
    preview_w_ = 0;
    preview_h_ = 0;
    preview_failed_ = false;
}

void Museum::refresh() {
    audio_.clear();
    auto bgms = scan_dir(data_dir_ + "/bgm", {".ogg"}, false);
    auto ses = scan_dir(data_dir_ + "/se", {".ogg"}, true);
    bgm_count_ = bgms.size();
    se_count_ = ses.size();
    audio_.reserve(bgms.size() + ses.size());
    for (auto &e : bgms)
        audio_.push_back(std::move(e));
    for (auto &e : ses)
        audio_.push_back(std::move(e));

    bg_images_ = scan_dir(data_dir_ + "/bg", {".png", ".jpg", ".jpeg"}, false);
    char_images_ = scan_dir(data_dir_ + "/char", {".png", ".jpg", ".jpeg"}, false);
    collection_ = scan_dir(collection_dir_, {".png", ".jpg", ".jpeg"}, false);
    script_count_ = count_order_scripts(data_dir_ + "/scripts/order.txt");

    if (!audio_.empty())
        audio_sel = std::max(0, std::min(audio_sel, static_cast<int>(audio_.size()) - 1));
    else
        audio_sel = 0;
    const auto &gal = active_gallery();
    if (!gal.empty())
        gallery_sel = std::max(0, std::min(gallery_sel, static_cast<int>(gal.size()) - 1));
    else
        gallery_sel = 0;
    if (!collection_.empty())
        collection_sel = std::max(0, std::min(collection_sel, static_cast<int>(collection_.size()) - 1));
    else
        collection_sel = 0;
}

SDL_Texture *Museum::get_preview(const std::string &path, int &out_w, int &out_h, bool immediate) {
    if (path.empty()) {
        destroy_preview();
        out_w = 0;
        out_h = 0;
        return nullptr;
    }
    if (path == preview_path_) {
        pending_path_.clear();
        pending_since_ms_ = 0;
        out_w = preview_w_;
        out_h = preview_h_;
        return preview_failed_ ? nullptr : preview_tex_;
    }

    // Debounce Memory Stick PNG decoding when scrolling quickly through BG/CG lists
    // so rapid D-pad presses never thrash PSP RAM / VRAM.
    constexpr std::uint32_t kDebounceMs = 180;
    const std::uint32_t now = SDL_GetTicks();
    if (!immediate) {
        if (pending_path_ != path) {
            pending_path_ = path;
            pending_since_ms_ = now;
        }
        if (now - pending_since_ms_ < kDebounceMs) {
            out_w = preview_w_;
            out_h = preview_h_;
            return preview_tex_;
        }
    }
    pending_path_.clear();
    pending_since_ms_ = 0;

    SDL_Surface *surf = IMG_Load(path.c_str());
    if (surf == nullptr) {
        preview_path_ = path;
        preview_failed_ = true;
        preview_w_ = 0;
        preview_h_ = 0;
        out_w = 0;
        out_h = 0;
        return nullptr;
    }

    // Safety guard for real PSP VRAM (~2 MB): skip oversized un-resized user images.
    constexpr int kMaxDim = 1024;
    if (surf->w <= 0 || surf->h <= 0 || surf->w > kMaxDim || surf->h > kMaxDim) {
        SDL_FreeSurface(surf);
        preview_path_ = path;
        preview_failed_ = true;
        preview_w_ = 0;
        preview_h_ = 0;
        out_w = 0;
        out_h = 0;
        return nullptr;
    }

    // Convert once to RGBA8888 and reuse the existing streaming texture when dimensions match
    // (100% of converted BGs are 480x272) — eliminates PSP VRAM fragmentation completely.
    SDL_Surface *rgba = SDL_ConvertSurfaceFormat(surf, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(surf);
    if (rgba == nullptr) {
        preview_path_ = path;
        preview_failed_ = true;
        out_w = 0;
        out_h = 0;
        return nullptr;
    }

    if (preview_tex_ == nullptr || preview_tex_w_ != rgba->w || preview_tex_h_ != rgba->h) {
        if (preview_tex_ != nullptr) {
            SDL_DestroyTexture(preview_tex_);
            preview_tex_ = nullptr;
        }
        preview_tex_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                         rgba->w, rgba->h);
        if (preview_tex_ != nullptr) {
            SDL_SetTextureBlendMode(preview_tex_, SDL_BLENDMODE_BLEND);
            preview_tex_w_ = rgba->w;
            preview_tex_h_ = rgba->h;
        } else {
            preview_tex_w_ = 0;
            preview_tex_h_ = 0;
        }
    }

    if (preview_tex_ != nullptr) {
        SDL_UpdateTexture(preview_tex_, nullptr, rgba->pixels, rgba->pitch);
        preview_path_ = path;
        preview_w_ = rgba->w;
        preview_h_ = rgba->h;
        preview_failed_ = false;
    } else {
        preview_path_ = path;
        preview_w_ = 0;
        preview_h_ = 0;
        preview_failed_ = true;
    }
    SDL_FreeSurface(rgba);
    out_w = preview_w_;
    out_h = preview_h_;
    return preview_failed_ ? nullptr : preview_tex_;
}

} // namespace lr
