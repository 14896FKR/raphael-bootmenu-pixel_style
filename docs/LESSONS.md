# 经验教训

## 内核与 first stage

- 本机内核(6.12beta1fix) `# CONFIG_DEVTMPFS is not set`：first stage 的 `/dev` 是空的。任何依赖 `/dev/block/*`、`/dev/dri/*`、`/dev/input/*` 的代码都必须自己建节点（tmpfs + mknod + sysfs），否则会静默走错误分支、看起来「什么都没发生，直接进了 Android」。
- 判断自定义 `/init` 有没有被执行，最省事的办法是让它死循环一次；进不去 Android 就证明链路成立，比查日志快得多。
- 恢复（OrangeFox）里 `adb root` 可用；正常系统的 shell 没有 root（需自行用 Root 管理器授权），否则 SELinux 会拒绝读 `/data/setboot`。日志要落 `/data/local/tmp`（0666）或分区（misc）上。
- `dmesg` 在普通 shell 被拒；`/sys/fs/pstore` 在 OrangeFox 里通常为空——别指望事后从 pstore 捞 first-stage 的崩溃。
- 读内核配置最可靠的方式是从 boot.img 里解出 gzip 内核、在压缩流里找 IKCFG；`/proc/config.gz` 只在 Android 起来后才有。

## boot 镜像

- 内核的 legacy LZ4 解压器（`lib/decompress_unlz4.c`）只认 `02214c18` + `u32 len + block`，不解析 LZ4 frame 头；用 frame 格式打包会 panic 并无限重启。
- 只写 literal 的合法 LZ4 块（token 高 4 位=长度、低 4 位=0）就足够，不需要真正的压缩。
- boot header 字段是小端，`page`/`kernel size`/`ramdisk size` 读错字节序会得到离谱数字（如 3.6 GB 的 kernel）。
- boot 分区只接受 header **v1** 的镜像（带 `recovery_dtbo`）；v0 镜像写进 recovery 分区会被 bootloader 拒绝并掉进 fastboot。重包时以目标分区现有镜像为模板，别自己造头。
- 分区尾部可能带 AVB 结构：写到 `dtbo_off + rd_size` 后**不能补零到分区末尾**，否则等于擦掉 AVB 尾，bootloader 会拒载。
- userspace fastboot 的入口是 BCB（`boot-fastboot`），不是 `reboot-fastboot`；菜单写 BCB 后重启 recovery 即可进 fastbootd。
- recovery 分区里放 Windows(UEFI) 后，菜单的「Recovery」必须先写回原版 recovery 镜像，否则会启动 Windows。
- 先量分区大小再写：`lseek(fd, 0, SEEK_END)` 之后文件偏移停在末尾，必须 `lseek(fd, 0, SEEK_SET)` 再写头，否则 `errno=28`（ENOSPC）。
- 块设备上 `fsync()` 可能返回 EINVAL，不能把它当写入失败。
- 写完镜像要回读校验：`dd if=<分区> bs=1M count=<n> | head -c <size> | md5sum` 与源文件比，比看「dd 成功」可靠。

## 配置与挂载

- HyperOS4(KameYuki)的ROM中 `/cache` 在 Android 里是 `/data/cache` 的符号链接，真 cache 分区是独立的 ext4（sda29），Android 运行时根本不挂它。其余ROM请自行判定。
- cache 与 misc 的 uevent 只有 `PARTUUID`、没有 `PARTNAME`，ueventd 不会给它们建 by-name 链接；需要硬编码设备号兜底。
- 挂配置分区一律「先只读、有 `file.txt` 才用、失败就换下一级」，绝不格式化、绝不写入未知文件系统。
- Android 里看不到 cache 分区的块设备节点，配置与 `recovery.img` 只能放 userdata（`/data/setboot`），由 wrapper 额外挂成 `/bmdata` 兜底。

## 渲染与 UI

- `draw_arc()` 的 `alpha` 参数实际不生效，做「底轨 + 亮弧」的进度环会得到两条一样白的弧。
- 像素风菜单的触摸语义：点一下只改选中，再点同一个才执行；否则「选系统」会变成「误触即切换」。
- 改渲染先出 host 预览图再看真机：`-DHOST_TEST` 编出来的程序能把 home / advanced / flash / anim / charge 全渲染成 PPM，省掉一轮刷机。
- 预览 PPM 的通道顺序是 B,R,G（R=buf[o+1]），按 R,G,B 转换会红蓝互换，别误判成渲染 bug。
- 卡片按自身宽度居中会让每行参差；统一成固定列线（所有行图标中心同一 x、文字同一 x）。
- 底栏（Advanced/Back）要与列表行共用列线，但尺寸独立，否则视觉上会「不太齐」。
- GDI 逐字画点阵时，`Bitmap` 被 LockBits 之后不能再 `Graphics.Clear()`，否则抛 GDI+ 通用错误；每个字独立 Lock→Copy→Unlock。

## 工具链与沙箱

- MSYS 下 `adb push <win路径> /tmp/x` 会被路径转换，落成设备根目录的 `C:\...` 文件；写 `//tmp/x` 才正确。
- WSL 每次调用之间 `/tmp` 会被清空（tmpfs + 自动终止），多步构建必须放在同一次调用里，或把中间产物放到 Linux 可访问的仓库目录。
- Windows 侧 Python 写 `.sh` 默认换行是 CRLF，WSL 里会报 `$'\r'` / `md5sum: No such file`；写脚本必须 `newline="\n"`。
- MSYS bash 的 `$TEMP` 与 Node 的 `process.env.TEMP` 指向不同层级（后者带会话子目录），两者混用会找不到文件。
- msys 的 `gcc` 能 `--version` 但 `cc1` 静默失败、产物不生成；宿主编译统一放 WSL。
- `fastboot devices` 偶尔返回空，但 `fastboot flash` 仍成功；判死活以命令返回与回读校验为准。
