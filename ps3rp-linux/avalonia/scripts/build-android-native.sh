#!/usr/bin/env bash
set -euo pipefail

client=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME to your Android NDK directory}"
abi=${1:-arm64-v8a}
case "$abi" in
    armeabi-v7a) arch=arm; target=armv7a-linux-androideabi; openssl_target=android-arm ;;
    arm64-v8a) arch=aarch64; target=aarch64-linux-android; openssl_target=android-arm64 ;;
    x86_64) arch=x86_64; target=x86_64-linux-android; openssl_target=android-x86_64 ;;
    *) printf 'Unsupported Android ABI: %s\n' "$abi" >&2; exit 2 ;;
esac

case "$(uname -s):$(uname -m)" in
    Linux:x86_64) host=linux-x86_64 ;;
    Darwin:arm64|Darwin:x86_64) host=darwin-x86_64 ;;
    *) printf 'The Android NDK build script supports x86-64 Linux and macOS.\n' >&2; exit 2 ;;
esac

export ANDROID_NDK_ROOT
ANDROID_NDK_ROOT=$(cd -- "$ANDROID_NDK_HOME" && pwd)
toolchain="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/$host/bin"
api=24
cc="$toolchain/${target}${api}-clang"
if [[ ! -x "$cc" ]]; then
    printf 'Android compiler not found: %s\n' "$cc" >&2
    exit 1
fi
export PATH="$toolchain:$PATH"

ffmpeg=ffmpeg-8.1.1
openssl=openssl-3.6.2
sources="$client/build/android-sources"
notices="$sources/notices"
output="$client/android-libs/$abi"
mkdir -p "$sources" "$notices" "$output"
work=$(mktemp -d "$client/build/android-native.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
prefix="$work/install"
jobs=${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN)}

download() {
    local url=$1 file=$2
    if [[ ! -f "$file" ]]; then
        curl --fail --location --retry 3 --output "$work/download" "$url"
        mv "$work/download" "$file"
    fi
}

download "https://ffmpeg.org/releases/$ffmpeg.tar.xz" "$sources/$ffmpeg.tar.xz"
download "https://github.com/openssl/openssl/releases/download/$openssl/$openssl.tar.gz" "$sources/$openssl.tar.gz"
tar -xf "$sources/$ffmpeg.tar.xz" -C "$work"
tar -xf "$sources/$openssl.tar.gz" -C "$work"

(
    cd "$work/$openssl"
    ./Configure "$openssl_target" "-D__ANDROID_API__=$api" --prefix="$prefix" --libdir=lib \
        no-shared no-tests no-apps -fPIC
    make -j"$jobs"
    make install_dev
)

(
    cd "$work/$ffmpeg"
    ./configure --prefix="$prefix" --target-os=android --arch="$arch" --enable-cross-compile \
        --cc="$cc" --ar="$toolchain/llvm-ar" --nm="$toolchain/llvm-nm" \
        --ranlib="$toolchain/llvm-ranlib" --strip="$toolchain/llvm-strip" \
        --enable-shared --disable-static --enable-pic --disable-x86asm \
        --disable-doc --disable-programs --disable-network --disable-autodetect \
        --disable-avdevice --disable-avfilter --disable-avformat --disable-everything \
        --enable-decoder=h264,mpeg4,aac,atrac3 --enable-parser=h264,mpeg4video
    make -j"$jobs"
    make install
)

PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" \
    cmake -S "$client/Native" -B "$work/bridge" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$abi" -DANDROID_PLATFORM="android-$api" -DANDROID_STL=c++_static \
    -DCMAKE_FIND_ROOT_PATH="$prefix" \
    -DOPENSSL_INCLUDE_DIR="$prefix/include" -DOPENSSL_CRYPTO_LIBRARY="$prefix/lib/libcrypto.a"
cmake --build "$work/bridge" --parallel "$jobs"
cmake --install "$work/bridge" --prefix "$output"

for library in avcodec avutil swscale swresample; do
    cp -L "$prefix/lib/lib$library.so" "$output/"
done

cp "$work/$ffmpeg/COPYING.LGPLv2.1" "$notices/FFmpeg-LGPL-2.1.txt"
cp "$work/$ffmpeg/LICENSE.md" "$notices/FFmpeg-notices.txt"
cp "$work/$openssl/LICENSE.txt" "$notices/OpenSSL-license.txt"
