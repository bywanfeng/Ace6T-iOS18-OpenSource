#!/bin/bash
# Shared host toolchain configuration for PLR110 UniXNU iOS 18.6.2 builds.
# Source from repo scripts or override variables before invoking build commands.

if [ -n "${BASH_VERSION:-}" ]; then
  _plr_env_src="${BASH_SOURCE[0]}"
elif [ -n "${ZSH_VERSION:-}" ]; then
  _plr_env_src="${(%):-%x}"
else
  _plr_env_src="$0"
fi
: "${PLR_PROJECT_ROOT:=$(cd "$(dirname "$_plr_env_src")" && pwd)}"
unset _plr_env_src
: "${PLR_ANDROID_SDK:=$HOME/Library/Android/sdk}"
: "${PLR_CMAKE_BIN:=$PLR_ANDROID_SDK/cmake/3.31.6/bin}"
: "${PLR_NDK_28:=$PLR_ANDROID_SDK/ndk/28.2.13676358}"
: "${PLR_NDK_30:=$PLR_ANDROID_SDK/ndk/30.0.16248370}"
: "${PLR_PLATFORM_TOOLS:=$PLR_ANDROID_SDK/platform-tools}"
: "${PLR_CLANG_BIN:=$PLR_NDK_28/toolchains/llvm/prebuilt/darwin-x86_64/bin/}"
: "${PLR_PYTHON:=$PLR_PROJECT_ROOT/work/venv/bin/python}"
: "${ADB_LIBUSB:=1}"

export PLR_PROJECT_ROOT PLR_ANDROID_SDK PLR_CMAKE_BIN PLR_NDK_28 PLR_NDK_30
export PLR_PLATFORM_TOOLS PLR_CLANG_BIN PLR_PYTHON ADB_LIBUSB
