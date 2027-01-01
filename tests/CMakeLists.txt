# Tests for the parts of the port that run without the game or its files.
# A project of its own, so the game's build stays as it is:
#   cmake -S tests -B out/tests -G Ninja -DCMAKE_CXX_COMPILER=clang++
#   cmake --build out/tests
#   ctest --test-dir out/tests --output-on-failure
# -DGE_TEST_ASAN=ON adds the address sanitizer (on Windows its DLL,
# clang_rt.asan_dynamic-x86_64.dll, must be on PATH).
cmake_minimum_required(VERSION 3.20)
project(ge_tests CXX)
enable_testing()

option(GE_TEST_ASAN "Build the tests with the address sanitizer" OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
if(GE_TEST_ASAN)
  add_compile_options(-fsanitize=address)
  add_link_options(-fsanitize=address)
endif()

include_directories(../rexglue-sdk/include)

function(ge_test name)
  add_executable(${name} ${name}.cpp ${ARGN})
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 120)
endfunction()

ge_test(pack_test ../src/ge_coop_pack.cpp) # co-op messages: written and read back, and garbage
ge_test(lan_packets_test)  # which packets on the System Link port are the game's
ge_test(config_line_test)  # settings lines, with and without a comment
ge_test(shader_file_test)  # damaged files in the shader cache
ge_test(music_player_test ../src/ge_music_player.cpp)  # custom music: names, WAV, loops, loudness

if(WIN32)  # the launcher's sources
  add_compile_definitions(NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
  ge_test(stfs_test ../packaging/launcher/stfs.cpp)  # reading the player's package
  ge_test(update_test)                               # the update check's answers
  target_link_libraries(update_test PRIVATE user32 gdi32 gdiplus shell32 ole32 oleaut32 uuid bcrypt winhttp)
endif()
