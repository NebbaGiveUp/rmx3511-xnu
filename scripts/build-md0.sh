#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
XNU_ROOT="${XNU_ROOT:-$HOME/Documents/xnu}"
OUT="${1:-$REPO_DIR/out/md0.apfs}"
MD0_MODE="${MD0_MODE:-qemu}"

mkdir -p "$(dirname "$OUT")"

if [ "$MD0_MODE" = "stage5" ] || [ "$MD0_MODE" = "stage6" ]; then
    HAKIOS="$XNU_ROOT/hakios-xnu-kernel"
    US="$HAKIOS/userland/userland"
    L="${XNU_CLANG_DIR:-/usr/bin}"
    XNU_CC="$XNU_ROOT/xnu-12377-hakios-deps/host/bin/xnu-clang"
    SDK="$XNU_ROOT/sdks/iPhoneOS16.5.sdk"
    XNU_DYN=("$XNU_CC" -arch arm64 -isysroot "$SDK" -Wl,-adhoc_codesign -O1)
    IOS_DIR="${IOS_DIR:-$XNU_ROOT/ios165}"
    PLACE="$HAKIOS/kernel/host/llvm/place-kernel.py"
    W="$(mktemp -d)"
    cleanup() { rm -rf "$W"; }
    trap cleanup EXIT

    CFLAGS="-target arm64-apple-darwin -Os -ffreestanding -fno-builtin -fno-stack-protector -I$HAKIOS/lib/libmini"
    mkdir -p "$W/obj" "$W/root/sbin" "$W/root/bin" "$W/root/lib" "$W/root/etc" "$W/root/share" "$W/root/LaunchDaemons" "$W/root/flash" "$W/root/dev" "$W/root/mnt" "$W/root/tmp"

    IPHONEOS_DEPLOYMENT_TARGET=16.5 "$L/clang" $CFLAGS -c "$HAKIOS/lib/libmini/mini.c" -o "$W/obj/mini.o"
    IPHONEOS_DEPLOYMENT_TARGET=16.5 "$L/clang" $CFLAGS -c "$HAKIOS/lib/libmini/start.S" -o "$W/obj/start.o"

    build_static() {
        local src="$1" dst="$2" name
        name="$(basename "$dst")"
        IPHONEOS_DEPLOYMENT_TARGET=16.5 "$L/clang" $CFLAGS -c "$src" -o "$W/obj/$name.o"
        "$L/ld64.lld" -arch arm64 -platform_version 2 16.5 16.5 -e _start -adhoc_codesign -no_fixup_chains -o "$W/obj/$name.lld" "$W/obj/$name.o" "$W/obj/mini.o" "$W/obj/start.o"
        python3 "$PLACE" --program "$W/obj/$name.lld" "$dst" >/dev/null
        python3 - "$dst" <<'PY'
import hashlib, struct, sys

path = sys.argv[1]
data = bytearray(open(path, "rb").read())
ncmds = struct.unpack_from("<I", data, 16)[0]
at = 32
for _ in range(ncmds):
    cmd, sz = struct.unpack_from("<II", data, at)
    if cmd == 0x1d:  # LC_CODE_SIGNATURE
        cs_off, _ = struct.unpack_from("<II", data, at + 8)
        sb_magic, _, cnt = struct.unpack_from(">III", data, cs_off)
        assert sb_magic == 0xFADE0CC0, f"unexpected SuperBlob magic {sb_magic:#x}"
        for i in range(cnt):
            slot_type, slot_off = struct.unpack_from(">II", data, cs_off + 12 + i * 8)
            if slot_type == 0:
                cd_off = cs_off + slot_off
                cd_magic, _, _, _, hash_off, _, _, n_code, code_limit, hash_size, hash_type, _, page_shift = struct.unpack_from(">9I4B", data, cd_off)
                assert cd_magic == 0xFADE0C02 and hash_type == 2 and hash_size == 32
                ps = 1 << page_shift
                for p in range(n_code):
                    chunk = data[p * ps : min((p + 1) * ps, code_limit)]
                    data[cd_off + hash_off + p * 32 : cd_off + hash_off + (p + 1) * 32] = hashlib.sha256(chunk).digest()
        break
    at += sz
else:
    raise SystemExit(f"missing LC_CODE_SIGNATURE in {path}")
open(path, "wb").write(data)
PY
        chmod 755 "$dst"
    }

    build_static "$REPO_DIR/loader/stage0_rmx3511.c" "$W/root/sbin/launchd"
    build_static "$HAKIOS/init/init.c" "$W/root/sbin/init"
    build_static "$HAKIOS/init/child.c" "$W/root/bin/child"
    "${XNU_DYN[@]}" -o "$W/root/bin/hello_dyn" "$US/src/hello_dyn.c"
    chmod 755 "$W/root/bin/hello_dyn"

    cp "$IOS_DIR/var.skel" "$W/root/etc/var.skel"
    python3 -c "import sys; sys.stdout.buffer.write(bytes((i*31 + (i>>8)) & 0xff for i in range(300000)))" > "$W/root/share/pattern.bin"

    if [ "$MD0_MODE" = "stage5" ]; then
        echo "HakiOS RMX3511 Stage 5 CLI ($(date +%Y-%m-%d_%H:%M))" > "$W/root/etc/motd"
        cp "$US/rc.darwin" "$W/root/etc/rc"
    else
        echo "HakiOS RMX3511 Stage 6 SpringBoard ($(date +%Y-%m-%d_%H:%M))" > "$W/root/etc/motd"
        "${XNU_DYN[@]}" -framework CoreFoundation -o "$W/root/bin/svc_test" "$US/src/svc_test.c"
        "${XNU_DYN[@]}" -Wno-four-char-constants -framework CoreFoundation -framework IOSurface -o "$W/root/bin/surf_test" "$US/src/surf_test.c"
        "${XNU_DYN[@]}" -Wno-four-char-constants -framework CoreFoundation -framework IOKit -framework IOSurface -o "$W/root/bin/mali_test" "$US/src/mali_test.c"
        "${XNU_DYN[@]}" -framework CoreFoundation -lMobileGestalt -o "$W/root/bin/mg_test" "$US/src/mg_test.c"
        "${XNU_DYN[@]}" -o "$W/root/bin/cpu_test" "$US/src/cpu_test.c"
        "${XNU_DYN[@]}" -o "$W/root/bin/thermald" "$US/src/thermald.c"
        "${XNU_DYN[@]}" -o "$W/root/bin/rwtouch" "$US/src/rwtouch.c"
        chmod 755 "$W/root/bin/"*

        "${XNU_DYN[@]}" -I"$US/src" -dynamiclib -install_name /hakios/lib/libhakios.dylib -framework CoreFoundation -framework IOKit -lobjc -o "$W/root/lib/libhakios.dylib" "$US/src/inject.c"
        "${XNU_DYN[@]}" -I"$US/src" -dynamiclib -install_name /hakios/lib/libhakios-sb.dylib -framework CoreFoundation -framework IOKit -lobjc -o "$W/root/lib/libhakios-sb.dylib" "$US/src/inject_sb.c"
        MESA_OUT="$XNU_ROOT/xnu-12377-hakios-deps/build/mesa/out-panfrost/hakios"
        if [ -d "$MESA_OUT/lib" ] && [ -x "$MESA_OUT/bin/gl_test" ]; then
            cp -a "$MESA_OUT/lib/"lib*.dylib "$W/root/lib/"
            cp -a "$MESA_OUT/bin/gl_test" "$W/root/bin/gl_test"
         chmod 755 "$W/root/bin/gl_test"
         if [ -f "$REPO_DIR/gl/gl_panfrost.c" ] && [ -f "$MESA_OUT/lib/libEGL.1.dylib" ] && [ -f "$MESA_OUT/lib/libGLESv2.2.dylib" ]; then
             GL_XML="$XNU_ROOT/xnu-12377-hakios-deps/build/mesa/mesa-25.0.7/src/mapi/glapi/registry/gl.xml"
             llvm-objdump --macho --exports-trie "$MESA_OUT/lib/libGLESv2.2.dylib"                  | grep -oE "_gl[A-Za-z0-9_]+" | sed "s/^_//" | sort -u > "$W/obj/exported-gl.txt"
             python3 "$US/mkeagl.py" "$US/src/eagl_slots.txt" "$GL_XML" "$W/obj/exported-gl.txt" "$US/src/eagl.c" > "$W/obj/eagl_gen.h"
             python3 "$REPO_DIR/gl/prep-eagl.py" "$US/src/eagl.c" "$W/obj/eagl.c"
             "${XNU_DYN[@]}" -dynamiclib -install_name /hakios/lib/libhakios-gl.dylib                  -I"$W/obj" -I"$US/src" -I"$MESA_OUT/include"                  -framework CoreFoundation -framework IOKit -framework IOSurface -lobjc                  -I"$REPO_DIR/drm/include" -I"$XNU_ROOT/xnu-12377-hakios-deps/build/mesa/mesa-25.0.7/include" "$MESA_OUT/lib/libEGL.1.dylib" "$MESA_OUT/lib/libGLESv2.2.dylib" "$MESA_OUT/lib/libdrm.2.dylib"                  -o "$W/root/lib/libhakios-gl.dylib"                  "$W/obj/eagl.c" "$REPO_DIR/gl/gl_panfrost.c"
         fi
     fi
        chmod 755 "$W/root/lib/"*.dylib

        printf "%s\n" "/hakios/lib/libhakios.dylib backboardd containermanagerd containermanagerd_system" "/hakios/lib/libhakios-sb.dylib SpringBoard" > "$W/root/etc/inject.conf"
        cp "$US/rc.launchd" "$W/root/etc/rc"
        cp "$US/rc.jobs" "$W/root/etc/rc.jobs"
        echo "/hakios/bin/mali_test" >> "$W/root/etc/rc.jobs"
        if [ -x "$W/root/bin/gl_test" ]; then
            echo "/hakios/bin/gl_test" >> "$W/root/etc/rc.jobs"
        fi
        [ "${QUIET:-1}" = 1 ] && : > "$W/root/etc/quiet"

        ZONE=$(timedatectl show -p Timezone --value 2>/dev/null || readlink /etc/localtime 2>/dev/null | sed "s#.*/zoneinfo/##" || true); ZONE=${ZONE:-UTC}
        sed -i -e "s|^l\t/usr/share/zoneinfo\t/private/var/db/timezone/zoneinfo\$|l\t/usr/share/zoneinfo.default\t/private/var/db/timezone/zoneinfo|" -e "s|^l\t/var/db/timezone/zoneinfo/[^\t]*\t/private/var/db/timezone/localtime\$|l\t/var/db/timezone/zoneinfo/$ZONE\t/private/var/db/timezone/localtime|" "$W/root/etc/var.skel"

        cp -r "$US/var" "$W/root/var"
        BUILD=$(python3 -c "import plistlib, sys; print(plistlib.load(open(sys.argv[1], sys.argv[2]))[sys.argv[3]])" "$IOS_DIR/BuildManifest.plist" rb ProductBuildVersion 2>/dev/null || true)
        if [ -n "$BUILD" ]; then
            P="$W/root/var/mobile/Library/Preferences"
            sed -i -e "s/20F66/$BUILD/g" "$P/com.apple.migration.plist"
            cp "$P/com.apple.migration.plist" "$P/com.apple.DataMigration.plist"
            mkdir -p "$W/root/var/root/Library/Preferences"
            cp "$P/com.apple.migration.plist" "$W/root/var/root/Library/Preferences/com.apple.migration.plist"
            for home in "$W/root/var/root" "$W/root/var/mobile"; do
                mkdir -p "$home/Library/Preferences/ByHost"
                cp "$P/com.apple.migration.plist" "$home/Library/Preferences/ByHost/com.apple.migration..plist"
                cp "$P/com.apple.migration.plist" "$home/Library/Preferences/ByHost/com.apple.migration.plist"
            done
            python3 -c "import plistlib, sys; d = {sys.argv[2]: sys.argv[3]}; [plistlib.dump(d, open(sys.argv[1] + p, sys.argv[4]), fmt=plistlib.FMT_BINARY) for p in (sys.argv[5], sys.argv[6])]" "$P" kIMDPersistenceLastBuild "$BUILD" wb /com.apple.imdsmsrecordstore.plist /ByHost/com.apple.imdsmsrecordstore..plist
        fi

        printf "d\t755\t0\t0\t/private/var/root/Library/Preferences/ByHost\nd\t755\t501\t501\t/private/var/mobile/Library/Preferences/ByHost\n" >> "$W/root/etc/var.skel"
        (cd "$W/root/var" && find . -type f | sed "s|^\./||" | sort) | while read -r f; do
            case "$f" in mobile/*) owner=501 ;; *) owner=0 ;; esac
            printf "f\t644\t%s\t%s\t/private/var/%s\t/var/%s\n" "$owner" "$owner" "$f" "$f"
        done >> "$W/root/etc/var.skel"
        printf "d\t700\t501\t501\t/private/var/mobile/tmp\n" >> "$W/root/etc/var.skel"

        mkdir -p "$W/root/var/keybags"
        python3 - "$W/root/var/keybags/persona.kb" <<'PY'
import plistlib, sys
manifest = {"UsePersonaManifestVersion": 1, "UsePersonaGenerationID": 1, "UserPersonaDictionary": {}}
with open(sys.argv[1], "wb") as f:
    plistlib.dump(manifest, f, fmt=plistlib.FMT_BINARY)
PY
        printf "d\t700\t0\t0\t/private/var/keybags\nf\t600\t0\t0\t/private/var/keybags/persona.kb\t/var/keybags/persona.kb\n" >> "$W/root/etc/var.skel"

        for job in demo thermald; do cp "$US/launchd/$job.plist" "$W/root/LaunchDaemons/com.hakios.$job.plist"; done
        DARWIN_JOBS="com.apple.notifyd com.apple.cfprefsd.xpc.daemon com.apple.cfprefsd.xpc.daemon.system com.apple.logd com.apple.syslogd com.apple.distnoted.xpc.daemon com.apple.diagnosticd com.apple.fseventsd com.apple.containermanagerd com.apple.containermanagerd.system com.apple.runningboardd com.apple.backboardd com.apple.mobile.usermanagerd com.apple.mobilegestalt.xpc com.apple.lsd com.apple.powerd com.apple.analyticsd com.apple.logd_helper com.apple.iconservices.iconservicesagent com.apple.pluginkit.pkd com.apple.SpringBoard com.apple.wifid"
        OSLOG="${OSLOG-none}" python3 "$US/mkjobs.py" --rest "$IOS_DIR/rootfs" "$W/root/LaunchDaemons" $DARWIN_JOBS

        mkdir -p "$W/root/xpc"
        for f in extensions.plist extensions.plist.sig launchd.plist.sig; do
            if [ -f "$IOS_DIR/rootfs/System/Library/xpc/$f" ]; then
                cp "$IOS_DIR/rootfs/System/Library/xpc/$f" "$W/root/xpc/$f"
            fi
        done
        if [ -f "$IOS_DIR/rootfs/System/Library/xpc/launchd.plist" ]; then
            python3 - "$IOS_DIR/rootfs/System/Library/xpc/launchd.plist" "$W/root/LaunchDaemons" "$W/root/xpc/launchd.plist" <<'PY'
import os, plistlib, sys

src_plist, jobs_dir, out_plist = sys.argv[1], sys.argv[2], sys.argv[3]
with open(src_plist, "rb") as f:
    cache = plistlib.load(f)
daemons = {}
for name in sorted(os.listdir(jobs_dir)):
    if name.endswith(".plist"):
        with open(os.path.join(jobs_dir, name), "rb") as jf:
            daemons["/System/Library/LaunchDaemons/" + name] = plistlib.load(jf)
cache["LaunchDaemons"] = daemons
with open(out_plist, "wb") as f:
    plistlib.dump(cache, f, fmt=plistlib.FMT_BINARY)
PY
        fi
    fi

    if [ -f "$REPO_DIR/out/novatek_tm_fw.bin" ]; then
        mkdir -p "$W/root/vendor/firmware"
        cp "$REPO_DIR/out/novatek_tm_fw.bin" "$W/root/vendor/firmware/novatek_tm_fw.bin"
    fi

    python3 "$HAKIOS/tools/apfs/mkapfs.py" -z --plain vendor -o "$OUT" "hakios=$W/root"
else
    XNU_CLANG_DIR="${XNU_CLANG_DIR:-/usr/bin}" "$XNU_ROOT/hakios-xnu-kernel/tools/qemu-root.sh" "$OUT"
    if [ -f "$REPO_DIR/out/novatek_tm_fw.bin" ] && command -v 7z >/dev/null 2>&1; then
        W="$(mktemp -d)"
        cleanup() { rm -rf "$W"; }
        trap cleanup EXIT
        7z x -y -o"$W/root" "$OUT" >/dev/null
        mkdir -p "$W/root/dev" "$W/root/mnt" "$W/root/tmp" "$W/root/vendor/firmware"
        cp "$REPO_DIR/out/novatek_tm_fw.bin" "$W/root/vendor/firmware/novatek_tm_fw.bin"
        python3 "$XNU_ROOT/hakios-xnu-kernel/tools/apfs/mkapfs.py" -o "$OUT" "Root=$W/root" >/dev/null
    fi
fi

truncate -s %16384 "$OUT"
python3 "$SCRIPT_DIR/check_md0.py" "$OUT"
