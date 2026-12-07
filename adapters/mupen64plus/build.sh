#!/usr/bin/env bash
# Build the pinned debugger-enabled Mupen64Plus bundle used by the N64 adapter.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/../_common/build-lock.sh"
. "$HERE/upstream.lock"

DEFAULT_WORK="$HERE/work"
WORK_INPUT="${EMUCAP_M64P_WORK:-$DEFAULT_WORK}"
CUSTOM_WORK=0
if [ -n "${EMUCAP_M64P_WORK:-}" ]; then
  CUSTOM_WORK=1
fi
[ ! -L "$WORK_INPUT" ] || {
  echo "ERROR: Mupen64Plus work path must not be a symlink: $WORK_INPUT" >&2
  exit 1
}
WORK_CREATED=0
if [ ! -d "$WORK_INPUT" ]; then
  WORK_CREATED=1
fi
mkdir -p "$WORK_INPUT"
WORK="$(cd "$WORK_INPUT" && pwd -P)"
OWNER_FILE="$WORK/.emucap-mupen64plus-work"
work_has_entries() {
  [ -n "$(find "$WORK" -mindepth 1 -maxdepth 1 -print -quit)" ]
}
if [ "$CUSTOM_WORK" = "1" ] && [ ! -f "$OWNER_FILE" ]; then
  if [ "$WORK_CREATED" != "1" ] && work_has_entries; then
    echo "ERROR: EMUCAP_M64P_WORK is not empty or emucap-owned: $WORK" >&2
    echo "       Use an empty build directory or one previously created by this script." >&2
    exit 2
  fi
fi
emucap_acquire_build_lock "${EMUCAP_BUILD_LOCK:-$WORK/.build.lock}" "Mupen64Plus"
: >"$OWNER_FILE"

sha256_path() {
  if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$1" | awk '{print $1}'
  elif command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
  else
    echo "ERROR: shasum or sha256sum is required" >&2
    return 1
  fi
}

ARCHIVE="$WORK/mupen64plus-bundle-src-$M64P_VERSION.tar.gz"
if [ ! -f "$ARCHIVE" ]; then
  curl -fL "$M64P_BUNDLE_URL" -o "$ARCHIVE.part"
  mv "$ARCHIVE.part" "$ARCHIVE"
fi
ACTUAL_SHA="$(sha256_path "$ARCHIVE")"
if [ "$ACTUAL_SHA" != "$M64P_BUNDLE_SHA256" ]; then
  echo "ERROR: Mupen64Plus archive digest mismatch: $ACTUAL_SHA" >&2
  exit 1
fi

SRC="$WORK/mupen64plus-bundle-src-$M64P_VERSION"
if [ ! -d "$SRC" ]; then
  tar -xzf "$ARCHIVE" -C "$WORK"
fi
[ -f "$SRC/m64p_build.sh" ] || {
  echo "ERROR: incomplete Mupen64Plus source tree: $SRC" >&2
  exit 1
}

PATCHES=(
  "$HERE/patches/0001-fail-closed-core-worker-init.patch"
  "$HERE/patches/0002-consume-breakpoint-latch.patch"
  "$HERE/patches/0003-slice-speed-limiter-wait.patch"
  "$HERE/patches/0004-reanchor-limiter-after-pause.patch"
  "$HERE/patches/0005-preserve-interrupt-jitter-state.patch"
  "$HERE/patches/0006-frame-resume-pacing-hook.patch"
  "$HERE/patches/0007-prepare-native-state-load-before-resume.patch"
  "$HERE/patches/0008-native-pacing-transaction.patch"
  "$HERE/patches/0009-pure-rdram-observation.patch"
  "$HERE/patches/0010-use-standard-debugger-integer-types.patch"
  "$HERE/patches/0011-link-mingw-binutils-dependencies.patch"
  "$HERE/patches/0012-controller-input-override.patch"
  "$HERE/patches/0013-controller-poll-boundary.patch"
  "$HERE/patches/0014-hidden-renderer.patch"
  "$HERE/patches/0015-state-job-boundary.patch"
  "$HERE/patches/0016-vi-frame-boundary.patch"
  "$HERE/patches/0017-backport-rdram-initialization.patch"
  "$HERE/patches/0018-backport-cop0-tlb-nop.patch"
  "$HERE/patches/0019-libdragon-rdram-preinit.patch"
  "$HERE/patches/0020-xkphys-load-store-addressing.patch"
  "$HERE/patches/0021-implement-lld-scd.patch"
  "$HERE/patches/0022-mi-repeat-mode.patch"
  "$HERE/patches/0023-resume-yielded-rsp.patch"
  "$HERE/patches/0024-rdp-interrupt-on-sync-full.patch"
  "$HERE/patches/0025-masked-interrupt-check.patch"
  "$HERE/patches/0026-controlled-start-mempak-seed.patch"
  "$HERE/patches/0027-bound-pi-rdram-register-access.patch"
  "$HERE/patches/0028-save-rsp-plugin-state.patch"
  "$HERE/patches/0029-preserve-exception-while-irq-pending.patch"
)
if command -v shasum >/dev/null 2>&1; then
  ACTUAL_PATCHSET_SHA256="$(for source_patch in "${PATCHES[@]}"; do cat "$source_patch"; done | shasum -a 256 | awk '{print $1}')"
else
  ACTUAL_PATCHSET_SHA256="$(for source_patch in "${PATCHES[@]}"; do cat "$source_patch"; done | sha256sum | awk '{print $1}')"
fi
if [ "$ACTUAL_PATCHSET_SHA256" != "$M64P_PATCHSET_SHA256" ]; then
  echo "ERROR: Mupen64Plus patch stack does not match upstream.lock" >&2
  echo "  expected=$M64P_PATCHSET_SHA256" >&2
  echo "  actual=$ACTUAL_PATCHSET_SHA256" >&2
  exit 1
fi

# Restore every locally patched source from the verified archive before applying the patch stack.
# This prevents an ignored generated tree from silently contributing hand edits to a signed build.
PATCHED_MEMBERS=(
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/api/vidext_sdl2_compat.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/backends/plugins_compat/plugins_compat.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/controllers/game_controller.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/backends/plugins_compat/input_plugin_compat.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/projects/unix/Makefile"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/debugger/dbg_decoder.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/r4300_core.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/r4300_core.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/interrupt.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/api/frontend.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/api/api_export.ver"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/api/debugger.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/api/m64p_debugger.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/main/main.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/main/netplay.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/main/main.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/debugger/dbg_debugger.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/main/savestates.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/main/savestates.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/main/workqueue.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/rcp/rsp/rsp_core.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/rcp/rdp/rdp_core.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/rcp/vi/vi_controller.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/rcp/ri/ri_controller.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/rdram/rdram.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/rdram/rdram.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/pure_interp.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/idec.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/cached_interp.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/mips_instructions.def"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/pif/bootrom_hle.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/plugin/plugin.h"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/plugin/plugin.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/r4300/cp0.c"
  "mupen64plus-bundle-src-$M64P_VERSION/source/mupen64plus-core/src/device/rcp/pi/pi_controller.c"
)
# Added headers are not archive members; recreate them from the maintained patches.
rm -f "$SRC/source/mupen64plus-core/src/device/r4300/interrupt_jitter.h"
rm -f "$SRC/source/mupen64plus-core/src/api/m64p_emucap_pacing.h"
tar -xzf "$ARCHIVE" -C "$WORK" "${PATCHED_MEMBERS[@]}"
CORE_SRC="$SRC/source/mupen64plus-core"
for source_patch in "${PATCHES[@]}"; do
  echo "applying $(basename "$source_patch")"
  patch -d "$CORE_SRC" -p1 --forward <"$source_patch"
done

if [ "$(uname)" = "Darwin" ]; then
  if ! command -v brew >/dev/null 2>&1; then
    echo "ERROR: debugger-enabled Mupen64Plus on macOS requires Homebrew binutils" >&2
    exit 1
  fi
  BINUTILS_PREFIX="$(brew --prefix binutils 2>/dev/null || true)"
  if [ ! -f "$BINUTILS_PREFIX/lib/libopcodes.a" ] || [ ! -f "$BINUTILS_PREFIX/include/dis-asm.h" ]; then
    echo "ERROR: install Homebrew binutils before building debugger-enabled Mupen64Plus" >&2
    exit 1
  fi
  export CPPFLAGS="-I$BINUTILS_PREFIX/include ${CPPFLAGS:-}"
  export LDFLAGS="-L$BINUTILS_PREFIX/lib ${LDFLAGS:-}"
  M64P_STRINGS="$BINUTILS_PREFIX/bin/strings"

  UI_PATCH="$WORK/mupen64plus-ui-console-macos.patch"
  if [ ! -f "$UI_PATCH" ]; then
    curl -fL "$M64P_MACOS_UI_PATCH_URL" -o "$UI_PATCH.part"
    mv "$UI_PATCH.part" "$UI_PATCH"
  fi
  PATCH_SHA="$(sha256_path "$UI_PATCH")"
  if [ "$PATCH_SHA" != "$M64P_MACOS_UI_PATCH_SHA256" ]; then
    echo "ERROR: Mupen64Plus macOS UI patch digest mismatch: $PATCH_SHA" >&2
    exit 1
  fi
  UI_SRC="$SRC/source/mupen64plus-ui-console"
  if patch -d "$UI_SRC" -p1 --forward --dry-run <"$UI_PATCH" >/dev/null 2>&1; then
    patch -d "$UI_SRC" -p1 --forward <"$UI_PATCH"
  elif ! patch -d "$UI_SRC" -p1 --reverse --dry-run <"$UI_PATCH" >/dev/null 2>&1; then
    echo "ERROR: Mupen64Plus macOS UI patch is neither applicable nor already applied" >&2
    exit 1
  fi
fi

JOBS="${EMUCAP_BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
# The core Makefile derives the libopcodes version from `strings --version` and reads a third
# component unconditionally. Binutils releases such as 2.46 print two, which silently selects the
# pre-2.29 print_insn_i386 path and fails to compile. Pass a normalized three-part version.
OPCODES_VERSION="$("${M64P_STRINGS:-strings}" --version | head -n1 | awk '{print $NF}')"
case "$OPCODES_VERSION" in
  *.*.*) ;;
  *.*) OPCODES_VERSION="$OPCODES_VERSION.0" ;;
esac
(
  cd "$SRC"
  M64P_COMPONENTS="core rom ui-console audio-sdl input-sdl rsp-hle video-rice" \
    ./m64p_build.sh \
      DEBUGGER=1 \
      NO_SPEEX=1 \
      NO_SRC=1 \
      STRINGS="${M64P_STRINGS:-strings}" \
      LIBOPCODES_VERSION="$OPCODES_VERSION" \
      INSTALL_STRIP_FLAG= \
      PREFIX="$SRC/test" \
      -j "$JOBS"
)

CORE="$SRC/test/libmupen64plus.dylib"
case "$(uname -s)" in
  MINGW*|MSYS*) CORE="$SRC/test/mupen64plus.dll" ;;
esac
if [ ! -f "$CORE" ]; then
  CORE="$SRC/test/libmupen64plus.so.2"
fi
[ -f "$CORE" ] || {
  echo "ERROR: debugger core library was not produced" >&2
  exit 1
}

# LLE renderer profile (EMUCAP_N64_RENDERER=lle): titles that program the RSP and RDP directly,
# such as libdragon homebrew, need a low-level RSP and an RDP-level video plugin. Both are pinned
# by commit in upstream.lock and installed beside the HLE plugins.
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) LIB_EXT=dll ;;
  Darwin) LIB_EXT=dylib ;;
  *) LIB_EXT=so ;;
esac
fetch_pinned() {
  local repo="$1" commit="$2" dir="$3"
  if [ ! -d "$dir/.git" ]; then
    rm -rf "$dir"
    git init -q "$dir"
    git -C "$dir" remote add origin "$repo"
  fi
  git -C "$dir" fetch -q --depth 1 origin "$commit"
  git -C "$dir" checkout -q --detach "$commit"
  git -C "$dir" reset -q --hard "$commit"
  git -C "$dir" clean -fdxq
  [ "$(git -C "$dir" rev-parse HEAD)" = "$commit" ] || {
    echo "ERROR: $repo revision mismatch in $dir" >&2
    exit 1
  }
}
LLE_BUILT=false
if [ "${EMUCAP_M64P_LLE:-1}" != "0" ]; then
  CXD4_SRC="$WORK/mupen64plus-rsp-cxd4"
  fetch_pinned "$M64P_CXD4_REPO" "$M64P_CXD4_COMMIT" "$CXD4_SRC"
  # emucap: the RSP register state export that savestates carry (patch 0028).
  CXD4_PATCHES=("$HERE"/patches/cxd4/*.patch)
  ACTUAL_CXD4_PATCHSET_SHA256="$(cat "${CXD4_PATCHES[@]}" | { shasum -a 256 2>/dev/null || sha256sum; } | awk '{print $1}')"
  if [ "$ACTUAL_CXD4_PATCHSET_SHA256" != "$M64P_CXD4_PATCHSET_SHA256" ]; then
    echo "ERROR: cxd4 patch stack does not match upstream.lock" >&2
    exit 1
  fi
  for cxd4_patch in "${CXD4_PATCHES[@]}"; do
    patch -d "$CXD4_SRC" -p1 --forward --quiet <"$cxd4_patch"
  done
  make -C "$CXD4_SRC/projects/unix" all APIDIR="$CORE_SRC/src/api" -j "$JOBS"
  CXD4_LIB="$(find "$CXD4_SRC/projects/unix" -maxdepth 1 -name "mupen64plus-rsp-cxd4*.$LIB_EXT" -print -quit)"
  [ -n "$CXD4_LIB" ] || { echo "ERROR: cxd4 RSP plugin was not produced" >&2; exit 1; }
  cp -f "$CXD4_LIB" "$SRC/test/mupen64plus-rsp-cxd4.$LIB_EXT"

  ANGRYLION_SRC="$WORK/angrylion-rdp-plus"
  fetch_pinned "$M64P_ANGRYLION_REPO" "$M64P_ANGRYLION_COMMIT" "$ANGRYLION_SRC"
  CMAKE_GENERATOR_ARGS=()
  if command -v ninja >/dev/null 2>&1; then CMAKE_GENERATOR_ARGS=(-G Ninja); fi
  cmake -S "$ANGRYLION_SRC" -B "$ANGRYLION_SRC/build" "${CMAKE_GENERATOR_ARGS[@]}" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_MUPEN64PLUS=ON -DBUILD_PROJECT64=OFF
  cmake --build "$ANGRYLION_SRC/build" -j "$JOBS"
  ANGRYLION_LIB="$(find "$ANGRYLION_SRC/build" -maxdepth 2 -name "mupen64plus-video-angrylion-plus.$LIB_EXT" -print -quit)"
  [ -n "$ANGRYLION_LIB" ] || { echo "ERROR: angrylion-plus video plugin was not produced" >&2; exit 1; }
  cp -f "$ANGRYLION_LIB" "$SRC/test/mupen64plus-video-angrylion-plus.$LIB_EXT"
  LLE_BUILT=true
fi

# The Windows host loads the core and plugins with the safe DLL search flags. Those flags
# intentionally ignore PATH, so a MinGW build must carry its non-system runtime DLLs beside the
# native modules. `ldd` reports the transitive closure for the executable, core, and plugins; keep
# only dependencies owned by the active MinGW toolchain.
case "$(uname -s)" in
  MINGW*)
    MINGW_RUNTIME_INPUTS=("$CORE" "$SRC/test/mupen64plus.exe")
    for native_module in "$SRC/test"/mupen64plus-*.dll; do
      [ -f "$native_module" ] && MINGW_RUNTIME_INPUTS+=("$native_module")
    done
    while IFS= read -r runtime_dll; do
      [ -n "$runtime_dll" ] || continue
      cp -f "$runtime_dll" "$SRC/test/$(basename "$runtime_dll")"
    done < <(
      for native_module in "${MINGW_RUNTIME_INPUTS[@]}"; do
        ldd "$native_module"
      done | awk '$2 == "=>" && $3 ~ /^\/mingw[^/]*\/bin\/.*\.dll$/ { print $3 }' | sort -u
    )
    ;;
esac

case "$(uname -s)" in
  Darwin) CORE_SYMBOLS="$(nm -gU "$CORE")" ;;
  MINGW*|MSYS*) CORE_SYMBOLS="$(nm -g "$CORE")" ;;
  *) CORE_SYMBOLS="$(nm -D "$CORE")" ;;
esac
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]DebugSetCallbacks$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]DebugStep$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]DebugBreakpointConsume$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]DebugDecodeOp$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]CoreEmucapPacing$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]CoreEmucapInput$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]CoreEmucapSetPollCallback$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]CoreEmucapSetStateBoundaryCallback$' >/dev/null
printf '%s\n' "$CORE_SYMBOLS" | grep '[ _]DebugMemReadRdram$' >/dev/null

ROM="$SRC/test/m64p_test_rom.v64"
ROM_SHA="$(sha256_path "$ROM")"
[ "$ROM_SHA" = "$M64P_TEST_ROM_SHA256" ] || {
  echo "ERROR: official N64 test ROM digest mismatch: $ROM_SHA" >&2
  exit 1
}

{
  printf '{\n'
  printf '  "upstream": "%s",\n' "$M64P_BUNDLE_URL"
  printf '  "version": "%s",\n' "$M64P_VERSION"
  printf '  "core_commit": "%s",\n' "$M64P_CORE_COMMIT"
  printf '  "host_api": %s,\n' "$M64P_HOST_API"
  printf '  "bundle_sha256": "%s",\n' "$M64P_BUNDLE_SHA256"
  printf '  "patchset_sha256": "%s",\n' "$M64P_PATCHSET_SHA256"
  printf '  "test_rom_sha256": "%s",\n' "$ROM_SHA"
  if [ "$LLE_BUILT" = true ]; then
    printf '  "lle_plugins": {"cxd4_commit": "%s", "angrylion_commit": "%s"},\n' \
      "$M64P_CXD4_COMMIT" "$M64P_ANGRYLION_COMMIT"
  fi
  printf '  "debugger": true\n'
  printf '}\n'
} >"$SRC/test/emucap-mupen64plus-build.json"

echo "built: $SRC/test/mupen64plus"
echo "core: $CORE"
echo "test ROM: $ROM"
