cmake_minimum_required(VERSION 3.16)
project(neonqr VERSION 1.0.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(NEONQR_NATIVE_SIMD "Enable native CPU SIMD instructions (-march=native / AVX2 / NEON)" ON)
option(NEONQR_BUILD_TESTS "Build unit and integration tests" ON)
option(NEONQR_BUILD_BENCHMARKS "Build benchmark suite vs ZXing-C++ and ZBar" ON)

set(NEONQR_SOURCES
    src/simd_ops.cpp
    src/finder_detector.cpp
    src/geometry.cpp
    src/equalizer.cpp
    src/qr_decoder.cpp
    src/scanner.cpp
    src/multiframe_scanner.cpp
    src/c_api.cpp
)

add_library(neonqr_static STATIC ${NEONQR_SOURCES})
add_library(neonqr SHARED ${NEONQR_SOURCES})

foreach(tgt neonqr_static neonqr)
    target_include_directories(${tgt}
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_compile_options(${tgt} PRIVATE
        -Wall -Wextra -Wpedantic
        $<$<CONFIG:Release>:-O3 -ffast-math -fno-finite-math-only>
    )
    if(NEONQR_NATIVE_SIMD)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
            target_compile_options(${tgt} PRIVATE -march=native)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
            target_compile_options(${tgt} PRIVATE -O3)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm")
            target_compile_options(${tgt} PRIVATE -mfpu=neon)
        endif()
    endif()
endforeach()

set_target_properties(neonqr_static PROPERTIES OUTPUT_NAME neonqr)
set_target_properties(neonqr PROPERTIES OUTPUT_NAME neonqr VERSION ${PROJECT_VERSION} SOVERSION 1)

if(NEONQR_BUILD_TESTS)
    enable_testing()

    find_library(QRENCODE_LIB qrencode)
    if(QRENCODE_LIB)
        add_executable(test_rs_and_tables tests/test_rs_and_tables.cpp)
        target_link_libraries(test_rs_and_tables PRIVATE neonqr_static ${QRENCODE_LIB})
        target_include_directories(test_rs_and_tables PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        add_test(NAME test_rs_and_tables COMMAND test_rs_and_tables)

        if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_scanner.cpp)
            add_executable(test_scanner tests/test_scanner.cpp)
            target_link_libraries(test_scanner PRIVATE neonqr_static ${QRENCODE_LIB})
            target_include_directories(test_scanner PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            add_test(NAME test_scanner COMMAND test_scanner)
        endif()

        if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_modes_and_multi.cpp)
            add_executable(test_modes_and_multi tests/test_modes_and_multi.cpp)
            target_link_libraries(test_modes_and_multi PRIVATE neonqr_static ${QRENCODE_LIB})
            target_include_directories(test_modes_and_multi PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            add_test(NAME test_modes_and_multi COMMAND test_modes_and_multi)
        endif()
    endif()
endif()

if(NEONQR_BUILD_BENCHMARKS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/bench_suite.cpp)
    find_library(QRENCODE_LIB qrencode)
    find_library(ZXING_LIB ZXing)
    find_library(ZBAR_LIB zbar)
    if(QRENCODE_LIB AND ZXING_LIB AND ZBAR_LIB)
        add_executable(bench_suite benchmarks/bench_suite.cpp)
        target_link_libraries(bench_suite PRIVATE neonqr_static ${QRENCODE_LIB} ${ZXING_LIB} ${ZBAR_LIB})
        target_include_directories(bench_suite PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_options(bench_suite PRIVATE -O3)
    endif()
endif()
