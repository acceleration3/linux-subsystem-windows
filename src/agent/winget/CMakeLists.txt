# lsw-agent.exe --winget: the Windows Package Manager's COM API as JSON lines (see mode.hpp).
add_library(lsw_agent_winget STATIC
    src/winget_mode.cpp
    src/request.cpp
    src/records.cpp
    src/winrt_support.cpp
    src/deployment.cpp
)

target_include_directories(lsw_agent_winget PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

target_link_libraries(lsw_agent_winget
    PUBLIC
        LSW::CompileOptions
    PRIVATE
        nlohmann_json::nlohmann_json
        ole32
        runtimeobject
)

target_compile_definitions(lsw_agent_winget PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

# The API's metadata ships next to lsw-agent.exe: Microsoft.Management.Deployment.winmd from
# lib/uap10.0 of the NuGet package Microsoft.WindowsPackageManager.ComInterop 1.29.380 (MIT,
# packaging/licenses/winget-cli-LICENSE), sha256
# b101a7a50b4698af369a57ec4cfbcd2df934333e2b4b8fe4ba27968f3faf7d69. A newer App Installer still
# reads it: winget only adds interfaces.
set(LSW_WINGET_METADATA "${CMAKE_CURRENT_SOURCE_DIR}/metadata/Microsoft.Management.Deployment.winmd"
    CACHE INTERNAL "winget's COM API metadata, shipped next to lsw-agent.exe")
