# SPDX-License-Identifier: BSD-3-Clause
# mrv2 
# Copyright Contributors to the mrv2 Project. All rights reserved.

set(HEADERS
    mrvApp.h
    mrvBenchmark.h
    mrvFilesModel.h
    mrvGlobals.h
    mrvMainControl.h
    mrvSettingsObject.h
    mrvStdAnyHelper.h
)
set(SOURCES
    mrvApp.cpp
    mrvBenchmark.cpp
    mrvFilesModel.cpp
    mrvGlobals.cpp
    mrvMainControl.cpp
    mrvSettingsObject.cpp
)

if(APPLE)
    list(APPEND SOURCES
	macIcon.mm)
endif()

add_library(mrvApp ${SOURCES} ${HEADERS})
if (NOT EMSCRIPTEN)
    files_to_absolute_paths()
endif()


set(LIBRARIES mrvBaseApp)
list(APPEND LIBRARIES mrvPanels mrvOptions)

if (TLRENDER_NDI)
    list(APPEND LIBRARIES tlRender::tlDevice)
endif()

target_link_libraries(mrvApp PUBLIC ${LIBRARIES} )
target_compile_definitions(mrvApp PRIVATE
    MRV2_ICON_PATH="${CMAKE_SOURCE_DIR}/../src/etc/macOS/mrv2.icns")
target_include_directories(mrvApp PUBLIC ${INCLUDES} )
set_target_properties(mrvApp PROPERTIES FOLDER lib)



install(TARGETS mrvApp
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
    PUBLIC_HEADER DESTINATION include/mrvApp
    COMPONENT libraries )
