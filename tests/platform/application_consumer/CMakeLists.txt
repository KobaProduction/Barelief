cmake_minimum_required(VERSION 3.30)
project(application_consumer LANGUAGES CXX)

find_package(BareliefCore CONFIG REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Network)
add_library(numeric_array_codec ALIAS BareliefCore::numeric_array_codec)
add_subdirectory("${BARELIEF_APPLICATION_SOURCE_ROOT}/application" application)
add_subdirectory("${BARELIEF_APPLICATION_SOURCE_ROOT}/presentation/ports" session)

add_executable(application_public_consumer main.cpp)
target_compile_features(application_public_consumer PRIVATE cxx_std_20)
target_link_libraries(application_public_consumer PRIVATE BareliefApplication::Session)
