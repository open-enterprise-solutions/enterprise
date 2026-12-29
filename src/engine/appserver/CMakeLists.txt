cmake_minimum_required(VERSION 3.16)

set(APPSERVER_SOURCES
    main.cpp
    appServer.cpp
    clientListener.cpp
)

add_executable(appserver ${APPSERVER_SOURCES})

set_target_properties(appserver PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if(WIN32)
    set_target_properties(appserver PROPERTIES WIN32_EXECUTABLE FALSE)
    # its resources, the programs' manifest and the servers', as its project has them (appserver.vcxproj)
    target_sources(appserver PRIVATE appserver.rc ${CMAKE_SOURCE_DIR}/src/engine/core/program.manifest
        ${CMAKE_SOURCE_DIR}/src/engine/core/server.manifest)
endif()

target_compile_definitions(appserver PRIVATE NOPCH)

target_include_directories(appserver PRIVATE
    ${CMAKE_SOURCE_DIR}/src/engine
    ${CMAKE_SOURCE_DIR}/src/engine/backend
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(appserver PRIVATE
    frmserver
    backend
    wx::base
)

find_package(Threads REQUIRED)
target_link_libraries(appserver PRIVATE Threads::Threads)

# The program was called `daemon` until 2026-10-01. The nightly workflow is run from master, which still asks
# for `--target … daemon …`; this keeps that request building the application server until master moves.
add_custom_target(daemon DEPENDS appserver)
