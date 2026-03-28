cmake_minimum_required(VERSION 3.10)
project(VkLayerPresentFix C)

find_package(Vulkan REQUIRED)

add_library(VkLayer_steamvr_present_fix SHARED layer.c)
target_include_directories(VkLayer_steamvr_present_fix PRIVATE ${Vulkan_INCLUDE_DIRS})
target_link_libraries(VkLayer_steamvr_present_fix PRIVATE dl)
set_target_properties(VkLayer_steamvr_present_fix PROPERTIES PREFIX "")
