cmake_minimum_required(VERSION 3.16)
project(YouMeAndLuminous LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SDL2 REQUIRED)

add_executable(${PROJECT_NAME}
    src/main.cpp
    src/museum.cpp
    src/meta_state.cpp
    src/music_player.cpp
    src/movie_screen.cpp
    src/mpeg_player.cpp
    src/thumb_cache.cpp
    src/pak_archive.cpp
    src/soft_ui.cpp
    src/theme.cpp
    src/vn_audio.cpp
    src/vn_engine.cpp
    src/vn_render.cpp
    src/vn_saves.cpp
    src/vn_vm.cpp
)

target_compile_options(${PROJECT_NAME} PRIVATE -O2 -Wall -Wextra)
target_link_libraries(${PROJECT_NAME} PRIVATE
    SDL2_ttf
    SDL2_image
    SDL2_mixer
    SDL2::SDL2main
    SDL2::SDL2
    harfbuzz
    freetype
    bz2
    jpeg
    png16
    z
    vorbisfile
    vorbis
    ogg
    modplug
    pthread
    m
)

create_pbp_file(
    TARGET ${PROJECT_NAME}
    TITLE "You Me and Luminous"
    ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/assets/ICON0.PNG"
    BACKGROUND_PATH "${CMAKE_CURRENT_SOURCE_DIR}/assets/PIC1.PNG"
    VERSION 01.00
)
