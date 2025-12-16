cmake_minimum_required(VERSION 3.10)
project(vkmarcher)
set(CMAKE_CXX_STANDARD 17)

add_executable(vkmarcher src/main.cpp)

# add_subdirectory(src/shaders)
# add_dependencies(vkmarcher shaders)
# target_compile_definitions(vkmarcher PUBLIC MARCH_SHADER_FILENAME="${SHADERS_BUILD_DIR}/march.spv")
target_compile_definitions(vkmarcher PUBLIC CAMERACONFIG_FILENAME="camera.txt")

find_package(Vulkan)
include_directories(${Vulkan_INCLUDE_DIR})
target_link_libraries(vkmarcher ${Vulkan_LIBRARY})

install(FILES "${CMAKE_SOURCE_DIR}/camera.txt" DESTINATION "${CMAKE_INSTALL_PREFIX}/bin")
install(TARGETS vkmarcher)
