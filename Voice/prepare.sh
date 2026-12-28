#!/bin/bash
# Build from checkouts so the fork never publishes private DSP work or binaries.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
out="$root/.build/voice"
koe=${KOE_DIR:-"$root/../koe"}
router=${AUDIOROUTER_DIR:-"$root/../audiorouter"}
mkdir -p "$out"
mode=${1:-iphoneos}
case "$mode" in
  iphoneos) target=(--target aarch64-apple-ios) ; flags=(-target arm64-apple-ios17.4) ;;
  macosx) target=() ; flags=() ; out="$out/test"; mkdir -p "$out" ;;
  *) exit 2 ;;
esac
(cd "$koe" && blood build koe_monitor --release "${target[@]}" --emit staticlib \
    --emit-header "$out/monitor.h" -o "$out/libmonitor.a")

# Same portable sources and C adapter as AudioRouter scripts/build-denoise.sh.
lib="$router/vendor/libspecbleach"
fft="$lib/thirdparty/pffft"
sources=("$router/src/denoise.c" "$fft/src/pffft.c" "$fft/src/pffft_common.c")
while IFS= read -r file; do sources+=("$file"); done < <(find "$lib/src" -name '*.c' ! -name '*_avx.c' | sort)
tmp=$(mktemp -d "$out/objects.XXXXXX")
cd "$tmp"
xcrun --sdk "$mode" clang "${flags[@]}" -std=gnu11 -O3 -I"$lib/include" -I"$lib/src" \
    -I"$fft/include" -I"$fft/src" -c "${sources[@]}"
xcrun libtool -static -o "$out/libdenoise.a" ./*.o
cp "$lib/include/"*.h "$out/"
if [[ $mode == macosx ]]; then
    xcrun clang -O2 -I"$out" -I"$lib/include" "$root/Voice/Test.m" "$out/"*.a \
        -framework Foundation -framework AudioToolbox -o "$out/test"
    exec "$out/test"
fi
cat > "$out/Voice.xcconfig" <<'EOF'
GCC_PREPROCESSOR_DEFINITIONS[sdk=iphoneos*] = $(inherited) LC_VOICE=1
HEADER_SEARCH_PATHS[sdk=iphoneos*] = $(inherited) "$(SRCROOT)/.build/voice"
OTHER_LDFLAGS[sdk=iphoneos*] = $(inherited) "$(SRCROOT)/.build/voice/libmonitor.a" "$(SRCROOT)/.build/voice/libdenoise.a" -framework AudioToolbox -framework AVFoundation
EOF
