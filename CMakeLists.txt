cmake_minimum_required(VERSION 3.16)

project(cuttlefish-terminal VERSION 0.8.0 LANGUAGES CXX)

# Without a build type nothing would be optimised.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
include(CTest)

find_package(CutefishToolkit REQUIRED)
find_package(PkgConfig REQUIRED)

add_subdirectory(lib)

add_executable(${PROJECT_NAME}
    src/findbar.cpp
    src/main.cpp
    src/processhelper.cpp
    src/settingsdialog.cpp
    src/terminalpage.cpp
    src/terminalpane.cpp
    src/terminalsettings.cpp
    src/terminalwindow.cpp
    src/terminalwindowdialogs.cpp
    src/updater.cpp
    src/windows.cpp
)
target_include_directories(${PROJECT_NAME} PRIVATE src)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    CUTTLEFISH_TERMINAL_VERSION="${PROJECT_VERSION}")
target_link_libraries(${PROJECT_NAME} PRIVATE terminal-display)

install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY shell-integration DESTINATION ${CMAKE_INSTALL_DATADIR}/cuttlefish-terminal)

cutefish_add_translations(cuttlefish-terminal SOURCES src DESKTOP_FILES cuttlefish-terminal.desktop)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/cuttlefish-terminal.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
