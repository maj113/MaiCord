# The build products that tools/maintain_build_outputs.ps1 removes after a run, never runtime assets or user
# directories: each image and object directory, and the generated sources of the targets. tools/build.ps1 removes the
# generated directory whole after it, and the cleanup removes this list last.
set(maicord_owned_outputs)
get_property(maicord_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS maicord_targets)
    get_target_property(kind ${target} TYPE)
    if(kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
        list(APPEND maicord_owned_outputs "objects|${CMAKE_BINARY_DIR}/CMakeFiles/${target}.dir")
        # The cleanup also removes the import library, map and other files beside each image.
        if(NOT kind STREQUAL "OBJECT_LIBRARY")
            list(APPEND maicord_owned_outputs "file|$<TARGET_FILE:${target}>")
        endif()
    endif()
    # Utility targets can own generated inputs too, so every target's sources are read.
    get_target_property(sources ${target} SOURCES)
    foreach(source IN LISTS sources)
        if(source MATCHES "\\$<")
            continue()
        endif()
        get_source_file_property(generated "${source}" GENERATED)
        if(generated)
            cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_BINARY_DIR}" NORMALIZE OUTPUT_VARIABLE output)
            cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${output}" NORMALIZE contained)
            if(contained)
                list(APPEND maicord_owned_outputs "file|${output}")
            endif()
        endif()
    endforeach()
endforeach()
# Custom command outputs that no target lists as a source: the source rules' stamp and depfile (cmake/client.cmake),
# the stamp of the client's inputs that test targets wait for (maicord_order_tests_after_client,
# cmake/test_support.cmake), and the client's linker map, in the tree or, from a -SizeReport run, beside the client.
list(APPEND maicord_owned_outputs "file|${maicord_source_rules_stamp}" "file|${maicord_source_rules_stamp}.d"
    "file|${CMAKE_BINARY_DIR}/CMakeFiles/maicord_client_inputs.stamp" "file|${CMAKE_BINARY_DIR}/MaiCord.map"
    "file|${MAICORD_OUTPUT_DIRECTORY}/MaiCord.map")
string(JOIN "\n" maicord_owned_outputs ${maicord_owned_outputs})
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/maicord-build-outputs.txt"
    CONTENT "repository|${CMAKE_SOURCE_DIR}\n${maicord_owned_outputs}\n")
