
if (USE_SYSTEM_LIBS)
    find_package(PNG CONFIG)
    set(PNG_DEP )
endif()

if (NOT PNG_FOUND)
    include(ExternalProject)

    set(PNG_GIT_REPOSITORY "https://github.com/pnggroup/libpng.git")
    set(PNG_GIT_TAG "v1.6.59") # was v1.6.58
    
    set(PNG_DEPENDENCIES ${ZLIB_DEP})
    message(STATUS "PNG DEPENDENCIES=${PNG_DEPENDENCIES}")



    if(EMSCRIPTEN)
	set(PNG_SHARED_LIBS OFF)
	set(PNG_STATIC_LIBS ON)
    else()
        if(UNIX AND NOT APPLE)
	    set(PNG_SHARED_LIBS ON)
	    set(PNG_STATIC_LIBS OFF)
        else()
	    set(PNG_SHARED_LIBS ON)
	    set(PNG_STATIC_LIBS OFF)
	    if(NOT BUILD_SHARED_LIBS)
	        set(PNG_SHARED_LIBS OFF)
	        set(PNG_STATIC_LIBS ON)
	    endif()
        endif()
    endif()

    set(PNG_ARGS
	${TLRENDER_EXTERNAL_ARGS}
	-DCMAKE_INSTALL_LIBDIR=lib
	-DCMAKE_POSITION_INDEPENDENT_CODE=ON
	-DPNG_SHARED=${PNG_SHARED_LIBS}
	-DPNG_STATIC=${PNG_STATIC_LIBS}
	-DPNG_TESTS=OFF
	-DPNG_ARM_NEON=off   # must be lower-case
	-DSKIP_INSTALL_EXECUTABLES=ON
	-DSKIP_INSTALL_PROGRAMS=ON
	-DSKIP_INSTALL_FILES=ON)


    ExternalProject_Add(
	PNG
	PREFIX ${CMAKE_CURRENT_BINARY_DIR}/../../../deps/PNG
	DEPENDS ${PNG_DEPENDENCIES}
	GIT_REPOSITORY ${PNG_GIT_REPOSITORY}
	GIT_TAG ${PNG_GIT_TAG}

	LIST_SEPARATOR |
	CMAKE_ARGS ${PNG_ARGS})

    set(PNG_DEP PNG)
endif()
