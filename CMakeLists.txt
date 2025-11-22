cmake_minimum_required(VERSION 3.20)
project(DeadStorePass LANGUAGES CXX C)

find_package(LLVM REQUIRED CONFIG)
message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION}")
message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")

list(APPEND CMAKE_MODULE_PATH "${LLVM_CMAKE_DIR}")
include(AddLLVM)

include_directories(${LLVM_INCLUDE_DIRS})
add_definitions(${LLVM_DEFINITIONS})

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(DeadStorePass MODULE src/DeadStorePass.cpp)


set_target_properties(DeadStorePass PROPERTIES PREFIX "")
llvm_update_compile_flags(DeadStorePass)


if(LLVM_LINK_LLVM_DYLIB)
    message(STATUS "Linking against monolithic libLLVM")
    target_link_libraries(DeadStorePass PRIVATE LLVM)
else()
    message(STATUS "Linking against individual LLVM components")
    llvm_map_components_to_libnames(llvm_libs 
        Core 
        Support 
        Passes 
        IRReader
        Analysis
        TransformUtils
    )
    target_link_libraries(DeadStorePass PRIVATE ${llvm_libs})
endif()