# Architecture — Luminous Dead

Luminous Dead is a native C++17 / SDL2 visual novel runtime built for **PSP (`480×272`)**, with desktop builds for Linux and Windows. It contains **no copyrighted game assets**; the Python toolchain converts a user's legal PC copy of *Dead Days* (YU-RIS `YPF v500`) into PSP-ready files.

## Directory Layout

```text
src/
  main.cpp             Entry point, screen state machine, input mapping, crash logger
  vn_engine.hpp/.cpp   Bytecode VM (.lrvn), rendering, backlog, rollback, save/load, voice mutex
  pak_archive.hpp/.cpp Zero-copy LRPK archive reader (binary search over sorted stems)
  music_player.hpp/.cpp Custom Luminous Dead BGM/SFX player UI
  museum.hpp/.cpp      CG gallery and personal collection export
  soft_ui.hpp/.cpp     Custom anti-aliased UI primitives and embedded font text renderer
  theme.hpp/.cpp       Dead Ash / custom themes and PC Original textbox style
  fonts_embedded.h     Generated bitmap font data (do not edit manually)
  logo_data.h          Generated logo image data (do not edit manually)
  font8x8.h            Tiny fallback debug font

tools/
  ypf_extract.py       Extracts YU-RIS YPF v500 archives from the PC install
  ystb_compile.py      Compiles YU-RIS YSTB bytecode into compact .lrvn scripts
  pack_pak.py          Packs voice/asset files into a single LRPK .pak
  build_dead_data.py End-to-end conversion orchestrator
  setup_gui.py         Desktop GUI launcher/installer & PSP troubleshooter
```

## Runtime Data Formats

- **`.lrvn` (Luminous VN bytecode):** Shared little-endian instruction stream parsed by `VnEngine`.
- **`LRPK` (`voice.pak`):** Single-file archive with sorted lowercase stems for fast binary-search lookup on PSP Memory Sticks.

## Code Style & Conventions

- C++ formatting follows `.clang-format` (LLVM base, 4-space indent, 110-column limit, no single-line `if` statements or loops).
- Run `clang-format -i src/*.cpp src/*.hpp` after editing C++ files.
- Do not format generated headers (`fonts_embedded.h`, `logo_data.h`).
- Keep audio/voice streaming thread-safe with `VoiceLock` (`SDL_mutex`).

## Building

- **PSP (`EBOOT.PBP`):** Built via `pspdev` / CMake.
- **Desktop (Linux/Windows):** Built via standard CMake with SDL2, SDL2_image, SDL2_mixer, vorbisfile, and zlib.
- **CI:** `.github/workflows/build.yml` produces release binaries on tags.
