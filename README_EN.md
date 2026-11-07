<p align="center">
  <img src="docs/preview-menu.jpg" width="240" alt="BootMenu v0.8 main menu">
</p>

<h1 align="center">BootMenu</h1>

<p align="center">
  <b>A graphical multi-boot menu for the Redmi K20 Pro (raphael)</b><br>
  Pick a ROM with one tap at boot. The menu lives in the boot partition and is never overwritten.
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
  <b>English</b> · <a href="README.md">简体中文</a>
</p>

---

## What it is

A boot-time multi-ROM selector for the Redmi K20 Pro (codename **raphael**, Snapdragon 855 / msmnile).

It is a statically linked aarch64 program packed into an OrangeFox Recovery ramdisk, and it **resides in the boot partition**. On every boot it shows the menu first; whichever ROM you pick, its `boot.img` is written to the **recovery** partition, its `dtbo.img` to the **dtbo** partition, `misc` is flagged `boot-recovery`, and the device reboots — the bootloader then boots from the recovery partition, which starts the ROM you chose.

Because the menu itself lives in boot and never touches system/vendor, switching ROMs and OTA updates cannot overwrite it. It is there again on the next boot.

> [!WARNING]
> Partition flashing can brick a device. This project is tested on the K20 Pro (raphael) only — do not flash it on other devices. Make sure you can recover with fastboot and back up boot/recovery first.

---

## Features

| Feature | Detail |
| --- | --- |
| **Graphical UI** | Draws straight through DRM/KMS (raphael has no `/dev/fb0`), double-buffered page flips — no flicker |
| **Touch + keys** | Volume ± to move, Power to confirm, capacitive touch to pick directly |
| **Unlimited ROMs** | Dynamic list; long lists scroll with `^ more` / `v more` hints |
| **Auto flash** | Writes `boot.img` → recovery, `dtbo.img` → dtbo, flags `misc`, then reboots |
| **Always resident** | Lives in the boot partition; switching ROMs never overwrites it |
| **GRUB-style theming** | `theme.conf` with a background image (PNG / JPG / BMP) and the full palette |
| **Countdown + default** | Auto-boots the default ROM; any input cancels. `timeout=0` disables it |
| **Live battery** | Percentage and charging state in the header |
| **Power actions** | Recovery, Fastboot, EDL (9008), Reboot, Poweroff |
| **CJK glyphs** | Built-in bitmap glyphs, plus optional Unifont `font.hex` for more characters |

### What's new in v0.8

- **The Recovery entry now exits the menu** — the wrapper `exec`s the real OrangeFox recovery directly, no extra reboot
- **No more 10-ROM cap** — the list scrolls automatically
- **Back key removed** — pressing it does nothing; volume keys cancel the countdown and move the selection
- Version bumped to `v0.8`; the signature stays `by半杯苏打`

---

## How it works

```mermaid
flowchart TD
    A["Power on"] --> B["boot partition: BootMenu<br/>OrangeFox kernel + patched ramdisk"]
    B --> C["recovery service replaced by<br/>/sbin/bootmenu_wrapper.sh"]
    C --> D["mount /data → run /sbin/bootmenu"]
    D --> E["read /data/setboot/file.txt"]
    E --> F["menu: ROM entries + boot / power actions"]
    F -->|"pick a ROM"| G["dd boot.img → recovery<br/>dd dtbo.img → dtbo"]
    G --> H["write boot-recovery into misc"]
    H --> I["reboot → boot from recovery<br/>into the chosen ROM"]
    F -->|"Recovery"| J["exit menu → exec OrangeFox"]
    F -->|"Fastboot / EDL / Poweroff"| K["act, then reboot or power off"]
```

Key points:

- The boot partition always holds BootMenu, so the menu survives every ROM switch
- Switching costs **one reboot plus a boot from the recovery partition** — it is not seamless
- If `/data` cannot be mounted (encrypted storage, for example), the config is unreadable and the program exits straight into OrangeFox

![Flashing screen](docs/preview-flash.jpg)

---

## Install

**Requirements**

- Redmi K20 Pro (raphael) with an unlocked bootloader
- A working Recovery (tested with OrangeFox R12.1; TWRP with an equivalent layout should work, untested)
- You know how to recover with fastboot

**Three steps**

1. Grab `bootmenu_boot_v0.8.img` from the Releases page
2. Create a `bootmenu` folder in internal storage and put `boot.img` + `flash_bootmenu.sh` in it
3. Boot into Recovery, run the script from the terminal or `adb shell`, answer `y`

```sh
# inside Recovery
adb push bootmenu_boot_v0.8.img /sdcard/bootmenu/boot.img
adb push scripts/flash_bootmenu.sh /sdcard/bootmenu/
adb shell "sh /sdcard/bootmenu/flash_bootmenu.sh"
```

The script backs up the current boot partition to `/sdcard/bootmenu/boot_backup.img` before flashing BootMenu. Reboot and the menu appears.

---

## Configuration

Config file: `/data/setboot/file.txt`

### ROM entries

One per line, **no limit**:

```
DisplayName|/path/to/boot.img|/path/to/dtbo.img
```

Paths are relative to `/data`, so `/setboot/los21/boot.img` means `/data/setboot/los21/boot.img`.

```
MIUI 14 Stable|/setboot/miui14/boot.img|/setboot/miui14/dtbo.img
LineageOS 21|/setboot/los21/boot.img|/setboot/los21/dtbo.img
Evolution X|/setboot/evox/boot.img|/setboot/evox/dtbo.img
```

### Global settings

`key=value` or `key: value`:

| Key | Meaning |
| --- | --- |
| `timeout=10` | Countdown in seconds, then auto-boot the default entry; any key or touch cancels it. **`0` disables the countdown (default)** |
| `default=LineageOS 21` | Default entry by name or 1-based index; falls back to the first entry. Marked with a badge |
| `theme=/setboot/theme.conf` | Theme file; if omitted, `/data/setboot/theme.conf` is tried automatically |

### Layout

```
/data/setboot/
├── file.txt          config
├── theme.conf        optional: GRUB-style theme
├── bg.png            optional: theme background (PNG / JPG / BMP)
├── font.hex          optional: Unifont .hex glyphs
├── miui14/
│   ├── boot.img
│   └── dtbo.img
└── los21/
    ├── boot.img
    └── dtbo.img
```

A fully commented example lives in [`assets/file.txt.example`](assets/file.txt.example).

---

## Controls

| Input | Action |
| --- | --- |
| Volume + / − | Cancel the countdown, move the selection up / down (scrolls when the list is long) |
| Power key | Confirm the selected entry |
| Touch an entry | Select it directly |
| Back key | **Does nothing** (use the Recovery entry to leave the menu) |

Any input during the countdown cancels it, so it never fires by accident.

---

## Theming

GRUB-style, colors as `#RRGGBB`, driven by one `theme.conf`:

```ini
desktop-image: "/setboot/bg.png"   # background, 1080x2340 recommended, center-cropped

bg-top:           "#1a1a2e"        # gradient when there is no background image
bg-bottom:        "#16213e"

title-color:      "#ffd700"        # header title
text-color:       "#eeeeee"        # entry text
dim-color:        "#9aa4b2"        # secondary text
panel-color:      "#0f3460"        # entry panel
border-color:     "#e94560"        # entry border
selected-bg:      "#e94560"        # selected panel
selected-fg:      "#ffffff"        # selected text
accent-color:     "#22d3ee"        # actions / countdown / section titles
```

See [`assets/theme.conf.example`](assets/theme.conf.example).

---

## FAQ

<details>
<summary>Black screen at boot / jumps into Recovery</summary>

Check `/tmp/bootmenu.log` first (`adb shell cat /tmp/bootmenu.log` from Recovery).

The usual cause is `/data` not being mounted: with an encrypted lock screen, `/data` is unreadable this early, so the config is missing and the program exits into OrangeFox. Remove the lock screen password and retry.
</details>

<details>
<summary>Picking a ROM drops back to the menu</summary>

Verify the `boot.img` / `dtbo.img` paths (relative to `/data`) and that the files exist. Both recovery and dtbo partitions are 128MB — an oversized image will not fit.
</details>

<details>
<summary>Touch does not work</summary>

Touch IC nodes differ between batches; the program tries `event0` / `event3` / `event4`. Volume keys and Power still work.
</details>

<details>
<summary>ROM names show as boxes</summary>

Built-in glyphs cover common characters only. Drop a [GNU Unifont](https://unifoundry.com/unifont/) `.hex` file at `/data/setboot/font.hex` and reboot.
</details>

<details>
<summary>Will an OTA wipe the menu?</summary>

No. The menu lives in boot, and regular OTAs leave it alone. Only a full factory package that includes boot will overwrite it — re-run `flash_bootmenu.sh` and it is back.
</details>

<details>
<summary>Can I port this to another device?</summary>

Not as-is. The base kernel, partition layout and DRM nodes are all raphael-specific; porting means editing the source and rebuilding.
</details>

---

## Build from source

Dependencies (Debian / Ubuntu):

```sh
sudo apt-get install gcc-aarch64-linux-gnu cpio python3
```

You need an OrangeFox / TWRP recovery image for raphael as the base:

```sh
./build.sh <base_recovery.img> [output path, default out/boot.img]
```

Five stages: compile the static aarch64 binary → unpack the base image → extract the ramdisk cpio → inject `bootmenu` + wrapper and patch the recovery service → repack the ramdisk and rebuild boot.img.

| Path | Contents |
| --- | --- |
| `src/bootmenu.c` | The program (DRM output, input, menu, config, theme, flashing) |
| `src/bootmenu_wrapper.sh` | Mounts `/data`, starts the menu, then `exec`s the real recovery |
| `src/inject.py` | Patches `init.recovery.service.rc` inside the ramdisk |
| `src/unpack_bootimg.py` / `pack_bootimg.py` | Unpack / repack the boot image |
| `src/repack_cpio.py` | Repack the ramdisk (newc + gzip) |
| `scripts/flash_bootmenu.sh` | One-shot installer for Recovery |
| `assets/` | `file.txt` / `theme.conf` templates |

Output: a ~37.5MB boot.img (the static aarch64 binary is ~690KB; the rest is the OrangeFox kernel and ramdisk).

---

## Versions

| Version | Highlights |
| --- | --- |
| **v0.8** | Recovery entry exits into OrangeFox; unlimited ROMs with auto-scroll; Back key removed, volume keys cancel the countdown |
| v0.7 | GRUB-style theming, Recovery entry, power action cards, countdown + default entry, live battery, expanded CJK glyphs |
| v0.6 | Fixed the DRM black screen (master + CRTC re-setup + double-buffered page flips), flash recovery + reboot into recovery |

---

## Download

- Releases / tags: [`BootMenu_raphael_v0.8`](https://github.com/oneder32/raphael-bootmenu/releases)
- Want to tweak it? Clone the repo and follow "Build from source"

---

## Community

Questions, feature requests, or device porting help — join the group:

<p align="center">
  <b>QQ group: 1085925013</b>
</p>

Issues are welcome too; attaching `/tmp/bootmenu.log` and device details speeds things up.

---

## Support

If this menu saves you some time, you can buy the author a drink:

<p align="center">
  <img src="docs/donate.png" width="220" alt="Donation QR">
</p>

---

## License

[GPL-2.0](LICENSE). Built on the OrangeFox Recovery kernel and ramdisk, which keep their original licenses.

<p align="center"><sub>BootMenu v0.8 · by半杯苏打 · Redmi K20 Pro (raphael)</sub></p>
