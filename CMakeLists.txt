
# ge - ReXGlue Recompiled Project
#
# This file is yours to edit. 'rexglue migrate' will NOT overwrite it.
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(ge LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Shared builds must not carry the developer's folder layout (and with it the
# Windows user name): source paths recorded by __FILE__ in log and assert
# messages are rewritten to short project-relative names. Set before the SDK
# is added so its targets inherit it too.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    cmake_path(CONVERT "${CMAKE_SOURCE_DIR}" TO_CMAKE_PATH_LIST _ge_source_root NORMALIZE)
    add_compile_options("-ffile-prefix-map=${_ge_source_root}=goldeneye")
    if(REXSDK_DIR)
        cmake_path(CONVERT "${REXSDK_DIR}" TO_CMAKE_PATH_LIST _ge_sdk_root NORMALIZE)
        add_compile_options("-ffile-prefix-map=${_ge_sdk_root}=rexglue-sdk")
    endif()
endif()

# With REXSDK_DIR (the presets point it at the rexglue-sdk submodule, upstream
# v0.10.0), apply this project's SDK changes before the SDK is added; see
# cmake/RexgluePatch.cmake. Without it, an installed, already patched SDK is
# found through find_package (rexglue_DIR).
if(REXSDK_DIR)
    include(cmake/RexgluePatch.cmake)
endif()

include(generated/rexglue.cmake)

# Sources
set(GE_SOURCES
    src/main.cpp
    src/ge_hooks.cpp
    src/ge_menu.cpp
    src/ge_postfx.cpp
    src/ge_speedrun.cpp
    src/ge_names.cpp
    src/ge_report.cpp
    src/ge_username.cpp
    src/ge_ce_patches.cpp
    src/ge_native_menu.cpp
    src/ge_portraits.cpp
    src/ge_hit_fixes.cpp
    src/ge_bullet_holes.cpp
    src/ge_cradle_heli.cpp
    src/ge_held_guns.cpp
    src/ge_plastique.cpp
    src/ge_caius_crates.cpp
    src/ge_level_art.cpp
    src/ge_sharper.cpp
    src/ge_satellite.cpp
    src/ge_title_logo.cpp
    src/ge_door_sounds.cpp
    src/ge_picture_edges.cpp
    src/ge_cloud_colour.cpp
    src/ge_monitor_screens.cpp
    src/ge_level_doorways.cpp
    src/ge_setup.cpp
    src/ge_coop.cpp
    src/ge_coop_net.cpp
    src/ge_coop_pack.cpp
    src/ge_coop_impair.cpp
    src/ge_coop_rules.cpp
    src/ge_coop_spectate.cpp
    src/ge_coop_score.cpp
    src/ge_mp_players.cpp
    src/ge_lan_packets.cpp
    src/ge_host_change.cpp
    src/ge_mp_spawns.cpp
    src/ge_music_player.cpp
    src/ge_custom_music.cpp
    src/ge_texture_packs.cpp
    src/ge_texture_files.cpp
    src/ge_new_art.cpp
)
# The native renderer (Plume, XenosRecomp, Microsoft's shader compiler), the
# GPU detection behind Render Scale "Auto" and the LAN adapter names / firewall
# log lines are Windows only; elsewhere the classic renderer runs,
# ge_native_stubs.cpp stands in for the rest and ge_lan_adapters_posix.cpp
# lists the adapters.
if(WIN32)
    list(APPEND GE_SOURCES
        src/ge_lan_adapters.cpp
        src/ge_lan_diagnostics.cpp
        src/ge_gpu_detect.cpp
        src/ge_native_probe.cpp
        src/ge_native_gpu.cpp
        src/ge_native_shaders.cpp
    )
else()
    list(APPEND GE_SOURCES src/ge_native_stubs.cpp src/ge_lan_adapters_posix.cpp)
    # Linux also builds the native renderer (Plume on Vulkan only, see below)
    # and its own GPU detection; ge_native_stubs.cpp then keeps only the display
    # stand-ins.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND GE_SOURCES
            src/ge_native_probe.cpp
            src/ge_native_gpu.cpp
            src/ge_native_shaders.cpp
            src/ge_guarded_read.cpp
            src/ge_gpu_detect_linux.cpp
        )
    endif()
endif()

# The release version: VERSION is the single source of truth (Make-Release.ps1
# and Build-Stubs.ps1 read the same file). It goes into the exe's version
# resource through a generated header GoldenEye.rc includes.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" GE_VERSION)
string(STRIP "${GE_VERSION}" GE_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
string(REGEX MATCHALL "[0-9]+" _ge_version_parts "${GE_VERSION}")
list(APPEND _ge_version_parts 0 0 0 0)
list(SUBLIST _ge_version_parts 0 4 _ge_version_parts)
list(JOIN _ge_version_parts "," GE_VERSION_COMMA)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated_include/ge_version_rc.h"
    CONTENT "// Generated from VERSION by CMakeLists.txt.\n#define GE_VERSION_STR \"${GE_VERSION}\"\n#define GE_VERSION_COMMA ${GE_VERSION_COMMA}\n"
    @ONLY)

# The player names the launcher picks one from at first start; the player card's
# arrows cycle through the same list (ge_native_menu.cpp includes it).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/player-names.txt" _ge_player_names)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/player-names.txt")
set(_ge_names_c "")
foreach(_name IN LISTS _ge_player_names)
    string(STRIP "${_name}" _name)
    string(LENGTH "${_name}" _len)
    if(_len GREATER 0 AND _len LESS 16 AND NOT _name MATCHES "[\"\\\\]")
        string(APPEND _ge_names_c "    \"${_name}\",\n")
    endif()
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated_include/ge_player_names.h"
    CONTENT "// Generated from packaging/player-names.txt by CMakeLists.txt.\nstatic const char* const kGePlayerNames[] = {\n${_ge_names_c}};\n"
    @ONLY)

if(WIN32)
    # Embed the application icon (GoldenEye.rc -> "MAINICON"). Use LLVM's resource
    # compiler since the toolchain is clang/lld (MSVC rc.exe may not be on PATH).
    if(NOT CMAKE_RC_COMPILER)
        set(CMAKE_RC_COMPILER "llvm-rc")
    endif()
    enable_language(RC)
    # GoldenEye.manifest: UTF-8 as the program's code page (Windows 10 1903 and
    # later), so the game starts from a folder whatever its name.
    add_executable(ge WIN32 ${GE_SOURCES} GoldenEye.rc GoldenEye.manifest)
else()
    add_executable(ge ${GE_SOURCES})
endif()

# Output "GoldenEye 007.exe" (the in-Explorer/process name), independent of the
# internal target/app name "ge" (which still drives ge.toml / the user data dir).
set_target_properties(ge PROPERTIES OUTPUT_NAME "GoldenEye 007")

# The SDK sets REXGLUE_ROOT in its own directory scope only; its macOS helper
# (staging MoltenVK next to the game) reads it from ours.
if(APPLE AND REXSDK_DIR AND NOT REXGLUE_ROOT)
    set(REXGLUE_ROOT "${REXSDK_DIR}")
endif()

rexglue_setup_target(ge GPU_PLUGINS xenos)

# macOS file systems are case-insensitive by default: with the project folder on
# the include path, the VERSION file shadows the C++ <version> header. Nothing
# includes from the project folder itself (src/ and generated/ are on the path),
# so it is taken off again.
if(APPLE)
    foreach(_ge_target ge ge_recomp)
        if(TARGET ${_ge_target})
            get_target_property(_ge_dirs ${_ge_target} INCLUDE_DIRECTORIES)
            list(REMOVE_ITEM _ge_dirs "${CMAKE_CURRENT_SOURCE_DIR}")
            set_target_properties(${_ge_target} PROPERTIES INCLUDE_DIRECTORIES "${_ge_dirs}")
        endif()
    endforeach()
    # xxHash (src/ge_texture_decode.h); elsewhere XenosRecomp's comes with the native renderer.
    if(REXSDK_DIR AND EXISTS "${REXSDK_DIR}/thirdparty/xxHash/xxhash.h")
        target_include_directories(ge PRIVATE "${REXSDK_DIR}/thirdparty/xxHash")
    endif()
endif()

# x86-64-v2 (SSE4.2) so pre-2013 CPUs without AVX2 run it too (issue #22);
# v3 was ~7-12% less CPU time. -ffp-contract=off keeps
# float results identical to the guest (no fused multiply-add). No -march on
# arm64 (Apple Silicon, ARM Linux).
target_compile_options(ge PRIVATE -ffp-contract=off)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
  if(NOT REX_X86_MARCH)  # set by the SDK's CMakeLists; an installed SDK doesn't
    set(REX_X86_MARCH "x86-64-v2" CACHE STRING "x86-64 CPU level for the game code")
  endif()
  target_compile_options(ge PRIVATE -march=${REX_X86_MARCH})
endif()

# Character pictures are read with WIC (ge_portraits.cpp).
if(WIN32)
    target_link_libraries(ge PRIVATE windowscodecs ole32)
    # Check for Updates (src/ge_update.h): WinHTTP and CNG's SHA-256.
    target_link_libraries(ge PRIVATE winhttp bcrypt)
    # LAN Play > LAN Address (src/ge_lan_adapters.cpp): the network names.
    target_link_libraries(ge PRIVATE iphlpapi ws2_32)
    # [lan-check] log lines (src/ge_lan_diagnostics.cpp): firewall rules, network profiles.
    target_link_libraries(ge PRIVATE oleaut32)
endif()

# ge_version_rc.h for GoldenEye.rc (see the VERSION block above).
target_include_directories(ge PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated_include")

# Native renderer (gpu_native, src/ge_native_gpu.cpp): Plume (MIT), D3D12 and Vulkan
# backends (gpu_native_api). Plume and XenosRecomp are submodules in thirdparty/,
# patched by cmake/RendererPatches.cmake (which sets GE_PLUME_DIR and GE_XENOSRECOMP_DIR).
if(WIN32)
    include(cmake/RendererPatches.cmake)
    add_library(ge_plume STATIC
        "${GE_PLUME_DIR}/plume_d3d12.cpp"
        "${GE_PLUME_DIR}/plume_vulkan.cpp"
        "${GE_PLUME_DIR}/contrib/D3D12MemoryAllocator/src/D3D12MemAlloc.cpp")
    target_include_directories(ge_plume PUBLIC
        "${GE_PLUME_DIR}"
        "${GE_PLUME_DIR}/contrib/D3D12MemoryAllocator/include")
    # Plume's Vulkan headers (volk, its Vulkan-Headers) only where Plume's Vulkan
    # types are used: the SDK's Vulkan code (ge_native_vk_out.cpp) keeps its own.
    set(_ge_plume_vk_includes
        "${GE_PLUME_DIR}/contrib/volk"
        "${GE_PLUME_DIR}/contrib/Vulkan-Headers/include"
        "${GE_PLUME_DIR}/contrib/VulkanMemoryAllocator/include")
    target_include_directories(ge_plume PRIVATE ${_ge_plume_vk_includes})
    set_source_files_properties(src/ge_native_gpu.cpp PROPERTIES INCLUDE_DIRECTORIES "${_ge_plume_vk_includes}")
    # The renderer and the probe read guest memory inside __try blocks that must
    # catch a bad page: without asynchronous exceptions clang only catches faults
    # raised in a called function, so a fault in the block itself (a texture
    # naming unmapped memory) ended the game.
    set_property(SOURCE src/ge_native_gpu.cpp src/ge_native_probe.cpp src/ge_report.cpp APPEND PROPERTY COMPILE_OPTIONS -fasync-exceptions)
    target_compile_definitions(ge_plume PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(ge_plume PRIVATE -w)
    target_link_libraries(ge_plume PUBLIC d3d12 dxgi dxguid d3dcompiler)
    target_link_libraries(ge PRIVATE ge_plume)

    # Shader translation on the player's PC (src/ge_native_shaders.cpp): XenosRecomp's
    # recompiler (MIT) turns the game's Xenos shaders into HLSL; Microsoft's DXC
    # (dxcompiler.dll + dxil.dll, redistributable) compiles it. Nothing translated ships.
    set(_ge_xr "${GE_XENOSRECOMP_DIR}/XenosRecomp")
    set(_ge_dxc "${GE_XENOSRECOMP_DIR}/thirdparty/dxc-bin")
    add_library(ge_xenosrecomp STATIC "${_ge_xr}/shader_recompiler.cpp")
    target_include_directories(ge_xenosrecomp PUBLIC
        "${_ge_xr}"
        "${_ge_dxc}/inc"
        "${GE_XENOSRECOMP_DIR}/thirdparty/smol-v/source"
        "${GE_XENOSRECOMP_DIR}/thirdparty/zstd/lib"
        "${GE_XENOSRECOMP_DIR}/thirdparty/xxHash")
    target_precompile_headers(ge_xenosrecomp PRIVATE "${_ge_xr}/pch.h")
    target_compile_definitions(ge_xenosrecomp PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    target_compile_options(ge_xenosrecomp PRIVATE -w -fms-extensions)
    target_link_libraries(ge_xenosrecomp PUBLIC fmt::fmt)
    target_link_libraries(ge PRIVATE ge_xenosrecomp)
    # The HLSL side of XenosRecomp's shared definitions, prepended to every
    # translated shader: embedded so the game needs no loose file for it.
    file(READ "${_ge_xr}/shader_common.h" _ge_shader_common)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated_include/ge_shader_common.inc"
        CONTENT "// Generated from XenosRecomp/shader_common.h by CMakeLists.txt.\nR\"GESC(@_ge_shader_common@)GESC\"\n"
        @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ge_xr}/shader_common.h")
    add_custom_command(TARGET ge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_ge_dxc}/bin/x64/dxcompiler.dll" "${_ge_dxc}/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:ge>")
    # The Vulkan presenter hand-off (src/ge_native_vk_out.cpp) uses the SDK's Vulkan
    # headers: built on its own, with the SDK's include paths only (the project root on
    # the game's path holds VERSION, which <version> would find on Windows).
    add_library(ge_vk_out OBJECT src/ge_native_vk_out.cpp)
    target_compile_features(ge_vk_out PRIVATE cxx_std_23)
    target_link_libraries(ge_vk_out PRIVATE rex::runtime)  # the SDK's headers and definitions
    # renderdoc_app.h (included by the SDK's Vulkan headers): the installed SDK's
    # include/renderdoc, or the SDK source tree's thirdparty/renderdoc.
    # The game uses it too: a test pipe word captures one frame when RenderDoc is attached.
    if(rexglue_DIR AND EXISTS "${rexglue_DIR}/../../../include/renderdoc/renderdoc_app.h")
        target_include_directories(ge_vk_out SYSTEM PRIVATE "${rexglue_DIR}/../../../include/renderdoc")
        target_include_directories(ge SYSTEM PRIVATE "${rexglue_DIR}/../../../include/renderdoc")
    elseif(REXSDK_DIR AND EXISTS "${REXSDK_DIR}/thirdparty/renderdoc/renderdoc_app.h")
        target_include_directories(ge_vk_out SYSTEM PRIVATE "${REXSDK_DIR}/thirdparty/renderdoc")
        target_include_directories(ge SYSTEM PRIVATE "${REXSDK_DIR}/thirdparty/renderdoc")
    endif()
    target_link_libraries(ge PRIVATE ge_vk_out)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The same renderer on Linux: Plume's Vulkan backend only (with SDL windows,
    # so a fallback swap chain takes the game's SDL_Window), XenosRecomp, and
    # DXC's libdxcompiler.so (HLSL -> SPIR-V; no dxil needed), staged beside the
    # game. Frames go to the SDK's Vulkan presenter (ge_native_vk_out.cpp).
    include(cmake/RendererPatches.cmake)
    add_library(ge_plume STATIC "${GE_PLUME_DIR}/plume_vulkan.cpp")
    target_include_directories(ge_plume PUBLIC "${GE_PLUME_DIR}")
    set(_ge_plume_vk_includes
        "${GE_PLUME_DIR}/contrib/volk"
        "${GE_PLUME_DIR}/contrib/Vulkan-Headers/include"
        "${GE_PLUME_DIR}/contrib/VulkanMemoryAllocator/include")
    target_include_directories(ge_plume PRIVATE ${_ge_plume_vk_includes})
    set_source_files_properties(src/ge_native_gpu.cpp PROPERTIES INCLUDE_DIRECTORIES "${_ge_plume_vk_includes}")
    target_compile_definitions(ge_plume PUBLIC PLUME_SDL_VULKAN_ENABLED)
    target_compile_options(ge_plume PRIVATE -w)
    target_link_libraries(ge_plume PUBLIC SDL3::SDL3 ${CMAKE_DL_LIBS})
    target_link_libraries(ge PRIVATE ge_plume)

    set(_ge_xr "${GE_XENOSRECOMP_DIR}/XenosRecomp")
    set(_ge_dxc "${GE_XENOSRECOMP_DIR}/thirdparty/dxc-bin")
    add_library(ge_xenosrecomp STATIC "${_ge_xr}/shader_recompiler.cpp")
    target_include_directories(ge_xenosrecomp PUBLIC
        "${_ge_xr}"
        "${_ge_dxc}/inc"
        "${GE_XENOSRECOMP_DIR}/thirdparty/smol-v/source"
        "${GE_XENOSRECOMP_DIR}/thirdparty/zstd/lib"
        "${GE_XENOSRECOMP_DIR}/thirdparty/xxHash")
    target_precompile_headers(ge_xenosrecomp PRIVATE "${_ge_xr}/pch.h")
    target_compile_options(ge_xenosrecomp PRIVATE -w -fms-extensions)
    target_link_libraries(ge_xenosrecomp PUBLIC fmt::fmt)
    target_link_libraries(ge PRIVATE ge_xenosrecomp)
    # DXC's WinAdapter.h declares its COM interfaces with __declspec(uuid(...)).
    set_property(SOURCE src/ge_native_shaders.cpp APPEND PROPERTY COMPILE_OPTIONS -fms-extensions)
    file(READ "${_ge_xr}/shader_common.h" _ge_shader_common)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated_include/ge_shader_common.inc"
        CONTENT "// Generated from XenosRecomp/shader_common.h by CMakeLists.txt.\nR\"GESC(@_ge_shader_common@)GESC\"\n"
        @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ge_xr}/shader_common.h")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        set(_ge_dxc_so "${_ge_dxc}/lib/arm64/libdxcompiler.so")
    else()
        set(_ge_dxc_so "${_ge_dxc}/lib/x64/libdxcompiler.so")
    endif()
    add_custom_command(TARGET ge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_ge_dxc_so}" "$<TARGET_FILE_DIR:ge>")

    add_library(ge_vk_out OBJECT src/ge_native_vk_out.cpp)
    target_compile_features(ge_vk_out PRIVATE cxx_std_23)
    target_link_libraries(ge_vk_out PRIVATE rex::runtime)
    # renderdoc_app.h, which the SDK's Vulkan headers include.
    if(rexglue_DIR AND EXISTS "${rexglue_DIR}/../../../include/renderdoc/renderdoc_app.h")
        target_include_directories(ge_vk_out SYSTEM PRIVATE "${rexglue_DIR}/../../../include/renderdoc")
    elseif(REXSDK_DIR AND EXISTS "${REXSDK_DIR}/thirdparty/renderdoc/renderdoc_app.h")
        target_include_directories(ge_vk_out SYSTEM PRIVATE "${REXSDK_DIR}/thirdparty/renderdoc")
    endif()
    target_link_libraries(ge PRIVATE ge_vk_out)
endif()

# Pipeline recipes recorded playing the game (tools/export_pipeline_recipes.py): the
# native renderer builds them while a level loads, so first visits don't stutter.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/native_pipelines.txt")
    add_custom_command(TARGET ge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/native_pipelines.txt" "$<TARGET_FILE_DIR:ge>")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/native_pipelines.txt")
endif()

# Linux: the setup program GoldenEye 007.sh starts before the first run (the
# import of the player's package, with its window). It compiles two ImGui
# backends from the SDK's source tree, so it needs REXSDK_DIR as the presets set it.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND REXSDK_DIR)
    add_subdirectory(packaging/linux/setup)
endif()
