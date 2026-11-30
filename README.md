<p align="center">
  <img src="docs/preview-v1-home.jpg" width="240" alt="BootMenu v1.0 主界面">
</p>

<h1 align="center">BootMenu</h1>

<p align="center">
  <b>红米 K20 Pro（raphael）图形化多系统启动菜单</b><br>
  浅色毛玻璃界面 · 点一张卡片就换系统 · 菜单装在 boot 分区，开机直接进菜单
</p>

<p align="center">
  <img alt="platform" src="https://img.shields.io/badge/platform-Android-3DDC84?logo=android&logoColor=white">
  <img alt="arch" src="https://img.shields.io/badge/arch-aarch64-0aa2c0">
  <img alt="device" src="https://img.shields.io/badge/device-raphael_K20_Pro-e94560">
  <img alt="version" src="https://img.shields.io/badge/version-v1.0-22d3ee">
  <img alt="license" src="https://img.shields.io/badge/license-GPL--2.0-lightgrey">
  <img alt="qq" src="https://img.shields.io/badge/QQ%20Group-1085925013-12B7F5?logo=tencentqq&logoColor=white">
</p>

<p align="center">
  <a href="README_EN.md">English</a> · <b>简体中文</b>
</p>

---

## 这是什么

给红米 K20 Pro（代号 **raphael**，骁龙 855 / msmnile）写的开机多系统菜单。

它本体是一个静态链接的 aarch64 程序，和 OrangeFox Recovery 的 ramdisk 一起打进一个 boot 镜像，**刷进 boot 分区**。boot 分区是开机时第一个跑起来的分区，所以不用按键、不用先进 recovery，屏幕一亮就是菜单：

- 点一张系统卡片 → 把该系统的 `boot.img` 写进 **recovery 分区**、`dtbo.img` 写进 **dtbo 分区**，再往 misc 写一条 `boot-recovery` 命令 → 重启后 bootloader 引导 recovery 分区，起来的就是你刚写进去的那个系统
- 菜单自己待在 boot 分区，切换系统只动 recovery / dtbo / misc，不动 system、vendor
- 代价是它会被 ROM 覆盖：刷官方完整包或 OTA 会重写 boot 分区，菜单就没了，把镜像重刷一次就回来

> [!WARNING]
> 刷分区有风险。本项目只在 K20 Pro（raphael）上实测，别的机型不要刷。动手前请确认自己会用 fastboot 救砖，并备份好 boot / recovery 分区。

---

## 特性

| 能力 | 说明 |
| --- | --- |
| **毛玻璃界面** | v1.0 默认浅色风格：淡青→白→淡紫渐变背景、白色半透明大圆角卡片、选中项蓝色描边 + 对勾 |
| **卡片图标** | 每个系统可配一张 PNG/JPG 图标；没配就显示系统名首字的字母块 |
| **启动动画** | 选中系统后有图标 + 加载环的开机动画，再进刷写流程 |
| **高级选项面板** | 底部一张卡片，点开是二级面板：Recovery / Fastboot / EDL 9008 / 重启 / 关机 |
| **关机充电** | 关机插线自动进充电界面，原生充电器同款：纯黑底、描边大电池、横向绿色电量条、白色闪电、大号百分比 |
| **测试模式** | 没有配置文件、或配置末尾写 `test`（写 `text` 也认），就只显示 Android / Windows / Linux / iOS 四张演示卡；可以滑动也可以点按选中，但绝不刷写任何分区 |
| **分区映射可配** | `boot_target` / `dtbo_target` / `reboot_to` 全局配置，每个系统还能单独覆盖（如 `boot=recovery`） |
| **图形菜单** | 直接走 DRM/KMS 上屏（raphael 没有 `/dev/fb0`），双缓冲 + page flip，不闪屏 |
| **触摸 + 按键** | 滑动切换、点按进入、音量 ± 选择、电源键确认 |
| **系统数量不限** | 动态列表，超出一屏自动滚动 |
| **GRUB 风格主题** | `theme.conf` 可切 glass / classic 两套风格，背景图 + 全套配色 |
| **倒计时 + 默认项** | 到点自动进默认系统，任意输入取消；`timeout=0` 关闭 |
| **电量百分比** | 右上角电池旁直接显示 `72%`，充电时显示 `72%+`，低于 20% 变红 |
| **跟手** | 字形绘制按行合并同透明度像素，整屏重绘耗时约为原来的 1/4 |
| **字体** | 拉丁字母与数字用 **Kirk Mono Regular**，中文用 MiSans，两种字体同一基线合成 4bpp 点阵字模；正文 64px 母版、标题与百分比 128px 母版，按真实字宽排版（无假字距） |

### v1.0 更新

- **全新毛玻璃主界面**：卡片式布局替代原来的深色列表，旧主题文件会自动识别回 classic 风格
- **系统图标**：配置第 4 段写图标路径即可，PNG / JPG 都行
- **启动动画**：选中后播一段带加载环的开机动画
- **高级选项**：底部卡片点开就是电源面板，Recovery / Fastboot / EDL / 重启 / 关机一次排开
- **关机充电界面**：检测 `androidboot.mode=charger` 直接进充电页，界面按系统原生充电器重画（黑底、绿色横向填充、白色闪电、大号百分比）
- **测试模式**：无配置文件自动进入，或配置里写 `test` 强制开启；**可以正常触屏操作，但点了不会刷写**
- **分区映射**：`boot.img` 可写 boot 或 recovery，`reboot_to` 可指定 system / recovery / fastboot / edl / poweroff
- **滑动操作**：记录按下点与抬起点，纵向位移超过 40px 判定为滑动
- **新字体**：拉丁字母与数字用 Kirk Mono，中文用 MiSans，两套字形共用同一条基线，混排不歪
- **电量百分比**：右上角电池旁显示数字，充电追加 `+`，低于 20% 变红
- **提速**：文字绘制由逐像素填充改为「同一行同透明度合并成一条」再填充，整屏重绘耗时降到约 1/4
- **修「高级选项」点了没反应**：recovery 服务补 `oneshot`，wrapper 加 `/tmp` 一次性标记 —— 以前 recovery 退出后 init 会把服务重新拉起来，菜单又盖回来，看着就像"点了没反应"
- **修关机充电卡 logo**：底包 `init.recovery.hlthchrg.rc` 的 `charger` 服务原本指向并不存在的 `/charger -r`；现在改指向 `/sbin/bootmenu_charge.sh`，并把 `seclabel` 从 `charger` 域换成 `recovery` 域、去掉 `critical`（critical 服务启动失败会让 init 反复重启，表现同样是卡 logo），加 `class core` 保证被拉起
- **触摸反馈改为按下即响应**：手指落屏立即高亮对应卡片，抬起再执行；滑动阈值从 40px 提到 110px，避免正常点按时手抖被误判成滑动（这也是"点高级选项没反应"的主因）
- **点击判定用按下点**：抬起瞬间坐标漂移不会再落到别的卡片上
- **音量键不再偶发失灵**：一次 `select` 会把所有输入设备（触摸 / 电源 / 音量）的事件全部读空再返回，不再出现触摸设备把按键饿死的情况
- **卡片毛玻璃 + 更圆的角**：卡片底改成半透明玻璃，按行采样背景梯度做淡透色，圆角从 13% 卡高加到 20%
- **高级选项去掉「关机充电」**：面板只剩 Recovery / Fastboot / EDL / 重启 / 关机 五项
- 版本号 `v1.0`，署名仍是 `by半杯苏打`

---

## 工作原理

```mermaid
flowchart TD
    A["开机（不用按键）"] --> B["boot 分区：BootMenu<br/>（OrangeFox 的 ramdisk，recovery service 被替换为 bootmenu_wrapper.sh）"]
    B --> C["mount /data → 运行 /sbin/bootmenu"]
    C --> D{"/data/setboot/file.txt<br/>存在？"}
    D -->|"没有"| F["测试模式：4 张演示卡<br/>可滑动可点按，不刷写"]
    D -->|"有，末尾写 test"| F
    D -->|"有"| G["毛玻璃菜单：系统卡片"]
    G -->|"点系统卡"| H["启动动画 → 写 boot.img 到 recovery 分区<br/>写 dtbo.img 到 dtbo 分区"]
    H --> I["misc 写 boot-recovery → 重启"]
    I --> J["bootloader 引导 recovery 分区<br/>= 启动刚写入的那个系统"]
    F -->|"返回"| G
```

几个关键点：

- 菜单本体在 **boot 分区**，切换系统只动 recovery / dtbo / misc，所以不会把自己刷掉
- 代价是**一次重启**：菜单里选完 → 写镜像 → 重启 → 进新系统，不是无缝切换
- `/data` 挂不上（比如开了锁屏加密）时读不到配置 → 自动进测试模式，不会盲目刷写

![刷写过程](docs/preview-v1-flash.jpg)

---

## 安装

**前提**

- 红米 K20 Pro（raphael），已解 BL 锁
- 可用的 Recovery（OrangeFox R12.1 实测通过；TWRP 等同结构的底包理论上可用，未逐一实测）
- 会用 fastboot 救砖

**方式一：fastboot（推荐，先备份 boot）**

1. 下载 Release 里的 `BootMenu_v1.0_OrangeFox.img`
2. 备份当前 boot 分区（出问题能刷回去）：root 后 `dd if=/dev/block/bootdevice/by-name/boot of=/sdcard/boot_backup.img`，或者手里留一份当前系统的 `boot.img`
3. 手机进 fastboot：

```sh
fastboot flash boot BootMenu_v1.0_OrangeFox.img
fastboot reboot
```

重启后屏幕一亮就是菜单，不需要按任何键。

**方式二：在 Recovery 里刷**

1. 把镜像改名成 `boot.img`，连同 `scripts/flash_bootmenu.sh` 一起放进 `/sdcard/bootmenu/`
2. 进 OrangeFox / TWRP，在终端或 `adb shell` 里跑脚本，按提示输入 `y`
3. 脚本会先把当前 boot 分区备份到 `/sdcard/boot_backup_<时间>.img`，再写入 BootMenu

```sh
adb push BootMenu_v1.0_OrangeFox.img /sdcard/bootmenu/boot.img
adb push scripts/flash_bootmenu.sh /sdcard/bootmenu/
adb shell "sh /sdcard/bootmenu/flash_bootmenu.sh"
```

> 刷 boot 分区会把当前系统的内核和 ramdisk 顶掉 —— 这正是菜单能接管开机的原因。想回原系统，刷回备份的 boot 就行。

---

## 配置

配置文件：`/data/setboot/file.txt`（**可选**，没有就是测试模式）

### 系统项

一行一个系统，**没有数量上限**：

```
名称|boot.img 路径|dtbo.img 路径|图标图片|参数
```

- 路径相对 `/data`，所以 `/setboot/los21/boot.img` 等价于 `/data/setboot/los21/boot.img`
- 第 3、4、5 段都可省略
- 第 5 段是该系统单独的分区参数，分号分隔

```
HyperOS 2.0|/setboot/hyperos/boot.img|/setboot/hyperos/dtbo.img|/setboot/icons/hyperos.png|boot=boot;reboot=system
Windows 11 ARM|/setboot/win11/boot.img||/setboot/icons/win11.png|boot=boot
Ubuntu 24.04|/setboot/ubuntu/boot.img|/setboot/ubuntu/dtbo.img|/setboot/icons/ubuntu.png
iOS 16|/setboot/ios/boot.img||icon=/setboot/icons/ios.png
```

### 全局设置

`key=value` 或 `key: value` 都行：

| 键 | 说明 |
| --- | --- |
| `timeout=10` | 倒计时秒数，到点自动进默认项；任意输入取消。**`0` 关闭（默认）** |
| `default=HyperOS 2.0` | 默认项，可写名称或序号（从 1 开始） |
| `theme=/setboot/theme.conf` | 主题文件；不写时自动尝试 `/data/setboot/theme.conf` |
| `boot_target=recovery` | `boot.img` 刷到哪个分区。**默认 `recovery`**；BootMenu 自己占着 boot，所以系统镜像写到 recovery |
| `dtbo_target=dtbo` | `dtbo.img` 目标分区，默认 `dtbo` |
| `reboot_to=recovery` | 刷完重启到哪。**默认 `recovery`**（写 misc 的 boot-recovery 再重启，直接进刚写入的系统）；也可填 `system` / `fastboot` / `edl` / `poweroff` |
| `test` | 单独一行，强制进测试模式（写 `text` 也认）；`test=0` 关闭 |
| `charge=1` | 强制一开机就进充电界面，只用来验证充电页渲染，测完删掉 |
| `debug=1` | 顶部显示一条青色实时调试栏：`T x,y raw 原始值,max 满量程,fb 屏幕尺寸,hit 命中编号`，用来确认触摸坐标与命中是否对得上；测完删掉 |

分区也可以直接写节点，比如 `boot_target=/dev/block/bootdevice/by-name/boot`。

### 目录结构

```
/data/setboot/
├── file.txt          配置（可选）
├── theme.conf        可选：主题（glass / classic）
├── bg.png            可选：主题背景图（PNG / JPG / BMP）
├── font.hex          可选：Unifont .hex 字形（classic 补充字形）
├── icons/
│   ├── hyperos.png
│   └── win11.png
├── hyperos/
│   ├── boot.img
│   └── dtbo.img
└── win11/
    └── boot.img
```

完整带注释的示例见 [`assets/file.txt.example`](assets/file.txt.example)。

---

## 操作

| 输入 | 动作 |
| --- | --- |
| 向上 / 向下滑动 | 切换选中卡片（主操作） |
| 点按系统卡片 | 选中并进入刷写流程 |
| 点按底部大按钮 | 启动当前选中的系统 |
| 音量 + / − | 取消倒计时，上 / 下选择 |
| 电源键 | 确认进入所选项 |
| 返回键 | **无动作**（进 Recovery / Fastboot 走「高级选项」面板） |

测试模式下点按卡片会把选中项移过去，但不会执行刷写——交互是好的，只是不写分区。

---

## 测试模式

两种进法：

1. `/data/setboot/file.txt` 不存在 → 自动进（首次安装、`/data` 挂不上时都会这样）
2. 在配置末尾单独写一行 `test`（或 `text`）

测试模式显示 Android / Windows / Linux / iOS 四张卡片，图标是程序内绘制的，不依赖任何图片文件：

![测试模式](docs/preview-v1-testmode.jpg)

---

## 主题

```ini
style: glass            # glass（默认，浅色毛玻璃） / classic（v0.x 深色列表）

# glass 专用
bg-top:    "#eeeffc"    # 背景渐变
bg-bottom: "#e3eaf9"
card-alpha: 196         # 卡片不透明度 40-255
shadow-alpha: 42        # 卡片投影 0-120
accent-color: "#2f8fe8" # 选中描边 / 进度条 / 按钮
accent-soft:  "#d9e9fb"
button-color: "#2f8fe8"
shadow-color: "#aebdd0"

# 通用
desktop-image: "/setboot/bg.png"   # 背景图，建议 1080x2340，自动裁剪铺满
text-color:   "#1a2230"
dim-color:    "#77828f"
```

旧版深色主题文件没写 `style` 时，程序会根据 `bg-top` 亮度自动判定为 classic，不会突然变成一片白底黑字的怪样子。

示例文件见 [`assets/theme.conf.example`](assets/theme.conf.example)。

充电界面（关机插线时）：

![充电界面](docs/preview-v1-charge.jpg)

---

## 常见问题

<details>
<summary>开机黑屏 / 直接进了 Recovery</summary>

先看日志 `/tmp/bootmenu.log`（在 Recovery 里 `adb shell cat /tmp/bootmenu.log`）。

最常见的是 `/data` 没挂上：设备开了锁屏加密时早期启动阶段读不了 `/data`，现在会自动进测试模式（可点按、不刷机），先取消锁屏密码再试。
</details>

<details>
<summary>怎么确认没配置时不会误刷</summary>

进测试模式看一眼：只有 4 张演示卡，点按只会换选中、不会写分区，底部按钮也一样。确认屏幕和触摸都正常后再写真正的 `file.txt`。
</details>

<details>
<summary>选择系统后进不去，还是回到菜单</summary>

检查 `boot.img` / `dtbo.img` 路径（相对 `/data`）和文件是否存在。另外 boot / recovery / dtbo 分区都是 128MB，镜像超了写不进去。日志里会打出每个条目的实际目标设备节点。
</details>

<details>
<summary>刷了官方包 / OTA 之后菜单没了</summary>

菜单装在 boot 分区，官方完整包和 OTA 都会重写 boot，把它顶掉。刷回 `BootMenu_v1.0_OrangeFox.img`（`fastboot flash boot`）就回来了，配置在 `/data/setboot` 里不受影响。
</details>

<details>
<summary>触摸不灵 / 滑不动</summary>

不同批次触控 IC 节点可能不同，程序会试 `event0` / `event3` / `event4`。滑动判定阈值是纵向 40px，慢慢滑一下即可；实在不行音量键照常可用。
</details>

<details>
<summary>系统名显示成方块</summary>

v1.0 内置 188 个常用汉字 + 全部 ASCII。真遇到没收录的字，放一份 [GNU Unifont](https://unifoundry.com/unifont/) 的 `.hex` 到 `/data/setboot/font.hex` 可补字形（classic 风格用得多）。
</details>

<details>
<summary>能上别的机型吗</summary>

不能。底包内核、分区布局、DRM 设备节点都是按 raphael 定的，换机型要改源码重新编。
</details>

---

## 从源码构建

依赖（Debian / Ubuntu）：

```sh
sudo apt-get install gcc-aarch64-linux-gnu libc6-dev-arm64-cross cpio python3
```

底包需要一个 raphael 的 OrangeFox / TWRP recovery 镜像（它的内核 + ramdisk 会变成 boot 分区镜像的内容）：

```sh
./build.sh <底包recovery.img> [输出路径] [exit-on-adv]
# exit-on-adv=0  底部是「高级选项」，点开二级面板（默认）
# exit-on-adv=1  底部是「退出菜单」，点一下直接退出回 Recovery（自用，不随 Release 发布）
```

五步流水线：编译静态 aarch64 程序 → 解包底包 → 解 ramdisk cpio → 注入 `bootmenu` + wrapper 并改写 recovery service → 重打包 ramdisk 并重建 boot 镜像。

字模是自动生成的（`src/ui_font.h` 是构建产物）：

```sh
python3 tools/gen_ui_font.py src/bootmenu.c src/ui_font.h
# 需要 PIL 与 Kirk Mono Regular / MiSans 两份字体，字符集从源码自动扫描
```

| 目录 | 内容 |
| --- | --- |
| `src/bootmenu.c` | 主程序（DRM、输入、毛玻璃渲染、配置、主题、刷写） |
| `src/ui_font.h` | 自动生成的字模，主字面 64px / 大字面 128px（4bpp，Kirk Mono + MiSans） |
| `src/bootmenu_wrapper.sh` | 挂 `/data`、起菜单、退出后 `exec` 真 recovery |
| `src/inject.py` | 改 ramdisk 里的 `init.recovery.service.rc` |
| `src/unpack_bootimg.py` / `pack_bootimg.py` | boot 镜像解包 / 重打包 |
| `src/repack_cpio.py` | ramdisk 重打包（newc + gzip） |
| `scripts/flash_bootmenu.sh` | Recovery 内一键刷入 |
| `assets/` | `file.txt` / `theme.conf` 模板 |
| `tools/gen_ui_font.py` | UI 字模生成脚本 |

产物：约 39MB 的 boot 分区镜像（aarch64 静态程序约 830KB，其余是橙狐内核 + ramdisk）。

---

## 版本

| 版本 | 主要变化 |
| --- | --- |
| **v1.0** | 毛玻璃卡片界面、系统图标、启动动画、关机充电页、测试模式（可点按不刷写）、分区映射（boot_target / reboot_to）、滑动手势、局部重绘提速；默认把系统镜像写到 recovery 分区并重启进它 |
| v0.8 | Recovery 项改为退出菜单进橙狐；系统数量不限 + 自动滚动；取消返回键，音量键取消倒计时 |
| v0.7 | GRUB 风格主题、Recovery 入口、电源动作卡、倒计时 + 默认项、实时电量、中文点阵扩展 |
| v0.6 | 修复 DRM 黑屏（master + CRTC 重配 + 双缓冲 page flip），刷 recovery 分区 + 重启进 recovery |

---

## 下载

| 镜像 | 刷到哪 | 说明 |
| --- | --- | --- |
| `BootMenu_v1.0_OrangeFox.img` | **boot 分区** | 底部「高级选项」点开二级面板（Recovery / Fastboot / EDL / 重启 / 关机）；Redmi K20 Pro + OrangeFox R12.1 作底包 |

> 非 OrangeFox 底包想要「退出菜单」形态，可以自己用 `./build.sh <底包> <输出> 1` 编译，不再单独发布。

- Release / 标签页：[`BootMenu_raphael_v1.0`](https://github.com/oneder32/raphael-bootmenu/releases)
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

<p align="center"><sub>BootMenu v1.0 · by半杯苏打 · 红米 K20 Pro (raphael)</sub></p>
