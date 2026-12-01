cmake_minimum_required(VERSION 3.15)
project(OptiRest LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenCV REQUIRED)
find_package(dlib REQUIRED)

add_executable(OptiRest WIN32
    "main.cpp"
)

if(MSVC)
    target_link_options(OptiRest PRIVATE "/ENTRY:mainCRTStartup")
endif()

target_include_directories(OptiRest PRIVATE
    ${OpenCV_INCLUDE_DIRS}
)

target_link_libraries(OptiRest PRIVATE
    ${OpenCV_LIBS}
    dlib::dlib
)