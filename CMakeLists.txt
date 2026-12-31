cmake_minimum_required(VERSION 3.16)
project(ParticleVulkanLab LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(PARTICLE_VULKAN "Build the native Vulkan renderer" ON)
if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /EHsc)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "OHOS")
    add_compile_options(-Wno-unused-command-line-argument)
endif()
include(CTest)
find_package(Threads REQUIRED)
add_library(particle_core src/Model.cpp src/FrameMailbox.cpp)
target_include_directories(particle_core PUBLIC include)
target_link_libraries(particle_core PUBLIC Threads::Threads)
if(BUILD_TESTING)
    foreach(test IN ITEMS model mailbox)
        add_executable(${test}_test tests/${test}_test.cpp)
        target_link_libraries(${test}_test PRIVATE particle_core)
        add_test(NAME ${test} COMMAND ${test}_test)
    endforeach()
endif()

if(NOT PARTICLE_VULKAN)
    return()
endif()

find_program(GLSLANG_VALIDATOR NAMES glslangValidator glslang
             HINTS "$ENV{VULKAN_SDK}/Bin" NO_CMAKE_FIND_ROOT_PATH)
if(NOT GLSLANG_VALIDATOR)
    message(FATAL_ERROR "Set GLSLANG_VALIDATOR to the host glslangValidator executable")
endif()
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${generated}")
foreach(shader IN ITEMS capture.comp simulate.comp local.comp blocks.comp scatter.comp
                        clip.comp source.vert source.frag sprite.vert sprite.frag)
    string(REPLACE "." "_" symbol "${shader}")
    set(binary "${generated}/${shader}.spv")
    set(header "${generated}/${shader}.hpp")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.0
                "-I${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" -o "${binary}"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT=${binary}" "-DOUTPUT=${header}"
                "-DSYMBOL=${symbol}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.cmake"
        DEPENDS shaders/${shader} shaders/model.glsl shaders/scan.glsl tools/embed.cmake
        VERBATIM)
    list(APPEND headers "${header}")
endforeach()
add_custom_target(spirv DEPENDS ${headers})
