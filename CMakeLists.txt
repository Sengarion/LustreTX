cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary")
set(LUSTRE_VERSION 3.3.0)
# Red comes in earlier on the knob (Source/Voicings.h, redTravel). Off = the later curve of 3.0.1.
option(LUSTRE_EARLY_RED "Earlier Red knob curve" ON)
if(NOT LUSTRE_EARLY_RED)
    set(LUSTRE_VERSION 3.0.1)
endif()
# OFF builds "Lustre TX v3 Dev", which can be installed next to the released plugin.
option(LUSTRE_PRODUCTION_IDENTITY "Build as Lustre TX" ON)
if(LUSTRE_PRODUCTION_IDENTITY)
    set(LUSTRE_NAME "Lustre TX")
    set(LUSTRE_ID ch.holtackers.lustretx)
    set(LUSTRE_CODE Lstx)
else()
    set(LUSTRE_NAME "Lustre TX v3 Dev")
    set(LUSTRE_ID ch.holtackers.lustretx.v3dev)
    set(LUSTRE_CODE LtxD)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # Windows: no separate runtime to install
project(LustreTX VERSION ${LUSTRE_VERSION})
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "On Windows, build with Clang: cmake -S . -B build -T ClangCL")   # FastMath.h
endif()


set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(LUSTRE_FEEDBACK_MODE "dynamic" CACHE STRING "Feedback strategy")
set(feedback_modes reference scalar shaped coupled dynamic)
set_property(CACHE LUSTRE_FEEDBACK_MODE PROPERTY STRINGS ${feedback_modes})
list(FIND feedback_modes "${LUSTRE_FEEDBACK_MODE}" feedback_index)
if(feedback_index LESS 0)
    message(FATAL_ERROR "Expected reference, scalar, shaped, coupled or dynamic feedback mode")
endif()
option(LUSTRE_BUILD_TOOLS "Build the DSP measurement harness and GUI snapshot tool" OFF)

# Use a local JUCE checkout with -DJUCE_PATH=/path/to/JUCE, otherwise fetch it.
if(DEFINED JUCE_PATH)
    add_subdirectory(${JUCE_PATH} JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.5
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# CLAP support (JUCE 8 has none built in)
include(FetchContent)
FetchContent_Declare(clap-juce-extensions
    GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
    GIT_TAG 6da5b6dc5b3c342c99409410c2251c3f95a0b761
    GIT_SUBMODULES_RECURSE TRUE)
FetchContent_MakeAvailable(clap-juce-extensions)
include(cmake/LustreClapState.cmake)

add_compile_definitions(LUSTRE_VERSION="${PROJECT_VERSION}" LUSTRE_EARLY_RED=$<BOOL:${LUSTRE_EARLY_RED}>)

juce_add_plugin(LustreTX
    COMPANY_NAME "Holtackers Audio"
    BUNDLE_ID "${LUSTRE_ID}"
    PLUGIN_MANUFACTURER_CODE Hlta
    PLUGIN_CODE ${LUSTRE_CODE}
    FORMATS VST3
    PRODUCT_NAME "${LUSTRE_NAME}"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Distortion)

clap_juce_extensions_plugin(TARGET LustreTX
    CLAP_ID "${LUSTRE_ID}"
    CLAP_FEATURES audio-effect distortion stereo)
target_include_directories(LustreTX_CLAP PRIVATE Source)

# The linker signs only the executable. Seal the completed local CLAP bundle too.
if(APPLE AND NOT LUSTRE_PRODUCTION_IDENTITY AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    add_custom_command(TARGET LustreTX_CLAP POST_BUILD
        COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:LustreTX_CLAP>"
        COMMAND /usr/bin/codesign --verify --strict "$<TARGET_BUNDLE_DIR:LustreTX_CLAP>"
        VERBATIM)
endif()

target_sources(LustreTX PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/HarmonicsDrawer.cpp)

target_compile_definitions(LustreTX PUBLIC
    LUSTRE_PRODUCTION_IDENTITY=$<BOOL:${LUSTRE_PRODUCTION_IDENTITY}>
    LUSTRE_FEEDBACK_MODE=${feedback_index}
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(LustreTX
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

# Rendered UI images (Blender, Tools/ui/render_assets.py). Without them the editor draws its
# own procedural knobs/buttons/panel, so a checkout without Resources/ui still builds.
file(GLOB LUSTRE_UI_IMAGES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Resources/ui/*.png ${CMAKE_CURRENT_SOURCE_DIR}/Resources/ui/*.jpg)
list(FILTER LUSTRE_UI_IMAGES EXCLUDE REGEX "contact_sheet|/_preview/")
if(LUSTRE_UI_IMAGES)
    juce_add_binary_data(LustreUiAssets HEADER_NAME LustreUiAssets.h NAMESPACE LustreUi SOURCES ${LUSTRE_UI_IMAGES})
    set_target_properties(LustreUiAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(LustreTX PRIVATE LustreUiAssets)
    target_compile_definitions(LustreTX PRIVATE LUSTRE_UI_ASSETS=1)
endif()

if(LUSTRE_BUILD_TOOLS)
    juce_add_console_app(LustreMeasure PRODUCT_NAME "LustreMeasure")
    target_sources(LustreMeasure PRIVATE Tools/Measure.cpp)
    target_compile_definitions(LustreMeasure PRIVATE LUSTRE_FEEDBACK_MODE=${feedback_index} JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(LustreMeasure PRIVATE juce::juce_dsp juce::juce_audio_basics juce::juce_audio_formats
        PUBLIC juce::juce_recommended_config_flags)

    juce_add_console_app(LustrePanel PRODUCT_NAME "LustrePanel")
    target_sources(LustrePanel PRIVATE Tools/Panel.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(LustrePanel PRIVATE LUSTRE_PRODUCTION_IDENTITY=$<BOOL:${LUSTRE_PRODUCTION_IDENTITY}> LUSTRE_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${LUSTRE_NAME}" LUSTRE_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(LustrePanel PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(LUSTRE_UI_IMAGES)
        target_link_libraries(LustrePanel PRIVATE LustreUiAssets)
        target_compile_definitions(LustrePanel PRIVATE LUSTRE_UI_ASSETS=1)
    endif()

    juce_add_console_app(LustreHostTest PRODUCT_NAME "LustreHostTest")
    target_sources(LustreHostTest PRIVATE Tools/HostTest.cpp)
    target_compile_definitions(LustreHostTest PRIVATE LUSTRE_FEEDBACK_MODE=${feedback_index} LUSTRE_PLUGIN_ID="${LUSTRE_ID}" JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1)
    target_include_directories(LustreHostTest PRIVATE ${clap-juce-extensions_SOURCE_DIR}/clap-libs/clap/include)
    target_link_libraries(LustreHostTest PRIVATE juce::juce_audio_processors ${CMAKE_DL_LIBS}
        PUBLIC juce::juce_recommended_config_flags)

endif()

if(LUSTRE_BUILD_TOOLS)
    enable_testing()
    if(APPLE)
        add_test(NAME host.vst3 COMMAND LustreHostTest vst3 "$<TARGET_BUNDLE_DIR:LustreTX_VST3>")
    else()
        add_test(NAME host.vst3 COMMAND LustreHostTest vst3 "$<GENEX_EVAL:$<TARGET_PROPERTY:LustreTX_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
    endif()
    add_test(NAME host.clap COMMAND LustreHostTest clap "$<TARGET_FILE:LustreTX_CLAP>")
endif()

if(LUSTRE_BUILD_TOOLS)
    enable_testing()
    add_executable(ProgramFeedbackTest Tools/ProgramFeedbackTest.cpp)
    add_test(NAME feedback.program COMMAND ProgramFeedbackTest)
    add_executable(LustreFeedbackTest Tools/FeedbackTest.cpp)
    add_test(NAME feedback.solver COMMAND LustreFeedbackTest)
    juce_add_console_app(LustreFeedbackProbe PRODUCT_NAME "LustreFeedbackProbe")
    target_sources(LustreFeedbackProbe PRIVATE Tools/FeedbackProbe.cpp)
    target_compile_definitions(LustreFeedbackProbe PRIVATE LUSTRE_FEEDBACK_MODE=2 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(LustreFeedbackProbe PRIVATE juce::juce_dsp juce::juce_recommended_config_flags)
    add_test(NAME feedback.dynamicStress COMMAND LustreFeedbackProbe dynamicStress)
    add_test(NAME feedback.sweep COMMAND LustreFeedbackProbe sweep)
    add_test(NAME feedback.reference COMMAND LustreFeedbackProbe reference reference.f32)
    add_test(NAME feedback.shaped COMMAND LustreFeedbackProbe shaped shaped.f32)
    add_test(NAME feedback.compareShaped COMMAND LustreFeedbackProbe compare reference.f32 shaped.f32)
    set_tests_properties(feedback.compareShaped PROPERTIES DEPENDS "feedback.reference;feedback.shaped")
    add_test(NAME feedback.transformerStress COMMAND LustreFeedbackProbe transformerStress)
    add_test(NAME feedback.stress COMMAND LustreFeedbackProbe stress)
    juce_add_console_app(LustreDepthTest PRODUCT_NAME "LustreDepthTest")
    target_sources(LustreDepthTest PRIVATE Tools/DepthTest.cpp)
    target_compile_definitions(LustreDepthTest PRIVATE LUSTRE_FEEDBACK_MODE=${feedback_index} JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(LustreDepthTest PRIVATE juce::juce_dsp juce::juce_recommended_config_flags)
    add_test(NAME depth.engine COMMAND LustreDepthTest)
    add_executable(LustreFastMathTest Tools/FastMathTest.cpp)
    add_test(NAME fast.math COMMAND LustreFastMathTest)
    add_test(NAME feedback.subsonics COMMAND LustreMeasure subsonics)
    add_test(NAME feedback.zones COMMAND LustreMeasure zones)
    add_test(NAME feedback.scalar COMMAND LustreFeedbackProbe scalar scalar.f32)
    add_test(NAME feedback.compare COMMAND LustreFeedbackProbe compare reference.f32 scalar.f32)
    set_tests_properties(feedback.compare PROPERTIES DEPENDS "feedback.reference;feedback.scalar")
endif()
