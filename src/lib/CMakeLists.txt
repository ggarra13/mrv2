# SPDX-License-Identifier: BSD-3-Clause
# mrv2
# Copyright Contributors to the mrv2 Project. All rights reserved.

                                 # Library Dependencies
add_subdirectory(mrvOS)          # cpptrace
add_subdirectory(mrvCore)        # tlRender::tlIO tlRender::tlCore Imath::Imath FLTK 
add_subdirectory(mrvIcons)
add_subdirectory(mrvOptions)     # mrvCore + USD libraries
add_subdirectory(mrvFlmm)        # FLTK
add_subdirectory(mrvWidgets)     # mrvFlmm mrvCore FLTK FLTK_gl MINIzip
add_subdirectory(mrvFLU)         # mrvWidgets, FLTK, Intl
add_subdirectory(mrvUI)          # mrvFLTK, mrvWidgets, Xrandr, wayland-client
if(NOT EMSCRIPTEN)
    add_subdirectory(mrvImage)
endif()
if(TLRENDER_FFMPEG)
    add_subdirectory(mrvVoice)       # mrvWidgets, miniaudio
endif()
if(TLRENDER_VK AND MRV2_BACKEND STREQUAL "VK")
    # tlTimelineVk, tlVk, tlTimeline, tlTimelineUIVk, tlUI
    # mrvUI, mrvEdit, mrvWidgets, mrvCore, FLTK
    add_subdirectory(mrvVk)
endif()
if(TLRENDER_GL AND MRV2_BACKEND STREQUAL "GL")
    # tlGL, tlTimeline, tlTimelineUI, tlUI, glfw
    # mrvUI, mrvEdit, mrvWidgets, mrvCore, FLTK_gl
    add_subdirectory(mrvGL)
endif()
if (TLRENDER_WGPU AND MRV2_BACKEND STREQUAL "WGPU")
    add_subdirectory(mrvWGPU)
endif()
add_subdirectory(mrvViewport)    # mrvWidgets, mrvFLTK and mrvVoice
if(MRV2_PDF)
    add_subdirectory(mrvPDF)     # mrvWidgets
endif()
add_subdirectory(mrvFLTK)    # mrvFLTK, mrvGL or mrvVk
add_subdirectory(mrvEdit)    # mrvViewerport, mrvWidgets, mrvNetwork
add_subdirectory(mrvFl)      # mrvEdit, mrvUI, mrvFLTK, mrvPDF
add_subdirectory(mrvNetwork) # mrvFl, Poco::Net
add_subdirectory(mrvPanels)  # mrvFl, mrvEdit
add_subdirectory(mrvBaseApp) # tlBaseApp, tlCore, freetype
add_subdirectory(mrvApp)  # mrvBaseApp, mrvPanels, mrvFLU, mrvOptions
                          # tlRender::tlDevice
if(MRV2_PYBIND11)
    add_subdirectory(mrvPy)  # mrvApp
endif()
if(TLRENDER_VK AND TLRENDER_NDI AND MRV2_HDR)
    add_subdirectory(mrvHDRWidgets)  # FLTK FLTK_vk Intl
    add_subdirectory(mrvHDR)         # FLTK FLTK_vk NDI Intl
endif()



set( PO_SOURCES ${PO_SOURCES} PARENT_SCOPE)
set( PO_ABS_SOURCES ${PO_ABS_SOURCES} PARENT_SCOPE)


set( PO_HDR_SOURCES ${PO_HDR_SOURCES} PARENT_SCOPE)
set( PO_HDR_ABS_SOURCES ${PO_HDR_ABS_SOURCES} PARENT_SCOPE)
