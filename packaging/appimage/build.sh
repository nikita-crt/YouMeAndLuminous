#!/usr/bin/env bash
set -euo pipefail

# Builds YouMeAndLuminousSetup-x86_64.AppImage — pure-Python Linux GUI installer &
# converter for You and Me and Her (Nitroplus NPK3) plus the bundled YouMeAndLuminous PC player
# and PSP EBOOT.PBP. Zero Mono, zero ffmpeg, zero copyrighted game assets!

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="${1:-$ROOT/dist_linux}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

APPDIR="$WORK/AppDir"
PLAYER_DIR="$APPDIR/usr/bin/pc_bin"
PLAYER_BIN="$PLAYER_DIR/YouMeAndLuminous"
PLAYER_LIBDIR="$APPDIR/usr/lib/player"
SETUP_STAGE="$WORK/pyinstaller"
mkdir -p "$PLAYER_DIR" "$PLAYER_LIBDIR" "$APPDIR/usr/lib" "$OUT_DIR"

echo "==> 1/3 Compiling Linux YouMeAndLuminous player..."
CXX="${CXX:-g++}"
read -r -a SDL_CFLAGS <<< "$(pkg-config --cflags sdl2 SDL2_ttf SDL2_image SDL2_mixer vorbisfile vorbis ogg)"
read -r -a SDL_LIBS <<< "$(pkg-config --libs sdl2 SDL2_ttf SDL2_image SDL2_mixer vorbisfile vorbis ogg)"

"$CXX" -std=c++17 -O2 -Wall -Wextra -I"$ROOT/src" \
  "$ROOT/src/main.cpp" \
  "$ROOT/src/museum.cpp" \
  "$ROOT/src/meta_state.cpp" \
  "$ROOT/src/music_player.cpp" \
  "$ROOT/src/movie_screen.cpp" \
  "$ROOT/src/mpeg_player.cpp" \
  "$ROOT/src/thumb_cache.cpp" \
  "$ROOT/src/pak_archive.cpp" \
  "$ROOT/src/soft_ui.cpp" \
  "$ROOT/src/theme.cpp" \
  "$ROOT/src/vn_audio.cpp" \
  "$ROOT/src/vn_engine.cpp" \
  "$ROOT/src/vn_render.cpp" \
  "$ROOT/src/vn_saves.cpp" \
  "$ROOT/src/vn_vm.cpp" \
  "${SDL_CFLAGS[@]}" "${SDL_LIBS[@]}" -lz -pthread -lm \
  -o "$PLAYER_BIN"
strip --strip-unneeded "$PLAYER_BIN" || true

should_exclude() {
  local name
  name="$(basename "$1")"
  case "$name" in
    linux-vdso.so*|ld-linux*.so*) return 0 ;;
    libc.so.*|libm.so.*|libpthread.so.*|libdl.so.*|librt.so.*|libresolv.so.*|libutil.so.*) return 0 ;;
    libstdc++.so.*|libgcc_s.so.*) return 0 ;;
    libz.so.*|libexpat.so.*|libuuid.so.*|libmount.so.*|libblkid.so.*|libselinux.so.*) return 0 ;;
    libGL*.so*|libEGL*.so*|libGLES*.so*|libOpenGL.so.*|libGLdispatch.so.*|libGLX*.so*) return 0 ;;
    libdrm*.so*|libgbm.so.*|libvulkan.so.*|libcuda*.so*|libnvidia*.so*) return 0 ;;
    libX11*.so*|libXau.so.*|libXdmcp.so.*|libXext.so.*|libXfixes.so.*|libXi.so.*|libXrandr.so.*|libXrender.so.*|libXcursor.so.*|libXss.so.*|libXinerama.so.*|libxcb*.so*) return 0 ;;
    libwayland-*.so*|libxkbcommon*.so*|libdecor*.so*) return 0 ;;
    libasound.so.*|libpulse*.so*|libpipewire*.so*|libjack*.so*|libsndio.so.*) return 0 ;;
    libdbus-1.so.*|libsystemd.so.*|libudev.so.*|libcap.so.*|libgcrypt.so.*|libgpg-error.so.*|liblz4.so.*|liblzma.so.*|libzstd.so.*) return 0 ;;
    libfontconfig.so.*|libfribidi.so.*|libgmp.so.*|libnettle.so.*|libhogweed.so.*|libgnutls.so.*|libp11-kit.so.*|libtasn1.so.*|libffi.so.*|libcom_err.so.*|libkrb5*.so*|libk5crypto.so.*|libkeyutils.so.*) return 0 ;;
    libglib-2.0.so.*|libgobject-2.0.so.*|libgmodule-2.0.so.*|libgio-2.0.so.*|libpcre*.so*) return 0 ;;
    libasyncns.so.*|libapparmor.so.*|libwrap.so.*|libnsl.so.*|libnss_*.so*|libbsd.so.*|libmd.so.*) return 0 ;;
    libusb-*.so*|libiconv.so.*|libintl.so.*) return 0 ;;
    libtinfo.so.*|libncurses*.so*|libreadline.so.*) return 0 ;;
    *) return 1 ;;
  esac
}

declare -A SEEN=()
queue=("$PLAYER_BIN")
while ((${#queue[@]} > 0)); do
  cur="${queue[0]}"
  queue=("${queue[@]:1}")
  while IFS= read -r lib; do
    [[ -z "$lib" || ! -f "$lib" ]] && continue
    base="$(basename "$lib")"
    [[ -n "${SEEN[$base]:-}" ]] && continue
    SEEN["$base"]=1
    if should_exclude "$base"; then continue; fi
    cp -L "$lib" "$PLAYER_LIBDIR/$base"
    chmod u+w "$PLAYER_LIBDIR/$base"
    queue+=("$PLAYER_LIBDIR/$base")
  done < <(ldd "$cur" 2>/dev/null | awk '/=> \// {print $3}')
done

echo "==> 2/3 Bundling YouMeAndLuminousSetup GUI (PyInstaller --onedir)..."
PY="${PYTHON:-python3}"
"$PY" -m PyInstaller --noconfirm --onedir \
  --name YouMeAndLuminousSetup \
  --distpath "$SETUP_STAGE/dist" \
  --workpath "$SETUP_STAGE/build" \
  --specpath "$SETUP_STAGE" \
  --paths "$ROOT/tools" \
  --collect-data certifi \
  --collect-all cryptography \
  --collect-all zstandard \
  --add-data "$ROOT/tools/npk3_extract.py:." \
  --add-data "$ROOT/tools/sq_compile.py:." \
  --add-data "$ROOT/tools/build_totono_data.py:." \
  --add-data "$ROOT/tools/pack_pak.py:." \
  --add-data "$ROOT/tools/build_movies.py:." \
  --add-data "$ROOT/assets/logo_120.png:." \
  "$ROOT/tools/setup_gui.py"

mv "$SETUP_STAGE/dist/YouMeAndLuminousSetup" "$APPDIR/usr/lib/setup"
chmod +x "$APPDIR/usr/lib/setup/YouMeAndLuminousSetup"

if [[ -n "${EBOOT_PATH:-}" && -f "$EBOOT_PATH" ]]; then
  cp "$EBOOT_PATH" "$APPDIR/usr/bin/EBOOT.PBP"
  echo "Bundled EBOOT.PBP from $EBOOT_PATH"
elif [[ -f "$ROOT/build/EBOOT.PBP" ]]; then
  cp "$ROOT/build/EBOOT.PBP" "$APPDIR/usr/bin/EBOOT.PBP"
  echo "Bundled EBOOT.PBP from $ROOT/build/EBOOT.PBP"
fi

cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
case "${1:-}" in
  --play|--version|-v|--help|-h)
    [ "$1" = "--play" ] && shift
    export LD_LIBRARY_PATH="$HERE/usr/lib/player${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    exec "$HERE/usr/bin/pc_bin/YouMeAndLuminous" "$@"
    ;;
  *)
    export LUMINOUS_TOTONO_APP_DIR="$HERE/usr/bin"
    if [ -z "${SSL_CERT_FILE:-}" ]; then
      for ca in /etc/ssl/certs/ca-certificates.crt /etc/pki/tls/certs/ca-bundle.crt /etc/ssl/ca-bundle.pem /etc/ssl/cert.pem; do
        if [ -f "$ca" ]; then
          export SSL_CERT_FILE="$ca"
          break
        fi
      done
    fi
    exec "$HERE/usr/lib/setup/YouMeAndLuminousSetup" "$@"
    ;;
esac
EOF
chmod +x "$APPDIR/AppRun"

cat > "$APPDIR/YouMeAndLuminousSetup.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=You Me and Luminous Setup
Comment=Install You and Me and Her on PSP and PC (bring your own game data)
Exec=YouMeAndLuminousSetup
Icon=youmeandluminous
Categories=Game;
Terminal=false
EOF

cp "$ROOT/assets/logo_120.png" "$APPDIR/youmeandluminous.png"
cp "$ROOT/assets/logo_120.png" "$APPDIR/.DirIcon"

APPIMAGETOOL="${APPIMAGETOOL:-}"
if [[ -z "$APPIMAGETOOL" ]]; then
  if command -v appimagetool >/dev/null 2>&1; then
    APPIMAGETOOL="$(command -v appimagetool)"
  else
    APPIMAGETOOL="$WORK/appimagetool"
    curl -fsSLo "$APPIMAGETOOL" \
      "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage"
    chmod +x "$APPIMAGETOOL"
  fi
fi

OUT_APPIMAGE="$OUT_DIR/YouMeAndLuminousSetup-x86_64.AppImage"
echo "==> 3/3 Packaging $OUT_APPIMAGE..."
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$APPIMAGETOOL" "$APPDIR" "$OUT_APPIMAGE"
chmod +x "$OUT_APPIMAGE"
ls -lh "$OUT_APPIMAGE"
