cmake_minimum_required(VERSION 3.22)

# The one source of the version: the plugin and app version resources, the release artefact names
# (tools/package.ps1 reads build/<config>/umbriel-version.txt), the installer and the versioned fixtures.
project(UmbrielBass VERSION 0.1.0 LANGUAGES C CXX)
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/umbriel-version.txt" CONTENT "${PROJECT_VERSION}\n")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- Sanitizer builds (Linux CI, clang) ---------------------------------------
# UMBRIEL_SANITIZE=asan-ubsan: AddressSanitizer + UndefinedBehaviorSanitizer, halting on the first error.
# UMBRIEL_SANITIZE=rtsan: RealtimeSanitizer; UMBRIEL_RTSAN makes the tests' alloc_tracker sections real-time contexts.
# Set before JUCE so every target gets it, including JUCE's VST3 helper, which loads the instrumented plugin at build time.
set(UMBRIEL_SANITIZE "" CACHE STRING "Sanitizer build (clang): empty, asan-ubsan or rtsan")
if(UMBRIEL_SANITIZE STREQUAL "asan-ubsan")
    # nonnull-attribute stays recoverable only so tools/ubsan-suppressions.txt can excuse JUCE's zero-byte memcpy (UBSan
    # honours suppressions for recoverable checks only); CI's UBSAN_OPTIONS halt_on_error=1 still stops on any other.
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize-recover=nonnull-attribute
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
elseif(UMBRIEL_SANITIZE STREQUAL "rtsan")
    add_compile_options(-fsanitize=realtime -fno-omit-frame-pointer)
    add_link_options(-fsanitize=realtime)
    add_compile_definitions(UMBRIEL_RTSAN=1)
elseif(NOT UMBRIEL_SANITIZE STREQUAL "")
    message(FATAL_ERROR "Unknown UMBRIEL_SANITIZE '${UMBRIEL_SANITIZE}' (expected asan-ubsan or rtsan)")
endif()

include(FetchContent)
# The patch frees the BSTR that JUCE's Windows accessibility events leak (see the script); drop it once a JUCE
# release has the fix.
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 9.0.3
    GIT_SHALLOW ON
    PATCH_COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/patches/juce.cmake")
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
# AVX2 cuts NAM's CPU substantially (see UmbrielBassBench). It's set here rather than only on nam_core because
# Eigen's alignment and allocator choice depend on the SIMD level, so every file that includes Eigen must agree.
if(MSVC)
    target_compile_options(nam_headers INTERFACE /arch:AVX2)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    target_compile_options(nam_headers INTERFACE -mavx2 -mfma)
endif()

add_library(nam_core OBJECT ${NAM_SOURCES})
target_link_libraries(nam_core PUBLIC nam_headers)
# Its objects also go into the VST3, a shared library on Linux/macOS, so they must be position-independent.
set_target_properties(nam_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(WIN32)
    target_compile_definitions(nam_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
if(MSVC)
    target_compile_options(nam_core PRIVATE /bigobj /MP)
endif()

# ---- Sources shared by the plugin and the tests -------------------------------
set(UMBRIEL_SOURCES
    Source/NamModel.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)
# Engine: fixed internal rate, boundary resampler, crossfaded slot swaps (N4).
list(APPEND UMBRIEL_SOURCES Source/engine/Engine.cpp Source/engine/ModelSlot.cpp)

# State v1 (N5): parameter registry, session schema + migrations, rig JSON.
list(APPEND UMBRIEL_SOURCES Source/state/SessionState.cpp Source/state/Rig.cpp)

set(UMBRIEL_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

# ---- Plugin ------------------------------------------------------------------
# The plugin codes and BUNDLE_ID (also the future CLAP ID) freeze at the first public binary: hosts use them to
# identify the plugin in saved sessions, so changing them afterwards orphans users' projects.
juce_add_plugin(UmbrielBass
    COMPANY_NAME "Umbriel Audio"
    PLUGIN_MANUFACTURER_CODE Umbr
    PLUGIN_CODE Umb1
    BUNDLE_ID com.umbrielaudio.umbriel-bass
    FORMATS VST3 Standalone
    PRODUCT_NAME "Umbriel Bass"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icons/umbriel-bass-512.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icons/umbriel-bass-16.png"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(UmbrielBass PRIVATE ${UMBRIEL_SOURCES})
target_compile_definitions(UmbrielBass PUBLIC ${UMBRIEL_DEFINITIONS})
if(MSVC)
    target_compile_options(UmbrielBass PRIVATE /bigobj)
endif()

target_link_libraries(UmbrielBass
    PRIVATE
        nam_headers
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags)

# JUCE compiles UmbrielBass into a static "SharedCode" library that each format links, so NAM's objects
# must go into the format binaries themselves (see nam_core above).
foreach(format_target UmbrielBass_VST3 UmbrielBass_Standalone)
    target_link_libraries(${format_target} PRIVATE nam_core)
endforeach()

# Sanitizer builds: the sanitizer runtime is linked into the host executable, so the VST3 has to leave its symbols
# undefined (-z undefs overrides the -Wl,--no-undefined that juce_add_plugin adds on Linux). RTSan also links the test
# host with --export-dynamic, which would bind the plugin's (default-visibility) NAM symbols to the host's own NAM copy;
# -Bsymbolic keeps the plugin bound to its own definitions.
if(UMBRIEL_SANITIZE AND NOT MSVC)
    target_link_options(UmbrielBass_VST3 PRIVATE -Wl,-z,undefs -Wl,-Bsymbolic)
endif()

# ---- Headless tests ----------------------------------------------------------
juce_add_console_app(UmbrielBassTests PRODUCT_NAME "UmbrielBassTests")

target_sources(UmbrielBassTests PRIVATE
    ${UMBRIEL_SOURCES}
    Tests/AllocationTracker.cpp
    Tests/UmbrielBassTests.cpp)
# Latency truth + synthetic-model seam (N1).
target_sources(UmbrielBassTests PRIVATE Tests/LatencyTests.cpp)
# DSP block library, header-only in Source/dsp (N6).
target_sources(UmbrielBassTests PRIVATE Tests/DspTests.cpp)
# Engine: constant latency, anti-aliasing, lock-free swaps (N4).
target_sources(UmbrielBassTests PRIVATE Tests/EngineTests.cpp)
# Compressor engine, Comp and Low Glue, header-only in Source/dsp (N7).
target_sources(UmbrielBassTests PRIVATE Tests/CompressorTests.cpp)
# Bass EQ, header-only in Source/dsp/BassEq.h (N8).
target_sources(UmbrielBassTests PRIVATE Tests/BassEqTests.cpp)
target_include_directories(UmbrielBassTests PRIVATE Source)
target_compile_definitions(UmbrielBassTests PRIVATE
    ${UMBRIEL_DEFINITIONS}
    UMBRIEL_EXAMPLE_MODELS="${NAM_CORE_DIR}/example_models"
    # End-to-end test hosts the shipped VST3, which catches linkage problems unit tests can't see.
    JUCE_PLUGINHOST_VST3=1
    UMBRIEL_VST3_PATH="$<TARGET_GENEX_EVAL:UmbrielBass_VST3,$<TARGET_PROPERTY:UmbrielBass_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
add_dependencies(UmbrielBassTests UmbrielBass_VST3)
if(MSVC)
    target_compile_options(UmbrielBassTests PRIVATE /bigobj)
endif()

target_link_libraries(UmbrielBassTests
    PRIVATE
        nam_core
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags)

# ---- State v1 (N5) -----------------------------------------------------------
# juce::SHA256 hashes model files for session references.
target_link_libraries(UmbrielBass PRIVATE juce::juce_cryptography)
target_link_libraries(UmbrielBassTests PRIVATE juce::juce_cryptography)
target_sources(UmbrielBassTests PRIVATE Tests/StateV1Tests.cpp)
target_compile_definitions(UmbrielBassTests PRIVATE
    UMBRIEL_STATE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/Tests/fixtures/state")

# ---- Gate + tuner (N9) ---------------------------------------------------------
# Gate.h is header-only; the tuner is compiled into the plugin too, ready for the engine to wire up.
target_sources(UmbrielBass PRIVATE Source/analysis/Tuner.cpp)
target_sources(UmbrielBassTests PRIVATE Source/analysis/Tuner.cpp Tests/GateTests.cpp Tests/TunerTests.cpp)

# ---- ASIO (Windows) ----------------------------------------------------------
# JUCE bundles Steinberg's ASIO SDK headers (dual Steinberg/GPLv3 licence; we use them under GPLv3). JUCE compiles its
# modules once into the UmbrielBass SharedCode library; the linker drops the unused ASIO backend from the VST3. The tests get
# the same flag, and also check the shipped Standalone binary.
if(WIN32)
    target_compile_definitions(UmbrielBass PUBLIC JUCE_ASIO=1)
    target_sources(UmbrielBassTests PRIVATE Tests/AsioTests.cpp)
    target_compile_definitions(UmbrielBassTests PRIVATE
        JUCE_ASIO=1
        UMBRIEL_STANDALONE_PATH="$<TARGET_FILE:UmbrielBass_Standalone>")
    add_dependencies(UmbrielBassTests UmbrielBass_Standalone)
endif()

# ---- CLAP (N26) --------------------------------------------------------------
# JUCE 9.0.3 has no native CLAP format, so the CLAP comes from free-audio/clap-juce-extensions (MIT; it brings the
# MIT clap and clap-helpers submodules). Its last release tag (0.26.0, 2022) predates JUCE 8/9 support, so it's
# pinned to a commit on main that includes "JUCE 9 support" (#178). The patch fixes two CLAP spec violations that
# clap-validator reports (see the script); drop it once upstream has equivalent fixes.
FetchContent_Declare(clap_juce_extensions
    GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
    GIT_TAG 7adee3a1bd4684d4caa5601100e364abccff4b4d
    PATCH_COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/patches/clap-juce-extensions.cmake")
FetchContent_MakeAvailable(clap_juce_extensions)

# Mono or stereo in/out (see isBusesLayoutSupported); the default layout is mono in, stereo out.
clap_juce_extensions_plugin(TARGET UmbrielBass
    CLAP_ID "com.umbrielaudio.umbriel-bass"
    CLAP_FEATURES audio-effect mono stereo)

# The CLAP is a final binary like the VST3 and Standalone, so it needs NAM's objects directly (see nam_core).
target_link_libraries(UmbrielBass_CLAP PRIVATE nam_core)
if(UMBRIEL_SANITIZE AND NOT MSVC)
    target_link_options(UmbrielBass_CLAP PRIVATE -Wl,-z,undefs -Wl,-Bsymbolic)
endif()
if(MSVC)
    target_compile_options(UmbrielBass_CLAP PRIVATE /bigobj)
endif()

# The tests host the shipped CLAP (Tests/ClapTests.cpp) with a minimal CLAP host built on the clap headers.
# Windows only for now: the Linux sanitizer job doesn't build or host the CLAP yet.
if(WIN32)
    target_sources(UmbrielBassTests PRIVATE Tests/ClapTests.cpp)
    target_link_libraries(UmbrielBassTests PRIVATE clap)
    target_compile_definitions(UmbrielBassTests PRIVATE UMBRIEL_CLAP_PATH="$<TARGET_FILE:UmbrielBass_CLAP>")
    add_dependencies(UmbrielBassTests UmbrielBass_CLAP)
endif()

enable_testing()
add_test(NAME UmbrielBassTests COMMAND UmbrielBassTests)

# ---- CPU benchmark (not a gate; run with ./build.ps1 -Bench) -----------------
juce_add_console_app(UmbrielBassBench PRODUCT_NAME "UmbrielBassBench")
target_sources(UmbrielBassBench PRIVATE Source/NamModel.cpp Tests/UmbrielBassBench.cpp)
target_include_directories(UmbrielBassBench PRIVATE Source)
target_compile_definitions(UmbrielBassBench PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    UMBRIEL_EXAMPLE_MODELS="${NAM_CORE_DIR}/example_models")
if(MSVC)
    target_compile_options(UmbrielBassBench PRIVATE /bigobj)
endif()
target_link_libraries(UmbrielBassBench
    PRIVATE
        nam_core
        juce::juce_core
    PUBLIC
        juce::juce_recommended_config_flags)

# ---- Alignment utility (N12): offline probe + phase fit, off the audio thread -----
target_sources(UmbrielBassTests PRIVATE Source/analysis/Alignment.cpp Tests/AlignmentTests.cpp)

# ---- UI technology spike (N17): never shipped -----------------------------------
# A separate plugin (own codes and name, never a release artefact) with a WebView editor and a token-driven native
# editor, switchable at runtime, plus a Windows-only test host (Tests/UiSpikeTests.cpp). See docs/ui-spike-results.md.
# The sonar feed is header-only (Source/spike/SonarFeed.h) and its real-time test runs in UmbrielBassTests everywhere.
target_sources(UmbrielBassTests PRIVATE Tests/UiSpikeFeedTests.cpp)

if(WIN32)
    option(UMBRIEL_UI_SPIKE "Build the UI technology spike (UmbrielUiSpike + UmbrielUiSpikeTests); never shipped" ON)
else()
    set(UMBRIEL_UI_SPIKE OFF) # the web editor would need WebKitGTK; the spike is measured on Windows
endif()

if(UMBRIEL_UI_SPIKE)
    # JUCE 9.0.3 needs the WebView2 SDK (headers + WebView2LoaderStatic.lib) from NuGet, which CMake can't fetch as a
    # package. Pinned to the version JUCE's own FindWebView2.cmake recommends, verified by hash. BSD-3-Clause.
    set(UMBRIEL_WEBVIEW2_VERSION 1.0.3485.44)
    set(UMBRIEL_WEBVIEW2_SHA256 bc09150b179246ac90189649b13be8e6b11b3ac200e817e18df106e1f3cf489e)
    set(webview2_dir "${CMAKE_BINARY_DIR}/_deps/webview2/Microsoft.Web.WebView2.${UMBRIEL_WEBVIEW2_VERSION}")
    if(NOT EXISTS "${webview2_dir}/build/native/include/WebView2.h")
        set(webview2_package "${CMAKE_BINARY_DIR}/_deps/webview2/Microsoft.Web.WebView2.${UMBRIEL_WEBVIEW2_VERSION}.nupkg")
        file(DOWNLOAD "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/${UMBRIEL_WEBVIEW2_VERSION}"
            "${webview2_package}"
            EXPECTED_HASH SHA256=${UMBRIEL_WEBVIEW2_SHA256}
            TLS_VERIFY ON)
        file(ARCHIVE_EXTRACT INPUT "${webview2_package}" DESTINATION "${webview2_dir}")
    endif()
    add_library(umbriel_webview2 INTERFACE)
    target_include_directories(umbriel_webview2 SYSTEM INTERFACE "${webview2_dir}/build/native/include")
    target_link_libraries(umbriel_webview2 INTERFACE "${webview2_dir}/build/native/x64/WebView2LoaderStatic.lib")

    # Embedded web assets. JUCE's bridge (a prebuilt ES module) is served from the pinned JUCE tree: no npm step.
    juce_add_binary_data(UmbrielUiSpikeWeb
        HEADER_NAME SpikeWebAssets.h
        NAMESPACE SpikeWebAssets
        SOURCES
            Source/spike/web/index.html
            Source/spike/web/app.js
            Source/spike/web/app.css
            "${juce_SOURCE_DIR}/modules/juce_gui_extra/native/typescript/webview-interop/dist/index.js")

    set(UMBRIEL_SPIKE_SOURCES
        Source/spike/SpikeProcessor.cpp
        Source/spike/SpikeEditor.cpp
        Source/spike/NativePanel.cpp
        Source/spike/WebPanel.cpp)
    set(UMBRIEL_SPIKE_DEFINITIONS
        JUCE_WEB_BROWSER=1
        JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0)

    juce_add_plugin(UmbrielUiSpike
        COMPANY_NAME "Umbriel Audio"
        PLUGIN_MANUFACTURER_CODE Umbr
        PLUGIN_CODE UmbS
        BUNDLE_ID com.umbrielaudio.umbriel-ui-spike
        FORMATS VST3 Standalone
        PRODUCT_NAME "Umbriel UI Spike"
        IS_SYNTH FALSE
        NEEDS_MIDI_INPUT FALSE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE)
    target_sources(UmbrielUiSpike PRIVATE ${UMBRIEL_SPIKE_SOURCES})
    target_include_directories(UmbrielUiSpike PRIVATE Source)
    target_compile_definitions(UmbrielUiSpike PUBLIC ${UMBRIEL_SPIKE_DEFINITIONS})
    target_link_libraries(UmbrielUiSpike
        PRIVATE
            UmbrielUiSpikeWeb
            umbriel_webview2
            juce::juce_audio_utils
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags)

    juce_add_console_app(UmbrielUiSpikeTests PRODUCT_NAME "UmbrielUiSpikeTests")
    target_sources(UmbrielUiSpikeTests PRIVATE ${UMBRIEL_SPIKE_SOURCES} Tests/UiSpikeTests.cpp)
    target_include_directories(UmbrielUiSpikeTests PRIVATE Source)
    # The test host pumps the message loop itself (MessageManager::runDispatchLoopUntil).
    target_compile_definitions(UmbrielUiSpikeTests PRIVATE ${UMBRIEL_SPIKE_DEFINITIONS} JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(UmbrielUiSpikeTests
        PRIVATE
            UmbrielUiSpikeWeb
            umbriel_webview2
            juce::juce_audio_utils
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags)
endif()
# ---- Calibration + bass profiles (N14a): offline analysis, RT-safe recorder, per-bass profiles -----
# Compiled into the plugin too, ready for the engine and UI to wire up.
target_sources(UmbrielBass PRIVATE Source/analysis/Calibration.cpp Source/state/BassProfile.cpp)
target_sources(UmbrielBassTests PRIVATE
    Source/analysis/Calibration.cpp Source/state/BassProfile.cpp
    Tests/CalibrationTests.cpp Tests/BassProfileTests.cpp)
# ---- Model robustness (N15): hardened loading, fuzz corpus ---------------------
# nlohmann's JSON_ASSERT preconditions (e.g. a missing key read through a const json) throw instead of asserting or
# being undefined behaviour, so a damaged capture becomes a readable load error. It's a usage requirement of
# nam_headers so that every file including json.hpp agrees on the definition.
if(MSVC)
    target_compile_options(nam_headers INTERFACE "/FI${CMAKE_CURRENT_SOURCE_DIR}/Source/NamJsonAssert.h")
else()
    target_compile_options(nam_headers INTERFACE "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/Source/NamJsonAssert.h\"")
endif()
target_sources(UmbrielBassTests PRIVATE Tests/ModelRobustnessTests.cpp)
target_compile_definitions(UmbrielBassTests PRIVATE
    UMBRIEL_MODEL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/Tests/fixtures/models")
# ---- Default signal path (N10): the chain wired into the engine, parameters, Safe DI, tuner mute -----
target_sources(UmbrielBassTests PRIVATE Tests/SignalPathTests.cpp)
# ---- Standalone practice rig (N29): device memory, autosave + crash recovery, Safe DI / Tuner Mute switches -----
# The Standalone gets its own JUCEApplication (Source/standalone/StandaloneApp.cpp) through JUCE's
# JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP. JUCE compiles its Standalone wrapper in the Standalone target only, so the
# definition and the app never reach the VST3 or CLAP. The autosave, recovery and device logic are plain classes,
# which the tests drive headlessly.
set(UMBRIEL_STANDALONE_SOURCES Source/standalone/SessionAutosave.cpp Source/standalone/DeviceMemory.cpp)
target_sources(UmbrielBass_Standalone PRIVATE ${UMBRIEL_STANDALONE_SOURCES} Source/standalone/StandaloneApp.cpp)
target_include_directories(UmbrielBass_Standalone PRIVATE Source)
target_compile_definitions(UmbrielBass_Standalone PRIVATE JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1)
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_STANDALONE_SOURCES} Tests/StandaloneTests.cpp)
# ---- Native UI foundation (N18): UiModel facade, theme tokens, designed main panel, generated Dev panel -----
set(UMBRIEL_UI_SOURCES
    Source/ui/ThemeLookAndFeel.cpp
    Source/ui/UiModel.cpp
    Source/ui/BoundControl.cpp
    Source/ui/Widgets.cpp
    Source/ui/HeaderBar.cpp
    Source/ui/MainPanel.cpp
    Source/ui/DevPanel.cpp)
target_sources(UmbrielBass PRIVATE ${UMBRIEL_UI_SOURCES})
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_UI_SOURCES} Tests/UiTests.cpp)
# ---- Local model store + missing-model placeholders (N16) ---------------------------------------------
target_sources(UmbrielBass PRIVATE Source/state/ModelStore.cpp)
target_sources(UmbrielBassTests PRIVATE Source/state/ModelStore.cpp Tests/ModelStoreTests.cpp)
# ---- Split amp and True DI (N11): two-band topology in the engine, True DI ------------------------------------
target_sources(UmbrielBassTests PRIVATE Tests/SplitTests.cpp)
# ---- Envelope filter block (N33): header-only in Source/dsp/EnvelopeFilter.h, not wired into the engine yet ---------
target_sources(UmbrielBassTests PRIVATE Tests/EnvelopeFilterTests.cpp)
# ---- Soak, lifecycle and perf (N30): nightly only, never part of the gates -------------------------------------
# UmbrielBassSoak drives the real processor and editor like UmbrielBassTests does, so it compiles the same product
# sources. It's EXCLUDE_FROM_ALL: a plain build (and so ./build.ps1 -Gates) never builds it; ./build.ps1 -Soak and
# .github/workflows/nightly.yml build it by name. Its sources, definitions, include paths and libraries are copied
# from UmbrielBassTests at the end of configuration (cmake_language(DEFER)), minus the test files, so sources other
# blocks add to the test target later in this file are picked up whatever the block order.
juce_add_console_app(UmbrielBassSoak PRODUCT_NAME "UmbrielBassSoak")
set_target_properties(UmbrielBassSoak PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(UmbrielBassSoak PRIVATE
    Tests/SoakHarness.cpp Tests/SoakProcessMemory.cpp Tests/SoakTests.cpp Tests/PerfTests.cpp)
# The harness pumps the message loop itself (MessageManager::runDispatchLoopUntil) while the audio thread runs.
target_compile_definitions(UmbrielBassSoak PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1)
function(umbriel_mirror_tests_into_soak)
    get_target_property(test_sources UmbrielBassTests SOURCES)
    foreach(source IN LISTS test_sources)
        # Product sources and the allocation tracker; not the test files (UmbrielBassTests.cpp has its own main()).
        # Nor the test target's generated objects (its version resource).
        if(source MATCHES "UmbrielBassTests")
            continue()
        endif()
        if(source MATCHES "(^|/)Tests/" AND NOT source MATCHES "(^|/)Tests/AllocationTracker[.]cpp$")
            continue()
        endif()
        target_sources(UmbrielBassSoak PRIVATE "${source}")
    endforeach()
    foreach(property COMPILE_DEFINITIONS INCLUDE_DIRECTORIES COMPILE_OPTIONS)
        get_target_property(values UmbrielBassTests ${property})
        if(values)
            set_property(TARGET UmbrielBassSoak APPEND PROPERTY ${property} ${values})
        endif()
    endforeach()
    get_target_property(libraries UmbrielBassTests LINK_LIBRARIES)
    # Not the test target's own helper libraries (JUCE's UmbrielBassTests_rc_lib version resource: one per exe).
    list(FILTER libraries EXCLUDE REGEX "UmbrielBassTests")
    if(libraries)
        target_link_libraries(UmbrielBassSoak PRIVATE ${libraries})
    endif()
endfunction()
cmake_language(DEFER CALL umbriel_mirror_tests_into_soak)
# ---- Editor polish + standalone follow-ups (N20): UI settings file, input picker and no-signal hint -----------
# UiSettings keeps theme and editor size outside sessions. The input picker and the silence watcher are plain classes
# that the standalone window uses and the tests drive headlessly.
target_sources(UmbrielBass PRIVATE Source/ui/UiSettings.cpp)
target_sources(UmbrielBass_Standalone PRIVATE Source/standalone/InputPicker.cpp)
target_sources(UmbrielBassTests PRIVATE Source/ui/UiSettings.cpp Source/standalone/InputPicker.cpp
    Tests/AccessibilityTests.cpp)
# ---- Modes and Level lock (N11b): Split / Blend / Amp / DI on the always-running split path, Level lock -------
target_sources(UmbrielBass PRIVATE Source/engine/LevelLock.cpp)
target_sources(UmbrielBassTests PRIVATE Source/engine/LevelLock.cpp Tests/ModeTests.cpp)
# ---- Translate + phone preview blocks (N25): header-only in Source/dsp/Translate.h and PhonePreview.h, not wired yet --
target_sources(UmbrielBassTests PRIVATE Tests/TranslateTests.cpp)
# ---- Calibration wiring (N14b): bass profile -> engine levels, Calibrate dialog, header profile picker ----------
# CalibrationFlow is the dialog's UI-free logic (the tests drive it headlessly); CalibrationDialog shows it.
target_sources(UmbrielBass PRIVATE Source/ui/CalibrationFlow.cpp Source/ui/CalibrationDialog.cpp)
target_sources(UmbrielBassTests PRIVATE Source/ui/CalibrationFlow.cpp Source/ui/CalibrationDialog.cpp
    Tests/CalibrationWiringTests.cpp)
# ---- Auto-align (N13): phase fit on capture load off the audio thread, correction in the split path -----------
# The alignment utility (N12) now ships: the processor fits on a worker thread and the split path applies the result.
target_sources(UmbrielBass PRIVATE Source/analysis/Alignment.cpp Source/engine/AutoAlign.cpp)
target_sources(UmbrielBassTests PRIVATE Source/engine/AutoAlign.cpp Tests/AutoAlignTests.cpp)
# ---- TONE3000 service (N21): PKCE sign-in, loopback redirect, allow-listed HTTPS, token store, capped downloads ---
# Not in the plugin yet (N22 wires the UI); the tests drive it through a scripted transport, never the network.
# The publishable key is never committed: pass -DUMBRIEL_T3K_PUBLISHABLE_KEY=... at configure time (CI secret) or set
# T3K_PUBLISHABLE_KEY in the environment at run time; without either the service reports "not configured".
set(UMBRIEL_NET_SOURCES
    Source/net/JuceTransport.cpp
    Source/net/HostPolicy.cpp
    Source/net/Pkce.cpp
    Source/net/LoopbackListener.cpp
    Source/net/SecureStore.cpp
    Source/net/Tone3000Types.cpp
    Source/net/Tone3000Service.cpp)
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_NET_SOURCES} Tests/Tone3000Tests.cpp)
target_compile_definitions(UmbrielBassTests PRIVATE
    UMBRIEL_T3K_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/Tests/fixtures/tone3000")
if(UMBRIEL_T3K_PUBLISHABLE_KEY)
    target_compile_definitions(UmbrielBassTests PRIVATE UMBRIEL_T3K_PUBLISHABLE_KEY="${UMBRIEL_T3K_PUBLISHABLE_KEY}")
endif()
if(WIN32)
    target_link_libraries(UmbrielBassTests PRIVATE bcrypt advapi32)
endif()
# ---- Hero display (N19): sonar low-end display, draggable Split line, band handles, sum health, Listen -----------
# MainPanel (N18's UI sources) places the display, so both product and tests compile these with it.
set(UMBRIEL_HERO_SOURCES Source/ui/Sonar.cpp Source/ui/HeroDisplay.cpp)
target_sources(UmbrielBass PRIVATE ${UMBRIEL_HERO_SOURCES})
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_HERO_SOURCES} Tests/HeroDisplayTests.cpp)
# ---- Envelope filter, Translate, phone preview, listen modes, sonar tap wired into the engine (N33W) ------------
# The blocks stay header-only (Source/dsp/EnvelopeFilter.h, Translate.h, PhonePreview.h; Source/engine/Listen.h).
target_sources(UmbrielBassTests PRIVATE Tests/WiringTests.cpp)
# ---- TONE3000 in the plugin (N22): shared service, capture-slot entry, loaded-tone info, recovery, account items --
# The N21 service now ships in the plugin, shared by every instance (Source/net/Tone3000Shared.*) and built only when a
# publishable key is configured. Linux HTTPS goes through libcurl, loaded lazily (the F4 block at the end of this file).
set(UMBRIEL_T3K_UI_SOURCES
    Source/net/Tone3000Shared.cpp
    Source/ui/Tone3000Brand.cpp
    Source/ui/Tone3000Flow.cpp
    Source/ui/Tone3000Dialog.cpp)
target_sources(UmbrielBass PRIVATE ${UMBRIEL_NET_SOURCES} ${UMBRIEL_T3K_UI_SOURCES})
target_include_directories(UmbrielBass PRIVATE Source)
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_T3K_UI_SOURCES} Tests/Tone3000UiTests.cpp)
if(UMBRIEL_T3K_PUBLISHABLE_KEY)
    target_compile_definitions(UmbrielBass PRIVATE UMBRIEL_T3K_PUBLISHABLE_KEY="${UMBRIEL_T3K_PUBLISHABLE_KEY}")
endif()
if(WIN32)
    target_link_libraries(UmbrielBass PRIVATE bcrypt advapi32)
elseif(APPLE)
    target_link_libraries(UmbrielBass PRIVATE "-framework Security")
endif()
# ---- "Bass-ready" first-run setup (N24): bass type, input trim, calibration, starting rig ----------------------
# The editor shows it on a machine's first open (no setup done, no bass profile); Settings > Set up Umbriel... re-runs it.
target_sources(UmbrielBass PRIVATE Source/ui/FirstRunWizard.cpp)
target_sources(UmbrielBassTests PRIVATE Source/ui/FirstRunWizard.cpp Tests/FirstRunTests.cpp)
# ---- Rig library (N23): factory rigs embedded from rigs/factory/*.json, user rigs, rig browser, applyRig ---------
# RigLibrary's factory order (Source/state/RigLibrary.cpp) must list exactly these files; the "Rig" tests check it.
juce_add_binary_data(UmbrielRigData
    HEADER_NAME UmbrielRigData.h
    NAMESPACE UmbrielRigData
    SOURCES
        rigs/factory/di-starter.json
        rigs/factory/studio-di.json
        rigs/factory/punchy-fingers.json
        rigs/factory/slap.json
        rigs/factory/round-flats.json
        rigs/factory/funk-filter.json
        rigs/factory/growl-filter.json
        rigs/factory/phone-ready.json)
# Its objects also go into the VST3 (a shared library on Linux/macOS).
set_target_properties(UmbrielRigData PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(UMBRIEL_RIG_SOURCES Source/state/RigLibrary.cpp Source/ui/RigBrowser.cpp)
target_sources(UmbrielBass PRIVATE ${UMBRIEL_RIG_SOURCES})
target_link_libraries(UmbrielBass PRIVATE UmbrielRigData)
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_RIG_SOURCES} Tests/RigTests.cpp)
target_link_libraries(UmbrielBassTests PRIVATE UmbrielRigData)
# ---- Versioned fixtures (N31): a session and a rig saved by every release keep loading (see RELEASING.md) ---------
target_sources(UmbrielBassTests PRIVATE Tests/VersionFixtureTests.cpp)
target_compile_definitions(UmbrielBassTests PRIVATE
    UMBRIEL_VERSION_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/Tests/fixtures/versions"
    UMBRIEL_PROJECT_VERSION="${PROJECT_VERSION}")
# ---- N3 look (U1): theme tokens, moon knobs + keys (ThemeLookAndFeel), the Low orbit sigil and lockups -----------
# The app icons (Resources/icons, ICON_BIG/ICON_SMALL above) are rendered by Source/ui/Brand.cpp; the "Look" tests
# check they still match and rewrite them when UMBRIEL_WRITE_ICONS=<dir> is set.
target_sources(UmbrielBass PRIVATE Source/ui/Brand.cpp)
target_sources(UmbrielBassTests PRIVATE Source/ui/Brand.cpp Tests/LookTests.cpp)
target_compile_definitions(UmbrielBassTests PRIVATE UMBRIEL_ICON_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Resources/icons")
# ---- N3 station pages (U3): every parameter's home on the page below the chain row (createStationPage) -----------
set(UMBRIEL_PAGES_SOURCES
    Source/ui/pages/Pages.cpp
    Source/ui/pages/InputPage.cpp
    Source/ui/pages/CompPage.cpp
    Source/ui/pages/EnvFilterPage.cpp
    Source/ui/pages/SplitPage.cpp
    Source/ui/pages/AmpCabPage.cpp
    Source/ui/pages/EqPage.cpp
    Source/ui/pages/TranslatePage.cpp
    Source/ui/pages/OutputPage.cpp
    Source/ui/pages/graphs/Graphs.cpp
    Source/ui/pages/graphs/EqCurve.cpp)
target_sources(UmbrielBass PRIVATE ${UMBRIEL_PAGES_SOURCES})
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_PAGES_SOURCES} Tests/PagesTests.cpp)
# ---- N3 editor structure (U2): chain row + mirrors, page host (its pages: UMBRIEL_PAGES_SOURCES above), footer ------
set(UMBRIEL_N3_STRUCTURE_SOURCES Source/ui/row/Mirror.cpp Source/ui/ChainRow.cpp Source/ui/PageHost.cpp)
target_sources(UmbrielBass PRIVATE ${UMBRIEL_N3_STRUCTURE_SOURCES})
target_sources(UmbrielBassTests PRIVATE ${UMBRIEL_N3_STRUCTURE_SOURCES} Tests/ChainRowTests.cpp)
target_compile_definitions(UmbrielBass PRIVATE UMBRIEL_EDITOR_VERSION="${PROJECT_VERSION}")
target_compile_definitions(UmbrielBassTests PRIVATE UMBRIEL_EDITOR_VERSION="${PROJECT_VERSION}")
# ---- N3 readouts (U4): env cutoff, Low Glue GR, CPU load, latency ms -------------------------------------------------
target_sources(UmbrielBassTests PRIVATE Tests/ReadoutTests.cpp)
# ---- Envelope filter deferred tests (F4): no clicks, string evenness, Split common-mode, shipped VST3 -------------
target_sources(UmbrielBassTests PRIVATE Tests/EnvFilterDeferredTests.cpp)
# ---- TONE3000 HTTPS on Linux (F4): JUCE's libcurl backend, loaded lazily -------------------------------------------
# On Linux JUCE speaks HTTPS only through libcurl. The product, test, bench and soak binaries build with
# JUCE_USE_CURL=1 and JUCE_LOAD_CURL_SYMBOLS_LAZILY=1: the headers come from libcurl's -dev package at build time, and
# JUCE opens libcurl with dlopen when the first request runs, so nothing links against it and a host without libcurl
# still loads the plugin (Source/net/JuceTransport.cpp then reports a connect failure instead of a request). JUCE
# itself adds JUCE_USE_CURL=0 to every JUCE target on Linux (its NEEDS_CURL option would set 1 but also link libcurl),
# so the existing definitions are replaced, never doubled. Windows and macOS keep JUCE_USE_CURL=0 (WinINet,
# NSURLSession). UmbrielBassSoak copies the test target's definitions and include paths at the end of configuration.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(UMBRIEL_LIBCURL REQUIRED libcurl)
    foreach(target UmbrielBass UmbrielBassTests UmbrielBassBench UmbrielBassSoak)
        foreach(property COMPILE_DEFINITIONS INTERFACE_COMPILE_DEFINITIONS)
            get_target_property(definitions ${target} ${property})
            if(definitions)
                list(FILTER definitions EXCLUDE REGEX "^JUCE_USE_CURL=")
                set_property(TARGET ${target} PROPERTY ${property} ${definitions})
            endif()
        endforeach()
    endforeach()
    set(umbriel_curl_definitions JUCE_USE_CURL=1 JUCE_LOAD_CURL_SYMBOLS_LAZILY=1)
    target_compile_definitions(UmbrielBass PUBLIC ${umbriel_curl_definitions})
    target_compile_definitions(UmbrielBassTests PRIVATE ${umbriel_curl_definitions})
    target_compile_definitions(UmbrielBassBench PRIVATE ${umbriel_curl_definitions})
    if(UMBRIEL_LIBCURL_INCLUDE_DIRS)
        foreach(target UmbrielBass UmbrielBassTests UmbrielBassBench)
            target_include_directories(${target} SYSTEM PRIVATE ${UMBRIEL_LIBCURL_INCLUDE_DIRS})
        endforeach()
    endif()
endif()
# ---- F2: the EQ page's spectrum feed and Fizz Auto's heard state ----------------------------------------------------
target_sources(UmbrielBassTests PRIVATE Tests/SpectrumTests.cpp)
