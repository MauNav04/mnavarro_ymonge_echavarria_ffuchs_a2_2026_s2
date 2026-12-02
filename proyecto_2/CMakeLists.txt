cmake_minimum_required(VERSION 3.16)
project(sobel_dlp_framework LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Imagen seleccionada para los targets `run_seq`, `run_simd`, `run_gpu`, `run_fpga`
set(INPUT_IMAGE "neon_city_4k.jpg" CACHE STRING "Nombre de imagen en images/input/ (o ruta completa)")

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

include(CheckCXXCompilerFlag)

# En Windows (MinGW), enlazar runtime C++ de forma estatica para ejecutables portables
if(MINGW)
    add_link_options(-static-libgcc -static-libstdc++)
endif()

add_library(sobel_core STATIC
    src/image_rgba.cpp
    src/secuencial/sobel_sequential.cpp
)

target_include_directories(sobel_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(WIN32)
    # Windows Imaging Component (WIC) para decodificacion nativa JPG/PNG/BMP y PNG comprimido
    target_link_libraries(sobel_core PUBLIC ole32 windowscodecs)
endif()

add_library(sobel_gpu_lib STATIC
    src/gpu/opencl_loader.cpp
    src/gpu/sobel_gpu.cpp
)

target_include_directories(sobel_gpu_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src/gpu
)

target_link_libraries(sobel_gpu_lib PUBLIC
    sobel_core
    $<$<NOT:$<BOOL:${WIN32}>>:dl>
)

add_library(sobel_simd_core STATIC
    src/simd/sobel_simd.cpp
)

target_link_libraries(sobel_simd_core PUBLIC sobel_core)

if(MSVC)
    target_compile_options(sobel_simd_core PRIVATE /arch:AVX2)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64|i.86")
    check_cxx_compiler_flag("-mavx2" COMPILER_SUPPORTS_AVX2)
    if(COMPILER_SUPPORTS_AVX2)
        target_compile_options(sobel_simd_core PRIVATE -mavx2)
    endif()
endif()

add_library(sobel_fpga_lib STATIC
    src/fpga/sobel_fpga.cpp
)

target_link_libraries(sobel_fpga_lib PUBLIC
    sobel_core
    $<$<BOOL:${WIN32}>:ws2_32>
)

# ----------------------------------------------------------------------------
# Ejecutables principales
# ----------------------------------------------------------------------------
add_executable(sobel_seq  src/secuencial/main.cpp)
target_link_libraries(sobel_seq PRIVATE sobel_core)

add_executable(sobel_simd src/simd/main_simd.cpp)
target_link_libraries(sobel_simd PRIVATE sobel_simd_core)

add_executable(sobel_gpu  src/gpu/main_gpu.cpp)
target_link_libraries(sobel_gpu PRIVATE sobel_gpu_lib sobel_simd_core)

add_executable(sobel_fpga src/fpga/main_fpga.cpp)
target_link_libraries(sobel_fpga PRIVATE sobel_fpga_lib sobel_simd_core)

# ----------------------------------------------------------------------------
# Pruebas unitarias (CTest)
# ----------------------------------------------------------------------------
enable_testing()

add_executable(test_sobel_sequential tests/test_sobel_sequential.cpp)
target_link_libraries(test_sobel_sequential PRIVATE sobel_core)
add_test(NAME sobel_sequential_unit_tests COMMAND test_sobel_sequential)

add_executable(test_sobel_simd tests/test_sobel_simd.cpp)
target_link_libraries(test_sobel_simd PRIVATE sobel_simd_core)
add_test(NAME sobel_simd_unit_tests COMMAND test_sobel_simd)

add_executable(test_sobel_gpu tests/test_sobel_gpu.cpp)
target_link_libraries(test_sobel_gpu PRIVATE sobel_gpu_lib)
add_test(NAME sobel_gpu_unit_tests COMMAND test_sobel_gpu)

add_test(NAME sobel_fpga_halo_tiling_mock COMMAND sobel_fpga --mock-tile-test)

# ----------------------------------------------------------------------------
# Targets de ejecucion directa desde proyecto_2/ (con limpieza por backend)
#   Ejemplo:
#     cmake --preset windows
#     cmake --build build -j
#     cmake -B build -DINPUT_IMAGE=neon_city_4k.jpg
#     cmake --build build --target run_simd
# ----------------------------------------------------------------------------
add_custom_target(run_seq
    COMMAND $<TARGET_FILE:sobel_seq> --input "${INPUT_IMAGE}"
    DEPENDS sobel_seq
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Ejecutando Sobel Secuencial sobre '${INPUT_IMAGE}' -> images/output/ y metricas/seq/"
)

add_custom_target(run_simd
    COMMAND $<TARGET_FILE:sobel_simd> --input "${INPUT_IMAGE}"
    DEPENDS sobel_simd
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Ejecutando Sobel SIMD sobre '${INPUT_IMAGE}' -> images/output/ y metricas/simd/"
)

add_custom_target(run_gpu
    COMMAND $<TARGET_FILE:sobel_gpu> --input "${INPUT_IMAGE}"
    DEPENDS sobel_gpu
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Ejecutando Sobel GPU OpenCL sobre '${INPUT_IMAGE}' -> images/output/ y metricas/gpu/"
)

add_custom_target(run_fpga
    COMMAND $<TARGET_FILE:sobel_fpga> --input "${INPUT_IMAGE}"
    DEPENDS sobel_fpga
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Ejecutando Sobel FPGA DE1-SoC sobre '${INPUT_IMAGE}' -> images/output/ y metricas/fpga/"
)

add_custom_target(benchmark_seq
    COMMAND $<TARGET_FILE:sobel_seq> --csv metricas/seq/benchmark_seq.csv
    DEPENDS sobel_seq
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Benchmark Secuencial (512, 1080p, 4K) -> metricas/seq/benchmark_seq.csv"
)

add_custom_target(benchmark_simd
    COMMAND $<TARGET_FILE:sobel_simd> --csv metricas/simd/benchmark_simd.csv
    DEPENDS sobel_simd
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Benchmark SIMD (512, 1080p, 4K) -> metricas/simd/benchmark_simd.csv"
)

add_custom_target(benchmark_gpu
    COMMAND $<TARGET_FILE:sobel_gpu> --benchmark --csv metricas/gpu/benchmark_gpu
    DEPENDS sobel_gpu
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Benchmark GPU+CPU (512, 1080p, 4K) -> metricas/gpu/benchmark_gpu_*.csv"
)

add_custom_target(benchmark_fpga
    COMMAND $<TARGET_FILE:sobel_fpga> --benchmark --csv metricas/fpga/benchmark_fpga.csv
    DEPENDS sobel_fpga
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Benchmark FPGA DE1-SoC -> metricas/fpga/benchmark_fpga.csv"
)

add_custom_target(validate_gpu
    COMMAND $<TARGET_FILE:sobel_gpu> --validate
    DEPENDS sobel_gpu
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Validacion bit a bit Seq vs SIMD vs GPU (42 checks)"
)

add_custom_target(validate_fpga
    COMMAND $<TARGET_FILE:sobel_fpga> --validate
    DEPENDS sobel_fpga
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Validacion bit a bit Seq vs FPGA DE1-SoC (14 checks)"
)

add_custom_target(plot_metrics
    COMMAND python ${CMAKE_CURRENT_SOURCE_DIR}/scripts/plot_metrics.py --root ${CMAKE_CURRENT_SOURCE_DIR}
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Generando graficas comparativas IEEE en metricas/graficas/ a partir de metricas/"
)

add_custom_target(clean_artifacts
    COMMAND ${CMAKE_COMMAND} -DROOT_DIR=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/clean_artifacts.cmake
    COMMENT "Limpiando todas las imagenes en images/output/ y CSVs en metricas/"
)
