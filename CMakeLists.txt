cmake_minimum_required(VERSION 3.25)

project(CubaseMCP VERSION 0.6.0 LANGUAGES C CXX OBJCXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_ARCHITECTURES arm64)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(CUBASE_MCP_BUILD_TESTHOST "Build cubase-mcp-testhost (MCP server without Cubase, for protocol tests)" ON)

# The VST3 SDK asks xcodebuild for the Xcode version, which fails with only the Command Line Tools.
if(APPLE AND NOT DEFINED ENV{XCODE_VERSION})
    execute_process(COMMAND xcodebuild -version OUTPUT_VARIABLE _xcode ERROR_QUIET)
    if(NOT _xcode MATCHES "Xcode [0-9]")
        set(ENV{XCODE_VERSION} 16.0)
        set(XCODE_VERSION 16.0)
    endif()
endif()

set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_MODULE_INFO OFF CACHE BOOL "" FORCE)

set(vst3sdk_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vst3sdk)
add_subdirectory(${vst3sdk_SOURCE_DIR} ${PROJECT_BINARY_DIR}/vst3sdk)
smtg_enable_vst3_sdk()

# The extension that Cubase loads (CubaseMCP.vst3)
smtg_add_vst3plugin(CubaseMCP
    source/plugin.cpp
    source/host_bridge.cpp
    source/introspect.cpp
    source/mcp_server.cpp
    source/tools.cpp
    source/macui.cpp
    source/audio_analysis.cpp
    source/project_api.cpp
    source/compat.cpp
    source/abi_resolver.cpp
    source/iids.cpp
    ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
)
target_include_directories(CubaseMCP PRIVATE third_party)
target_link_libraries(CubaseMCP PRIVATE sdk sqlite3 objc "-framework CoreFoundation")
smtg_target_set_bundle(CubaseMCP
    BUNDLE_IDENTIFIER io.github.johannhartmann.cubase-mcp
    COMPANY_NAME "cubase-mcp"
)

# The MCP server with Cubase stubbed out, for protocol and schema tests (tests/protocol_test.py)
if(CUBASE_MCP_BUILD_TESTHOST)
    add_executable(cubase-mcp-testhost
        tests/testhost.cpp
        source/mcp_server.cpp
        source/tools.cpp
        source/macui.cpp
        source/audio_analysis.cpp
        source/project_api.cpp
        source/compat.cpp
        source/abi_resolver.cpp
    )
    target_include_directories(cubase-mcp-testhost PRIVATE source third_party)
    target_link_libraries(cubase-mcp-testhost PRIVATE pluginterfaces sqlite3 objc "-framework CoreFoundation")

    # Code-fingerprint resolver against simulated Cubase updates (shifted vtables, changed code)
    add_executable(cubase-mcp-abi-test tests/abi_test.cpp)
    target_include_directories(cubase-mcp-abi-test PRIVATE source third_party)
endif()
