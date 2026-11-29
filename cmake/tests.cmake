# The deterministic tests of both systems, registered in cmake/test_registry.cmake. tools/build.ps1 -Test
# (Windows) and tools/build_linux.sh --test (Linux) configure them, build and run the suite and remove every test output.
set(MAICORD_TEST_TIMEOUT_SCALE 1 CACHE STRING "Multiplier applied to every per-test timeout (hosted CI runners)")
option(MAICORD_TEST_AUDIO_PLAYBACK "Include the native WASAPI Opus playback contract" OFF)
option(MAICORD_TEST_PREBUILT_CLIENT
    "Tests use the MaiCord.exe already in the build directory instead of building it" OFF)
option(MAICORD_TESTS_AFTER_CLIENT
    "Test compiles wait for the client's, so its link starts early (a run of every test with the client)" ON)
# tools/build.ps1 gives every test a private TEMP/TMP/LOCALAPPDATA in the profile directory test-profile, which it owns
# inside the build directory. The name does not change between runs, so a kept build directory does not configure again
# for a new profile.
if(MAICORD_BUILD_TESTS AND MAICORD_TEST_PROFILE_DIRECTORY)
    file(REAL_PATH "${MAICORD_TEST_PROFILE_DIRECTORY}" maicord_test_profile)
    cmake_path(GET maicord_test_profile PARENT_PATH maicord_test_profile_parent)
    cmake_path(GET maicord_test_profile FILENAME maicord_test_profile_name)
    if(NOT maicord_test_profile_parent STREQUAL CMAKE_BINARY_DIR OR NOT maicord_test_profile_name STREQUAL "test-profile"
       OR NOT EXISTS "${maicord_test_profile}/.maicord-test-profile")
        message(FATAL_ERROR "Tests require an owned profile inside the single Release build.")
    endif()
    file(READ "${maicord_test_profile}/.maicord-test-profile" maicord_test_profile_owner)
    file(TO_CMAKE_PATH "${maicord_test_profile_owner}" maicord_test_profile_owner)
    if(NOT maicord_test_profile_owner STREQUAL CMAKE_SOURCE_DIR)
        message(FATAL_ERROR "The test profile belongs to another source directory.")
    endif()
endif()
if(NOT MAICORD_BUILD_TESTS)
    file(REMOVE "${CMAKE_BINARY_DIR}/maicord-tests.txt" "${CMAKE_BINARY_DIR}/CTestTestfile.cmake")
    unset(MAICORD_TEST_PROFILE_DIRECTORY CACHE)
    return()
endif()

include(cmake/test_support.cmake)
get_property(maicord_production_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
enable_testing()
include(cmake/test_registry.cmake)
maicord_finish_test_bundles()

# The library twins without whole-program optimization, shared objects and test PCH libraries are temporary like the
# tests: the build scripts build the ones the selected tests need (maicord-tests.txt) and remove their outputs
# afterwards.
get_property(maicord_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
list(REMOVE_ITEM maicord_test_targets ${maicord_production_targets})
if(NOT MAICORD_LINUX)
    # The tests that read the bundled fonts next to their executable.
    foreach(maicord_font_reader IN ITEMS MaiCordUiProbe MaiCordMessageLinkUiProbe MaiCordComposerUiProbe
            MaiCordAccountLogoutUiProbe MaiCordScopedReadUiProbe MaiCordTextUnitTests)
        add_dependencies(${maicord_font_reader} maicord_runtime_assets)
    endforeach()
endif()
maicord_add_test_codegen_twins(maicord_test_targets)
maicord_share_test_objects(maicord_test_targets)
if(MAICORD_LINUX)
    # The tests link the twin of the application library: it uses its own PCHs.
    maicord_precompile_test_application_sources(maicord_test_targets maicord_app_client_test)
else()
    # The tests/ sources only drive the code under test (src/, still /O2), so they compile at -O1. Against /Od their
    # cases took 25-40% less CPU and their stack frames 26% less, for 56% more compile time; against /O2 their compile
    # takes 12% less. Their output is the same at both levels, apart from timing values. The sources below stay /O2:
    # their own loops are most of their tests' time. The reference driver of MaiCordNativeAppLineTests, the largest
    # share of the suite's CPU time, took 42% longer at -O1 (147 cases, 10.1 -> 14.4 CPU-s), the background theme
    # probe 56% and the frame damage probe 40%. The test code of the profile media fit test, the Arabic plan test, the
    # glyph topology probe and the GPU stream encoder test compares pixels or shaping plans in its own loops, and the
    # media fixture encodes its pictures in its own loops. The Opus conformance test's opus_compare took 41 s
    # unoptimized and 2 s optimized.
    set(maicord_optimized_test_sources
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/text/native_app_line_test.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/text/native_app_line_scripts.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/text/native_app_line_editing.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/text/app_line_reference.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/background_theme_probe.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/background_theme_pixels.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/background_effect_pixels.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/frame_damage_probe.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/text/scripts/arabic_plan_test.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/glyph_topology_probe.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/encode/stream_encoder_gpu_test.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/app/media/profile_media_fit.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/media_fixture.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/media_fixture_encoders.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/media/audio/opus_conformance.cpp")
    set(maicord_o1_test_sources)
    foreach(target IN LISTS maicord_test_targets)
        get_target_property(sources ${target} SOURCES)
        foreach(source IN LISTS sources)
            if(source MATCHES "^\\$<" OR NOT source MATCHES "\\.cpp$")
                continue()
            endif()
            set(path "${source}")
            cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
            if(path MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/tests/"
                    AND NOT path IN_LIST maicord_optimized_test_sources AND NOT path IN_LIST maicord_o1_test_sources)
                set_property(SOURCE "${path}" APPEND PROPERTY COMPILE_OPTIONS /clang:-O1)
                list(APPEND maicord_o1_test_sources "${path}")
            endif()
        endforeach()
    endforeach()
    # The test images and the shared objects share the application PCHs by compile settings (an O1 PCH for the tests/
    # sources).
    set(maicord_test_images)
    foreach(target IN LISTS maicord_test_targets)
        get_target_property(type ${target} TYPE)
        if(type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|OBJECT_LIBRARY)$")
            list(APPEND maicord_test_images ${target})
        endif()
    endforeach()
    maicord_precompile_test_application_sources(maicord_test_targets ${maicord_test_images})
endif()
# The compiles of the tests follow the client's, so its LTO link starts early and overlaps them. A client built
# elsewhere has nothing to wait for, and a run of selected tests (tools/build.ps1 -TestNames, -TestShard) does not build
# the client's objects for tests that do not link it.
if(MAICORD_TESTS_AFTER_CLIENT AND NOT MAICORD_TEST_PREBUILT_CLIENT)
    maicord_order_tests_after_client(${maicord_test_targets})
endif()
set_property(TARGET ${maicord_test_targets} PROPERTY EXCLUDE_FROM_ALL TRUE)

# Per-test environment: no Python bytecode in the source tree and private
# profile directories. Windows: for the selected tests (all by default), the
# TEMP, TMP and LOCALAPPDATA of a profile tools/build.ps1 owns. Linux: the data,
# state and cache directories (XDG_DATA_HOME, XDG_STATE_HOME, XDG_CACHE_HOME;
# the log lives under the state directory), and no Secret Service, so that
# nothing a test writes reaches the user's own files or keyring (a test that asks
# for the Secret Service, MAICORD_SECRET_SERVICE=auto, talks to the mock service
# of tools/test_dbus.sh).
get_property(maicord_registered_tests DIRECTORY PROPERTY TESTS)
maicord_write_test_manifest("${CMAKE_BINARY_DIR}/maicord-tests.txt" ${maicord_registered_tests})
set(maicord_test_profile_index 0)
foreach(maicord_registered_test IN LISTS maicord_registered_tests)
    set_property(TEST ${maicord_registered_test} APPEND PROPERTY
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    # A test with PASS_REGULAR_EXPRESSION passes whatever its status, so the stack budget of test_process_exit
    # (tests/support/test_output.hpp) also fails a test by its line.
    set_property(TEST ${maicord_registered_test} PROPERTY FAIL_REGULAR_EXPRESSION "FAIL main-thread stack over")
    get_test_property(${maicord_registered_test} ENVIRONMENT maicord_test_environment)
    if(MAICORD_LINUX)
        set(maicord_test_directory "${CMAKE_BINARY_DIR}/test-profile/${maicord_registered_test}")
        foreach(maicord_variable IN ITEMS "XDG_DATA_HOME=${maicord_test_directory}"
                "XDG_STATE_HOME=${maicord_test_directory}/state" "XDG_CACHE_HOME=${maicord_test_directory}/cache"
                MAICORD_SECRET_SERVICE=off)
            string(REGEX REPLACE "=.*" "=" maicord_variable_name "${maicord_variable}")
            if(NOT maicord_test_environment MATCHES "(^|;)${maicord_variable_name}")
                set_property(TEST ${maicord_registered_test} APPEND PROPERTY ENVIRONMENT "${maicord_variable}")
            endif()
        endforeach()
    elseif(MAICORD_TEST_PROFILE_DIRECTORY)
        # The directory of a test is its line in maicord-tests.txt. tools/build.ps1 creates the directories of the tests
        # it runs, so a run of a few tests does not create one for each registered test.
        math(EXPR maicord_test_profile_index "${maicord_test_profile_index} + 1")
        set(maicord_test_directory "${maicord_test_profile}/${maicord_test_profile_index}")
        file(TO_NATIVE_PATH "${maicord_test_directory}/Temp" maicord_test_temp)
        file(TO_NATIVE_PATH "${maicord_test_directory}/Local" maicord_test_local)
        set_property(TEST ${maicord_registered_test} APPEND PROPERTY
            ENVIRONMENT "TEMP=${maicord_test_temp}" "TMP=${maicord_test_temp}")
        if(NOT maicord_test_environment MATCHES "(^|;)LOCALAPPDATA=")
            set_property(TEST ${maicord_registered_test} APPEND PROPERTY
                ENVIRONMENT "LOCALAPPDATA=${maicord_test_local}")
        endif()
    endif()
    # Every test finishes within 20 s; slower hosted runners scale each limit.
    get_test_property(${maicord_registered_test} TIMEOUT maicord_test_timeout)
    if(NOT maicord_test_timeout OR maicord_test_timeout GREATER 20)
        set_property(TEST ${maicord_registered_test} PROPERTY TIMEOUT 20)
        set(maicord_test_timeout 20)
    endif()
    if(MAICORD_TEST_TIMEOUT_SCALE GREATER 1 AND maicord_test_timeout MATCHES "^[0-9]+$")
        math(EXPR maicord_test_timeout "${maicord_test_timeout} * ${MAICORD_TEST_TIMEOUT_SCALE}")
        set_property(TEST ${maicord_registered_test} PROPERTY TIMEOUT ${maicord_test_timeout})
    endif()
endforeach()

# Longest-first start order of the Windows suite (CTest COST, descending), from
# durations measured under the full 16-job suite. The GPU-locked probe chains
# (COST 60) start immediately and overlap the CPU-bound tests ranked below them
# (COST 59.xx). These independent window/readback probes also need an early
# start: resize paints 16 native WM_SIZE steps; surface motion reads back
# multiple alpha frames. Neither belongs to the serialized native_gpu chains.
if(MAICORD_LINUX)
    return()
endif()
set_tests_properties(maicord_resize_stress_probe maicord_surface_motion_ui_probe
    PROPERTIES COST 61)
# Every other test that took 0.6 s or more, longest first; a long test that
# starts late forms the suite's tail.
set(maicord_test_rank 99)
foreach(maicord_long_test
    maicord_stream_encoder_gpu_h264 maicord_stream_encoder_gpu_h265 maicord_stream_encoder_gpu_av1
    maicord_go_live_loopback
    maicord_plugin_dev maicord_core maicord_native_arabic_run
    maicord_native_arabic_plan maicord_resize_text_ui_probe maicord_network_loop
    maicord_voice_setup maicord_media_memory_probe maicord_native_matrix_decorations
    maicord_browser_handoff_exchange maicord_unified_picker_ui_probe maicord_store_ui_probe
    maicord_remote_auth_cancellation maicord_guild_channel_uniqueness maicord_build_output_guard
    maicord_glyph_easing maicord_native_simulated_styles maicord_native_mixed_emoji
    maicord_glyph_stage_control_2 maicord_glyph_stage
    maicord_native_directional_semantic_ranges maicord_forum_post_ui_probe maicord_glyph_color
    maicord_plugin_binding maicord_glyph_stage_control_1 maicord_native_directional_editor_cuts
    maicord_update_client maicord_pane_glyph_stress_ui_probe)
    if(maicord_long_test IN_LIST maicord_registered_tests)
        set_property(TEST ${maicord_long_test} PROPERTY COST 59.${maicord_test_rank})
    endif()
    math(EXPR maicord_test_rank "${maicord_test_rank} - 1")
endforeach()
# Keep the complete serialized GPU chain ahead of the CPU matrices,
# including reference tests and newly registered probes. Independent display
# and GPU probes follow the ranked CPU jobs but precede the short
# font/process tests; their device/window setup must not form the final tail.
foreach(maicord_registered_test IN LISTS maicord_registered_tests)
    get_property(maicord_test_locks TEST ${maicord_registered_test} PROPERTY RESOURCE_LOCK)
    if(maicord_test_locks MATCHES "(^|;)native_gpu(_[bc])?(;|$)")
        set_property(TEST ${maicord_registered_test} PROPERTY COST 60)
    else()
        get_property(maicord_test_labels TEST ${maicord_registered_test} PROPERTY LABELS)
        if("display" IN_LIST maicord_test_labels OR "gpu" IN_LIST maicord_test_labels)
            get_property(maicord_test_cost TEST ${maicord_registered_test} PROPERTY COST)
            if(NOT maicord_test_cost OR maicord_test_cost LESS 58)
                set_property(TEST ${maicord_registered_test} PROPERTY COST 58)
            endif()
        endif()
    endif()
endforeach()
# The pacing probe holds every GPU chain (nothing else of them draws while it measures a window's frame pacing): it
# starts first, so that it neither waits for the chains to drain, which makes it the tail of the suite, nor holds them
# up for more than its own 0.5 s.
set_property(TEST maicord_post_resize_pacing_probe PROPERTY COST 62)
