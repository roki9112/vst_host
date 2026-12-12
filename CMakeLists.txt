cmake_minimum_required(VERSION 3.22)
project(VstHost VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Statikus MSVC runtime: ne kelljen hozzá Visual C++ Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# JUCE: ha van mellette JUCE mappa, azt használja, különben letölti.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        ae9ad0d7bc5f7a96d11c69b23c1560132aadb99a  # tesztelt JUCE commit
        )
    FetchContent_MakeAvailable(JUCE)
endif()

# VST2 hosthoz a Steinberg VST2 SDK fejlécei kellenek (pluginterfaces/vst2.x/aeffect.h).
# Add meg a mappát, ami a "pluginterfaces" mappát tartalmazza, pl.:
#   cmake -B build -DVST2_SDK_PATH="C:/SDKs/VST2_SDK"
set(VST2_SDK_PATH "" CACHE PATH "VST2 SDK mappa (üres = VST2 kikapcsolva)")
if(VST2_SDK_PATH)
    juce_set_vst2_sdk_path("${VST2_SDK_PATH}")
    set(ENABLE_VST2 1)
    message(STATUS "VST2 hosting: BE (${VST2_SDK_PATH})")
else()
    set(ENABLE_VST2 0)
    message(WARNING "VST2_SDK_PATH nincs megadva: csak VST3 hosting lesz.")
endif()

juce_add_gui_app(VstHost
    PRODUCT_NAME "VST Host"
    COMPANY_NAME "VstHost")

juce_generate_juce_header(VstHost)

target_sources(VstHost PRIVATE
    Source/Main.cpp
    Source/HostEngine.cpp
    Source/MainComponent.cpp
    Source/ParameterPanel.cpp
    Source/DrumPanel.cpp
    Source/WinPerformance.cpp)

target_compile_definitions(VstHost PRIVATE
    JUCE_PLUGINHOST_VST=${ENABLE_VST2}   # VST2 hosting
    JUCE_PLUGINHOST_VST3=1       # VST3 hosting
    JUCE_ASIO=1                  # ASIO (Windows)
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:VstHost,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:VstHost,JUCE_VERSION>")

target_link_libraries(VstHost
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_audio_devices
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
