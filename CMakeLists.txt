cmake_minimum_required(VERSION 3.16)
project(f1gp C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Keep assert on in every configuration: the tests are built from it.
foreach(config RELEASE RELWITHDEBINFO MINSIZEREL)
    string(REPLACE "/DNDEBUG" "" CMAKE_C_FLAGS_${config} "${CMAKE_C_FLAGS_${config}}")
    string(REPLACE "-DNDEBUG" "" CMAKE_C_FLAGS_${config} "${CMAKE_C_FLAGS_${config}}")
endforeach()

# Link the C runtime statically, so f1gp.exe runs without the Visual C++
# redistributable.
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The game looks for data beside f1gp.exe or one directory above it, so
# put the programs straight in the build directory, not in build/Release.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}>")

# Everything but the Windows host, shared by the game and the tests.
file(GLOB_RECURSE F1GP_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.c)
set(F1GP_HOST
    ${CMAKE_SOURCE_DIR}/src/windows.c
    ${CMAKE_SOURCE_DIR}/src/wave.c
    ${CMAKE_SOURCE_DIR}/src/file_window.c
    ${CMAKE_SOURCE_DIR}/src/window_checks.c)
list(REMOVE_ITEM F1GP_SOURCES ${F1GP_HOST})

add_library(f1gp_game STATIC ${F1GP_SOURCES})
target_include_directories(f1gp_game PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/race
    ${CMAKE_SOURCE_DIR}/src/frontend
    ${CMAKE_SOURCE_DIR}/src/circuits)

if(MSVC)
    target_compile_options(f1gp_game PUBLIC /W4)
    target_compile_definitions(f1gp_game PUBLIC _CRT_SECURE_NO_WARNINGS)
endif()

add_executable(f1gp WIN32 ${F1GP_HOST})
target_link_libraries(f1gp PRIVATE f1gp_game user32 gdi32 comdlg32 winmm)

# The tests need the game files in data, so they only run locally:
#   cmake -S . -B build -DF1GP_TESTS=ON
#   cmake --build build --config Release
#   ctest --test-dir build -C Release
option(F1GP_TESTS "Build the tests" OFF)
if(F1GP_TESTS)
    enable_testing()
    add_test(NAME window COMMAND f1gp --test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(test_launcher tests/reference/launcher.c tests/reference/test_launcher.c)
    target_link_libraries(test_launcher PRIVATE f1gp_game)
    add_test(NAME launcher COMMAND test_launcher WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    foreach(name frontend celebration menu season_file setup files cockpit drive game_file
                 championship car_file view cars sound scenery field standings replay)
        add_executable(test_${name} tests/test_${name}.c)
        target_link_libraries(test_${name} PRIVATE f1gp_game)
        set_target_properties(test_${name} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/tests>")
        add_test(NAME ${name} COMMAND test_${name} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endforeach()
    set_target_properties(test_launcher PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/tests>")
    file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/tests)
endif()
