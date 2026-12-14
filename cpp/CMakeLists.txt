# C++ port of VizHelper (MinGW-w64 g++). The Lua program in the repository root is untouched. See build.bat.
cmake_minimum_required(VERSION 3.20)
project(VizHelper C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(DEPS ${CMAKE_CURRENT_SOURCE_DIR}/deps)
set(ARCH x86_64-w64-mingw32)
set(SDL ${DEPS}/SDL2-2.32.10/${ARCH})
set(SDLTTF ${DEPS}/SDL2_ttf-2.24.0/${ARCH})
set(SDLIMG ${DEPS}/SDL2_image-2.8.8/${ARCH})
set(SDLMIX ${DEPS}/SDL2_mixer-2.8.1/${ARCH})
set(ENET ${DEPS}/enet-1.3.18)
set(OGG ${DEPS}/libogg-1.3.6)
set(THEORA ${DEPS}/libtheora-1.1.1)
set(IMGUI ${DEPS}/imgui-1.91.9b)

# ---- third party, static
add_library(enet STATIC ${ENET}/callbacks.c ${ENET}/compress.c ${ENET}/host.c ${ENET}/list.c ${ENET}/packet.c
            ${ENET}/peer.c ${ENET}/protocol.c ${ENET}/win32.c)
target_include_directories(enet PUBLIC ${ENET}/include)
target_link_libraries(enet PUBLIC ws2_32 winmm)

# libogg's config_types.h is normally written by configure
file(WRITE ${CMAKE_BINARY_DIR}/ogg-include/ogg/config_types.h
"#ifndef __CONFIG_TYPES_H__
#define __CONFIG_TYPES_H__
#include <stdint.h>
typedef int16_t ogg_int16_t;
typedef uint16_t ogg_uint16_t;
typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t;
typedef int64_t ogg_int64_t;
typedef uint64_t ogg_uint64_t;
#endif
")
add_library(theoradec STATIC ${OGG}/src/bitwise.c ${OGG}/src/framing.c
  ${THEORA}/lib/apiwrapper.c ${THEORA}/lib/bitpack.c ${THEORA}/lib/decapiwrapper.c ${THEORA}/lib/decinfo.c
  ${THEORA}/lib/decode.c ${THEORA}/lib/dequant.c ${THEORA}/lib/fragment.c ${THEORA}/lib/huffdec.c ${THEORA}/lib/idct.c
  ${THEORA}/lib/info.c ${THEORA}/lib/internal.c ${THEORA}/lib/quant.c ${THEORA}/lib/state.c)
target_include_directories(theoradec PUBLIC ${CMAKE_BINARY_DIR}/ogg-include ${OGG}/include ${THEORA}/include)
target_compile_options(theoradec PRIVATE -w)

add_library(imgui STATIC ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp
  ${IMGUI}/imgui_widgets.cpp ${IMGUI}/backends/imgui_impl_sdl2.cpp ${IMGUI}/backends/imgui_impl_opengl2.cpp)
target_include_directories(imgui PUBLIC ${IMGUI} ${IMGUI}/backends ${SDL}/include/SDL2)

# ---- shared "love-like" layer
file(GLOB COMMON_SRC CONFIGURE_DEPENDS common/src/*.cpp)
add_library(bb STATIC ${COMMON_SRC})
target_include_directories(bb PUBLIC common/include ${SDL}/include/SDL2 ${SDLTTF}/include/SDL2
  ${SDLIMG}/include/SDL2 ${SDLMIX}/include/SDL2)
target_compile_definitions(bb PUBLIC SDL_MAIN_HANDLED UNICODE _UNICODE NOMINMAX)
target_compile_options(bb PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(bb PUBLIC ${SDLTTF}/lib/libSDL2_ttf.dll.a ${SDLIMG}/lib/libSDL2_image.dll.a
  ${SDLMIX}/lib/libSDL2_mixer.dll.a ${SDL}/lib/libSDL2.dll.a enet theoradec opengl32 shell32 ole32)

set(RUNTIME_DLLS ${SDL}/bin/SDL2.dll ${SDLTTF}/bin/SDL2_ttf.dll ${SDLIMG}/bin/SDL2_image.dll ${SDLMIX}/bin/SDL2_mixer.dll)

# ---- the program, with everything it needs, in build/VizHelper
set(REPO ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(OUT ${CMAKE_BINARY_DIR}/VizHelper)
file(GLOB SRC CONFIGURE_DEPENDS src/*.cpp)
add_executable(VizHelper WIN32 ${SRC})
set_target_properties(VizHelper PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${OUT})
target_compile_options(VizHelper PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(VizHelper PRIVATE bb imgui winhttp)
target_link_options(VizHelper PRIVATE -static-libgcc -static-libstdc++ -Wl,-Bstatic,--whole-archive -lwinpthread
                    -Wl,--no-whole-archive,-Bdynamic -s)

add_custom_target(package_files ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${OUT}/licenses
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RUNTIME_DLLS} ${REPO}/LICENSE ${OUT}
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/THIRD-PARTY.txt ${OUT}/licenses
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${REPO}/assets ${OUT}/assets
  COMMAND ${CMAKE_COMMAND} -E make_directory ${OUT}/fonts/segoeui
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${REPO}/fonts/segoeui/segoeui.ttf ${REPO}/fonts/segoeui/segoeuib.ttf ${OUT}/fonts/segoeui
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/SDL2-2.32.10/LICENSE.txt ${OUT}/licenses/SDL2.txt
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/SDL2_ttf-2.24.0/LICENSE.txt ${OUT}/licenses/SDL2_ttf.txt
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/SDL2_image-2.8.8/LICENSE.txt ${OUT}/licenses/SDL2_image.txt
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/SDL2_mixer-2.8.1/LICENSE.txt ${OUT}/licenses/SDL2_mixer.txt
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/enet-1.3.18/LICENSE ${OUT}/licenses/ENet.txt
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/libogg-1.3.6/COPYING ${OUT}/licenses/libogg.txt
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/libtheora-1.1.1/COPYING ${OUT}/licenses/libtheora.txt
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DEPS}/imgui-1.91.9b/LICENSE.txt ${OUT}/licenses/DearImGui.txt
)
add_dependencies(package_files VizHelper)
