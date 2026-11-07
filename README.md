<p align="center">
  <img src="docs/preview-menu.jpg" width="240" alt="BootMenu v0.8 主菜单">
</p>

<h1 align="center">BootMenu</h1>

<p align="center">
  <b>红米 K20 Pro（raphael）图形化多系统启动菜单</b><br>
  开机点一下就能换系统，菜单常驻 boot 分区，不会被 ROM 覆盖。
</p>

<p align="center">
  <img alt="platform" src="https://img.shields.io/badge/platform-Android-3DDC84?logo=android&logoColor=white">
  <img alt="arch" src="https://img.shields.io/badge/arch-aarch64-0aa2c0">
  <img alt="device" src="https://img.shields.io/badge/device-raphael_K20_Pro-e94560">
  <img alt="version" src="https://img.shields.io/badge/version-v0.8-22d3ee">
  <img alt="license" src="https://img.shields.io/badge/license-GPL--2.0-lightgrey">
  <img alt="qq" src="https://img.shields.io/badge/QQ%20Group-1085925013-12B7F5?logo=tencentqq&logoColor=white">
</p>

<p align="center">
  <a href="README_EN.md">English</a> · <b>简体中文</b>
</p>

---

## 这是什么

给红米 K20 Pro（代号 **raphael**，骁龙 855 / msmnile）写的开机多系统菜单。

它本体是一个静态链接的 aarch64 程序，跟 OrangeFox Recovery 的 ramdisk 打包在一起，**常驻 boot 分区**。每次开机先进菜单，你选哪个系统，它就把那个系统的 `boot.img` 写进 **recovery 分区**、`dtbo.img` 写进 **dtbo 分区**，再把 `misc` 标记成 `boot-recovery`，然后重启——设备从 recovery 分区引导，正好进入你选的那个系统。

菜单自己在 boot 分区，不碰 system/vendor，所以切换系统、系统更新都覆盖不到它，下次开机照样弹。

> [!WARNING]
> 刷分区有风险。本项目只在 K20 Pro（raphael）上实测，别的机型不要刷。动手前请确认自己会用 fastboot 救砖，并备份好 boot / recovery 分区。

---

## 特性

| 能力 | 说明 |
| --- | --- |
| **图形菜单** | 直接走 DRM/KMS 上屏（raphael 没有 `/dev/fb0`），双缓冲 + page flip，不闪屏 |
| **触摸 + 按键** | 音量 ± 选择、电源键确认、电容屏直接点选 |
| **系统数量不限** | 动态列表，超出一屏自动滚动，顶部 `^ more` / 底部 `v more` 提示 |
| **自动刷写** | 选中即写 `boot.img` → recovery、`dtbo.img` → dtbo，标记 `misc` 后重启 |
| **菜单常驻** | 本体在 boot 分区，切换系统不会把自己覆盖掉 |
| **GRUB 风格主题** | `theme.conf` 配背景图（PNG / JPG / BMP）+ 全套颜色 |
| **倒计时 + 默认项** | 到点自动进默认系统，任意输入取消；`timeout=0` 关闭 |
| **实时电量** | 右上角电量百分比 + 充电状态 |
| **引导 / 电源动作** | Recovery、Fastboot、EDL(9008)、重启、关机 |
| **中文显示** | 内置点阵字形，可选 Unifont `font.hex` 扩展更多字符 |

### v0.8 更新

- **Recovery 项改成「退出菜单」**：选中后 wrapper 直接 `exec` 真正的橙狐，不再多绕一圈重启
- **系统数量上限取消**：10 项限制去掉，列表自动滚动
- **返回键取消**：按了无任何动作；音量键按下即取消倒计时并上下选择
- 版本号 `v0.8`，署名仍是 `by半杯苏打`

---

## 工作原理

```mermaid
flowchart TD
    A["开机"] --> B["boot 分区：BootMenu<br/>OrangeFox 内核 + 改造 ramdisk"]
    B --> C["recovery 服务被替换为<br/>/sbin/bootmenu_wrapper.sh"]
    C --> D["mount /data → 运行 /sbin/bootmenu"]
    D --> E["读取 /data/setboot/file.txt"]
    E --> F["图形菜单：系统项 + 引导 / 电源动作"]
    F -->|"选中某个系统"| G["dd boot.img → recovery 分区<br/>dd dtbo.img → dtbo 分区"]
    G --> H["misc 写入 boot-recovery"]
    H --> I["重启 → 从 recovery 引导<br/>进入所选系统"]
    F -->|"Recovery"| J["退出菜单 → exec 橙狐 Recovery"]
    F -->|"Fastboot / EDL / 关机"| K["对应动作后重启或断电"]
```

几个关键点：

- boot 分区里始终是 BootMenu，所以每次开机都能选，不会被某个 ROM 的 `boot.img` 顶掉
- 切换系统的代价是**一次重启 + 从 recovery 引导**，不是无缝切换
- `/data` 挂不上（比如开了锁屏加密）时读不到配置，程序会直接退出进橙狐

![刷写过程](docs/preview-flash.jpg)

---

## 安装

**前提**

- 红米 K20 Pro（raphael），已解 BL 锁
- 可用的 Recovery（OrangeFox R12.1 实测通过；TWRP 等同结构的底包理论上可用，未逐一实测）
- 会用 fastboot 救砖

**三步**

1. 下载 Release 里的 `bootmenu_boot_v0.8.img`
2. 手机存储建 `bootmenu` 文件夹，把 `boot.img` 和 `flash_bootmenu.sh` 放进去
3. 进 Recovery，在终端或 `adb shell` 里跑安装脚本，按提示输入 `y`

```sh
# 进 Recovery 后
adb push bootmenu_boot_v0.8.img /sdcard/bootmenu/boot.img
adb push scripts/flash_bootmenu.sh /sdcard/bootmenu/
adb shell "sh /sdcard/bootmenu/flash_bootmenu.sh"
```

脚本会先把当前 boot 分区备份到 `/sdcard/bootmenu/boot_backup.img`，再把 BootMenu 刷进去。刷完重启即可见菜单。

---

## 配置

配置文件：`/data/setboot/file.txt`

### 系统项

一行一个系统，**没有数量上限**：

```
名称|boot.img 路径|dtbo.img 路径
```

路径相对 `/data`，所以 `/setboot/los21/boot.img` 等价于 `/data/setboot/los21/boot.img`。

```
MIUI 14 Stable|/setboot/miui14/boot.img|/setboot/miui14/dtbo.img
LineageOS 21|/setboot/los21/boot.img|/setboot/los21/dtbo.img
Evolution X|/setboot/evox/boot.img|/setboot/evox/dtbo.img
```

### 全局设置

`key=value` 或 `key: value` 都行：

| 键 | 说明 |
| --- | --- |
| `timeout=10` | 倒计时秒数，到点自动进默认项；任意按键或触摸取消。**`0` 关闭倒计时（默认）** |
| `default=LineageOS 21` | 默认项，可写名称或序号（从 1 开始），不写则取第一项；该项带「默认」标记 |
| `theme=/setboot/theme.conf` | 主题文件；不写时会自动尝试 `/data/setboot/theme.conf` |

### 目录结构

```
/data/setboot/
├── file.txt          配置（本文件）
├── theme.conf        可选：GRUB 风格主题
├── bg.png            可选：主题背景图（PNG / JPG / BMP）
├── font.hex          可选：Unifont .hex 字形
├── miui14/
│   ├── boot.img
│   └── dtbo.img
└── los21/
    ├── boot.img
    └── dtbo.img
```

完整带注释的示例见 [`assets/file.txt.example`](assets/file.txt.example)。

---

## 操作

| 输入 | 动作 |
| --- | --- |
| 音量 + / − | 取消倒计时，并上 / 下选择（列表长了会滚动） |
| 电源键 | 确认进入所选项 |
| 触摸某一项 | 直接选中该项 |
| 返回键 | **无动作**（已取消，要进 Recovery 请选菜单里的 Recovery 项） |

倒计时进行中，任何输入都会取消倒计时，不会误触发自动启动。

---

## 主题

GRUB 风格，颜色统一 `#RRGGBB`，写一个 `theme.conf` 就行：

```ini
desktop-image: "/setboot/bg.png"   # 背景图，建议 1080x2340，自动居中裁剪铺满

bg-top:           "#1a1a2e"        # 无背景图时的渐变
bg-bottom:        "#16213e"

title-color:      "#ffd700"        # 大标题
text-color:       "#eeeeee"        # 菜单项文字
dim-color:        "#9aa4b2"        # 次要文字
panel-color:      "#0f3460"        # 普通项底板
border-color:     "#e94560"        # 普通项边框
selected-bg:      "#e94560"        # 选中项底板
selected-fg:      "#ffffff"        # 选中项文字
accent-color:     "#22d3ee"        # 动作项 / 倒计时 / 分区标题
```

示例文件见 [`assets/theme.conf.example`](assets/theme.conf.example)。

---

## 常见问题

<details>
<summary>开机黑屏 / 直接进了 Recovery</summary>

先看日志 `/tmp/bootmenu.log`（在 Recovery 里 `adb shell cat /tmp/bootmenu.log`）。

最常见的原因是 `/data` 没挂上：设备开了锁屏加密时，早期启动阶段读不了 `/data`，配置读不到，程序会直接退出进橙狐。先取消锁屏密码再试。
</details>

<details>
<summary>选择系统后进不去，还是回到菜单</summary>

检查该系统的 `boot.img` / `dtbo.img` 路径是否写对（相对 `/data`）、文件是否存在。另外 recovery 和 dtbo 分区都是 128MB，镜像超了写不进去。
</details>

<details>
<summary>触摸不灵</summary>

不同批次的触控 IC 节点可能不同，程序会尝试 `event0` / `event3` / `event4`。触摸不灵时音量键 + 电源键照常可用。
</details>

<details>
<summary>系统名显示成方块</summary>

内置字形只覆盖常用字符。把 [GNU Unifont](https://unifoundry.com/unifont/) 的 `.hex` 文件放到 `/data/setboot/font.hex`，重启即可加载更多字形。
</details>

<details>
<summary>会被系统更新覆盖吗</summary>

不会。菜单在 boot 分区，常规 OTA 不动它。只有刷了包含 boot 的完整官方包才会被顶掉，重刷一次 `flash_bootmenu.sh` 就回来了。
</details>

<details>
<summary>能上别的机型吗</summary>

不能。底包内核、分区布局、DRM 设备节点都是按 raphael 定的，换机型要自己改源码重新编。
</details>

---

## 从源码构建

依赖（Debian / Ubuntu）：

```sh
sudo apt-get install gcc-aarch64-linux-gnu cpio python3
```

需要一个 raphael 的 OrangeFox / TWRP recovery 镜像当底包：

```sh
./build.sh <base_recovery.img> [输出路径，默认 out/boot.img]
```

五步流水线：编译静态 aarch64 程序 → 解包底包 → 解 ramdisk cpio → 注入 `bootmenu` + wrapper 并改写 recovery service → 重打包 ramdisk 并重建 boot.img。

| 目录 | 内容 |
| --- | --- |
| `src/bootmenu.c` | 主程序（DRM 输出、输入、菜单、配置、主题、刷写） |
| `src/bootmenu_wrapper.sh` | 挂 `/data`、起菜单、退出后 `exec` 真 recovery |
| `src/inject.py` | 改 ramdisk 里的 `init.recovery.service.rc` |
| `src/unpack_bootimg.py` / `pack_bootimg.py` | boot 镜像解包 / 重打包 |
| `src/repack_cpio.py` | ramdisk 重打包（newc + gzip） |
| `scripts/flash_bootmenu.sh` | Recovery 内一键刷入 |
| `assets/` | `file.txt` / `theme.conf` 模板 |

产物：约 37.5MB 的 boot.img（aarch64 静态程序约 690KB，其余是 OrangeFox 内核 + ramdisk）。

---

## 版本

| 版本 | 主要变化 |
| --- | --- |
| **v0.8** | Recovery 项改为退出菜单进橙狐；系统数量不限 + 自动滚动；取消返回键，音量键取消倒计时 |
| v0.7 | GRUB 风格主题、Recovery 入口、电源动作卡、倒计时 + 默认项、实时电量、中文点阵扩展 |
| v0.6 | 修复 DRM 黑屏（master + CRTC 重配 + 双缓冲 page flip），刷 recovery 分区 + 重启进 recovery |

---

## 下载

- Release / 标签页：[`BootMenu_raphael_v0.8`](https://github.com/oneder32/raphael-bootmenu/releases)
- 想自己改：clone 本仓库，按上面「从源码构建」走一遍

---

## 交流

有问题、想提需求、或者想贡献机型适配，都可以进群：

<p align="center">
  <b>QQ 群：1085925013</b>
</p>

提 issue 也欢迎，附上 `/tmp/bootmenu.log` 和机型信息会快很多。

---

## 赞赏

如果这个菜单帮你省了事，可以请作者喝一杯：

<p align="center">
  <img src="docs/donate.png" width="220" alt="赞赏码">
</p>

---

## 许可证

[GPL-2.0](LICENSE)。基于 OrangeFox Recovery 的内核与 ramdisk 打包，相关部分遵循其原始许可。

<p align="center"><sub>BootMenu v0.8 · by半杯苏打 · 红米 K20 Pro (raphael)</sub></p>
