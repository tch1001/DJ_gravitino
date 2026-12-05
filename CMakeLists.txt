cmake_minimum_required(VERSION 3.24)
project(gravitino VERSION 0.1.0 LANGUAGES C CXX)
enable_language(OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)

list(APPEND CMAKE_PREFIX_PATH /opt/homebrew/opt/qt /opt/homebrew)
find_package(Qt6 REQUIRED COMPONENTS Core Gui GuiPrivate Widgets Concurrent Network)

add_library(gvtipc STATIC src/ipc/LocalServer.cpp)
target_include_directories(gvtipc PUBLIC src)
target_link_libraries(gvtipc PUBLIC Qt6::Core Qt6::Network)

add_library(gvtqtcompat STATIC src/ui/QtAccessibilityWorkaround.mm)
target_include_directories(gvtqtcompat PUBLIC src)
target_link_libraries(gvtqtcompat PUBLIC Qt6::Gui "-framework Foundation")
target_link_libraries(gvtqtcompat PRIVATE Qt6::GuiPrivate)

find_library(RTMIDI_LIB rtmidi PATHS /opt/homebrew/opt/rtmidi/lib REQUIRED)
find_path(RTMIDI_INCLUDE rtmidi/RtMidi.h PATHS /opt/homebrew/opt/rtmidi/include REQUIRED)
find_library(TAGLIB_LIB tag PATHS /opt/homebrew/opt/taglib/lib REQUIRED)
find_path(TAGLIB_INCLUDE taglib/fileref.h PATHS /opt/homebrew/opt/taglib/include REQUIRED)
find_library(YAML_LIB yaml PATHS /opt/homebrew/opt/libyaml/lib /opt/homebrew/lib REQUIRED)
find_path(YAML_INCLUDE yaml.h PATHS /opt/homebrew/opt/libyaml/include /opt/homebrew/include REQUIRED)

# miniaudio compiled once as C to keep C++ TUs fast
add_library(miniaudio STATIC third_party/miniaudio_impl.c)
target_include_directories(miniaudio PUBLIC third_party)

add_library(gvtcore STATIC
    src/control/ControlBus.cpp
    src/audio/AudioEngine.cpp
    src/audio/TonePlayProcessor.cpp
    src/audio/Deck.cpp
    src/audio/Eq.cpp
    src/audio/Fx.cpp
    src/audio/MasterRecorder.cpp
    src/audio/RecordingWav.cpp
    src/analysis/StemSeparator.cpp
    src/analysis/TrackData.cpp
    src/analysis/TrackAudio.cpp
    src/analysis/BeatAnalyzer.cpp
    src/analysis/BeatGridEditor.cpp
    src/analysis/KeyAnalyzer.cpp
    src/library/TrackLibrary.cpp
    src/library/AudioAlignment.cpp
    src/library/TrackRecommendation.cpp
    src/library/SongCatalog.cpp
    src/library/History.cpp
    src/library/TransitionStore.cpp
    src/performance/PerformancePads.cpp
    src/transitions/GvtFormat.cpp
    src/transitions/TransitionFormat.cpp
    src/transitions/TonePlay.cpp
    src/transitions/TransitionGraph.cpp
    src/transitions/TransitionTransportTrace.cpp
    src/transitions/TransitionRecorder.cpp
    src/transitions/TransitionPlayer.cpp
    src/transitions/TransitionPlayback.cpp
    src/transitions/TransitionRetarget.cpp
    src/transitions/TransitionPreview.cpp
    src/transitions/SetRenderer.cpp
    src/transitions/LiveSetSession.cpp
    src/transitions/SetPlan.cpp
    src/transitions/SetPlanLive.cpp
    src/mobile/MobilePackage.cpp
    src/mobile/MobileRuntime.cpp
    src/midi/MidiEngine.cpp
    src/midi/Flx4Mapping.cpp
    src/midi/Flx4TutorialMap.cpp
    src/midi/SoftTakeover.cpp
)
target_include_directories(gvtcore PUBLIC
    src third_party/signalsmith-stretch ${RTMIDI_INCLUDE} ${TAGLIB_INCLUDE}
    ${YAML_INCLUDE})
target_link_libraries(gvtcore PUBLIC
    Qt6::Core Qt6::Gui Qt6::Concurrent miniaudio ${RTMIDI_LIB} ${TAGLIB_LIB}
    ${YAML_LIB}
    "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation")

add_library(gvtvideo STATIC src/video/TransitionVideo.cpp src/ui/TransitionVideoDialog.cpp)
target_link_libraries(gvtvideo PUBLIC gvtcore Qt6::Widgets)

add_library(gvtalignment STATIC src/ui/AudioAlignmentDialog.cpp)
target_link_libraries(gvtalignment PUBLIC gvtcore Qt6::Widgets)

add_executable(gravitino MACOSX_BUNDLE
    src/app/main.cpp
    src/app/SelfTest.cpp
    src/ui/MainWindow.cpp
    src/ui/AppControl.cpp
    src/ui/Theme.cpp
    src/ui/DeckWidget.cpp
    src/ui/DetailWaveformView.cpp
    src/ui/MixerWidget.cpp
    src/ui/LibraryWidget.cpp
    src/ui/TransitionPanel.cpp
    src/ui/TransitionEditor.cpp
    src/ui/TonePlayEditor.cpp
    src/ui/TransitionFieldsEditor.cpp
    src/ui/SetRenderWindow.cpp
    src/ui/SetPlannerWindow.cpp
    src/ui/TransitionGraphWindow.cpp
    src/ui/Flx4TutorialWidget.cpp
)
set_target_properties(gravitino PROPERTIES MACOSX_BUNDLE FALSE) # plain binary for dev
target_link_libraries(gravitino PRIVATE gvtvideo gvtalignment gvtqtcompat gvtipc Qt6::Widgets)

enable_testing()
add_executable(gravitino-mobile-export mobile/tools/Export.cpp)
target_link_libraries(gravitino-mobile-export PRIVATE gvtcore)
add_subdirectory(tests)
