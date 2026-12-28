<img src="keymap-drawer/noirix44.svg" >

## ESB 模式（`esb` 分支，M1：Dongle 三端）

本分支把 Noirix44 的分体链路从 BLE 换成了 Nordic ESB（2.4 GHz，硬件 ACK 重传），
ZMK 基线同步升到 cormoran `main+dya` + Zephyr 4.1。当前只包含 **Dongle 模式**：
dongle 为 ESB 中心（central），左右手为 ESB 外设（peripheral），全程没有 BLE 角色。

| 产物 | 目标 | 说明 |
| --- | --- | --- |
| `noirix44_dongle_esb.uf2` | dongle（nice_nano_v2 + OLED 屏） | ESB 中心，USB HID 连电脑，保留屏幕 |
| `noirix44_left_esb.uf2` | 左手（nrfmicro，S140 启动器） | ESB 外设，pipe 0 |
| `noirix44_right_esb.uf2` | 右手（nrfmicro，S140 启动器） | ESB 外设，pipe 1 |
| `settings_reset_nrfmicro.uf2` / `settings_reset_nice_nano.uf2` | 对应主控 | 仅在需要清空设置时使用 |

三端必须同时换成 ESB 固件，不能与旧 BLE 分体固件混用。

无线参数在 `boards/shields/noirix44/noirix44_esb.dtsi`：
base-address `C4 7E 91 3A`，左 prefix `0x5B`，右 prefix `0xB7`，
跳频信道 `48..52`（72–82），锚点 `49 4D 52`。三端必须编译同一份节点。

屏幕（`boards/shields/dongle_display/`，内嵌自 englmaxi/zmk-dongle-display main 分支并做了 ESB 适配）：

- 电量只显示左右手两格，分别带 `L` / `R` 前缀（dongle 自身电量不显示）；
- 原 BLE 图标位置改为显示 ESB 链路状态（收到包且未在搜索频道 = 对勾）；
- 层名、WPM、修饰键、HID 指示、bongo cat 保持原样。

## 本地构建

```sh
west init -l config
west update --narrow
west zephyr-export
west zmk-build --build-yaml build.yaml -d ./build -q
```

依赖项目（zmk / zephyr / sdk-nrf / nrfxlib / 各模块）由 `config/west.yml` 的
`path-prefix: dependencies` 统一拉到 `dependencies/` 下，不会与仓库自身的
`zephyr/`（模块声明目录）冲突。

CI（`.github/workflows/build.yml`）执行同样的命令并校验各镜像的 `.config` / `zephyr.dts`。
