#!/sbin/sh
# BootMenu v1.0 安装脚本（刷入 boot 分区）
# 在 Recovery (OrangeFox/TWRP) 中运行
# 用法: 在 Recovery 中通过 ADB 或终端执行: sh flash_bootmenu.sh
#
# BootMenu 本体占住 boot 分区，开机就由 bootloader 直接加载；切换系统时
# 把目标系统的 boot.img 写进 recovery 分区，再写 misc 的 boot-recovery 重启。

echo "========================================"
echo "  BootMenu v1.0 Multi-Boot Installer"
echo "  for Redmi K20 Pro (raphael)"
echo "  -> 安装到 boot 分区（接管开机）"
echo "========================================"
echo ""

if [ ! -d /dev/block/bootdevice ]; then
    echo "[!] 未找到 bootdevice, 请确保在 Recovery 中运行"
    exit 1
fi

BOOT_PARTITION="/dev/block/bootdevice/by-name/boot"
MENU_IMG=""

for cand in /sdcard/bootmenu/boot.img /external_sd/bootmenu/boot.img \
            /usb_otg/bootmenu/boot.img ./boot.img; do
    if [ -f "$cand" ]; then MENU_IMG="$cand"; break; fi
done

if [ -z "$MENU_IMG" ]; then
    echo "[!] 未找到 boot.img"
    echo "    请把 BootMenu 镜像改名成 boot.img，放到 /sdcard/bootmenu/"
    exit 1
fi

echo "[*] 找到镜像: $MENU_IMG"
echo "[*] 目标分区: $BOOT_PARTITION (boot)"
echo ""
echo "[!] 即将把 BootMenu 刷入 boot 分区，当前系统的内核 + ramdisk 会被替换"
echo "[!] 这是菜单接管开机的方式；想回原系统，用备份的 boot 刷回来"
echo ""
read -p "确认刷入? (y/N): " confirm
if [ "$confirm" != "y" ] && [ "$confirm" != "Y" ]; then
    echo "[*] 已取消"
    exit 0
fi

echo ""
echo "[*] 正在备份当前 boot 分区..."
BAK="/sdcard/boot_backup_$(date +%Y%m%d_%H%M%S).img"
dd if="$BOOT_PARTITION" of="$BAK" 2>/dev/null
echo "[*] 备份完成: $BAK"

echo "[*] 正在刷入 BootMenu 到 boot..."
dd if="$MENU_IMG" of="$BOOT_PARTITION" 2>/dev/null
sync

echo "[*] 刷入完成!"
echo ""
mkdir -p /data/setboot

if [ ! -f /data/setboot/file.txt ]; then
    if [ -f "./file.txt" ]; then
        cp -f ./file.txt /data/setboot/file.txt
        echo "[*] 已复制随包 file.txt 到 /data/setboot/file.txt"
    else
        cat > /data/setboot/file.txt << 'EOF'
# BootMenu v1.0 配置文件
# 格式: 名称|boot.img路径|dtbo.img路径|图标|参数
# 路径相对于 /data；系统 boot.img 默认写到 recovery 分区
#
# Android 必须带 direct=，表示它就在 boot 分区里，菜单不写分区、直接交出控制权
Android|
direct=Android
default=Android
timeout=7

# 其它系统示例（菜单会把 v0 镜像自动重包成 v1 再写 recovery 分区）
# Windows|/setboot/windows/boot.img
# MIUI 14|/setboot/miui14/boot.img|/setboot/miui14/dtbo.img
EOF
        echo "[*] 已创建示例配置: /data/setboot/file.txt"
    fi
fi

echo ""
echo "========================================"
echo "  安装完成!"
echo "========================================"
echo ""
echo "使用方式（菜单在 boot 分区）："
echo "  - 正常开机：屏幕一亮就是菜单，不用按任何键"
echo "  - 切换系统：菜单里选一张卡，自动写 recovery + dtbo 并重启进该系统"
echo "  - 官方 OTA / 完整包会覆盖 boot，菜单没了就重刷一次本镜像"
echo ""
echo "下一步:"
echo "  1. 编辑 /data/setboot/file.txt 添加启动项"
echo "  2. 将各系统 boot.img / dtbo.img 放到 /data/setboot/ 对应目录
  3. 将原版 recovery 镜像放到 /data/setboot/recovery.img，Recovery 项才能正常工作"
echo ""
echo "操作说明:"
echo "  音量+ / 音量- : 上下选择，同时取消倒计时（默认 7 秒）"
echo "  电源键 : 执行选中；触屏先点选，双击同一张才执行"
echo "  高级选项 : Recovery / Fastboot / Fastbootd / EDL 9008 / 关机"
echo ""
