cmake_minimum_required(VERSION 3.22)
project(LaBatterie VERSION 0.3.5.14 LANGUAGES C CXX)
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

if(MSVC)
  target_compile_options(LaBatterie PRIVATE /utf-8)
endif()
option(LB_REQUIRE_METAL_ART "Require packaged Metal artwork for certification builds" OFF)
if(LB_REQUIRE_METAL_ART AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Assets/metal-factory.jpg")
  message(FATAL_ERROR "Visual certification blocked: Assets/metal-factory.jpg missing")
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Assets/metal-factory.jpg")
  juce_add_binary_data(LaBatterieArtwork SOURCES Assets/metal-factory.jpg)
  target_link_libraries(LaBatterie PRIVATE LaBatterieArtwork)
  target_compile_definitions(LaBatterie PRIVATE LB_EMBEDDED_ART=1)
endif()

# Optional native snapshot tool, never distributed with the Player.
option(LB_BUILD_VISUAL_AUDIT "Build native UI snapshot test" OFF)
if(LB_BUILD_VISUAL_AUDIT)
  juce_add_console_app(LaBatterieVisualAudit PRODUCT_NAME "LaBatterieVisualAudit")
  target_sources(LaBatterieVisualAudit PRIVATE Source/Plugin.cpp)
  target_compile_definitions(LaBatterieVisualAudit PRIVATE LB_VISUAL_AUDIT=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(LaBatterieVisualAudit PRIVATE juce::juce_audio_utils juce::juce_cryptography juce::juce_recommended_config_flags)
  if(WIN32)
    target_link_libraries(LaBatterieVisualAudit PRIVATE Psapi)
  endif()
  if(MSVC)
    target_compile_options(LaBatterieVisualAudit PRIVATE /utf-8)
  endif()
  if(TARGET LaBatterieArtwork)
    target_link_libraries(LaBatterieVisualAudit PRIVATE LaBatterieArtwork)
    target_compile_definitions(LaBatterieVisualAudit PRIVATE LB_EMBEDDED_ART=1)
  endif()
endif()

# External host qualification: loads the real compiled VST3 binary, never links Plugin.cpp.
option(LB_BUILD_HOST_AUDIT "Build external VST3 host qualification" OFF)
if(LB_BUILD_HOST_AUDIT)
  juce_add_console_app(LaBatterieHostAudit PRODUCT_NAME "LaBatterieHostAudit")
  target_sources(LaBatterieHostAudit PRIVATE Tools/HostAudit.cpp)
  target_compile_definitions(LaBatterieHostAudit PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
  if(APPLE)
    target_compile_definitions(LaBatterieHostAudit PRIVATE JUCE_PLUGINHOST_AU=1)
  endif()
  target_link_libraries(LaBatterieHostAudit PRIVATE juce::juce_audio_utils juce::juce_recommended_config_flags)
  if(MSVC)
    target_compile_options(LaBatterieHostAudit PRIVATE /utf-8)
  endif()
endif()
