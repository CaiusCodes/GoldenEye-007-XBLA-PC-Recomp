# GoldenEye 007 XBLA PC Recomp - setup on Linux ("GoldenEye 007 Setup"): built
# beside the game. See setup.h. The package reader is the Windows launcher's
# (packaging/launcher/stfs.cpp).

# packaging/ge.toml goes in as text, as the Windows launcher carries it as a
# resource; packaging/player-names.txt is already ge_player_names.h.
set(_ge_packaging "${CMAKE_SOURCE_DIR}/packaging")
file(READ "${_ge_packaging}/ge.toml" _ge_default_config)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ge_packaging}/ge.toml")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/generated_include/ge_default_config.h"
    CONTENT "// Generated from packaging/ge.toml by packaging/linux/setup/CMakeLists.txt.\nstatic const char kDefaultConfig[] = R\"GETOML(@_ge_default_config@)GETOML\";\n"
    @ONLY)

add_executable(ge_setup
    main.cpp
    core.cpp
    "${_ge_packaging}/launcher/stfs.cpp")
set_target_properties(ge_setup PROPERTIES
    OUTPUT_NAME "GoldenEye 007 Setup"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_compile_definitions(ge_setup PRIVATE "GE_VERSION=\"${GE_VERSION}\"")
target_include_directories(ge_setup PRIVATE
    "${_ge_packaging}/launcher"
    "${CMAKE_BINARY_DIR}/generated_include")
