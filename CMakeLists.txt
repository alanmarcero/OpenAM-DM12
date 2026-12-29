# OpenAM-DM12: Clean-room 36-voice DeepMind 12-inspired VST3 / AU / LV2 / CLAP / Standalone Synthesizer (JUCE 8)
#   cmake -B build -DCMAKE_BUILD_TYPE=Release -DOPENAMDM12_JUCE_DIR=/path/to/JUCE
#   cmake --build build --config Release
cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "" FORCE)
    endif()
endif()
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8)
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" PLUGIN_VERSION LIMIT_COUNT 1)
string(STRIP "${PLUGIN_VERSION}" PLUGIN_VERSION)
project(OpenAMDM12 VERSION ${PLUGIN_VERSION} LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options($<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>>:/Zc:lambda>)

include(CTest)

# Pure C++17 DSP + SysEx core (zero JUCE dependency)
add_library(dm12_core STATIC
    dsp/Dm12Program.cpp
    dsp/Dm12Syx.cpp
    dsp/Dm12Engine.cpp
)
set_target_properties(dm12_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(dm12_core PUBLIC dsp)
if(MSVC)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(dm12_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2 /clang:-O3> /W4)
    else()
        target_compile_options(dm12_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> /W4)
    endif()
else()
    target_compile_options(dm12_core PRIVATE -O3 -Wall -Wextra -Wshadow)
endif()

option(OPENAMDM12_BUILD_TESTS "Build standalone C++17 SysEx & DSP unit tests" ON)
if(OPENAMDM12_BUILD_TESTS)
    add_executable(dm12_sysex_tests tests/dm12_sysex_tests.cpp)
    target_link_libraries(dm12_sysex_tests PRIVATE dm12_core)
    add_executable(dm12_engine_tests tests/dm12_engine_tests.cpp)
    target_link_libraries(dm12_engine_tests PRIVATE dm12_core)
    if(NOT MSVC)
        target_compile_options(dm12_sysex_tests PRIVATE -O2 -Wall -Wextra -Wshadow)
        target_compile_options(dm12_engine_tests PRIVATE -O2 -Wall -Wextra -Wshadow)
    endif()
    set(OPENAMDM12_BUNDLED_BANKS
        "${CMAKE_CURRENT_SOURCE_DIR}/presets/Alan_M_DM12_Bank_A.syx"
        "${CMAKE_CURRENT_SOURCE_DIR}/presets/OpenAM_DM12_Factory.syx"
        "${CMAKE_CURRENT_SOURCE_DIR}/presets/DM12_Synth_Wizards.syx"
        "${CMAKE_CURRENT_SOURCE_DIR}/presets/DM12_Retro_Electro.syx"
        "${CMAKE_CURRENT_SOURCE_DIR}/presets/AA1_DM12_Classic_Analog.syx"
    )
    add_test(NAME dm12_sysex_tests
             COMMAND dm12_sysex_tests ${OPENAMDM12_BUNDLED_BANKS})
    add_test(NAME dm12_engine_tests
             COMMAND dm12_engine_tests ${OPENAMDM12_BUNDLED_BANKS})
endif()

option(OPENAMDM12_BUILD_PLUGIN "Build JUCE 8 VST3 / AU / LV2 / CLAP / Standalone plugin" ON)
if(OPENAMDM12_BUILD_PLUGIN)
    option(OPENAMDM12_BUILD_CLAP "Build CLAP plugin format via clap-juce-extensions" ON)
    set(OPENAMDM12_CLAP_DIR "" CACHE PATH "Path to local clap-juce-extensions checkout (empty: FetchContent)")
    set(OPENAMDM12_ASIO_SDK_DIR "" CACHE PATH "Optional ASIO SDK root directory (Windows)")

    set(OPENAM_BUILD_CLAP "${OPENAMDM12_BUILD_CLAP}" CACHE BOOL "" FORCE)
    if(OPENAMDM12_CLAP_DIR)
        set(OPENAM_CLAP_DIR "${OPENAMDM12_CLAP_DIR}" CACHE PATH "" FORCE)
    endif()
    if(OPENAMDM12_ASIO_SDK_DIR)
        set(OPENAM_ASIO_SDK_DIR "${OPENAMDM12_ASIO_SDK_DIR}" CACHE PATH "" FORCE)
    endif()
    include(cmake/OpenAMSuite.cmake)

    set(OPENAMDM12_JUCE_DIR "" CACHE PATH "Path to local JUCE 8 checkout (empty: FetchContent from GitHub)")
    if(OPENAMDM12_JUCE_DIR)
        add_subdirectory(${OPENAMDM12_JUCE_DIR} juce)
    else()
        include(FetchContent)
        FetchContent_Declare(juce
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.9
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(juce)
    endif()

    set(OPENAMDM12_FORMATS VST3 Standalone)
    if(APPLE)
        list(APPEND OPENAMDM12_FORMATS AU)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND OPENAMDM12_FORMATS LV2)
    endif()

    juce_add_plugin(OpenAMDM12
        PRODUCT_NAME "OpenAM-DM12"
        COMPANY_NAME "Alan Marcero"
        BUNDLE_ID "com.alanmarcero.openamdm12"
        LV2URI "https://github.com/alanmarcero/OpenAM-DM12"
        PLUGIN_MANUFACTURER_CODE Amrc
        PLUGIN_CODE Dm12
        FORMATS ${OPENAMDM12_FORMATS}
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT TRUE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES Instrument Synth
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png"
        MICROPHONE_PERMISSION_ENABLED FALSE)

    juce_add_binary_data(OpenAMDM12Data SOURCES
        fonts/Michroma-Regular.ttf
        fonts/ArchivoSemiCondensed-Bold.ttf
        fonts/ArchivoCondensed-Bold.ttf
        fonts/Jost-Medium.ttf
        fonts/Jost-SemiBold.ttf
        fonts/JetBrainsMono-Medium.ttf
        fonts/OFL-Michroma.txt
        fonts/OFL-Archivo.txt
        fonts/OFL-Jost.txt
        fonts/OFL-JetBrainsMono.txt
        presets/Alan_M_DM12_Bank_A.syx
        presets/OpenAM_DM12_Factory.syx
        presets/DM12_Synth_Wizards.syx
        presets/DM12_Retro_Electro.syx
        presets/AA1_DM12_Classic_Analog.syx)

    set(OPENAMDM12_PLUGIN_SOURCES
        src/PluginProcessor.cpp
        src/PluginEditor.cpp
        src/ui/Dm12Look.cpp
        src/ui/Dm12Lcd.cpp
    )

    target_sources(OpenAMDM12 PRIVATE ${OPENAMDM12_PLUGIN_SOURCES})
    target_include_directories(OpenAMDM12 PRIVATE dsp src)

    if(NOT MSVC)
        set_source_files_properties(${OPENAMDM12_PLUGIN_SOURCES}
            src/suite/LowLatencyStandaloneApp.cpp
            PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wshadow")
    endif()

    target_compile_definitions(OpenAMDM12 PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_REPORT_APP_USAGE=0)

    set(OPENAMDM12_LTO_FLAGS juce::juce_recommended_lto_flags)
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(OpenAMDM12 PUBLIC $<$<NOT:$<CONFIG:Debug>>:/O2 /clang:-O3>)
        set(OPENAMDM12_LTO_FLAGS "")
    endif()

    target_link_libraries(OpenAMDM12
        PRIVATE
            dm12_core
            OpenAMDM12Data
            juce::juce_audio_utils
            $<$<PLATFORM_ID:Linux>:atomic>
        PUBLIC
            juce::juce_recommended_config_flags
            ${OPENAMDM12_LTO_FLAGS})

    openam_configure_audio_drivers(OpenAMDM12)
    openam_attach_low_latency_standalone(OpenAMDM12 "${CMAKE_CURRENT_SOURCE_DIR}/src/suite/LowLatencyStandaloneApp.cpp")
    openam_add_clap_target(OpenAMDM12 "com.alanmarcero.openamdm12" instrument synthesizer stereo)
    openam_sign_macos_bundles(OpenAMDM12)

    if(OPENAMDM12_BUILD_TESTS)
        juce_add_console_app(dm12_processor_tests PRODUCT_NAME "dm12_processor_tests")
        target_sources(dm12_processor_tests PRIVATE tests/dm12_processor_tests.cpp ${OPENAMDM12_PLUGIN_SOURCES})
        target_include_directories(dm12_processor_tests PRIVATE dsp src)
        if(NOT MSVC)
            set_source_files_properties(tests/dm12_processor_tests.cpp
                PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wshadow")
        endif()
        target_compile_definitions(dm12_processor_tests PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_REPORT_APP_USAGE=0
            JUCE_STANDALONE_APPLICATION=1
            JucePlugin_Build_Standalone=0
            JucePlugin_VersionString="${PLUGIN_VERSION}"
            JUCE_MODAL_LOOPS_PERMITTED=1)
        target_link_libraries(dm12_processor_tests PRIVATE
            dm12_core
            OpenAMDM12Data
            juce::juce_audio_utils
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags)
        add_test(NAME dm12_processor_tests
                 COMMAND dm12_processor_tests "${CMAKE_CURRENT_SOURCE_DIR}/presets/OpenAM_DM12_Factory.syx")
    endif()

    option(OPENAMDM12_SNAPSHOT "Build OpenAMDM12Shot deterministic snapshot & UI verification tool" OFF)
    if(OPENAMDM12_SNAPSHOT)
        juce_add_console_app(OpenAMDM12Shot PRODUCT_NAME "OpenAMDM12Shot")
        target_sources(OpenAMDM12Shot PRIVATE tools/snapshot.cpp ${OPENAMDM12_PLUGIN_SOURCES})
        target_include_directories(OpenAMDM12Shot PRIVATE dsp src)
        if(NOT MSVC)
            set_source_files_properties(tools/snapshot.cpp ${OPENAMDM12_PLUGIN_SOURCES}
                PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wshadow")
        endif()
        target_compile_definitions(OpenAMDM12Shot PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_REPORT_APP_USAGE=0
            JUCE_STANDALONE_APPLICATION=1
            JucePlugin_Build_Standalone=0
            JucePlugin_VersionString="${PLUGIN_VERSION}"
            JUCE_MODAL_LOOPS_PERMITTED=1)
        target_link_libraries(OpenAMDM12Shot PRIVATE
            dm12_core
            OpenAMDM12Data
            juce::juce_audio_utils
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags)
    endif()
endif()
