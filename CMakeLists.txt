cmake_minimum_required(VERSION 3.16)

project(RDPU_Sim VERSION 0.1 LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets SerialPort Network)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets SerialPort Network)

set(PROJECT_SOURCES
        main.cpp app/settings.h app/context.h
        ui/main_window.h ui/main_window.cpp
        ui/overview_grid.h ui/overview_grid.cpp
        ui/reply_error_map.h ui/reply_error_map.cpp
        ui/trb_detail_page.h ui/trb_detail_page.cpp
        ui/psu_page.h ui/psu_page.cpp
        ui/theme.h ui/theme.cpp
        ui/log_filter.h ui/log_filter.cpp
        ui/status_pill.h ui/status_pill.cpp
        ui/led_indicator.h ui/led_indicator.cpp
        ui/bit_cells.h ui/bit_cells.cpp
        resources.qrc
        ui/psu_grid.h ui/psu_grid.cpp


)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(RDPU_Sim
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
        core/frame.h core/frame.cpp
        core/frame_parser.h core/frame_parser.cpp
        core/transport.h
        core/serial_transport.h core/serial_transport.cpp
        core/tcp_client_transport.h core/tcp_client_transport.cpp
        core/replay_transport.h core/replay_transport.cpp
        core/link.h core/link.cpp
        proto/field_table.h proto/field_table.cpp
        proto/trb_monitor_proto.h proto/trb_monitor_proto.cpp
        proto/trb_control_proto.h proto/trb_control_proto.cpp
        proto/gateway_header_proto.h proto/gateway_header_proto.cpp
        services/trb_control.h services/trb_control.cpp
        proto/beam_proto.h proto/beam_proto.cpp
        ui/beam_page.h ui/beam_page.cpp
        ui/plot_widget.h ui/plot_widget.cpp
        ui/log_viewer_page.h ui/log_viewer_page.cpp
        model/thresholds.h model/thresholds.cpp
        services/alarm_engine.h services/alarm_engine.cpp
        services/log_file.h services/log_file.cpp
        services/log_recorder.h services/log_recorder.cpp
        model/device_store.h model/device_store.cpp
        services/trb_monitor.h services/trb_monitor.cpp
        model/psu_store.h model/psu_store.cpp
        proto/psu_monitor_proto.h proto/psu_monitor_proto.cpp
        proto/psu_control_proto.h proto/psu_control_proto.cpp
        services/psu_monitor.h services/psu_monitor.cpp
        services/psu_control.h services/psu_control.cpp
    )
# Define target properties for Android with Qt 6 as:
#    set_property(TARGET RDPU_Sim APPEND PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR
#                 ${CMAKE_CURRENT_SOURCE_DIR}/android)
# For more information, see https://doc.qt.io/qt-6/qt-add-executable.html#target-creation
else()
    if(ANDROID)
        add_library(RDPU_Sim SHARED
            ${PROJECT_SOURCES}
        )
# Define properties for Android with Qt 5 after find_package() calls as:
#    set(ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    else()
        add_executable(RDPU_Sim
            ${PROJECT_SOURCES}
        )
    endif()
endif()

target_link_libraries(RDPU_Sim PRIVATE Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::SerialPort
Qt${QT_VERSION_MAJOR}::Network)

# Qt for iOS sets MACOSX_BUNDLE_GUI_IDENTIFIER automatically since Qt 6.1.
# If you are developing for iOS or macOS you should consider setting an
# explicit, fixed bundle identifier manually though.
if(${QT_VERSION} VERSION_LESS 6.1.0)
  set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.RDPU_Sim)
endif()
set_target_properties(RDPU_Sim PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS RDPU_Sim
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(RDPU_Sim)
endif()

# Test (cần Qt Test): ctest --test-dir build
find_package(Qt${QT_VERSION_MAJOR} QUIET COMPONENTS Test)
if(Qt${QT_VERSION_MAJOR}Test_FOUND)
    enable_testing()
    # Phần lõi không có giao diện, dùng chung cho mọi test.
    set(TEST_CORE_SOURCES
        tests/test_support.h
        core/transport.h core/link.h
        core/frame.cpp core/frame_parser.cpp core/link.cpp
        proto/field_table.cpp
        proto/trb_monitor_proto.cpp proto/trb_control_proto.cpp proto/gateway_header_proto.cpp proto/beam_proto.cpp
        proto/psu_monitor_proto.cpp proto/psu_control_proto.cpp
        model/device_store.cpp model/psu_store.cpp model/thresholds.cpp
        services/alarm_engine.cpp services/log_file.cpp services/log_recorder.cpp
        services/trb_monitor.cpp services/trb_control.cpp
        services/psu_monitor.cpp services/psu_control.cpp
        ui/log_filter.cpp
    )
    foreach(name psu_test trb_test)
        add_executable(${name} tests/${name}.cpp ${TEST_CORE_SOURCES})
        target_link_libraries(${name} PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
        add_test(NAME ${name} COMMAND ${name})
    endforeach()
    if(UNIX)   # dùng cặp pty làm cổng COM giả
        add_executable(beam_serial_test tests/beam_serial_test.cpp ${TEST_CORE_SOURCES} core/serial_transport.cpp)
        target_link_libraries(beam_serial_test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::SerialPort)
        add_test(NAME beam_serial_test COMMAND beam_serial_test)
    endif()
endif()
