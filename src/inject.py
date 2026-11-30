#!/usr/bin/env python3
"""
Inject BootMenu into an extracted recovery ramdisk tree:
  - copy the bootmenu binary and wrapper into /sbin
  - rewrite init.recovery.service.rc so the `recovery` service runs
    /sbin/bootmenu_wrapper.sh instead of the real recovery binary.

The wrapper mounts /data, shows the menu, flashes the chosen images and
finally execs the real recovery binary (/system/bin/recovery), so the
original recovery is untouched on disk and still runs as a fallback.

Usage: inject.py <ramdisk_dir> <bootmenu_binary> <wrapper_script>
"""
import os
import sys
import shutil
import re
import stat

RC_NAME = "init.recovery.service.rc"


def patch_service_rc(rc_path):
    with open(rc_path, 'r', encoding='utf-8', errors='replace') as f:
        text = f.read()

    lines = text.splitlines()
    out = []
    patched = False
    for line in lines:
        stripped = line.lstrip()
        if stripped.startswith("service recovery "):
            indent = line[:len(line) - len(stripped)]
            out.append(f"{indent}service recovery /sbin/bootmenu_wrapper.sh")
            out.append(f"{indent}    oneshot")
            patched = True
        else:
            out.append(line)

    if not patched:
        # No recovery service found; append one (keeps the recovery socket +
        # SELinux label OrangeFox/TWRP expect).
        out += [
            "",
            "# BootMenu: added by inject.py",
            "service recovery /sbin/bootmenu_wrapper.sh",
            "    socket recovery stream 422 system system",
            "    seclabel u:r:recovery:s0",
            "",
        ]

    with open(rc_path, 'w', encoding='utf-8') as f:
        f.write("\n".join(out) + "\n")
    return patched


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        sys.exit(1)
    ramdisk_dir, binary, wrapper = sys.argv[1:4]

    sbin = os.path.join(ramdisk_dir, "sbin")
    os.makedirs(sbin, exist_ok=True)

    dst_bin = os.path.join(sbin, "bootmenu")
    dst_wrap = os.path.join(sbin, "bootmenu_wrapper.sh")
    shutil.copyfile(binary, dst_bin)
    shutil.copyfile(wrapper, dst_wrap)
    os.chmod(dst_bin, 0o755)
    os.chmod(dst_wrap, 0o755)
    print(f"installed {dst_bin}")
    print(f"installed {dst_wrap}")

    # Charge mode ------------------------------------------------------------
    # This base (OrangeFox R12.1) never imports init.recovery.hlthchrg.rc and
    # has no `on charger` trigger, so in charger boot Android init runs no
    # charger service at all -> the boot splash stays on screen (the dreaded
    # "stuck on logo").  We import the rc, give it a charger-class service that
    # launches the BootMenu charge page, and start it from the charger trigger.
    chg_launcher = os.path.join(sbin, "bootmenu_charge.sh")
    here = os.path.dirname(os.path.abspath(__file__))
    wrapper_dir = os.path.dirname(os.path.abspath(wrapper))
    src_chg = next((c for c in (os.path.join(here, "bootmenu_charge.sh"),
                               os.path.join(wrapper_dir, "bootmenu_charge.sh"))
                    if os.path.exists(c)), None)
    chg_ok = False
    if src_chg:
        shutil.copyfile(src_chg, chg_launcher)
        os.chmod(chg_launcher, 0o755)
        chg_ok = True
        print("installed %s" % chg_launcher)

    chg_rc = os.path.join(ramdisk_dir, "init.recovery.hlthchrg.rc")
    if chg_ok and os.path.exists(chg_rc):
        content = (
            "# charger for Android 8.0 and up -- BootMenu charge page\n"
            "\n"
            "service charger /sbin/bootmenu_charge.sh\n"
            "    class charger\n"
            "    user root\n"
            "    oneshot\n"
            "    seclabel u:r:recovery:s0\n"
            "\n"
            "on charger\n"
            "    start charger\n"
            "\n"
            "on property:ro.boot.mode=charger\n"
            "    start charger\n"
        )
        with open(chg_rc, 'w', encoding='utf-8') as f:
            f.write(content)
        print("rewrote init.recovery.hlthchrg.rc (BootMenu charge page, class charger)")

    # make sure init.rc imports it
    init_rc = os.path.join(ramdisk_dir, "system/etc/init/hw/init.rc")
    if os.path.exists(init_rc) and chg_ok:
        with open(init_rc, encoding='utf-8', errors='replace') as f:
            t = f.read()
        if "init.recovery.hlthchrg.rc" not in t:
            marker = "import /init.recovery.service.rc"
            if marker in t:
                t = t.replace(marker, marker + "\nimport /init.recovery.hlthchrg.rc", 1)
                with open(init_rc, 'w', encoding='utf-8') as f:
                    f.write(t)
                print("init.rc: imported init.recovery.hlthchrg.rc")
            else:
                print("WARN: import marker not found in init.rc")

    rc_path = os.path.join(ramdisk_dir, RC_NAME)
    if not os.path.exists(rc_path):
        print(f"ERROR: {RC_NAME} not found in ramdisk root", file=sys.stderr)
        sys.exit(2)
    replaced = patch_service_rc(rc_path)
    print(f"patched {RC_NAME} (recovery service replaced={replaced})")


if __name__ == '__main__':
    main()
