cmake_minimum_required(VERSION 3.20)
project(capnpc_dart)

set(CMAKE_CXX_STANDARD 23)

# Find capnp
find_package(CapnProto REQUIRED)

# Build the plugin
add_executable(capnpc-dart capnpc-dart.cpp)
target_link_libraries(capnpc-dart
    CapnProto::capnp
    CapnProto::kj)
target_compile_features(capnpc-dart PRIVATE cxx_std_23)

# Custom command: run capnp compile for each schema
function(capnp_generate_dart SCHEMA_FILE)
    get_filename_component(SCHEMA_ABS ${SCHEMA_FILE} ABSOLUTE)
    get_filename_component(SCHEMA_NAME ${SCHEMA_FILE} NAME)
    set(OUTPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/${SCHEMA_NAME}.dart")

    add_custom_command(
        OUTPUT  ${OUTPUT_FILE}
        COMMAND capnp compile
                -o $<TARGET_FILE:capnpc-dart>:${CMAKE_CURRENT_BINARY_DIR}
                -I${CAPNP_INCLUDE_DIRS}
                ${SCHEMA_ABS}
        DEPENDS ${SCHEMA_ABS} capnpc-dart
        COMMENT "Generating Dart from ${SCHEMA_FILE}"
    )
    set_source_files_properties(${OUTPUT_FILE} PROPERTIES GENERATED TRUE)
endfunction()
