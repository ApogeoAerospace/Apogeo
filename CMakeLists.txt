# Minimum CMake version 3.20
cmake_minimum_required(VERSION 3.20)
project(Apogeo VERSION 0.0.0 LANGUAGES CXX)
include(FetchContent)

# C++17
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Output directory layout
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Dependencies
find_package(flatbuffers CONFIG REQUIRED) # FlatBuffers for data serialization/deserialization
find_package(nlohmann_json CONFIG REQUIRED) # nlohmann_json for JSON handling
find_package(Boost REQUIRED) # Boost (header-only, used by Odeint)
find_package(HDF5 REQUIRED COMPONENTS C) # HDF5 aerodynamic lookup databases
find_package(lua CONFIG REQUIRED)
find_package(sol2 CONFIG REQUIRED)

# Directories for FlatBuffers schemas and generated files
set(SCHEMA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/schemas")
set(GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")

set(SCHEMA_FILE "${SCHEMA_DIR}/state_vector.fbs")
set(GENERATED_HEADER "${GENERATED_DIR}/state_vector_generated.h")

find_program(FLATC_EXECUTABLE flatc REQUIRED)

# Command to generate FlatBuffers files
add_custom_command(
  OUTPUT ${GENERATED_HEADER}
  COMMAND ${FLATC_EXECUTABLE} -c --gen-mutable -o ${GENERATED_DIR} ${SCHEMA_FILE}
  DEPENDS ${SCHEMA_FILE}
  COMMENT "Generating C++ sources from FlatBuffers schema..."
)

# Ensures generated headers are available for targets that require them.
add_custom_target(
  generate_flatbuffers ALL
  DEPENDS ${GENERATED_HEADER}
)

# --- Eigen (header-only, via FetchContent) ---
FetchContent_Declare(
    Eigen
    GIT_REPOSITORY https://gitlab.com/libeigen/eigen.git
    GIT_TAG 3.4.0
    GIT_SHALLOW TRUE
)

FetchContent_GetProperties(Eigen)
if(NOT eigen_POPULATED)
    FetchContent_Populate(Eigen)
endif()

# Create header-only target manually (without add_subdirectory).
# This avoids Eigen registering tests, docs, or demos.
add_library(Eigen3::Eigen INTERFACE IMPORTED GLOBAL)
set_target_properties(Eigen3::Eigen PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${eigen_SOURCE_DIR}"
)

# --- Core configuration ---
set(CORE_SOURCES
    src/core/SimulationEngine.cpp
    src/core/PluginManager.cpp
    src/core/InitialStateLoader.cpp
    src/core/ConfigManager.cpp
    src/core/PhysicsIntegrator.cpp
    src/core/OutputManager.cpp
    src/core/TimeManager.cpp
    src/FlightComputerContext.cpp
)

# Create core library
add_library(core STATIC ${CORE_SOURCES})

# Configure include directories
target_include_directories(core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/api
    ${GENERATED_DIR}
)

# Link dependencies
target_link_libraries(core PUBLIC
    flatbuffers::flatbuffers
    nlohmann_json::nlohmann_json
    Eigen3::Eigen
    lua
    sol2::sol2
)

target_include_directories(core PUBLIC
    ${Boost_INCLUDE_DIRS}
)

add_dependencies(core generate_flatbuffers)

# --- Main executable configuration ---
# Main executable
add_executable(simulator
    src/main.cpp
    src/ipc/IpcSession.cpp
)
target_link_libraries(simulator core ${CMAKE_DL_LIBS})
target_include_directories(simulator PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Create required directories and copy runtime data files
add_custom_command(
    TARGET simulator POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simulator>/data"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simulator>/data/aero"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simulator>/data/mass"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simulator>/data/limits"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simulator>/logs"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simulator>/output"
    COMMAND ${CMAKE_COMMAND} -E copy
            ${CMAKE_CURRENT_SOURCE_DIR}/data/defaults/default_state.json
            "$<TARGET_FILE_DIR:simulator>/data"
    COMMAND ${CMAKE_COMMAND} -E copy
            ${CMAKE_CURRENT_SOURCE_DIR}/data/defaults/default_config.json
            "$<TARGET_FILE_DIR:simulator>/data"
    COMMAND ${CMAKE_COMMAND} -E copy
            ${CMAKE_CURRENT_SOURCE_DIR}/data/mass/mass_properties.json
            "$<TARGET_FILE_DIR:simulator>/data/mass"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/data/aero
            "$<TARGET_FILE_DIR:simulator>/data/aero"
    COMMAND ${CMAKE_COMMAND} -E copy
            ${CMAKE_CURRENT_SOURCE_DIR}/data/limits/structural_limits.csv
            "$<TARGET_FILE_DIR:simulator>/data/limits"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simulator>/scripts"
    COMMAND ${CMAKE_COMMAND} -E copy
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/vuelo_test.lua
            "$<TARGET_FILE_DIR:simulator>/scripts"
    COMMENT "Copying runtime configuration and data files..."
)

# --- Plugins ---

set(PLUGIN_NAMES
    aerodynamics
    structures
    propulsion
)

# Keep propulsion data ingestion independent of the host ABI.
add_library(propulsion_domain STATIC
    plugins/propulsion/propulsion_module.cpp
    plugins/propulsion/propulsion_csv.cpp
)
set_target_properties(propulsion_domain PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(propulsion_domain PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/plugins/propulsion")

# Standardized plugin output layout:
# - Plugin runtime binaries (.dll/.so/.dylib) -> bin/plugins
# - Archive/import libraries (.lib/.a)        -> lib/plugins
set(PLUGIN_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins")
set(PLUGIN_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/plugins")

foreach(_plugin_name IN LISTS PLUGIN_NAMES)

    set(_plugin_sources
        plugins/${_plugin_name}/${_plugin_name}.cpp
    )

    set(_plugin_private_libs
        flatbuffers::flatbuffers
    )

    if(_plugin_name STREQUAL "structures")
        list(APPEND _plugin_sources
            "plugins/structures/structures_module.cpp"
        )
        list(APPEND _plugin_private_libs
            nlohmann_json::nlohmann_json
        )
    endif()

    if(_plugin_name STREQUAL "example_plugin")
        list(APPEND _plugin_private_libs
            nlohmann_json::nlohmann_json
        )
    endif()

    if(_plugin_name STREQUAL "aerodynamics")
        list(APPEND _plugin_sources
            "plugins/aerodynamics/aerodynamics_module.cpp"
        )
        list(APPEND _plugin_private_libs
            nlohmann_json::nlohmann_json
            ${HDF5_C_LIBRARIES}
        )
    endif()

    add_library(${_plugin_name} SHARED ${_plugin_sources})
    if(_plugin_name STREQUAL "propulsion")
        list(APPEND _plugin_private_libs propulsion_domain nlohmann_json::nlohmann_json)
    endif()
    add_dependencies(${_plugin_name} generate_flatbuffers)

    # Keep plugin binary output path consistent across platforms/configurations
    set_target_properties(${_plugin_name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${PLUGIN_RUNTIME_OUTPUT_DIRECTORY}"
        LIBRARY_OUTPUT_DIRECTORY "${PLUGIN_RUNTIME_OUTPUT_DIRECTORY}"
        ARCHIVE_OUTPUT_DIRECTORY "${PLUGIN_ARCHIVE_OUTPUT_DIRECTORY}"
    )

    target_include_directories(${_plugin_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/api"
        "${GENERATED_DIR}"
    )

    if(_plugin_name STREQUAL "structures")
        target_include_directories(${_plugin_name} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/plugins/structures"
        )
    endif()

    if(_plugin_name STREQUAL "example_plugin")
        target_include_directories(${_plugin_name} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/plugins/example_plugin"
        )
    endif()

    if(_plugin_name STREQUAL "aerodynamics")
        target_include_directories(${_plugin_name} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/plugins/aerodynamics"
            ${HDF5_INCLUDE_DIRS}
        )
    endif()

    target_link_libraries(${_plugin_name} PRIVATE ${_plugin_private_libs})

endforeach()

# Ship the synthetic table even when building only the propulsion target.
add_custom_command(TARGET propulsion POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/data/propulsion"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/plugins/propulsion/data/engine_curves.csv"
        "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/data/propulsion/engine_curves.csv"
)
set_property(TARGET propulsion APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/plugins/propulsion/data/engine_curves.csv")

# --- Deprecated Plugins ---

set(DEPRECATED_PLUGIN_NAMES
)

# Standardized plugin output layout:
# - Plugin runtime binaries (.dll/.so/.dylib) -> bin/plugins
# - Archive/import libraries (.lib/.a)        -> lib/plugins
set(PLUGIN_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins")
set(PLUGIN_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/plugins")

foreach(_plugin_name IN LISTS DEPRECATED_PLUGIN_NAMES)

    set(_plugin_sources
        plugins/deprecated/${_plugin_name}/${_plugin_name}.cpp
    )

    set(_plugin_private_libs
        flatbuffers::flatbuffers
    )

    add_library(${_plugin_name} SHARED ${_plugin_sources})
    add_dependencies(${_plugin_name} generate_flatbuffers)

    # Keep plugin binary output path consistent across platforms/configurations
    set_target_properties(${_plugin_name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${PLUGIN_RUNTIME_OUTPUT_DIRECTORY}"
        LIBRARY_OUTPUT_DIRECTORY "${PLUGIN_RUNTIME_OUTPUT_DIRECTORY}"
        ARCHIVE_OUTPUT_DIRECTORY "${PLUGIN_ARCHIVE_OUTPUT_DIRECTORY}"
    )

    target_include_directories(${_plugin_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/api"
        "${GENERATED_DIR}"
    )

    target_link_libraries(${_plugin_name} PRIVATE ${_plugin_private_libs})

endforeach()

message(STATUS "Configured plugins: ${PLUGIN_NAMES}")
message(STATUS "Plugin runtime output dir: ${PLUGIN_RUNTIME_OUTPUT_DIRECTORY}")

# --- Build options for coverage and analysis ---
option(ENABLE_COVERAGE "Enable code coverage" OFF)
option(ENABLE_TESTING "Enable unit tests" ON)

# Code coverage configuration
if(ENABLE_COVERAGE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        message(STATUS "Code coverage enabled")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} --coverage -fprofile-arcs -ftest-coverage")
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} --coverage")
    else()
        message(WARNING "Code coverage only supported with GCC or Clang")
    endif()
endif()

# --- Tests: core, independent modules, and cross-component integration ---
if(ENABLE_TESTING)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
    include(GoogleTest)

    function(apogeo_test_suite target label)
        add_executable(${target} ${ARGN})
        target_link_libraries(${target} PRIVATE
            GTest::gtest_main flatbuffers::flatbuffers nlohmann_json::nlohmann_json)
        target_include_directories(${target} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/api" "${GENERATED_DIR}")
        add_dependencies(${target} generate_flatbuffers)
        set(test_working_directory "${CMAKE_CURRENT_BINARY_DIR}")
        if(target STREQUAL "propulsion_tests")
            set(test_working_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
        endif()
        gtest_discover_tests(${target} TEST_PREFIX "${label}/"
            # Runtime DLL copies must finish before discovery executes the binary.
            DISCOVERY_MODE PRE_TEST
            WORKING_DIRECTORY "${test_working_directory}"
            PROPERTIES LABELS "${label}")
    endfunction()

    apogeo_test_suite(core_tests core
        tests/core/test_config_manager.cpp
        tests/core/test_physics_integrator.cpp
        tests/core/test_time_manager.cpp
        tests/core/test_logger.cpp
        tests/core/test_output_manager.cpp
        tests/core/test_simulation_engine.cpp
        tests/core/test_initial_state_loader.cpp
        tests/core/test_command_event_protocol.cpp
        tests/core/test_ipc_session.cpp
        tests/core/test_flight_computer.cpp
        src/ipc/IpcSession.cpp)
    target_link_libraries(core_tests PRIVATE core)
    add_custom_command(TARGET core_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/scripts"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/vuelo_test.lua" "${CMAKE_BINARY_DIR}/scripts")

    apogeo_test_suite(structures_tests module_structures
        plugins/structures/tests/test_structures_module.cpp
        plugins/structures/structures_module.cpp)
    target_include_directories(structures_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/plugins/structures")

    apogeo_test_suite(aerodynamics_tests module_aerodynamics
        plugins/aerodynamics/tests/test_aerodynamics_module.cpp
        plugins/aerodynamics/aerodynamics_module.cpp)
    target_include_directories(aerodynamics_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/plugins/aerodynamics" ${HDF5_INCLUDE_DIRS})
    target_link_libraries(aerodynamics_tests PRIVATE ${HDF5_C_LIBRARIES})

    apogeo_test_suite(example_plugin_tests module_example_plugin
        plugins/example_plugin/tests/test_example_plugin_physics.cpp)
    target_include_directories(example_plugin_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/plugins/example_plugin")

    apogeo_test_suite(propulsion_tests module_propulsion plugins/propulsion/tests/test_propulsion.cpp)
    target_link_libraries(propulsion_tests PRIVATE propulsion_domain propulsion)
    target_compile_definitions(propulsion_tests PRIVATE
        PROPULSION_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/plugins/propulsion/data")
    if(WIN32)
        add_custom_command(TARGET propulsion_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:propulsion>" "$<TARGET_FILE_DIR:propulsion_tests>")
    endif()

    add_library(constant_force_plugin SHARED tests/fixtures/constant_force_plugin.cpp)
    target_include_directories(constant_force_plugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/api")
    target_link_libraries(constant_force_plugin PRIVATE nlohmann_json::nlohmann_json)

    apogeo_test_suite(plugin_integration_tests integration
        tests/integration/test_plugin_lifecycle.cpp
        tests/integration/test_zero_force_integration.cpp)
    target_link_libraries(plugin_integration_tests PRIVATE core)
    add_dependencies(plugin_integration_tests propulsion constant_force_plugin)
    target_compile_definitions(plugin_integration_tests PRIVATE
        APOGEO_CONSTANT_FORCE_PLUGIN="$<TARGET_FILE:constant_force_plugin>"
        APOGEO_PROPULSION_PLUGIN="$<TARGET_FILE:propulsion>"
        APOGEO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME integration/simulator_process
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/integration/test_simulator_process.py"
                --binary "$<TARGET_FILE:simulator>")
    set_tests_properties(integration/simulator_process PROPERTIES TIMEOUT 120 LABELS integration)
endif()
