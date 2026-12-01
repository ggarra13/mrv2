# SPDX-License-Identifier: BSD-3-Clause
# mrv2 
# Copyright Contributors to the mrv2 Project. All rights reserved.

# Note: mrvMonitor_x11.cpp, mrvMonitor_wayland.cpp, mrvMonitor_macOS.cpp/.h,
#       mrvMonitor_win32.cpp, mrvMonitor_linux.cpp
#       are opened by a #ifdef in mrvMonitor.cpp
set(HEADERS
    mrvAsk.h
    mrvDesktop.h
    mrvMenus.h
    mrvMonitor.h
    mrvOpenSeparateAudioDialog.h
    mrvUtil.h
)

set(SOURCES
    mrvAsk.cpp
    mrvDesktop.cpp
    mrvMenus.cpp
    mrvMonitor.cpp
    mrvOpenSeparateAudioDialog.cpp
    mrvUtil.cpp
)

if(APPLE)
    list(APPEND SOURCES
	mrvMonitor_macOS.mm)
endif()

add_library(mrvUI ${SOURCES} ${HEADERS})

if (NOT EMSCRIPTEN)
    files_to_absolute_paths()
endif()

set(LIBRARIES mrvFl mrvWidgets mrvFLTK)
set(LIBRARIES_PRIVATE )

if (NOT EMSCRIPTEN)
    if(TLRENDER_X11)
	find_library(XRANDR_LIBRARY
	    NAMES
	    Xrandr)
	list(APPEND LIBRARIES_PRIVATE ${XRANDR_LIBRARY})
    endif()

    if(TLRENDER_WAYLAND)
	find_library(WAYLAND_CLIENT_LIBRARY
	    NAMES
	    wayland-client)
	list(APPEND LIBRARIES_PRIVATE ${WAYLAND_CLIENT_LIBRARY})
    endif()

    if (UNIX AND NOT APPLE)
	find_library(DISPLAY_INFO_LIBRARY
	    NAMES
	    display-info)
	list(APPEND LIBRARIES_PRIVATE ${DISPLAY_INFO_LIBRARY})
    
	find_library(DRM_LIBRARY
	    NAMES
	    drm)
	list(APPEND LIBRARIES_PRIVATE ${DRM_LIBRARY})
    endif()

    if (WIN32)
	list(APPEND LIBRARIES_PRIVATE dxgi)
    endif()
endif()

target_link_libraries(mrvUI PUBLIC ${LIBRARIES} PRIVATE ${LIBRARIES_PRIVATE} )
set_target_properties(mrvUI PROPERTIES FOLDER lib)
if (UNIX AND NOT APPLE)
    target_include_directories(mrvUI PRIVATE /usr/include/libdrm)
endif()

install(TARGETS mrvUI
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
    PUBLIC_HEADER DESTINATION include/mrvUI
    COMPONENT libraries)
