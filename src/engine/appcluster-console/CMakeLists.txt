# =============================================================================
# OES Enterprise — the console of the application clusters
# The clusters a person steers and the bases in each (appClusterConsole.h): added, changed and taken away over the
# cluster's control socket (core/server/clusterConnection.h). Its window is the desktop library's; no backend: it opens no
# base, the clusters' servers do.
# =============================================================================

cmake_minimum_required(VERSION 3.16)

set(APPCLUSTER_CONSOLE_SOURCES
    appClusterConsole.cpp
    clusterList.cpp
    consoleDialog.cpp
    consoleFrame.cpp
)

add_executable(appcluster-console ${APPCLUSTER_CONSOLE_SOURCES})

set_target_properties(appcluster-console PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if(WIN32)
    set_target_properties(appcluster-console PROPERTIES WIN32_EXECUTABLE TRUE)
    # its resources - the icon wxICON(oes) loads - and the programs' manifest, as its project has them (appcluster-console.vcxproj)
    target_sources(appcluster-console PRIVATE appcluster-console.rc ${CMAKE_SOURCE_DIR}/src/engine/core/program.manifest)
endif()

# A bundle of its own, as the launcher's.
if(APPLE)
    set_target_properties(appcluster-console PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist"
    )
    # The platform's one icon, the file the studio's bundle carries.
    set(OES_ICON "${CMAKE_SOURCE_DIR}/src/engine/appstudio/resources/oes.icns")
    set_source_files_properties(${OES_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    target_sources(appcluster-console PRIVATE ${OES_ICON})
endif()

target_compile_definitions(appcluster-console PRIVATE NOPCH)

target_include_directories(appcluster-console PRIVATE
    ${CMAKE_SOURCE_DIR}/src/engine
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# An address is read and a server's certificate trusted as a client does it (protocol/connectionServer.h).
target_link_libraries(appcluster-console PRIVATE
    deskgui
    protocol
    core
    wx::core wx::base
)
