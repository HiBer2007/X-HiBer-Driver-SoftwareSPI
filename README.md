# X-HiBer-Driver-SoftwareSPI

软件模拟 SPI（GPIO 位操作）**驱动程序库**——直接操纵硬件寄存器，不经过 HAL：
置位/复位走 **BSRR**（原子单写），读取走 **IDR**，引脚方向与时钟在 `Init` 直接写
**RCC / MODER / OTYPER / OSPEEDR / PUPDR**，位时序用 **DWT** 周期计数器忙等。

## 为什么要有它

配置 X-HiBer-Driver-IMU 时必须**显式标注通道类型**：

| 通道类型 | 后端 | 速度 |
| --- | --- | --- |
| `XH_IMU_v1_BUS_KIND_HARDWARE` | 硬件 SPI 外设（HAL1 BSP 绑定 `hspi1` 等） | 快得多（硬件移位 + 高位速率） |
| `XH_IMU_v1_BUS_KIND_SOFTWARE` | **本库** | 兜底：引脚未映射 SPI 复用、外设被占满、任意 GPIO 组合 |

片选同理：`XH_IMU_v1_CS_KIND_HARDWARE / SOFTWARE`（软件片选 =
`XH_SSPI_v1_PinSet`，同样是直接 BSRR）。

## 设计（与库群一致）

- **一个软件总线一个对象**：SCK/MOSI/MISO 三根线**任一引脚相同**即视为同一条总线，
  构造时登记独占，重复构造 → `Held()==false`，`Init()` 返回 `XH_STATUS_BUSY`；
- **拷贝禁止**（会产生第二个持有者）；**移动 = 持有权移交**：登记表项的持有者改写
  到新对象，源对象立即失效——编译器默认移动只搬 POD 字段搬不动登记表，必须显式
  实现（与 X-HiBer-Driver-IMU 同一套约定）；
- C++ 权威接口（`XH::SSPI::v1::SoftwareSpi`）+ C 兼容层（调用者提供存储，
  `Create` placement 构造，`Destroy` 只显式析构不 free）；
- 事务期间 SCK 起止停在空闲电平；**片选由上层器件驱动管理**，本库只管三根数据线；
- 四种 SPI 模式（MODE0..3）逐位时序见 `src/driver/xh_sspi.cpp` 头注；
  BMI088 用 MODE3。`half_period_ns=250`（约 2 MHz）。

## 用法

```cpp
XH::SSPI::v1::SoftwareSpi::Config scfg;
scfg.sck  = {GPIOB, GPIO_PIN_3};   /* 与硬件 SPI1 同一组引脚也能跑 */
scfg.mosi = {GPIOA, GPIO_PIN_7};   /* Init 会把它们切成 GPIO 输出模式 */
scfg.miso = {GPIOB, GPIO_PIN_4};
scfg.mode = XH_SSPI_v1_MODE3;
scfg.half_period_ns = 250u;
XH::SSPI::v1::SoftwareSpi soft(scfg);
soft.Init();

/* 接入 X-HiBer-Driver-IMU（软件模拟通道） */
XH::IMU::v1::BusOps bus = {};
bus.transfer = XH::SSPI::v1::SoftwareSpi::BusTransfer;
bus.ctx = &soft;
bus.delay_ms = my_delay_ms;       /* 必填：Init 时序需要 */
XH::IMU::v1::CsOps cs = {.set = XH::SSPI::v1::SoftwareSpi::PinSet,
                         .ctx = &gyro_pin};
```

C 层：`XH_SSPI_v1_Create / Init / Transfer / PinSet / GetStats / Destroy`，
`XH_SSPI_v1_Transfer` 的签名与 `XH_IMU_v1_BusOps.transfer` 完全一致，
`XH_SSPI_v1_PinSet` 与 `XH_IMU_v1_CsOps.set` 一致——句柄/引脚直接作 ctx 注入。

## 依赖

仅 `xh_def.h`（X-HiBer-OS 接口头）。驱动实体需要 CMSIS 设备头
（`stm32cubemx` 目标存在时编译），纯模块工程包含头文件无副作用。

## 实测记录（RM C 板C，2026-12-08）

板C（`XH_TEST_IMU_SSOFT=1`）用本库在同一组引脚（PB3/PB4/PA7，从 AF5 切成
GPIO 输出/输入）驱动同一颗 BMI088，与板A/板B 的硬件 SPI 通道同板型对照：

| 项 | 板C（软件模拟，~2 MHz） | 板A（硬件 SPI1） |
| --- | --- | --- |
| `Held()/Init()`（CHIP_ID + 回读校验） | 1 / 0 (OK) | 1 / 0 (OK) |
| CHIP_ID | 0x0F / 0x1E | 0x0F / 0x1E |
| 采样 | reads=129，err=0 | reads=145，err=0 |
| 重力 | 板斜放：ax=-7.14、az=+6.50，合矢量 9.66 m/s² | 板平放：az=+9.74 m/s² |
| 温度 | 28.1 °C | 30.4 °C |

结论：软件模拟通道功能完整正确。速度差距（软 ~2 MHz + 逐位忙等 vs
硬件 656 kHz 外设 + HAL 调用）在批量采样上的代价是客观存在的，
通道类型标注（`XH_IMU_v1_BUS_KIND_SOFTWARE`）就是为了把这一点显式化。
