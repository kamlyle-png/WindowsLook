cmake_minimum_required(VERSION 3.22)
project(windowslook_ml LANGUAGES CXX)
if(NOT WIN32)
  message(FATAL_ERROR "Windows is required for DPAPI and camera integration")
endif()
find_package(OpenVINO REQUIRED COMPONENTS Runtime)
find_package(OpenCV 4.8 REQUIRED COMPONENTS core imgproc objdetect dnn highgui videoio)
add_executable(windowslook_ml main.cpp)
target_compile_features(windowslook_ml PRIVATE cxx_std_17)
target_compile_definitions(windowslook_ml PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(windowslook_ml PRIVATE openvino::runtime ${OpenCV_LIBS} crypt32 bcrypt)
target_include_directories(windowslook_ml PRIVATE ${OpenCV_INCLUDE_DIRS})

target_link_libraries(windowslook_ml PRIVATE gdiplus.lib)


add_executable(WindowsLookService WindowsLookService.cpp)
target_compile_definitions(WindowsLookService PRIVATE UNICODE _UNICODE)

