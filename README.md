<img src="keymap-drawer/noirix44.svg" >

## ESB 模式（`esb` 分支）

本分支把 Noirix44 的分体链路从 BLE 换成了 Nordic ESB（2.4 GHz，硬件 ACK 重传），
ZMK 基线同步升到 cormoran `main+dya` + Zephyr 4.1。

- **Dongle 模式**（M1）：dongle 为 ESB 中心（central），左右手为 ESB 外设，dongle 仅 USB 连电脑。
- **独立模式**（M2a/M2b）：左手切到内置的独立主机镜像（ESB 中心收右手，USB 或 BLE 连电脑），dongle 不参与。

| 产物 | 刷到 | 说明 |
| --- | --- | --- |
| `noirix44_dongle_esb.uf2` | dongle（nice_nano_v2 + OLED 屏） | ESB 中心，USB HID，屏幕显示 `L/R` 电量与 `ESB` 链路状态 |
| `noirix44_dongle_esb_st7789.uf2` | dongle（nice_nano_v2 + 1.69" ST7789V 280x240 圆角屏） | 与上一项功能完全相同；LVGL 仍渲染 128x64 单色界面，驱动按整数 2x 放大为 256x128 RGB565 居中显示（四周清黑） |
| `noirix44_left_dual.uf2` | 左手（nrfmicro） | **双镜像包**：选择器 + slot A（dongle 模式外设）+ slot B（独立主机） |
| `noirix44_right_esb.uf2` | 右手（nrfmicro） | ESB 外设，自动在 dongle / 左手主机两套地址间跟随 |
| `settings_reset_nrfmicro.uf2` / `settings_reset_nice_nano.uf2` | 对应主控 | 仅在需要清空设置时使用 |

三端必须同时换成 ESB 固件，不能与旧 BLE 分体固件混用。

无线参数在 `boards/shields/noirix44/noirix44_esb.dtsi`：
dongle / 左右手共用 base-address `C4 7E 91 3A`，左 prefix `0x5B`，右 prefix `0xB7`，
跳频信道 `48..52`（72–82），锚点 `49 4D 52`。
独立主机镜像（`noirix44_host.overlay`）用另一套 base-address `D3 5A 8E 27`，其余相同。

屏幕（`boards/shields/dongle_display/`，内嵌自 englmaxi/zmk-dongle-display main 分支并做了 ESB 适配）：

- 电量只显示左右手两格，分别带 `L` / `R` 前缀（dongle 自身电量不显示）；
- 蓝牙图标组换成 `ESB` 文字 + 单一 ✓/✗ 图标（已连 / 未连）；
- 层名、WPM、修饰键、HID 指示、bongo cat 保持原样。

ST7789V dongle 目标（`noirix44_central_dongle_st7789` + `dts/bindings/display/noirix,st7789v-mono.yaml`）复用同一套 128x64 组件与
`LV_Z_BITS_PER_PIXEL=1` 配置：`display_st7789v_mono.c` 把每个逻辑像素展开成 2x2 RGB565 黑/白像素，
写入 280x240 面板中央 256x128 区域（x=12, y=56），其余区域初始化时清黑；SPI 引脚
SCK P0.17 / MOSI P0.20 / CS P1.00 / DC P0.24 / RST P0.22 / BL P0.11，与 SH1106 I2C 共用 P0.17/P0.20，
因此两个 dongle 目标是互斥的独立固件。

## 独立模式（左手主机：USB + BLE 多通道）

**切换方法**：左手**第一排第 1 键（ESC 位置）+ 第 6 键（T 位置）同时按住 ≥ 2 秒后松开**。
矩阵层识别，不依赖当前层 / 键位 / 无线连接；触发后写模式日志并重启进入另一模式。

- **Dongle 模式 → 独立模式**：拔掉 dongle → 左手按组合键 → 左手重启进 slot B（主机）→ 右手约 2.5 秒内自动改发左手地址。
- **独立模式 → Dongle 模式**：插回 dongle → 左手按组合键 → 左手重启回 slot A（外设）→ 右手约 2.5 秒内自动改发 dongle 地址。
- 独立模式下 dongle 必须断电/拔掉，否则右手仍会被 dongle 应答而留在 dongle 地址。
- 组合键期间只有第 6 键（T）会被吞掉；第 1 键（ESC）的按下在配对成立前已经发出，松开时会正常打出一次 ESC。
- 左手主机同时支持 **USB** 与 **BLE** 输出（`OUT_TOG` 切换输出端点），BLE 沿用原来的 **5 个配对通道**：
  层 3 的 `BT_SEL 0/1/2`、`BT_CLR`、`OUT_TOG` 键位原样可用。首次使用蓝牙前，在独立模式下用
  `BT_SEL` 选中通道并让电脑/手机搜索 `Noirix44` 配对即可。多台已配对设备可同时保持连接
  （`BT_MAX_CONN=5`），`BT_SEL` 只切换当前输出目标，无需先断开旧设备。
- 主机镜像里 BLE 控制器（SoftDevice Controller）与 ESB 中心共用 RADIO：ESB 通过 MPSL 时隙
  授权运行（`src/coexist/`、`scripts/patch_esb_coexist.py`），BLE 连接事件优先，ESB 在间隙收发。

### 左手 Flash 布局（`src/noirix44_dual.h`）

| 区域 | 地址 | 大小 | 用途 |
| --- | --- | --- | --- |
| 选择器 | `0x26000–0x26FFF` | 4 KiB | 启动时读模式日志、校验向量+CRC 后跳 slot；表在 `0x26F00` |
| slot A | `0x27000–0x66FFF` | 256 KiB | dongle 模式外设镜像 |
| slot B | `0x67000–0xE6FFF` | 512 KiB | 独立主机镜像 |
| slot B 设置 | `0xE7000–0xEAFFF` | 16 KiB | 独立模式 NVS |
| 模式日志 | `0xEB000–0xEBFFF` | 4 KiB | `{magic|mode, ~(...)}` 记录 |
| slot A 设置 | `0xEC000–0xF3FFF` | 32 KiB | 原 ZMK NVS（保留既有设置） |
| 启动器 | `0xF4000–0xFFFFF` | 48 KiB | Adafruit nRF52 UF2 bootloader（不改动） |

选择器在两种镜像都校验失败时写 `GPREGRET=0x57` 复位，请 bootloader 进入 UF2 烧录模式。

## 本地构建

```sh
west init -l config
west update --narrow
west zephyr-export
python3 scripts/patch_esb_module.py dependencies/zmk-feature-split-esb
python3 scripts/patch_zmk.py dependencies/zmk/app
# 仅 ESB 目标（dongle / 左手 slot A / 右手 / settings_reset），不含左手主机
west zmk-build --build-yaml build.yaml -d ./build -q

# 左手独立主机需要带 BLE 控制器（SDC）的依赖集，单独一个工作区构建：
#   cp config/west-ble.yml config/west.yml
#   west init -l config && west update --narrow && west zephyr-export
#   python3 scripts/patch_zmk.py dependencies/zmk/app
#   python3 scripts/patch_esb_coexist.py dependencies/zmk-feature-split-esb dependencies/nrf
#   west zmk-build --build-yaml build.yaml --artifact noirix44_left_host -d ./build -q

# 左手选择器 + 双镜像打包
arm-zephyr-eabi-gcc -std=c11 -Os -mcpu=cortex-m4 -mthumb -mfloat-abi=soft -ffreestanding -fno-builtin \
  -fno-stack-protector -ffunction-sections -fdata-sections -nostdlib -Wall -Wextra -Werror \
  -Wl,--gc-sections -T dual/selector.ld dual/selector.c -o build/selector.elf
arm-zephyr-eabi-objcopy -O binary build/selector.elf build/selector.bin
python3 dual/package.py build/selector.bin build/noirix44_left_slot_a/zephyr/zmk.uf2 \
  build/noirix44_left_host/zephyr/zmk.uf2 firmware/noirix44_left_dual.uf2
```

依赖项目（zmk / zephyr / sdk-nrf / nrfxlib / 各模块）由 `config/west.yml` 的
`path-prefix: dependencies` 统一拉到 `dependencies/` 下，不会与仓库自身的
`zephyr/`（模块声明目录）冲突。

CI（`.github/workflows/build.yml`）执行同样的命令，校验各镜像的 `.config` / `zephyr.dts`，
并把左手双镜像打包为 `noirix44_left_dual.uf2`。
