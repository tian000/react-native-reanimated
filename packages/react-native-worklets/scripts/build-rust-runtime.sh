#!/bin/bash
# Opt-in native builds only. Rust always uses the release profile, including
# Debug C++ builds. SwiftPM and Apple platforms other than iOS are not supported.
set -euo pipefail

fail() {
  echo "[Worklets Rust] $*" >&2
  exit 1
}

usage() {
  cat <<'USAGE'
Usage: build-rust-runtime.sh --platform <ios|android|host> --output-dir <directory>
  iOS:     --sdk <iphoneos|iphonesimulator> --arch <arm64|x86_64>
  Android: --abi <arm64-v8a|armeabi-v7a|x86|x86_64> --ndk <directory> --api <level>
  Host:    builds for rustc's host target (for local verification only)

Produces <output-dir>/libworklets_rust_runtime.a and caches Cargo artifacts under
<output-dir>/cargo. Uses --release --locked --offline for every configuration.
Install Rust with rustup and add the requested target before building. Android
requires the app's NDK; iOS requires Xcode's command-line tools and iOS SDKs.
USAGE
}

platform='' output_dir='' sdk='' arch='' abi='' ndk='' api=''
while [[ $# -gt 0 ]]; do
  case "$1" in
    --help|-h) usage; exit 0 ;;
    --platform|--output-dir|--sdk|--arch|--abi|--ndk|--api)
      [[ $# -ge 2 && -n "$2" ]] || fail "Missing value for $1."
      case "$1" in
        --platform) platform=$2 ;;
        --output-dir) output_dir=$2 ;;
        --sdk) sdk=$2 ;;
        --arch) arch=$2 ;;
        --abi) abi=$2 ;;
        --ndk) ndk=$2 ;;
        --api) api=$2 ;;
      esac
      shift 2
      ;;
    *) fail "Unknown argument: $1. Run with --help for usage." ;;
  esac
done
[[ -n "$platform" && -n "$output_dir" ]] || fail "--platform and --output-dir are required."

# Xcode's non-login shell does not normally include rustup in PATH. This affects
# only this helper and its children, never the consumer's environment/config.
if [[ -d "${HOME}/.cargo/bin" ]]; then
  export PATH="${PATH}:${HOME}/.cargo/bin"
fi
command -v cargo >/dev/null 2>&1 || fail "cargo is missing. Install Rust with rustup (https://rustup.rs)."
command -v rustc >/dev/null 2>&1 || fail "rustc is missing. Install Rust with rustup (https://rustup.rs)."
rustc --version >/dev/null || fail "No usable Rust toolchain. Install a stable toolchain with rustup."

linker=
case "$platform" in
  ios)
    case "$sdk/$arch" in
      iphoneos/arm64) target=aarch64-apple-ios ;;
      iphonesimulator/arm64) target=aarch64-apple-ios-sim ;;
      iphonesimulator/x86_64) target=x86_64-apple-ios ;;
      *) fail "Unsupported iOS SDK/architecture: $sdk/$arch (expected device arm64 or simulator arm64/x86_64)." ;;
    esac
    command -v xcrun >/dev/null 2>&1 || fail "xcrun is missing. Install/select Xcode's command-line tools."
    # A simulator SDK must never leak into a device build, or vice versa.
    SDKROOT=$(xcrun --sdk "$sdk" --show-sdk-path) || fail "The $sdk SDK is unavailable. Install/select Xcode."
    export SDKROOT
    ;;
  android)
    case "$abi" in
      arm64-v8a) target=aarch64-linux-android; clang_target=aarch64-linux-android ;;
      armeabi-v7a) target=armv7-linux-androideabi; clang_target=armv7a-linux-androideabi ;;
      x86) target=i686-linux-android; clang_target=i686-linux-android ;;
      x86_64) target=x86_64-linux-android; clang_target=x86_64-linux-android ;;
      *) fail "Unsupported Android ABI: $abi." ;;
    esac
    [[ "$api" =~ ^[0-9]+$ ]] || fail "Android --api must be a numeric API level."
    [[ -d "$ndk/toolchains/llvm/prebuilt" ]] || fail "Android NDK is missing at '$ndk'. Set the app's ndkPath/ndkVersion."
    case "$(uname -s)" in
      Darwin) ndk_host=darwin-x86_64 ;;
      Linux) ndk_host=linux-x86_64 ;;
      *) fail "Android Rust prototype builds currently require macOS or Linux." ;;
    esac
    linker="$ndk/toolchains/llvm/prebuilt/$ndk_host/bin/${clang_target}${api}-clang"
    [[ -x "$linker" ]] || fail "NDK linker not found: $linker. Install an NDK supporting API $api on this host."
    ;;
  host)
    target=$(rustc -vV | sed -n 's/^host: //p')
    [[ -n "$target" ]] || fail "Cannot determine rustc's host target."
    ;;
  *) fail "Unsupported platform: $platform. Expected ios, android, or host." ;;
esac

target_libdir=$(rustc --print target-libdir --target "$target") || fail "Rust does not recognize target $target."
compgen -G "$target_libdir/libcore-*.rlib" >/dev/null || fail "Rust target $target is missing. Run: rustup target add $target"

package_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
manifest="$package_dir/rust-runtime/Cargo.toml"
[[ -f "$manifest" ]] || fail "Rust runtime manifest not found: $manifest."
[[ -f "$package_dir/rust-runtime/Cargo.lock" ]] || fail "Rust runtime Cargo.lock is missing; include it with the prototype sources."
mkdir -p "$output_dir"
output_dir=$(cd "$output_dir" && pwd)
build=(cargo rustc --manifest-path "$manifest" --lib --release --locked --offline
  --target "$target" --target-dir "$output_dir/cargo" -- -C relocation-model=pic)
echo "[Worklets Rust] Building $target (release)" >&2
if [[ -n "$linker" ]]; then
  linker_key=$(printf '%s' "$target" | tr '[:lower:]-' '[:upper:]_')
  # Target-scoped and command-local: no global RUSTFLAGS or Cargo config changes.
  env "CARGO_TARGET_${linker_key}_LINKER=$linker" "${build[@]}"
else
  "${build[@]}"
fi
archive="$output_dir/cargo/$target/release/libworklets_rust_runtime.a"
[[ -f "$archive" ]] || fail "Cargo did not produce the expected archive: $archive."
# Publish atomically so the native linker cannot observe a partially copied file.
cp "$archive" "$output_dir/libworklets_rust_runtime.a.tmp"
mv -f "$output_dir/libworklets_rust_runtime.a.tmp" "$output_dir/libworklets_rust_runtime.a"
