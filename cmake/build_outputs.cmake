# Transient ownership information for runtime-only finalization. This contains
# build products, never runtime/user directories. The wrapper removes it last.
function(maicord_collect_build_outputs directory)
    get_property(binary_directory DIRECTORY "${directory}" PROPERTY BINARY_DIR)
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(kind ${target} TYPE)
        get_target_property(binary ${target} BINARY_DIR)
        get_target_property(source_directory ${target} SOURCE_DIR)
        if(kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
            set_property(GLOBAL APPEND PROPERTY MAICORD_OWNED_OUTPUTS
                "objects|${binary}/CMakeFiles/${target}.dir\n")
            if(NOT kind STREQUAL "OBJECT_LIBRARY")
                set_property(GLOBAL APPEND PROPERTY MAICORD_OWNED_OUTPUTS "file|$<TARGET_FILE:${target}>\n")
                if(kind STREQUAL "SHARED_LIBRARY")
                    set_property(GLOBAL APPEND PROPERTY MAICORD_OWNED_OUTPUTS "file|$<TARGET_LINKER_FILE:${target}>\n")
                endif()
            endif()
        endif()
        # Utility targets can own generated inputs too; their DEPENDS/SOURCES
        # must not be excluded by the compiled-target type filter above.
        get_target_property(sources ${target} SOURCES)
        foreach(source IN LISTS sources)
            if(source MATCHES "\\$<")
                continue()
            endif()
            get_source_file_property(generated "${source}" DIRECTORY "${source_directory}" GENERATED)
            if(generated)
                cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${binary}" NORMALIZE OUTPUT_VARIABLE output)
                cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${output}" NORMALIZE contained)
                if(contained)
                    set_property(GLOBAL APPEND PROPERTY MAICORD_OWNED_OUTPUTS "file|${output}\n")
                endif()
            endif()
        endforeach()
    endforeach()
    set_property(GLOBAL APPEND PROPERTY MAICORD_OWNED_OUTPUTS "file|${binary_directory}/cmake_install.cmake\n")
    get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        maicord_collect_build_outputs("${child}")
    endforeach()
endfunction()
maicord_collect_build_outputs("${CMAKE_BINARY_DIR}")
# These custom-command outputs are consumed through includes, resource
# dependencies or INTERFACE links rather than compiled-target SOURCES.
# Keep the finite ownership list tied to their defining CMake variables.
foreach(output IN ITEMS "${MAICORD_EMOJI_POOL_INCLUDE}" "${MAICORD_EMOJI_POOL_PACKED}"
        "${MAICORD_ICON_PACK_INCLUDE}" "${MAICORD_ICON_PACK_DATA}" "${MAICORD_ICON_PACK_PACKED}"
        "${MAICORD_REGIONAL_FLAG_BUNDLE}" "${MAICORD_REGIONAL_FLAG_PACKED}"
        "${MAICORD_SHADER_PACK_INCLUDE}" "${MAICORD_SHADER_PACK_PACKED}"
        "${MAICORD_SETTINGS_CATALOG_PACK}" "${MAICORD_GENERATED_DIRECTORY}/settings_catalog_packed.bin"
        "${MAICORD_PERMISSION_GRID_PACK}" "${MAICORD_GENERATED_DIRECTORY}/permission_grid_packed.bin"
        "${MAICORD_BUILTIN_COMMANDS_PACK}" "${MAICORD_GENERATED_DIRECTORY}/builtin_commands_packed.bin"
        "${maicord_combase_import_library}" "${maicord_sspicli_import_library}" "${maicord_kernelbase_import_library}"
        "${maicord_user32_import_library}"
        ${MAICORD_PACKED_SHADER_HEADERS}
        # The source rules' stamp and depfile (cmake/client.cmake), the stamp of the client's inputs that test targets
        # wait for (maicord_order_tests_after_client, cmake/test_support.cmake), and the client's linker map, in the tree
        # or, from a -SizeReport run, beside the client.
        "${maicord_source_rules_stamp}" "${maicord_source_rules_stamp}.d"
        "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/maicord_client_inputs.stamp" "${CMAKE_CURRENT_BINARY_DIR}/MaiCord.map"
        "${MAICORD_OUTPUT_DIRECTORY}/MaiCord.map")
    cmake_path(IS_PREFIX MAICORD_OUTPUT_DIRECTORY "${output}" NORMALIZE contained)
    if(NOT contained)
        message(FATAL_ERROR "Generated build output is outside the Release directory: ${output}")
    endif()
    set_property(GLOBAL APPEND PROPERTY MAICORD_OWNED_OUTPUTS "file|${output}\n")
endforeach()
# What tools/maicord-plugin writes for MaiCordPluginDevTests (cmake/test_registry.cmake).
if(DEFINED maicord_dx)
    foreach(output IN ITEMS stamp hello/.clangd hello/.gitignore hello/plugin.cpp hello/README.md hello/build/hello.dll
            plugin-dev/hello.dll soft-rain/.gitignore soft-rain/README.md soft-rain/soft-rain.effect
            soft-rain/soft-rain.hlsl soft-rain/build/soft-rain.mcfx effect-dev/soft-rain.mcfx)
        set_property(GLOBAL APPEND PROPERTY MAICORD_OWNED_OUTPUTS "file|${maicord_dx}/${output}\n")
    endforeach()
endif()
get_property(maicord_owned_outputs GLOBAL PROPERTY MAICORD_OWNED_OUTPUTS)
string(JOIN "" maicord_owned_outputs ${maicord_owned_outputs})
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/maicord-build-outputs.txt"
    CONTENT "repository|${CMAKE_SOURCE_DIR}\n${maicord_owned_outputs}")
