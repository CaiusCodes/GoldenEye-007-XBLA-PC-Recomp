# GoldenEye 007 XBLA PC Recomp - setup on Linux ("GoldenEye 007 Setup"): built
# beside the game, started by packaging/linux/GoldenEye 007.sh. See setup.h.
#
# SDL3 and Dear ImGui are the SDK's own. The two ImGui backends the window
# needs (SDL3 input, SDL's GPU API) are not part of any SDK target and are
# compiled here from the SDK's source tree. The package reader is the Windows
# launcher's (packaging/launcher/stfs.cpp).

# packaging/ge.toml goes in as text, as the Windows launcher carries it as a
# resource; packaging/player-names.txt is already ge_player_names.h.
set(_ge_packaging "${CMAKE_SOURCE_DIR}/packaging")
file(READ "${_ge_packaging}/ge.toml" _ge_default_config)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ge_packaging}/ge.toml")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/generated_include/ge_default_config.h"
    CONTENT "// Generated from packaging/ge.toml by packaging/linux/setup/CMakeLists.txt.\nstatic const char kDefaultConfig[] = R\"GETOML(@_ge_default_config@)GETOML\";\n"
    @ONLY)

set(_ge_imgui_backends "${REXSDK_DIR}/thirdparty/imgui/backends")
set(_ge_imgui_sources
    "${_ge_imgui_backends}/imgui_impl_sdl3.cpp"
    "${_ge_imgui_backends}/imgui_impl_sdlgpu3.cpp")
set_source_files_properties(${_ge_imgui_sources} PROPERTIES COMPILE_OPTIONS "-w")

add_executable(ge_setup
    main.cpp
    core.cpp
    window.cpp
    "${_ge_packaging}/launcher/stfs.cpp"
    ${_ge_imgui_sources})
set_target_properties(ge_setup PROPERTIES
    OUTPUT_NAME "GoldenEye 007 Setup"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_compile_definitions(ge_setup PRIVATE "GE_VERSION=\"${GE_VERSION}\"")
target_include_directories(ge_setup PRIVATE
    "${_ge_packaging}/launcher"
    "${_ge_imgui_backends}"
    "${CMAKE_BINARY_DIR}/generated_include")
target_link_libraries(ge_setup PRIVATE imgui::imgui SDL3::SDL3)
