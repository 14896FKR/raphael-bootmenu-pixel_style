#!/system/bin/sh
# BootMenu charge-mode launcher (runs as the `charger` service in charger boot)
LOG=/tmp/bootmenu_charge.log
echo "=== charge launcher ===" > $LOG
echo 0 > /sys/fs/selinux/enforce 2>/dev/null
BOOTDEV=$(getprop ro.boot.bootdevice 2>/dev/null)
[ -z "$BOOTDEV" ] && BOOTDEV="1d84000.ufshc"
i=0
while [ $i -lt 20 ]; do
  [ -e "/dev/block/platform/soc/$BOOTDEV" ] && break
  sleep 1; i=$((i+1))
done
[ ! -e /dev/block/bootdevice ] && ln -s "/dev/block/platform/soc/$BOOTDEV" /dev/block/bootdevice 2>/dev/null
mkdir -p /data 2>/dev/null
mount -t f2fs /dev/block/bootdevice/by-name/userdata /data >> $LOG 2>&1
[ $? -ne 0 ] && mount -t ext4 /dev/block/bootdevice/by-name/userdata /data >> $LOG 2>&1
mkdir -p /data/setboot 2>/dev/null
echo "charge launcher ran at $(date)" >> /data/setboot/charge_boot.log 2>/dev/null
# Run the charge page once.  It returns only when the user chose the recovery
# entry, rebooted/powered off, or pulled the cable.
/sbin/bootmenu >> $LOG 2>&1
rc=$?
echo "bootmenu exit: $rc" >> $LOG

# Leaving on "Recovery" hands over to the real recovery binary.  Do not loop
# back into the charge page: that is what made the screen go black and then
# pop back to the charge page (looks like a random black flash).
if [ -x /system/bin/recovery ]; then
    echo "exec recovery" >> $LOG
    exec /system/bin/recovery
fi
echo "no recovery binary, staying idle" >> $LOG
while true; do sleep 5; done
