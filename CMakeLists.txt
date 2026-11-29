cmake_minimum_required(VERSION 3.20)

# Built by DuckDB's extension build (the extension template, extension_config.cmake, `make release`): the
# loadable extension, against the stand-ins in host/standalone.
if(COMMAND build_loadable_extension)
  include("${CMAKE_CURRENT_LIST_DIR}/host/standalone/standalone.cmake")
  return()
endif()

# Otherwise: the C++ unit tests (tests/, ctest). The same sources and stand-ins, built as a static library
# against an official DuckDB release found at DUCKDB_HOME: its shared library under lib/ and the release tag's
# full src/include tree under include/ (the planner hooks need the internal headers).
project(qod_qdrant CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(QOD_QDRANT_TESTING "Compile the test-only hooks: transport override and QOD_QDRANT_TEST_REQUEST_LOG" ON)
option(QOD_QDRANT_ASAN "Build with AddressSanitizer" OFF)

if(NOT DUCKDB_HOME)
  set(DUCKDB_HOME $ENV{DUCKDB_HOME})
endif()
find_path(DUCKDB_INCLUDE_DIR duckdb.hpp HINTS ${DUCKDB_HOME}/include NO_DEFAULT_PATH)
if(NOT DUCKDB_INCLUDE_DIR OR NOT EXISTS ${DUCKDB_INCLUDE_DIR}/duckdb/planner/planner_extension.hpp)
  message(FATAL_ERROR "DUCKDB_HOME/include must hold DuckDB's full src/include tree of the release tag")
endif()
find_library(DUCKDB_LIB duckdb HINTS ${DUCKDB_HOME}/lib NO_DEFAULT_PATH)
if(NOT DUCKDB_LIB)
  message(FATAL_ERROR "DUCKDB_HOME/lib lacks the release libduckdb (unpack duckdb-shared-libs-<platform>.tar.gz there)")
endif()
find_package(Threads REQUIRED)
find_package(OpenSSL 3.0 REQUIRED)

# httplib.h is exposed through a build-tree include directory holding only that header: on a case
# insensitive file system the VERSION file next to it would shadow the C++ standard header <version>.
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/third_party/httplib/httplib.h" "${CMAKE_BINARY_DIR}/httplib_include/httplib.h" COPYONLY)

file(GLOB_RECURSE QOD_QDRANT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(APPEND QOD_QDRANT_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/host/standalone/host_standalone.cpp")
add_library(qod_qdrant STATIC ${QOD_QDRANT_SOURCES})
# host/standalone first: its stand-ins are the host interface (protected_scan.hpp, node_hooks.hpp, ...).
target_include_directories(qod_qdrant PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/host/standalone" "${CMAKE_CURRENT_SOURCE_DIR}/host"
  "${CMAKE_CURRENT_SOURCE_DIR}/src" "${DUCKDB_INCLUDE_DIR}" PRIVATE "${CMAKE_BINARY_DIR}/httplib_include")
target_link_libraries(qod_qdrant PUBLIC ${DUCKDB_LIB} Threads::Threads ${CMAKE_DL_LIBS} OpenSSL::SSL OpenSSL::Crypto)
# Trust is only what the transport loads itself (known bundle paths, QOD_QDRANT_CA_FILE), never the macOS
# keychain, which httplib would otherwise link against Security and CoreFoundation for.
target_compile_definitions(qod_qdrant PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT CPPHTTPLIB_DISABLE_MACOSX_AUTOMATIC_ROOT_CERTIFICATES)
if(QOD_QDRANT_TESTING)
  target_compile_definitions(qod_qdrant PUBLIC QOD_QDRANT_TESTING)
endif()
if(MSVC)
  # DuckDB's headers make translation units with more sections than MSVC's default object format holds.
  target_compile_options(qod_qdrant PUBLIC /bigobj)
endif()
set(QOD_QDRANT_ASAN_FLAGS -fsanitize=address -fno-omit-frame-pointer)
if(QOD_QDRANT_ASAN)
  target_compile_options(qod_qdrant PRIVATE ${QOD_QDRANT_ASAN_FLAGS})
  target_link_options(qod_qdrant PUBLIC -fsanitize=address)
endif()

enable_testing()
get_filename_component(QOD_DUCKDB_LIB_DIR "${DUCKDB_LIB}" DIRECTORY)
set(QOD_QDRANT_TEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tests")
function(qod_qdrant_executable name source)
  add_executable(${name} ${source})
  target_link_libraries(${name} PRIVATE qod_qdrant)
  target_include_directories(${name} PRIVATE "${QOD_QDRANT_TEST_DIR}")
  set_target_properties(${name} PROPERTIES BUILD_RPATH "${QOD_DUCKDB_LIB_DIR}")
  if(QOD_QDRANT_ASAN)
    target_compile_options(${name} PRIVATE ${QOD_QDRANT_ASAN_FLAGS})
  endif()
endfunction()
file(GLOB QOD_QDRANT_UNIT_TESTS CONFIGURE_DEPENDS "${QOD_QDRANT_TEST_DIR}/*_test.cpp")
foreach(source IN LISTS QOD_QDRANT_UNIT_TESTS)
  get_filename_component(name "${source}" NAME_WE)
  qod_qdrant_executable(${name} "${source}")
  add_test(NAME ${name} COMMAND ${name} "${QOD_QDRANT_TEST_DIR}")
endforeach()
file(GLOB QOD_QDRANT_PROBES CONFIGURE_DEPENDS "${QOD_QDRANT_TEST_DIR}/*_probe.cpp")
foreach(source IN LISTS QOD_QDRANT_PROBES)
  get_filename_component(name "${source}" NAME_WE)
  qod_qdrant_executable(${name} "${source}")
endforeach()
# On Windows, pass -DBASH=<Git's bash.exe>: the first bash on PATH can be WSL's.
find_program(BASH bash REQUIRED)
file(GLOB QOD_QDRANT_SCRIPT_TESTS CONFIGURE_DEPENDS "${QOD_QDRANT_TEST_DIR}/*_test.sh")
foreach(script IN LISTS QOD_QDRANT_SCRIPT_TESTS)
  get_filename_component(name "${script}" NAME_WE)
  add_test(NAME ${name} COMMAND ${BASH} "${script}" "${QOD_QDRANT_TEST_DIR}" "${CMAKE_BINARY_DIR}")
endforeach()

# Windows has no rpath: every test finds duckdb.dll (next to duckdb.lib) through PATH.
if(WIN32)
  get_property(QOD_QDRANT_TESTS DIRECTORY PROPERTY TESTS)
  set_property(TEST ${QOD_QDRANT_TESTS} APPEND PROPERTY ENVIRONMENT_MODIFICATION
    "PATH=path_list_prepend:${QOD_DUCKDB_LIB_DIR}")
endif()
