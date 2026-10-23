cmake_minimum_required(VERSION 3.22)

project(BassModel VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 9.0.3
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

# ---- NeuralAmpModelerCore (git submodule), built once and shared by plugin + tests ----
set(NAM_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/NeuralAmpModelerCore")
if(NOT EXISTS "${NAM_CORE_DIR}/NAM/dsp.h" OR NOT EXISTS "${NAM_CORE_DIR}/Dependencies/eigen/Eigen")
    message(FATAL_ERROR "NAM Core missing. Run: git submodule update --init --recursive")
endif()

file(GLOB NAM_SOURCES
    "${NAM_CORE_DIR}/NAM/*.cpp"
    "${NAM_CORE_DIR}/NAM/wavenet/*.cpp")

# NAM registers its architectures with static initialisers. The linker drops unreferenced objects from static
# libraries, which loses them ("No config parser registered for architecture"). So NAM is an OBJECT library whose
# objects are linked straight into each final binary, and nam_headers carries just its usage requirements.
add_library(nam_headers INTERFACE)
target_compile_features(nam_headers INTERFACE cxx_std_20)
target_include_directories(nam_headers SYSTEM INTERFACE
    "${NAM_CORE_DIR}"
    "${NAM_CORE_DIR}/Dependencies/eigen"
    "${NAM_CORE_DIR}/Dependencies/nlohmann"
    "${NAM_CORE_DIR}/Dependencies/AudioDSPTools/dsp")
# Must match between NAM and everything that includes its headers.
target_compile_definitions(nam_headers INTERFACE NAM_SAMPLE_FLOAT NAM_ENABLE_A2_FAST)
# AVX2 cuts NAM's CPU substantially (see BassModelBench). It's set here rather than only on nam_core because
# Eigen's alignment and allocator choice depend on the SIMD level, so every file that includes Eigen must agree.
if(MSVC)
    target_compile_options(nam_headers INTERFACE /arch:AVX2)
endif()

add_library(nam_core OBJECT ${NAM_SOURCES})
target_link_libraries(nam_core PUBLIC nam_headers)
if(WIN32)
    target_compile_definitions(nam_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
if(MSVC)
    target_compile_options(nam_core PRIVATE /bigobj /MP)
endif()

# ---- Sources shared by the plugin and the tests -------------------------------
set(BASSMODEL_SOURCES
    Source/NamModel.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

set(BASSMODEL_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

# ---- Plugin ------------------------------------------------------------------
juce_add_plugin(BassModel
    COMPANY_NAME "BassModel"
    PLUGIN_MANUFACTURER_CODE Bsmd
    PLUGIN_CODE Bsm1
    FORMATS VST3 Standalone
    PRODUCT_NAME "Bass Model"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(BassModel PRIVATE ${BASSMODEL_SOURCES})
target_compile_definitions(BassModel PUBLIC ${BASSMODEL_DEFINITIONS})
if(MSVC)
    target_compile_options(BassModel PRIVATE /bigobj)
endif()

target_link_libraries(BassModel
    PRIVATE
        nam_headers
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags)

# JUCE compiles BassModel into a static "SharedCode" library that each format links, so NAM's objects
# must go into the format binaries themselves (see nam_core above).
foreach(format_target BassModel_VST3 BassModel_Standalone)
    target_link_libraries(${format_target} PRIVATE nam_core)
endforeach()

# ---- Headless tests ----------------------------------------------------------
juce_add_console_app(BassModelTests PRODUCT_NAME "BassModelTests")

target_sources(BassModelTests PRIVATE
    ${BASSMODEL_SOURCES}
    Tests/AllocationTracker.cpp
    Tests/BassModelTests.cpp)
# Latency truth + synthetic-model seam (N1).
target_sources(BassModelTests PRIVATE Tests/LatencyTests.cpp)
target_include_directories(BassModelTests PRIVATE Source)
target_compile_definitions(BassModelTests PRIVATE
    ${BASSMODEL_DEFINITIONS}
    BASSMODEL_EXAMPLE_MODELS="${NAM_CORE_DIR}/example_models"
    # End-to-end test hosts the shipped VST3, which catches linkage problems unit tests can't see.
    JUCE_PLUGINHOST_VST3=1
    BASSMODEL_VST3_PATH="$<TARGET_GENEX_EVAL:BassModel_VST3,$<TARGET_PROPERTY:BassModel_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
add_dependencies(BassModelTests BassModel_VST3)
if(MSVC)
    target_compile_options(BassModelTests PRIVATE /bigobj)
endif()

target_link_libraries(BassModelTests
    PRIVATE
        nam_core
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags)

# ---- ASIO (Windows) ----------------------------------------------------------
# JUCE bundles Steinberg's ASIO SDK headers (dual Steinberg/GPLv3 licence; we use them under GPLv3). JUCE compiles its
# modules once into the BassModel SharedCode library; the linker drops the unused ASIO backend from the VST3. The tests get
# the same flag, and also check the shipped Standalone binary.
if(WIN32)
    target_compile_definitions(BassModel PUBLIC JUCE_ASIO=1)
    target_sources(BassModelTests PRIVATE Tests/AsioTests.cpp)
    target_compile_definitions(BassModelTests PRIVATE
        JUCE_ASIO=1
        BASSMODEL_STANDALONE_PATH="$<TARGET_FILE:BassModel_Standalone>")
    add_dependencies(BassModelTests BassModel_Standalone)
endif()

enable_testing()
add_test(NAME BassModelTests COMMAND BassModelTests)

# ---- CPU benchmark (not a gate; run with ./build.ps1 -Bench) -----------------
juce_add_console_app(BassModelBench PRODUCT_NAME "BassModelBench")
target_sources(BassModelBench PRIVATE Source/NamModel.cpp Tests/BassModelBench.cpp)
target_include_directories(BassModelBench PRIVATE Source)
target_compile_definitions(BassModelBench PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    BASSMODEL_EXAMPLE_MODELS="${NAM_CORE_DIR}/example_models")
if(MSVC)
    target_compile_options(BassModelBench PRIVATE /bigobj)
endif()
target_link_libraries(BassModelBench
    PRIVATE
        nam_core
        juce::juce_core
    PUBLIC
        juce::juce_recommended_config_flags)
