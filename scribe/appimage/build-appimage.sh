#!/bin/bash
# Assembles a self-contained AppImage of Scribe: the executable, the office
# libraries it links and dlopen()s, the GTK/VCL plug-in and its dependencies,
# and the share/ data tree scriberc points at.
set -euo pipefail

REPO_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BUILD_DIR=${BUILD_DIR:-"$REPO_ROOT/build"}
OUT_DIR=${OUT_DIR:-"$BUILD_DIR/scribe-appimage"}
APP_ID=librestudio-scribe
APPDIR="$OUT_DIR/$APP_ID.AppDir"
INSTDIR="$BUILD_DIR/instdir"
INSTPROG="$INSTDIR/program"

usage() {
    cat <<USAGE
Usage: $(basename "$0") [options]

  --build-dir DIR   CMake build directory containing instdir (default: $REPO_ROOT/build)
  --out DIR         Where to create the AppDir and .AppImage (default: BUILD_DIR/scribe-appimage)
  -h, --help        Show this help

Set APPMAGETOOL to the path of appimagetool if it is not in PATH.
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) BUILD_DIR=$2; shift 2 ;;
        --out) OUT_DIR=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 1 ;;
    esac
done

INSTDIR="$BUILD_DIR/instdir"
INSTPROG="$INSTDIR/program"
OUT_DIR=${OUT_DIR:-"$BUILD_DIR/scribe-appimage"}
APPDIR="$OUT_DIR/$APP_ID.AppDir"
PROGRAM_DIR="$APPDIR/usr/lib/scribe/program"
SHARE_DIR="$APPDIR/usr/lib/scribe/share"

for f in "$INSTPROG/scribe" "$INSTPROG/scriberc" "$INSTPROG/services.rdb"; do
    [ -e "$f" ] || { echo "Missing build artifact: $f" >&2; exit 1; }
done
for tool in ldd strip python3; do
    command -v "$tool" >/dev/null || { echo "$tool is required" >&2; exit 1; }
done

APPMAGETOOL=${APPMAGETOOL:-$(command -v appimagetool || true)}
if [ -z "$APPMAGETOOL" ] || [ ! -x "$APPMAGETOOL" ]; then
    cat >&2 <<'MSG'
appimagetool is required. Set its path explicitly, for example:

  APPMAGETOOL=$HOME/pets/tools/appimagetool.AppImage scribe/appimage/build-appimage.sh
MSG
    exit 1
fi

rm -rf "$APPDIR"
mkdir -p "$PROGRAM_DIR" "$SHARE_DIR"

# The binary plus the libraries that are dlopen()ed as UNO components or VCL
# plug-ins and so do not appear in scribe's own DT_NEEDED list.  Everything else
# is found by walking ldd from these roots.
LO_ROOTS=(
    libscribeuilo.so libcodeserviceslo.so libconfigmgrlo.so libdesktopbe1lo.so
    libdocmodello.so libfsstoragelo.so libgcc3_uno.so libi18npoollo.so
    liblnglo.so liblocaledata_en.so liblocaledata_euro.so libpackage2lo.so
    libstocserviceslo.so libucb1lo.so libucpfile1lo.so libuuilo.so
    libavmedialo.so libchart2apilo.so libdbtoolslo.so libeditenglo.so
    libsvxcorelo.so libsvxlo.so libunoxmllo.so libxolo.so libxstorlo.so
    libfps_officelo.so libvclplug_gtk3lo.so
)

GDK_PIXBUF_LOADER_DIR=$(pkg-config --variable=gdk_pixbuf_moduledir gdk-pixbuf-2.0 2>/dev/null || true)
[ -n "$GDK_PIXBUF_LOADER_DIR" ] || GDK_PIXBUF_LOADER_DIR=/usr/lib64/gdk-pixbuf-2.0/2.10.0/loaders
SVG_LOADER="$GDK_PIXBUF_LOADER_DIR/libpixbufloader_svg.so"

declare -A LO_LIBS=()
declare -A SYS_LIBS=()

ldd_deps() {
    env -u LD_PRELOAD ldd "$1" 2>/dev/null |
        awk '{ if ($2 == "=>" && $3 ~ /^\//) print $3; else if ($1 ~ /^\//) print $1 }'
}

for root in "${LO_ROOTS[@]}"; do
    path="$INSTPROG/$root"
    [ -e "$path" ] || { echo "Missing office library: $path" >&2; exit 1; }
    LO_LIBS["$root"]=1
    while IFS= read -r dep; do
        [ -n "$dep" ] || continue
        case "$dep" in
            "$INSTPROG"/*)
                LO_LIBS["${dep##*/}"]=1
                ;;
            /usr/NX/*)
                ;;
            /lib/*|/lib64/*|/usr/lib/*|/usr/lib64/*)
                name=${dep##*/}
                case "$name" in
                    ld-linux*|libc.so.6|libpthread.so.0|libdl.so.2|librt.so.1|libm.so.6|libresolv.so.2|libnsl.so.1|libutil.so.1)
                        ;;
                    *)
                        if [ -z "${SYS_LIBS[$name]:-}" ]; then
                            SYS_LIBS["$name"]=$dep
                        fi
                        ;;
                esac
                ;;
        esac
    done < <(ldd_deps "$path")
done

if [ -f "$SVG_LOADER" ]; then
    while IFS= read -r dep; do
        [ -n "$dep" ] || continue
        case "$dep" in
            /usr/NX/*) ;;
            /lib/*|/lib64/*|/usr/lib/*|/usr/lib64/*)
                name=${dep##*/}
                case "$name" in
                    ld-linux*|libc.so.6|libpthread.so.0|libdl.so.2|librt.so.1|libm.so.6|libresolv.so.2|libnsl.so.1|libutil.so.1) ;;
                    *) if [ -z "${SYS_LIBS[$name]:-}" ]; then SYS_LIBS["$name"]=$dep; fi ;;
                esac
                ;;
        esac
    done < <(ldd_deps "$SVG_LOADER")
fi

install -m 755 "$INSTPROG/scribe" "$PROGRAM_DIR/scribe"
for name in "${!LO_LIBS[@]}"; do
    install -m 755 "$INSTPROG/$name" "$PROGRAM_DIR/$name"
done
for name in "${!SYS_LIBS[@]}"; do
    if [ -e "$PROGRAM_DIR/$name" ]; then
        continue
    fi
    install -m 755 "${SYS_LIBS[$name]}" "$PROGRAM_DIR/$name"
done

if [ -f "$SVG_LOADER" ]; then
    mkdir -p "$PROGRAM_DIR/gdk-pixbuf-loaders"
    install -m 755 "$SVG_LOADER" "$PROGRAM_DIR/gdk-pixbuf-loaders/$(basename "$SVG_LOADER")"
fi

# Strip debug info and make every ELF look for its neighbours next to itself,
# not in the build tree this package was assembled from.
python3 - "$PROGRAM_DIR" "$INSTPROG" <<'PY'
import pathlib
import subprocess
import sys

program = pathlib.Path(sys.argv[1])
build_program = sys.argv[2].encode()
for path in program.rglob("*"):
    if not path.is_file():
        continue
    data = path.read_bytes()
    if data[:4] != b"\x7fELF":
        continue
    subprocess.run(["strip", "--strip-unneeded", str(path)], check=False)
    data = bytearray(path.read_bytes())
    for suffix in (b":\0", b"\0"):
        needle = build_program + suffix
        pos = data.find(needle)
        if pos < 0:
            continue
        replacement = b"$ORIGIN\0"
        replacement += b"\0" * (len(needle) - len(replacement))
        data[pos : pos + len(needle)] = replacement
        path.write_bytes(data)
        break
PY

if [ -f "$PROGRAM_DIR/gdk-pixbuf-loaders/libpixbufloader_svg.so" ] &&
   command -v gdk-pixbuf-query-loaders >/dev/null; then
    gdk-pixbuf-query-loaders "$PROGRAM_DIR/gdk-pixbuf-loaders/libpixbufloader_svg.so" \
        > "$PROGRAM_DIR/loaders.cache.in"
    sed -i "s|$APPDIR|@APPDIR@|g" "$PROGRAM_DIR/loaders.cache.in"
fi

for f in scriberc bootstraprc unorc services.rdb types.rdb; do
    if [ -e "$INSTPROG/$f" ]; then
        install -m 644 "$INSTPROG/$f" "$PROGRAM_DIR/$f"
    fi
done
for f in "$INSTPROG"/types/*.rdb; do
    mkdir -p "$PROGRAM_DIR/types"
    install -m 644 "$f" "$PROGRAM_DIR/types/$(basename "$f")"
done
mkdir -p "$PROGRAM_DIR/classes"

cp -a "$INSTDIR/share/registry" "$SHARE_DIR/"
cp -a "$INSTDIR/share/basic" "$SHARE_DIR/"
cp -a "$INSTDIR/share/filter" "$SHARE_DIR/"
cp -a "$INSTDIR/share/palette" "$SHARE_DIR/"
mkdir -p "$SHARE_DIR/config/soffice.cfg/modules"
for dir in "$INSTDIR/share/config/soffice.cfg"/*; do
    name=$(basename "$dir")
    [ "$name" = modules ] && continue
    cp -a "$dir" "$SHARE_DIR/config/soffice.cfg/"
done
cp -a "$INSTDIR/share/config/soffice.cfg/modules/Scribe" "$SHARE_DIR/config/soffice.cfg/modules/"
cp -a "$INSTDIR/share/config"/images_*.zip "$SHARE_DIR/config/"

install -m 755 "$REPO_ROOT/scribe/appimage/AppRun" "$APPDIR/AppRun"
install -m 644 "$REPO_ROOT/scribe/appimage/librestudio-scribe.desktop" \
    "$APPDIR/$APP_ID.desktop"
install -m 644 "$REPO_ROOT/sysui/desktop/icons/hicolor/128x128/apps/librestudio-scribe.png" \
    "$APPDIR/$APP_ID.png"
for size in 16 24 32 48 128; do
    dest="$APPDIR/usr/share/icons/hicolor/${size}x${size}/apps"
    mkdir -p "$dest"
    install -m 644 "$REPO_ROOT/sysui/desktop/icons/hicolor/${size}x${size}/apps/librestudio-scribe.png" \
        "$dest/librestudio-scribe.png"
done
mkdir -p "$APPDIR/usr/share/icons/hicolor/scalable/apps" "$APPDIR/usr/share/applications"
install -m 644 "$REPO_ROOT/sysui/desktop/icons/hicolor/scalable/apps/librestudio-scribe.svg" \
    "$APPDIR/usr/share/icons/hicolor/scalable/apps/librestudio-scribe.svg"
install -m 644 "$REPO_ROOT/scribe/appimage/librestudio-scribe.desktop" \
    "$APPDIR/usr/share/applications/$APP_ID.desktop"

IMAGE="$OUT_DIR/LibreStudio-Scribe-x86_64.AppImage"
rm -f "$IMAGE"
ARCH=x86_64 "$APPMAGETOOL" "$APPDIR" "$IMAGE"

echo
echo "Built: $IMAGE"
ls -lh "$IMAGE"
