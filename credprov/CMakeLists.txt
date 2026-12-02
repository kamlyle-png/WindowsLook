cmake_minimum_required(VERSION 3.20)
project(WindowsLookCredProv LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

add_library(WindowsLookCredProv SHARED
    Dll.cpp
    WindowsLookProvider.cpp
    WindowsLookCredential.cpp
    WindowsLookCredProv.def
)

target_compile_definitions(WindowsLookCredProv PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_link_libraries(WindowsLookCredProv PRIVATE
    secur32.lib
    credui.lib
    shlwapi.lib
    ole32.lib
    uuid.lib
    advapi32.lib
)


