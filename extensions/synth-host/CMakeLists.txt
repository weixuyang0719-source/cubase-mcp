cmake_minimum_required(VERSION 3.25)
project(SynthHostTools LANGUAGES CXX C)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR (CMAKE_VS_PLATFORM_NAME AND NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64"))
    message(FATAL_ERROR "Use MSVC for Windows x64.")
endif()

set(SDK "$ENV{VST3_SDK}" CACHE PATH "Local VST3 SDK source root")
foreach(part CMakeLists.txt LICENSE.txt base cmake pluginterfaces public.sdk)
    if(NOT EXISTS "${SDK}/${part}")
        message(FATAL_ERROR "Missing VST3 SDK entry '${part}'. Set -DSDK to a complete local SDK.")
    endif()
endforeach()

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
add_subdirectory("${SDK}" sdk EXCLUDE_FROM_ALL)

# The platform loader and memory stream are compiled from the local SDK.
add_library(host_support STATIC
    "${SDK}/public.sdk/source/vst/hosting/module_win32.cpp"
    "${SDK}/public.sdk/source/common/memorystream.cpp")
target_link_libraries(host_support PUBLIC sdk sdk_hosting)
target_compile_features(host_support PUBLIC cxx_std_17)
target_compile_definitions(host_support PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)

add_executable(PatchDesk native/desk.cpp)
add_executable(Wire native/wire.cpp)
add_executable(NexusGraph native/NexusGraph.cpp)
target_compile_definitions(PatchDesk PRIVATE PATCH_DESK_PREVIEW)
target_link_libraries(NexusGraph PRIVATE uiautomationcore)
target_compile_features(NexusGraph PRIVATE cxx_std_20)
foreach(tool PatchDesk Wire NexusGraph)
    target_link_libraries(${tool} PRIVATE host_support)
    target_compile_options(${tool} PRIVATE /utf-8 /guard:cf /GS /fp:precise)
    target_link_options(${tool} PRIVATE /DYNAMICBASE /NXCOMPAT /guard:cf)
    set_target_properties(${tool} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/host/$<CONFIG>")
endforeach()

add_custom_target(SynthHost ALL
    COMMAND "${CMAKE_COMMAND}" "-DHOST_DIR=$<TARGET_FILE_DIR:PatchDesk>"
        "-DSDK=${SDK}" -P "${CMAKE_CURRENT_SOURCE_DIR}/manifest.cmake"
    DEPENDS PatchDesk Wire NexusGraph
    VERBATIM)

enable_testing()
foreach(tool PatchDesk Wire NexusGraph)
    add_test(NAME ${tool}.startup
        COMMAND "${CMAKE_COMMAND}" "-DWORKER=$<TARGET_FILE:${tool}>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check.cmake")
endforeach()
