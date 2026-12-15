cmake_minimum_required(VERSION 3.22)
project(OpenAMDM12Tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(CTest)

add_library(dm12_dsp STATIC
    ../dsp/Dm12Program.cpp
    ../dsp/Dm12Syx.cpp
    ../dsp/Dm12Engine.cpp
)
target_include_directories(dm12_dsp PUBLIC ../dsp)

if(MSVC)
    target_compile_options(dm12_dsp PRIVATE /O2 /W4)
else()
    target_compile_options(dm12_dsp PRIVATE -O2 -Wall -Wextra -Wshadow)
endif()

add_executable(gen_factory_bank ../tools/gen_factory_bank.cpp)
target_link_libraries(gen_factory_bank PRIVATE dm12_dsp)

add_executable(dm12_sysex_tests dm12_sysex_tests.cpp)
target_link_libraries(dm12_sysex_tests PRIVATE dm12_dsp)

add_executable(dm12_engine_tests dm12_engine_tests.cpp)
target_link_libraries(dm12_engine_tests PRIVATE dm12_dsp)

if(NOT MSVC)
    foreach(t gen_factory_bank dm12_sysex_tests dm12_engine_tests)
        target_compile_options(${t} PRIVATE -O2 -Wall -Wextra -Wshadow)
    endforeach()
endif()

add_test(NAME dm12_sysex_tests
         COMMAND dm12_sysex_tests "${CMAKE_CURRENT_SOURCE_DIR}/../presets/OpenAM_DM12_Factory.syx")
add_test(NAME dm12_engine_tests
         COMMAND dm12_engine_tests "${CMAKE_CURRENT_SOURCE_DIR}/../presets/OpenAM_DM12_Factory.syx")
