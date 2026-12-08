cmake_minimum_required(VERSION 3.20)
project(wowatmos VERSION 0.3.11 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "wowatmos must be built as 32-bit (WoW.exe 1.12.1 is x86). Use the x86 VS developer environment.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# static CRT: no dependency on a VC++ redistributable inside the game folder
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# ---------------------------------------------------------------- shaders
# HLSL (shader model 3) is compiled at build time with fxc into headers that
# are embedded in the DLL. Nothing is compiled at runtime.
find_program(FXC fxc
  PATHS "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22000.0/x86"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x86"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x86"
  REQUIRED)

set(SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT})

function(add_shader NAME PROFILE)
  set(src ${CMAKE_SOURCE_DIR}/shaders/${NAME}.hlsl)
  set(out ${SHADER_OUT}/${NAME}.h)
  add_custom_command(
    OUTPUT ${out}
    COMMAND ${FXC} /nologo /T ${PROFILE} /E main /O3 /Vn g_${NAME} /Fh ${out} ${src}
    DEPENDS ${src} ${CMAKE_SOURCE_DIR}/shaders/common.hlsli
    COMMENT "fxc ${NAME}.hlsl (${PROFILE})")
  set(SHADER_HEADERS ${SHADER_HEADERS} ${out} PARENT_SCOPE)
endfunction()

add_shader(fullscreen_vs vs_3_0)
add_shader(fog_ps ps_3_0)
add_shader(rays_ps ps_3_0)
add_shader(water_ps ps_3_0)
add_shader(mask_ps ps_2_0)
add_shader(textmask_ps ps_2_0)
add_shader(depthcopy_ps ps_3_0)
add_shader(depthrestore_ps ps_3_0)
add_shader(shadow_ps ps_3_0)
add_shader(glowpre_ps ps_3_0)
add_shader(glowdown_ps ps_3_0)
add_shader(glowup_ps ps_3_0)
add_shader(glowapply_ps ps_3_0)
add_shader(grade_ps ps_3_0)
add_shader(ao_ps ps_3_0)
add_shader(aoblur_ps ps_3_0)
add_shader(aoapply_ps ps_3_0)

# ---------------------------------------------------------------- minhook
add_library(minhook STATIC
  third_party/minhook/src/buffer.c
  third_party/minhook/src/hook.c
  third_party/minhook/src/trampoline.c
  third_party/minhook/src/hde/hde32.c)
target_include_directories(minhook PUBLIC third_party/minhook/include)

# ---------------------------------------------------------------- dll
add_library(wowatmos SHARED
  src/dllmain.cpp
  src/config.cpp
  src/log.cpp
  src/game.cpp
  src/device_hooks.cpp
  src/renderer.cpp
  src/vtbl_index.c
  src/lua_api.cpp
  src/noise.cpp
  ${SHADER_HEADERS})

target_include_directories(wowatmos PRIVATE src ${SHADER_OUT})
target_compile_definitions(wowatmos PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
  WOWATMOS_VERSION="${PROJECT_VERSION}")
# game code is only patched through MinHook (RenderWorld); everything else goes through the D3D9 device vtable
target_compile_options(wowatmos PRIVATE /W3 /EHsc /arch:SSE2 /fp:fast /Zi)
target_link_options(wowatmos PRIVATE /DEBUG /OPT:REF /OPT:ICF /SAFESEH:NO)
# no d3d9.lib: we only talk to the game's device through COM, so d3d9.dll is never loaded early by us
target_link_libraries(wowatmos PRIVATE minhook user32)
