# X-HiBer-Driver-SoftwareSPI

软件模拟 SPI（GPIO 位操作）驱动库。**驱动程序库**：直接操纵硬件寄存器，不经过 HAL——置位/复位走 GPIO **BSRR**（原子单写），读取走 **IDR**，引脚方向/速率/上下拉与端口时钟在 `Init` 直接写 **RCC / MODER / OTYPER / OSPEEDR / PUPDR**，位时序用 **DWT** 周期计数器忙等。

## 何时用它

配置 X-HiBer-Driver-IMU 时必须显式标注通道类型：

| 通道类型 | 后端 | 特点 |
| --- | --- | --- |
| `XH_IMU_v1_BUS_KIND_HARDWARE` | 硬件 SPI 外设（经 IMU 的 HAL1 BSP 或自行注入） | 硬件移位，速率上限高，首选 |
| `XH_IMU_v1_BUS_KIND_SOFTWARE` | **本库** | 引脚未映射到 SPI 复用功能、外设被占满、或需要任意 GPIO 组合时的兜底；位操作 + 忙等，速率受 CPU 限制 |

片选同理：`XH_IMU_v1_CS_KIND_SOFTWARE` 用本库的 `PinSet`（同样直接写 BSRR，低有效）。

## 对象模型

一条软件总线（SCK/MOSI/MISO 三根线的组合）同一时刻只能被一个对象持有：三根引脚**任一相同**即视为同一条总线，构造时登记独占，重复构造 `Held()==false`、`Init()` 返回 `XH_STATUS_BUSY`；拷贝禁止；移动是持有权移交（登记表改写持有者，源立即失效）——与 X-HiBer-Driver-IMU 同一套约定。

## 依赖与集成

仅 `xh_def.h`（X-HiBer-OS 接口头）。驱动实体需要 CMSIS 设备头（`GPIO_TypeDef`/`RCC`/`DWT`）：工程里存在 `stm32cubemx` 目标时自动编入，纯模块工程包含头文件无副作用。

```cmake
add_subdirectory(submodules/X-HiBer-Driver-SoftwareSPI)
target_link_libraries(app PRIVATE xhiber_sspi)
```

## 快速上手

```cpp
XH::SSPI::v1::SoftwareSpi::Config scfg;
scfg.sck  = {GPIOB, GPIO_PIN_3};
scfg.mosi = {GPIOA, GPIO_PIN_7};
scfg.miso = {GPIOB, GPIO_PIN_4};
scfg.mode = XH_SSPI_v1_MODE3;          // BMI088；四种 CPOL/CPHA 模式都支持
scfg.half_period_ns = 250u;            // 约 2 MHz；0 = 最快
XH::SSPI::v1::SoftwareSpi soft(scfg);
soft.Init();                           // 直接配 RCC/MODER，把引脚切成 GPIO 输出/输入

/* 接入 X-HiBer-Driver-IMU（通道类型标 SOFTWARE） */
XH::IMU::v1::BusOps bus = {};
bus.transfer = XH::SSPI::v1::SoftwareSpi::BusTransfer;
bus.ctx = &soft;
bus.delay_ms = my_delay_ms;            /* 必填：上层 Init 的毫秒延时来源 */
XH::IMU::v1::CsOps cs = {.set = XH::SSPI::v1::SoftwareSpi::PinSet, .ctx = &gyro_pin};
```

C 层（`XH_SSPI_v1_*`）：调用者提供对齐存储，`Create` placement 构造、`Destroy` 只析构不 free；`XH_SSPI_v1_Transfer` 与 `XH_IMU_v1_BusOps.transfer` 签名一致、`XH_SSPI_v1_PinSet` 与 `XH_IMU_v1_CsOps.set` 一致——句柄与引脚直接作 ctx 注入。

## 配置参考

| 字段 | 说明 |
| --- | --- |
| `sck` / `mosi` / `miso` | `XH_SSPI_v1_Pin{port, mask}`，三者必填 |
| `mode` | `MODE0..MODE3`（CPOL/CPHA） |
| `half_period_ns` | SCK 半周期目标（ns）；折算成 DWT 周期忙等；0 = 不留隙最快档 |
| `msb_first` | 位序；BMI088 要求 MSB 先行 |

## 行为与约束

- `Init` 会把 SCK/MOSI 配成推挽极高速输出、MISO 配成带上拉输入，并使能 DWT；**这些引脚上原有的复用功能（如硬件 SPI）会被覆盖**——同一组引脚只能二选一。
- `Transfer` 期间 SCK 起止停在空闲电平（CPOL）；**片选由上层器件驱动管理**，本库只管三根数据线。
- `tx` 为空时发 0x00，`rx` 为空时丢弃接收；全双工逐位收发。
- `Transfer` 为忙等实现，只能在任务上下文调用；速率由 `half_period_ns` 与指令开销共同决定。
- 驱动实体仅在能取到 CMSIS 设备头的工程里编译；头文件对其余工程无副作用。

## 性能与资源开销

独立编译（同工具链同 `-Os` 档）：FLASH 1762 B / SRAM 112 B。位速率由 `half_period_ns` 配置：250 ns → SCK 2 MHz，每字节 8 拍约 4 µs，另加逐位软件开销（DWT 忙等）。

## 许可证

本项目采用 **OH IT'S HiBer'S SHIT 私有许可证（OIHS）版本 1.2**。OIHS 是私有、源码可用的许可证，不是开源许可证，不向公众授予使用许可。

除 OIHS 1.2 明确允许的情形外，任何使用均须取得单独的书面 OIHS-UAL；商业使用须取得明确允许商业使用的 UAL。官方发布的二进制发行文件可无需 UAL 用于非商业用途。贡献受 OIHS-CLA 管辖（参见 https://github.com/HiBer2007/OIHS）。

- 英文正式文本：[LICENSE](LICENSE)
- 中文译本：[LICENSE.CN](LICENSE.CN)

SPDX-License-Identifier: LicenseRef-OIHS-1.2
