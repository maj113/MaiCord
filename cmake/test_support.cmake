# Helpers for the temporary test configuration (cmake/tests.cmake), shared by both systems.

# The Windows import libraries the registry names in LIBS. The Linux build drops them: a test or bundle that runs on
# both systems lists them with the libraries the two share.
set(maicord_windows_import_libraries advapi32 bcrypt crypt32 d3d11 dcomp dwmapi dxgi dxguid gdi32 kernel32 ntdll ole32
    oleaut32 psapi runtimeobject shell32 user32 ws2_32 maicord_sspicli)

# maicord_test_select(<variable> <word>...): the words of a registry call that apply to this system. ONLY WINDOWS or
# ONLY LINUX registers the whole call on that system alone (<variable> is then unset on the other). After WINDOWS or
# LINUX the words belong to that system until the next WINDOWS, LINUX or BOTH; on Linux the Windows import libraries
# are dropped.
function(maicord_test_select variable)
    if(MAICORD_LINUX)
        set(system LINUX)
    else()
        set(system WINDOWS)
    endif()
    set(words)
    set(keep TRUE)
    set(only FALSE)
    foreach(word IN LISTS ARGN)
        if(only)
            if(NOT word STREQUAL system)
                unset(${variable} PARENT_SCOPE)
                return()
            endif()
            set(only FALSE)
        elseif(word STREQUAL "ONLY")
            set(only TRUE)
        elseif(word MATCHES "^(WINDOWS|LINUX|BOTH)$")
            set(keep FALSE)
            if(word STREQUAL system OR word STREQUAL "BOTH")
                set(keep TRUE)
            endif()
        elseif(keep)
            list(APPEND words "${word}")
        endif()
    endforeach()
    if(MAICORD_LINUX)
        list(REMOVE_ITEM words ${maicord_windows_import_libraries})
    endif()
    set(${variable} "${words}" PARENT_SCOPE)
endfunction()

# maicord_test_start(<variable>): the maicord_program arguments in <variable> with the process entry moved to
# maicord_test_start (tests/support/test_start.cpp), which fills the main thread's stack for the stack budget of
# test_process_exit and then runs the ENTRY the arguments named, under the name maicord_test_main. A SHARED fixture
# keeps its arguments. The entry reads no setting of a test, so one object serves every test executable.
function(maicord_test_start variable)
    set(program ${${variable}})
    list(FIND program ENTRY index)
    if(index LESS 0 OR "SHARED" IN_LIST program)
        return()
    endif()
    math(EXPR index "${index} + 1")
    list(GET program ${index} entry)
    list(REMOVE_AT program ${index})
    list(INSERT program ${index} maicord_test_start)
    if(MAICORD_LINUX)
        set(alias "LINKER:--defsym=maicord_test_main=${entry}")
    else()
        set(alias "/ALTERNATENAME:maicord_test_main=${entry}")
    endif()
    if(NOT TARGET maicord_test_start_object)
        add_library(maicord_test_start_object OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/test_start.cpp")
        target_link_libraries(maicord_test_start_object PRIVATE maicord_compile_contract)
        set_target_properties(maicord_test_start_object PROPERTIES CXX_EXTENSIONS OFF)
    endif()
    list(APPEND program SOURCES "$<TARGET_OBJECTS:maicord_test_start_object>" LINK_OPTIONS "${alias}")
    set(${variable} ${program} PARENT_SCOPE)
endfunction()

# maicord_test(<target> [ONLY WINDOWS|LINUX] <maicord_program arguments>... [WINDOWS|LINUX|BOTH <argument>...]...
#              [BUNDLE <bundle>] [USES_CLIENT <target>...] [<test properties>] [TEST <name> [<argument>...]]...)
# A test executable or fixture (see maicord_program) and the CTest cases that run it, on both systems unless ONLY names
# one; WINDOWS and LINUX mark the program arguments of one system (maicord_test_select). USES_CLIENT, the test
# properties and the TEST rows come last; they are passed to maicord_test_uses_client() and maicord_add_tests(). BUNDLE
# links the sources into the shared executable <bundle> instead (declared with maicord_test_bundle, which also lists
# its libraries); <target> then only names the test.
function(maicord_test target)
    list(FIND ARGN TEST first)
    foreach(keyword IN ITEMS TIMEOUT COST LABELS RESOURCE_LOCK ENVIRONMENT ENVIRONMENT_MODIFICATION WORKING_DIRECTORY
            PASS_REGULAR_EXPRESSION SKIP_RETURN_CODE)
        list(FIND ARGN ${keyword} index)
        if(index GREATER_EQUAL 0 AND (first LESS 0 OR index LESS first))
            set(first ${index})
        endif()
    endforeach()
    set(tests)
    if(first GREATER_EQUAL 0)
        list(SUBLIST ARGN ${first} -1 tests)
        list(SUBLIST ARGN 0 ${first} ARGN)
    endif()
    maicord_test_select(words ${ARGN})
    if(NOT DEFINED words)
        set_property(GLOBAL PROPERTY MAICORD_TEST_OTHER_SYSTEM_${target} TRUE)
        return()
    endif()
    set(program)
    set(client)
    set(bundle)
    set(part program)
    set(bundle_name FALSE)
    foreach(word IN LISTS words)
        if(bundle_name)
            set(bundle "${word}")
            set(bundle_name FALSE)
        elseif(part STREQUAL "program" AND word STREQUAL "USES_CLIENT")
            set(part client)
        elseif(part STREQUAL "program" AND word STREQUAL "BUNDLE")
            set(bundle_name TRUE)
        else()
            list(APPEND ${part} "${word}")
        endif()
    endforeach()
    if(bundle)
        maicord_test_bundle_member(${bundle} ${target} ${program})
    else()
        maicord_test_start(program)
        if(MAICORD_LINUX)
            # The shared tests make a few Win32 file and console calls (tests/support/win32_test_compat.hpp) and #embed
            # their fixtures.
            maicord_program(${target} ${program}
                OPTIONS -include "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/win32_test_compat.hpp" -Wno-c23-extensions)
        else()
            maicord_program(${target} ${program})
        endif()
    endif()
    if(client)
        maicord_test_uses_client(${target} ${client})
    endif()
    if(tests)
        maicord_add_tests(${target} ${tests})
    endif()
endfunction()

# maicord_add_tests(<target> [ONLY WINDOWS|LINUX] [TIMEOUT <seconds>] [COST <n>] [LABELS <label>...]
#                   [RESOURCE_LOCK <lock>...] [ENVIRONMENT <VAR=value>...] [ENVIRONMENT_MODIFICATION <VAR=op:value>...]
#                   [WORKING_DIRECTORY <dir>] [PASS_REGULAR_EXPRESSION <regex>] [SKIP_RETURN_CODE <status>]
#                   TEST <name> [<argument>...] [TEST ...]...)
# One CTest case per TEST row, running <target> with the row's arguments and
# the shared properties. The test manifest (maicord_write_test_manifest) records
# <target> for each case. Rows of a target registered on the other system only
# (maicord_test ONLY), or marked ONLY for the other system, register nothing.
function(maicord_add_tests target)
    get_property(other GLOBAL PROPERTY MAICORD_TEST_OTHER_SYSTEM_${target})
    if(other)
        return()
    endif()
    if(ARGV1 STREQUAL "ONLY")
        maicord_test_select(selected ONLY ${ARGV2})
        if(NOT DEFINED selected)
            return()
        endif()
        list(REMOVE_AT ARGN 0 1)
    endif()
    list(FIND ARGN TEST first)
    if(first LESS 0)
        message(FATAL_ERROR "maicord_add_tests(${target}) has no TEST row")
    endif()
    list(SUBLIST ARGN 0 ${first} options)
    list(SUBLIST ARGN ${first} -1 rows)
    cmake_parse_arguments(ARG "" "TIMEOUT;COST;WORKING_DIRECTORY;PASS_REGULAR_EXPRESSION;SKIP_RETURN_CODE"
        "LABELS;RESOURCE_LOCK;ENVIRONMENT;ENVIRONMENT_MODIFICATION" ${options})
    get_property(bundle GLOBAL PROPERTY MAICORD_BUNDLE_OF_${target})
    if(bundle)
        get_property(entry GLOBAL PROPERTY MAICORD_BUNDLE_ENTRY_${target})
        list(APPEND ARG_ENVIRONMENT MAICORD_TEST_ENTRY=${entry})
        set(target ${bundle})
    endif()
    set(name "")
    foreach(word IN LISTS rows ITEMS TEST)
        if(word STREQUAL "TEST")
            if(NOT name STREQUAL "")
                add_test(NAME ${name} COMMAND ${target} ${arguments})
                set_property(GLOBAL PROPERTY MAICORD_TEST_TARGET_${name} ${target})
                foreach(property IN ITEMS TIMEOUT COST WORKING_DIRECTORY PASS_REGULAR_EXPRESSION SKIP_RETURN_CODE
                        LABELS RESOURCE_LOCK ENVIRONMENT ENVIRONMENT_MODIFICATION)
                    if(DEFINED ARG_${property})
                        set_property(TEST ${name} PROPERTY ${property} ${ARG_${property}})
                    endif()
                endforeach()
            endif()
            set(name "")
            set(arguments)
        elseif(name STREQUAL "")
            set(name "${word}")
        else()
            list(APPEND arguments "${word}")
        endif()
    endforeach()
endfunction()

# maicord_test_target(<test> <target>): the test executable an add_test() case runs through a script, which the test
# manifest records for it (maicord_write_test_manifest), so that the build scripts build it for that case.
function(maicord_test_target test target)
    set_property(GLOBAL PROPERTY MAICORD_TEST_TARGET_${test} ${target})
endfunction()

# maicord_test_bundle(<bundle> [LIBS <library>...] [INCLUDES <dir>...] [WINDOWS|LINUX|BOTH <argument>...]...)
# Declares the shared executable <bundle> and what it links: the libraries and
# include directories of all its members, in link order (a member's own LIBS
# and INCLUDES are appended after these). WINDOWS and LINUX mark the arguments of
# one system (maicord_test_select). maicord_finish_test_bundles() creates it once
# the registry is complete.
function(maicord_test_bundle bundle)
    maicord_test_select(words ${ARGN})
    if(NOT DEFINED words)
        return()
    endif()
    cmake_parse_arguments(ARG "" "" "LIBS;INCLUDES" ${words})
    set_property(GLOBAL APPEND PROPERTY MAICORD_TEST_BUNDLES ${bundle})
    set_property(GLOBAL APPEND PROPERTY MAICORD_BUNDLE_LIBS_${bundle} ${ARG_LIBS})
    set_property(GLOBAL APPEND PROPERTY MAICORD_BUNDLE_INCLUDES_${bundle} ${ARG_INCLUDES})
endfunction()

# maicord_test_bundle_member(<bundle> <target> ENTRY <symbol> SOURCES <file>...
#     [LIBS <library>...] [INCLUDES <dir>...])
# Adds a test to the executable <bundle>. The bundle runs the member whose
# entry symbol MAICORD_TEST_ENTRY names, which maicord_add_tests(<target>)
# sets for each case. Members must not define symbols the others or the
# libraries define, and need no DEFINES, OPTIONS or DEPENDS of their own.
function(maicord_test_bundle_member bundle target)
    cmake_parse_arguments(PARSE_ARGV 2 ARG "" "ENTRY" "SOURCES;LIBS;INCLUDES")
    if(ARG_UNPARSED_ARGUMENTS OR NOT ARG_ENTRY OR NOT ARG_SOURCES)
        message(FATAL_ERROR "maicord_test_bundle_member(${bundle} ${target}): needs ENTRY and SOURCES; "
            "unexpected: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    set_property(GLOBAL APPEND PROPERTY MAICORD_TEST_BUNDLES ${bundle})
    set_property(GLOBAL PROPERTY MAICORD_BUNDLE_OF_${target} ${bundle})
    set_property(GLOBAL PROPERTY MAICORD_BUNDLE_ENTRY_${target} ${ARG_ENTRY})
    set_property(GLOBAL APPEND PROPERTY MAICORD_BUNDLE_ENTRIES_${bundle} ${ARG_ENTRY})
    set_property(GLOBAL APPEND PROPERTY MAICORD_BUNDLE_SOURCES_${bundle} ${ARG_SOURCES})
    set_property(GLOBAL APPEND PROPERTY MAICORD_BUNDLE_LIBS_${bundle} ${ARG_LIBS})
    set_property(GLOBAL APPEND PROPERTY MAICORD_BUNDLE_INCLUDES_${bundle} ${ARG_INCLUDES})
endfunction()

# maicord_finish_test_bundles(): creates every bundle executable with a
# generated /ENTRY that calls the member selected by MAICORD_TEST_ENTRY.
function(maicord_finish_test_bundles)
    get_property(bundles GLOBAL PROPERTY MAICORD_TEST_BUNDLES)
    list(REMOVE_DUPLICATES bundles)
    string(ASCII 10 newline)
    foreach(bundle IN LISTS bundles)
        foreach(kind IN ITEMS ENTRIES SOURCES LIBS INCLUDES)
            get_property(${kind} GLOBAL PROPERTY MAICORD_BUNDLE_${kind}_${bundle})
            list(REMOVE_DUPLICATES ${kind})
        endforeach()
        if(NOT ENTRIES)
            continue()
        endif()
        set(declarations)
        set(table)
        foreach(entry IN LISTS ENTRIES)
            string(APPEND declarations "unsigned ${entry}();${newline}")
            string(APPEND table "    {L\"${entry}\", ${entry}},${newline}")
        endforeach()
        set(dispatcher "${CMAKE_CURRENT_BINARY_DIR}/test_bundles/${bundle}.cpp")
        set(test_output "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/test_output.hpp")
        set(program ENTRY maicord_test_bundle_entry SOURCES "${dispatcher}" ${SOURCES} LIBS ${LIBS} INCLUDES ${INCLUDES})
        maicord_test_start(program)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # The same dispatcher over C strings and the Linux runtime.
            string(REPLACE "{L\"" "{\"" table "${table}")
            configure_file("${CMAKE_CURRENT_SOURCE_DIR}/tests/support/test_bundle_linux.cpp.in" "${dispatcher}" @ONLY)
            maicord_program(${bundle} ${program}
                OPTIONS -include "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/win32_test_compat.hpp" -Wno-c23-extensions)
            continue()
        endif()
        file(CONFIGURE OUTPUT "${dispatcher}" CONTENT [=[
#include "maicord/core/win32_kernel.hpp"
#include "@test_output@"

extern "C" {
@declarations@}

namespace {
struct Entry {
    const wchar_t* name;
    unsigned (*run)();
};
constexpr Entry entries[]{
@table@};
} // namespace

// Runs the member test whose entry symbol MAICORD_TEST_ENTRY names; any other
// value lists the members.
extern "C" __declspec(noreturn) void WINAPI maicord_test_bundle_entry() noexcept {
    wchar_t name[128];
    const DWORD length = GetEnvironmentVariableW(L"MAICORD_TEST_ENTRY", name, 128);
    if (length != 0 && length < 128) {
        for (const Entry& entry : entries) {
            const wchar_t* a = entry.name;
            const wchar_t* b = name;
            while (*a && *a == *b) {
                ++a;
                ++b;
            }
            if (*a == *b)
                maicord::test_process_exit(entry.run());
        }
    }
    for (const Entry& entry : entries) {
        char line[160];
        unsigned used = 0;
        for (; entry.name[used] && used < 150; ++used)
            line[used] = static_cast<char>(entry.name[used]);
        line[used++] = '\n';
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, used, &written, nullptr);
    }
    maicord::test_process_exit(2);
}
]=] @ONLY)
        maicord_program(${bundle} ${program})
    endforeach()
endfunction()

# maicord_font_test(<target> <entry> <source> [UNICODE] [<maicord_test argument>...])
# A tests/<source>.cpp member of MaiCordTextUnitTests linking maicord_core,
# maicord_font (then maicord_unicode with UNICODE) and kernel32 (Windows).
function(maicord_font_test target entry source)
    set(libs maicord_core maicord_font)
    if(ARGC GREATER 3 AND ARGV3 STREQUAL "UNICODE")
        list(APPEND libs maicord_unicode)
        list(REMOVE_AT ARGN 0)
    endif()
    maicord_test(${target} ENTRY ${entry} SOURCES tests/${source}.cpp LIBS ${libs} kernel32
        BUNDLE MaiCordTextUnitTests ${ARGN})
endfunction()

# maicord_native_profile_tests(<timeout> <profile> <family> [DEFAULT] [PRIVATE])
# MaiCordNativeAppLineTests --<profile>-profile (an -app suffix is dropped from the option) under <family>, with
# DEFAULT under Segoe UI (the system fallback route) and with PRIVATE under the bundled BioRhyme (the private catalog
# scope), as maicord_native_<profile>[_default|_private], labelled native-text-<profile>.
function(maicord_native_profile_tests timeout profile family)
    string(REPLACE "-" "_" test "maicord_native_${profile}")
    string(REGEX REPLACE "-app-profile$" "-profile" option "--${profile}-profile")
    set(rows TEST ${test} ${option} --family "${family}" 400)
    if("DEFAULT" IN_LIST ARGN)
        list(APPEND rows TEST ${test}_default ${option} --family "Segoe UI" 400)
    endif()
    if("PRIVATE" IN_LIST ARGN)
        list(APPEND rows TEST ${test}_private ${option} "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/BioRhyme.ttf")
    endif()
    maicord_add_tests(MaiCordNativeAppLineTests TIMEOUT ${timeout} LABELS native-text-${profile} ${rows})
endfunction()

# maicord_indic_plan_tests(<script> <mode>...)
# MaiCordDevanagariPlanTests --<script>-<mode> as maicord_native_<script>_<mode>,
# labelled native-text-<script>-plan.
function(maicord_indic_plan_tests script)
    set(rows)
    foreach(mode IN LISTS ARGN)
        string(REPLACE "_" "-" option "--${script}-${mode}")
        list(APPEND rows TEST maicord_native_${script}_${mode} ${option})
    endforeach()
    maicord_add_tests(MaiCordDevanagariPlanTests TIMEOUT 5 LABELS native-text-${script}-plan ${rows})
endfunction()

# maicord_ui_probe_test(<test> <variable> [BOOTSTRAP] [WARP] [<maicord_add_tests property>...])
# MaiCordUiProbe with MAICORD_<variable>=1, the native bootstrap when
# BOOTSTRAP is given. WARP runs it on WARP with the Direct3D 11 debug layer
# (tests/support/warp_device.hpp), never on the hardware adapter.
function(maicord_ui_probe_test test variable)
    cmake_parse_arguments(PARSE_ARGV 2 ARG "BOOTSTRAP;WARP" "" "")
    set(environment MAICORD_${variable}=1)
    if(ARG_BOOTSTRAP)
        list(APPEND environment MAICORD_NATIVE_BOOTSTRAP_PROBE=1)
    endif()
    if(ARG_WARP)
        list(APPEND environment MAICORD_UI_PROBE_WARP=1)
    endif()
    maicord_add_tests(MaiCordUiProbe ${ARG_UNPARSED_ARGUMENTS} ENVIRONMENT ${environment}
        TEST ${test})
endfunction()

# maicord_plugin(<target> <source>...)
# An ABI-6 plugin built as samples/plugins/clear-urls/README.md documents. Windows: a DLL from only the SDK headers
# (<stdint.h> and <stddef.h> from sys/libc), /W4 /WX without the client's warning exceptions, no CRT and no entry
# point. Linux: plugins/<target's output name>.so from the same headers, -Wall -Wextra -Werror, no libc, hidden
# symbols, a non-executable stack and only relative relocations (-fPIC with -Bsymbolic), whose one export is the
# descriptor; a section per function and object for --gc-sections, and no symbol table (--strip-all), as the DLL.
# C++ sources take memcpy and the other compiler helpers from plugin.hpp (MC_RUNTIME); C sources list
# ${MAICORD_PLUGIN_C_RUNTIME} (cmake/test_registry.cmake) instead.
function(maicord_plugin target)
    add_library(${target} SHARED ${ARGN})
    target_include_directories(${target} PRIVATE include include/maicord/sys/libc)
    set_target_properties(${target} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(MAICORD_LINUX)
        target_compile_definitions(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:MC_RUNTIME>)
        # No libc: LLVM 24 turns a string-length loop into a strlen call (an import the loader refuses) unless told not
        # to, as the compile contract does.
        target_compile_options(${target} PRIVATE -nostdinc -fPIC -fvisibility=hidden -fno-stack-protector
            -fcf-protection=none -fno-asynchronous-unwind-tables -fno-unwind-tables -O2 -Wall -Wextra -Werror
            -Wno-missing-field-initializers -ffunction-sections -fdata-sections -fno-builtin-strlen -fno-builtin-wcslen
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions> $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
        target_link_options(${target} PRIVATE -fuse-ld=lld -nostdlib LINKER:-Bsymbolic LINKER:-z,noexecstack
            LINKER:-z,now LINKER:--hash-style=gnu LINKER:--build-id=none LINKER:--gc-sections LINKER:--strip-all)
        set_target_properties(${target} PROPERTIES PREFIX "" SUFFIX ".so" SKIP_BUILD_RPATH ON
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")
        return()
    endif()
    target_compile_definitions(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:MC_RUNTIME>)
    # No C library in a plugin: LLVM must not turn string-length loops into strlen/wcslen imports.
    target_compile_options(${target} PRIVATE /clang:-nostdinc /W4 /WX /utf-8 /Zl /GS- /O2
        /clang:-fno-builtin-strlen /clang:-fno-builtin-wcslen $<$<COMPILE_LANGUAGE:CXX>:/GR->)
    target_link_libraries(${target} PRIVATE maicord_link_contract)
    target_link_options(${target} PRIVATE /NOENTRY /SUBSYSTEM:WINDOWS,6.02)
endfunction()

# Tests that exercise the shipping pair itself (update staging, the account
# DLL's exports) link after it, unless the caller supplies that pair: CI hands
# the client job's binaries to the test job, and a local run can keep using a
# client that is open (tools/build.ps1 -SkipClient). The pair is a link
# input, not a target dependency, so the test's objects compile while it builds.
function(maicord_test_uses_client target)
    set_property(TARGET ${target} PROPERTY MAICORD_TEST_USES_CLIENT ON)
    if(NOT MAICORD_TEST_PREBUILT_CLIENT)
        foreach(client IN LISTS ARGN)
            set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:${client}>")
        endforeach()
    endif()
endfunction()

# Temporary tests do not ship, so they skip whole-program optimization. A -flto
# (/GL) object defers all code generation to the final link, so each of the ~200
# test executables re-generated code for every library function it pulled in:
# those links were about two thirds of the CPU time of a Windows -Test build, and
# on Linux the two that pull in the application took 20-30 s each and ended the
# test build. Tests link non-LTO twins of the production static libraries instead
# (same sources, definitions, include paths, per-source options and -O level;
# only -flto differs) and compile their own sources without it. Called once,
# after every test target exists; appends the twins to the temporary target list.
function(maicord_add_test_codegen_twins target_list_variable)
    set(libraries)
    foreach(library IN LISTS maicord_production_targets)
        get_target_property(type ${library} TYPE)
        if(type STREQUAL "STATIC_LIBRARY")
            list(APPEND libraries ${library})
        endif()
    endforeach()
    set(twins)
    foreach(library IN LISTS libraries)
        set(twin ${library}_test)
        get_target_property(source_directory ${library} SOURCE_DIR)
        get_target_property(sources ${library} SOURCES)
        set(twin_sources)
        foreach(source IN LISTS sources)
            # Sources from another directory keep that directory's per-source options.
            if(NOT source_directory STREQUAL CMAKE_CURRENT_SOURCE_DIR AND NOT source MATCHES "^\\$<")
                cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${source_directory}")
                get_source_file_property(source_options "${source}" DIRECTORY "${source_directory}" COMPILE_OPTIONS)
                if(source_options)
                    set_source_files_properties("${source}" PROPERTIES COMPILE_OPTIONS "${source_options}")
                endif()
            endif()
            list(APPEND twin_sources "${source}")
        endforeach()
        # What the application defines by name and a test that links the library without it leaves inactive (tests/support):
        # the application half of the Windows window procedure, and the Go Live producers. A test that needs more defines
        # them in its own sources, which come before the libraries in the link.
        if(library STREQUAL "maicord_window_win32")
            list(APPEND twin_sources tests/support/win32_app_inactive.cpp)
        elseif(library STREQUAL "maicord_app_core")
            list(APPEND twin_sources tests/support/go_live_producers_inactive.cpp)
        endif()
        add_library(${twin} STATIC ${twin_sources})
        set_property(TARGET ${twin} PROPERTY MAICORD_TEST_TWIN_OF ${library})
        foreach(property IN ITEMS INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS COMPILE_FEATURES
                LINK_LIBRARIES INTERFACE_LINK_LIBRARIES INTERFACE_INCLUDE_DIRECTORIES
                INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS INTERFACE_COMPILE_FEATURES
                INTERFACE_LINK_OPTIONS STATIC_LIBRARY_OPTIONS C_STANDARD C_EXTENSIONS CXX_STANDARD
                CXX_EXTENSIONS MSVC_RUNTIME_LIBRARY)
            get_target_property(value ${library} ${property})
            if(NOT value STREQUAL "value-NOTFOUND")
                if(property STREQUAL "COMPILE_OPTIONS")
                    list(REMOVE_ITEM value ${MAICORD_WHOLE_PROGRAM_OPTION})
                endif()
                set_property(TARGET ${twin} PROPERTY ${property} "${value}")
            endif()
        endforeach()
        get_target_property(dependencies ${library} MANUALLY_ADDED_DEPENDENCIES)
        if(NOT dependencies)
            set(dependencies)
        endif()
        foreach(dependency IN LISTS dependencies)
            # The SDK conformance check belongs to the client build.
            if(dependency STREQUAL "maicord_sys_conformance")
                continue()
            endif()
            if(dependency IN_LIST libraries)
                set(dependency ${dependency}_test)
            endif()
            add_dependencies(${twin} ${dependency})
        endforeach()
        list(APPEND twins ${twin})
    endforeach()
    foreach(target IN LISTS ${target_list_variable} twins)
        get_target_property(type ${target} TYPE)
        if(NOT type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY|STATIC_LIBRARY|OBJECT_LIBRARY)$")
            continue()
        endif()
        set_property(TARGET ${target} PROPERTY MAICORD_TEST_CODEGEN ON)
        foreach(property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(items ${target} ${property})
            if(items STREQUAL "items-NOTFOUND")
                continue()
            endif()
            set(mapped)
            foreach(item IN LISTS items)
                if(item IN_LIST libraries)
                    set(item ${item}_test)
                elseif(item MATCHES "^\\$<LINK_ONLY:([A-Za-z0-9_]+)>$" AND CMAKE_MATCH_1 IN_LIST libraries)
                    set(item "$<LINK_ONLY:${CMAKE_MATCH_1}_test>")
                endif()
                list(APPEND mapped "${item}")
            endforeach()
            set_property(TARGET ${target} PROPERTY ${property} "${mapped}")
        endforeach()
    endforeach()
    set(${target_list_variable} ${${target_list_variable}} ${twins} PARENT_SCOPE)
endfunction()
# Test executables and their non-/GL archives often compile the same source with the same settings (src/core/log.cpp
# in nine of them). Each such source is compiled once into an OBJECT library shared by the executables whose settings
# match: same definitions, options, features and language settings, and dependencies whose only usage requirements
# come from the compile contract. The shared object is the one each consumer would have built itself. Shared/module
# fixtures keep their implicit export definitions and position-independent compilation separate. Two settings do not
# split a source:
# - the runtime (MSVC_RUNTIME_LIBRARY): every unit compiles /Zl and no source reads _DLL or _MT, so /MD and /MT
#   objects are the same code (the client, /MT, already links the /MD libraries);
# - for a src/ source, the include directories: it compiles with those of the production target that builds it (its
#   library, or the client for the client's own sources), not with those a test adds for its own sources (src/app,
#   tests, the generated directory), where no src/ source finds another header than in its own build.
# A test's definitions and options still apply to its src/ sources (MAICORD_TEST_HOOKS, the /FI clock of the scoped
# read probe). Called after the codegen twins.
function(maicord_share_test_objects target_list_variable)
    set(properties INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS COMPILE_FLAGS COMPILE_FEATURES
        PRECOMPILE_HEADERS CXX_STANDARD CXX_STANDARD_REQUIRED CXX_EXTENSIONS MSVC_RUNTIME_LIBRARY
        POSITION_INDEPENDENT_CODE CXX_VISIBILITY_PRESET VISIBILITY_INLINES_HIDDEN)
    # The include directories of the first production target that builds each src/ source.
    foreach(owner IN LISTS maicord_production_targets)
        get_target_property(type ${owner} TYPE)
        if(NOT type MATCHES "^(EXECUTABLE|STATIC_LIBRARY)$")
            continue()
        endif()
        get_target_property(owner_directory ${owner} SOURCE_DIR)
        get_property(owner_includes TARGET ${owner} PROPERTY INCLUDE_DIRECTORIES)
        get_target_property(sources ${owner} SOURCES)
        foreach(source IN LISTS sources)
            if(source MATCHES "^\\$<" OR NOT source MATCHES "\\.cpp$")
                continue()
            endif()
            cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${owner_directory}" NORMALIZE)
            string(SHA1 path_key "${source}")
            if(NOT DEFINED owner_includes_${path_key})
                set(owner_includes_${path_key} "${owner_includes}")
            endif()
        endforeach()
    endforeach()
    set(signatures)
    set(compared ${properties})
    list(REMOVE_ITEM compared INCLUDE_DIRECTORIES MSVC_RUNTIME_LIBRARY)
    foreach(target IN LISTS ${target_list_variable})
        get_target_property(type ${target} TYPE)
        get_target_property(codegen ${target} MAICORD_TEST_CODEGEN)
        if(NOT type MATCHES "^(EXECUTABLE|STATIC_LIBRARY)$" OR NOT codegen)
            continue()
        endif()
        maicord_test_compile_signature(signature ${target} ${compared})
        if(NOT signature)
            continue()
        endif()
        get_property(includes TARGET ${target} PROPERTY INCLUDE_DIRECTORIES)
        get_target_property(sources ${target} SOURCES)
        foreach(source IN LISTS sources)
            if(source MATCHES "^\\$<" OR NOT source MATCHES "\\.cpp$")
                continue()
            endif()
            set(path "${source}")
            cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
            cmake_path(IS_PREFIX CMAKE_CURRENT_BINARY_DIR "${path}" generated)
            if(generated OR NOT EXISTS "${path}")
                continue()
            endif()
            string(SHA1 path_key "${path}")
            set(source_includes "${includes}")
            if(DEFINED owner_includes_${path_key})
                set(source_includes "${owner_includes_${path_key}}")
            endif()
            string(SHA1 key "${path}|${signature}INCLUDE_DIRECTORIES=${source_includes}")
            set(key_${target}_${path_key} ${key})
            if(NOT DEFINED users_${key})
                list(APPEND signatures ${key})
                set(path_${key} "${path}")
                set(includes_${key} "${source_includes}")
            endif()
            list(APPEND users_${key} ${target})
        endforeach()
    endforeach()
    set(shared)
    set(rewritten)
    set(index 0)
    foreach(key IN LISTS signatures)
        list(LENGTH users_${key} count)
        if(count LESS 2)
            continue()
        endif()
        math(EXPR index "${index} + 1")
        set(library maicord_test_shared_${index})
        list(GET users_${key} 0 first)
        add_library(${library} OBJECT "${path_${key}}")
        foreach(property IN LISTS properties)
            get_target_property(value ${first} ${property})
            if(NOT value STREQUAL "value-NOTFOUND")
                set_property(TARGET ${library} PROPERTY ${property} "${value}")
            endif()
        endforeach()
        set_property(TARGET ${library} PROPERTY INCLUDE_DIRECTORIES "${includes_${key}}")
        # The plain-usage gate proves this contract supplies every compile
        # requirement. Copying a user's link libraries here would create a
        # cycle when one of those archives itself consumes the shared object.
        target_link_libraries(${library} PRIVATE maicord_compile_contract)
        set_property(TARGET ${library} PROPERTY MAICORD_TEST_CODEGEN ON)
        set(dependencies)
        foreach(target IN LISTS users_${key})
            get_target_property(items ${target} MANUALLY_ADDED_DEPENDENCIES)
            if(items)
                list(APPEND dependencies ${items})
            endif()
        endforeach()
        if(dependencies)
            list(REMOVE_DUPLICATES dependencies)
            add_dependencies(${library} ${dependencies})
        endif()
        set(library_${key} ${library})
        list(APPEND rewritten ${users_${key}})
        list(APPEND shared ${library})
    endforeach()
    # Each user's source with a shared object becomes that object, in place.
    list(REMOVE_DUPLICATES rewritten)
    foreach(target IN LISTS rewritten)
        get_target_property(sources ${target} SOURCES)
        set(replaced)
        foreach(source IN LISTS sources)
            set(key)
            if(NOT source MATCHES "^\\$<")
                set(path "${source}")
                cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
                string(SHA1 path_key "${path}")
                set(key "${key_${target}_${path_key}}")
            endif()
            if(key AND DEFINED library_${key})
                list(APPEND replaced "$<TARGET_OBJECTS:${library_${key}}>")
            else()
                list(APPEND replaced "${source}")
            endif()
        endforeach()
        set_property(TARGET ${target} PROPERTY SOURCES "${replaced}")
    endforeach()
    set(${target_list_variable} ${${target_list_variable}} ${shared} PARENT_SCOPE)
endfunction()
# maicord_test_plain_link(<variable> <link>): whether the link item <link> and every library it links through its
# interface add no usage requirement (compile definitions, options, include directories, features, PCHs). Memoized
# per target in global properties.
function(maicord_test_plain_link variable link)
    set(${variable} TRUE PARENT_SCOPE)
    if(link MATCHES "^\\$<LINK_ONLY:" OR link STREQUAL "maicord_compile_contract"
            OR (NOT link MATCHES "^\\$<" AND NOT TARGET ${link}))
        return()
    endif()
    if(link MATCHES "^\\$<")
        set(${variable} FALSE PARENT_SCOPE)
        return()
    endif()
    get_property(known GLOBAL PROPERTY MAICORD_TEST_PLAIN_${link} SET)
    if(known)
        get_property(plain GLOBAL PROPERTY MAICORD_TEST_PLAIN_${link})
        set(${variable} ${plain} PARENT_SCOPE)
        return()
    endif()
    # A link cycle reads the provisional answer.
    set_property(GLOBAL PROPERTY MAICORD_TEST_PLAIN_${link} TRUE)
    set(plain TRUE)
    foreach(property IN ITEMS INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS INTERFACE_INCLUDE_DIRECTORIES
            INTERFACE_COMPILE_FEATURES INTERFACE_PRECOMPILE_HEADERS INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
        get_target_property(value ${link} ${property})
        if(value)
            set(plain FALSE)
        endif()
    endforeach()
    get_target_property(interface ${link} INTERFACE_LINK_LIBRARIES)
    if(plain AND interface)
        foreach(child IN LISTS interface)
            maicord_test_plain_link(plain "${child}")
            if(NOT plain)
                break()
            endif()
        endforeach()
    endif()
    set_property(GLOBAL PROPERTY MAICORD_TEST_PLAIN_${link} ${plain})
    set(${variable} ${plain} PARENT_SCOPE)
endfunction()
# maicord_test_compile_signature(<variable> <target> <property>...): the values of the properties of <target>, joined,
# when every usage requirement it compiles with comes from the compile contract (its other link libraries add none,
# maicord_test_plain_link); empty otherwise. Two targets with the same signature compile a source the same way.
function(maicord_test_compile_signature variable target)
    set(${variable} "" PARENT_SCOPE)
    get_target_property(links ${target} LINK_LIBRARIES)
    if(NOT "maicord_compile_contract" IN_LIST links)
        return()
    endif()
    foreach(link IN LISTS links)
        maicord_test_plain_link(plain "${link}")
        if(NOT plain)
            return()
        endif()
    endforeach()
    set(signature)
    foreach(property IN LISTS ARGN)
        get_target_property(value ${target} ${property})
        string(APPEND signature "${property}=${value}|")
    endforeach()
    set(${variable} "${signature}" PARENT_SCOPE)
endfunction()
# maicord_precompile_test_application_sources(<target_list_variable> <target>...):
# the application precompiled headers (cmake/client.cmake) for the sources of
# these test targets that qualify. Targets with the same compile settings
# (maicord_test_compile_signature) share the PCHs of one object library,
# <first target>_application_pch (maicord_application_pch_library). A group
# gets the PCH of a mode only for four or more sources: one PCH compile costs
# about what three users save (0.19 s each). Appends those libraries to the
# temporary target list. Called after the shared objects, so a source compiled
# once for several tests keeps that one compile.
function(maicord_precompile_test_application_sources target_list_variable)
    set(groups)
    foreach(target IN LISTS ARGN)
        maicord_test_compile_signature(signature ${target} INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS
            COMPILE_FLAGS COMPILE_FEATURES CXX_STANDARD CXX_STANDARD_REQUIRED CXX_EXTENSIONS MSVC_RUNTIME_LIBRARY
            MAICORD_SDK_INCLUDES MAICORD_INLINE_ANY MAICORD_TEST_CODEGEN)
        if(NOT signature)
            set(signature ${target})
        endif()
        string(SHA1 group "${signature}")
        if(NOT DEFINED members_${group})
            list(APPEND groups ${group})
        endif()
        list(APPEND members_${group} ${target})
        get_target_property(sources ${target} SOURCES)
        foreach(source IN LISTS sources)
            if(source MATCHES "^\\$<" OR NOT source MATCHES "\\.cpp$")
                continue()
            endif()
            set(path "${source}")
            cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
            maicord_application_pch_mode(mode "${path}")
            if(mode)
                list(APPEND uses_${group} ${mode})
            endif()
        endforeach()
    endforeach()
    set(libraries)
    foreach(group IN LISTS groups)
        set(modes)
        set(distinct ${uses_${group}})
        list(REMOVE_DUPLICATES distinct)
        foreach(mode IN LISTS distinct)
            set(users ${uses_${group}})
            list(FILTER users INCLUDE REGEX "^${mode}$")
            list(LENGTH users count)
            if(count GREATER_EQUAL 4)
                list(APPEND modes ${mode})
            endif()
        endforeach()
        if(NOT modes)
            continue()
        endif()
        list(GET members_${group} 0 first)
        set(library ${first}_application_pch)
        maicord_application_pch_library(${library} ${first})
        foreach(target IN LISTS members_${group})
            maicord_precompile_application_sources(${target} STUBS ${library} MODES ${modes})
            # The PCHs need what any member's sources need generated first.
            get_target_property(dependencies ${target} MANUALLY_ADDED_DEPENDENCIES)
            if(dependencies)
                add_dependencies(${library} ${dependencies})
            endif()
        endforeach()
        list(APPEND libraries ${library})
    endforeach()
    set(${target_list_variable} ${${target_list_variable}} ${libraries} PARENT_SCOPE)
endfunction()
# maicord_order_tests_after_client(<target>...): the compiles of these test
# targets wait for everything the client's link needs compiled and archived.
# Ninja 1.12 and later start ready edges by the length of the chain behind them,
# which counts the client's LTO link (about 40-55 s, one thread) as a single
# edge, and Ubuntu 24.04's 1.11 starts them in manifest order: with the tests
# ready, the client would compile among or after them and its link would begin
# late, with all other cores idle at the end. Held back, the tests compile on the
# cores the link leaves free (and the stamp's own chain lifts the client's
# compiles above them). Needs a client built in this tree.
function(maicord_order_tests_after_client)
    set(pending MaiCord)
    set(inputs "$<TARGET_OBJECTS:maicord_runtime>")
    if(NOT MAICORD_LINUX)
        list(APPEND inputs "$<TARGET_OBJECTS:maicord_sys_conformance>" "$<TARGET_OBJECTS:maicord_client_resources>")
    endif()
    set(visited)
    while(pending)
        list(POP_FRONT pending target)
        if(target IN_LIST visited)
            continue()
        endif()
        list(APPEND visited ${target})
        get_target_property(type ${target} TYPE)
        if(type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|OBJECT_LIBRARY)$")
            if(type STREQUAL "STATIC_LIBRARY")
                list(APPEND inputs "$<TARGET_FILE:${target}>")
            else()
                list(APPEND inputs "$<TARGET_OBJECTS:${target}>")
            endif()
            get_target_property(links ${target} LINK_LIBRARIES)
            foreach(link IN LISTS links)
                if(TARGET ${link})
                    list(APPEND pending ${link})
                endif()
            endforeach()
        endif()
    endwhile()
    set(stamp "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/maicord_client_inputs.stamp")
    add_custom_command(OUTPUT "${stamp}" COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS ${inputs} DEPENDS_EXPLICIT_ONLY VERBATIM)
    # One target owns the stamp and the test targets depend on it. As a source of each test target, the stamp made
    # CMake evaluate the client's object list one time for each of them (1,400 times in a generate step).
    add_custom_target(maicord_client_inputs DEPENDS "${stamp}")
    foreach(target IN LISTS ARGN)
        get_target_property(type ${target} TYPE)
        if(type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY|STATIC_LIBRARY|OBJECT_LIBRARY)$")
            add_dependencies(${target} maicord_client_inputs)
        endif()
    endforeach()
endfunction()
# maicord_test_runs_client(<test>...): tests whose command runs the client itself, with no test executable of their own.
# The test manifest marks them as maicord_test_uses_client() marks the tests of a target.
function(maicord_test_runs_client)
    foreach(test IN LISTS ARGN)
        set_property(GLOBAL PROPERTY MAICORD_TEST_RUNS_CLIENT_${test} TRUE)
    endforeach()
endfunction()
# maicord_write_test_manifest(<path> <test>...): one line per test for
# tools/build.ps1: name, CI shard, labels, the executable target it runs and
# "client" when the test uses the client (else nothing), tab-separated. Shard
# "app": the target links the application core or a shipping library, or runs
# the shipping pair itself; "core": the rest, which needs neither the client nor
# the application core.
function(maicord_write_test_manifest path)
    set(manifest)
    foreach(test IN LISTS ARGN)
        get_property(target GLOBAL PROPERTY MAICORD_TEST_TARGET_${test})
        get_property(uses_client GLOBAL PROPERTY MAICORD_TEST_RUNS_CLIENT_${test})
        set(shard core)
        if(target)
            if(NOT DEFINED shard_${target})
                set(shard_${target} core)
                get_target_property(client ${target} MAICORD_TEST_USES_CLIENT)
                get_target_property(links ${target} LINK_LIBRARIES)
                if(client)
                    set(shard_${target} app)
                else()
                    foreach(link IN LISTS links)
                        maicord_test_link_is_app("${link}" app)
                        if(app)
                            set(shard_${target} app)
                            break()
                        endif()
                    endforeach()
                endif()
            endif()
            set(shard ${shard_${target}})
            get_target_property(client ${target} MAICORD_TEST_USES_CLIENT)
            if(client)
                set(uses_client TRUE)
            endif()
        endif()
        set(client_column "")
        if(uses_client)
            set(client_column client)
        endif()
        get_property(labels TEST ${test} PROPERTY LABELS)
        string(APPEND manifest "${test}\t${shard}\t${labels}\t${target}\t${client_column}\n")
    endforeach()
    file(WRITE "${path}" "${manifest}")
endfunction()
# Whether a link item is, or transitively links, a shipping static library or
# the application core's test twin. On Linux a library's test twin stands for
# the library, so the Linux shards stay those of the tests linking the shipping
# libraries themselves. Memoized per target in global properties.
function(maicord_test_link_is_app link result)
    if(link MATCHES "^\\$<LINK_ONLY:([^>]+)>$")
        set(link "${CMAKE_MATCH_1}")
    endif()
    if(NOT TARGET "${link}")
        set(${result} FALSE PARENT_SCOPE)
        return()
    endif()
    get_property(known GLOBAL PROPERTY MAICORD_TEST_APP_${link} SET)
    if(known)
        get_property(value GLOBAL PROPERTY MAICORD_TEST_APP_${link})
        set(${result} ${value} PARENT_SCOPE)
        return()
    endif()
    set_property(GLOBAL PROPERTY MAICORD_TEST_APP_${link} FALSE)
    get_target_property(type ${link} TYPE)
    get_target_property(shipping ${link} MAICORD_TEST_TWIN_OF)
    if(NOT MAICORD_LINUX OR NOT shipping)
        set(shipping ${link})
    endif()
    set(value FALSE)
    if(link STREQUAL "maicord_app_core_test" OR (type STREQUAL "STATIC_LIBRARY" AND shipping IN_LIST maicord_production_targets))
        set(value TRUE)
    else()
        get_target_property(interface ${link} INTERFACE_LINK_LIBRARIES)
        foreach(child IN LISTS interface)
            maicord_test_link_is_app("${child}" child_app)
            if(child_app)
                set(value TRUE)
                break()
            endif()
        endforeach()
    endif()
    set_property(GLOBAL PROPERTY MAICORD_TEST_APP_${link} ${value})
    set(${result} ${value} PARENT_SCOPE)
endfunction()
