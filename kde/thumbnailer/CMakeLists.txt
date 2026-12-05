cmake_minimum_required(VERSION 3.16)
project(dwarfsctl_thumbnailer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECMakeSettings)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Gui)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6KIO REQUIRED)

add_executable(dwarfsctl-thumbnailer src/main.cpp src/thumbnailrender.cpp)
target_link_libraries(dwarfsctl-thumbnailer PRIVATE Qt6::Core Qt6::Gui)

target_include_directories(dwarfsctl-thumbnailer PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../common
)

configure_file(src/dwarfsthumbnail.json.in dwarfsthumbnail.json @ONLY)

kcoreaddons_add_plugin(dwarfsthumbnail
    SOURCES src/dwarfsthumbnail.cpp src/thumbnailrender.cpp
    INSTALL_NAMESPACE "kf6/thumbcreator")
target_link_libraries(dwarfsthumbnail PRIVATE KF6::KIOGui)
target_compile_definitions(dwarfsthumbnail PRIVATE
    DWARFSCTL_THUMBNAIL_METADATA_FILE="${CMAKE_CURRENT_BINARY_DIR}/dwarfsthumbnail.json")

install(TARGETS dwarfsctl-thumbnailer RUNTIME DESTINATION bin)
install(FILES dwarfs-thumbnailer.desktop DESTINATION share/thumbnailers)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(tst_native_thumbnail tests/tst_native_thumbnail.cpp)
    target_link_libraries(tst_native_thumbnail PRIVATE Qt6::Gui Qt6::Test KF6::KIOGui KF6::CoreAddons)
    target_compile_definitions(tst_native_thumbnail PRIVATE
        DWARFSCTL_THUMBNAIL_PLUGIN="$<TARGET_FILE:dwarfsthumbnail>")
    add_dependencies(tst_native_thumbnail dwarfsthumbnail)
    add_test(NAME native_thumbnail COMMAND tst_native_thumbnail)
    set_tests_properties(native_thumbnail PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 15)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME thumbnail_render COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/thumbnail.py $<TARGET_FILE:dwarfsctl-thumbnailer>)
endif()
