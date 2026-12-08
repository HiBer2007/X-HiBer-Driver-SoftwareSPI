# -----------------------------------------------------------------------------
# X-HiBer-Driver-SoftwareSPI
#
# 软件模拟 SPI（GPIO 位操作）驱动库：**驱动程序库**，直接操纵硬件寄存器
# （BSRR/IDR/RCC/MODER/DWT），不经过 HAL。
#
# 模块：
#   xhiber_sspi    位操作引擎 + 独占登记 + C 兼容层
#   （仅在能拿到 CMSIS 设备头的工程里编译出实体；纯模块工程包含头文件无副作用）
#
# 依赖：X-HiBer-OS 的 xh_def.h（状态码/屏障）。
# 上游：X-HiBer-Driver-IMU 把本库作为软件模拟通道的可选后端
#      （XH_IMU_v1_BUS_KIND_SOFTWARE）。
# 用法：
#   add_subdirectory(submodules/X-HiBer-Driver-SoftwareSPI)
#   target_link_libraries(app PRIVATE xhiber_sspi)
# -----------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.20)

project(X-HiBer-Driver-SoftwareSPI VERSION 0.1.0 LANGUAGES C CXX)

set(XH_SSPI_LIB_TYPE "STATIC" CACHE STRING "X-HiBer-Driver-SoftwareSPI library type: STATIC or OBJECT")
set_property(CACHE XH_SSPI_LIB_TYPE PROPERTY STRINGS STATIC OBJECT)

set(XH_SSPI_C_STANDARD 23)
set(XH_SSPI_CXX_STANDARD 17)

if(NOT XH_SSPI_LIB_TYPE MATCHES "^(STATIC|OBJECT)$")
    message(FATAL_ERROR "X-HiBer-Driver-SoftwareSPI: XH_SSPI_LIB_TYPE must be STATIC or OBJECT")
endif()

add_library(xhiber_sspi ${XH_SSPI_LIB_TYPE}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/driver/xh_sspi.cpp
)
add_library(XH::sspi ALIAS xhiber_sspi)

target_include_directories(xhiber_sspi PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

set_target_properties(xhiber_sspi PROPERTIES
    C_STANDARD ${XH_SSPI_C_STANDARD}
    C_STANDARD_REQUIRED ON
    CXX_STANDARD ${XH_SSPI_CXX_STANDARD}
    CXX_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE OFF
)

target_compile_definitions(xhiber_sspi PUBLIC
    XH_SSPI_VERSION_STRING_VALUE="${PROJECT_VERSION}"
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(xhiber_sspi PRIVATE -Wall -Wextra)
endif()

# 依赖：xh_def.h 来自 X-HiBer-OS 的接口头
if(TARGET xhiber_os)
    target_link_libraries(xhiber_sspi PUBLIC xhiber_os)
endif()

# CMSIS 设备头（GPIO_TypeDef/RCC/DWT）由 MCU 工程的接口目标提供
if(TARGET stm32cubemx)
    target_link_libraries(xhiber_sspi PRIVATE stm32cubemx)
    message(STATUS "X-HiBer-Driver-SoftwareSPI: MCU headers available, driver entity compiled")
endif()

message(STATUS "X-HiBer-Driver-SoftwareSPI: type = ${XH_SSPI_LIB_TYPE}")
