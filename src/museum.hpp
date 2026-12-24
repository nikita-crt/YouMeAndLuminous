#pragma once
// Live Digital Museum scanner & media viewer helpers for Luminous Rabbit (PSP & host).
// Reads ONLY local user-converted assets from data/ and user scans from collection/.

#include <SDL2/SDL.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lr {

struct MuseumEntry {
    std::string name; // display stem / filename
    std::string path; // full path on disk / ms0:
    bool is_se{};     // true for SE, false for BGM
};

class Museum {
  public:
    Museum(SDL_Renderer *renderer, std::string data_dir, std::string collection_dir);
    ~Museum();

    void refresh();
    void destroy_preview();

    [[nodiscard]] const std::vector<MuseumEntry> &audio() const {
        return audio_;
    }
    [[nodiscard]] const std::vector<MuseumEntry> &bg_images() const {
        return bg_images_;
    }
    [[nodiscard]] const std::vector<MuseumEntry> &char_images() const {
        return char_images_;
    }
    [[nodiscard]] const std::vector<MuseumEntry> &collection() const {
        return collection_;
    }

    [[nodiscard]] std::size_t bgm_count() const {
        return bgm_count_;
    }
    [[nodiscard]] std::size_t se_count() const {
        return se_count_;
    }
    [[nodiscard]] std::size_t script_count() const {
        return script_count_;
    }

    [[nodiscard]] const std::vector<MuseumEntry> &active_gallery() const {
        return gallery_chars_ ? char_images_ : bg_images_;
    }

    [[nodiscard]] SDL_Texture *get_preview(const std::string &path, int &out_w, int &out_h,
                                           bool immediate = false);

    int audio_sel{};
    int audio_scroll{};
    int gallery_sel{};
    int gallery_scroll{};
    bool gallery_chars_{};
    int collection_sel{};
    int collection_scroll{};
    bool fullscreen_{};

  private:
    SDL_Renderer *renderer_{};
    std::string data_dir_;
    std::string collection_dir_;

    std::vector<MuseumEntry> audio_;
    std::vector<MuseumEntry> bg_images_;
    std::vector<MuseumEntry> char_images_;
    std::vector<MuseumEntry> collection_;
    std::size_t bgm_count_{};
    std::size_t se_count_{};
    std::size_t script_count_{};

    SDL_Texture *preview_tex_{};
    std::string preview_path_;
    std::string pending_path_;
    std::uint32_t pending_since_ms_{};
    int preview_tex_w_{};
    int preview_tex_h_{};
    int preview_w_{};
    int preview_h_{};
    bool preview_failed_{};
};

void clamp_scroll(int sel, int &scroll, int count, int visible_rows);

} // namespace lr
