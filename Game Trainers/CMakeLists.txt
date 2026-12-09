cmake_minimum_required(VERSION 3.15)

project(GameTrainers LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/AddTrainer.cmake)

add_subdirectory(common)

# The UI demo: every widget at once, with no game (demo/CMakeLists.txt). Not a trainer.
add_subdirectory(demo)

# Determine current platform
if(CMAKE_GENERATOR_PLATFORM STREQUAL "x64" OR CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(CURRENT_PLATFORM "x64")
else()
    set(CURRENT_PLATFORM "x86")
endif()

message(STATUS "Building for platform: ${CURRENT_PLATFORM}")

file(GLOB TRAINER_CMAKE_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/trainers/*/CMakeLists.txt")
list(SORT TRAINER_CMAKE_FILES)

foreach(TRAINER_CMAKE_FILE ${TRAINER_CMAKE_FILES})
    get_filename_component(TRAINER_DIR "${TRAINER_CMAKE_FILE}" DIRECTORY)
    get_filename_component(TRAINER_FOLDER "${TRAINER_DIR}" NAME)

    # The manifest's ARCH is read here, before add_subdirectory(), so that a trainer for the other
    # platform is never configured at all.
    file(READ "${TRAINER_CMAKE_FILE}" TRAINER_CMAKE_CONTENT)
    if(NOT TRAINER_CMAKE_CONTENT MATCHES "add_trainer")
        message(WARNING "Skipping ${TRAINER_FOLDER}: its CMakeLists.txt is not an add_trainer() call")
        continue()
    endif()
    if(NOT TRAINER_CMAKE_CONTENT MATCHES "ARCH[ \t]+\"?([A-Za-z0-9_]+)\"?")
        message(WARNING "Skipping ${TRAINER_FOLDER}: add_trainer() must declare ARCH")
        continue()
    endif()
    set(TRAINER_ARCH "${CMAKE_MATCH_1}")

    if(TRAINER_ARCH STREQUAL CURRENT_PLATFORM)
        message(STATUS "Adding: ${TRAINER_FOLDER} (${TRAINER_ARCH})")
        add_subdirectory("${TRAINER_DIR}")
    else()
        message(STATUS "Skipping: ${TRAINER_FOLDER} (requires ${TRAINER_ARCH}, building for ${CURRENT_PLATFORM})")
    endif()
endforeach()
