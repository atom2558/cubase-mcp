cmake_minimum_required(VERSION 3.25)

project(CubaseMCP VERSION 0.5.2 LANGUAGES C CXX OBJCXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_OSX_ARCHITECTURES arm64)

set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_MODULE_INFO OFF CACHE BOOL "" FORCE)

set(vst3sdk_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vst3sdk)
add_subdirectory(${vst3sdk_SOURCE_DIR} ${PROJECT_BINARY_DIR}/vst3sdk)
smtg_enable_vst3_sdk()

smtg_add_vst3plugin(FlowMCPBridge
    source/plugin.cpp
    source/host_bridge.cpp
    source/introspect.cpp
    source/mcp_server.cpp
    source/iids.cpp
    source/project_api.cpp
    ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
)
target_include_directories(FlowMCPBridge PRIVATE third_party)
target_link_libraries(FlowMCPBridge PRIVATE sdk)
smtg_target_set_bundle(FlowMCPBridge
    BUNDLE_IDENTIFIER com.cubase-flow-mcp.bridge
    COMPANY_NAME "cubase-mcp"
)
