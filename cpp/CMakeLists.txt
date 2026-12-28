cmake_minimum_required(VERSION 3.20)
project(mangalore LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

# Build static libwebp (CPU-dispatched SSE2/AVX2 at runtime -> works on EVERY x86-64 PC, no Windows WebP codec needed)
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
add_subdirectory(third_party/libwebp EXCLUDE_FROM_ALL)

# True native Windows GUI application (WIN32 subsystem -> zero console window popup)
add_executable(MangaLore WIN32
    resources/app.rc
    third_party/miniz.c
    src/image.cpp
    src/panel_detector.cpp
    src/book_reader.cpp
    src/ort_runtime.cpp
    src/voice_casting.cpp
    src/panel_vision.cpp
    src/local_ocr.cpp
    src/tts_kokoro.cpp
    src/gemini_client.cpp
    src/web_fetcher.cpp
    src/window_capture.cpp
    src/app_host.cpp
    src/engine_server.cpp
    src/main.cpp
)

target_include_directories(MangaLore PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pdfium
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libwebp/src
)

target_compile_definitions(MangaLore PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    UNICODE
    _UNICODE
)

if (MINGW)
    # Universal x86-64 baseline (-march=x86-64 -mtune=generic): runs on EVERY 64-bit Windows PC worldwide!
    target_compile_options(MangaLore PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-O3 -march=x86-64 -mtune=generic -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type>
        $<$<COMPILE_LANGUAGE:C>:-O3 -march=x86-64 -mtune=generic -Wno-unused-parameter -Wno-sign-compare>
    )
    target_link_options(MangaLore PRIVATE
        -static
        -static-libgcc
        -static-libstdc++
    )
elseif (MSVC)
    target_compile_options(MangaLore PRIVATE /O2 /utf-8 /EHsc)
endif()

target_link_libraries(MangaLore PRIVATE
    webp
    ole32
    windowscodecs
    winhttp
    ws2_32
    crypt32
    psapi
    dwmapi
    shlwapi
    bcrypt
    gdi32
    user32
    shell32
)

# Stage all runtime assets, UI, WebView2 loader, and DLLs next to MangaLore.exe
set(RUNTIME_OUT "${CMAKE_CURRENT_BINARY_DIR}")
set(BACKEND_VENV "${CMAKE_CURRENT_SOURCE_DIR}/../backend/.venv/Lib/site-packages")

add_custom_command(TARGET MangaLore POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/assets" "${RUNTIME_OUT}/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/ui" "${RUNTIME_OUT}/ui"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pdfium/pdfium.dll" "${RUNTIME_OUT}/pdfium.dll"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/WebView2Loader.dll" "${RUNTIME_OUT}/WebView2Loader.dll"
    COMMENT "Staging MangaLore UI, assets, pdfium.dll, and WebView2Loader.dll"
)

if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/MicrosoftEdgeWebview2Setup.exe")
    add_custom_command(TARGET MangaLore POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/MicrosoftEdgeWebview2Setup.exe" "${RUNTIME_OUT}/MicrosoftEdgeWebview2Setup.exe"
    )
endif()
if (EXISTS "${BACKEND_VENV}/onnxruntime/capi/onnxruntime.dll")
    add_custom_command(TARGET MangaLore POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BACKEND_VENV}/onnxruntime/capi/onnxruntime.dll" "${RUNTIME_OUT}/onnxruntime.dll"
    )
endif()
if (EXISTS "${BACKEND_VENV}/onnxruntime/capi/onnxruntime_providers_shared.dll")
    add_custom_command(TARGET MangaLore POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BACKEND_VENV}/onnxruntime/capi/onnxruntime_providers_shared.dll" "${RUNTIME_OUT}/onnxruntime_providers_shared.dll"
    )
endif()
if (EXISTS "${BACKEND_VENV}/espeakng_loader/espeak-ng.dll")
    add_custom_command(TARGET MangaLore POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BACKEND_VENV}/espeakng_loader/espeak-ng.dll" "${RUNTIME_OUT}/espeak-ng.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${BACKEND_VENV}/espeakng_loader/espeak-ng-data" "${RUNTIME_OUT}/espeak-ng-data"
    )
endif()
