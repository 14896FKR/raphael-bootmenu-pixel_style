#!/sbin/sh
# BootMenu v0.86 安装脚本
# 在 Recovery (OrangeFox/TWRP) 中运行
# 用法: 在 Recovery 中通过 ADB 或终端执行: sh flash_bootmenu.sh
#
# v0.86 起 BootMenu（含橙狐）常驻 recovery 分区；系统 boot.img 在切换时
# 刷到 boot 分区。本安装器只改写 recovery，不动 boot（当前系统）。

echo "========================================"
echo "  BootMenu v0.86 Multi-Boot Installer"
echo "  for Redmi K20 Pro (raphael)"
echo "  -> 安装到 recovery 分区（常驻菜单）"
echo "========================================"
echo ""

# 检查是否在 recovery 环境
if [ ! -d /dev/block/bootdevice ]; then
    echo "[!] 未找到 bootdevice, 请确保在 Recovery 中运行"
    exit 1
fi

RECOVERY_PARTITION="/dev/block/bootdevice/by-name/recovery"
MENU_IMG="/sdcard/bootmenu/recovery.img"

# 查找 recovery.img 位置
if [ -f "/sdcard/bootmenu/recovery.img" ]; then
    MENU_IMG="/sdcard/bootmenu/recovery.img"
elif [ -f "/external_sd/bootmenu/recovery.img" ]; then
    MENU_IMG="/external_sd/bootmenu/recovery.img"
elif [ -f "/usb_otg/bootmenu/recovery.img" ]; then
    MENU_IMG="/usb_otg/bootmenu/recovery.img"
elif [ -f "./recovery.img" ]; then
    MENU_IMG="./recovery.img"
else
    echo "[!] 未找到 recovery.img"
    echo "    请将 recovery.img 放到 /sdcard/bootmenu/ 目录"
    exit 1
fi

echo "[*] 找到镜像: $MENU_IMG"
echo "[*] 目标分区: $RECOVERY_PARTITION (recovery)"
echo ""
echo "[!] 即将把 BootMenu 刷入 recovery 分区（覆盖当前橙狐/TWRP）"
echo "[!] boot 分区（当前系统）不会被改动"
echo ""
read -p "确认刷入? (y/N): " confirm
if [ "$confirm" != "y" ] && [ "$confirm" != "Y" ]; then
    echo "[*] 已取消"
    exit 0
fi

echo ""
echo "[*] 正在备份当前 recovery 分区..."
dd if="$RECOVERY_PARTITION" of="/sdcard/recovery_backup_$(date +%Y%m%d_%H%M%S).img" 2>/dev/null
echo "[*] 备份完成 (保存到 /sdcard/，可用于恢复原 recovery)"

echo "[*] 正在刷入 BootMenu 到 recovery..."
dd if="$MENU_IMG" of="$RECOVERY_PARTITION" 2>/dev/null
sync

echo "[*] 刷入完成!"
echo ""
echo "[*] 创建配置目录..."
mkdir -p /data/setboot

# 如果配置文件不存在，优先使用随包 file.txt，否则创建示例
if [ ! -f /data/setboot/file.txt ]; then
    if [ -f "./file.txt" ]; then
        cp -f ./file.txt /data/setboot/file.txt
        echo "[*] 已复制随包 file.txt 到 /data/setboot/file.txt"
    else
        cat > /data/setboot/file.txt << 'EOF'
# BootMenu v0.86 配置文件
# 格式: 名称|boot.img路径|dtbo.img路径
# 路径相对于 /data
#
# 示例:
# MIUI 14|/setboot/miui14/boot.img|/setboot/miui14/dtbo.img
# LineageOS 21|/setboot/los21/boot.img|/setboot/los21/dtbo.img
EOF
        echo "[*] 已创建示例配置: /data/setboot/file.txt"
    fi
fi

echo ""
echo "========================================"
echo "  安装完成!"
echo "========================================"
echo ""
echo "使用方式（v0.86 起菜单常驻 recovery）："
echo "  - 正常开机直接进入当前系统"
echo "  - 切换系统: 重启到 recovery（关机后 电源+音量上，或 adb reboot recovery）"
echo "    在菜单中选系统，它会把 boot.img 刷到 boot 分区并重启进入"
echo ""
echo "下一步:"
echo "  1. 编辑 /data/setboot/file.txt 添加启动项"
echo "  2. 将各系统 boot.img / dtbo.img 放到 /data/setboot/ 对应目录"
echo ""
echo "操作说明:"
echo "  音量+ / 音量- : 上下选择"
echo "  电源键 / 触控点击 : 确认启动"
echo "  Recovery 动作项 : 进入橙狐 OrangeFox"
echo ""
