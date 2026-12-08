/**
 * @file    xh_sspi.hpp
 * @brief   X-HiBer-Driver-SoftwareSPI 的权威接口（C++）。
 *
 * 这是**默认接口**；xh_sspi.h 里的 C 函数是浅封装兼容层。
 * 约定：无异常、无 RTTI、无动态分配；直接操纵寄存器（驱动级）。
 *
 * 用法（接入 X-HiBer-Driver-IMU 的软件模拟通道）：
 * @code
 *   XH::SSPI::v1::SoftwareSpi::Config scfg;
 *   scfg.sck  = {GPIOB, GPIO_PIN_3};
 *   scfg.mosi = {GPIOA, GPIO_PIN_7};
 *   scfg.miso = {GPIOB, GPIO_PIN_4};
 *   scfg.mode = XH_SSPI_v1_MODE3;          // BMI088
 *   scfg.half_period_ns = 250u;            // ~2 MHz
 *   XH::SSPI::v1::SoftwareSpi soft(scfg);
 *   soft.Init();                           // 直接配 RCC/MODER，不经 HAL
 *
 *   XH::IMU::v1::BMI088::Config icfg;
 *   icfg.bus = {.transfer = XH::SSPI::SoftwareSpi::BusTransfer, .ctx = &soft,
 *               .delay_ms = my_delay, ...};
 *   icfg.bus_kind = XH_IMU_v1_BUS_KIND_SOFTWARE;   // 显式标注：软件模拟通道
 * @endcode
 */
#ifndef XH_SSPI_HPP
#define XH_SSPI_HPP

#include "xh_sspi.h"

#ifdef XH_SSPI_MCU

namespace XH {
namespace SSPI {
/** @brief 当前默认 API 版本；将来加 v2 时把 inline 从 v1 换到 v2。 */
inline namespace v1 {

using Pin = XH_SSPI_v1_Pin;
using Mode = XH_SSPI_v1_Mode;
using Stats = XH_SSPI_v1_Stats;

/**
 * @brief 一条软件模拟 SPI 总线（SCK/MOSI/MISO 三根线的组合）。
 *
 * 独占：同一组线（任一引脚相同即视为冲突）只能被一个对象持有。
 * 拷贝被禁止；移动是持有权移交（登记表改写持有者，源对象立即失效）。
 */
class SoftwareSpi {
 public:
  /** @brief 配置（对象结构体传参）。 */
  struct Config {
    Pin sck;
    Pin mosi;
    Pin miso;
    Mode mode = XH_SSPI_v1_MODE3;
    uint32_t half_period_ns = 250u; /**< ~2 MHz；0 = 最快 */
    bool msb_first = true;
  };

  /** @brief 含参构造（登记独占；失败时 Held()=false，Init 返回 BUSY）。 */
  explicit SoftwareSpi(const Config &cfg);

  SoftwareSpi(const SoftwareSpi &) = delete;
  SoftwareSpi &operator=(const SoftwareSpi &) = delete;

  /** @brief 移动构造：接管独占登记与配置；源对象立即失效。 */
  SoftwareSpi(SoftwareSpi &&other) noexcept;
  /** @brief 移动赋值：释放自己的登记后接管 other 的；自赋值无操作。 */
  SoftwareSpi &operator=(SoftwareSpi &&other) noexcept;

  ~SoftwareSpi();

  /** @brief 构造时的独占登记是否成功。 */
  bool Held() const { return held_; }

  /** @brief 硬件初始化（直接写 RCC/MODER/OSPEEDR/PUPDR + DWT 使能）。 */
  XH_Status Init();

  /**
   * @brief 一次 len 字节全双工事务；片选由调用方管理。
   *        tx 为空时发 0x00；rx 为空时丢弃收到的字节。
   */
  XH_Status Transfer(const uint8_t *tx, uint8_t *rx, uint32_t len);

  /** @brief 读运行统计。 */
  XH_Status GetStats(Stats *out);

  /**
   * @brief XH_IMU_v1_BusOps.transfer 兼容入口（ctx = 本对象指针）。
   *        配 IMU 时把 bus_kind 标成 SOFTWARE。
   */
  static XH_Status BusTransfer(void *ctx, const uint8_t *tx, uint8_t *rx, uint32_t len);

  /**
   * @brief XH_IMU_v1_CsOps.set 兼容的片选写（低有效，直接写 BSRR）。
   * @param ctx XH_SSPI_v1_Pin*
   */
  static void PinSet(void *ctx, bool active);

 private:
  void BitOut(bool bit);
  bool BitIn();
  void HalfDelay();

  Config cfg_;
  uint32_t half_cycles_; /**< 半周期折算的 DWT 周期数 */
  bool held_;
  bool inited_;
  Stats stats_;
};

}  // namespace v1
}  // namespace SSPI
}  // namespace XH

#endif /* XH_SSPI_MCU */

#endif /* XH_SSPI_HPP */
