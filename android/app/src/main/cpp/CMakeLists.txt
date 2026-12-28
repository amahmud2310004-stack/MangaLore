cmake_minimum_required(VERSION 3.22.1)
project(mangalore_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

get_filename_component(MANGA_CPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../cpp" ABSOLUTE)

# Build static libwebp cleanly for each Android ABI (ARM64 NEON, ARMv7, x86_64)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_CWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_DWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_GIF2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_IMG2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_VWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPINFO OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_LIBWEBPMUX OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPMUX OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBP_JS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_FUZZTEST OFF CACHE BOOL "" FORCE)
set(WEBP_USE_THREAD OFF CACHE BOOL "" FORCE)
add_subdirectory("${MANGA_CPP_DIR}/third_party/libwebp" "${CMAKE_CURRENT_BINARY_DIR}/libwebp" EXCLUDE_FROM_ALL)

add_library(mangalore_engine SHARED
    jni_bridge.cpp
    "${MANGA_CPP_DIR}/third_party/miniz.c"
    "${MANGA_CPP_DIR}/src/image.cpp"
    "${MANGA_CPP_DIR}/src/panel_detector.cpp"
    "${MANGA_CPP_DIR}/src/book_reader.cpp"
    "${MANGA_CPP_DIR}/src/ort_runtime.cpp"
    "${MANGA_CPP_DIR}/src/voice_casting.cpp"
    "${MANGA_CPP_DIR}/src/panel_vision.cpp"
    "${MANGA_CPP_DIR}/src/local_ocr.cpp"
    "${MANGA_CPP_DIR}/src/tts_kokoro.cpp"
    "${MANGA_CPP_DIR}/src/gemini_client.cpp"
    "${MANGA_CPP_DIR}/src/web_fetcher.cpp"
    "${MANGA_CPP_DIR}/src/engine_server.cpp"
)

target_include_directories(mangalore_engine PRIVATE
    "${MANGA_CPP_DIR}/src"
    "${MANGA_CPP_DIR}/third_party"
    "${MANGA_CPP_DIR}/third_party/libwebp/src"
)

target_compile_options(mangalore_engine PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-O3 -fvisibility=hidden -Wno-unused-parameter -Wno-missing-field-initializers>
    $<$<COMPILE_LANGUAGE:C>:-O3 -Wno-unused-parameter -Wno-sign-compare>
)

target_link_libraries(mangalore_engine PRIVATE
    webp
    android
    log
    dl
    z
)
