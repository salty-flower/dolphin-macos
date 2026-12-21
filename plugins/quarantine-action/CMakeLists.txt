cmake_minimum_required(VERSION 3.20)
project(quarantine-action LANGUAGES CXX)

if(NOT APPLE)
    message(FATAL_ERROR "This plugin strips macOS com.apple.quarantine and builds on macOS only")
endif()

find_package(ECM 6.0.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
find_package(KF6 REQUIRED COMPONENTS CoreAddons KIO)

kcoreaddons_add_plugin(quarantineitemaction
    SOURCES quarantineitemaction.cpp
    INSTALL_NAMESPACE "kf6/kfileitemaction")

target_link_libraries(quarantineitemaction PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    KF6::CoreAddons
    KF6::KIOCore
    KF6::KIOWidgets)

option(BUILD_PROBE "Build command-line verification probe" OFF)
if(BUILD_PROBE)
    add_executable(quarantine-action-probe test/probe.cpp)
    target_link_libraries(quarantine-action-probe PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        KF6::CoreAddons
        KF6::KIOCore
        KF6::KIOWidgets)
endif()
