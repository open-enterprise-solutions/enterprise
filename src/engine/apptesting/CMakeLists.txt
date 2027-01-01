cmake_minimum_required(VERSION 3.16)

# The testing application — apptesting.exe, the application's scenarios run (mainApp.h says what it is). It links the thin client's
# core alone, as the workspace does.
set(APPTESTING_SOURCES
    mainApp.cpp
    unattendedRun.cpp
    mainFrame/mainFrameTesting.cpp
    docManager/docViewScenarioRun.cpp
    mainFrame/scenariosWindow.cpp
)

add_executable(apptesting ${APPTESTING_SOURCES})

set_target_properties(apptesting PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if(WIN32)
    set_target_properties(apptesting PROPERTIES WIN32_EXECUTABLE TRUE)
    # its resources - the icon wxICON(oes) loads - and the programs' manifest, as its project has them (apptesting.vcxproj)
    target_sources(apptesting PRIVATE apptesting.rc ${CMAKE_SOURCE_DIR}/src/engine/core/program.manifest)
endif()

if(APPLE)
    set_target_properties(apptesting PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist"
    )
    set(OES_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/oes.icns")
    set_source_files_properties(${OES_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    target_sources(apptesting PRIVATE ${OES_ICON})
endif()

target_compile_definitions(apptesting PRIVATE NOPCH)

target_include_directories(apptesting PRIVATE
    ${CMAKE_SOURCE_DIR}/src/engine
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(apptesting PRIVATE
    protocol
    frmclient
    wx::core wx::base
)
