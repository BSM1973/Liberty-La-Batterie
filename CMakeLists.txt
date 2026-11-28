cmake_minimum_required(VERSION 3.22)
project(LaBatterie VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.6 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)
set(formats VST3 Standalone)
if(APPLE)
  list(APPEND formats AU)
endif()
juce_add_plugin(LaBatterie
 COMPANY_NAME "Liberty Music Software"
 BUNDLE_ID com.libertymusicsoftware.labatterie
 PLUGIN_MANUFACTURER_CODE Lbms
 PLUGIN_CODE Lbat
 PRODUCT_NAME "La Batterie"
 IS_SYNTH TRUE
 NEEDS_MIDI_INPUT TRUE
 NEEDS_MIDI_OUTPUT FALSE
 IS_MIDI_EFFECT FALSE
 COPY_PLUGIN_AFTER_BUILD FALSE
 FORMATS ${formats})
target_sources(LaBatterie PRIVATE Source/Plugin.cpp)
target_compile_definitions(LaBatterie PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(LaBatterie PRIVATE juce::juce_audio_utils juce::juce_recommended_config_flags)
