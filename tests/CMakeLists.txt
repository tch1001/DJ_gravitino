# Each test is a standalone executable linking gvtcore. Agents: add yours here.
file(GLOB TEST_SRCS CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp)
foreach(t ${TEST_SRCS})
    get_filename_component(name ${t} NAME_WE)
    add_executable(${name} ${t})
    if(name STREQUAL "test_ui_layout" OR name STREQUAL "test_app_ipc" OR name STREQUAL "test_library_analysis_queue" OR
       name STREQUAL "test_library_folders" OR name STREQUAL "test_library_accessibility" OR name STREQUAL "test_audio_alignment")
        target_link_libraries(${name} PRIVATE gvtalignment)
    endif()
    if(name STREQUAL "test_ui_layout" OR name STREQUAL "test_app_ipc" OR name STREQUAL "test_library_analysis_queue" OR
       name STREQUAL "test_library_folders" OR name STREQUAL "test_library_accessibility" OR
       name STREQUAL "test_transition_video")
        target_link_libraries(${name} PRIVATE gvtvideo)
    else()
        target_link_libraries(${name} PRIVATE gvtcore)
    endif()
    if(name STREQUAL "test_library_analysis_queue" OR name STREQUAL "test_library_folders")
        target_sources(${name} PRIVATE
            ${CMAKE_SOURCE_DIR}/src/ui/Theme.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/LibraryWidget.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/TransitionGraphWindow.cpp)
        target_link_libraries(${name} PRIVATE Qt6::Widgets)
    elseif(name STREQUAL "test_fit_button" OR name STREQUAL "test_library_accessibility")
        target_link_libraries(${name} PRIVATE Qt6::Widgets)
        if(name STREQUAL "test_library_accessibility")
            target_link_libraries(${name} PRIVATE gvtqtcompat)
            if(APPLE)
                target_sources(${name} PRIVATE NativeAccessibilityProbe.mm)
                target_link_libraries(${name} PRIVATE "-framework AppKit")
            endif()
            target_sources(${name} PRIVATE
                ${CMAKE_SOURCE_DIR}/src/ui/LibraryWidget.cpp
                ${CMAKE_SOURCE_DIR}/src/ui/TransitionGraphWindow.cpp)
        endif()
    elseif(name STREQUAL "test_crossfader_bypass")
        target_sources(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src/ui/MixerWidget.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/Theme.cpp)
        target_link_libraries(${name} PRIVATE Qt6::Widgets)
    elseif(name STREQUAL "test_audio_alignment")
        target_sources(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src/ui/Theme.cpp)
        target_link_libraries(${name} PRIVATE Qt6::Widgets)
    elseif(name STREQUAL "test_set_planner_window")
        target_sources(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src/ui/SetPlannerWindow.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/Theme.cpp)
        target_link_libraries(${name} PRIVATE Qt6::Widgets)
    elseif(name STREQUAL "test_set_render_window")
        target_sources(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src/ui/SetRenderWindow.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/Theme.cpp)
        target_link_libraries(${name} PRIVATE Qt6::Widgets)
    elseif(name STREQUAL "test_transition_fields_editor")
        target_sources(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src/ui/TransitionFieldsEditor.cpp)
        target_link_libraries(${name} PRIVATE Qt6::Widgets)
    elseif(name STREQUAL "test_ui_layout" OR name STREQUAL "test_app_ipc")
        target_sources(${name} PRIVATE
            ${CMAKE_SOURCE_DIR}/src/ui/MainWindow.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/AppControl.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/Theme.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/DeckWidget.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/DetailWaveformView.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/MixerWidget.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/LibraryWidget.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/TransitionPanel.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/TransitionEditor.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/TonePlayEditor.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/TransitionFieldsEditor.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/SetRenderWindow.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/SetPlannerWindow.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/TransitionGraphWindow.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/Flx4TutorialWidget.cpp)
        target_link_libraries(${name} PRIVATE gvtipc Qt6::Widgets)
    endif()
    if(name STREQUAL "test_local_ipc")
        target_link_libraries(${name} PRIVATE gvtipc)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endforeach()

if(APPLE)
    add_test(NAME test_library_accessibility_native
             COMMAND test_library_accessibility --native)
    set_tests_properties(test_library_accessibility_native PROPERTIES
        LABELS "native-ui;accessibility" TIMEOUT 120 RUN_SERIAL TRUE)
endif()
