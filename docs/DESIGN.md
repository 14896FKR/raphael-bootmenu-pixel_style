# 设计说明（当前实现）

## 为什么菜单放 boot 分区

两种形态都可行，区别只在「菜单出场的时机」和「目标系统写哪」：

| | A：菜单在 recovery | B：菜单在 boot（上游 v1.0 与本分支） |
| --- | --- | --- |
| 出菜单时机 | 手动进 recovery（按键或命令），或由系统在关机前写 BCB | 每次开机，bootloader 加载 boot 后直接出菜单 |
| 目标系统写哪 | boot | recovery |
| 菜单被覆盖的风险 | 目标镜像不写 recovery 就不会 | 官方 OTA / 刷完整包重写 boot 会顶掉菜单 |

选 B 的理由是上游的原话：boot 是开机时第一个跑起来的分区，所以不用按键、不用先进 recovery，屏幕一亮就是菜单。代价也清楚：ROM 升级或换内核会重写 boot，菜单消失，需要按新内核重新打包并重刷。

本分支与上游的差别不在分区布局，而在启动方式（上游用 OrangeFox 的 service 脚本起菜单；本机内核没有 `CONFIG_DEVTMPFS`、first stage 的 `/dev` 为空，改成用 C 写的 `/init` 前置自建节点）以及界面与动作集。

## 部署形态

```
bootloader → boot 分区
             ├─ /init            wrapper（tools/bootimg/init_wrapper.c，静态二进制）
             │   ├─ 自建 /dev、挂配置分区、开日志
             │   ├─ fork/exec /bootmenu（菜单）
             │   ├─ 菜单返回后按需写分区 / 写 BCB
             │   └─ exec /init.real   原厂 init（或直接重启）
             └─ /bootmenu + /stage + /init.real
```

recovery 分区保持原厂（OrangeFox），只在「切到 Windows」或「用户显式点 Recovery」时被写。正常开机不会经过 recovery。

## init 链与 /dev

6.12beta1fix内核**没有** `CONFIG_DEVTMPFS`，first stage 的 `/dev` 是空目录，所以 wrapper 自己建：

1. `mount("tmpfs", "/dev", "tmpfs")`，手工 `mknod` `/dev/null`、`/dev/zero`、`/dev/console`；
2. 遍历 `/sys/class/block|drm|input` 的 `dev` 属性（`maj:min`）建节点；
3. 按 uevent 的 `PARTNAME` 建 `by-name` 链接（`/dev/block/by-name`、`/dev/block/bootdevice/by-name`）；没有 `PARTNAME` 的分区（cache、misc）用已知设备号兜底。

菜单需要 `/dev/dri/card0`、`/dev/input/event*`、`by-name/*`，缺任一项就走错误分支并把原因写入日志。日志两路：`/data/local/tmp/bm_boot.log`（可被 Android 的 shell 读）与 `misc` 分区偏移 4096（`BMWLOG1` 开头）。菜单结束后依次 umount 再 `exec /init.real`。

## 配置来源与优先级

| 顺序 | 位置 | 条件 |
| --- | --- | --- |
| 1 | cache 分区 `/setboot` | 分区识别为 ext4（偏移 1080 的 `53EF`），只读挂载成功且存在 `file.txt` |
| 2 | userdata `/data/setboot` | 上一级不可用 |
| 3 | ramdisk `/stage` | 两者都不可用（最小默认：只有 Android、`direct=Android`、`timeout=7`） |

- 命中 cache 时，先只读挂载，再用 `mount --bind` 把 `<cache>/setboot` 挂到 `/data/setboot`；菜单只认 `/data/setboot` 这一个路径。
- 识别不出文件系统或挂载失败时**不格式化、不写入**，直接走下一级。
- cache 在 Android 里不会自动挂载，`/cache` 只是 `/data/cache` 的符号链接；真分区本机是 `/dev/block/sda29`，且**没有 by-name 链接**（该分区的 uevent 不带 `PARTNAME`）。
- 配置由用户自己写，程序不生成、不覆盖；`recovery.img`、各系统镜像都由用户放进配置目录。

`file.txt` 的字段与上游一致（`名称|boot.img|dtbo.img|图标|参数`），本分支新增 `direct=<名称>`（表示该系统已在 boot 分区，菜单不写分区直接交出控制权）与动作项名称（`Recovery` / `Fastboot` / `Fastbootd` / `EDL` / `Poweroff` 等）。全局键也沿用上游：`timeout`（默认 7，0 关闭）、`default`、`theme`、`boot_target`、`dtbo_target`、`reboot_to`、`test`、`charge`、`debug`。

## 菜单与交互

- 默认 `STYLE_PIXEL`：单列竖排卡片，图标与文字共用一条列线；底部 `Advanced` / `Back` 是同尺寸、同列线的底栏。
- 触摸点一下只改变选中，**再点同一张**才执行；音量键上下移动并取消倒计时；电源键执行选中项。
- 倒计时默认 7 秒，任意输入取消；无 `default` 时倒计时到第一项。
- 动作面板：`Recovery`（写回 `recovery.img` → BCB `boot-recovery`）、`Fastboot`（重启到 bootloader）、`Fastbootd`（写回 recovery → BCB `boot-fastboot`）、`EDL 9008`、`Power off`。上游的 `Reboot` 已移除（与「重启」语义重叠）。
- 选中后先播「品牌 logo + 名称 + 弧形指示器」的过渡帧，再执行；写入页、错误页、关机充电页都有像素风实现。
- 文本全部英文（`Recovery` / `Fastboot` / `Fastbootd` / `EDL 9008` / `Power off` / `Advanced` / `Back` / `Exit`），与 16px 点阵字体的字重更协调。

## 写分区语义

- **v0 → v1 重包**：目标分区（recovery）只接受 header v1。源镜像是 v0（很多 UEFI 的 `boot.img`）时，菜单以目标分区第 0 页为模板，重建 `header page | kernel | ramdisk | recovery_dtbo` 布局，`header_version = 1`，并**保留目标分区尾部已有的 AVB 块**（不补零，否则 bootloader 拒绝、掉 fastboot）。`dtbo` 只在条目显式给了 `dtbo.img` 时才写，Windows（UEFI）项不需要。
- 源镜像是 v1、或模板不合法、或 kernel 为 0 时，回退成「原样写」。
- 写盘后要 `fsync`；块设备的 `fsync()` 可能返回 `EINVAL`，不代表失败。写头前必须 `lseek(fd, 0, SEEK_SET)`，否则接在 `SEEK_END` 之后会 `ENOSPC`。
- BCB 写在 `misc` 分区：`boot-recovery` = 进 recovery，`boot-fastboot` = 进 fastbootd。

## 渲染风格与素材

| `style` | 外观 | 来源 |
| --- | --- | --- |
| `pixel` | 单列像素列表（默认） | 本分支新增，`src/ui_pixel.h` |
| `glass` | 毛玻璃卡片、底部大按钮、倒计时进度 | 上游 v1.0，代码原样保留 |
| `classic` | GRUB 风格深色列表 | 上游 v0.x |

像素风只加派发层（`render_menu()` / `render_charge_screen()` → 像素实现），切回 glass 不影响配置解析与刷写。旧主题文件没写 `style` 时按 `bg-top` 亮度在 glass / classic 之间判定。

素材全部是下载的官方图形，运行期用 stb_image 解码：Windows 11 四格、Android 机器人、Tux、Apple 标、AOSP 修复机器人、Material 闪电/下载/电源/齿轮/箭头。生成链路：`tools/gen_logos.mjs`（SVG → 256px PNG → `src/ui_logos.h`）、`tools/gen_pixel_font.ps1`（SimSun 16px + Monocraft 16px → `src/ui_font_pixel.h`）。

## 不变量

- 不格式化任何分区；只有用户显式要求时才对 cache 做 `mkfs`。
- 写分区时若尾部已有 AVB 结构，**不补零覆盖**。
- ramdisk 压缩只用 legacy LZ4（`02214c18` + `u32 len + block`），不能用 LZ4 frame（内核解压器不解析 frame 头）。
- 内核头字段一律小端（`<I`）；page / kernel / ramdisk 偏移按页对齐。
- 设备端与 Linux 端执行的 `.sh` 一律 LF（`.gitattributes` 已固定 `*.sh eol=lf`）。

## 已知边界

- Windows 占用 recovery 分区；要回 OrangeFox 必须靠 `recovery.img` 写回。
- fastbootd 是否可用取决于恢复镜像本身（OrangeFox 支持才有）。
- `draw_arc()` 的 alpha 参数实际不生效，需要半透明效果时不能用它。
- 只在 K20 Pro + 6.12 内核（第三方编译、无 `CONFIG_DEVTMPFS`）上实测；GKI 机型 ramdisk 在 `vendor_boot`，打包脚本需改。
- 分区名、分辨率、面板参数都写死在代码/脚本里，换机型要改。
