cmake_minimum_required(VERSION 3.20)
project(HTool VERSION 1.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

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

add_executable(htool src/main.c src/gl3d.c src/tools.c)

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

install(TARGETS htool RUNTIME DESTINATION bin)
