/**
 * @file    xh_sspi.cpp
 * @brief   X-HiBer-Driver-SoftwareSPI 驱动层：软件模拟 SPI 的直接寄存器实现。
 *
 * 全程不经过 HAL：
 *   - 置位/复位：GPIO BSRR（原子单写）；读取：IDR；
 *   - 初始化：RCC->AHB1ENR 使能端口时钟，MODER/OTYPER/OSPEEDR/PUPDR 直接配置；
 *   - 位时序：DWT->CYCCNT 忙等（Cortex-M3/4）。
 *
 * 四种 SPI 模式的逐位时序（T=置位 R=读取 h=半周期延时）：
 *   MODE0 (空闲低，前沿=上升沿采样)：MOSI=T(bit) SCK=T R=h SCK=0 h
 *   MODE1 (空闲低，后沿=下降沿采样)：SCK=T MOSI=T(bit) h SCK=0 R h
 *   MODE2 (空闲高，前沿=下降沿采样)：MOSI=T(bit) SCK=0 R h SCK=T h
 *   MODE3 (空闲高，后沿=上升沿采样)：MOSI=T(bit) SCK=0 h SCK=T R h
 */
#include "xh_sspi.h"
#include "xh_sspi.hpp"

#ifdef XH_SSPI_MCU

#include <new>

namespace {

constexpr uint32_t kMaxBuses = 4u;

/** @brief 已登记的软件总线身份（三根引脚任一相同 = 同一组线）。 */
struct ClaimEntry {
  bool used;
  const void *owner;
  GPIO_TypeDef *port[3];
  uint16_t mask[3];
};

ClaimEntry s_claims[kMaxBuses];

bool SamePin(const ClaimEntry &e, uint32_t idx, const XH::SSPI::v1::Pin &p)
{
  return (e.port[idx] == p.port) && (e.mask[idx] == p.mask);
}

/** @brief 任一引脚相同即冲突（同一根线不能被两个对象驱动）。 */
bool Conflicts(const ClaimEntry &e, const XH::SSPI::v1::Pin pins[3])
{
  for (uint32_t i = 0u; i < 3u; ++i) {
    for (uint32_t j = 0u; j < 3u; ++j) {
      if (SamePin(e, i, pins[j])) {
        return true;
      }
    }
  }
  return false;
}

void ReleaseClaim(const void *owner)
{
  const uint32_t token = XH_IrqSave();
  for (uint32_t i = 0u; i < kMaxBuses; ++i) {
    if (s_claims[i].used && (s_claims[i].owner == owner)) {
      s_claims[i] = ClaimEntry{};
      break;
    }
  }
  XH_IrqRestore(token);
}

bool TransferClaim(const void *from, void *to)
{
  bool moved = false;
  const uint32_t token = XH_IrqSave();
  for (uint32_t i = 0u; i < kMaxBuses; ++i) {
    if (s_claims[i].used && (s_claims[i].owner == from)) {
      s_claims[i].owner = to;
      moved = true;
      break;
    }
  }
  XH_IrqRestore(token);
  return moved;
}

/* ---- 直接寄存器的引脚原语 ---- */

inline void PinOut(const XH::SSPI::v1::Pin &p, bool on)
{
  /* BSRR：低 16 位置位，高 16 位复位；单条写，原子且 1 周期生效 */
  p.port->BSRR = on ? static_cast<uint32_t>(p.mask)
                    : (static_cast<uint32_t>(p.mask) << 16);
}

inline bool PinIn(const XH::SSPI::v1::Pin &p)
{
  return (p.port->IDR & p.mask) != 0u;
}

inline uint32_t PinPos(uint16_t mask)
{
  uint32_t i = 0u;
  while ((i < 16u) && ((mask & static_cast<uint16_t>(1u << i)) == 0u)) {
    ++i;
  }
  return i * 2u;
}

void PortClockEnable(GPIO_TypeDef *port)
{
  const uint32_t idx = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(port) - GPIOA_BASE) / 0x400u;
  RCC->AHB1ENR |= (1u << idx);
}

/** @brief 推挽 + 极高速输出。 */
void ConfigOutput(const XH::SSPI::v1::Pin &p)
{
  const uint32_t pos = PinPos(p.mask);
  p.port->MODER = (p.port->MODER & ~(3u << pos)) | (1u << pos);
  p.port->OTYPER &= static_cast<uint32_t>(~p.mask);
  p.port->OSPEEDR |= (3u << pos);
  p.port->PUPDR &= ~(3u << pos);
}

/** @brief 输入（可选内部上拉）。 */
void ConfigInput(const XH::SSPI::v1::Pin &p, bool pull_up)
{
  const uint32_t pos = PinPos(p.mask);
  p.port->MODER &= ~(3u << pos);
  p.port->PUPDR = (p.port->PUPDR & ~(3u << pos)) | ((pull_up ? 1u : 0u) << pos);
}

/** @brief 采样沿后的短建立等待（几个周期，从器件侧看 MISO 早已稳定）。 */
inline void Settle()
{
  __asm volatile("nop\nnop\nnop" ::: "memory");
}

}  // namespace

namespace XH {
namespace SSPI {
inline namespace v1 {

/* ------------------------------------------------------------------------- */
/* 生命周期                                                                  */
/* ------------------------------------------------------------------------- */
SoftwareSpi::SoftwareSpi(const Config &cfg)
    : cfg_(cfg), half_cycles_(0u), held_(false), inited_(false), stats_()
{
  if ((cfg_.sck.port == nullptr) || (cfg_.mosi.port == nullptr) ||
      (cfg_.miso.port == nullptr) || (cfg_.sck.mask == 0u) || (cfg_.mosi.mask == 0u) ||
      (cfg_.miso.mask == 0u) || (cfg_.mode < XH_SSPI_v1_MODE0) ||
      (cfg_.mode > XH_SSPI_v1_MODE3)) {
    return;
  }

  const Pin pins[3] = {cfg_.sck, cfg_.mosi, cfg_.miso};
  const uint32_t token = XH_IrqSave();
  for (uint32_t i = 0u; i < kMaxBuses; ++i) {
    if (s_claims[i].used && Conflicts(s_claims[i], pins)) {
      XH_IrqRestore(token);
      return;
    }
  }
  for (uint32_t i = 0u; i < kMaxBuses; ++i) {
    if (!s_claims[i].used) {
      s_claims[i] = ClaimEntry{};
      s_claims[i].used = true;
      s_claims[i].owner = this;
      for (uint32_t j = 0u; j < 3u; ++j) {
        s_claims[i].port[j] = pins[j].port;
        s_claims[i].mask[j] = pins[j].mask;
      }
      held_ = true;
      break;
    }
  }
  XH_IrqRestore(token);
}

SoftwareSpi::SoftwareSpi(SoftwareSpi &&other) noexcept
    : cfg_(other.cfg_),
      half_cycles_(other.half_cycles_),
      held_(false),
      inited_(other.inited_),
      stats_(other.stats_)
{
  if (other.held_ && TransferClaim(static_cast<const void *>(&other), this)) {
    held_ = true;
    other.held_ = false;
  }
  other.inited_ = false;
}

SoftwareSpi &SoftwareSpi::operator=(SoftwareSpi &&other) noexcept
{
  if (this == &other) {
    return *this;
  }
  ReleaseClaim(static_cast<const void *>(this));
  held_ = false;
  cfg_ = other.cfg_;
  half_cycles_ = other.half_cycles_;
  inited_ = other.inited_;
  stats_ = other.stats_;
  if (other.held_ && TransferClaim(static_cast<const void *>(&other), this)) {
    held_ = true;
    other.held_ = false;
  }
  other.inited_ = false;
  return *this;
}

SoftwareSpi::~SoftwareSpi()
{
  ReleaseClaim(static_cast<const void *>(this));
}

/* ------------------------------------------------------------------------- */
/* 硬件初始化（直接寄存器）                                                   */
/* ------------------------------------------------------------------------- */
XH_Status SoftwareSpi::Init()
{
  if (!held_) {
    return XH_STATUS_BUSY;
  }

  PortClockEnable(cfg_.sck.port);
  PortClockEnable(cfg_.mosi.port);
  PortClockEnable(cfg_.miso.port);

  ConfigOutput(cfg_.sck);
  ConfigOutput(cfg_.mosi);
  ConfigInput(cfg_.miso, true); /* 内部上拉：MISO 悬空时读数确定 */

  /* 半周期折算成 DWT 周期数 */
  half_cycles_ = static_cast<uint32_t>(
      (static_cast<uint64_t>(cfg_.half_period_ns) * static_cast<uint64_t>(SystemCoreClock)) /
      1000000000ull);

  /* SCK 置空闲电平 */
  PinOut(cfg_.sck, (cfg_.mode == XH_SSPI_v1_MODE2) || (cfg_.mode == XH_SSPI_v1_MODE3));

#if defined(DWT_CTRL_CYCCNTENA_Msk)
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
#endif

  inited_ = true;
  return XH_STATUS_OK;
}

/* ------------------------------------------------------------------------- */
/* 逐位时序                                                                  */
/* ------------------------------------------------------------------------- */
void SoftwareSpi::BitOut(bool bit)
{
  PinOut(cfg_.mosi, bit);
}

bool SoftwareSpi::BitIn()
{
  return PinIn(cfg_.miso);
}

void SoftwareSpi::HalfDelay()
{
#if defined(DWT_CTRL_CYCCNTENA_Msk)
  if (half_cycles_ > 2u) {
    const uint32_t start = DWT->CYCCNT;
    while ((DWT->CYCCNT - start) < half_cycles_) {
    }
  }
#else
  (void)0;
#endif
}

XH_Status SoftwareSpi::Transfer(const uint8_t *tx, uint8_t *rx, uint32_t len)
{
  if (len == 0u) {
    return XH_STATUS_ARG_ERR;
  }
  if (!held_ || !inited_) {
    ++stats_.errors;
    return XH_STATUS_STATE_ERR;
  }

  const bool idle_high = (cfg_.mode == XH_SSPI_v1_MODE2) || (cfg_.mode == XH_SSPI_v1_MODE3);
  PinOut(cfg_.sck, idle_high);

  for (uint32_t b = 0u; b < len; ++b) {
    const uint8_t out = (tx != nullptr) ? tx[b] : 0x00u;
    uint8_t in = 0u;
    for (uint32_t i = 0u; i < 8u; ++i) {
      const uint32_t bit_idx = cfg_.msb_first ? (7u - i) : i;
      const bool bit = ((out >> bit_idx) & 0x01u) != 0u;
      bool in_bit = false;
      switch (cfg_.mode) {
        case XH_SSPI_v1_MODE0:
          BitOut(bit);
          PinOut(cfg_.sck, true);
          Settle();
          in_bit = BitIn();
          HalfDelay();
          PinOut(cfg_.sck, false);
          HalfDelay();
          break;
        case XH_SSPI_v1_MODE1:
          PinOut(cfg_.sck, true);
          BitOut(bit);
          HalfDelay();
          PinOut(cfg_.sck, false);
          Settle();
          in_bit = BitIn();
          HalfDelay();
          break;
        case XH_SSPI_v1_MODE2:
          BitOut(bit);
          PinOut(cfg_.sck, false);
          Settle();
          in_bit = BitIn();
          HalfDelay();
          PinOut(cfg_.sck, true);
          HalfDelay();
          break;
        case XH_SSPI_v1_MODE3:
        default:
          BitOut(bit);
          PinOut(cfg_.sck, false);
          HalfDelay();
          PinOut(cfg_.sck, true);
          Settle();
          in_bit = BitIn();
          HalfDelay();
          break;
      }
      in = static_cast<uint8_t>((in << 1) | (in_bit ? 1u : 0u));
    }
    if (rx != nullptr) {
      rx[b] = in;
    }
    ++stats_.bytes;
  }

  PinOut(cfg_.sck, idle_high);
  return XH_STATUS_OK;
}

XH_Status SoftwareSpi::GetStats(Stats *out)
{
  if (out == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  *out = stats_;
  return XH_STATUS_OK;
}

XH_Status SoftwareSpi::BusTransfer(void *ctx, const uint8_t *tx, uint8_t *rx, uint32_t len)
{
  if (ctx == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  return static_cast<SoftwareSpi *>(ctx)->Transfer(tx, rx, len);
}

void SoftwareSpi::PinSet(void *ctx, bool active)
{
  if (ctx == nullptr) {
    return;
  }
  const auto *p = static_cast<const Pin *>(ctx);
  PinOut(*p, !active); /* 低有效：active=true → 拉低 */
}

}  // namespace v1
}  // namespace SSPI
}  // namespace XH

/* =========================================================================== */
/* C 兼容层                                                                    */
/* =========================================================================== */
extern "C" {

const char *XH_SSPI_v1_Version(void)
{
  return XH_SSPI_VERSION_STRING_VALUE;
}

uint32_t XH_SSPI_v1_SizeOf(void)
{
  return static_cast<uint32_t>(sizeof(XH::SSPI::v1::SoftwareSpi));
}

XH_Status XH_SSPI_v1_Create(void *storage, size_t storage_size,
                            const XH_SSPI_v1_Config *cfg, XH_SSPI_v1_Handle *out)
{
  if ((cfg == nullptr) || (out == nullptr) || (storage == nullptr)) {
    return XH_STATUS_PTR_NULL;
  }
  if ((reinterpret_cast<uintptr_t>(storage) % XH_SSPI_v1_STORAGE_ALIGN) != 0u) {
    return XH_STATUS_ARG_ERR;
  }
  if (storage_size < XH_SSPI_v1_SizeOf()) {
    return XH_STATUS_SIZE_ERR;
  }

  XH::SSPI::v1::SoftwareSpi::Config cc;
  cc.sck = cfg->sck;
  cc.mosi = cfg->mosi;
  cc.miso = cfg->miso;
  cc.mode = static_cast<XH::SSPI::v1::Mode>(cfg->mode);
  cc.half_period_ns = cfg->half_period_ns;
  cc.msb_first = cfg->msb_first;

  auto *bus = new (storage) XH::SSPI::v1::SoftwareSpi(cc);
  *out = reinterpret_cast<XH_SSPI_v1_Handle>(bus);
  return XH_STATUS_OK;
}

void XH_SSPI_v1_Destroy(XH_SSPI_v1_Handle bus)
{
  if (bus != nullptr) {
    auto *b = reinterpret_cast<XH::SSPI::v1::SoftwareSpi *>(bus);
    b->~SoftwareSpi(); /* 显式析构：释放登记；存储是调用者的，绝不 free */
  }
}

uint32_t XH_SSPI_v1_Held(XH_SSPI_v1_Handle bus)
{
  if (bus == nullptr) {
    return 0u;
  }
  return reinterpret_cast<XH::SSPI::v1::SoftwareSpi *>(bus)->Held() ? 1u : 0u;
}

XH_Status XH_SSPI_v1_Init(XH_SSPI_v1_Handle bus)
{
  if (bus == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  return reinterpret_cast<XH::SSPI::v1::SoftwareSpi *>(bus)->Init();
}

XH_Status XH_SSPI_v1_Transfer(void *bus, const uint8_t *tx, uint8_t *rx, uint32_t len)
{
  return XH::SSPI::v1::SoftwareSpi::BusTransfer(bus, tx, rx, len);
}

XH_Status XH_SSPI_v1_GetStats(XH_SSPI_v1_Handle bus, XH_SSPI_v1_Stats *out)
{
  if (bus == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  return reinterpret_cast<XH::SSPI::v1::SoftwareSpi *>(bus)->GetStats(out);
}

void XH_SSPI_v1_PinSet(void *pin, bool active)
{
  XH::SSPI::v1::SoftwareSpi::PinSet(pin, active);
}

}  // extern "C"

#endif /* XH_SSPI_MCU */
