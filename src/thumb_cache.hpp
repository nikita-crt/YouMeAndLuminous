#pragma once

#include <SDL2/SDL.h>

#include <map>
#include <string>

// Small LRU-ish texture cache sized for the PSP's 2 MB VRAM budget.
class ThumbCache {
  public:
    explicit ThumbCache(SDL_Renderer *r);
    ~ThumbCache();

    void clear();
    SDL_Texture *get(const std::string &data_dir, const std::string &bg_name);

  private:
    SDL_Renderer *renderer_{};
    std::map<std::string, SDL_Texture *> cache_;
};
