#!/bin/bash
set -euo pipefail

C35_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEPS_ROOT="/home/nebbagiveup/Documents/xnu/xnu-12377-hakios-deps"
SDK="/home/nebbagiveup/Documents/xnu/sdks/iPhoneOS16.5.sdk"
MESA_WORK="$DEPS_ROOT/build/mesa"
MESA_SRC="$MESA_WORK/mesa-25.0.7"
MESA_BUILD="$MESA_WORK/build-panfrost"
SYSROOT="$MESA_WORK/sysroot"
DESTDIR="$MESA_WORK/out-panfrost"
VENV="$MESA_WORK/.venv"

CC="$DEPS_ROOT/host/bin/xnu-clang"
CXX="$DEPS_ROOT/host/bin/xnu-clang++"
INSTALL_NAME_TOOL="$DEPS_ROOT/host/bin/install_name_tool"
STRIP="$DEPS_ROOT/host/bin/strip"
CODESIGN="$DEPS_ROOT/host/bin/codesign"

echo "[1/5] Building hakios libdrm bridge..."
mkdir -p "$SYSROOT/lib/pkgconfig" "$SYSROOT/include"
cp -f "$C35_ROOT/drm/include/xf86drm.h" "$SYSROOT/include/"
cp -f "$C35_ROOT/drm/include/xf86drmMode.h" "$SYSROOT/include/"

"$CC" -arch arm64 -isysroot "$SDK" -mios-version-min=16.0 -Os -Wall -Wextra \
    -I"$C35_ROOT/drm/include" -I"$MESA_SRC/include" \
    -dynamiclib -install_name /hakios/lib/libdrm.2.dylib \
    -framework IOKit -framework CoreFoundation \
    -Wl,-adhoc_codesign \
    -o "$SYSROOT/lib/libdrm.2.dylib" \
    "$C35_ROOT/drm/hakios_drm.c"
ln -sf libdrm.2.dylib "$SYSROOT/lib/libdrm.dylib"

cat > "$SYSROOT/lib/pkgconfig/libdrm.pc" <<EOF
prefix=$SYSROOT
exec_prefix=\${prefix}
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: libdrm
Description: Hakios Panfrost DRM bridge
Version: 2.4.122
Libs: -L\${libdir} -ldrm
Cflags: -I\${includedir} -I$MESA_SRC/include -DHAVE_HAKIOS_DRM=1
EOF

cat > "$SYSROOT/lib/pkgconfig/zlib.pc" <<EOF
prefix=$SDK/usr
exec_prefix=\${prefix}
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: zlib
Description: iOS SDK libz
Version: 1.2.11
Libs: -lz
Cflags:
EOF

echo "[2/5] Writing Meson cross-file..."
cat > "$MESA_WORK/cross-arm64.ini" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
objc = '$CC'
ar = '/usr/bin/llvm-ar'
strip = '/usr/bin/llvm-strip'
pkg-config = '/usr/bin/pkg-config'
python = '$VENV/bin/python3'
python3 = '$VENV/bin/python3'

[built-in options]
c_args = ['-arch', 'arm64', '-isysroot', '$SDK', '-mios-version-min=16.0', '-D_DARWIN_C_SOURCE', '-DHAVE_HAKIOS_DRM=1', '-Wno-deprecated-declarations']
cpp_args = ['-arch', 'arm64', '-isysroot', '$SDK', '-mios-version-min=16.0', '-D_DARWIN_C_SOURCE', '-DHAVE_HAKIOS_DRM=1', '-Wno-deprecated-declarations']
objc_args = ['-arch', 'arm64', '-isysroot', '$SDK', '-mios-version-min=16.0', '-D_DARWIN_C_SOURCE', '-DHAVE_HAKIOS_DRM=1', '-Wno-deprecated-declarations']
c_link_args = ['-arch', 'arm64', '-isysroot', '$SDK', '-mios-version-min=16.0', '-Wl,-adhoc_codesign']
cpp_link_args = ['-arch', 'arm64', '-isysroot', '$SDK', '-mios-version-min=16.0', '-Wl,-adhoc_codesign']
objc_link_args = ['-arch', 'arm64', '-isysroot', '$SDK', '-mios-version-min=16.0', '-Wl,-adhoc_codesign']

[host_machine]
system = 'darwin'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
EOF

echo "[3/6] Configuring Mesa 25.0.7 Panfrost..."
export PATH="$VENV/bin:$PATH"
export PKG_CONFIG_LIBDIR="$SYSROOT/lib/pkgconfig"
unset PKG_CONFIG_PATH || true

if [ "${CLEAN:-0}" = "1" ] || [ ! -f "$MESA_BUILD/build.ninja" ]; then
    rm -rf "$MESA_BUILD"
    "$VENV/bin/meson" setup "$MESA_BUILD" "$MESA_SRC" \
        --cross-file="$MESA_WORK/cross-arm64.ini" \
        --prefix=/hakios \
        --libdir=lib \
        -Dplatforms= \
        -Degl=enabled \
        -Dgles1=disabled \
        -Dgles2=enabled \
        -Dopengl=false \
        -Dglx=disabled \
        -Dgbm=disabled \
        -Dglvnd=disabled \
        -Dgallium-drivers=panfrost \
        -Dvulkan-drivers= \
        -Dllvm=disabled \
        -Dzstd=disabled \
        -Dvalgrind=disabled \
        -Dlibunwind=disabled \
        -Dexpat=disabled \
        -Dxmlconfig=disabled \
        -Dbuildtype=release \
        -Db_ndebug=true \
        -Dstrip=true
fi

echo "[4/6] Building Mesa Panfrost..."
ninja -C "$MESA_BUILD" -j"$(nproc)"

echo "[5/6] Staging stripped & signed dylibs..."
rm -rf "$DESTDIR"
DESTDIR="$DESTDIR" ninja -C "$MESA_BUILD" install
cp -a "$SYSROOT/lib/libdrm.2.dylib" "$DESTDIR/hakios/lib/"
mkdir -p "$DESTDIR/hakios/include" "$DESTDIR/hakios/bin"
cp -a "$SYSROOT/include/xf86drm.h" "$SYSROOT/include/xf86drmMode.h" "$DESTDIR/hakios/include/"

LIBDIR="$DESTDIR/hakios/lib"
GALLIUM_DYLIB="$(find "$LIBDIR" -maxdepth 1 -type f -name 'libgallium-*.dylib' | head -n1)"
GALLIUM_BASE="$(basename "$GALLIUM_DYLIB")"

fix_dylib() {
    local f="$1"
    local id="$2"
    chmod u+w "$f"
    "$INSTALL_NAME_TOOL" -id "/hakios/lib/$id" "$f" || true
    "$INSTALL_NAME_TOOL" -change "@rpath/$GALLIUM_BASE" "/hakios/lib/$GALLIUM_BASE" "$f" || true
    "$INSTALL_NAME_TOOL" -change "@rpath/libgallium_dri.dylib" "/hakios/lib/$GALLIUM_BASE" "$f" || true
    "$INSTALL_NAME_TOOL" -change "@rpath/libdrm.2.dylib" "/hakios/lib/libdrm.2.dylib" "$f" || true
    "$INSTALL_NAME_TOOL" -change "@rpath/libEGL.1.dylib" "/hakios/lib/libEGL.1.dylib" "$f" || true
    "$INSTALL_NAME_TOOL" -change "@rpath/libGLESv2.2.dylib" "/hakios/lib/libGLESv2.2.dylib" "$f" || true
    "$STRIP" -x "$f" || true
    "$CODESIGN" -fs - "$f" >/dev/null 2>&1 || true
}

for d in "$LIBDIR"/lib*.dylib; do
    [ -L "$d" ] && continue
    [ -f "$d" ] || continue
    base="$(basename "$d")"
    fix_dylib "$d" "$base"
done

echo "[6/6] Building Gate D1 gl_test..."
ln -sf libdrm.2.dylib "$LIBDIR/libdrm.dylib"
"$CC" -arch arm64 -isysroot "$SDK" -mios-version-min=16.0 -Os -Wall -Wextra \
    -I"$DESTDIR/hakios/include" \
    -L"$LIBDIR" -lEGL -lGLESv2 -ldrm \
    -framework IOKit -framework CoreFoundation \
    -Wl,-adhoc_codesign \
    -o "$DESTDIR/hakios/bin/gl_test" \
    "$C35_ROOT/tests/gl_test.c"
"$INSTALL_NAME_TOOL" -change "@rpath/libEGL.1.dylib" "/hakios/lib/libEGL.1.dylib" "$DESTDIR/hakios/bin/gl_test" || true
"$INSTALL_NAME_TOOL" -change "@rpath/libGLESv2.2.dylib" "/hakios/lib/libGLESv2.2.dylib" "$DESTDIR/hakios/bin/gl_test" || true
"$INSTALL_NAME_TOOL" -change "@rpath/libdrm.2.dylib" "/hakios/lib/libdrm.2.dylib" "$DESTDIR/hakios/bin/gl_test" || true
"$STRIP" -x "$DESTDIR/hakios/bin/gl_test" || true
"$CODESIGN" -fs - "$DESTDIR/hakios/bin/gl_test" >/dev/null 2>&1 || true

ls -lh "$LIBDIR" "$DESTDIR/hakios/bin/gl_test"
du -sh "$LIBDIR"

