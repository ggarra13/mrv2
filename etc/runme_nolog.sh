#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# mrv2
# Copyright Contributors to the mrv2 Project. All rights reserved.

#
#
# Main build script for mrv2.  It builds all dependencies and will install the
# main executable on BUILD-OS-ARCH/BUILD_TYPE/install/bin.
#
# On Linux and macOS, it will also create a mrv2 or mrv2-dbg symbolic link
# in $HOME/bin if the directory exists.
#
# This script does *NOT* save a log to  BUILD-OS-ARCH/BUILD_TYPE/compile.log.
# Use runme.sh for that.
#
#

if [[ !$RUNME ]]; then
    . $PWD/etc/build_dir.sh
fi

#
# Set environment variables to point to install directory
#
export PATH="$PWD/${BUILD_DIR}/install/bin:$PWD/$BUILD_DIR/install/bin/Scripts:${PATH}"
echo "PATH is now set now to ${PATH}"
echo "It has:"
mkdir -p $PWD/${BUILD_DIR}/install/bin/

#
# Create Windows certificate file
#
if [[ $KERNEL == *Windows* ]]; then
    if [[ ! -e certificates/mrv2.pfx ]]; then
	cd certificates
	./create_windows_cert.sh
	cd -
    else
	echo
	echo "Windows .pfx certificate exists"
	echo
    fi
elif [[ $KERNEL == *Darwin* ]]; then
    true
fi

if [[ "$INSTALL_CMAKE" == "1" ||
      "$INSTALL_CMAKE" == "ON" ]]; then
    . etc/install_cmake.sh
fi

#
# Extract cmake version and location
#
get_cmake_version

#
# Extract git version and location
#
get_git_version

#
# Get the compilers
#
get_compilers

#
# These are some of the expensive mrv2 options
#
if [ -z "$MSYS2_INSTALL" ]; then
    export MSYS2_INSTALL=ON
fi

if [ -z "$USE_SYSTEM_LIBS" ]; then
    export USE_SYSTEM_LIBS=OFF
fi

if [ -z "$BUILD_VCPKG" ]; then
    export BUILD_VCPKG=OFF
    if [[ $KERNEL == *Windows* ]]; then
	export BUILD_VCPKG=ON
    fi
fi

if [ -z "$BUILD_GETTEXT" ]; then
    export BUILD_GETTEXT=OFF
fi

if [ -z "$BUILD_PYTHON" ]; then
    export BUILD_PYTHON=ON
fi

if [ -z "$BUILD_WAYLAND" ]; then
    export BUILD_WAYLAND=ON
fi

if [ -z "$BUILD_X11" ]; then
    export BUILD_X11=ON
fi

if [ -z "$MRV2_BACKEND" ]; then
    export MRV2_BACKEND=GL
fi

if [ -z "$MRV2_CPPTRACE" ]; then
    export MRV2_CPPTRACE=ON
fi

if [ -z "$MRV2_NETWORK" ]; then
    export MRV2_NETWORK=ON
fi

if [ -z "$MRV2_PDF" ]; then
    export MRV2_PDF=ON
fi

if [ -z "$MRV2_PYFLTK" ]; then
    export MRV2_PYFLTK=ON
fi

if [ -z "$MRV2_PYBIND11" ]; then
    export MRV2_PYBIND11=ON
fi

if [ -z "$MRV2_PYTHON" ]; then
    if [[ $BUILD_PYTHON == ON || $BUILD_PYTHON == 1 ]]; then
	if [[ $KERNEL == *Windows* ]]; then
	    export PYTHONEXE=python.exe
	else
	    export PYTHONEXE=python3
	fi
	export PYTHON="${PWD}/${BUILD_DIR}/install/bin/${PYTHONEXE}"
    else
	locate_python
    fi
    export MRV2_PYTHON=$PYTHON
    export TLRENDER_USD_PYTHON=$PYTHON
else
    export TLRENDER_USD_PYTHON=$MRV2_PYTHON
    export PYTHON=$MRV2_PYTHON
fi

if [ -z "$MRV2_VK" ]; then
    export MRV2_VK=ON
fi


#
# These are some of the expensive TLRENDER options
#

if [[ -z "$TLRENDER_API" ]]; then
    export TLRENDER_API=GL_4_1
    if [[ "$CMAKE_BUILD_TYPE" == "Debug" ]]; then
	export TLRENDER_API=GL_4_1_Debug
    fi
fi

if [ -z "$TLRENDER_AOM" ]; then
    if [[ $ARCH == *aarch64* ]]; then
	export TLRENDER_AOM=ON
    else
	export TLRENDER_AOM=OFF
    fi
fi

if [ -z "$TLRENDER_ASAN" ]; then
    export TLRENDER_ASAN=OFF # asan memory debugging (not yet working)
fi

if [ -z "$TLRENDER_AUDIO" ]; then
    export TLRENDER_AUDIO=ON
fi

if [ -z "$TLRENDER_AV1" ]; then
    export TLRENDER_AV1=ON
fi

if [ -z "TLRENDER_CURL" ]; then
    export TLRENDER_CURL=OFF
fi

if [ -z "$TLRENDER_EXR" ]; then
    export TLRENDER_EXR=ON
fi

if [ -z "$TLRENDER_FFMPEG" ]; then
    export TLRENDER_FFMPEG=ON
fi

if [ -z "$TLRENDER_FFMPEG_MINIMAL" ]; then
    export TLRENDER_FFMPEG_MINIMAL=ON
fi

if [ -z "$TLRENDER_GL" ]; then
    export TLRENDER_GL=ON
fi

if [ -z "$TLRENDER_GLFW" ]; then
    export TLRENDER_GLFW=ON
fi

if [ -z "$TLRENDER_HAP" ]; then
    export TLRENDER_HAP=ON
fi

if [ -z "$TLRENDER_JPEG" ]; then
    export TLRENDER_JPEG=ON
fi

if [ -z "$TLRENDER_LIBDISPLAYINFO" ]; then
    export TLRENDER_LIBDISPLAYINFO=ON
fi

if [ -z "$TLRENDER_LIBDOVI" ]; then
    if [[ $TLRENDER_FFMPEG == ON || $TLRENDER_FFMPEG == 1 ]]; then
	export TLRENDER_LIBDOVI=ON
    else
	export TLRENDER_LIBDOVI=OFF
    fi
fi

if [ -z "$TLRENDER_LIBPLACEBO" ]; then
    if [[ $TLRENDER_FFMPEG == ON || $TLRENDER_FFMPEG == 1 ]]; then
	export TLRENDER_LIBPLACEBO=ON
    else
	export TLRENDER_LIBPLACEBO=OFF
    fi
fi

if [ -z "$TLRENDER_LIBWEBP" ]; then
    export TLRENDER_LIBWEBP=ON
fi

if [ -z "$TLRENDER_NDI_SDK" ]; then
    if [[ $KERNEL == *Linux* ]]; then
	export TLRENDER_NDI_SDK="$HOME/code/lib/NDI Advanced SDK for Linux/"
    elif [[ $KERNEL == *Windows* ]]; then
	export TLRENDER_NDI_SDK="C:/Program Files/NDI/NDI 6 Advanced SDK/"
    else
	export TLRENDER_NDI_SDK="/Library/NDI Advanced SDK for Apple/"
    fi
fi

export MRV2_HDR=OFF
if [ -z "$TLRENDER_NDI" ]; then
    if [ -d "${TLRENDER_NDI_SDK}" ]; then
	export TLRENDER_NDI=ON
	export MRV2_HDR=ON
    else
	echo "TLRENDER_NDI_SDK not found at ${TLRENDER_NDI_SDK}!"
	export TLRENDER_NDI=OFF
	export MRV2_HDR=OFF
    fi
fi

if [ -z "$TLRENDER_NET" ]; then
    export TLRENDER_NET=ON
fi

if [ -z "$TLRENDER_OAPV" ]; then
    export TLRENDER_OAPV=ON
fi

if [ -z "$TLRENDER_OCIO" ]; then
    export TLRENDER_OCIO=ON
fi

if [ -z "$TLRENDER_OPENJPH" ]; then
    export TLRENDER_OPENJPH=ON
fi

if [ -z "$TLRENDER_PNG" ]; then
    export TLRENDER_PNG=ON
fi

if [ -z "$TLRENDER_RAW" ]; then
    export TLRENDER_RAW=ON
fi

if [ -z "$TLRENDER_SSL" ]; then
    export TLRENDER_SSL=ON
fi

if [ -z "$TLRENDER_STB" ]; then
    export TLRENDER_STB=ON
fi

if [ -z "$TLRENDER_SVG" ]; then
    export TLRENDER_SVG=ON
fi

if [ -z "$TLRENDER_SVTAV1" ]; then
    export TLRENDER_SVTAV1=ON
fi

if [ -z "$TLRENDER_TIFF" ]; then
    export TLRENDER_TIFF=ON
fi

if [ -z "$TLRENDER_USD" ]; then
    export TLRENDER_USD=ON
fi

if [ -z "$VULKAN_SDK" ]; then
    if [[ $KERNEL == *Windows* ]]; then
	vulkan_root=/C/VulkanSDK
	if [[ -d $vulkan_root ]]; then
	    SDK_VERSION=$(ls -d ${vulkan_root}/* | sort -r | grep -o "$vulkan_root/[0-9]*\..*"| sed -e "s#$vulkan_root/##" | head -1)
	    export VULKAN_SDK=$vulkan_root/$SDK_VERSION/
	else
	    export VULKAN_SDK=$vulkan_root
	fi
    elif [[ $KERNEL == *Linux* ]]; then
	if [[ -d VulkanSDK-Linux ]]; then
	    vulkan_root=$PWD/VulkanSDK-Linux
	    SDK_VERSION=$(ls -d ${vulkan_root}/* | sort -r | grep -o "$vulkan_root/[0-9]*\..*"| sed -e "s#$vulkan_root/##" | head -1)
	    export VULKAN_SDK=$vulkan_root/$SDK_VERSION/$UNAME_ARCH
	else
	    export VULKAN_SDK=/usr/
	fi
    elif [[ $KERNEL == *Darwin* ]]; then
	if [[ -d VulkanSDK-Darwin ]]; then
	    vulkan_root=$PWD/VulkanSDK-Darwin
	    if [ -d "$vulkan_root" ]; then
		SDK_VERSION=$(ls -d ${vulkan_root}/* | sort -r | grep -o "$vulkan_root/[0-9]*\..*"| sed -e "s#$vulkan_root/##" | head -1)
		export VULKAN_SDK=$vulkan_root/$SDK_VERSION/macOS
	    fi
	fi

	if [ ! -d "$VULKAN_SDK" ]; then
	    if [[ -d /usr/local/include/vulkan ]]; then
		export VULKAN_SDK=/usr/local/
	    else
		export VULKAN_SDK=/opt/homebrew/
	    fi
	fi
    fi
    if [[ -e "$VULKAN_SDK/include/vulkan/vulkan.h" ]]; then
	echo "Guessed VULKAN_SDK to ${VULKAN_SDK}"
    else
	echo "Coukd not guess VULKAN_SDK, last guess ${VULKAN_SDK}"
	unset VULKAN_SDK
	export TLRENDER_VK=OFF
    fi
else
    echo "Using VULKAN_SDK from environment: ${VULKAN_SDK}"
    if [[ ! -e "${VULKAN_SDK}/include/vulkan/vulkan.h" ]]; then
	echo "Could not find vulkan.h in ${VULKAN_SDK}/include"
	exit 1
    fi
fi
    
if [ -z "$TLRENDER_VK" ]; then
    export TLRENDER_VK=OFF
    if [ -e "${VULKAN_SDK}/include/vulkan/vulkan.h" ]; then
	export TLRENDER_VK=ON
	echo "Vulkan FOUND at ${VULKAN_SDK}/include/"
    else
	export MRV2_HDR=OFF
	echo "Vulkan NOT FOUND!"
    fi
fi
    
if [ -z "$TLRENDER_VPX" ]; then
    export TLRENDER_VPX=ON
fi

if [ -z "$TLRENDER_X264" ]; then
    export TLRENDER_X264=OFF
fi

if [ -z "$TLRENDER_WAYLAND" ]; then
    export TLRENDER_WAYLAND=${BUILD_WAYLAND}
fi

if [ -z "$TLRENDER_WEBCODECS" ]; then
    export TLRENDER_WEBCODECS=OFF
fi

if [ -z "$TLRENDER_WGPU" ]; then
    export TLRENDER_WGPU=OFF
fi

if [ -z "$TLRENDER_X11" ]; then
    export TLRENDER_X11=${BUILD_X11}
fi

if [ -z "$TLRENDER_ZFILE" ]; then
    export TLRENDER_ZFILE=ON
fi

if [ -z "$FLTK_BUILD_SHARED" ]; then
    export FLTK_BUILD_SHARED=${MRV2_PYFLTK}
    if [ -z "$FLTK_BUILD_SHARED" ]; then
	export FLTK_BUILD_SHARED=OFF
    fi
fi

    
#
# Clean python path to avoid clashes, mainly, with macOS meson
#
unset PYTHONPATH

#
# For Windows mainly, make sure we use UTF8 encoding.
#
#  export PYTHONUTF8=1  USD needs it, meson fails.

#
# Verification checks...
#
if [[ $KERNEL == *Windows* ]]; then
    if [[ "${GNU_C_COMPILER_NAME}" == "" ]]; then
	echo "Cannot compile litbplacebo on $ARCH"
	exit 1
    fi
fi

echo
echo
echo "Building summary"
echo "================"
echo
echo "mrv2 version to build is v${mrv2_VERSION}"
echo "User is ${USER}"
echo
echo "Build directory is ${BUILD_DIR}"
echo "Build type      is ${CMAKE_BUILD_TYPE}"
echo "Build cores     is ${CPU_CORES}"
echo
echo "C COMPILERS"
echo "-----------"
echo "Native C compiler ${NATIVE_C_COMPILER_NAME} version ${NATIVE_C_COMPILER_VERSION}"
echo "${NATIVE_C_COMPILER}"
echo "Generic C compiler ${GENERIC_C_COMPILER_NAME} version ${GENERIC_C_COMPILER_VERSION}"
echo "${GENERIC_C_COMPILER}"
echo "GNU C compiler ${GNU_C_COMPILER_NAME} ${GNU_C_COMPILER_VERSION}"
echo
echo "CXX COMPILERS"
echo "-------------"
echo "Native CXX compiler ${NATIVE_CXX_COMPILER_NAME} version ${NATIVE_CXX_COMPILER_VERSION}"
echo "${NATIVE_CXX_COMPILER}"
echo "Generic CXX compiler with ${GENERIC_CXX_COMPILER_NAME} version ${GENERIC_CXX_COMPILER_VERSION}"
echo "${GENERIC_CXX_COMPILER}"
echo "GNU CXX compiler ${GNU_CXX_COMPILER_NAME} ${GNU_CXX_COMPILER_VERSION}"
echo
echo "LINKERS"
echo "-------"
echo "Native linker ${NATIVE_LINKER_NAME} version ${NATIVE_LINKER_VERSION}"
echo "Generic linker with ${GENERIC_LINKER_NAME} version ${GENERIC_LINKER_VERSION}"
echo "GNU linker ${GNU_LINKER_NAME} version ${GNU_LINKER_VERSION}"
echo
echo "ARCHIVERS"
echo "---------"
echo "Native archiver ${NATIVE_ARCHIVER_NAME} version ${NATIVE_ARCHIVER_VERSION}"
echo "Generic archiver with ${GENERIC_ARCHIVER_NAME} version ${GENERIC_ARCHIVER_VERSION}"
echo "GNU arhiver ${GNU_ARCHIVER_NAME} version ${GNU_ARCHIVER_VERSION}"
echo


export CMAKE_INSTALL_PREFIX=$PWD/$BUILD_DIR/install
export CMAKE_PREFIX_PATH=$PWD/$BUILD_DIR/install

echo "CMake at: ${CMAKE_LOCATION} ${CMAKE_VERSION}"
echo "Git at: ${GIT_LOCATION} ${GIT_VERSION}"
if [[ $KERNEL == *Darwin* ]]; then
    echo "Building on MacOS Brand ${MACOS_BRAND}"
fi
echo "Compiler flags are ${FLAGS}"
if [[ $KERNEL == *Windows* ]]; then
    if command -v makensis.exe > /dev/null 2>&1; then
	nsis_exe=makensis.exe
    else
	nsis_exe="/C/Program Files (x86)/NSIS/bin/makensis"
    fi
    if command -v "$nsis_exe" >/dev/null 2>&1; then
	nsis_version=`"${nsis_exe}" -version`
	echo "NSIS ${nsis_version}"
    else
	echo "NSIS not found"
    fi
fi

if command -v ninja > /dev/null 2>&1; then
    which ninja
    ninja --version
else
    echo
    echo "ninja NOT found!!! Cannot compile mrv2/vmrv2."
    echo
    exit 1
fi

if [[ "$TLRENDER_WGPU" == "OFF" ]]; then
    if command -v swig > /dev/null 2>&1; then
        swig -version
    else
        echo
        echo "swig NOT found!!!  Cannot compile pyFLTK"
        echo
        exit 1
    fi

    if command -v perl > /dev/null 2>&1; then
        perl -version
    else
        echo
        echo "Perl NOT found!!! Cannot compile OpenSSL."
        echo
        exit 1
    fi
    
    #
    # Create the certs certificate
    #
    . etc/update_cacert.sh
    update_cacert
fi


if [[ $KERNEL == *Linux* ]]; then
    echo "Common options"
    echo
    echo "Wayland support .................... ${TLRENDER_WAYLAND} 	(BUILD_WAYLAND)"
    echo "X11 support ........................ ${TLRENDER_X11}     	(BUILD_X11)"
    echo
fi

echo "mrv2 Options"
echo
echo "Build vcpkg......................... ${BUILD_VCPKG}	(BUILD_VCPKG)"
echo "Build Python........................ ${BUILD_PYTHON} 	(BUILD_PYTHON)"
if [[ ${BUILD_PYTHON} == OFF || ${BUILD_PYTHON} == 0 ]]; then
    echo "Python location: ${MRV2_PYTHON}"
else
    echo "Python FUTURE location: ${MRV2_PYTHON}"
fi
echo "Build pyFLTK........................ ${MRV2_PYFLTK} 	(MRV2_PYFLTK)"
echo "Build FLTK shared................... ${FLTK_BUILD_SHARED} 	(FLTK_BUILD_SHARED)"
echo "Build embedded Python............... ${MRV2_PYBIND11} 	(MRV2_PYBIND11)"
echo "Build mrv2 Network connections...... ${MRV2_NETWORK} 	(MRV2_NETWORK)"
echo "Build PDF........................... ${MRV2_PDF} 	(MRV2_PDF)"
echo "Build hdr application............... ${MRV2_HDR} 	(MRV2_HDR)"
echo "mrv2 BACKEND........................ ${MRV2_BACKEND} 	(MRV2_BACKEND)"
echo
echo "tlRender Options"
echo

echo "FFmpeg support ..................... ${TLRENDER_FFMPEG} 	(TLRENDER_FFMPEG)"
echo "Audio support ...................... ${TLRENDER_AUDIO} 	(TLRENDER_AUDIO)"
if [[ $TLRENDER_FFMPEG == ON || $TLRENDER_FFMPEG == 1 ]]; then
    echo "FFmpeg License ..................... ${FFMPEG_GPL} 	(Use -gpl flag)"
    echo "    FFmpeg minimal.................. ${TLRENDER_FFMPEG_MINIMAL}         (TLRENDER_FFMPEG_MINIMAL)"
    echo "    FFmpeg network support ......... ${TLRENDER_NET} 	(TLRENDER_NET)"
    echo "    dav1d decodec support .......... ${TLRENDER_AV1} 	(TLRENDER_AV1)"
    if [[ $TLRENDER_SVTAV1 == ON || $TLRENDER_SVTAV1 == 1 ]]; then
	echo "    SvtAv1 codec support. .......... ${TLRENDER_SVTAV1} 	(TLRENDER_SVTAV1)"
    fi
    if [[ $TLRENDER_AOM == ON || $TLRENDER_AOM == 1 ]]; then
	echo "    AOM encodeder support. .......... ${TLRENDER_AOM} 	(TLRENDER_AOM)"
    fi
    echo "    HAP/Snappy codec support ....... ${TLRENDER_HAP} 	(TLRENDER_HAP)"
    echo "    VPX codec support .............. ${TLRENDER_VPX} 	(TLRENDER_VPX)"
    echo "    WebP encoder support ........... ${TLRENDER_LIBWEBP}	(TLRENDER_LIBWEBP)"
    echo "    X264 codec support ............. ${TLRENDER_X264} 	(Use -gpl flag)"
    echo "    libdisplay-info support ........ ${TLRENDER_LIBDISPLAYINFO}  (TLRENDER_LIBDISPLAYINFO)"
    echo "    libdovi    support ............. ${TLRENDER_LIBDOVI}         (TLRENDER_LIBDOVI)"

    echo "    libplacebo support ............. ${TLRENDER_LIBPLACEBO}         (TLRENDER_LIBPLACEBO)"
    echo "    SVG codec support. .......... ${TLRENDER_SVG} 	(TLRENDER_SVG)"
fi
echo

echo "NDI support ........................ ${TLRENDER_NDI} 	(TLRENDER_NDI)"
if [[ $TLRENDER_NDI == ON || $TLRENDER_NDI == 1 ]]; then
    echo "NDI SDK ${TLRENDER_NDI_SDK} 	(TLRENDER_NDI_SDK}"
fi
if [[ $TLRENDER_VK == ON || $TLRENDER_VK == 1 ]]; then
    echo "VULKAN_SDK    .................. ${VULKAN_SDK} 	(env. variable)"
fi
    
echo
echo "JPEG   support ..................... ${TLRENDER_JPEG} 	(TLRENDER_JPEG)"
echo "LibRaw support ..................... ${TLRENDER_RAW} 	(TLRENDER_RAW)"
echo "OpenEXR support .................... ${TLRENDER_EXR} 	(TLRENDER_EXR)"
echo "STB support (TGA, BMP, PSD) ........ ${TLRENDER_STB} 	(TLRENDER_STB)"
echo "SSL support ........................ ${TLRENDER_SSL} 	(TLRENDER_SSL)"
echo "TIFF support ....................... ${TLRENDER_TIFF} 	(TLRENDER_TIFF)"
echo "USD support ........................ ${TLRENDER_USD} 	(TLRENDER_USD)"
echo "WebGPU support ..................... ${TLRENDER_WGPU} 	(TLRENDER_WGPU)"
echo "WebCodecs support instead of FFmpeg. ${TLRENDER_WEBCODECS} 	(TLRENDER_WEBCODECS)"
echo "ZFile support ...................... ${TLRENDER_ZFILE} 	(TLRENDER_ZFILE)"

echo "PYTHON=$PYTHON"
echo "PYTHONHOME=$PYTHONHOME"
echo "PYTHONPATH=$PYTHONPATH"

if [[ $ASK_TO_CONTINUE == 1 ]]; then
    ask_to_continue
fi

#
# Handle Windows pre-flight compiles
#
if [[ $KERNEL == *Windows* ]]; then
    . $PWD/etc/windows/compile_dlls.sh
fi


#
# Handle Microsoft vcpkg variables
#
unset  VCPKG_ROOT
export VCPKG_INSTALL_PREFIX=$PWD/install

# -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=BOTH
# -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH
# -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH

COMPILE_FLAGS=""
EMCMAKE=""
ROOT_PATH=""
if [[ "$TLRENDER_WGPU" == "ON" ]]; then
    EMCMAKE=emcmake
    export PORT_DIR="$PWD/emdawnwebgpu/emdawnwebgpu_pkg/"
    COMPILE_FLAGS='-pthread -matomics -mbulk-memory --use-port=${PORT_DIR}/emdawnwebgpu.port.py'
    FIND_ROOT_PATH="-DCMAKE_FIND_ROOT_PATH=${CMAKE_PREFIX_PATH}"
    export EM_CACHE=$PWD/.emscripten_cache
    rm -rf $EM_CACHE
    export EM_CONFIG=$PWD/.emscripten
    cp /usr/share/emscripten/.emscripten $EM_CONFIG
    export EM_FROZEN_CACHE=0
    export TLRENDER_API=WGPU
fi

#
# Work-around FLTK's CMakeLists.txt bug
#
rm -rf $BUILD_DIR/install/include/FL

cd $BUILD_DIR

cmd="${EMCMAKE} cmake -G 'Ninja'
	   -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
           -DCMAKE_VERBOSE_MAKEFILE=${CMAKE_VERBOSE_MAKEFILE}
	   -DCMAKE_INSTALL_PREFIX=${CMAKE_INSTALL_PREFIX}
	   -DCMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH}
           -DCMAKE_OSX_ARCHITECTURES=\"${CMAKE_OSX_ARCHITECTURES}\"
           -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
	   -DCMAKE_CXX_STANDARD=20
           ${FIND_ROOT_PATH}
	   -DCMAKE_C_FLAGS=\"${COMPILE_FLAGS}\"
	   -DCMAKE_CXX_FLAGS=\"${COMPILE_FLAGS}\"

	   -DBUILD_VCPKG=${BUILD_VCPKG}
	   -DBUILD_PYTHON=${BUILD_PYTHON}
	   -DUSE_SYSTEM_LIBS=${USE_SYSTEM_LIBS}
	   -DBUILD_X11=${BUILD_X11}
	   -DBUILD_WAYLAND=${BUILD_WAYLAND}
	   -DBUILD_GETTEXT=${BUILD_GETTEXT}

	   -DMRV2_BACKEND=${MRV2_BACKEND}
	   -DMRV2_CPPTRACE=${MRV2_CPPTRACE}
	   -DMRV2_HDR=${MRV2_HDR}
	   -DMRV2_NETWORK=${MRV2_NETWORK}
	   -DMRV2_PYFLTK=${MRV2_PYFLTK}
	   -DMRV2_PYBIND11=${MRV2_PYBIND11}
	   -DMRV2_PDF=${MRV2_PDF}
	   -DMRV2_VK=${MRV2_VK}

	   -DFLTK_BUILD_SHARED=${FLTK_BUILD_SHARED}

           -DTLRENDER_AOM=${TLRENDER_AOM}
           -DTLRENDER_API=${TLRENDER_API}
           -DTLRENDER_ASAN=${TLRENDER_ASAN}
	   -DTLRENDER_AUDIO=${TLRENDER_AUDIO}
           -DTLRENDER_AV1=${TLRENDER_AV1}
	   -DTLRENDER_CURL=${TLRENDER_CURL}
           -DTLRENDER_EXR=${TLRENDER_EXR}
           -DTLRENDER_FFMPEG=${TLRENDER_FFMPEG}
           -DTLRENDER_FFMPEG_MINIMAL=${TLRENDER_FFMPEG_MINIMAL}
	   -DTLRENDER_GL=${TLRENDER_GL}
	   -DTLRENDER_GLFW=${TLRENDER_GLFW}
           -DTLRENDER_HAP=${TLRENDER_HAP}
           -DTLRENDER_JPEG=${TLRENDER_JPEG}
           -DTLRENDER_LIBDISPLAYINFO=${TLRENDER_LIBDISPLAYINFO}
	   -DTLRENDER_LIBDOVI=${TLRENDER_LIBDOVI}
           -DTLRENDER_LIBPLACEBO=${TLRENDER_LIBPLACEBO}
	   -DTLRENDER_LIBWEBP=${TLRENDER_LIBWEBP}
	   -DTLRENDER_NDI=${TLRENDER_NDI}
	   -DTLRENDER_NET=${TLRENDER_NET}
           -DTLRENDER_OAPV=${TLRENDER_OAPV}
           -DTLRENDER_OCIO=${TLRENDER_OCIO}
	   -DTLRENDER_OPENJPH=${TLRENDER_OPENJPH}
           -DTLRENDER_PNG=${TLRENDER_PNG}
	   -DTLRENDER_RAW=${TLRENDER_RAW}
           -DTLRENDER_SSL=${TLRENDER_SSL}
           -DTLRENDER_STB=${TLRENDER_STB}
	   -DTLRENDER_SVG=${TLRENDER_SVG}
           -DTLRENDER_SVTAV1=${TLRENDER_SVTAV1}
	   -DTLRENDER_TIFF=${TLRENDER_TIFF}
	   -DTLRENDER_USD=${TLRENDER_USD}
	   -DTLRENDER_VK=${TLRENDER_VK}
	   -DTLRENDER_VPX=${TLRENDER_VPX}
	   -DTLRENDER_WAYLAND=${TLRENDER_WAYLAND}
           -DTLRENDER_WEBCODECS=${TLRENDER_WEBCODECS}
           -DTLRENDER_WGPU=${TLRENDER_WGPU}
           -DTLRENDER_X11=${TLRENDER_X11}
           -DTLRENDER_X264=${TLRENDER_X264}
	   -DTLRENDER_PROGRAMS=OFF
	   -DTLRENDER_EXAMPLES=FALSE
	   -DTLRENDER_TESTS=FALSE
	   -DTLRENDER_USD_PYTHON=\"${TLRENDER_USD_PYTHON}\"
	   -DTLRENDER_ZFILE=${TLRENDER_ZFILE}

           -DTHREADS_PREFER_PTHREAD_FLAG=ON

	   -DTLRENDER_NDI_SDK=\"${TLRENDER_NDI_SDK}\"

	   -DNATIVE_C_COMPILER=\"${NATIVE_C_COMPILER}\"
	   -DGENERIC_C_COMPILER=\"${GENERIC_C_COMPILER}\"
	   -DGNU_C_COMPILER=\"${GNU_C_COMPILER}\"

	   -DNATIVE_CXX_COMPILER=\"${NATIVE_CXX_COMPILER}\"
	   -DGENERIC_CXX_COMPILER=\"${GENERIC_CXX_COMPILER}\"
	   -DGNU_CXX_COMPILER=\"${GNU_CXX_COMPILER}\"

	   -DNATIVE_CXX_COMPILER_NAME=\"${NATIVE_CXX_COMPILER_NAME}\"
	   -DGENERIC_CXX_COMPILER_NAME=\"${GENERIC_CXX_COMPILER_NAME}\"
	   -DGNU_CXX_COMPILER_NAME=\"${GNU_CXX_COMPILER_NAME}\"

	   -DNATIVE_C_COMPILER_NAME=\"${NATIVE_C_COMPILER_NAME}\"
	   -DGENERIC_C_COMPILER_NAME=\"${GENERIC_C_COMPILER_NAME}\"
	   -DGNU_C_COMPILER_NAME=\"${GNU_C_COMPILER_NAME}\"
	   ${CMAKE_FLAGS} ../.."

unset PYTHON # Needed so that emcmake works fine

time run_cmd $cmd

time run_cmd cmake --build . --verbose $FLAGS --config $CMAKE_BUILD_TYPE --target all

cd -

if [[ "$CMAKE_TARGET" == "" ]]; then
    export CMAKE_TARGET="install"
fi

echo "Build target ${CMAKE_TARGET}"
cmd="./runmeq.sh ${CMAKE_BUILD_TYPE} -t ${CMAKE_TARGET}"
time run_cmd $cmd

if [[ "$CMAKE_TARGET" != "package" && "$CMAKE_TARGET" != "install" ]]; then
    . $PWD/etc/build_end.sh
fi

