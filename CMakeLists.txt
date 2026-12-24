cmake_minimum_required(VERSION 3.22)
project(JonzPatchHost VERSION 0.3.0)
set(CMAKE_CXX_STANDARD 17)
set(JUCE_DIR "$ENV{USERPROFILE}/Dev/JUCE" CACHE PATH "JUCE")
add_subdirectory("${JUCE_DIR}" JUCE)
juce_add_plugin(Patch COMPANY_NAME Jonz PLUGIN_MANUFACTURER_CODE Jonz PLUGIN_CODE Jph1 FORMATS VST3 PRODUCT_NAME "Jonz PatchHost" IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(Patch PRIVATE Patch.cpp MidiCapture.h)
target_compile_definitions(Patch PUBLIC JUCE_PLUGINHOST_VST3=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_compile_options(Patch PRIVATE /MP4 /utf-8)
target_link_libraries(Patch PRIVATE juce::juce_audio_processors)

add_executable(Check check.cpp)
target_link_libraries(Check PRIVATE Patch)
target_include_directories(Check PRIVATE "${JUCE_DIR}/modules")

add_executable(TestCapture test_capture.cpp)
target_link_libraries(TestCapture PRIVATE Patch)
target_include_directories(TestCapture PRIVATE "${JUCE_DIR}/modules")


