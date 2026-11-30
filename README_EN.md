<p align="center">
  <img src="docs/preview-v1-home.jpg" width="240" alt="BootMenu v1.0 home screen">
</p>

<h1 align="center">BootMenu</h1>

<p align="center">
  <b>A graphical multi-boot menu for the Redmi K20 Pro (raphael)</b><br>
  Light frosted-glass UI · tap a card to switch systems · the menu sits in the boot partition, so powering on lands straight in it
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
  <b>English</b> · <a href="README.md">简体中文</a>
</p>

---

## What it is

A boot-time multi-system menu for the Redmi K20 Pro (**raphael**, Snapdragon 855 / msmnile).

It is a statically linked aarch64 binary packed with the OrangeFox Recovery ramdisk into one boot image, and it is **flashed to the boot partition**. The boot partition is the first thing the bootloader runs, so no key combo, no detour through recovery — the menu is simply there on power-on:

- Tap a system card → that system's `boot.img` is written to the **recovery partition**, `dtbo.img` to the **dtbo partition**, then `boot-recovery` is written to misc → on reboot the bootloader boots the recovery partition, which is the system you just wrote
- The menu itself stays in the boot partition; switching only touches recovery / dtbo / misc, never system or vendor
- The trade-off: a stock full package or OTA rewrites boot and wipes the menu — flash the image again and it's back

> [!WARNING]
> Partition flashing is risky. This has only been tested on the K20 Pro (raphael). Do not flash it on other devices. Make sure you can recover with fastboot, and back up your boot / recovery partitions first.

---

## Features

| Capability | Details |
| --- | --- |
| **Frosted-glass UI** | v1.0 default: pale cyan → white → lavender gradient, translucent white rounded cards, blue outline + check mark on the selected card |
| **Card icons** | Each system can have a PNG/JPG icon; without one, a letter tile from the system name initial is drawn |
| **Boot animation** | Choosing a system plays an icon + loading-ring animation before flashing |
| **Advanced options** | A card at the bottom opens a power panel: Recovery / Fastboot / EDL 9008 / Reboot / Power off |
| **Off-mode charging** | Plugged in while powered off it shows a stock-charger style screen: pure black, outlined battery, horizontal green fill, white bolt, large percentage |
| **Test mode** | No config file, or a trailing `test` (or `text`) line, shows four demo cards (Android / Windows / Linux / iOS); swipe **and tap both work**, but nothing is ever flashed |
| **Configurable partition targets** | `boot_target` / `dtbo_target` / `reboot_to` globally, overridable per entry (`boot=recovery`) |
| **Real graphics** | Direct DRM/KMS output (raphael has no `/dev/fb0`), double buffering + page flip, no flicker |
| **Touch + keys** | Swipe to move, tap to launch, Volume ± to select, Power to confirm |
| **Unlimited entries** | Dynamic list, automatic scrolling when it overflows |
| **GRUB-style themes** | `theme.conf` can switch between glass / classic styles, with wallpaper and full color set |
| **Countdown + default** | Auto-boots the default entry; any input cancels; `timeout=0` disables it |
| **Battery percentage** | `72%` right next to the battery icon, `72%+` while charging, turns red below 20% |
| **Responsiveness** | Glyph drawing merges same-alpha runs per row; a full-screen repaint costs about 1/4 of what it used to |
| **Fonts** | Latin letters and digits use **Kirk Mono Regular**, CJK uses MiSans — both drawn on one baseline into 4bpp bitmap faces (64px body, 128px hero), real proportional advances, no fake spacing |

### What's new in v1.0

- **New frosted-glass home screen** — card layout replaces the old dark list; legacy dark theme files automatically fall back to the classic style
- **System icons** — put an icon path in the 4th config field (PNG / JPG)
- **Boot animation** — plays a loading-ring animation after choosing a system
- **Advanced options** — the bottom card opens the power panel (Recovery / Fastboot / EDL / Reboot / Power off) at once
- **Off-mode charging screen** — enters it when `androidboot.mode=charger` is detected, redrawn to look like the stock charger (black, green horizontal fill, white bolt, large percentage)
- **Test mode** — automatic when no config exists, or forced with a `test` line; touch works normally, tapping just never flashes
- **Partition mapping** — `boot.img` can go to boot or recovery; `reboot_to` can be system / recovery / fastboot / edl / poweroff
- **Swipe gestures** — the input layer now records both touch-down and touch-up; ≥40px vertical travel counts as a swipe
- **New fonts** — Latin letters and digits use Kirk Mono, CJK uses MiSans, both share one baseline so mixed lines stay level
- **Battery percentage** — the number now sits beside the battery icon, `+` when charging, red below 20%
- **Speed** — glyph drawing merges same-alpha pixels per scanline instead of filling pixel by pixel; full-screen repaint is now roughly 4× faster
- **Fix: "Advanced options" taps did nothing** — the recovery service now has `oneshot` and the wrapper keeps a `/tmp` one-shot marker; previously init relaunched the service after recovery exited, so the menu kept covering the screen
- **Fix: off-mode charging stuck on logo** — the stock `init.recovery.hlthchrg.rc` pointed its `charger` service at a non-existent `/charger -r`; it now runs `/sbin/bootmenu_charge.sh`, with `seclabel` switched from the `charger` domain to `recovery`, `critical` removed (a failing critical service makes init reboot-loop, which also looks like "stuck on logo") and `class core` added
- **Touch reacts on finger-down** — the card under your finger highlights immediately, the tap fires on release; the swipe threshold went from 40px to 110px so a normal tap is no longer mistaken for a swipe (this was the real reason "Advanced options" seemed dead)
- **Tap uses the finger-down point** — a slightly drifted release can no longer land on a different card
- **Volume keys never starve** — one `select` now drains every input device (touch / power / volume) before returning
- **Frosted glass cards, rounder corners** — cards are translucent glass tinted from the background gradient per scanline, corner radius up from 13% to 20% of the card height
- **"Power off charging" removed from Advanced options** — the panel now lists Recovery / Fastboot / EDL / Reboot / Power off
- Version `v1.0`, still signed `by半杯苏打`

---

## How it works

```mermaid
flowchart TD
    A["Power on (no keys)"] --> B["boot partition: BootMenu<br/>(OrangeFox ramdisk, recovery service replaced by bootmenu_wrapper.sh)"]
    B --> C["mount /data → run /sbin/bootmenu"]
    C --> D{"/data/setboot/file.txt<br/>exists?"}
    D -->|"no"| F["Test mode: 4 demo cards<br/>swipe only, taps ignored"]
    D -->|"yes, trailing test"| F
    D -->|"yes"| G["Glass menu: system cards"]
    G -->|"tap a system"| H["Boot animation → boot.img to recovery<br/>dtbo.img to dtbo"]
    H --> I["misc gets boot-recovery → reboot"]
    I --> J["bootloader boots the recovery partition<br/>= the system just written"]
    F -->|"back"| G
```

Key points:

- The menu lives in the **boot partition** and switching only touches recovery / dtbo / misc, so it can't overwrite itself
- The cost is **one reboot**: pick in the menu, flash, reboot into it — not seamless switching
- If `/data` can't be mounted (e.g. secure lock screen), no config is available → test mode instead of blindly flashing

![Flashing](docs/preview-v1-flash.jpg)

---

## Install

**Requirements**

- Redmi K20 Pro (raphael) with an unlocked bootloader
- A working recovery (tested with OrangeFox R12.1; TWRP-based images of the same structure should work, not individually verified)
- You know how to recover with fastboot

**Option A: fastboot (recommended, back up boot first)**

1. Download `BootMenu_v1.0_OrangeFox.img` from Releases
2. Back up the current boot partition — with root, `dd if=/dev/block/bootdevice/by-name/boot of=/sdcard/boot_backup.img`; or simply keep a copy of your current system's `boot.img`
3. Boot into fastboot and flash:

```sh
fastboot flash boot BootMenu_v1.0_OrangeFox.img
fastboot reboot
```

On the next power-on the menu is right there, no key combo needed.

**Option B: install from recovery**

1. Rename the image to `boot.img` and put it next to `scripts/flash_bootmenu.sh` in `/sdcard/bootmenu/`
2. Boot OrangeFox / TWRP, run the script from a terminal or `adb shell`, answer `y`
3. The script backs up the current boot partition to `/sdcard/boot_backup_<time>.img` before writing BootMenu

```sh
adb push BootMenu_v1.0_OrangeFox.img /sdcard/bootmenu/boot.img
adb push scripts/flash_bootmenu.sh /sdcard/bootmenu/
adb shell "sh /sdcard/bootmenu/flash_bootmenu.sh"
```

> Flashing the boot partition replaces your current kernel and ramdisk — that is exactly how the menu takes over power-on. To get the old system back, restore the boot backup.

---

## Configuration

Config file: `/data/setboot/file.txt` (**optional** — without it the menu runs in test mode)

### System entries

One per line, **no limit on the count**:

```
Name|boot.img path|dtbo.img path|icon image|options
```

- Paths are relative to `/data`, so `/setboot/los21/boot.img` means `/data/setboot/los21/boot.img`
- Fields 3, 4 and 5 are all optional
- Field 5 holds per-entry partition overrides, semicolon separated

```
HyperOS 2.0|/setboot/hyperos/boot.img|/setboot/hyperos/dtbo.img|/setboot/icons/hyperos.png|boot=boot;reboot=system
Windows 11 ARM|/setboot/win11/boot.img||/setboot/icons/win11.png|boot=boot
Ubuntu 24.04|/setboot/ubuntu/boot.img|/setboot/ubuntu/dtbo.img|/setboot/icons/ubuntu.png
iOS 16|/setboot/ios/boot.img||icon=/setboot/icons/ios.png
```

### Global settings

Both `key=value` and `key: value` work:

| Key | Meaning |
| --- | --- |
| `timeout=10` | Countdown seconds before auto-booting the default entry; any input cancels. **`0` disables it (default)** |
| `default=HyperOS 2.0` | Default entry, by name or 1-based index |
| `theme=/setboot/theme.conf` | Theme file; defaults to `/data/setboot/theme.conf` when omitted |
| `boot_target=boot` | Where `boot.img` goes. **Default `boot`**; `recovery` would overwrite the menu itself — use with care |
| `dtbo_target=dtbo` | Where `dtbo.img` goes |
| `reboot_to=system` | Reboot target after flashing: `system` / `recovery` / `fastboot` / `edl` / `poweroff` |
| `test` | A bare line that forces test mode (`text` also accepted); `test=0` turns it off |
| `charge=1` | Boot straight into the charging screen — for verifying the charging UI only |

Partition targets may also be device nodes, e.g. `boot_target=/dev/block/bootdevice/by-name/boot`.

### Layout

```
/data/setboot/
├── file.txt          config (optional)
├── theme.conf        optional theme (glass / classic)
├── bg.png            optional wallpaper (PNG / JPG / BMP)
├── font.hex          optional Unifont .hex glyphs (classic style)
├── icons/
│   ├── hyperos.png
│   └── win11.png
├── hyperos/
│   ├── boot.img
│   └── dtbo.img
└── win11/
    └── boot.img
```

A fully commented template is in [`assets/file.txt.example`](assets/file.txt.example).

---

## Controls

| Input | Action |
| --- | --- |
| Swipe up / down | Move the selection to the next / previous card |
| Tap a system card | Select it and start the flashing flow |
| Tap the big bottom button | Launch the selected system |
| Volume + / − | Cancel the countdown and move up / down |
| Power key | Confirm the selection |
| Back key | **No action** (use the "Advanced options" panel for Recovery / Fastboot) |

In test mode a tap moves the selection but never flashes — the screen stays fully interactive, it just does not write partitions.

---

## Test mode

Two ways in:

1. `/data/setboot/file.txt` does not exist → automatic (first install, and also when `/data` can't be mounted)
2. Put a bare `test` (or `text`) line at the end of the config

Test mode shows four cards (Android / Windows / Linux / iOS) whose icons are drawn procedurally, no image files needed:

![Test mode](docs/preview-v1-testmode.jpg)

---

## Themes

```ini
style: glass            # glass (default, light frosted) / classic (v0.x dark list)

# glass only
bg-top:    "#eeeffc"    # background gradient
bg-bottom: "#e3eaf9"
card-alpha: 196         # card opacity 40-255
shadow-alpha: 42        # card shadow 0-120
accent-color: "#2f8fe8" # selection outline / progress / button
accent-soft:  "#d9e9fb"
button-color: "#2f8fe8"
shadow-color: "#aebdd0"

# shared
desktop-image: "/setboot/bg.png"   # wallpaper, 1080x2340 recommended, cropped to fit
text-color:   "#1a2230"
dim-color:    "#77828f"
```

Legacy dark theme files without a `style` key are detected from the brightness of `bg-top` and automatically kept in the classic look.

Template: [`assets/theme.conf.example`](assets/theme.conf.example).

Charging screen (powered off, cable plugged in):

![Charging](docs/preview-v1-charge.jpg)

---

## FAQ

<details>
<summary>Black screen at boot / straight into recovery</summary>

Check `/tmp/bootmenu.log` (`adb shell cat /tmp/bootmenu.log` from recovery).

The usual cause is `/data` not being mounted: with a secure lock screen, `/data` is unreadable this early. The menu now falls back to test mode (swipe only, no flashing) instead of guessing — remove the lock screen password and try again.
</details>

<details>
<summary>How do I know it won't flash anything without a config?</summary>

Look at test mode: four demo cards only, taps ignored, the bottom button does nothing. Verify the display and touch first, then write a real `file.txt`.
</details>

<details>
<summary>Selected a system but it still comes back to the menu</summary>

Check the `boot.img` / `dtbo.img` paths (relative to `/data`) and that the files exist. boot / recovery / dtbo are all 128MB partitions — oversized images can't be written. The log prints the resolved device node for each entry.
</details>

<details>
<summary>The menu disappeared after a ROM update / OTA</summary>

The menu lives in the boot partition and stock packages / OTAs rewrite boot, wiping it. Flash `BootMenu_v1.0_OrangeFox.img` again (`fastboot flash boot`) — your config under `/data/setboot` is untouched.
</details>

<details>
<summary>Touch is unreliable / swiping doesn't work</summary>

Touch IC nodes vary between batches; the program tries `event0` / `event3` / `event4`. The swipe threshold is 40px of vertical travel, so swipe slowly and deliberately. Volume keys always work as a fallback.
</details>

<details>
<summary>System names show as boxes</summary>

v1.0 ships 188 common CJK glyphs plus full ASCII. For anything missing, drop a [GNU Unifont](https://unifoundry.com/unifont/) `.hex` file at `/data/setboot/font.hex` (mostly needed by the classic style).
</details>

<details>
<summary>Other devices?</summary>

No. The kernel, partition layout and DRM nodes all target raphael specifically; porting means editing the source and rebuilding.
</details>

<details>
<summary>Off-mode charging stuck on the boot logo</summary>

BootMenu in the boot partition is also what the device loads when you plug in while powered off — that is why the charge page can exist at all. To debug, boot into recovery afterwards and read `/data/setboot/charge_boot.log`.

- No log at all → the charge page never started. Check that the image is actually in the boot partition (`fastboot flash boot`), not recovery.
- Log shows the program started but the screen stayed black → a second process grabbed DRM; re-flash the current image (the charge service is one-shot in v1.0).
- Stuck on the MI logo → the charger branch never fired; confirm `/proc/cmdline` contains `androidboot.mode=charger` or `poweroff_charging`.
</details>

---

## Build from source

Dependencies (Debian / Ubuntu):

```sh
sudo apt-get install gcc-aarch64-linux-gnu libc6-dev-arm64-cross cpio python3
```

You need an OrangeFox / TWRP recovery image for raphael as the base:

```sh
./build.sh <base_recovery.img> [output path] [exit-on-adv]
# exit-on-adv=0  bottom card is "advanced options" -> power panel (default, OrangeFox)
# exit-on-adv=1  bottom card is "exit menu" -> leaves BootMenu (other recoveries)
```

Five stages: compile the static aarch64 binary → unpack the base image → extract the ramdisk cpio → inject `bootmenu` + wrapper and rewrite the recovery service → repack the ramdisk and rebuild the boot image.

The glyph table is generated (`src/ui_font.h` is a build artifact):

```sh
python3 tools/gen_ui_font.py src/bootmenu.c src/ui_font.h
# needs PIL + Kirk Mono Regular + MiSans; charset is scanned from the source
```

| Path | Contents |
| --- | --- |
| `src/bootmenu.c` | Main program (DRM, input, glass rendering, config, theme, flashing) |
| `src/ui_font.h` | Generated fonts: 64px body face + 128px hero face (4bpp, Kirk Mono + MiSans) |
| `src/bootmenu_wrapper.sh` | Mounts `/data`, starts the menu, `exec`s the real recovery on exit |
| `src/inject.py` | Patches `init.recovery.service.rc` in the ramdisk |
| `src/unpack_bootimg.py` / `pack_bootimg.py` | Boot image unpack / repack |
| `src/repack_cpio.py` | Ramdisk repack (newc + gzip) |
| `scripts/flash_bootmenu.sh` | One-shot installer inside recovery |
| `assets/` | `file.txt` / `theme.conf` templates |
| `tools/gen_ui_font.py` | UI font generator |

Output: a ~39MB recovery image (the static aarch64 binary is ~830KB; the rest is the OrangeFox kernel + ramdisk).

---

## Versions

| Version | Highlights |
| --- | --- |
| **v1.0** | Frosted-glass cards, system icons, boot animation, off-mode charging, test mode (tap allowed, never flashes), configurable partition targets (`boot_target` / `reboot_to`), swipe gestures; one codebase, two builds: OrangeFox build with the power panel, other-recovery build where the card exits the menu |
| v0.8 | Recovery entry exits to OrangeFox; unlimited entries + auto scroll; back key disabled, volume keys cancel the countdown |
| v0.7 | GRUB-style themes, Recovery entry, power action cards, countdown + default entry, live battery, CJK bitmap extension |
| v0.6 | Fixed the DRM black screen (master + CRTC reconfiguration + double buffer page flip); flash recovery + reboot into recovery |

---

## Download

| Image | Bottom card | Base |
| --- | --- | --- |
| `BootMenu_v1.0_OrangeFox.img` | "Advanced options" → power panel (Recovery / Fastboot / EDL / Reboot / Power off / Charging) | Redmi K20 Pro + **OrangeFox Recovery** |

> For another recovery base you can still build the "Exit menu" shape with `./build.sh <base> <out> 1`; it is no longer shipped separately.

- Releases / tags: [`BootMenu_raphael_v1.0`](https://github.com/oneder32/raphael-bootmenu/releases)
- Want to tweak it: clone this repo and follow "Build from source" above

---

## Community

Questions, feature requests, or device-port contributions — join the group:

<p align="center">
  <b>QQ group: 1085925013</b>
</p>

Issues are welcome too; attaching `/tmp/bootmenu.log` and device info speeds things up.

---

## Donate

If this menu saved you some time:

<p align="center">
  <img src="docs/donate.png" width="220" alt="Donate QR code">
</p>

---

## License

[GPL-2.0](LICENSE). Built on OrangeFox Recovery's kernel and ramdisk packaging, which keep their original licenses.

<p align="center"><sub>BootMenu v1.0 · by半杯苏打 · Redmi K20 Pro (raphael)</sub></p>
