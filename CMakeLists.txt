cmake_minimum_required(VERSION 3.21)
project(miraOCR VERSION 2.0.0 LANGUAGES CXX)
find_package(Threads REQUIRED)

option(MIRAOCR_BUILD_EXAMPLES "Compila CLI e server web di esempio" ON)
option(MIRAOCR_BUILD_TESTS "Compila smoke test" ON)
option(MIRAOCR_BUILD_BENCHMARKS "Compila benchmark riproducibili" ON)

add_library(miraOCR STATIC miraOCR.cpp)
add_library(miraOCR::miraOCR ALIAS miraOCR)
target_compile_features(miraOCR PUBLIC cxx_std_17)
target_include_directories(miraOCR PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)
target_link_libraries(miraOCR PUBLIC Threads::Threads)

if(MIRAOCR_BUILD_EXAMPLES)
    add_executable(miraocr_scan examples/single_scan.cpp)
    target_link_libraries(miraocr_scan PRIVATE miraOCR::miraOCR)
    add_executable(miraocr_web examples/scan_server.cpp)
    target_link_libraries(miraocr_web PRIVATE miraOCR::miraOCR)
    if(WIN32)
        target_link_libraries(miraocr_web PRIVATE ws2_32)
    endif()
endif()

if(MIRAOCR_BUILD_BENCHMARKS)
    add_executable(miraocr_benchmark tools/benchmark.cpp)
    target_link_libraries(miraocr_benchmark PRIVATE miraOCR::miraOCR)
    add_executable(miraocr_qr_decode_benchmark tools/qr_decode_benchmark.cpp)
    target_compile_features(miraocr_qr_decode_benchmark PRIVATE cxx_std_17)
    target_include_directories(miraocr_qr_decode_benchmark PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_executable(miraocr_predictive_video_benchmark tools/predictive_video_benchmark.cpp)
    target_link_libraries(miraocr_predictive_video_benchmark PRIVATE miraOCR::miraOCR)
endif()

if(MIRAOCR_BUILD_TESTS)
    enable_testing()
    add_executable(miraocr_smoke tests/smoke.cpp)
    target_link_libraries(miraocr_smoke PRIVATE miraOCR::miraOCR)
    add_test(NAME miraocr_smoke COMMAND miraocr_smoke)

    add_executable(miraocr_linear_smoke tests/linear_smoke.cpp)
    target_compile_features(miraocr_linear_smoke PRIVATE cxx_std_17)
    target_include_directories(miraocr_linear_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME miraocr_linear_smoke COMMAND miraocr_linear_smoke)

    add_executable(miraocr_linear_photo_smoke tests/linear_photo_smoke.cpp)
    target_compile_features(miraocr_linear_photo_smoke PRIVATE cxx_std_17)
    target_include_directories(miraocr_linear_photo_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME miraocr_linear_photo_smoke COMMAND miraocr_linear_photo_smoke)

    add_executable(miraocr_qr_detect_smoke tests/qr_detect_smoke.cpp)
    target_compile_features(miraocr_qr_detect_smoke PRIVATE cxx_std_17)
    target_include_directories(miraocr_qr_detect_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME miraocr_qr_detect_smoke COMMAND miraocr_qr_detect_smoke)

    add_executable(miraocr_qr_decode_smoke tests/qr_decode_smoke.cpp)
    target_compile_features(miraocr_qr_decode_smoke PRIVATE cxx_std_17)
    target_include_directories(miraocr_qr_decode_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME miraocr_qr_decode_smoke COMMAND miraocr_qr_decode_smoke)

    add_executable(miraocr_frame_prediction_smoke tests/frame_prediction_smoke.cpp)
    target_compile_features(miraocr_frame_prediction_smoke PRIVATE cxx_std_17)
    target_include_directories(miraocr_frame_prediction_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME miraocr_frame_prediction_smoke COMMAND miraocr_frame_prediction_smoke)

    add_executable(miraocr_predictive_session_smoke tests/predictive_session_smoke.cpp)
    target_link_libraries(miraocr_predictive_session_smoke PRIVATE miraOCR::miraOCR)
    add_test(NAME miraocr_predictive_session_smoke COMMAND miraocr_predictive_session_smoke)

    add_executable(miraocr_parallel_worker_smoke tests/parallel_worker_smoke.cpp)
    target_compile_features(miraocr_parallel_worker_smoke PRIVATE cxx_std_17)
    target_include_directories(miraocr_parallel_worker_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(miraocr_parallel_worker_smoke PRIVATE Threads::Threads)
    add_test(NAME miraocr_parallel_worker_smoke COMMAND miraocr_parallel_worker_smoke)
endif()

# Gli eseguibili MinGW della demo includono il runtime GCC/C++ staticamente.
# Rimangono soltanto le DLL di sistema Windows (es. KERNEL32 e WS2_32).
if(MINGW)
    foreach(miraocr_target miraocr_scan miraocr_web miraocr_smoke miraocr_linear_smoke
                           miraocr_linear_photo_smoke
                           miraocr_qr_detect_smoke miraocr_qr_decode_smoke miraocr_frame_prediction_smoke
                           miraocr_predictive_session_smoke miraocr_parallel_worker_smoke
                           miraocr_benchmark miraocr_qr_decode_benchmark
                           miraocr_predictive_video_benchmark)
        if(TARGET ${miraocr_target})
            target_link_options(${miraocr_target} PRIVATE -static -static-libgcc -static-libstdc++)
        endif()
    endforeach()
endif()
