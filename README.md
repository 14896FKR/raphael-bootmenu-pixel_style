<p align="center">
  <img src="docs/preview-v1-home.png" width="120" alt="BootMenu 像素风主界面">
</p>

<h1 align="center">BootMenu · 像素风分支</h1>

<p align="center">
  <b>红米 K20 Pro（raphael）图形化多系统启动菜单</b><br>
  本仓库是 <a href="https://github.com/oneder32/raphael-bootmenu">oneder32/raphael-bootmenu</a> 的 Fork：像素风界面 · 菜单常驻 boot 分区 · 配置三级回退
</p>

<p align="center">
  <img alt="fork" src="https://img.shields.io/badge/fork-of--oneder32%2Fraphael--bootmenu-8957e5">
  <img alt="platform" src="https://img.shields.io/badge/platform-Android-3DDC84?logo=android&logoColor=white">
  <img alt="arch" src="https://img.shields.io/badge/arch-aarch64-0aa2c0">
  <img alt="device" src="https://img.shields.io/badge/device-raphael_K20_Pro-e94560">
  <img alt="license" src="https://img.shields.io/badge/license-GPL--2.0-lightgrey">
</p>

> 上游原版是毛玻璃风格的 v1.0，它的功能说明、安装方式、主题与常见问题保留在文末 [上游原版（v1.0）](#上游原版v10)。

---

## 这个分支做了什么

- **像素风界面**：16×16 点阵中文（SimSun 位图）+ Monocraft 拉丁，整屏无抗锯齿；系统与动作图标全部用下载来的官方素材（Windows 11 四格标、Android 机器人、Tux、Apple 标、AOSP 修复机器人、Material 闪电/下载/电源/齿轮/箭头），运行期用 stb_image 解码，不再手绘近似图形
- **菜单常驻 boot 分区**：把自写的 `/init` 前置打进 boot 分区镜像的内核 ramdisk，开机先出菜单，选 Android 就 `exec /init.real` 交还系统，选 Windows 才写 recovery 分区。分区布局沿用上游 v1.0（菜单在 boot、目标系统写 recovery），改动在启动方式与界面
- **配置三级回退**：`/cache/setboot` → `/data/setboot` → ramdisk 内置最小默认；任何一级都只读探测、识别不了就跳过，绝不格式化。三级都没有时只显示一张 Android 卡并提示去放 `file.txt`
- **动作面板**：Recovery（先把 `recovery.img` 写回 recovery 分区再重启）/ Fastboot / **Fastbootd**（写 `boot-fastboot` 进 BCB）/ EDL 9008 / 关机。`Reboot` 已移除
- **交互**：点一下只改选中，再点同一张才执行；音量键、电源键照常；倒计时默认 7 秒
- **过渡与状态页**：选中后播「品牌 logo + 名称 + 旋转弧」的过渡帧；写入页、错误页、关机充电页都是像素风

## 术语

| 词 | 在本项目里的意思 |
| --- | --- |
| boot 镜像头 v0 / v1 | Android boot 镜像开头的结构版本。v1 多了 `recovery_dtbo` 字段与分区大小；本机 bootloader **只接受 v1** 写进 recovery 分区。很多 UEFI 的 `boot.img` 是 v0，直接写会被拒并掉 fastboot，所以菜单写入前会自动重包成 v1 |
| ramdisk | boot 镜像里跟内核一起加载的小型根文件系统，本项目的菜单程序与 `init` 包装器都在这里 |
| init 包装器 | 我们塞进 ramdisk 的 `/init`：先建好块设备、DRM、输入节点，跑菜单，再把控制权交回 `/init.real`（原厂 init） |
| BCB | Bootloader Control Block，`misc` 分区里的启动命令块。写 `boot-recovery` 表示「下次进 recovery」，写 `boot-fastboot` 表示「进 fastbootd」 |
| DTBO | 设备树叠加分区，部分系统需要单独写 `dtbo.img`；Windows（UEFI）项不需要，留空即可 |
| fastbootd | recovery 里的用户态 fastboot，能刷逻辑分区；和 bootloader 的 fastboot 不是一回事 |
| `direct=` | 标记「这个系统已经在 boot 分区里」：选中它不写分区，直接交给原厂 init |
| 三级回退 | 配置查找顺序 cache → data → ramdisk 内置默认，前一级没有可用配置才看下一级 |

## 预览

| 主界面 | 倒计时 | 高级选项 |
| --- | --- | --- |
| <img src="docs/preview-v1-home.png" width="240"> | <img src="docs/preview-v1-home_countdown.png" width="240"> | <img src="docs/preview-v1-advanced.png" width="240"> |

| 写入页 | 过渡动画 | 关机充电 |
| --- | --- | --- |
| <img src="docs/preview-v1-flash.png" width="240"> | <img src="docs/preview-v1-boot.png" width="240"> | <img src="docs/preview-v1-charge.png" width="240"> |

测试模式（配置里写 `test`，四张演示卡可点按但不刷写）：

<img src="docs/preview-v1-testmode.png" width="280">

## 安装（本分支）

前提：红米 K20 Pro、已解 BL 锁、会用 fastboot 救砖。

1. 备份当前 boot 分区（出问题能刷回去）：root 后 `dd if=/dev/block/bootdevice/by-name/boot of=/sdcard/boot_orig.img`，或手里留一份原系统 `boot.img`
2. 准备一份**原始 boot.img**（换 ROM 后必须重新打包），按 [从源码构建](#从源码构建本分支) 出 `bootmenu-boot.img`
3. 写入 boot 分区：

```sh
# fastboot
fastboot flash boot bootmenu-boot.img && fastboot reboot

# 或 Android 内（需 root）
adb push bootmenu-boot.img /data/local/tmp/bm.img
adb shell su -c "dd if=/data/local/tmp/bm.img of=/dev/block/bootdevice/by-name/boot bs=1M conv=fsync"
```

4. 写配置。配置目录叫 `setboot`，里面放 `file.txt`、`theme.conf` 和各系统镜像。两个位置任选其一：

   **放 userdata（最简单）**

   ```sh
   adb push setboot /sdcard/
   adb shell su -c "cp -r /sdcard/setboot /data/setboot && chmod -R 755 /data/setboot"
   ```

   **放 cache（推荐，进恢复不会丢）**

   Android 里 cache 分区**不会自动挂载**，`/cache` 只是一个指向 `/data/cache` 的符号链接，别往那里放。要手动挂真 cache 分区：

   ```sh
   adb push setboot /data/local/tmp/
   adb shell su
   mkdir -p /mnt/bmc
   # cache 不一定有 by-name 链接，先确认再挂
   mount -t ext4 /dev/block/by-name/cache /mnt/bmc || mount -t ext4 /dev/block/sda29 /mnt/bmc
   rm -rf /mnt/bmc/setboot && cp -r /data/local/tmp/setboot /mnt/bmc/setboot
   chmod -R 755 /mnt/bmc/setboot
   umount /mnt/bmc
   ```

   两个位置都放时 cache 优先。`/data/setboot/recovery.img` 放一份原版 recovery 镜像，Recovery 项才会正常工作。

5. 重启。屏幕一亮就是菜单，不用按键；7 秒无操作自动启动 `default` 指定的系统。

### 在 Recovery 里一键刷

不想敲 fastboot 时，可以把打包好的 `bootmenu-boot.img` 改名成 `boot.img` 放到手机 `/sdcard/bootmenu/`，然后在 OrangeFox 里执行：

```sh
sh scripts/flash_bootmenu.sh
```

脚本会先备份当前 boot 分区到 `/sdcard/boot_backup_<时间>.img`，再刷入，并在没有配置时生成一份带 `direct=Android` 的示例 `/data/setboot/file.txt`。

### 回滚到原始

任何时候都能刷回原始 boot：

```sh
fastboot flash boot boot_orig.img
# 或在 Android 里（需 root）
adb push boot_orig.img /data/local/tmp/boot.img
adb shell su -c "dd if=/data/local/tmp/boot.img of=/dev/block/bootdevice/by-name/boot bs=1M conv=fsync"
```

如果 recovery 分区被菜单写过 Windows，再用原版 recovery 写回：`fastboot flash recovery recovery.img`。

## 配置（本分支）

查找顺序（先命中先用）：`/cache/setboot` → `/data/setboot` → ramdisk 内置默认（`Android|` / `direct=Android` / `default=Android` / `timeout=7`）。注意 `/cache` 在 Android 里只是符号链接，真正的 cache 分区要手动挂载，见安装第 4 步。

`file.txt` 与上游一致的字段之外，本分支多了两个键：

| 键/字段 | 说明 |
| --- | --- |
| `direct=名称` | 标记「已经在 boot 分区里的系统」：选中它不写分区，直接 `exec /init.real` 交给系统；Android 项必须保留这一行 |
| `/data/setboot/recovery.img` | 菜单 Recovery 项写回用的原版 recovery 镜像，建议放 userdata |
| 动作项 | 配置里出现 `Recovery` / `Fastboot` / `Fastbootd` / `EDL` / `Poweroff` 等名称时，菜单会为其生成可选卡片 |

示例：

```
Windows|/setboot/windows/boot.img
Android|
direct=Android
default=Android
timeout=7
```

`Windows` 行只写 boot 镜像：Windows 的 UEFI 启动链不需要 dtbo，第三段（`dtbo.img`）留空即可；只有确实要替换设备树的系统才填第三段。

### 全局键（与上游一致）

`key=value` 或 `key: value` 均可：

| 键 | 说明 |
| --- | --- |
| `timeout=7` | 倒计时秒数，任意输入取消；`0` 关闭（本分支默认 7 秒） |
| `default=名称\|序号` | 默认启动项 |
| `theme=/setboot/theme.conf` | 主题文件路径 |
| `boot_target=recovery` | `boot.img` 写到哪个分区（默认 recovery） |
| `dtbo_target=dtbo` | `dtbo.img` 目标分区 |
| `reboot_to=recovery` | 刷完重启到哪：system / recovery / fastboot / edl / poweroff |
| `test` | 单独一行，强制测试模式；`test=0` 关闭 |
| `charge=1` | 开机直接进充电页（仅调试用） |
| `debug=1` | 顶部显示触摸坐标与命中调试栏（仅调试用） |

### 目录结构

```
/cache/setboot/          或 /data/setboot/
├── file.txt             配置
├── theme.conf           主题（style: pixel / glass / classic）
├── recovery.img         原版 recovery 镜像，供 Recovery 项写回
├── windows/boot.img     UEFI 系统的 boot.img（菜单会按目标分区头重包）
└── android/             （可选）其它系统镜像
```

带注释的字段示例见 [`assets/file.txt.example`](assets/file.txt.example)，主题示例见 [`assets/theme.conf.example`](assets/theme.conf.example)。

## 操作

| 输入 | 动作 |
| --- | --- |
| 点按卡片 | 先改选中，再点同一张才执行 |
| 上下滑动 | 切换选中 |
| 音量 + / − | 上 / 下选择 |
| 电源键 | 执行当前选中项 |
| 点 `Advanced` | 打开动作面板（Recovery / Fastboot / Fastbootd / EDL 9008 / 关机） |

## 样式

三套渲染风格共存，由 `theme.conf` 的第一个键决定：

| `style` | 外观 | 说明 |
| --- | --- | --- |
| `pixel` | 像素风列表（默认） | 本分支新增；没有 theme.conf 时也用它 |
| `glass` | 上游 v1.0 毛玻璃卡片 | 上游代码原样保留，随时可切回 |
| `classic` | GRUB 风格深色列表 | 上游 v0.x 风格 |

```ini
style: glass            # 想回到上游观感就改成 glass
```

切回玻璃风后的观感（上游代码原样，含底部大按钮与倒计时进度）：

<img src="docs/preview-glass.png" width="260">

切回玻璃风只影响渲染层：像素风专属的「双击执行」「无配置提示」不受影响。旧主题文件没写 `style` 时，程序会按 `bg-top` 亮度自动判定 glass / classic。

## 兼容性（内核与设备）

已在红米 K20 Pro（raphael）+ **6.12 内核**的 boot.img 上实测。获取Ak3在酷安@从不绫雨或github链接: [Link](https://github.com/Helium-Studio/kernel_releases/releases/tag/20261124),**没有开启 `CONFIG_DEVTMPFS`**，first stage 的 `/dev` 因此是空的——本分支改成自己建节点（tmpfs + 按 sysfs 的 `maj:min` `mknod`），不依赖 devtmpfs。

菜单能跑起来依赖内核这几项，缺一项的表现也列出来：

| 配置 | 用途 | 缺失时 |
| --- | --- | --- |
| `CONFIG_TMPFS` | 承载临时 `/dev` 与 `/data` | 建不出节点，跳过菜单 |
| `CONFIG_DRM` | 出画面（dumb buffer） | 菜单画不出来，黑屏后进 Android |
| `CONFIG_INPUT_EVDEV` | 触摸 / 音量 / 电源键 | 菜单能显示但不能操作 |
| `CONFIG_RD_LZ4` | 解压 LZ4 的 ramdisk | 内核 panic、无限重启（本机 ROM 的 ramdisk 是 legacy LZ4） |
| `CONFIG_F2FS_FS` | 挂 userdata 读 `/data/setboot` | 回退到 cache 或内置默认 |
| `CONFIG_EXT4_FS` | 挂 cache 读 `/cache/setboot` | 回退到 userdata 或内置默认 |
| `CONFIG_BACKLIGHT_CLASS_DEVICE` | 点亮屏幕 | 画面黑，系统其实在跑 |

自查（进 Android 后）：

```sh
adb shell "zcat /proc/config.gz | grep -E '^(# )?CONFIG_(TMPFS|DRM|INPUT_EVDEV|RD_LZ4|F2FS_FS|EXT4_FS|BLACKLIST_CLASS_DEVICE)(=| is not set)'"
adb shell ls /sys/class/drm
```

**没验证过的范围**：其它内核版本（4.14 / 4.19 / 5.x）、GKI 内核（ramdisk 在 `vendor_boot` 而不是 `boot`，脚本要改读 vendor_boot）。换内核时，至少改打包脚本里的三处：boot 镜像头版本、ramdisk 压缩格式、`by-name` 分区名。

## 从源码构建（本分支）

需要 WSL2（或任意 Linux）做打包，NDK 编静态二进制：

```bash
# 1) 编译菜单（aarch64 静态）
aarch64-linux-android23-clang -static -O2 -s -I src -o bootmenu src/bootmenu.c src/stb_impl.c -lm

# 2) 和原始 boot.img 一起打成 boot 分区镜像
tools/bootimg/build_boot_menu_image.sh boot_orig.img bootmenu bootmenu-boot.img
```

产物直接 `fastboot flash boot bootmenu-boot.img`。`boot_orig.img` 是你要保留的 boot 分区原始镜像（原厂或当前 ROM 的都可以，脚本只沿用它的内核与头部几何）。

打包脚本会：解 boot_orig.img → 解 legacy LZ4 ramdisk → 把 `init` 改名为 `init.real` → 放入 `bootmenu`、`init`（wrapper）与 `stage/` 默认配置 → 重打 cpio 与 LZ4 → 拼回 boot 镜像。用法与限制见 [tools/bootimg/README.md](tools/bootimg/README.md)。

图标与字模是生成产物：

```powershell
# 中文字模：GDI 渲染 16px 点阵 → src/ui_font_pixel.h
powershell -ExecutionPolicy Bypass -File tools/gen_pixel_font.ps1
```

```bash
# 图标：把 tools/icon-src 下的矢量图渲染成 PNG 字节数组 → src/ui_logos.h
npm install --no-save @resvg/resvg-js
node tools/gen_logos.mjs
```

## 文件与文档

| 路径 | 内容 |
| --- | --- |
| `src/bootmenu.c` | 主程序（DRM、输入、像素风渲染、配置、主题、刷写、动作） |
| `src/ui_pixel.h` | 像素风渲染层（字模取字、图标、卡片、过渡页、写入页、充电页） |
| `src/ui_logos.h` / `src/ui_font_pixel.h` | 生成产物（已提交）：图标 PNG 字节数组 / 16px 点阵字模 |
| `tools/` | `bootimg/`（打包脚本、`init` wrapper、`stage/` 默认配置）、`gen_logos.mjs`、`gen_pixel_font.ps1` |
| `scripts/flash_bootmenu.sh` | Recovery 里的一键安装脚本（备份 boot、刷入、生成示例配置） |
| `docs/DESIGN.md` | 部署形态、配置优先级、不变量、已知边界 |
| `docs/LESSONS.md` | 踩过的坑与结论 |

## 与上游同步

本分支在上游 `bootmenu.c` 上的改动是增量的：`STYLE_PIXEL` 派发（`render_menu()` / `render_charge_screen()`）、`px_grid_layout()` 布局、`flash_boot_image()`（v0→v1 重包）、`ITEM_FASTBOOTD` 与 Recovery/Fastbootd 的写回逻辑。上游的配置解析、主题解析、玻璃/经典两套渲染与刷写函数都原样保留；像素层只依赖 `fill_rect()` 与 `glass_hit()` 的几何。合并上游时优先保留它的这些函数，像素层与新增动作项按需重接。

---

## 与上游的关系

- 上游仓库：[oneder32/raphael-bootmenu](https://github.com/oneder32/raphael-bootmenu)（毛玻璃 v1.0 的完整说明、安装方式、主题与常见问题都在那里）
- 上游 README：[raphael-bootmenu/README.md](https://github.com/oneder32/raphael-bootmenu/blob/main/README.md)
- Release：[BootMenu_raphael_v1.0](https://github.com/oneder32/raphael-bootmenu/releases)

本分支保留上游全部配置键与刷写流程，向下兼容上游的 `file.txt` / `theme.conf`；差异集中在上文「这个分支做了什么」与「样式」两节。合并上游时优先保留它的配置解析与刷写函数，像素层只依赖 `fill_rect()` 与 `glass_hit()` 的几何。

## 致谢

上游作者半杯苏打（BootMenu）、OrangeFox Recovery（底包内核与 ramdisk）、Android 开源项目（修复机器人图标）、微软 / 谷歌 / Linux 基金会 / 苹果（各自品牌图标，仅作系统标识用）。

## 许可证

[GPL-2.0](LICENSE)。基于 OrangeFox Recovery 的内核与 ramdisk 打包，相关部分遵循其原始许可。

<p align="center"><sub>BootMenu · 像素风分支 · 红米 K20 Pro (raphael)</sub></p>
