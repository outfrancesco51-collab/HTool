cmake_minimum_required(VERSION 3.21)
project(HTool VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ---------------------------------------------------------------------------
# SDL3: prima prova il pacchetto di sistema / vcpkg, altrimenti FetchContent.
# ---------------------------------------------------------------------------
find_package(SDL3 QUIET)

if(NOT SDL3_FOUND)
    message(STATUS "SDL3 non trovata nel sistema: la compilo da sorgente (FetchContent)")
    include(FetchContent)
    # Senza header GL desktop (libgl1-mesa-dev) SDL non compila il driver
    # GLX: ripiega su OpenGL ES/EGL, che l'app dichiara e gestisce.
    include(CheckIncludeFile)
    check_include_file("GL/gl.h" HTOOL_HAVE_GL_H)
    if(NOT HTOOL_HAVE_GL_H AND NOT WIN32 AND NOT APPLE)
        message(STATUS "GL/gl.h assente: SDL_OPENGL=OFF, fallback OpenGL ES dichiarato")
        set(SDL_OPENGL OFF CACHE BOOL "" FORCE)
    endif()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON  CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        SDL3
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG        release-3.2.16
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(SDL3)
endif()

# ---------------------------------------------------------------------------
# htool_core: parser ETS2 originali in C++20 dietro API C stabile
# (src/core/htool_core.h). zlib e' opzionale: senza, le entry DEFLATE sono
# rifiutate con errore dichiarato e STORE continua a funzionare.
# ---------------------------------------------------------------------------
find_package(ZLIB QUIET)
add_library(htool_core STATIC
    src/core/core_text.cpp
    src/core/core_archive.cpp
    src/core/core_sector.cpp
    src/scs/scs_wrapper.cpp
    src/menu/advanced_menu.cpp)
target_include_directories(htool_core PUBLIC src/core src/scs src/menu)
if(ZLIB_FOUND)
    target_compile_definitions(htool_core PUBLIC HT_HAS_ZLIB=1)
    target_link_libraries(htool_core PUBLIC ZLIB::ZLIB)
    message(STATUS "zlib trovata: DEFLATE attivo in htool_core")
else()
    message(STATUS "zlib NON trovata: DEFLATE dichiarato non disponibile")
endif()
target_compile_options(htool_core PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>)

# ---------------------------------------------------------------------------
# Backend Direct3D 12 nativo (fase 2, solo Windows): renderer_dx12.cpp
# con RAII COM proprio (MinGW/MSVC, niente WRL). Fuori Windows o con
# l'opzione OFF si compila lo stub dichiarato con la stessa API.
# ---------------------------------------------------------------------------
option(HTOOL_RENDERER_DX12 "Backend Direct3D 12 nativo (solo Windows)" ON)
if(WIN32 AND HTOOL_RENDERER_DX12)
    set(HTOOL_DX12_SOURCE src/render/renderer_dx12.cpp)
    message(STATUS "Renderer DX12: attivo (Windows, offscreen+readback dichiarato)")
else()
    set(HTOOL_DX12_SOURCE src/render/renderer_dx12_stub.cpp)
    message(STATUS "Renderer DX12: stub dichiarato (solo Windows / opzione OFF), fallback OpenGL")
endif()

add_executable(htool src/main.c src/gl3d.c src/tools.c ${HTOOL_DX12_SOURCE})
target_link_libraries(htool PRIVATE htool_core)

if(WIN32 AND HTOOL_RENDERER_DX12)
    target_compile_definitions(htool PRIVATE HTOOL_HAS_DX12=1)
    target_link_libraries(htool PRIVATE d3d12 dxgi d3dcompiler dxguid)
    if(MINGW)
        # Niente DLL runtime MinGW da redistribuire per il nostro exe;
        # SDL3.dll e le sue dipendenze restano nel pacchetto CPack.
        target_link_options(htool PRIVATE -static-libgcc -static-libstdc++)
    endif()
endif()

# OpenGL 3.3 core via SDL3 window/context (declared backend, not SDL_GPU)
if(WIN32)
    target_link_libraries(htool PRIVATE opengl32)
elseif(APPLE)
    target_link_libraries(htool PRIVATE "-framework OpenGL")
elseif(NOT EMSCRIPTEN)
    # All GL entry points are loaded via SDL_GL_GetProcAddress, so no GL
    # headers/dev package are required; link libGL only when available.
    find_package(OpenGL QUIET)
    if(OpenGL_FOUND)
        target_link_libraries(htool PRIVATE OpenGL::GL)
    endif()
endif()

enable_testing()
add_test(NAME htool-selftest COMMAND htool --selftest)
add_executable(htool_core_tests tests/core_tests.cpp)
target_link_libraries(htool_core_tests PRIVATE htool_core)
target_compile_options(htool_core_tests PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>)
add_test(NAME htool-core-tests COMMAND htool_core_tests)
add_executable(htool_scs_tests tests/scs_tests.cpp)
target_link_libraries(htool_scs_tests PRIVATE htool_core)
target_compile_options(htool_scs_tests PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>)
add_test(NAME htool-scs-tests COMMAND htool_scs_tests)

# Plugin nativo SCS SDK C/C++ (Telemetry + Input API): DLL Windows /
# SO Linux da mettere in bin/win_x64/plugins (o linux_x64/plugins).
# Header ufficiali SCS SDK 1.17 in src/sdk/include, licenza permissiva
# con notice in src/sdk/SCS_SDK_LICENSE.txt. C# resta esterno.
if(NOT EMSCRIPTEN)
add_library(htool_telemetry MODULE src/sdk/htool_telemetry_plugin.cpp)
target_include_directories(htool_telemetry PRIVATE src/sdk)
set_target_properties(htool_telemetry PROPERTIES
    OUTPUT_NAME htool_telemetry PREFIX "")
target_compile_options(htool_telemetry PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>)
if(NOT WIN32)
    target_link_libraries(htool_telemetry PRIVATE rt)
endif()
endif() # NOT EMSCRIPTEN (plugin SDK nativo, non wasm)
if(NOT EMSCRIPTEN)
    add_executable(htool_sdk_mock_host tests/sdk_mock_host.cpp)
    target_compile_options(htool_sdk_mock_host PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
        $<$<CXX_COMPILER_ID:MSVC>:/W4>)
    if(NOT WIN32)
        target_link_libraries(htool_sdk_mock_host PRIVATE dl)
        add_test(NAME htool-sdk-mock-host
                 COMMAND htool_sdk_mock_host $<TARGET_FILE:htool_telemetry>)
    endif()
endif()

# C# scripting (src/scripting): build opzionale solo con .NET SDK.
# Senza SDK il resto di HTool compila e il menu dichiara C# assente.
find_program(HTOOL_DOTNET dotnet)
option(HTOOL_BUILD_SCRIPTING "Build C# scripting host (richiede .NET SDK 8)" ON)
if(HTOOL_BUILD_SCRIPTING AND HTOOL_DOTNET AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/HTool.ScriptHost/HTool.ScriptHost.csproj)
    add_custom_target(htool_scripting ALL
        COMMAND ${HTOOL_DOTNET} publish
                ${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/HTool.ScriptHost/HTool.ScriptHost.csproj
                -c Release -o ${CMAKE_CURRENT_BINARY_DIR}/scripting
        COMMENT "Build host scripting C# HTool.ScriptHost"
        VERBATIM)
    message(STATUS "Scripting C#: dotnet trovato, host incluso nella build")
else()
    message(STATUS "Scripting C#: dotnet/host assente, dichiarato non incluso")
endif()

target_compile_options(htool PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
    $<$<C_COMPILER_ID:MSVC>:/W4>
)

if(TARGET SDL3::SDL3)
    target_link_libraries(htool PRIVATE SDL3::SDL3)
elseif(TARGET SDL3-static)
    target_link_libraries(htool PRIVATE SDL3-static)
else()
    target_link_libraries(htool PRIVATE SDL3)
endif()

if(NOT WIN32 AND NOT EMSCRIPTEN)
    target_link_libraries(htool PRIVATE m)
endif()

# ---------------------------------------------------------------------------
# WebAssembly (Emscripten): pagina HTML + memoria espandibile.
# ---------------------------------------------------------------------------
if(EMSCRIPTEN)
    set_target_properties(htool PROPERTIES SUFFIX ".html")
    target_link_options(htool PRIVATE
        "-sALLOW_MEMORY_GROWTH=1"
        "-sFORCE_FILESYSTEM=1"
    )
endif()

# ---------------------------------------------------------------------------
# Install + CPack: ZIP Windows (exe + SDL3.dll/dipendenze runtime +
# README/LICENSE/docs/licenze terze), TGZ Linux (bin/ + share/doc).
# SDL3 da FetchContent e' statica (dichiarato): nessuna SDL3.dll.
# SDL3 di sistema/MSYS2 e' dinamica: RUNTIME_DEPENDENCIES la include
# con le sue dipendenze non di sistema.
# ---------------------------------------------------------------------------
if(WIN32)
    set(HTOOL_DOC_DEST .)
    set(HTOOL_PACKAGE_PLATFORM windows-x64)
    install(TARGETS htool
        RUNTIME_DEPENDENCIES
            PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
            POST_EXCLUDE_REGEXES ".*[\\/][Ss]ystem32[\\/].*"
        RUNTIME DESTINATION .)
else()
    set(HTOOL_DOC_DEST share/doc/htool)
    set(HTOOL_PACKAGE_PLATFORM linux-x64)
    if(APPLE)
        set(HTOOL_PACKAGE_PLATFORM macos)
    endif()
    install(TARGETS htool RUNTIME DESTINATION bin)
endif()
install(FILES README.md LICENSE DESTINATION ${HTOOL_DOC_DEST})
install(FILES docs/FORMATS.md docs/SCS_WRAPPER.md docs/SCRIPTING_CSHARP.md docs/SCS_SDK_PLUGIN.md docs/RENDERER_DX12.md docs/RELEASE_NOTES.md
              docs/THIRD_PARTY_LICENSES.md
        DESTINATION ${HTOOL_DOC_DEST}/docs)
install(FILES python/htool_ai.py python/requirements.txt
        DESTINATION ${HTOOL_DOC_DEST}/python)
if(TARGET htool_telemetry)
install(TARGETS htool_telemetry
        LIBRARY DESTINATION ${HTOOL_DOC_DEST}/sdk-plugin
        RUNTIME DESTINATION ${HTOOL_DOC_DEST}/sdk-plugin)
endif()
install(FILES src/sdk/SCS_SDK_LICENSE.txt src/sdk/htool_telemetry_shared.h
        DESTINATION ${HTOOL_DOC_DEST}/sdk-plugin)

set(CPACK_PACKAGE_NAME HTool)
set(CPACK_PACKAGE_VENDOR "outfrancesco51-collab")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_FILE_NAME "HTool-${PROJECT_VERSION}-${HTOOL_PACKAGE_PLATFORM}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "HTool - ETS2 Modding Toolkit 3D (OpenGL 3.3 / Direct3D 12 Windows)")
set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE)
set(CPACK_RESOURCE_FILE_README ${CMAKE_CURRENT_SOURCE_DIR}/README.md)
set(CPACK_STRIP_FILES TRUE)
if(WIN32)
    set(CPACK_GENERATOR ZIP)
else()
    set(CPACK_GENERATOR TGZ)
endif()
include(CPack)

# MinGW: runtime statico per exe e DLL plugin (il plugin vive in
# bin/win_x64/plugins del gioco: nessuna DLL MinGW accanto, exit 127
# da libwinpthread/libgcc/libstdc++ mancanti va evitato alla radice).
if(MINGW)
  foreach(_t htool htool_telemetry)
    if(TARGET ${_t})
      target_link_options(${_t} PRIVATE -static-libgcc -static-libstdc++
        -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
      if(_t STREQUAL "htool")
        # Console subsystem: selftest/log visibili, niente WinMain/SDLmain.
        target_link_options(${_t} PRIVATE -Wl,--subsystem,console)
      endif()
    endif()
  endforeach()
endif()
