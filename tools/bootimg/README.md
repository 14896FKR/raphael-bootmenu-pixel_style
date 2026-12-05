# tools/bootimg

生产用打包链路：把 boot 分区镜像的内核与自建 init 链、菜单二进制合成一张 boot 镜像。

## 依赖

只在 Linux 侧跑（本仓库在 WSL2 Ubuntu-24.04 验证）：

- `aarch64-linux-gnu-gcc`（交叉编译 `/init` wrapper）
- `cpio`、`python3`（`ctypes` + `liblz4.so.1` 解压/打包 ramdisk）
- 不需要 `lz4` CLI：内核只认 legacy LZ4 帧（`02214c18` + `u32 len + block`），脚本自己按块构造

## 用法

```bash
tools/bootimg/build_boot_menu_image.sh <boot_orig.img> <bootmenu_bin> <out.img> [stage_dir]
```

- `boot_orig.img`：boot 分区的原始镜像，提供内核与头部几何（page、kernel size）
- `bootmenu_bin`：aarch64 静态菜单二进制（`aarch64-linux-android23-clang -static -O2 -s -I src src/bootmenu.c src/stb_impl.c -lm`）
- `stage_dir`：默认 `tools/bootimg/stage`，最小默认配置（只有 Android 项、`direct=Android`、`timeout=7`）

例子：

```bash
tools/bootimg/build_boot_menu_image.sh boot_orig.img bootmenu bootmenu-boot.img
```

## 产物结构

替换后的 ramdisk 里：

```
/init           自建 wrapper（tools/bootimg/init_wrapper.c，静态编译）
/init.real      原厂 init，菜单结束后 exec 它
/bootmenu       菜单二进制
/stage/         ramdisk 兜底配置（file.txt、theme.conf、可选 windows/boot.img）
```

## 运行时配置顺序

菜单读配置的实际顺序（wrapper 决定）：

1. cache 分区 `/setboot`（真 ext4 cache，绑到 `/data/setboot`）
2. userdata `/data/setboot`
3. ramdisk `/stage`（最小默认，只给 Android 用）

`/data/setboot/recovery.img` 可选，用于「Recovery」项把原版 recovery 写回分区；`/data/setboot/windows/boot.img` 是 Windows(UEFI) 载荷。

## 回滚

准备好打包前的 boot 镜像后：

```bash
fastboot flash boot boot_orig.img
# 或 adb + root：
su -c "dd if=/data/local/tmp/boot.img of=/dev/block/bootdevice/by-name/boot bs=1M conv=fsync"
```

recovery 分区若被菜单写过 Windows，用你自己的原厂 `recovery.img` 写回（`fastboot flash recovery recovery.img`）。
