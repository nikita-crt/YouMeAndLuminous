#pragma once

namespace lr {

// Internal hooks used by VnEngine::VnEngine() and ~VnEngine().
void vn_audio_install_postmix();
void vn_audio_clear_postmix();

} // namespace lr
