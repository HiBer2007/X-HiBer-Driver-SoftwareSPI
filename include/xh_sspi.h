/**
 * @file    xh_sspi.h
 * @brief   X-HiBer-Driver-SoftwareSPI —— 软件模拟 SPI（GPIO 位操作）驱动库。
 *
 * 定位：**驱动程序库**，不是软件模块库 —— 直接操纵硬件寄存器：
 *   - 引脚置位/复位走 GPIO **BSRR**（单条写指令，原子），读取走 **IDR**；
 *   - 引脚方向/上下拉/速率与端口时钟使能在 Init 里直接写 **RCC / MODER /
 *     OTYPER / OSPEEDR / PUPDR**，不经过 HAL；
 *   - 位时序用 **DWT 周期计数器**（Cortex-M3/4 精确忙等）。
 *
 * 与硬件 SPI 外设通道的关系（配置 X-HiBer-Driver-IMU 时要**显式标注通道
 * 类型**，硬件外设快得多）：
 *   - 硬件通道（XH_IMU_v1_BUS_KIND_HARDWARE）：SPI 外设 + DMA/中断，速率上限高；
 *   - 软件模拟（XH_IMU_v1_BUS_KIND_SOFTWARE，本库）：兜底场景 —— 引脚未映射到
 *     SPI 复用功能、外设被占满、或需要任意 GPIO 组合。
 *
 * 持有模型：一个软件 SPI 总线（SCK/MOSI/MISO 三根线的组合）同一时刻只能被
 * 一个对象持有；不可拷贝；可移动（移动 = 持有权移交，源对象立即失效）。
 *
 * 线序约定：片选由**调用方**（通常是上层器件驱动）管理，本库只管三根数据线，
 * Transfer 期间 SCK 起止都停在空闲电平。
 */
#ifndef XH_SSPI_H
#define XH_SSPI_H

#include "xh_def.h"

#include <stddef.h>

/* 本库直接操纵 MCU 寄存器，只在能拿到 CMSIS 设备头的工程里提供实体。 */
#if defined(__has_include)
#  if __has_include("stm32f4xx.h")
#    include "stm32f4xx.h"
#    define XH_SSPI_MCU 1
#  endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 版本字符串。 */
const char *XH_SSPI_v1_Version(void);

#ifdef XH_SSPI_MCU

/* ------------------------------------------------------------------------- */
/* 共享类型                                                                  */
/* ------------------------------------------------------------------------- */

/** @brief 引脚描述（驱动级：端口 + 位掩码，不走 HAL）。 */
typedef struct XH_SSPI_v1_Pin {
  GPIO_TypeDef *port; /**< GPIO 端口基址 */
  uint16_t mask;      /**< GPIO_PIN_x 位掩码 */
} XH_SSPI_v1_Pin;

/** @brief SPI 模式（CPOL/CPHA 组合）。 */
typedef enum XH_SSPI_v1_Mode : int32_t {
  XH_SSPI_v1_MODE0 = 0, /**< CPOL=0 CPHA=0：空闲低，前沿采样 */
  XH_SSPI_v1_MODE1 = 1, /**< CPOL=0 CPHA=1：空闲低，后沿采样 */
  XH_SSPI_v1_MODE2 = 2, /**< CPOL=1 CPHA=0：空闲高，前沿采样 */
  XH_SSPI_v1_MODE3 = 3   /**< CPOL=1 CPHA=1：空闲高，后沿采样（BMI088） */
} XH_SSPI_v1_Mode;

/** @brief 配置（对象结构体传参）。 */
typedef struct XH_SSPI_v1_Config {
  XH_SSPI_v1_Pin sck;   /**< 必填 */
  XH_SSPI_v1_Pin mosi;  /**< 必填 */
  XH_SSPI_v1_Pin miso;  /**< 必填 */
  int32_t mode;         /**< XH_SSPI_v1_Mode */
  uint32_t half_period_ns; /**< SCK 半周期目标（ns）；0 = 最快（不留隙） */
  bool msb_first;       /**< BMI088 = true */
} XH_SSPI_v1_Config;

/** @brief 运行统计。 */
typedef struct XH_SSPI_v1_Stats {
  uint32_t bytes;  /**< 完成的传输字节数 */
  uint32_t errors; /**< 非法调用次数（空参数/未初始化） */
} XH_SSPI_v1_Stats;

/* ------------------------------------------------------------------------- */
/* C 兼容层：不透明句柄 + 调用者提供存储                                      */
/* ------------------------------------------------------------------------- */
typedef struct XH_SSPI_v1_Device XH_SSPI_v1_Device;
typedef XH_SSPI_v1_Device *XH_SSPI_v1_Handle;

/** @brief 存放一个对象所需字节数（按型号取最大，含裕量）。 */
#define XH_SSPI_v1_STORAGE_BYTES 64u
/** @brief 存储对齐要求。 */
#define XH_SSPI_v1_STORAGE_ALIGN 8u

/** @brief 对象实际需要的字节数。 */
uint32_t XH_SSPI_v1_SizeOf(void);

/** @brief 在调用者存储上构造对象（placement 构造，不分配内存）。 */
XH_Status XH_SSPI_v1_Create(void *storage, size_t storage_size,
                            const XH_SSPI_v1_Config *cfg, XH_SSPI_v1_Handle *out);

/**
 * @brief 调用析构并释放独占登记（只做显式析构，不做任何 free/delete）。
 *        每个句柄只能调用一次；存储归还调用者。
 */
void XH_SSPI_v1_Destroy(XH_SSPI_v1_Handle bus);

/** @brief 独占登记是否成功。 */
uint32_t XH_SSPI_v1_Held(XH_SSPI_v1_Handle bus);

/**
 * @brief 硬件初始化：端口时钟使能、SCK/MOSI 配推挽极高速输出、MISO 配输入，
 *        SCK 置空闲电平，DWT 使能。**直接写寄存器，不经过 HAL。 */
XH_Status XH_SSPI_v1_Init(XH_SSPI_v1_Handle bus);

/**
 * @brief 一次 len 字节全双工事务。
 *        签名与 X-HiBer-Driver-IMU 的 XH_IMU_v1_BusOps.transfer 完全一致，
 *        ctx 直接传本句柄即可接入。片选由调用方管理。
 *        tx 为空时发 0x00；rx 为空时丢弃收到的字节。
 */
XH_Status XH_SSPI_v1_Transfer(void *bus, const uint8_t *tx, uint8_t *rx, uint32_t len);

/** @brief 读运行统计。 */
XH_Status XH_SSPI_v1_GetStats(XH_SSPI_v1_Handle bus, XH_SSPI_v1_Stats *out);

/**
 * @brief 片选写（低有效）。
 *        签名与 XH_IMU_v1_CsOps.set 一致，ctx 传 XH_SSPI_v1_Pin*。
 *        同样直接写 BSRR。
 */
void XH_SSPI_v1_PinSet(void *pin, bool active);

#endif /* XH_SSPI_MCU */

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* XH_SSPI_H */
