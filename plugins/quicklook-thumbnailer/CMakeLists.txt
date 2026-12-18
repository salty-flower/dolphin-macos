cmake_minimum_required(VERSION 3.20)
project(quicklook-thumbnailer LANGUAGES CXX OBJCXX)

if(NOT APPLE)
    message(FATAL_ERROR "This plugin wraps macOS QuickLook and builds on macOS only")
endif()

find_package(ECM 6.0.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 REQUIRED COMPONENTS Gui)
find_package(KF6 REQUIRED COMPONENTS CoreAddons KIO)

kcoreaddons_add_plugin(quicklookthumbnail
    SOURCES quicklookthumbnail.mm
    INSTALL_NAMESPACE "kf6/thumbcreator")

target_compile_options(quicklookthumbnail PRIVATE -fobjc-arc)
target_link_libraries(quicklookthumbnail PRIVATE
    Qt6::Gui
    KF6::KIOGui
    "-framework QuickLookThumbnailing"
    "-framework CoreGraphics"
    "-framework Foundation")

option(BUILD_PROBE "Build command-line probes: plugin direct, KIO PreviewJob, and trash round trip" OFF)
if(BUILD_PROBE)
    add_executable(quicklook-probe test/probe.cpp)
    target_link_libraries(quicklook-probe PRIVATE Qt6::Gui KF6::KIOGui KF6::CoreAddons)

    add_executable(preview-probe test/preview-probe.cpp)
    target_link_libraries(preview-probe PRIVATE Qt6::Gui KF6::KIOGui KF6::KIOCore)

    add_executable(trash-probe test/trash-probe.cpp)
    target_link_libraries(trash-probe PRIVATE Qt6::Core KF6::KIOCore)
endif()
