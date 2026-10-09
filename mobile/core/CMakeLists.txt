cmake_minimum_required(VERSION 3.24)
project(GravitinoMobileCore LANGUAGES C CXX OBJC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.10 REQUIRED COMPONENTS Core)
include(FetchContent)
# Same libyaml API used by the desktop safe-subset parser; pinned source.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(yaml URL https://github.com/yaml/libyaml/releases/download/0.2.5/yaml-0.2.5.tar.gz
    URL_HASH SHA256=c642ae9b75fee120b2d96c712538bd2cf283228d2337df2cf2988e3c02678ef4
    SOURCE_SUBDIR gravitino-unused-autotools-project)
FetchContent_MakeAvailable(yaml)
add_library(yaml STATIC ${yaml_SOURCE_DIR}/src/api.c ${yaml_SOURCE_DIR}/src/dumper.c
    ${yaml_SOURCE_DIR}/src/emitter.c ${yaml_SOURCE_DIR}/src/loader.c
    ${yaml_SOURCE_DIR}/src/parser.c ${yaml_SOURCE_DIR}/src/reader.c
    ${yaml_SOURCE_DIR}/src/scanner.c ${yaml_SOURCE_DIR}/src/writer.c)
target_include_directories(yaml PUBLIC ${yaml_SOURCE_DIR}/include PRIVATE ${yaml_SOURCE_DIR}/src)
target_compile_definitions(yaml PRIVATE YAML_VERSION_MAJOR=0 YAML_VERSION_MINOR=2 YAML_VERSION_PATCH=5 YAML_VERSION_STRING="0.2.5")
set(ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
set_source_files_properties(${ROOT}/third_party/miniaudio_impl.c PROPERTIES LANGUAGE OBJC)
add_library(GravitinoCore STATIC
    ${ROOT}/third_party/miniaudio_impl.c
    ${ROOT}/src/control/ControlBus.cpp
    ${ROOT}/src/audio/AudioEngine.cpp
    ${ROOT}/src/audio/Deck.cpp
    ${ROOT}/src/audio/Eq.cpp
    ${ROOT}/src/audio/Fx.cpp
    ${ROOT}/src/audio/TonePlayProcessor.cpp
    ${ROOT}/src/audio/MasterRecorder.cpp
    ${ROOT}/src/audio/RecordingWav.cpp
    ${ROOT}/src/analysis/TrackAudio.cpp
    ${ROOT}/src/performance/PerformancePads.cpp
    ${ROOT}/src/transitions/GvtFormat.cpp
    ${ROOT}/src/transitions/TransitionFormat.cpp
    ${ROOT}/src/transitions/TonePlay.cpp
    ${ROOT}/src/transitions/TransitionTransportTrace.cpp
    ${ROOT}/src/transitions/TransitionPlayback.cpp
    ${ROOT}/src/transitions/TransitionPlayer.cpp
    ${ROOT}/src/transitions/TransitionRecorder.cpp
    ${ROOT}/src/mobile/MobilePackage.cpp
    ${ROOT}/src/mobile/MobileRuntime.cpp)
target_include_directories(GravitinoCore PUBLIC ${ROOT}/src ${ROOT}/third_party
    ${ROOT}/third_party/signalsmith-stretch ${yaml_SOURCE_DIR}/include)
target_link_libraries(GravitinoCore PUBLIC Qt6::Core yaml)
target_compile_options(GravitinoCore PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra>)
