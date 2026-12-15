cmake_minimum_required(VERSION 3.16)

set(LAUNCHER_SOURCES
    connectionDB.cpp
    launcher.cpp
    launcher_res.cpp
    mainApp.cpp
)

add_executable(launcher ${LAUNCHER_SOURCES})

set_target_properties(launcher PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if(WIN32)
    set_target_properties(launcher PROPERTIES WIN32_EXECUTABLE TRUE)
    # its resources - the icon wxICON(oes) loads - and the programs' manifest, as its project has them (launcher.vcxproj)
    target_sources(launcher PRIVATE launcher.rc ${CMAKE_SOURCE_DIR}/src/engine/core/program.manifest)
endif()

# A BUNDLE OF ITS OWN, like the studio's and the enterprise's: CMake's default Info.plist leaves the bundle
# identifier EMPTY, and the launcher was the only one of the three apps built that way.
if(APPLE)
    set_target_properties(launcher PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist"
    )
    # The platform's one icon, the file the studio's bundle carries.
    set(OES_ICON "${CMAKE_SOURCE_DIR}/src/engine/appstudio/resources/oes.icns")
    set_source_files_properties(${OES_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    target_sources(launcher PRIVATE ${OES_ICON})
endif()

target_compile_definitions(launcher PRIVATE NOPCH)

target_include_directories(launcher PRIVATE
    ${CMAKE_SOURCE_DIR}/src/engine
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# Its window and dialog place the kit's controls (deskgui/); a server's base is reached by the client protocol, and
# the rest is the core's. NO BACKEND: the launcher holds no base, it lists them and starts the programs that open them.
target_link_libraries(launcher PRIVATE
    deskgui
    protocol
    core
    wx::core wx::base
)
