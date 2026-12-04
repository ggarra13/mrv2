set(UPLOAD_FILE ${CMAKE_CURRENT_LIST_DIR}/BART.m4v@BART.m4v)
set(FONT_FILE ${CMAKE_CURRENT_LIST_DIR}/NotoSans-Regular.ttf@NotoSans-Regular.ttf)

#set(AUDIO_OPTS "-sAUDIO_WORKLET=1 -sWASM_WORKERS=1")
set(AUDIO_OPTS "")
set(ASYNCIFY_OPTS "${AUDIO_OPTS} -sASYNCIFY -sASYNCIFY_STACK_SIZE=65536 -sINCOMING_MODULE_JS_API=wasmMemory,arguments,onAbort,print,printErr")

#
# SUPER OPTIMIZED BUILD
#
set(EM_DEBUG_FLAGS "-O3 -Wl,--strip-all")
set(LINK_FLAGS "-sWASM=1 -pthread -sFETCH -sPTHREAD_POOL_SIZE=50 -sALLOW_MEMORY_GROWTH ${ASYNCIFY_OPTS} --bind -sMINIFY_HTML=0 --preload-file ${UPLOAD_FILE} --preload-file ${FONT_FILE} --shell-file ${CMAKE_CURRENT_LIST_DIR}/shell_minimal.html ${EM_DEBUG_FLAGS}")

#
# OPTIMIZED but stack trace functions
#
# set(EM_DEBUG_FLAGS "-O3 -fexceptions --profiling-funcs -sASSERTIONS=1 -sNO_DISABLE_EXCEPTION_CATCHING")
# set(LINK_FLAGS "-sWASM=1 -pthread -sFETCH -sPTHREAD_POOL_SIZE=50 -sALLOW_MEMORY_GROWTH ${ASYNCIFY_OPTS} --bind -sMINIFY_HTML=0 --preload-file ${UPLOAD_FILE} --shell-file ${CMAKE_CURRENT_LIST_DIR}/shell_minimal.html ${EM_DEBUG_FLAGS}")

#
# DEBUG BUILD
#
#set(EM_DEBUG_FLAGS "-O0 -g3 -gsource-map -sNO_DISABLE_EXCEPTION_CATCHING")
#set(LINK_FLAGS "-s WASM=1 -pthread -sFETCH -sPTHREAD_POOL_SIZE=50 -sALLOW_MEMORY_GROWTH ${ASYNCIFY_OPTS} --bind -sMINIFY_HTML=0 --preload-file ${UPLOAD_FILE} --shell-file ${CMAKE_CURRENT_LIST_DIR}/shell_minimal.html ${EM_DEBUG_FLAGS}")

set(SOURCES main.cpp)
set(HEADERS )

add_executable(wmrv2 ${SOURCES} ${HEADERS})
target_include_directories(wmrv2 BEFORE PUBLIC ${CMAKE_INSTALL_PREFIX}/include )
target_link_directories(wmrv2 BEFORE PUBLIC ${CMAKE_INSTALL_PREFIX}/lib )
target_link_libraries(wmrv2 PRIVATE
    fltk::fltk fltk::webgpu
    mrvApp
    mrvWGPU
    mrvViewport
    mrvUI
    mrvFl
    mrvFLTK
    mrvEdit mrvWidgets
    tlRender::tlTimelineUIWGPU
    tlRender::tlUI
    tlRender::tlTimelineWGPU
    tlRender::tlWGPU
    MINIZIP::minizip)
message(STATUS "LINK_FLAGS=${LINK_FLAGS}")
set_target_properties(wmrv2 PROPERTIES SUFFIX .html LINK_FLAGS ${LINK_FLAGS})
