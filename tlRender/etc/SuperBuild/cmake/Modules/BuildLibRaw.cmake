if (USE_SYSTEM_LIBS)
    find_package(LibRaw)
    set(LibRaw_DEP )
endif()

if (NOT LibRaw_FOUND)
    include(ExternalProject)

    set(LibRaw_GIT_REPOSITORY "https://github.com/LibRaw/LibRaw.git")
    set(LibRaw_GIT_TAG "0.22.2")

    set(LibRaw_cmake_GIT_REPOSITORY "https://github.com/LibRaw/LibRaw-cmake")
    set(LibRaw_cmake_GIT_TAG "eb98e4325aef2ce85d2eb031c2ff18640ca616d3")

    ExternalProject_Add(
	LibRaw_cmake
	GIT_REPOSITORY ${LibRaw_cmake_GIT_REPOSITORY}
	GIT_TAG ${LibRaw_cmake_GIT_TAG}
	BUILD_IN_SOURCE 0
	BUILD_ALWAYS 0
	UPDATE_COMMAND ""
	PREFIX ${CMAKE_CURRENT_BINARY_DIR}/../../../deps/LibRaw_cmake
	INSTALL_DIR ${CMAKE_INSTALL_PREFIX}
	CONFIGURE_COMMAND ""
	BUILD_COMMAND ""
	INSTALL_COMMAND ""
    )

    set(LibRaw_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    if(APPLE)
	set(LibRaw_CXX_FLAGS "-Wno-register ${CMAKE_CXX_FLAGS}")
    endif()

    set(LibRaw_ARGS
	${TLRENDER_EXTERNAL_ARGS}
	-DBUILD_SHARED_LIBS=ON
	-DBUILD_STATIC_LIBS=OFF
	-DENABLE_OPENMP=ON
	-DENABLE_JASPER=OFF
	-DENABLE_LCMS=ON
	-DENABLE_X3FTOOLS=ON
	-DENABLE_EXAMPLES=OFF
	-DBUILD_TESTING=OFF
	-DCMAKE_CXX_FLAGS=${LibRaw_CXX_FLAGS}
    )

    #
    # This copies the .cmake files from Libraw-cmake.
    #
    set(LibRaw_PATCH
	COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
	${CMAKE_CURRENT_BINARY_DIR}/../../../deps/LibRaw_cmake/src/LibRaw_cmake/cmake <SOURCE_DIR>/cmake
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
	${CMAKE_CURRENT_BINARY_DIR}/../../../deps/LibRaw_cmake/src/LibRaw_cmake/CMakeLists.txt <SOURCE_DIR>
    )

    set(LibRaw_DEPENDENCIES LibRaw_cmake ${LCMS2_DEP} ${ZLIB_DEP})
    if(TLRENDER_JPEG)
	list(APPEND LibRaw_DEPENDENCIES ${libjpeg-turbo_DEP})
    endif()
    message(STATUS "LibRaw DEPENDENCIES=${LibRaw_DEPENDENCIES}")
    
    ExternalProject_Add(
	LibRaw
	PREFIX ${CMAKE_CURRENT_BINARY_DIR}/../../../deps/LibRaw
	GIT_REPOSITORY ${LibRaw_GIT_REPOSITORY}
	GIT_TAG ${LibRaw_GIT_TAG}
	DEPENDS ${LibRaw_DEPENDENCIES}
	PATCH_COMMAND ${LibRaw_PATCH}
	LIST_SEPARATOR |
	CMAKE_ARGS ${LibRaw_ARGS}
    )

    set(LibRaw_DEP LibRaw)
endif()
