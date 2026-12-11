cmake_minimum_required(VERSION 3.16)
project(Landscapize LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT so the plugin has no runtime-DLL dependencies.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(OFX_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/openfx/include"
    CACHE PATH "Path to the OpenFX 'include' directory")

# --- The plugin: <build>/Landscapize.ofx.bundle/Contents/Win64/Landscapize.ofx
add_library(Landscapize MODULE src/Landscapize.cpp src/LandscapizeCore.h)
target_include_directories(Landscapize PRIVATE "${OFX_INCLUDE_DIR}" src)
set(BUNDLE_DIR "${CMAKE_BINARY_DIR}/Landscapize.ofx.bundle")
set_target_properties(Landscapize PROPERTIES
    PREFIX ""
    SUFFIX ".ofx"
    LIBRARY_OUTPUT_DIRECTORY "${BUNDLE_DIR}/Contents/Win64"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${BUNDLE_DIR}/Contents/Win64"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${BUNDLE_DIR}/Contents/Win64"
    LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO "${BUNDLE_DIR}/Contents/Win64")
if(MSVC)
    target_compile_options(Landscapize PRIVATE /W4 /O2 /fp:fast /EHsc)
    target_compile_definitions(Landscapize PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

# --- VEGAS application extension (C#, .NET Framework 4): auto-fits Pan/Crop for
#     events that use Landscapize. Built against the oldest installed VEGAS
#     scripting assembly; VEGAS resolves it to its own version at load time.
set(CSC_EXE "C:/Windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe")
file(GLOB _vegas_script_dlls "C:/Program Files/VEGAS/VEGAS Pro */ScriptPortal.Vegas.dll")
list(SORT _vegas_script_dlls)
list(LENGTH _vegas_script_dlls _n)
if(_n GREATER 0)
    list(GET _vegas_script_dlls 0 _oldest)
else()
    set(_oldest "")
endif()
set(VEGAS_SCRIPT_DLL "${_oldest}" CACHE FILEPATH
    "ScriptPortal.Vegas.dll to build the extension against (the oldest VEGAS you use)")
if(EXISTS "${CSC_EXE}" AND EXISTS "${VEGAS_SCRIPT_DLL}")
    set(EXT_SRC "${CMAKE_CURRENT_SOURCE_DIR}/extension/LandscapizeAutoFit.cs")
    set(EXT_OUT "${CMAKE_BINARY_DIR}/extension/Landscapize.VegasExtension.dll")
    file(TO_NATIVE_PATH "${EXT_SRC}" _src_n)
    file(TO_NATIVE_PATH "${EXT_OUT}" _out_n)
    file(TO_NATIVE_PATH "${VEGAS_SCRIPT_DLL}" _ref_n)
    add_custom_command(OUTPUT "${EXT_OUT}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/extension"
        COMMAND "${CSC_EXE}" /nologo /nowarn:1668 /target:library /optimize+ "/out:${_out_n}" "/r:${_ref_n}"
                /r:System.Windows.Forms.dll /r:System.Core.dll "${_src_n}"
        DEPENDS "${EXT_SRC}" VERBATIM)
    add_custom_target(VegasExtension ALL DEPENDS "${EXT_OUT}")
    message(STATUS "VEGAS extension: building against ${VEGAS_SCRIPT_DLL}")
else()
    message(STATUS "VEGAS extension: skipped (csc.exe or ScriptPortal.Vegas.dll not found)")
endif()

# --- Test harness: a minimal mock OFX host that loads the plugin and renders test frames.
option(LANDSCAPIZE_BUILD_TESTS "Build the mock-host test" ON)
if(LANDSCAPIZE_BUILD_TESTS)
    add_executable(host_test tests/host_test.cpp)
    target_include_directories(host_test PRIVATE "${OFX_INCLUDE_DIR}")
    target_compile_definitions(host_test PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    add_dependencies(host_test Landscapize)
endif()
