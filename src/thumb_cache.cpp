#include "thumb_cache.hpp"

#include <SDL2/SDL_image.h>

ThumbCache::ThumbCache(SDL_Renderer *r) : renderer_(r) {}

ThumbCache::~ThumbCache() {
    clear();
}

void ThumbCache::clear() {
    for (auto &kv : cache_) {
        if (kv.second != nullptr)
            SDL_DestroyTexture(kv.second);
    }
    cache_.clear();
}

SDL_Texture *ThumbCache::get(const std::string &data_dir, const std::string &bg_name) {
    if (bg_name.empty() || bg_name == "black" || bg_name == "white" ||
        bg_name.find(',') != std::string::npos) {
        return nullptr;
    }
    auto it = cache_.find(bg_name);
    if (it != cache_.end())
        return it->second;
#ifdef __PSP__
    if (cache_.size() >= 8u)
        clear();
#else
    if (cache_.size() >= 16u)
        clear();
#endif
    const std::string path =
        (bg_name.find('/') != std::string::npos) ? bg_name : (data_dir + "/bg/" + bg_name + ".png");
    SDL_Surface *surf = IMG_Load(path.c_str());
    if (surf == nullptr) {
        cache_[bg_name] = nullptr;
        return nullptr;
    }
    SDL_Texture *tex = nullptr;
    if (surf->w > 160 || surf->h > 100) {
        SDL_Surface *small = SDL_CreateRGBSurfaceWithFormat(0, 100, 56, 32, SDL_PIXELFORMAT_ABGR8888);
        if (small != nullptr) {
            SDL_BlitScaled(surf, nullptr, small, nullptr);
            tex = SDL_CreateTextureFromSurface(renderer_, small);
            SDL_FreeSurface(small);
        }
    }
    if (tex == nullptr)
        tex = SDL_CreateTextureFromSurface(renderer_, surf);
    SDL_FreeSurface(surf);
    cache_[bg_name] = tex;
    return tex;
}
