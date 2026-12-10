cmake_minimum_required(VERSION 3.25)

project(mrv2)

if (NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

cmake_policy(SET CMP0091 NEW)
cmake_policy(SET CMP0114 NEW)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

if(APPLE)
    message(STATUS "-------------------------------------------------")
    message(STATUS "Building for macOS ${CMAKE_OSX_DEPLOYMENT_TARGET}")
    message(STATUS "-------------------------------------------------")
endif()

set(DEBIAN_DISTRO OFF)
set(REDHAT_DISTRO OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    cmake_host_system_information(
        RESULT DISTRO_ID
        QUERY DISTRIB_ID
    )

    cmake_host_system_information(
        RESULT DISTRO_ID_LIKE
        QUERY DISTRIB_ID_LIKE
    )

    set(DISTRO_FAMILY "${DISTRO_ID} ${DISTRO_ID_LIKE}")

    if(DISTRO_FAMILY MATCHES "debian")
	set(DEBIAN_DISTRO ON)
    elseif(DISTRO_FAMILY MATCHES "rhel|centos|fedora|rocky")
	set(REDHAT_DISTRO ON)
    endif()
endif()

#
# Sanity checks
#
if(TLRENDER_NDI)
    if(NOT EXISTS "${TLRENDER_NDI_SDK}")
	message(FATAL_ERROR "TLRENDER_NDI is ON but TLRENDER_NDI_SDK does not exist!\n${TLRENDER_NDI_SDK}") 
    endif()
endif()

include(cmake/version.cmake )
include(cmake/options.cmake )
include(cmake/functions.cmake )

if(NOT EMSCRIPTEN)
    # Use ccache if available to speed up rebuilds
    find_program(CCACHE_PROGRAM ccache)
    if(CCACHE_PROGRAM)
	message(STATUS "Found ccache: ${CCACHE_PROGRAM}")
	set(CMAKE_C_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
	set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})

	if(MSVC)
	    # Replace /Zi or /ZI with /Z7 for ccache compatibility
	    string(REPLACE "/Zi" "/Z7" CMAKE_CXX_FLAGS_DEBUG
		"${CMAKE_CXX_FLAGS_DEBUG}")
	    string(REPLACE "/ZI" "/Z7" CMAKE_CXX_FLAGS_DEBUG
		"${CMAKE_CXX_FLAGS_DEBUG}")
	    string(REPLACE "/Zi" "/Z7" CMAKE_C_FLAGS_DEBUG
		"${CMAKE_C_FLAGS_DEBUG}")
	endif()
    endif()
endif()

# Determine a repository root based on the current source directory.
get_filename_component(REPO_ROOT "${PROJECT_SOURCE_DIR}/tlRender" ABSOLUTE)
get_filename_component(SUPERBUILD_ROOT "${REPO_ROOT}/etc/SuperBuild" ABSOLUTE)

# Compute absolute module paths.
get_filename_component(MODULE_PATH1 "${REPO_ROOT}/cmake/Modules" ABSOLUTE)
get_filename_component(MODULE_PATH2 "${SUPERBUILD_ROOT}/cmake/Modules" ABSOLUTE)
get_filename_component(MODULE_PATH3 "${SUPERBUILD_ROOT}/cmake/" ABSOLUTE)
get_filename_component(MODULE_PATH4 "${CMAKE_INSTALL_PREFIX}/share/OpenColorIO/cmake/modules" ABSOLUTE)

# Prepend to the CMAKE_MODULE_PATH.
list(PREPEND CMAKE_MODULE_PATH
    ${MODULE_PATH1}
    ${MODULE_PATH2}
    ${MODULE_PATH3}
    ${MODULE_PATH4}
    /usr/share/cmake/Modules
    /usr/share/cmake
)

# Omit superfluous "Up-to-date" messages.
if(NOT DEFINED CMAKE_INSTALL_MESSAGE)
    set(CMAKE_INSTALL_MESSAGE "LAZY")
endif()
   
set(vcpkg_DEP )
set(USE_VCPKG TRUE)
if (BUILD_VCPKG)
    include(cmake/Modules/Buildvcpkg.cmake)
else()
    #
    # Use default vcpkg from MSVC
    #
    set(VCPKG vcpkg)
endif()

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" SYSTEM_PROCESSOR_LC)

set(vcpkg_ARCH x64)
if(SYSTEM_PROCESSOR_LC MATCHES "^(aarch64|arm64)$")
    set(vcpkg_ARCH arm64)
elseif(SYSTEM_PROCESSOR_LC MATCHES ".*(amd64|x86_64).*")
    set(SYSTEM_PROCESSOR_LC amd64)
endif()
    
set(vcpkg_BUILD_TYPE debug)
if (CMAKE_BUILD_TYPE MATCHES ".*Release.*")
    set(vcpkg_BUILD_TYPE release)
endif()

set(vcpkg_OS "Unknown")
if(WIN32)
    set(vcpkg_OS "windows")
elseif(APPLE)
    set(vcpkg_OS "osx")
else()
    set(vcpkg_OS "linux")
endif()

set(VCPKG_TRIPLET "${vcpkg_ARCH}-${vcpkg_OS}")    

message(STATUS "VCPKG running from ${VCPKG}")
message(STATUS "VCPKG_TRIPLET=${VCPKG_TRIPLET}")


# \@todo:
# This is unused for now, as it is always out of date and does not do
# patches.
#set(CMAKE_TOOLCHAIN_FILE "${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")


#
# Handle libintl and gettext
#
set(Gettext_DEP )
include(cmake/Modules/BuildGettext.cmake )


# https://stackoverflow.com/questions/45414507/pass-a-list-of-prefix-paths-to-externalproject-add-in-cmake-args
string(REPLACE ";" "|" CMAKE_PREFIX_PATH_TMP "${CMAKE_PREFIX_PATH}")
string(REPLACE ";" "|" CMAKE_MODULE_PATH_TMP "${CMAKE_MODULE_PATH}")

    
#
# Python cannot be built with asan dependencies
#
set(PYTHON_DEP )
if(NOT EMSCRIPTEN)
    if(BUILD_PYTHON)
	set(Python_EXECUTABLE "$ENV{PYTHON}")
	set(Python_VERSION "$ENV{PYTHON_VERSION}")
	include(cmake/Modules/BuildPython.cmake )
    else()
	if (NOT EXISTS "${Python_EXECUTABLE}")
	    find_package(Python COMPONENTS Interpreter)
	    if (NOT EXISTS "${Python_EXECUTABLE}")
		# As a last resort...
		if (UNIX)
		    find_program(Python_EXECUTABLE NAMES python3 python)
		else()
		    find_program(Python_EXECUTABLE NAMES py.exe python.exe)
		endif()
	    endif()
	endif()
    endif()
endif()


# Do not use Windows' registry to find Python
message(STATUS "Python EXECUTABLE=${Python_EXECUTABLE}")
set(PYTHON_EXECUTABLE ${Python_EXECUTABLE})

#
# If not building Python, make sure we have meson in path to build
# libdav1d and libplacebo.
# If no meson, try to install it.
#
if (NOT BUILD_PYTHON AND (TLRENDER_AV1 OR TLRENDER_LIBPLACEBO))
    # Extract the directory from the Python executable path
    get_filename_component(PYTHON_DIR "${PYTHON_EXECUTABLE}" DIRECTORY)
    
    # Add the extracted directory to the PATH environment variable
    if (WIN32)
	set(ENV{PATH} "${PYTHON_DIR};${PYTHON_DIR}/Scripts;$ENV{PATH}")
    else()
	set(ENV{PATH} "${PYTHON_DIR}:${PYTHON_DIR}/Scripts:$ENV{PATH}")
    endif()
endif()

#
# Python Build / Finding
#
set(Python_FIND_DEBUG TRUE)
set(Python3_FIND_DEBUG TRUE)
if (NOT BUILD_PYTHON AND (TLRENDER_AV1 OR TLRENDER_LIBPLACEBO))
    find_program(MESON_EXECUTABLE NAMES meson.exe meson)
    if (NOT MESON_EXECUTABLE)
        message(WARNING "No meson found in path.  Trying to install it "
	    "with ${Python_EXECUTABLE} in user PYTHONPATH")
	execute_process(COMMAND ${Python_EXECUTABLE} -m pip install --user meson )
	if(WIN32)
	    # Use execute_process to get the Python version
	    execute_process(
		COMMAND ${Python_EXECUTABLE} -c "import sys; print(f'Python{sys.version_info.major}{sys.version_info.minor}')"
		OUTPUT_VARIABLE PYTHON_VERSION
		OUTPUT_STRIP_TRAILING_WHITESPACE
	    )		
	    
	    # Construct the Roaming Scripts directory path
	    set(ROAMING_SCRIPTS_DIR "$ENV{APPDATA}/Python/${PYTHON_VERSION}/Scripts")

	    # Add the Roaming Scripts directory to the PATH environment variable
            set(ENV{PATH} "${ROAMING_SCRIPTS_DIR};$ENV{PATH}")
	endif()
    
	find_program(MESON_EXECUTABLE NAMES meson.exe meson)
	if (NOT MESON_EXECUTABLE)
	    message(WARNING "Path is $ENV{PATH}")
	    message(FATAL_ERROR "No meson found in PATH.  Please install it manually or set the PATH to it.")
	endif()
    endif()
else()
    if (WIN32)
	set(MESON_EXECUTABLE ${CMAKE_INSTALL_PREFIX}/bin/Scripts/meson.exe)
    else()
	set(MESON_EXECUTABLE ${CMAKE_INSTALL_PREFIX}/bin/meson)
    endif()
endif()

set(cpptrace_DEP )
if(NOT APPLE AND MRV2_CPPTRACE)
    include(cmake/Modules/Buildcpptrace.cmake)
endif()

set(PYBIND11_DEP )
if(MRV2_PYBIND11)
    include(cmake/Modules/Buildpybind11.cmake)
endif()

set(VMA_DEP )

#
# VMA 3.3 is bundled with FLTK
#
# if (TLRENDER_VK)
#     include(cmake/Modules/BuildVMA.cmake)
# endif()

set(SHADERC_DEP )


add_subdirectory(tlRender/etc/SuperBuild)

set(FLTK_DEP FLTK)
include(cmake/Modules/BuildFLTK.cmake)
add_dependencies(tlRender ${FLTK_DEP})

# OpenSSL must be built before Python and pyFLTK to use the right path when
# building Python's _ssl module.
if(BUILD_PYTHON)
    if(TLRENDER_NET OR TLRENDER_SSL)
	if (OpenSSL_DEP)
	    add_dependencies(Python ${OpenSSL_DEP})
	endif()
    endif()
endif()

set(pyFLTK_DEP )
if(MRV2_PYFLTK)
    include(cmake/Modules/BuildpyFLTK.cmake)
endif()



set(POCO_DEP )
set(libdatachannel_DEP )
if(MRV2_NETWORK)
    include(cmake/Modules/BuildPoco.cmake)
    include(cmake/Modules/Buildlibdatachannel.cmake)
endif()

if(BUILD_MRV2)
    include(cmake/Modules/Buildmrv2.cmake)
endif()

