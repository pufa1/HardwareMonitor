cmake_minimum_required(VERSION 3.20)
project(SampleFanPlugin LANGUAGES CXX)

add_library(SampleFanPlugin SHARED sample_fan_plugin.cpp)
target_include_directories(SampleFanPlugin PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../include)
target_compile_features(SampleFanPlugin PRIVATE cxx_std_20)
set_target_properties(SampleFanPlugin PROPERTIES OUTPUT_NAME "SampleFanPlugin")
