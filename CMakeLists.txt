cmake_minimum_required(VERSION 3.16)
project(a10cuba_port LANGUAGES C)

find_package(SDL3 REQUIRED CONFIG)
add_library(a10-indexed-surface STATIC src/indexed_surface.c)
target_compile_features(a10-indexed-surface PRIVATE c_std_11)
target_compile_options(a10-indexed-surface PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(a10-indexed-surface PUBLIC SDL3::SDL3)
target_include_directories(a10-indexed-surface PUBLIC src)

add_executable(a10-bitmap-viewer src/bitmap_viewer.c)
target_compile_features(a10-bitmap-viewer PRIVATE c_std_11)
target_compile_options(a10-bitmap-viewer PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(a10-bitmap-viewer PRIVATE a10-indexed-surface)

add_library(a10-db-mesh STATIC src/db_mesh.c)
target_compile_features(a10-db-mesh PRIVATE c_std_11)
target_compile_options(a10-db-mesh PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(a10-db-mesh PUBLIC src)
target_link_libraries(a10-db-mesh PUBLIC m)

add_library(a10-mission-plan STATIC src/mission_plan.c src/live_plan.c)
target_compile_features(a10-mission-plan PRIVATE c_std_11)
target_compile_options(a10-mission-plan PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(a10-mission-plan PUBLIC a10-db-mesh)

# The font of the port's own screens, inside the program.
find_path(STB_INCLUDE_DIR stb_truetype.h PATH_SUFFIXES stb REQUIRED)
file(GLOB FONT_FILES "${CMAKE_SOURCE_DIR}/share/fonts/*.ttf")
set_source_files_properties(src/font.c PROPERTIES OBJECT_DEPENDS "${FONT_FILES}")
add_library(a10-font STATIC src/font.c)
target_compile_options(a10-font PRIVATE -Wall -Wextra)
target_compile_definitions(a10-font PRIVATE A10_FONT_DIR="${CMAKE_SOURCE_DIR}/share/fonts")
target_include_directories(a10-font PUBLIC src)
target_include_directories(a10-font SYSTEM PUBLIC "${STB_INCLUDE_DIR}")
target_link_libraries(a10-font PUBLIC m)

add_executable(a10-mission-planner src/planner_main.c src/mission_planner.c src/app_hooks.c
    src/text.c)
target_compile_features(a10-mission-planner PRIVATE c_std_11)
target_compile_options(a10-mission-planner PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(a10-mission-planner PRIVATE a10-mission-plan a10-font SDL3::SDL3)

add_library(a10-model-gl STATIC src/model_gl.c src/scene_gl.c src/hud_gl.c src/tv_gl.c src/cockpit_gl.c
    src/cockpit_ink.c)
target_compile_features(a10-model-gl PRIVATE c_std_11)
target_compile_options(a10-model-gl PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(a10-model-gl PUBLIC SDL3::SDL3 a10-db-mesh)

add_executable(a10-model-viewer src/model_viewer.c)
target_compile_features(a10-model-viewer PRIVATE c_std_11)
target_compile_options(a10-model-viewer PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(a10-model-viewer PRIVATE a10-model-gl)

add_executable(a10-sdl-host src/sdl_host.c src/app.c src/arenas.c src/app_hooks.c src/flight.c
    src/briefing.c src/game_files.c src/loadout.c src/menu.c src/mission_planner.c src/replays.c
    src/settings.c src/start_menu.c
    src/text.c src/ui_layout.c src/ui_screens.c src/user_dirs.c src/vr_wear.c)
target_compile_features(a10-sdl-host PRIVATE c_std_11)
target_compile_options(a10-sdl-host PRIVATE -Wall -Wextra)
target_link_libraries(a10-sdl-host PRIVATE a10-model-gl a10-mission-plan a10-font)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(XR QUIET IMPORTED_TARGET openxr gl egl)
endif()
find_package(X11 QUIET)
if(NOT X11_FOUND)
    set(XR_FOUND OFF)
endif()
option(A10_OPENXR "Enable the OpenXR headset and simulated views" ${XR_FOUND})
if(A10_OPENXR)
    if(NOT XR_FOUND)
        message(FATAL_ERROR "OpenXR needs X11 and pkg-config packages openxr, gl and egl")
    endif()
    target_sources(a10-sdl-host PRIVATE src/vr.c)
    target_compile_definitions(a10-sdl-host PRIVATE A10_OPENXR)
    target_link_libraries(a10-sdl-host PRIVATE PkgConfig::XR X11::X11 m ${CMAKE_DL_LIBS})
endif()

# SteamVR's proximity sensor, for the headset's "auto" setting.
if(PkgConfig_FOUND)
    pkg_check_modules(OPENVR QUIET IMPORTED_TARGET openvr)
endif()
option(A10_OPENVR "Ask SteamVR whether the headset is worn" ${OPENVR_FOUND})
if(A10_OPENXR AND A10_OPENVR)
    if(NOT OPENVR_FOUND)
        message(FATAL_ERROR "A10_OPENVR needs the pkg-config package openvr")
    endif()
    target_compile_definitions(a10-sdl-host PRIVATE A10_OPENVR)
    target_include_directories(a10-sdl-host SYSTEM PRIVATE ${OPENVR_INCLUDE_DIRS}/..)
    target_link_libraries(a10-sdl-host PRIVATE PkgConfig::OPENVR)
endif()

# Portable PE32 import/export resolution, also linked into the freestanding
# i386 runner by scripts/build-native-pe32.sh (no SDL or libc dependency).
add_library(a10-pe32-link STATIC src/pe32_link.c src/pe32_win32.c src/pe32_heap.c src/pe32_io.c src/pe32_proc.c src/pe32_text.c src/pe32_res.c src/pe32_misc.c src/pe32_winmm.c src/pe32_sys.c src/pe32_stubs.c src/pe32_user.c src/pe32_wnd.c src/pe32_ddraw.c src/pe32_dsound.c src/pe32_theater.c src/pe32_arena.c)
target_compile_features(a10-pe32-link PRIVATE c_std_11)
target_compile_options(a10-pe32-link PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(a10-pe32-link PUBLIC src)

include(CTest)
if(BUILD_TESTING)
    add_executable(test-mission-plan tests/test_mission_plan.c)
    target_link_libraries(test-mission-plan PRIVATE a10-mission-plan)
    add_test(NAME mission-plan COMMAND test-mission-plan)
    add_executable(test-pe32-link tests/test_pe32_link.c)
    target_link_libraries(test-pe32-link PRIVATE a10-pe32-link)
    add_test(NAME pe32-link COMMAND test-pe32-link)
    add_executable(test-pe32-proc tests/test_pe32_proc.c)
    target_link_libraries(test-pe32-proc PRIVATE a10-pe32-link)
    add_test(NAME pe32-proc COMMAND test-pe32-proc)
    add_executable(test-pe32-text tests/test_pe32_text.c)
    target_link_libraries(test-pe32-text PRIVATE a10-pe32-link)
    add_test(NAME pe32-text COMMAND test-pe32-text)
    add_executable(test-pe32-res tests/test_pe32_res.c)
    target_link_libraries(test-pe32-res PRIVATE a10-pe32-link)
    add_test(NAME pe32-res COMMAND test-pe32-res)
    add_executable(test-pe32-user tests/test_pe32_user.c)
    target_link_libraries(test-pe32-user PRIVATE a10-pe32-link)
    add_test(NAME pe32-user COMMAND test-pe32-user)
    add_executable(test-pe32-theater tests/test_pe32_theater.c)
    target_link_libraries(test-pe32-theater PRIVATE a10-pe32-link)
    add_test(NAME pe32-theater COMMAND test-pe32-theater)
    add_executable(test-pe32-arena tests/test_pe32_arena.c)
    target_link_libraries(test-pe32-arena PRIVATE a10-pe32-link)
    add_test(NAME pe32-arena COMMAND test-pe32-arena)
    add_executable(test-pe32-misc tests/test_pe32_misc.c)
    target_link_libraries(test-pe32-misc PRIVATE a10-pe32-link)
    add_test(NAME pe32-misc COMMAND test-pe32-misc)
    add_executable(test-pe32-winmm tests/test_pe32_winmm.c)
    target_link_libraries(test-pe32-winmm PRIVATE a10-pe32-link)
    add_test(NAME pe32-winmm COMMAND test-pe32-winmm)
    add_executable(test-pe32-sys tests/test_pe32_sys.c)
    target_link_libraries(test-pe32-sys PRIVATE a10-pe32-link)
    add_test(NAME pe32-sys COMMAND test-pe32-sys)
    add_test(NAME pe32-dsound
        COMMAND ${CMAKE_SOURCE_DIR}/tests/run_dsound_test.sh ${CMAKE_BINARY_DIR}/test-pe32-dsound)
    set_tests_properties(pe32-dsound PROPERTIES SKIP_RETURN_CODE 77)
    if(A10_OPENXR)
        add_executable(test-vr tests/test_vr.c)
        target_include_directories(test-vr PRIVATE src)
        target_link_libraries(test-vr PRIVATE PkgConfig::XR m)
        add_test(NAME vr COMMAND test-vr)
    endif()
    add_executable(test-scene-motion tests/test_scene_motion.c)
    target_include_directories(test-scene-motion PRIVATE src)
    target_link_libraries(test-scene-motion PRIVATE m)
    add_test(NAME scene-motion COMMAND test-scene-motion)
    add_executable(test-stereo tests/test_stereo.c)
    target_include_directories(test-stereo PRIVATE src)
    add_test(NAME stereo COMMAND test-stereo)
    add_executable(test-screen-tiers tests/test_screen_tiers.c)
    target_include_directories(test-screen-tiers PRIVATE src)
    add_test(NAME screen-tiers COMMAND test-screen-tiers)
    add_executable(test-cockpit-ink tests/test_cockpit_ink.c)
    target_include_directories(test-cockpit-ink PRIVATE src)
    target_link_libraries(test-cockpit-ink PRIVATE a10-model-gl)
    add_test(NAME cockpit-ink COMMAND test-cockpit-ink)
    add_executable(test-ui-layout tests/test_ui_layout.c src/ui_layout.c)
    target_include_directories(test-ui-layout PRIVATE src)
    add_test(NAME ui-layout COMMAND test-ui-layout)
    add_executable(test-gamepad-map tests/test_gamepad_map.c)
    target_include_directories(test-gamepad-map PRIVATE src)
    add_test(NAME gamepad-map COMMAND test-gamepad-map)
    add_executable(test-briefing tests/test_briefing.c src/briefing.c)
    target_include_directories(test-briefing PRIVATE src)
    add_test(NAME briefing COMMAND test-briefing)
    add_executable(test-menu tests/test_menu.c src/menu.c src/settings.c)
    target_link_libraries(test-menu PRIVATE a10-font)
    add_test(NAME menu COMMAND test-menu)
    add_executable(test-indexed-surface tests/test_indexed_surface.c)
    target_compile_features(test-indexed-surface PRIVATE c_std_11)
    target_compile_options(test-indexed-surface PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(test-indexed-surface PRIVATE a10-indexed-surface)
    add_test(NAME indexed-surface COMMAND test-indexed-surface)
    set_tests_properties(indexed-surface PROPERTIES
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME bitmap-render
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_bitmap_render.py"
                "$<TARGET_FILE:a10-bitmap-viewer>")
    add_test(NAME flight-gl
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_flight_gl.py"
                "$<TARGET_FILE:a10-sdl-host>")
    add_test(NAME scene-gl
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_scene_gl.py"
                "$<TARGET_FILE:a10-sdl-host>")
    set_tests_properties(flight-gl scene-gl PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME mission-planner
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_mission_planner.py"
        "$<TARGET_FILE:a10-mission-planner>")
    add_test(NAME start-menu
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_start_menu.py"
        "$<TARGET_FILE:a10-sdl-host>")
    add_test(NAME live-map
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_live_map.py"
        "$<TARGET_FILE:a10-sdl-host>")
    add_test(NAME replays
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_replays.py"
        "$<TARGET_FILE:a10-sdl-host>")
    add_test(NAME savestate
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_savestate.py"
        "$<TARGET_FILE:a10-sdl-host>")
    add_test(NAME model-viewer
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_model_viewer.py"
                "$<TARGET_FILE:a10-model-viewer>")
    add_executable(test-db-mesh tests/test_db_mesh.c)
    target_compile_features(test-db-mesh PRIVATE c_std_11)
    target_compile_options(test-db-mesh PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(test-db-mesh PRIVATE a10-db-mesh)
    add_test(NAME db-mesh COMMAND test-db-mesh)
endif()
