cmake_minimum_required(VERSION 3.20)
project(BriansTriadOS VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(triados_core INTERFACE)
target_include_directories(triados_core INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/core
    ${CMAKE_CURRENT_SOURCE_DIR}/hosts/linux
)

add_executable(triados cli/triados.cpp)
target_link_libraries(triados PRIVATE triados_core)

add_executable(core_test core/core_test.cpp)
target_link_libraries(core_test PRIVATE triados_core)

add_executable(linux_host_test hosts/linux/linux_host_test.cpp)
target_link_libraries(linux_host_test PRIVATE triados_core)

add_executable(wayland_shell_test hosts/linux/wayland_shell_test.cpp)
target_link_libraries(wayland_shell_test PRIVATE triados_core)

add_executable(wayland_tab_bar_test hosts/linux/wayland_tab_bar_test.cpp)
target_link_libraries(wayland_tab_bar_test PRIVATE triados_core)

add_executable(linux_clipboard_test hosts/linux/linux_clipboard_test.cpp)
target_link_libraries(linux_clipboard_test PRIVATE triados_core)

add_executable(kvm_supervisor_test hosts/linux/kvm_supervisor_test.cpp)
target_link_libraries(kvm_supervisor_test PRIVATE triados_core)
