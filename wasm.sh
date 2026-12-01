#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# mrv2
# Copyright Contributors to the mrv2 Project. All rights reserved.


#
#
# Main build script for mrv2.  It builds all dependencies and will install the
# main executable on BUILD_DIR (by default
#                               BUILD-OS-ARCH/BUILD_TYPE/install/bin).
#
# On Linux and macOS, it will also create a mrv2 or mrv2-dbg symbolic link
# in $HOME/bin if the directory exists.
#
# It will also log the compilation on $BUILD_DIR/compile.log
#


#
# Store the parameters for passing them later
#
params=$*

# Reset library paths
export LD_LIBRARY_PATH="/usr/local/lib/x86_64-linux-gnu:/usr/local/lib64:/usr/local/lib:/usr/lib/x86_64-linux-gnu:/usr/lib64:/usr/lib"
export DYLD_LIBRARY_PATH="/usr/local/lib:/usr/lib"

if [[ ! -d $PWD/emdawnwebgpu ]]; then
    echo "Downloading latest emdawnwebgpu..."
    bin/helpers/download_latest_dawn.sh
fi

#
# Find out our build architecture
#

. etc/functions.sh

get_kernel

export BUILD_ROOT=WASM-${ARCH}

. etc/build_dir.sh

mkdir -p $BUILD_DIR

#
# Clear the flags, as they will be set again by runme_nolog.sh.
#
export FLAGS=""
export CMAKE_FLAGS=""

export INSTALL_CMAKE=OFF
export USE_SYSTEM_LIBS=OFF

export BUILD_VCPKG=OFF
export BUILD_GETTEXT=OFF
export BUILD_PYTHON=OFF
export BUILD_WAYLAND=OFF
export BUILD_X11=OFF

export MRV2_BACKEND=WGPU
export MRV2_CPPTRACE=OFF
export MRV2_HDR=OFF
export MRV2_NETWORK=OFF
export MRV2_PDF=OFF
export MRV2_PYFLTK=OFF
export MRV2_PYBIND11=OFF
export MRV2_PYTHON=python3

export FLTK_BUILD_SHARED=OFF

export TLRENDER_AOM=OFF
export TLRENDER_AUDIO=ON
export TLRENDER_API=WGPU
export TLRENDER_AV1=OFF
export TLRENDER_EXR=OFF
export TLRENDER_FFMPEG=ON
export TLRENDER_FFMPEG_MINIMAL=ON
export TLRENDER_GL=OFF
export TLRENDER_GLFW=OFF
export TLRENDER_HAP=OFF
export TLRENDER_JPEG=OFF
export TLRENDER_LIBDISPLAYINFO=OFF
export TLRENDER_LIBDOVI=OFF
export TLRENDER_LIBPLACEBO=OFF
export TLRENDER_LIBWEBP=OFF
export TLRENDER_NDI=OFF
export TLRENDER_NET=OFF
export TLRENDER_OAPV=OFF
export TLRENDER_OCIO=OFF
export TLRENDER_OPENJPH=OFF
export TLRENDER_PNG=ON
export TLRENDER_RAW=OFF
export TLRENDER_SSL=OFF
export TLRENDER_STB=OFF
export TLRENDER_SVG=OFF
export TLRENDER_SVTAV1=OFF
export TLRENDER_TIFF=OFF
export TLRENDER_USD=OFF
export TLRENDER_VK=OFF
export TLRENDER_VPX=OFF
export TLRENDER_WEBCODECS=ON
export TLRENDER_X11=OFF
export TLRENDER_X264=OFF
export TLRENDER_WAYLAND=OFF
export TLRENDER_WGPU=ON
export TLRENDER_ZFILE=OFF

export EM_CONFIG=$PWD/.emscripten


echo
echo "Saving compile log to $BUILD_DIR/compile.log ..."
time ./etc/runme_nolog.sh --ask $params 2>&1 | tee $BUILD_DIR/compile.log

