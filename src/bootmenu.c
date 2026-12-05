/*
 * BootMenu - Android Multi-Boot Boot Menu V0.7
 * For Redmi K20 Pro (raphael) / Qualcomm msmnile
 *
 * Features:
 *   - DRM/framebuffer graphical menu with color UI (double-buffered page flip)
 *   - Volume +/- navigation, Power/touch to select
 *   - Touch screen support (tap to select)
 *   - Reads config from /data/setboot/file.txt
 *   - Selecting a ROM flashes boot.img->recovery, dtbo.img->dtbo, reboots recovery
 *   - Up to 10 boot entries, custom names
 *   - GRUB-style theming: theme.conf (colors) + desktop background image (PNG/JPG)
 *   - Built-in action entries: Recovery / Fastboot / EDL(9008) / Reboot / Poweroff
 *   - Countdown auto-boot with configurable default entry (timeout=0 disables)
 *   - Battery level indicator
 *   - Multi-language font (built-in CJK glyphs + optional /data/setboot/font.hex)
 *   - UTF-8 text rendering
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <signal.h>
#include <poll.h>
#include <time.h>
#include <stdarg.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <drm/drm_fourcc.h>
#include <stdint.h>
#include <math.h>
#include "stb_image.h"
#include "ui_font.h"

#ifndef DRM_MODE_CONNECTED
#define DRM_MODE_CONNECTED 1
#endif

/* ============ Debug logging ============ */
static FILE *log_fp = NULL;
static void bm_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (!log_fp) {
        log_fp = fopen("/tmp/bootmenu.log", "w");
    }
    if (log_fp) {
        va_start(ap, fmt);
        vfprintf(log_fp, fmt, ap);
        va_end(ap);
        fflush(log_fp);
    }
}

#ifdef FIRST_STAGE_CHARGER
/* Android first-stage ramdisk: /dev, /sys, /proc are not mounted yet when
   /first_stage.sh runs.  Mount them best-effort (already mounted -> EBUSY). */
static void first_stage_mounts(void) {
    mkdir("/dev", 0755);
    mkdir("/sys", 0755);
    mkdir("/proc", 0755);
    mkdir("/tmp", 0777);
    mount("devtmpfs", "/dev", "devtmpfs", 0, "");
    mount("sysfs", "/sys", "sysfs", 0, "");
    mount("proc", "/proc", "proc", 0, "");
    mount("tmpfs", "/tmp", "tmpfs", 0, "mode=777");
}
#endif

/* In charger boot the wrapper may not have mounted /data yet; without it the
   config is unreadable and the countdown / default entry silently disappear. */
static void ensure_data_mounted(void) {
    if (access("/data/setboot/file.txt", R_OK) == 0) return;
    mkdir("/data", 0777);
    const char *devs[] = {
        "/dev/block/bootdevice/by-name/userdata",
        "/dev/block/by-name/userdata",
        "/dev/block/platform/soc/1d84000.ufshc/by-name/userdata",
    };
    for (unsigned i = 0; i < sizeof(devs) / sizeof(devs[0]); i++) {
        if (mount(devs[i], "/data", "f2fs", 0, "") == 0 ||
            mount(devs[i], "/data", "ext4", 0, "") == 0)
            break;
    }
}

/* Try to set SELinux permissive */
static void set_selinux_permissive(void) {
    int fd = open("/sys/fs/selinux/enforce", O_WRONLY);
    if (fd >= 0) {
        write(fd, "0", 1);
        close(fd);
    }
}

/* ============ Constants ============ */
#define MAX_ACTIONS     5
#define MAX_NAME_LEN    128
#define MAX_PATH_LEN    256
#define CONFIG_PATH     "/data/setboot/file.txt"
#define FONT_PATH       "/data/setboot/font.hex"
#define THEME_AUTO_PATH "/data/setboot/theme.conf"
#define BOOT_DEV        "/dev/block/bootdevice/by-name/boot"
#define RECOVERY_DEV    "/dev/block/bootdevice/by-name/recovery"
#define DTBO_DEV        "/dev/block/bootdevice/by-name/dtbo"
#define MISC_DEV        "/dev/block/bootdevice/by-name/misc"
#define BOOTMENU_VERSION "1.0"

/* Menu item types */
enum { ITEM_ROM = 0, ITEM_RECOVERY, ITEM_FASTBOOT, ITEM_FASTBOOTD, ITEM_EDL, ITEM_REBOOT,
       ITEM_POWEROFF, ITEM_CHARGE, ITEM_DEMO };   /* DEMO = test-mode entry */
enum { STYLE_GLASS = 0, STYLE_CLASSIC = 1, STYLE_PIXEL = 2 };  /* glass / legacy dark / pixel */

/* ============ Framebuffer ============ */
static int fb_fd = -1;
static struct fb_var_screeninfo fb_vinfo;
static struct fb_fix_screeninfo fb_finfo;
static unsigned char *fb_mem = NULL;
static uint32_t drm_dpms_prop = 0;   /* connector DPMS property id */
static unsigned char *canvas = NULL;   /* software back buffer: full frame lives here */
static int fb_size = 0;
static int fb_bpp = 32;
static int fb_width = 0;
static int fb_height = 0;
static int fb_line_length = 0;
static int display_is_drm = 0; /* 0=fbdev, 1=DRM */

/* ============ DRM display (double-buffered page flip) ============ */
static int drm_fd = -1;
#define DRM_BUFFERS 2
static uint32_t drm_fb_ids[DRM_BUFFERS] = {0, 0};
static uint32_t drm_bo_handles[DRM_BUFFERS] = {0, 0};
static unsigned char *drm_bufs[DRM_BUFFERS] = {NULL, NULL};
static int drm_front = 0; /* currently displayed buffer */
static uint32_t drm_crtc_id = 0;
static uint32_t drm_connector_id = 0;
static struct drm_mode_modeinfo drm_mode;

static int drm_init(void) {
    /* Try to open DRM card */
    drm_fd = open("/dev/dri/card0", O_RDWR);
    if (drm_fd < 0) drm_fd = open("/dev/dri/card1", O_RDWR);
    if (drm_fd < 0) {
        bm_log("[BootMenu] DRM: Cannot open /dev/dri/card0\n");
        return -1;
    }
    bm_log("[BootMenu] DRM: opened card\n");

    /* Explicitly acquire DRM master (needed for modeset/pageflip) */
    int master_ret = ioctl(drm_fd, DRM_IOCTL_SET_MASTER, 0);
    bm_log("[BootMenu] DRM: SET_MASTER ret=%d errno=%d(%s)\n",
           master_ret, errno, master_ret < 0 ? strerror(errno) : "ok");

    /* Get resources */
    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(drm_fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        bm_log("[BootMenu] DRM: GETRESOURCES failed: %s\n", strerror(errno));
        return -1;
    }
    bm_log("[BootMenu] DRM: connectors=%d, crtcs=%d, encoders=%d\n",
           res.count_connectors, res.count_crtcs, res.count_encoders);

    if (res.count_connectors == 0) {
        bm_log("[BootMenu] DRM: No connectors\n");
        return -1;
    }

    /* Allocate connector IDs */
    uint32_t *conn_ids = calloc(res.count_connectors, sizeof(uint32_t));
    uint32_t *crtc_ids = calloc(res.count_crtcs, sizeof(uint32_t));
    uint32_t *enc_ids = calloc(res.count_encoders, sizeof(uint32_t));
    if (!conn_ids || !crtc_ids || !enc_ids) {
        free(conn_ids); free(crtc_ids); free(enc_ids);
        return -1;
    }
    res.connector_id_ptr = (uint64_t)(unsigned long)conn_ids;
    res.crtc_id_ptr = (uint64_t)(unsigned long)crtc_ids;
    res.encoder_id_ptr = (uint64_t)(unsigned long)enc_ids;
    ioctl(drm_fd, DRM_IOCTL_MODE_GETRESOURCES, &res);

    int found = 0;
    for (int ci = 0; ci < res.count_connectors && !found; ci++) {
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = conn_ids[ci];
        if (ioctl(drm_fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) continue;
        if (conn.connection != DRM_MODE_CONNECTED) continue;

        bm_log("[BootMenu] DRM: connector %d connected, modes=%d, encoder=%d\n",
               ci, conn.count_modes, conn.encoder_id);

        if (conn.count_modes == 0) continue;

        /* Get modes */
        struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof(struct drm_mode_modeinfo));
        if (!modes) continue;
        conn.modes_ptr = (uint64_t)(unsigned long)modes;
        conn.count_props = 0;
        conn.count_encoders = 0;
        ioctl(drm_fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn);

        /* Use first mode (preferred/native) */
        memcpy(&drm_mode, &modes[0], sizeof(drm_mode));
        free(modes);

        fb_width = drm_mode.hdisplay;
        fb_height = drm_mode.vdisplay;
        fb_bpp = 32;

        bm_log("[BootMenu] DRM: mode %dx%d\n", fb_width, fb_height);

        /* Get encoder to find CRTC */
        struct drm_mode_get_encoder enc;
        memset(&enc, 0, sizeof(enc));
        enc.encoder_id = conn.encoder_id;
        if (ioctl(drm_fd, DRM_IOCTL_MODE_GETENCODER, &enc) < 0) {
            bm_log("[BootMenu] DRM: GETENCODER failed\n");
            continue;
        }
        drm_crtc_id = enc.crtc_id;
        /* If encoder not bound to a CRTC, find one from possible_crtcs */
        if (drm_crtc_id == 0) {
            for (int ci2 = 0; ci2 < res.count_crtcs; ci2++) {
                if (enc.possible_crtcs & (1 << ci2)) {
                    drm_crtc_id = crtc_ids[ci2];
                    break;
                }
            }
            /* Fallback: use first CRTC */
            if (drm_crtc_id == 0 && res.count_crtcs > 0) {
                drm_crtc_id = crtc_ids[0];
            }
        }
        bm_log("[BootMenu] DRM: crtc_id=%d (possible_crtcs=0x%x)\n", drm_crtc_id, enc.possible_crtcs);

        /* Create two dumb buffers for page-flip double buffering */
        uint32_t chosen_format = DRM_FORMAT_XBGR8888;
        for (int bi = 0; bi < DRM_BUFFERS; bi++) {
            struct drm_mode_create_dumb create;
            memset(&create, 0, sizeof(create));
            create.width = fb_width;
            create.height = fb_height;
            create.bpp = 32;
            if (ioctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) < 0) {
                bm_log("[BootMenu] DRM: CREATE_DUMB %d failed: %s\n", bi, strerror(errno));
                goto next_connector;
            }
            drm_bo_handles[bi] = create.handle;
            if (bi == 0) {
                fb_line_length = create.pitch;
                fb_size = create.size;
            }
            /* Map */
            struct drm_mode_map_dumb map;
            memset(&map, 0, sizeof(map));
            map.handle = create.handle;
            if (ioctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &map) < 0) {
                bm_log("[BootMenu] DRM: MAP_DUMB %d failed: %s\n", bi, strerror(errno));
                goto next_connector;
            }
            drm_bufs[bi] = mmap(NULL, create.size, PROT_READ | PROT_WRITE,
                                MAP_SHARED, drm_fd, map.offset);
            if (drm_bufs[bi] == MAP_FAILED) {
                bm_log("[BootMenu] DRM: mmap %d failed: %s\n", bi, strerror(errno));
                drm_bufs[bi] = NULL;
                goto next_connector;
            }
            memset(drm_bufs[bi], 0, create.size);
            /* Add framebuffer */
            struct drm_mode_fb_cmd2 fbc;
            memset(&fbc, 0, sizeof(fbc));
            fbc.width = fb_width;
            fbc.height = fb_height;
            fbc.pixel_format = chosen_format;
            fbc.handles[0] = create.handle;
            fbc.pitches[0] = create.pitch;
            fbc.offsets[0] = 0;
            if (ioctl(drm_fd, DRM_IOCTL_MODE_ADDFB2, &fbc) < 0) {
                /* Try XRGB */
                chosen_format = DRM_FORMAT_XRGB8888;
                fbc.pixel_format = chosen_format;
                if (ioctl(drm_fd, DRM_IOCTL_MODE_ADDFB2, &fbc) < 0) {
                    bm_log("[BootMenu] DRM: ADDFB2 %d failed: %s\n", bi, strerror(errno));
                    goto next_connector;
                }
            }
            drm_fb_ids[bi] = fbc.fb_id;
        }
        bm_log("[BootMenu] DRM: %d dumb buffers, pitch=%d size=%d, fmt=%s\n",
               DRM_BUFFERS, fb_line_length, fb_size,
               chosen_format == DRM_FORMAT_XBGR8888 ? "XBGR8888" : "XRGB8888");
        /* Drawing always goes to buffer 1 (back) initially; buffer 0 is
           displayed by the initial SETCRTC (zeroed = black) */
        if (!canvas) {
            canvas = malloc(fb_size);
            if (canvas) memset(canvas, 0, fb_size);
        }
        fb_mem = canvas ? canvas : drm_bufs[1];

        /* Set CRTC with first buffer. Do disable->enable cycle to cleanly
           take over from bootloader continuous splash */
        uint32_t conn_id_for_set = conn_ids[ci];
        {
            /* Disable first */
            struct drm_mode_crtc off;
            memset(&off, 0, sizeof(off));
            off.crtc_id = drm_crtc_id;
            off.fb_id = 0;
            off.set_connectors_ptr = (uint64_t)(unsigned long)&conn_id_for_set;
            off.count_connectors = 1;
            ioctl(drm_fd, DRM_IOCTL_MODE_SETCRTC, &off);
            usleep(100000);
        }
        struct drm_mode_crtc set;
        memset(&set, 0, sizeof(set));
        set.crtc_id = drm_crtc_id;
        set.fb_id = drm_fb_ids[0];
        set.mode = drm_mode;
        set.mode_valid = 1;
        set.set_connectors_ptr = (uint64_t)(unsigned long)&conn_id_for_set;
        set.count_connectors = 1;
        if (ioctl(drm_fd, DRM_IOCTL_MODE_SETCRTC, &set) < 0) {
            bm_log("[BootMenu] DRM: SETCRTC failed: %s (crtc=%d conn=%d)\n",
                   strerror(errno), drm_crtc_id, conn_id_for_set);
            goto next_connector;
        }
        /* Read back CRTC state to verify */
        struct drm_mode_crtc getc;
        memset(&getc, 0, sizeof(getc));
        getc.crtc_id = drm_crtc_id;
        if (ioctl(drm_fd, DRM_IOCTL_MODE_GETCRTC, &getc) == 0) {
            bm_log("[BootMenu] DRM: GETCRTC fb_id=%u mode_valid=%u x=%u y=%u\n",
                   getc.fb_id, getc.mode_valid, getc.x, getc.y);
        }
        drm_front = 0;

        /* Set connector DPMS to ON (required for some displays) */
        drm_connector_id = conn_ids[ci];
        {
            struct drm_mode_obj_get_properties props;
            memset(&props, 0, sizeof(props));
            props.obj_id = conn_ids[ci];
            props.obj_type = DRM_MODE_OBJECT_CONNECTOR;
            /* First call to get count */
            ioctl(drm_fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props);
            if (props.count_props > 0) {
                uint32_t *prop_ids = calloc(props.count_props, sizeof(uint32_t));
                uint64_t *prop_vals = calloc(props.count_props, sizeof(uint64_t));
                if (prop_ids && prop_vals) {
                    props.props_ptr = (uint64_t)(unsigned long)prop_ids;
                    props.prop_values_ptr = (uint64_t)(unsigned long)prop_vals;
                    ioctl(drm_fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props);
                    for (int pi = 0; pi < (int)props.count_props; pi++) {
                        struct drm_mode_get_property pinfo;
                        memset(&pinfo, 0, sizeof(pinfo));
                        pinfo.prop_id = prop_ids[pi];
                        if (ioctl(drm_fd, DRM_IOCTL_MODE_GETPROPERTY, &pinfo) >= 0) {
                            if (strcmp(pinfo.name, "DPMS") == 0) {
                                struct drm_mode_obj_set_property setp;
                                memset(&setp, 0, sizeof(setp));
                                setp.obj_id = conn_ids[ci];
                                setp.obj_type = DRM_MODE_OBJECT_CONNECTOR;
                                setp.prop_id = prop_ids[pi];
                                setp.value = 0; /* DRM_MODE_DPMS_ON */
                                drm_dpms_prop = prop_ids[pi];
                                int ret = ioctl(drm_fd, DRM_IOCTL_MODE_OBJ_SETPROPERTY, &setp);
                                bm_log("[BootMenu] DRM: DPMS set ON: %s\n",
                                       ret < 0 ? strerror(errno) : "ok");
                                break;
                            }
                        }
                    }
                }
                free(prop_ids);
                free(prop_vals);
            }
        }

        bm_log("[BootMenu] DRM: display initialized %dx%d, pitch=%d\n",
               fb_width, fb_height, fb_line_length);
        found = 1;
        break;

    next_connector:
        /* Cleanup partial buffers from failed connector */
        for (int ci2 = 0; ci2 < DRM_BUFFERS; ci2++) {
            if (drm_bufs[ci2]) { munmap(drm_bufs[ci2], fb_size); drm_bufs[ci2] = NULL; }
            if (drm_fb_ids[ci2]) {
                uint32_t rm_id = drm_fb_ids[ci2];
                ioctl(drm_fd, DRM_IOCTL_MODE_RMFB, &rm_id);
                drm_fb_ids[ci2] = 0;
            }
            if (drm_bo_handles[ci2]) {
                struct drm_mode_destroy_dumb dest;
                memset(&dest, 0, sizeof(dest));
                dest.handle = drm_bo_handles[ci2];
                ioctl(drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dest);
                drm_bo_handles[ci2] = 0;
            }
        }
    }

    free(conn_ids);
    free(crtc_ids);
    free(enc_ids);

    if (!found) {
        bm_log("[BootMenu] DRM: No connected display found\n");
        close(drm_fd);
        drm_fd = -1;
        return -1;
    }

    /* Turn on backlight - try multiple paths */
    const char *bl_paths[] = {
        "/sys/class/backlight/panel0-backlight/brightness",
        "/sys/class/backlight/backlight/brightness",
        "/sys/class/leds/lcd-backlight/brightness",
        "/sys/class/backlight/panel0-backlight/actual_brightness",
        NULL
    };
    for (int bi = 0; bl_paths[bi]; bi++) {
        int bl_fd = open(bl_paths[bi], O_WRONLY);
        if (bl_fd >= 0) {
            write(bl_fd, "255", 3);
            close(bl_fd);
            bm_log("[BootMenu] DRM: backlight set via %s\n", bl_paths[bi]);
            break;
        }
    }

    display_is_drm = 1;
    return 0;
}

/* Flush DRM via page flip (double buffering) - required for msm DSI panels */
static void drm_flush(void) {
    if (!display_is_drm || drm_fd < 0) return;
    int back = 1 - drm_front;
    if (drm_fb_ids[back] == 0 || !drm_bufs[back]) return;
    if (canvas) memcpy(drm_bufs[back], canvas, fb_size);
    else msync(drm_bufs[back], fb_size, MS_SYNC);
    struct drm_mode_crtc_page_flip pf;
    memset(&pf, 0, sizeof(pf));
    pf.crtc_id = drm_crtc_id;
    pf.fb_id = drm_fb_ids[back];
    pf.flags = DRM_MODE_PAGE_FLIP_EVENT;
    int ret = ioctl(drm_fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf);
    if (ret < 0 && errno == EBUSY) {
        struct pollfd pfd0 = {drm_fd, POLLIN, 0};
        poll(&pfd0, 1, 100);
        char ev0[64];
        if (pfd0.revents & POLLIN) read(drm_fd, ev0, sizeof(ev0));
        ret = ioctl(drm_fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf);
    }
    static int flip_log = 0;
    if (ret < 0) {
        if (flip_log < 5) {
            bm_log("[BootMenu] DRM: PAGE_FLIP failed: %s (errno=%d)\n",
                   strerror(errno), errno);
            flip_log++;
        }
        /* Fallback: SETCRTC with back buffer */
        struct drm_mode_crtc set;
        memset(&set, 0, sizeof(set));
        set.crtc_id = drm_crtc_id;
        set.fb_id = drm_fb_ids[back];
        set.mode = drm_mode;
        set.mode_valid = 1;
        uint32_t cid = drm_connector_id;
        set.set_connectors_ptr = (uint64_t)(unsigned long)&cid;
        set.count_connectors = 1;
        int sr = ioctl(drm_fd, DRM_IOCTL_MODE_SETCRTC, &set);
        if (flip_log < 5) {
            bm_log("[BootMenu] DRM: fallback SETCRTC ret=%d %s\n",
                   sr, sr < 0 ? strerror(errno) : "ok");
            flip_log++;
        }
    } else {
        if (flip_log < 3) {
            bm_log("[BootMenu] DRM: PAGE_FLIP ok to fb %u\n", drm_fb_ids[back]);
            flip_log++;
        }
        /* Wait for flip-complete event */
        struct pollfd pfd = {drm_fd, POLLIN, 0};
        if (poll(&pfd, 1, 200) > 0 && (pfd.revents & POLLIN)) {
            char evbuf[64];
            read(drm_fd, evbuf, sizeof(evbuf));
        }
    }
    drm_front = back;
    if (!canvas) {
        fb_mem = drm_bufs[1 - drm_front];
        memset(fb_mem, 0, fb_size);
    }
}

/* Color palette (RGB) — legacy dark "classic" theme */
#define COLOR_BG_TOP      0x1a1a2e
#define COLOR_BG_BOT      0x16213e
#define COLOR_PANEL       0x0f3460
#define COLOR_PANEL_BORDER 0xe94560
#define COLOR_TEXT        0xeeeeee
#define COLOR_TEXT_DIM    0x9aa4b2
#define COLOR_HIGHLIGHT   0xe94560
#define COLOR_HIGHLIGHT_TEXT 0xffffff
#define COLOR_PROGRESS_BG 0x333333
#define COLOR_PROGRESS_FG 0x4CAF50
#define COLOR_TITLE       0xffd700
#define COLOR_STATUS_OK   0x4CAF50
#define COLOR_STATUS_ERR  0xf44336
#define COLOR_ACTION      0x2b6f8e

/* v1.0 default "glass" palette (light, iOS-like, matches the reference design) */
#define G_BG_TOP      0xdff4fb   /* pale cyan   */
#define G_BG_MID      0xf2f1fc   /* lavender white */
#define G_BG_BOT      0xeaf0fd
#define G_CARD        0xffffff
#define G_CARD_ALPHA  208
#define G_CARD_BORDER 0xdbe5f1
#define G_TEXT        0x1a2230
#define G_TEXT_DIM    0x77828f
#define G_ACCENT      0x2f8fe8
#define G_ACCENT_SOFT 0xd9e9fb
#define G_SHADOW      0xaebdd0
#define G_OK          0x34c759

/* Runtime theme colors (overridable via theme.conf) */
static unsigned int T_bg_top = G_BG_TOP, T_bg_bot = G_BG_BOT;
static unsigned int T_panel = G_CARD, T_border = G_CARD_BORDER;
static unsigned int T_text = G_TEXT, T_dim = G_TEXT_DIM;
static unsigned int T_hi = G_ACCENT, T_hi_text = 0xffffff;
static unsigned int T_title = G_TEXT, T_accent = G_ACCENT;
static unsigned int T_accent_soft = G_ACCENT_SOFT, T_shadow = G_SHADOW;
static int T_card_alpha = G_CARD_ALPHA;   /* glass card fill opacity 0..255 */
static int T_shadow_alpha = 42;
static int ui_style = STYLE_PIXEL;     /* default pixel list, classic = v0.x */

/* Desktop background image (RGB, scaled to screen); NULL = gradient */
static unsigned char *bg_buf = NULL;

/* Config settings */
static int    cfg_timeout = 7;          /* countdown seconds, 0 = disabled */
static char   cfg_default_name[MAX_NAME_LEN] = "";
static char   cfg_direct_name[MAX_NAME_LEN] = "";   /* ROM that boots natively */
static char   cfg_theme_path[MAX_PATH_LEN] = "";
static int    rom_count = 0;            /* number of ROM entries (before actions) */
static int    default_item_idx = -1;    /* resolved default ROM index */
/* v1.0: default flash targets + test mode */
static char   cfg_boot_dst[32]   = "recovery";  /* boot.img target; BootMenu itself lives in boot */
static char   cfg_dtbo_dst[32]   = "dtbo";
static char   cfg_reboot_to[32]  = "recovery";  /* recovery = boot the image just written */
static int    test_mode = 0;                    /* no config / trailing "test" */
static int    test_mode_reason = 0;             /* 1 = no config file, 2 = config requested */
#ifndef EXIT_ON_ADV
#define EXIT_ON_ADV 0           /* 0 = advanced panel, 1 = the card exits the menu */
#endif
static int    charger_boot = 0;                 /* booted into off-mode charging */
static int    cfg_force_charge = 0;              /* config: charge=1, for testing */
static int    cfg_debug = 0;                     /* config: debug=1 -> show touch HUD */
static int    cfg_charge_off = 15;               /* config: charge_off=sec, 0 = never */

/* Battery */
static int    battery_pct = -1;
static int    battery_charging = 0;
static int    battery_raw_charging = 0;   /* real hardware state, no forcing */
static int    battery_src = 0;
static int    charge_cable = 1;   /* a charger cable is attached (usb/online) */
static int    charge_page_charging = 1;   /* what the charge page should draw */

/* ============ Menu Entry ============ */
typedef struct {
    char name[MAX_NAME_LEN];
    char boot_img[MAX_PATH_LEN];
    char dtbo_img[MAX_PATH_LEN];
    char icon[MAX_PATH_LEN];      /* optional icon image for ROM entries */
    char boot_dst[32];            /* per-entry override: boot / recovery / dtbo */
    char dtbo_dst[32];
    char reboot_to[32];           /* recovery / system */
    int  type;   /* ITEM_ROM / ITEM_RECOVERY / ... */
    int  valid;
    unsigned char *icon_buf;      /* decoded RGB, lazily loaded */
    int  icon_w, icon_h;
} boot_entry_t;

static boot_entry_t *entries = NULL;   /* dynamic: unlimited number of systems */
static int entry_cap = 0;
static int entry_count = 0;
static int selected = 0;

/* Ensure entries[] has room for at least 'need' items (grows by doubling) */
static void ensure_entry_cap(int need) {
    if (need <= entry_cap) return;
    int nc = entry_cap ? entry_cap : 16;
    while (nc < need) nc *= 2;
    boot_entry_t *np = realloc(entries, (size_t)nc * sizeof(boot_entry_t));
    if (!np) return;
    entries = np;
    entry_cap = nc;
}

/* ============ Font (8x16 ASCII built-in) ============ */
/* Standard VGA 8x16 bitmap font for ASCII 0-127 */
static const unsigned char font8x16[128][16] = {
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x00
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x01
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x02
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x03
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x04
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x05
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x06
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x07
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x08 backspace
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x09 tab
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x0A LF
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x0B VT
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x0C FF
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x0D CR
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x0E
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x0F
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x10
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x11
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x12
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x13
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x14
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x15
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x16
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x17
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x18
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x19
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x1A
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x1B
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x1C
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x1D
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x1E
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // 0x1F
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // space
    {0x00,0x00,0x00,0x18,0x3C,0x3C,0x3C,0x18,0x18,0x18,0x00,0x18,0x18,0x00,0x00,0x00}, // !
    {0x00,0x00,0x66,0x66,0x66,0x24,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // "
    {0x00,0x00,0x00,0x6C,0x6C,0xFE,0x6C,0x6C,0x6C,0xFE,0x6C,0x6C,0x00,0x00,0x00,0x00}, // #
    {0x00,0x00,0x18,0x7E,0xC0,0xC0,0x7C,0x06,0x06,0x86,0xC6,0x7C,0x18,0x18,0x00,0x00}, // $
    {0x00,0x00,0x00,0x00,0xC2,0xC6,0x0C,0x18,0x30,0x60,0xC6,0x86,0x02,0x00,0x00,0x00}, // %
    {0x00,0x00,0x00,0x38,0x6C,0x6C,0x38,0x76,0xDC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00}, // &
    {0x00,0x30,0x30,0x30,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // '
    {0x00,0x00,0x00,0x0C,0x18,0x30,0x30,0x30,0x30,0x30,0x18,0x0C,0x00,0x00,0x00,0x00}, // (
    {0x00,0x00,0x00,0x30,0x18,0x0C,0x0C,0x0C,0x0C,0x0C,0x18,0x30,0x00,0x00,0x00,0x00}, // )
    {0x00,0x00,0x00,0x00,0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00,0x00,0x00,0x00,0x00}, // *
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00,0x00,0x00,0x00,0x00}, // +
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x18,0x30,0x00,0x00,0x00}, // ,
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFE,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // -
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x00,0x00}, // .
    {0x00,0x00,0x00,0x02,0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00,0x00,0x00,0x00,0x00}, // /
    {0x00,0x00,0x00,0x7C,0xC6,0xC6,0xCE,0xD6,0xE6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00}, // 0
    {0x00,0x00,0x00,0x18,0x38,0x78,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00,0x00,0x00}, // 1
    {0x00,0x00,0x00,0x7C,0xC6,0x06,0x0C,0x18,0x30,0x60,0xC0,0xFE,0x00,0x00,0x00,0x00}, // 2
    {0x00,0x00,0x00,0x7C,0xC6,0x06,0x06,0x3C,0x06,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00}, // 3
    {0x00,0x00,0x00,0x0C,0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x0C,0x1E,0x00,0x00,0x00,0x00}, // 4
    {0x00,0x00,0x00,0xFE,0xC0,0xC0,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00}, // 5
    {0x00,0x00,0x00,0x38,0x60,0xC0,0xC0,0xFC,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00}, // 6
    {0x00,0x00,0x00,0xFE,0xC6,0x06,0x06,0x0C,0x18,0x30,0x30,0x30,0x00,0x00,0x00,0x00}, // 7
    {0x00,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7C,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00}, // 8
    {0x00,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7E,0x06,0x06,0x0C,0x78,0x00,0x00,0x00,0x00}, // 9
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x00,0x00}, // :
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30,0x00,0x00,0x00,0x00}, // ;
    {0x00,0x00,0x00,0x06,0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x06,0x00,0x00,0x00,0x00}, // <
    {0x00,0x00,0x00,0x00,0x00,0x7E,0x00,0x00,0x7E,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // =
    {0x00,0x00,0x00,0x60,0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x60,0x00,0x00,0x00,0x00}, // >
    {0x00,0x00,0x00,0x7C,0xC6,0x06,0x0C,0x18,0x18,0x00,0x18,0x18,0x00,0x00,0x00,0x00}, // ?
    {0x00,0x00,0x00,0x7C,0xC6,0xC6,0xDE,0xDE,0xDE,0xDC,0xC0,0x7C,0x00,0x00,0x00,0x00}, // @
    {0x00,0x00,0x00,0x10,0x38,0x6C,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00}, // A
    {0x00,0x00,0x00,0xFC,0x66,0x66,0x66,0x7C,0x66,0x66,0x66,0xFC,0x00,0x00,0x00,0x00}, // B
    {0x00,0x00,0x00,0x3C,0x66,0xC2,0xC0,0xC0,0xC0,0xC2,0x66,0x3C,0x00,0x00,0x00,0x00}, // C
    {0x00,0x00,0x00,0xF8,0x6C,0x66,0x66,0x66,0x66,0x66,0x6C,0xF8,0x00,0x00,0x00,0x00}, // D
    {0x00,0x00,0x00,0xFE,0x62,0x60,0x68,0x78,0x68,0x60,0x62,0xFE,0x00,0x00,0x00,0x00}, // E
    {0x00,0x00,0x00,0xFE,0x62,0x60,0x68,0x78,0x68,0x60,0x60,0xF0,0x00,0x00,0x00,0x00}, // F
    {0x00,0x00,0x00,0x3C,0x66,0xC2,0xC0,0xDE,0xC6,0xC6,0x66,0x3A,0x00,0x00,0x00,0x00}, // G
    {0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00}, // H
    {0x00,0x00,0x00,0x3C,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00}, // I
    {0x00,0x00,0x00,0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00,0x00,0x00,0x00}, // J
    {0x00,0x00,0x00,0xE6,0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0xE6,0x00,0x00,0x00,0x00}, // K
    {0x00,0x00,0x00,0xF0,0x60,0x60,0x60,0x60,0x60,0x62,0x62,0xFE,0x00,0x00,0x00,0x00}, // L
    {0x00,0x00,0x00,0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00}, // M
    {0x00,0x00,0x00,0xC6,0xE6,0xF6,0xFE,0xDE,0xCE,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00}, // N
    {0x00,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00}, // O
    {0x00,0x00,0x00,0xFC,0x66,0x66,0x66,0x7C,0x60,0x60,0x60,0xF0,0x00,0x00,0x00,0x00}, // P
    {0x00,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x0C,0x0E,0x00,0x00,0x00}, // Q
    {0x00,0x00,0x00,0xFC,0x66,0x66,0x66,0x7C,0x78,0x6C,0x66,0xE6,0x00,0x00,0x00,0x00}, // R
    {0x00,0x00,0x00,0x7C,0xC6,0x60,0x30,0x7C,0x06,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00}, // S
    {0x00,0x00,0x00,0x7E,0x7E,0x5A,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00}, // T
    {0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00}, // U
    {0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x10,0x00,0x00,0x00,0x00}, // V
    {0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xD6,0xD6,0xFE,0xEE,0x6C,0x00,0x00,0x00,0x00}, // W
    {0x00,0x00,0x00,0xC6,0xC6,0x6C,0x7C,0x38,0x7C,0x6C,0xC6,0xC6,0x00,0x00,0x00,0x00}, // X
    {0x00,0x00,0x00,0x66,0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00}, // Y
    {0x00,0x00,0x00,0xFE,0xC6,0x86,0x0C,0x18,0x30,0x60,0xC2,0xFE,0x00,0x00,0x00,0x00}, // Z
    {0x00,0x00,0x00,0x3C,0x30,0x30,0x30,0x30,0x30,0x30,0x30,0x3C,0x00,0x00,0x00,0x00}, // [
    {0x00,0x00,0x00,0x00,0x80,0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00,0x00,0x00,0x00}, // backslash
    {0x00,0x00,0x00,0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00,0x00,0x00,0x00}, // ]
    {0x00,0x00,0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ^
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x00}, // _
    {0x00,0x00,0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // `
    {0x00,0x00,0x00,0x00,0x00,0x78,0x0C,0x7C,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00}, // a
    {0x00,0x00,0x00,0xE0,0x60,0x60,0x78,0x6C,0x66,0x66,0x66,0x7C,0x00,0x00,0x00,0x00}, // b
    {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0xC0,0xC0,0xC0,0xC6,0x7C,0x00,0x00,0x00,0x00}, // c
    {0x00,0x00,0x00,0x1C,0x0C,0x0C,0x3C,0x6C,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00}, // d
    {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0xC6,0xFE,0xC0,0xC6,0x7C,0x00,0x00,0x00,0x00}, // e
    {0x00,0x00,0x00,0x1C,0x36,0x30,0x78,0x30,0x30,0x30,0x30,0x78,0x00,0x00,0x00,0x00}, // f
    {0x00,0x00,0x00,0x00,0x00,0x76,0xCC,0xCC,0xCC,0x7C,0x0C,0xCC,0x78,0x00,0x00,0x00}, // g
    {0x00,0x00,0x00,0xE0,0x60,0x60,0x6C,0x76,0x66,0x66,0x66,0xE6,0x00,0x00,0x00,0x00}, // h
    {0x00,0x00,0x00,0x18,0x18,0x00,0x38,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00}, // i
    {0x00,0x00,0x00,0x06,0x06,0x00,0x0E,0x06,0x06,0x06,0x06,0x66,0x66,0x3C,0x00,0x00}, // j
    {0x00,0x00,0x00,0xE0,0x60,0x60,0x66,0x6C,0x78,0x78,0x6C,0xE6,0x00,0x00,0x00,0x00}, // k
    {0x00,0x00,0x00,0x38,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00}, // l
    {0x00,0x00,0x00,0x00,0x00,0xEC,0xFE,0xD6,0xD6,0xD6,0xD6,0xC6,0x00,0x00,0x00,0x00}, // m
    {0x00,0x00,0x00,0x00,0x00,0xDC,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00}, // n
    {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00}, // o
    {0x00,0x00,0x00,0x00,0x00,0xDC,0x66,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00,0x00,0x00}, // p
    {0x00,0x00,0x00,0x00,0x00,0x76,0xCC,0xCC,0xCC,0x7C,0x0C,0x0C,0x1E,0x00,0x00,0x00}, // q
    {0x00,0x00,0x00,0x00,0x00,0xDC,0x76,0x66,0x60,0x60,0x60,0xF0,0x00,0x00,0x00,0x00}, // r
    {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0x60,0x38,0x0C,0xC6,0x7C,0x00,0x00,0x00,0x00}, // s
    {0x00,0x00,0x00,0x10,0x30,0x30,0x7C,0x30,0x30,0x30,0x36,0x1C,0x00,0x00,0x00,0x00}, // t
    {0x00,0x00,0x00,0x00,0x00,0xCC,0xCC,0xCC,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00}, // u
    {0x00,0x00,0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x00,0x00,0x00,0x00}, // v
    {0x00,0x00,0x00,0x00,0x00,0xC6,0xC6,0xD6,0xD6,0xD6,0xFE,0x6C,0x00,0x00,0x00,0x00}, // w
    {0x00,0x00,0x00,0x00,0x00,0xC6,0x6C,0x38,0x38,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, // x
    {0x00,0x00,0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00}, // y
    {0x00,0x00,0x00,0x00,0x00,0xFE,0xCC,0x18,0x30,0x60,0xC6,0xFE,0x00,0x00,0x00,0x00}, // z
    {0x00,0x00,0x00,0x0E,0x18,0x18,0x18,0x70,0x18,0x18,0x18,0x0E,0x00,0x00,0x00,0x00}, // {
    {0x00,0x00,0x00,0x0C,0x0C,0x0C,0x00,0x00,0x00,0x0C,0x0C,0x0C,0x00,0x00,0x00,0x00}, // |
    {0x00,0x00,0x00,0x70,0x18,0x18,0x18,0x0E,0x18,0x18,0x18,0x70,0x00,0x00,0x00,0x00}, // }
    {0x00,0x00,0x00,0x00,0x00,0x00,0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ~
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // DEL
};

/* Extended font for Unicode (loaded from font.hex, Unifont format) */
typedef struct {
    unsigned int codepoint;
    unsigned char width;   /* 8 or 16 */
    unsigned char data[32]; /* 16 rows x up to 16 bits = 32 bytes max */
} glyph_t;

static glyph_t *ext_glyphs = NULL;
static int ext_glyph_count = 0;
static int ext_glyph_capacity = 0;

/* Built-in 16x16 glyphs (CJK labels render without external font):
   半杯苏打 引导电源模式重启关机量默认秒后启动充中 */
static const glyph_t builtin_glyphs[] = {
    {0x534A, 16, {0x01,0x80,0x11,0x88,0x09,0x98,0x0D,0x90,0x01,0x80,0x3F,0xFC,0x01,0x80,0x01,0x80,0x01,0x80,0x7F,0xFE,0x01,0x80,0x01,0x80,0x01,0x80,0x01,0x80,0x01,0x80,0x00,0x00}}, /* 半 */
    {0x676F, 16, {0x10,0x00,0x13,0xFE,0x10,0x20,0x7C,0x20,0x10,0x60,0x18,0x68,0x3C,0xE8,0x34,0xA4,0x35,0xA4,0x53,0x22,0x50,0x20,0x10,0x20,0x10,0x20,0x10,0x20,0x00,0x00,0x00,0x00}}, /* 杯 */
    {0x82CF, 16, {0x04,0x20,0x04,0x20,0x7F,0xFE,0x04,0x20,0x05,0x20,0x01,0x00,0x3F,0xF8,0x01,0x18,0x03,0x1C,0x22,0x1E,0x66,0x12,0x4C,0x12,0x18,0x10,0x70,0xF0,0x00,0x00,0x00,0x00}}, /* 苏 */
    {0x6253, 16, {0x10,0x00,0x11,0xFE,0x10,0x18,0x7C,0x18,0x10,0x18,0x10,0x18,0x10,0x18,0x1C,0x18,0x70,0x18,0x50,0x18,0x10,0x18,0x10,0x18,0x10,0x18,0x70,0x70,0x00,0x00}}, /* 打 */
    {0x5F15, 16, {0x00,0x0C,0x3F,0x0C,0x01,0x0C,0x01,0x0C,0x3F,0x0C,0x20,0x0C,0x20,0x0C,0x20,0x0C,0x3F,0x8C,0x01,0x8C,0x01,0x8C,0x01,0x0C,0x01,0x0C,0x1F,0x0C,0x00,0x00,0x00,0x00}}, /* 引 */
    {0x5BFC, 16, {0x3F,0xF8,0x30,0x08,0x3F,0xF8,0x3F,0xF8,0x30,0x04,0x3F,0xFC,0x0F,0xF8,0x00,0x10,0x7F,0xFE,0x00,0x10,0x0C,0x10,0x06,0x10,0x00,0x70,0x00,0x00,0x00,0x00}}, /* 导 */
    {0x7535, 16, {0x01,0x00,0x01,0x00,0x3F,0xF8,0x21,0x08,0x21,0x08,0x21,0x08,0x3F,0xF8,0x21,0x08,0x21,0x08,0x3F,0xF8,0x21,0x00,0x01,0x02,0x01,0x02,0x01,0xFE,0x00,0x00}}, /* 电 */
    {0x6E90, 16, {0x07,0xFE,0x27,0xFE,0x14,0x20,0x05,0xFC,0x45,0x04,0x65,0xFC,0x05,0xFC,0x05,0x04,0x05,0xFC,0x34,0x30,0x24,0xBC,0x2D,0xB6,0x6B,0x32,0x58,0xE0,0x00,0x00}}, /* 源 */
    {0x6A21, 16, {0x10,0xC8,0x13,0xFE,0x10,0xC8,0x7C,0xC8,0x11,0xFC,0x19,0x04,0x3D,0xFC,0x35,0x04,0x35,0xFC,0x50,0x20,0x53,0xFE,0x10,0x50,0x10,0xCC,0x13,0x86,0x00,0x00}}, /* 模 */
    {0x5F0F, 16, {0x00,0x48,0x00,0x4C,0x00,0x40,0x7F,0xFE,0x00,0x40,0x00,0x40,0x3F,0x60,0x3F,0x60,0x08,0x20,0x08,0x20,0x08,0x32,0x09,0x92,0x7F,0x1A,0x40,0x0C,0x00,0x00}}, /* 式 */
    {0x91CD, 16, {0x00,0x00,0x00,0x3C,0x3F,0xF0,0x01,0x80,0x7F,0xFE,0x01,0x80,0x3F,0xFC,0x21,0x84,0x3F,0xFC,0x21,0x84,0x3F,0xFC,0x01,0x80,0x7F,0xFC,0x01,0x80,0x7F,0xFE,0x00,0x00}}, /* 重 */
    {0x542F, 16, {0x01,0x80,0x00,0x80,0x1F,0xFC,0x10,0x04,0x10,0x04,0x1F,0xFC,0x1F,0xFC,0x10,0x00,0x17,0xFC,0x17,0xFC,0x34,0x04,0x34,0x04,0x67,0xFC,0x44,0x04,0x04,0x00,0x00,0x00}}, /* 启 */
    {0x5173, 16, {0x08,0x10,0x0C,0x30,0x04,0x20,0x3F,0xFC,0x01,0x00,0x01,0x00,0x01,0x00,0x7F,0xFE,0x01,0x80,0x01,0xC0,0x03,0x40,0x06,0x30,0x1C,0x1C,0x70,0x0E,0x00,0x00}}, /* 关 */
    {0x673A, 16, {0x18,0x00,0x18,0xF8,0x18,0x88,0x7E,0x88,0x18,0x88,0x18,0x88,0x3C,0x88,0x3F,0x88,0x39,0x88,0x59,0x88,0x59,0x08,0x1B,0x0A,0x1A,0x0A,0x1E,0x0E,0x00,0x00}}, /* 机 */
    {0x91CF, 16, {0x1F,0xF8,0x10,0x08,0x1F,0xF8,0x10,0x08,0x1F,0xF8,0x7F,0xFE,0x00,0x00,0x1F,0xF8,0x1F,0xF8,0x11,0x88,0x1F,0xF8,0x3F,0xFC,0x01,0x80,0x7F,0xFE,0x00,0x00}}, /* 量 */
    {0x9ED8, 16, {0x7F,0x10,0x7F,0x14,0x4B,0x12,0x5D,0x10,0x49,0x7E,0x7F,0x7E,0x08,0x18,0x7F,0x18,0x08,0x18,0x1F,0x38,0x70,0x2C,0x15,0x24,0x7E,0xE6,0x4A,0xC2,0x00,0x00}}, /* 默 */
    {0x8BA4, 16, {0x30,0x20,0x10,0x20,0x18,0x20,0x00,0x20,0x00,0x60,0x70,0x60,0x10,0x60,0x10,0x60,0x10,0x50,0x10,0x50,0x14,0xD8,0x15,0x88,0x1B,0x04,0x06,0x06,0x00,0x00,0x00,0x00}}, /* 认 */
    {0x79D2, 16, {0x04,0x20,0x78,0x20,0x50,0xAC,0x11,0xA4,0x7F,0xA6,0x11,0x22,0x1B,0x22,0x35,0x24,0x34,0x2C,0x70,0x28,0xD0,0x18,0x10,0x30,0x10,0xC0,0x17,0x80,0x00,0x00}}, /* 秒 */
    {0x540E, 16, {0x00,0x18,0x3F,0xF8,0x30,0x00,0x30,0x00,0x3F,0xFE,0x30,0x00,0x30,0x00,0x30,0x00,0x37,0xFC,0x34,0x0C,0x24,0x0C,0x24,0x0C,0x67,0xFC,0x44,0x0C,0x00,0x00,0x00,0x00}}, /* 后 */
    {0x52A8, 16, {0x00,0x20,0x7E,0x20,0x00,0x20,0x00,0xFE,0x00,0x22,0x7E,0x22,0x10,0x22,0x10,0x22,0x36,0x62,0x22,0x46,0x62,0x46,0x7D,0xC6,0x00,0x84,0x01,0x1C,0x00,0x00}}, /* 动 */
    {0x5145, 16, {0x01,0x00,0x01,0x80,0x7F,0xFE,0x02,0x00,0x06,0x30,0x0C,0x18,0x19,0xF8,0x3E,0x44,0x04,0x40,0x04,0x40,0x0C,0x40,0x08,0x42,0x30,0x42,0x60,0x7E,0x00,0x00,0x00,0x00}}, /* 充 */
    {0x4E2D, 16, {0x01,0x80,0x01,0x80,0x3F,0xFC,0x3F,0xFC,0x21,0x84,0x21,0x84,0x21,0x84,0x21,0x84,0x3F,0xFC,0x21,0x84,0x01,0x80,0x01,0x80,0x01,0x80,0x01,0x80,0x01,0x80,0x00,0x00}}, /* 中 */
};
#define BUILTIN_GLYPH_COUNT (int)(sizeof(builtin_glyphs)/sizeof(builtin_glyphs[0]))

/* ============ UTF-8 decoding ============ */
static int utf8_decode(const unsigned char **p, const unsigned char *end, unsigned int *codepoint) {
    const unsigned char *s = *p;
    if (s >= end) return -1;
    unsigned char c = *s;
    if (c < 0x80) {
        *codepoint = c;
        *p = s + 1;
        return 0;
    }
    if ((c & 0xE0) == 0xC0) {
        if (s + 1 >= end) return -1;
        *codepoint = ((c & 0x1F) << 6) | (s[1] & 0x3F);
        *p = s + 2;
        return 0;
    }
    if ((c & 0xF0) == 0xE0) {
        if (s + 2 >= end) return -1;
        *codepoint = ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *p = s + 3;
        return 0;
    }
    if ((c & 0xF8) == 0xF0) {
        if (s + 3 >= end) return -1;
        *codepoint = ((c & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *p = s + 4;
        return 0;
    }
    *codepoint = 0xFFFD;
    *p = s + 1;
    return 0;
}

/* Measure UTF-8 string width in pixels */
static int text_width(const char *str) {
    int w = 0;
    const unsigned char *p = (const unsigned char *)str;
    const unsigned char *end = p + strlen(str);
    while (p < end) {
        unsigned int cp;
        if (utf8_decode(&p, end, &cp) < 0) break;
        if (cp < 128) {
            w += 8;
        } else {
            /* Search extended font */
            int found = 0;
            for (int i = 0; i < ext_glyph_count; i++) {
                if (ext_glyphs[i].codepoint == cp) {
                    w += ext_glyphs[i].width;
                    found = 1;
                    break;
                }
            }
            if (!found) w += 16; /* fallback width for unknown CJK */
        }
    }
    return w;
}

/* ============ Load Unifont hex font ============ */
static void load_ext_font(const char *path) {
    ext_glyph_capacity = 8192;
    ext_glyphs = malloc(sizeof(glyph_t) * ext_glyph_capacity);
    if (!ext_glyphs) return;
    ext_glyph_count = 0;
    /* Always seed built-in glyphs first */
    for (int b = 0; b < BUILTIN_GLYPH_COUNT; b++) {
        ext_glyphs[ext_glyph_count++] = builtin_glyphs[b];
    }
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        unsigned int cp = (unsigned int)strtoul(line, NULL, 16);
        char *hex = colon + 1;
        /* Remove trailing whitespace/newline */
        int hexlen = strlen(hex);
        while (hexlen > 0 && (hex[hexlen-1] == '\n' || hex[hexlen-1] == '\r' || hex[hexlen-1] == ' '))
            hex[--hexlen] = '\0';
        if (hexlen == 32) {
            /* 8x16 glyph: 32 hex chars = 16 bytes */
            if (ext_glyph_count >= ext_glyph_capacity) break;
            ext_glyphs[ext_glyph_count].codepoint = cp;
            ext_glyphs[ext_glyph_count].width = 8;
            for (int i = 0; i < 16; i++) {
                char byte_str[3] = {hex[i*2], hex[i*2+1], '\0'};
                ext_glyphs[ext_glyph_count].data[i] = (unsigned char)strtoul(byte_str, NULL, 16);
            }
            ext_glyph_count++;
        } else if (hexlen == 64) {
            /* 16x16 glyph: 64 hex chars = 32 bytes */
            if (ext_glyph_count >= ext_glyph_capacity) break;
            ext_glyphs[ext_glyph_count].codepoint = cp;
            ext_glyphs[ext_glyph_count].width = 16;
            for (int i = 0; i < 32; i++) {
                char byte_str[3] = {hex[i*2], hex[i*2+1], '\0'};
                ext_glyphs[ext_glyph_count].data[i] = (unsigned char)strtoul(byte_str, NULL, 16);
            }
            ext_glyph_count++;
        }
    }
    fclose(f);
}

/* ============ Framebuffer functions ============ */
static int fb_init(void) {
    display_is_drm = 0;
    /* Retry opening framebuffer - display driver may need time to initialize */
    for (int retry = 0; retry < 10; retry++) {
        fb_fd = open("/dev/graphics/fb0", O_RDWR);
        if (fb_fd < 0) fb_fd = open("/dev/fb0", O_RDWR);
        if (fb_fd < 0) {
            char path[64];
            for (int i = 0; i < 5; i++) {
                snprintf(path, sizeof(path), "/dev/fb%d", i);
                fb_fd = open(path, O_RDWR);
                if (fb_fd >= 0) break;
                snprintf(path, sizeof(path), "/dev/graphics/fb%d", i);
                fb_fd = open(path, O_RDWR);
                if (fb_fd >= 0) break;
            }
        }
        if (fb_fd >= 0) break;
        usleep(100000); /* 100ms */
    }
    if (fb_fd >= 0) {
        if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &fb_vinfo) < 0) {
            bm_log("[BootMenu] fbdev: FBIOGET_VSCREENINFO failed, trying DRM\n");
            close(fb_fd);
            fb_fd = -1;
        } else {
            if (ioctl(fb_fd, FBIOGET_FSCREENINFO, &fb_finfo) < 0) {
                bm_log("[BootMenu] fbdev: FBIOGET_FSCREENINFO failed, trying DRM\n");
                close(fb_fd);
                fb_fd = -1;
            } else {
                fb_width = fb_vinfo.xres;
                fb_height = fb_vinfo.yres;
                fb_bpp = fb_vinfo.bits_per_pixel;
                fb_line_length = fb_finfo.line_length;
                fb_size = fb_finfo.smem_len;
                if (fb_size <= 0) fb_size = fb_line_length * fb_height;
                bm_log("[BootMenu] fbdev: %dx%d %dbpp, line=%d, size=%d\n",
                       fb_width, fb_height, fb_bpp, fb_line_length, fb_size);
                fb_mem = mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
                if (fb_mem == MAP_FAILED) {
                    bm_log("[BootMenu] fbdev: mmap failed: %s, trying DRM\n", strerror(errno));
                    close(fb_fd);
                    fb_fd = -1;
                } else {
                    /* Turn on backlight */
                    int bl_fd = open("/sys/class/backlight/panel0-backlight/brightness", O_WRONLY);
                    if (bl_fd >= 0) { write(bl_fd, "255", 3); close(bl_fd); }
                    return 0;
                }
            }
        }
    }
    /* Fallback to DRM */
    bm_log("[BootMenu] fbdev not available, trying DRM...\n");
    return drm_init();
}

static void fb_close(void) {
    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_size);
    if (fb_fd >= 0) close(fb_fd);
    if (drm_fd >= 0) close(drm_fd);
}

static inline void put_pixel(int x, int y, unsigned int color) {
    if (x < 0 || x >= fb_width || y < 0 || y >= fb_height) return;
    unsigned char *p = fb_mem + y * fb_line_length + x * (fb_bpp / 8);
    unsigned char r = (color >> 16) & 0xFF;
    unsigned char g = (color >> 8) & 0xFF;
    unsigned char b = color & 0xFF;
    if (fb_bpp == 32) {
        if (display_is_drm) {
            /* DRM_FORMAT_XBGR8888: little-endian memory = R,G,B,X */
            p[0] = r; p[1] = g; p[2] = b; p[3] = 0xFF;
        } else {
            /* fbdev typical BGRA */
            p[0] = b; p[1] = g; p[2] = r; p[3] = 0xFF;
        }
    } else if (fb_bpp == 24) {
        p[0] = b; p[1] = g; p[2] = r;
    } else if (fb_bpp == 16) {
        /* RGB565 */
        unsigned short c = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        p[0] = c & 0xFF;
        p[1] = (c >> 8) & 0xFF;
    }
}

static void fill_rect(int x, int y, int w, int h, unsigned int color) {
    for (int j = y; j < y + h; j++) {
        for (int i = x; i < x + w; i++) {
            put_pixel(i, j, color);
        }
    }
}

static void draw_hline(int x, int y, int w, unsigned int color) {
    for (int i = x; i < x + w; i++) put_pixel(i, y, color);
}

static void draw_vline(int x, int y, int h, unsigned int color) {
    for (int j = y; j < y + h; j++) put_pixel(x, j, color);
}

static void draw_rect(int x, int y, int w, int h, unsigned int color) {
    draw_hline(x, y, w, color);
    draw_hline(x, y + h - 1, w, color);
    draw_vline(x, y, h, color);
    draw_vline(x + w - 1, y, h, color);
}

static void draw_gradient_bg(void) {
    if (bg_buf) {
        /* Blit pre-scaled RGB background; draw_background() adds the scrim */
        for (int y = 0; y < fb_height; y++) {
            const unsigned char *src = bg_buf + (size_t)y * fb_width * 3;
            for (int x = 0; x < fb_width; x++) {
                unsigned int color = ((unsigned int)src[x*3] << 16) |
                                     ((unsigned int)src[x*3+1] << 8) |
                                     (unsigned int)src[x*3+2];
                put_pixel(x, y, color);
            }
        }
        return;
    }
    for (int y = 0; y < fb_height; y++) {
        int t = y * 255 / fb_height;
        unsigned char r = ((T_bg_top >> 16) & 0xFF) * (255 - t) / 255 + ((T_bg_bot >> 16) & 0xFF) * t / 255;
        unsigned char g = ((T_bg_top >> 8) & 0xFF) * (255 - t) / 255 + ((T_bg_bot >> 8) & 0xFF) * t / 255;
        unsigned char b = (T_bg_top & 0xFF) * (255 - t) / 255 + (T_bg_bot & 0xFF) * t / 255;
        unsigned int color = (r << 16) | (g << 8) | b;
        for (int x = 0; x < fb_width; x++) {
            put_pixel(x, y, color);
        }
    }
}



/* Blend a solid color over existing pixels (alpha 0..255). Used over a photo bg. */
static void fill_rect_alpha(int x, int y, int w, int h, unsigned int color, int alpha) {
    if (alpha >= 255) { fill_rect(x, y, w, h, color); return; }
    if (alpha <= 0) return;
    unsigned char cr = (color >> 16) & 0xFF, cg = (color >> 8) & 0xFF, cb = color & 0xFF;
    for (int j = y; j < y + h; j++) {
        for (int i = x; i < x + w; i++) {
            if (i < 0 || i >= fb_width || j < 0 || j >= fb_height) continue;
            unsigned char *p = fb_mem + j * fb_line_length + i * (fb_bpp / 8);
            unsigned char r, g, b;
            if (fb_bpp == 32 && display_is_drm) { r = p[0]; g = p[1]; b = p[2]; }
            else { b = p[0]; g = p[1]; r = p[2]; }
            r = (cr * alpha + r * (255 - alpha)) / 255;
            g = (cg * alpha + g * (255 - alpha)) / 255;
            b = (cb * alpha + b * (255 - alpha)) / 255;
            if (fb_bpp == 32 && display_is_drm) { p[0]=r; p[1]=g; p[2]=b; p[3]=0xFF; }
            else { p[0]=b; p[1]=g; p[2]=r; if (fb_bpp==32) p[3]=0xFF; }
        }
    }
}

/* ============ v1.0 UI primitives (glass style) ============ */

/* Blend one pixel (used by rounded shapes / text / icons) */
static inline void blend_px(int x, int y, unsigned int color, int alpha) {
    if (alpha <= 0) return;
    if (x < 0 || x >= fb_width || y < 0 || y >= fb_height) return;
    if (alpha >= 255) { put_pixel(x, y, color); return; }
    unsigned char cr = (color >> 16) & 0xFF, cg = (color >> 8) & 0xFF, cb = color & 0xFF;
    unsigned char *p = fb_mem + y * fb_line_length + x * (fb_bpp / 8);
    unsigned char r, g, b;
    if (fb_bpp == 32 && display_is_drm) { r = p[0]; g = p[1]; b = p[2]; }
    else { b = p[0]; g = p[1]; r = p[2]; }
    r = (cr * alpha + r * (255 - alpha)) / 255;
    g = (cg * alpha + g * (255 - alpha)) / 255;
    b = (cb * alpha + b * (255 - alpha)) / 255;
    if (fb_bpp == 32 && display_is_drm) { p[0]=r; p[1]=g; p[2]=b; p[3]=0xFF; }
    else { p[0]=b; p[1]=g; p[2]=r; if (fb_bpp==32) p[3]=0xFF; }
}

/* Horizontal inset of a rounded rect at local row y (h rows, radius r) */
static double rr_inset(int y, int h, int r) {
    if (r <= 0) return 0.0;
    double dy;
    if (y < r) dy = (double)r - y - 0.5;
    else if (y >= h - r) dy = (double)y - (h - r) + 0.5;
    else return 0.0;
    if (dy >= (double)r) return (double)r;
    return (double)r - sqrt((double)r * r - dy * dy);
}

/* Filled rounded rectangle with alpha */
static void rrect(int x, int y, int w, int h, int r, unsigned int color, int alpha) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int j = 0; j < h; j++) {
        int in = (int)(rr_inset(j, h, r) + 0.999);
        int xx = x + in, ww = w - in * 2;
        if (ww <= 0) continue;
        fill_rect_alpha(xx, y + j, ww, 1, color, alpha);
        /* soften the two edge pixels of the curve */
        if (in > 0) {
            int half = (int)((rr_inset(j, h, r) - (double)(in - 1)) * 255.0);
            if (half > 0) {
                blend_px(xx - 1, y + j, color, alpha * half / 255);
                blend_px(xx + ww, y + j, color, alpha * half / 255);
            }
        }
    }
}

/* Rounded rectangle outline */
static void rrect_stroke(int x, int y, int w, int h, int r, unsigned int color, int thick, int alpha) {
    if (thick <= 0) return;
    if (thick > h / 2) thick = h / 2;
    for (int k = 0; k < thick; k++) {
        int ww = w - k * 2, hh = h - k * 2;
        int rr2 = r - k; if (rr2 < 0) rr2 = 0;
        if (ww <= 0 || hh <= 0) break;
        for (int j = 0; j < hh; j++) {
            int in = (int)(rr_inset(j, hh, rr2) + 0.999);
            int xx = x + k + in;
            int span = ww - in * 2;
            if (span <= 0) continue;
            /* only the top/bottom row of the band, or the left/right 1px columns */
            if (j == 0 || j == hh - 1) {
                fill_rect_alpha(xx, y + k + j, span, 1, color, alpha);
            } else {
                blend_px(xx, y + k + j, color, alpha);
                blend_px(xx + span - 1, y + k + j, color, alpha);
            }
        }
    }
}

/* Frosted glass card (cheap): solid sheet + faint background tint blocks. */



/* Soft drop shadow: one offset rounded rect with low alpha (ARM friendly) */
static void rrect_shadow(int x, int y, int w, int h, int r, int spread, int alpha) {
    rrect(x - spread / 2, y + spread, w + spread, h + spread, r + spread / 2, T_shadow, alpha);
}

/* Soft radial glow (for the charge screen / boot animation) */
static void glow_circle(int cx, int cy, int radius, unsigned int color, int max_alpha) {
    for (int y = -radius; y <= radius; y++) {
        int yy = cy + y;
        if (yy < 0 || yy >= fb_height) continue;
        for (int x = -radius; x <= radius; x++) {
            int xx = cx + x;
            if (xx < 0 || xx >= fb_width) continue;
            double d = sqrt((double)x * x + (double)y * y) / (double)radius;
            if (d >= 1.0) continue;
            double a = 1.0 - d;
            int al = (int)(a * a * max_alpha);
            if (al > 0) blend_px(xx, yy, color, al);
        }
    }
}

static void fill_circle(int cx, int cy, int r, unsigned int color, int alpha) {
    for (int y = -r; y <= r; y++) {
        double dy = (double)y;
        int half = (int)sqrt((double)r * r - dy * dy);
        fill_rect_alpha(cx - half, cy + y, half * 2 + 1, 1, color, alpha);
    }
}

static void fill_ellipse(int cx, int cy, int rx, int ry, unsigned int color, int alpha) {
    for (int y = -ry; y <= ry; y++) {
        double k = (double)y / (double)ry;
        int half = (int)((double)rx * sqrt(1.0 - k * k));
        if (half < 0) continue;
        fill_rect_alpha(cx - half, cy + y, half * 2 + 1, 1, color, alpha);
    }
}

static void thick_line(int x0, int y0, int x1, int y1, int thick, unsigned int color, int alpha) {
    int dx = abs(x1 - x0), dy = abs(y1 - y0);
    int steps = dx > dy ? dx : dy;
    if (steps <= 0) { fill_circle(x0, y0, thick / 2, color, alpha); return; }
    for (int i = 0; i <= steps; i++) {
        int x = x0 + (x1 - x0) * i / steps;
        int y = y0 + (y1 - y0) * i / steps;
        fill_circle(x, y, thick / 2, color, alpha);
    }
}

/* Arc sweep (used by the boot animation ring / spinner) */
static void draw_arc(int cx, int cy, int r, int thick, int a0, int a1, unsigned int color, int alpha) {
    if (a1 < a0) { int t = a0; a0 = a1; a1 = t; }
    if (r <= 0) return;
    int steps = (a1 - a0) * 2 + 8;
    for (int i = 0; i <= steps; i++) {
        double deg = a0 + (double)(a1 - a0) * i / steps;
        double rad = deg * 3.14159265358979 / 180.0;
        int x = cx + (int)(cos(rad) * r);
        int y = cy + (int)(sin(rad) * r);
        fill_circle(x, y, thick, color, alpha);
    }
}

/* ============ v1.0 text: two antialiased faces (Noto Sans CJK SC Medium) ============ */

static const ui_glyph_t *ui_find_glyph(unsigned int cp) {
    for (int i = 0; i < UI_FONT_GLYPH_COUNT; i++)
        if (ui_font_index[i].cp == cp) return &ui_font_index[i];
    return NULL;
}

static const ui_glyph_t *ui_find_glyph_big(unsigned int cp) {
    for (int i = 0; i < UI_FONT_BIG_GLYPH_COUNT; i++)
        if (ui_font_big_index[i].cp == cp) return &ui_font_big_index[i];
    return NULL;
}

/* px is the wanted ink height of a CJK glyph; the advance comes from the real
 * font metrics so there is no artificial letter spacing. */
static int ui_char_w(unsigned int cp, int px) {
    const ui_glyph_t *g = ui_find_glyph(cp);
    int adv = g ? g->adv : 40;
    return adv * px / UI_FONT_INK_PX;
}

static int ui_text_w(const char *str, int px) {
    const unsigned char *p = (const unsigned char *)str;
    const unsigned char *end = p + strlen(str);
    int w = 0;
    while (p < end) {
        unsigned int cp;
        if (utf8_decode(&p, end, &cp) < 0) break;
        w += ui_char_w(cp, px);
    }
    return w;
}

/* Draw one unknown codepoint using the legacy 16px bitmap, scaled up */
static void ui_draw_fallback(int x, int y, unsigned int cp, unsigned int color, int px) {
    const unsigned char *bits = NULL;
    int gw = 16, gh = 16;
    if (cp < 128) { bits = font8x16[cp]; gw = 8; }
    else {
        for (int i = 0; i < ext_glyph_count; i++)
            if (ext_glyphs[i].codepoint == cp) { bits = ext_glyphs[i].data; gw = ext_glyphs[i].width; break; }
        if (!bits) { rrect_stroke(x, y + 2, px - 4, px - 4, 4, color, 1, 120); return; }
    }
    int cell = px > 16 ? px : 16;
    for (int row = 0; row < 16; row++) {
        int y0 = y + row * cell / 16, y1 = y + (row + 1) * cell / 16;
        if (y1 <= y0) y1 = y0 + 1;
        for (int col = 0; col < gw; col++) {
            int on;
            if (gw == 8) on = bits[row] & (0x80 >> col);
            else on = ((unsigned short)(bits[row*2] << 8 | bits[row*2+1])) & (0x8000 >> col);
            if (!on) continue;
            int x0 = x + col * cell / gw, x1 = x + (col + 1) * cell / gw;
            if (x1 <= x0) x1 = x0 + 1;
            fill_rect_alpha(x0, y0, x1 - x0, y1 - y0, color, 255);
        }
    }
}

/* Scale one glyph from a face into the framebuffer. y is the ink top. */
static void ui_blit_face(const unsigned char *blob, const ui_glyph_t *g,
                         int x, int y, int px, int cell, int ink_px, int ink_top,
                         unsigned int color) {
    int box = px * cell / ink_px;          /* em box in device pixels */
    if (box < 1) box = 1;
    int tw = (g->w * box + cell - 1) / cell;
    int th = (g->h * box + cell - 1) / cell;
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    int ox = x + (g->xoff * box) / cell;
    int oy = y + ((g->yoff - ink_top) * box) / cell;
    int rowb = (g->w + 1) / 2;
    for (int sy = 0; sy < g->h; sy++) {
        int y0 = oy + sy * th / g->h;
        int y1 = oy + (sy + 1) * th / g->h;
        if (y1 <= y0) y1 = y0 + 1;
        /* merge equal-alpha runs into one rect: far fewer blend calls */
        int rs = 0, re = 0, ra = 0;
        for (int sx = 0; sx < g->w; sx++) {
            unsigned char byte = blob[g->off + sy * rowb + sx / 2];
            int a = (sx & 1) ? (byte & 0x0F) * 17 : (byte >> 4) * 17;
            int x0 = ox + sx * tw / g->w;
            int x1 = ox + (sx + 1) * tw / g->w;
            if (x1 <= x0) x1 = x0 + 1;
            if (a == ra && rs != 0) { re = x1; }
            else {
                if (ra > 0 && re > rs) fill_rect_alpha(rs, y0, re - rs, y1 - y0, color, ra);
                rs = x0; re = x1; ra = a;
            }
        }
        if (ra > 0 && re > rs) fill_rect_alpha(rs, y0, re - rs, y1 - y0, color, ra);
    }
}

/* Draw UTF-8 text with the main face */
static void ui_text(int x, int y, const char *str, unsigned int color, int px) {
    if (px < 6) px = 6;
    const unsigned char *p = (const unsigned char *)str;
    const unsigned char *end = p + strlen(str);
    int cx = x;
    while (p < end) {
        unsigned int cp;
        if (utf8_decode(&p, end, &cp) < 0) break;
        const ui_glyph_t *g = ui_find_glyph(cp);
        if (!g) {
            ui_draw_fallback(cx, y, cp, color, px);
            cx += 14 * px / UI_FONT_INK_PX;
            continue;
        }
        ui_blit_face(ui_font_blob, g, cx, y, px,
                     UI_FONT_H_PX, UI_FONT_INK_PX, UI_FONT_INK_TOP, color);
        cx += g->adv * px / UI_FONT_INK_PX;
    }
}

/* Draw UTF-8 text with the big face (falls back to the main face) */
static void ui_text_big(int x, int y, const char *str, unsigned int color, int px) {
    if (px < 6) px = 6;
    const unsigned char *p = (const unsigned char *)str;
    const unsigned char *end = p + strlen(str);
    int cx = x;
    while (p < end) {
        unsigned int cp;
        if (utf8_decode(&p, end, &cp) < 0) break;
        const ui_glyph_t *g = ui_find_glyph_big(cp);
        if (g) {
            ui_blit_face(ui_font_big_blob, g, cx, y, px,
                         UI_FONT_BIG_H_PX, UI_FONT_BIG_INK_PX, UI_FONT_BIG_INK_TOP, color);
            cx += g->adv * px / UI_FONT_BIG_INK_PX;
        } else {
            const ui_glyph_t *m = ui_find_glyph(cp);
            if (m) {
                ui_blit_face(ui_font_blob, m, cx, y, px,
                             UI_FONT_H_PX, UI_FONT_INK_PX, UI_FONT_INK_TOP, color);
                cx += m->adv * px / UI_FONT_INK_PX;
            } else {
                ui_draw_fallback(cx, y, cp, color, px);
                cx += 14 * px / UI_FONT_INK_PX;
            }
        }
    }
}

static int ui_text_big_w(const char *str, int px) {
    const unsigned char *p = (const unsigned char *)str;
    const unsigned char *end = p + strlen(str);
    int w = 0;
    while (p < end) {
        unsigned int cp;
        if (utf8_decode(&p, end, &cp) < 0) break;
        const ui_glyph_t *g = ui_find_glyph_big(cp);
        if (g) w += g->adv * px / UI_FONT_BIG_INK_PX;
        else w += ui_char_w(cp, px);
    }
    return w;
}

static void ui_text_centered(int cx, int y, const char *str, unsigned int color, int px) {
    ui_text(cx - ui_text_w(str, px) / 2, y, str, color, px);
}

static void ui_text_big_centered(int cx, int y, const char *str, unsigned int color, int px) {
    ui_text_big(cx - ui_text_big_w(str, px) / 2, y, str, color, px);
}

/* Truncation: drop trailing characters until the line fits maxw */
static void ui_text_fit(int x, int y, const char *str, unsigned int color, int px, int maxw) {
    char buf[160];
    strncpy(buf, str, sizeof(buf) - 1); buf[sizeof(buf) - 1] = '\0';
    int len = (int)strlen(buf);
    while (len > 0 && ui_text_w(buf, px) > maxw) {
        len--;
        while (len > 0 && (buf[len] & 0xC0) == 0x80) len--;
        buf[len] = '\0';
    }
    ui_text(x, y, buf, color, px);
}

/* Letter-spaced caption ("TRIPLE BOOT" style) */
static void ui_text_spaced(int cx, int y, const char *str, unsigned int color, int px, int extra) {
    const unsigned char *p = (const unsigned char *)str;
    const unsigned char *end = p + strlen(str);
    int total = 0, n = 0;
    while (p < end) { unsigned int cp; if (utf8_decode(&p, end, &cp) < 0) break; total += ui_char_w(cp, px); n++; }
    p = (const unsigned char *)str;
    int x = cx - (total + extra * (n - 1)) / 2;
    while (p < end) {
        unsigned int cp;
        if (utf8_decode(&p, end, &cp) < 0) break;
        const ui_glyph_t *g = ui_find_glyph(cp);
        if (g) {
            ui_blit_face(ui_font_blob, g, x, y, px,
                         UI_FONT_H_PX, UI_FONT_INK_PX, UI_FONT_INK_TOP, color);
            x += g->adv * px / UI_FONT_INK_PX;
        } else {
            ui_draw_fallback(x, y, cp, color, px);
            x += 14 * px / UI_FONT_INK_PX;
        }
        x += extra;
    }
}

/* v1.0 glass wallpaper: pale cyan -> white -> lavender, with two soft glows.
 * Rendered once into a cache because it is a per-pixel gradient. */
static unsigned char *glass_bg = NULL;

static unsigned char lerp_u8(unsigned char a, unsigned char b, double t) {
    if (t < 0) t = 0; if (t > 1) t = 1;
    return (unsigned char)(a + (b - a) * t);
}



static void ensure_glass_bg(void) {
    if (glass_bg || fb_width <= 0 || fb_height <= 0) return;
    glass_bg = malloc((size_t)fb_width * fb_height * 3);
    if (!glass_bg) return;
    const double cx1 = 0.12, cy1 = 0.06, r1 = 0.62;   /* cyan glow, top-left  */
    const double cx2 = 0.92, cy2 = 0.78, r2 = 0.78;   /* lavender glow, bottom-right */
    for (int y = 0; y < fb_height; y++) {
        double ny = (double)y / fb_height;
        for (int x = 0; x < fb_width; x++) {
            double nx = (double)x / fb_width;
            double t = nx * 0.35 + ny * 0.75;
            unsigned char br = lerp_u8(0xf7, 0xee, t);
            unsigned char bg = lerp_u8(0xf8, 0xea, t);
            unsigned char bb = lerp_u8(0xfd, 0xfb, t);
            double d1 = ((nx - cx1) * (nx - cx1) + (ny - cy1) * (ny - cy1)) / (r1 * r1);
            double w1 = d1 < 1.0 ? (1.0 - d1) : 0.0;
            w1 = w1 * w1 * 0.55;
            br = (unsigned char)(br * (1.0 - w1) + 0xc9 * w1);
            bg = (unsigned char)(bg * (1.0 - w1) + 0xef * w1);
            bb = (unsigned char)(bb * (1.0 - w1) + 0xfa * w1);
            double d2 = ((nx - cx2) * (nx - cx2) + (ny - cy2) * (ny - cy2)) / (r2 * r2);
            double w2 = d2 < 1.0 ? (1.0 - d2) : 0.0;
            w2 = w2 * w2 * 0.42;
            br = (unsigned char)(br * (1.0 - w2) + 0xe4 * w2);
            bg = (unsigned char)(bg * (1.0 - w2) + 0xdc * w2);
            bb = (unsigned char)(bb * (1.0 - w2) + 0xfa * w2);
            unsigned char *dp = &glass_bg[((size_t)y * fb_width + x) * 3];
            dp[0] = br; dp[1] = bg; dp[2] = bb;
        }
    }
}
static void draw_glass_bg(void) {
    ensure_glass_bg();
    if (!glass_bg) { fill_rect(0, 0, fb_width, fb_height, 0xf0f2fb); return; }
    if (fb_bpp == 32) {
        int swap = !display_is_drm;
        for (int y = 0; y < fb_height; y++) {
            const unsigned char *src = glass_bg + (size_t)y * fb_width * 3;
            unsigned char *dst = fb_mem + (size_t)y * fb_line_length;
            if (swap) {
                for (int x = 0; x < fb_width; x++) {
                    dst[x*4] = src[x*3+2]; dst[x*4+1] = src[x*3+1];
                    dst[x*4+2] = src[x*3]; dst[x*4+3] = 0xFF;
                }
            } else {
                for (int x = 0; x < fb_width; x++) {
                    dst[x*4] = src[x*3]; dst[x*4+1] = src[x*3+1];
                    dst[x*4+2] = src[x*3+2]; dst[x*4+3] = 0xFF;
                }
            }
        }
    } else {
        for (int y = 0; y < fb_height; y++) {
            const unsigned char *src = glass_bg + (size_t)y * fb_width * 3;
            for (int x = 0; x < fb_width; x++)
                put_pixel(x, y, ((unsigned int)src[x*3] << 16) |
                               ((unsigned int)src[x*3+1] << 8) |
                               (unsigned int)src[x*3+2]);
        }
    }
}

/* Frosted glass card (cheap): solid sheet + faint background tint blocks. */
static void rrect_blur(int x, int y, int w, int h, int r, int white_a) {
    rrect(x, y, w, h, r, 0xffffff, white_a);
    if (!glass_bg || w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    /* horizontal tint bands: the background is a vertical gradient, so a
       per-row colour (sampled at the card centre) reads as real glass and
       never shows block edges */
    const int B = 8;
    int tint = 22;
    int cx = x + w / 2;
    for (int j = 0; j < h; j += B) {
        int bh = B; if (j + bh > h) bh = h - j;
        /* use the widest inset of the whole band so nothing spills past the
           rounded corner (this was the square bump seen on the right edge) */
        int in = (int)(rr_inset(j + bh - 1, h, r) + 0.999);
        int ww = w - 2 * in;
        if (ww <= 0) continue;
        int cy = y + j + bh / 2;
        if (cy < 0 || cy >= fb_height) continue;
        if (cx < 0 || cx >= fb_width) continue;
        const unsigned char *q = &glass_bg[((size_t)cy * fb_width + cx) * 3];
        fill_rect_alpha(x + in, y + j, ww, bh,
                        ((unsigned int)q[0] << 16) | ((unsigned int)q[1] << 8) | q[2], tint);
    }
    rrect_stroke(x, y, w, h, r, 0xffffff, 1, 130);
}





/* Frosted glass card: cheap approximation -- solid white sheet plus a very
   light tint sampled from the background, so the gradient shows through the
   card like real frosted glass without per-pixel blur cost. */




/* Frosted glass rounded rect.  The whole background is blurred once into a
   coarse grid (glass_blur), cards then just read that grid: cheap per frame. */
static unsigned char *glass_blur = NULL;
static int blur_w = 0, blur_h = 0;
#define BLUR_ST 8

static void ensure_glass_blur(void) {
    if (glass_blur || !glass_bg) return;
    blur_w = fb_width / BLUR_ST; blur_h = fb_height / BLUR_ST;
    if (blur_w < 2 || blur_h < 2) return;
    glass_blur = malloc((size_t)blur_w * blur_h * 3);
    if (!glass_blur) return;
    for (int gy = 0; gy < blur_h; gy++) {
        for (int gx = 0; gx < blur_w; gx++) {
            int s0x = gx * BLUR_ST, s0y = gy * BLUR_ST;
            int sr = 0, sg = 0, sb = 0;
            for (int j = 0; j < BLUR_ST; j++) {
                const unsigned char *q = &glass_bg[((size_t)(s0y + j) * fb_width + s0x) * 3];
                for (int i2 = 0; i2 < BLUR_ST; i2++) {
                    sr += q[i2 * 3]; sg += q[i2 * 3 + 1]; sb += q[i2 * 3 + 2];
                }
            }
            int n = BLUR_ST * BLUR_ST;
            unsigned char *o = &glass_blur[((size_t)gy * blur_w + gx) * 3];
            o[0] = sr / n; o[1] = sg / n; o[2] = sb / n;
        }
    }
}




/* ============ v1.0 entry icons ============ */
#define ICON_CACHE 256

/* Load an icon file, scaled to fit ICON_CACHE box (keeps aspect ratio) */
static unsigned char *load_icon_scaled(const char *path, int *ow, int *oh) {
    int iw = 0, ih = 0, comp = 0;
    unsigned char *img = stbi_load(path, &iw, &ih, &comp, 3);
    if (!img) return NULL;
    double sc = (double)ICON_CACHE / (iw > ih ? iw : ih);
    if (sc > 1.0) sc = 1.0;
    int w = (int)(iw * sc), h = (int)(ih * sc);
    if (w < 1) w = 1; if (h < 1) h = 1;
    unsigned char *out = malloc((size_t)w * h * 3);
    if (!out) { stbi_image_free(img); return NULL; }
    for (int y = 0; y < h; y++) {
        int sy = (int)((long long)y * ih / h);
        if (sy >= ih) sy = ih - 1;
        for (int x = 0; x < w; x++) {
            int sx = (int)((long long)x * iw / w);
            if (sx >= iw) sx = iw - 1;
            const unsigned char *sp = &img[(sy * iw + sx) * 3];
            unsigned char *dp = &out[(y * w + x) * 3];
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
        }
    }
    stbi_image_free(img);
    *ow = w; *oh = h;
    return out;
}

/* Draw already-decoded RGB pixels clipped to a rounded square */
static void blit_rrect(const unsigned char *rgb, int iw, int ih,
                       int x, int y, int size, int radius) {
    if (!rgb) return;
    int crop = iw < ih ? iw : ih;
    int sx0 = (iw - crop) / 2, sy0 = (ih - crop) / 2;
    for (int j = 0; j < size; j++) {
        int in = (int)(rr_inset(j, size, radius) + 0.999);
        int row_w = size - in * 2;
        if (row_w <= 0) continue;
        for (int i = in; i < size - in; i++) {
            int sx = sx0 + (int)((long long)i * crop / size);
            int sy = sy0 + (int)((long long)j * crop / size);
            if (sx >= iw) sx = iw - 1;
            if (sy >= ih) sy = ih - 1;
            const unsigned char *sp = &rgb[(sy * iw + sx) * 3];
            put_pixel(x + i, y + j, ((unsigned int)sp[0] << 16) |
                                    ((unsigned int)sp[1] << 8) | sp[2]);
        }
    }
}

/* Procedural icons for test mode (drawn with primitives, no assets) */
static void draw_demo_icon(int kind, int x, int y, int size) {
    int r = size * 13 / 100;                 /* corner radius */
    if (kind == 0) {
        /* Android: mint tile + white/green droid */
        rrect(x, y, size, size, r, 0xe8f7ee, 255);
        unsigned int dg = 0x3ddc84;
        int cx = x + size / 2, cy = y + size / 2 + size / 12;
        int hr = size * 15 / 100;            /* head radius-ish */
        rrect(cx - hr, cy - hr, hr * 2, hr * 2 - size / 20, hr / 2, dg, 255);
        /* antennae */
        thick_line(cx - hr / 2, cy - hr - size / 20, cx - hr / 2 - size / 12,
                   cy - hr - size / 10, size / 26, dg, 255);
        thick_line(cx + hr / 2, cy - hr - size / 20, cx + hr / 2 + size / 12,
                   cy - hr - size / 10, size / 26, dg, 255);
        /* eyes */
        fill_circle(cx - hr / 2, cy - hr / 4, size / 32, 0xffffff, 255);
        fill_circle(cx + hr / 2, cy - hr / 4, size / 32, 0xffffff, 255);
        /* body */
        rrect(cx - hr - size / 40, cy + hr * 2 / 3, hr * 2 + size / 20,
              size / 3, size / 20, dg, 255);
    } else if (kind == 1) {
        /* Windows 11: white tile + four panes */
        rrect(x, y, size, size, r, 0xffffff, 255);
        int g = size * 10 / 100, q = (size - g * 3) / 2;
        int ox = x + g, oy = y + g;
        rrect(ox, oy, q, q, size / 40, 0xf25022, 255);
        rrect(ox + q + g, oy, q, q, size / 40, 0x7a7574, 255);
        rrect(ox, oy + q + g, q, q, size / 40, 0x00a4ef, 255);
        rrect(ox + q + g, oy + q + g, q, q, size / 40, 0xffb900, 255);
    } else if (kind == 2) {
        /* Linux: dark tile + tux */
        rrect(x, y, size, size, r, 0x1c2128, 255);
        int cx = x + size / 2, cy = y + size / 2;
        unsigned int body = 0xf5f5f5, dark = 0x22262b, beak = 0xf6a623;
        /* body */
        fill_ellipse(cx, cy + size / 10, size * 28 / 100, size * 32 / 100, body, 255);
        /* head */
        fill_circle(cx, cy - size / 10, size * 20 / 100, dark, 255);
        /* eyes */
        fill_circle(cx - size / 14, cy - size / 9, size / 40, 0xffffff, 255);
        fill_circle(cx + size / 14, cy - size / 9, size / 40, 0xffffff, 255);
        fill_circle(cx - size / 14, cy - size / 9, size / 80, 0x111111, 255);
        fill_circle(cx + size / 14, cy - size / 9, size / 80, 0x111111, 255);
        /* beak */
        fill_ellipse(cx, cy - size / 18, size / 14, size / 22, beak, 255);
        /* feet */
        fill_ellipse(cx - size / 8, cy + size * 38 / 100, size / 12, size / 30, beak, 255);
        fill_ellipse(cx + size / 8, cy + size * 38 / 100, size / 12, size / 30, beak, 255);
    } else {
        /* iOS: blue gradient tile + white apple */
        for (int j = 0; j < size; j++) {
            int in = (int)(rr_inset(j, size, r) + 0.999);
            double t = (double)j / size;
            unsigned char cr = (unsigned char)(0x3a + (0x6a - 0x3a) * t);
            unsigned char cg = (unsigned char)(0x9d + (0xb0 - 0x9d) * t);
            unsigned char cb = 0xf5;
            unsigned int cc = ((unsigned int)cr << 16) | ((unsigned int)cg << 8) | cb;
            fill_rect_alpha(x + in, y + j, size - in * 2, 1, cc, 255);
        }
        int cx = x + size / 2, cy = y + size / 2 + size / 20;
        unsigned int wh = 0xffffff;
        fill_circle(cx - size / 14, cy, size * 17 / 100, wh, 255);
        fill_circle(cx + size / 14, cy, size * 17 / 100, wh, 255);
        fill_ellipse(cx, cy + size / 6, size * 16 / 100, size * 12 / 100, wh, 255);
        /* leaf */
        fill_ellipse(cx + size / 8, cy - size * 22 / 100, size / 16, size / 30, wh, 255);
        thick_line(cx, cy - size * 18 / 100, cx, cy - size * 22 / 100, size / 28, wh, 255);
    }
}

/* Placeholder tile: rounded pale-blue square with the entry initial */
static void draw_letter_tile(const char *name, int x, int y, int size) {
    rrect(x, y, size, size, size * 22 / 100, 0xe8f1fe, 255);
    rrect_stroke(x, y, size, size, size * 22 / 100, 0xd6e4f7, 1, 255);
    const unsigned char *p = (const unsigned char *)name;
    const unsigned char *end = p + strlen(name);
    unsigned int cp = '?';
    if (utf8_decode(&p, end, &cp) < 0) cp = '?';
    int px = size * 46 / 100;
    if (cp < 128) {
        char l[4] = {(char)cp, 0, 0, 0};
        if (l[0] >= 'a' && l[0] <= 'z') l[0] -= 32;
        ui_text_centered(x + size / 2, y + (size - px) / 2, l, G_ACCENT, px);
    } else {
        ui_draw_fallback(x + (size - px) / 2, y + (size - px) / 2, cp, G_ACCENT, px);
    }
}

/* Draw the icon tile for a menu entry */
static void draw_entry_icon(boot_entry_t *e, int x, int y, int size, int selected) {
    int r = size * 13 / 100;
    if (e->type == ITEM_DEMO) {
        int kind = 0;
        if (!strncmp(e->icon, "demo:", 5)) kind = atoi(e->icon + 5);
        draw_demo_icon(kind, x, y, size);
    } else if (e->icon[0]) {
        if (!e->icon_buf) {
            int iw = 0, ih = 0;
            e->icon_buf = load_icon_scaled(e->icon, &iw, &ih);
            e->icon_w = iw; e->icon_h = ih;
            if (!e->icon_buf) bm_log("[BootMenu] icon load failed: %s\n", e->icon);
        }
        if (e->icon_buf) blit_rrect(e->icon_buf, e->icon_w, e->icon_h, x, y, size, r);
        else {
            draw_letter_tile(e->name, x, y, size);
        }
    } else {
        draw_letter_tile(e->name, x, y, size);
    }
    if (selected) rrect_stroke(x, y, size, size, r, T_hi, 2, 255);
}

static void draw_background(void) {
    if (ui_style == STYLE_GLASS) {
        if (bg_buf) {
            draw_gradient_bg();
            /* light scrim keeps the dark text readable over any photo */
            fill_rect_alpha(0, 0, fb_width, fb_height, 0xf6f8fd, 172);
        } else {
            draw_glass_bg();
        }
        return;
    }
    draw_gradient_bg();
    if (bg_buf) {
        /* draw_gradient_bg blitted the image; add a translucent dark scrim */
        fill_rect_alpha(0, 0, fb_width, fb_height, 0x05060d, 140);
    }
}

/* Draw a single glyph at position */
static void draw_glyph(int x, int y, unsigned int cp, unsigned int color) {
    if (cp < 128) {
        const unsigned char *glyph = font8x16[cp];
        for (int row = 0; row < 16; row++) {
            unsigned char bits = glyph[row];
            for (int col = 0; col < 8; col++) {
                if (bits & (0x80 >> col)) {
                    put_pixel(x + col, y + row, color);
                }
            }
        }
    } else {
        /* Search extended font */
        for (int i = 0; i < ext_glyph_count; i++) {
            if (ext_glyphs[i].codepoint == cp) {
                int gw = ext_glyphs[i].width;
                for (int row = 0; row < 16; row++) {
                    if (gw == 8) {
                        unsigned char bits = ext_glyphs[i].data[row];
                        for (int col = 0; col < 8; col++) {
                            if (bits & (0x80 >> col)) put_pixel(x + col, y + row, color);
                        }
                    } else {
                        unsigned short bits = (ext_glyphs[i].data[row*2] << 8) | ext_glyphs[i].data[row*2+1];
                        for (int col = 0; col < 16; col++) {
                            if (bits & (0x8000 >> col)) put_pixel(x + col, y + row, color);
                        }
                    }
                }
                return;
            }
        }
        /* Fallback: draw a box for unknown characters */
        draw_rect(x, y, 16, 16, color);
    }
}

/* Draw UTF-8 text */
static void draw_text(int x, int y, const char *str, unsigned int color) {
    const unsigned char *p = (const unsigned char *)str;
    const unsigned char *end = p + strlen(str);
    int cx = x;
    while (p < end) {
        unsigned int cp;
        if (utf8_decode(&p, end, &cp) < 0) break;
        int gw = (cp < 128) ? 8 : 16;
        /* Check extended font for actual width */
        if (cp >= 128) {
            for (int i = 0; i < ext_glyph_count; i++) {
                if (ext_glyphs[i].codepoint == cp) { gw = ext_glyphs[i].width; break; }
            }
        }
        draw_glyph(cx, y, cp, color);
        cx += gw;
    }
}

/* Draw centered text */
static void draw_text_centered(int cx, int y, const char *str, unsigned int color) {
    int w = text_width(str);
    draw_text(cx - w / 2, y, str, color);
}

/* ============ Theme & background (GRUB-style) ============ */
static char *bm_trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '"') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' ||
                     e[-1] == '\n' || e[-1] == '"')) *--e = '\0';
    return s;
}

static void bm_lower(char *s) { for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s += 32; }

static void normalize_data_path(char *p) {
    if (p[0] == '/' && strncmp(p, "/data/", 6) != 0) {
        char tmp[MAX_PATH_LEN];
        snprintf(tmp, sizeof(tmp), "/data%s", p);
        strncpy(p, tmp, MAX_PATH_LEN - 1);
        p[MAX_PATH_LEN - 1] = '\0';
    }
}

static unsigned int parse_hex_color(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '#') s++;
    return (unsigned int)(strtoul(s, NULL, 16) & 0xFFFFFF);
}

/* Load PNG/JPG/BMP and cover-scale (center crop) to screen size, RGB */
static unsigned char *load_image_scaled(const char *path, int dw, int dh) {
    int iw = 0, ih = 0, comp = 0;
    unsigned char *img = stbi_load(path, &iw, &ih, &comp, 3);
    if (!img) {
        bm_log("[BootMenu] Theme image load failed: %s\n", path);
        return NULL;
    }
    unsigned char *out = malloc((size_t)dw * dh * 3);
    if (!out) { stbi_image_free(img); return NULL; }
    double sa = (double)dw / iw, sb = (double)dh / ih;
    double scale = sa > sb ? sa : sb;   /* cover */
    int sw = (int)(dw / scale), sh = (int)(dh / scale);
    if (sw > iw) sw = iw;
    if (sh > ih) sh = ih;
    int sx0 = (iw - sw) / 2, sy0 = (ih - sh) / 2;
    for (int y = 0; y < dh; y++) {
        int sy = sy0 + (int)((long long)y * sh / dh);
        if (sy >= ih) sy = ih - 1;
        for (int x = 0; x < dw; x++) {
            int sx = sx0 + (int)((long long)x * sw / dw);
            if (sx >= iw) sx = iw - 1;
            const unsigned char *sp = &img[(sy * iw + sx) * 3];
            unsigned char *dp = &out[(y * dw + x) * 3];
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
        }
    }
    stbi_image_free(img);
    bm_log("[BootMenu] Theme background loaded: %s (%dx%d)\n", path, iw, ih);
    return out;
}

/* Parse a GRUB-inspired theme file: key:value / key=value, # comments */
static void load_theme(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { bm_log("[BootMenu] No theme file: %s\n", path); return; }
    int user_style = 0;
    char line[640];
    while (fgets(line, sizeof(line), f)) {
        int len = strlen(line);
        while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')) line[--len] = '\0';
        char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '{' || *p == '}') p++;
        if (*p == '\0' || *p == '#' || *p == ';') continue;
        char *sep = strchr(p, '=');
        if (!sep) sep = strchr(p, ':');
        if (!sep) continue;
        *sep = '\0';
        char *key = bm_trim(p);
        char *val = bm_trim(sep + 1);
        char kl[64];
        strncpy(kl, key, sizeof(kl) - 1); kl[sizeof(kl) - 1] = '\0';
        bm_lower(kl);
        val = bm_trim(val);
        if (!strcmp(kl, "style") || !strcmp(kl, "layout") || !strcmp(kl, "ui-style")) {
            char vl[32]; strncpy(vl, val, sizeof(vl)-1); vl[sizeof(vl)-1]='\0';
            bm_lower(vl);
            if (!strcmp(vl, "pixel") || !strcmp(vl, "8bit") || !strcmp(vl, "pixel-art"))
                ui_style = STYLE_PIXEL;
            else ui_style = (!strcmp(vl, "classic") || !strcmp(vl, "grub") || !strcmp(vl, "dark"))
                       ? STYLE_CLASSIC : STYLE_GLASS;
            user_style = 1;
        } else if (!strcmp(kl, "card-alpha") || !strcmp(kl, "panel-alpha")) {
            int a = atoi(val); if (a < 40) a = 40; if (a > 255) a = 255;
            T_card_alpha = a;
        } else if (!strcmp(kl, "shadow-alpha")) {
            int a = atoi(val); if (a < 0) a = 0; if (a > 120) a = 120;
            T_shadow_alpha = a;
        } else if (!strcmp(kl, "accent-soft") || !strcmp(kl, "accent-light")) {
            T_accent_soft = parse_hex_color(val);
        } else if (!strcmp(kl, "shadow-color")) {
            T_shadow = parse_hex_color(val);
        } else if (!strcmp(kl, "button-color") || !strcmp(kl, "launch-color")) {
            T_hi = parse_hex_color(val);
        } else if (!strcmp(kl, "desktop-image") || !strcmp(kl, "background") ||
            !strcmp(kl, "background-image") || !strcmp(kl, "bg-image") ||
            !strcmp(kl, "image")) {
            char imgp[MAX_PATH_LEN];
            strncpy(imgp, val, sizeof(imgp) - 1); imgp[sizeof(imgp) - 1] = '\0';
            normalize_data_path(imgp);
            unsigned char *nb = load_image_scaled(imgp, fb_width, fb_height);
            if (nb) { if (bg_buf) free(bg_buf); bg_buf = nb; }
        } else if (val[0] == '#') {
            /* GRUB color values may look like "#fg/#bg"; take the first token */
            char *slash = strchr(val, '/');
            if (slash) *slash = '\0';
            unsigned int c = parse_hex_color(val);
            if (!strcmp(kl, "bg-top") || !strcmp(kl, "background-top")) T_bg_top = c;
            else if (!strcmp(kl, "bg-bottom") || !strcmp(kl, "bg-bot") || !strcmp(kl, "background-bottom")) T_bg_bot = c;
            else if (!strcmp(kl, "title-color")) T_title = c;
            else if (!strcmp(kl, "text-color") || !strcmp(kl, "fg-color")) T_text = c;
            else if (!strcmp(kl, "dim-color") || !strcmp(kl, "secondary-color")) T_dim = c;
            else if (!strcmp(kl, "panel-color") || !strcmp(kl, "menu-color") ||
                     !strcmp(kl, "box-color") || !strcmp(kl, "menu-bg")) T_panel = c;
            else if (!strcmp(kl, "border-color")) T_border = c;
            else if (!strcmp(kl, "highlight-color") || !strcmp(kl, "selected-color") ||
                     !strcmp(kl, "selected-bg") || !strcmp(kl, "highlight-bg")) T_hi = c;
            else if (!strcmp(kl, "selected-text-color") || !strcmp(kl, "highlight-text") ||
                     !strcmp(kl, "selected-fg")) T_hi_text = c;
            else if (!strcmp(kl, "accent-color")) T_accent = c;
        }
    }
    fclose(f);
    if (!user_style) {
        /* Legacy theme files (dark colors, no style key) keep the classic look */
        int r = (T_bg_top >> 16) & 0xFF, g = (T_bg_top >> 8) & 0xFF, b = T_bg_top & 0xFF;
        if (r + g + b < 0x1a0 && ui_style != STYLE_PIXEL) ui_style = STYLE_CLASSIC;
    }
    bm_log("[BootMenu] Theme loaded: %s (style=%s)\n", path,
           ui_style == STYLE_PIXEL ? "pixel" : (ui_style == STYLE_GLASS ? "glass" : "classic"));
}

/* ============ Battery ============ */
static int read_int_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int v = -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

static void read_battery(void) {
    battery_pct = read_int_file("/sys/class/power_supply/battery/capacity");
    FILE *s = fopen("/sys/class/power_supply/battery/status", "r");
    battery_charging = 0;
    battery_src = 0;
    if (s) {
        char st[40] = "";
        if (fgets(st, sizeof(st), s)) {
            if (strstr(st, "Charg") || strstr(st, "Full")) { battery_charging = 1; battery_src = 1; }
        }
        fclose(s);
    }
    if (battery_pct < 0 || battery_pct > 100) {
        DIR *d = opendir("/sys/class/power_supply");
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                char cp[320], sp[320];
                snprintf(cp, sizeof(cp), "/sys/class/power_supply/%s/capacity", e->d_name);
                int v = read_int_file(cp);
                if (v >= 0 && v <= 100) {
                    battery_pct = v;
                    snprintf(sp, sizeof(sp), "/sys/class/power_supply/%s/status", e->d_name);
                    FILE *sf = fopen(sp, "r");
                    if (sf) { char stt[40] = ""; if (fgets(stt, sizeof(stt), sf) &&
                              (strstr(stt, "Charg") || strstr(stt, "Full"))) { battery_charging = 1; battery_src = 1; } fclose(sf); }
                    break;
                }
            }
            closedir(d);
        }
    }
    /* current_now is NOT usable: on raphael it is positive while DISCHARGING,
       which is why the badge lit up with no cable attached. */
    /* A cable that reports online plus a status that is not "Discharging"
       is the reliable Android signal for "charger present". */
    if (!battery_charging) {
        int usb_on = 0;
        const char *on[] = { "usb/online", "pc_port/online", "wireless/online",
                             "ac/online", "dc/online" };
        for (unsigned i = 0; i < sizeof(on) / sizeof(on[0]); i++) {
            char pp[160];
            snprintf(pp, sizeof(pp), "/sys/class/power_supply/%s", on[i]);
            if (read_int_file(pp) > 0) { usb_on = 1; break; }
        }
        if (usb_on) {
            int discharging = 0;
            FILE *sf = fopen("/sys/class/power_supply/battery/status", "r");
            if (sf) {
                char stt[40] = "";
                if (fgets(stt, sizeof(stt), sf) && strstr(stt, "Discharg")) discharging = 1;
                fclose(sf);
            }
            if (!discharging) { battery_charging = 1; battery_src = 2; }
        }
    }
    /* charge_type: Fast/Slow mean the charger is actually feeding us */
    if (!battery_charging) {
        FILE *ct = fopen("/sys/class/power_supply/battery/charge_type", "r");
        if (ct) {
            char t[40] = "";
            if (fgets(t, sizeof(t), ct) &&
                (strstr(t, "Fast") || strstr(t, "Slow") || strstr(t, "Boost"))) {
                battery_charging = 1; battery_src = 4;
            }
            fclose(ct);
        }
    }
    if (!battery_charging) {
        /* last resort: any supply that claims Charging/Full */
        DIR *d2 = opendir("/sys/class/power_supply");
        if (d2) {
            struct dirent *e2;
            while ((e2 = readdir(d2))) {
                char sp[320];
                snprintf(sp, sizeof(sp), "/sys/class/power_supply/%s/status", e2->d_name);
                FILE *sf2 = fopen(sp, "r");
                if (sf2) {
                    char stt[40] = "";
                    if (fgets(stt, sizeof(stt), sf2) &&
                        (strstr(stt, "Charg") || strstr(stt, "Full"))) { battery_charging = 1; battery_src = 1; }
                    fclose(sf2);
                }
                if (battery_charging) break;
            }
            closedir(d2);
        }
    }
    battery_raw_charging = battery_charging;
    bm_log("[BootMenu] Battery: %d%% charging=%d src=%d\n", battery_pct, battery_charging, battery_src);
}

/* Draw battery gauge + label, right-aligned ending at x_right */
static void draw_battery(int x_right, int y) {
    if (battery_pct < 0) return;
    char txt[48];
    if (battery_charging)
        snprintf(txt, sizeof(txt), "\xE5\x85\x85\xE7\x94\xB5\xE4\xB8\xAD %d%%", battery_pct); /* 充电中 */
    else
        snprintf(txt, sizeof(txt), "\xE7\x94\xB5\xE9\x87\x8F %d%%", battery_pct);           /* 电量 */
    int tw = text_width(txt);
    int icon_w = 40, icon_h = 20, gap = 8;
    int x0 = x_right - (tw + gap + icon_w);
    unsigned int col = (battery_charging || battery_pct > 20) ? COLOR_STATUS_OK : COLOR_STATUS_ERR;
    draw_text(x0, y + 2, txt, col);
    int bx = x0 + tw + gap, by = y;
    draw_rect(bx, by, icon_w - 5, icon_h, T_text);
    fill_rect(bx + icon_w - 5, by + icon_h / 2 - 3, 4, 6, T_text);
    int fw = (icon_w - 5 - 8) * battery_pct / 100;
    if (fw > 0) fill_rect(bx + 3, by + 3, fw, icon_h - 6, col);
}

/* ============ Config parsing ============ */
static int parse_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("[BootMenu] Config not found: %s\n", path);
        return -1;
    }
    char line[512];
    entry_count = 0;
    rom_count = 0;
    while (fgets(line, sizeof(line), f)) {
        /* Remove trailing newline */
        int len = strlen(line);
        while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')) line[--len] = '\0';
        char *first = line;
        while (*first == ' ' || *first == '\t') first++;
        /* Skip empty lines and comments */
        if (*first == '\0' || *first == '#' || *first == ';') continue;

        if (strchr(line, '|')) {
            /* ROM entry: name|boot.img|dtbo.img[|icon][|key=value;key=value]
             * v1.0: optional 4th field = icon image, 5th field = per-entry
             * overrides such as boot=recovery;dtbo=dtbo;reboot=system */
            char *parts[6]; int np = 0;
            char *cur = line;
            while (np < 6) {
                parts[np++] = cur;
                char *bar = strchr(cur, '|');
                if (!bar) break;
                *bar = '\0';
                cur = bar + 1;
            }
            char *name = bm_trim(parts[0]);
            char *boot_img = np > 1 ? bm_trim(parts[1]) : (char *)"";
            char *dtbo_img = np > 2 ? bm_trim(parts[2]) : (char *)"";
            char *icon = np > 3 ? bm_trim(parts[3]) : (char *)"";
            char *opts = np > 4 ? bm_trim(parts[4]) : (char *)"";
            if (icon[0] && !strncmp(icon, "icon=", 5)) icon = bm_trim(icon + 5);
            if (!strncmp(icon, "icon:", 5)) icon = bm_trim(icon + 5);

            ensure_entry_cap(entry_count + 1);
            boot_entry_t *e = &entries[entry_count];
            memset(e, 0, sizeof(*e));
            strncpy(e->name, name, MAX_NAME_LEN - 1);
            strncpy(e->boot_img, boot_img, MAX_PATH_LEN - 1);
            strncpy(e->dtbo_img, dtbo_img, MAX_PATH_LEN - 1);
            if (icon[0]) strncpy(e->icon, icon, MAX_PATH_LEN - 1);
            normalize_data_path(e->boot_img);
            normalize_data_path(e->dtbo_img);
            if (e->icon[0]) normalize_data_path(e->icon);
            /* per-entry overrides */
            if (opts[0]) {
                char obuf[256];
                strncpy(obuf, opts, sizeof(obuf) - 1); obuf[sizeof(obuf) - 1] = '\0';
                char *tok = strtok(obuf, ";,");
                while (tok) {
                    char *eq2 = strchr(tok, '=');
                    if (!eq2) eq2 = strchr(tok, ':');
                    if (eq2) {
                        *eq2 = '\0';
                        char *k = bm_trim(tok), *v = bm_trim(eq2 + 1);
                        char kl2[32]; strncpy(kl2, k, sizeof(kl2)-1); kl2[sizeof(kl2)-1]='\0';
                        bm_lower(kl2);
                        if (!strcmp(kl2, "boot") || !strcmp(kl2, "boot_dst") || !strcmp(kl2, "boot_target"))
                            strncpy(e->boot_dst, v, sizeof(e->boot_dst) - 1);
                        else if (!strcmp(kl2, "dtbo") || !strcmp(kl2, "dtbo_dst") || !strcmp(kl2, "dtbo_target"))
                            strncpy(e->dtbo_dst, v, sizeof(e->dtbo_dst) - 1);
                        else if (!strcmp(kl2, "reboot") || !strcmp(kl2, "reboot_to"))
                            strncpy(e->reboot_to, v, sizeof(e->reboot_to) - 1);
                        else if (!strcmp(kl2, "icon"))
                            strncpy(e->icon, v, MAX_PATH_LEN - 1);
                    }
                    tok = strtok(NULL, ";,");
                }
                if (e->boot_dst[0]) bm_lower(e->boot_dst);
                if (e->dtbo_dst[0]) bm_lower(e->dtbo_dst);
                if (e->reboot_to[0]) bm_lower(e->reboot_to);
            }
            e->type = ITEM_ROM;
            e->valid = 1;
            printf("[BootMenu] Entry %d: '%s' boot=%s dtbo=%s icon=%s boot_dst=%s\n",
                   rom_count, e->name, e->boot_img, e->dtbo_img,
                   e->icon[0] ? e->icon : "-",
                   e->boot_dst[0] ? e->boot_dst : cfg_boot_dst);
            entry_count++;
            rom_count++;
        } else {
            /* Setting: key=value or key:value, or a bare keyword such as "test" */
            char *eq = strchr(line, '=');
            if (!eq) eq = strchr(line, ':');
            if (!eq) {
                char bl[32]; strncpy(bl, bm_trim(line), sizeof(bl)-1); bl[sizeof(bl)-1]='\0';
                bm_lower(bl);
                if (!strcmp(bl, "test") || !strcmp(bl, "text") || !strcmp(bl, "testmode") ||
                    !strcmp(bl, "test_mode") || !strcmp(bl, "demo")) {
                    test_mode = 1;
                    test_mode_reason = 2;
                    printf("[BootMenu] Config: test mode requested\n");
                }
                continue;
            }
            *eq = '\0';
            char *key = bm_trim(line);
            char *val = bm_trim(eq + 1);
            char kl[48];
            strncpy(kl, key, sizeof(kl) - 1); kl[sizeof(kl) - 1] = '\0';
            bm_lower(kl);
            if (!strcmp(kl, "timeout") || !strcmp(kl, "countdown") || !strcmp(kl, "timeout_sec")) {
                int t = atoi(val);
                if (t < 0) t = 0; if (t > 600) t = 600;
                cfg_timeout = t;
                printf("[BootMenu] Config timeout=%d (0=disabled)\n", cfg_timeout);
            } else if (!strcmp(kl, "default") || !strcmp(kl, "default_entry")) {
                strncpy(cfg_default_name, val, MAX_NAME_LEN - 1);
                printf("[BootMenu] Config default='%s'\n", cfg_default_name);
            } else if (!strcmp(kl, "direct") || !strcmp(kl, "native") || !strcmp(kl, "handover")) {
                /* Entry that exists on the current boot partition already; the
                   wrapper boots it by exec'ing the real init instead of flashing. */
                strncpy(cfg_direct_name, val, MAX_NAME_LEN - 1);
                printf("[BootMenu] Config direct='%s'\n", cfg_direct_name);
            } else if (!strcmp(kl, "theme") || !strcmp(kl, "theme-file") || !strcmp(kl, "themefile")) {
                strncpy(cfg_theme_path, val, MAX_PATH_LEN - 1);
                normalize_data_path(cfg_theme_path);
                printf("[BootMenu] Config theme='%s'\n", cfg_theme_path);
            } else if (!strcmp(kl, "boot_target") || !strcmp(kl, "boot_dst") ||
                       !strcmp(kl, "boot.img") || !strcmp(kl, "boot-image-target")) {
                char vl[32]; strncpy(vl, val, sizeof(vl)-1); vl[sizeof(vl)-1]='\0';
                bm_lower(bm_trim(vl));
                strncpy(cfg_boot_dst, vl, sizeof(cfg_boot_dst) - 1);
                printf("[BootMenu] Config boot.img -> %s\n", cfg_boot_dst);
            } else if (!strcmp(kl, "dtbo_target") || !strcmp(kl, "dtbo_dst") ||
                       !strcmp(kl, "dtbo.img")) {
                char vl[32]; strncpy(vl, val, sizeof(vl)-1); vl[sizeof(vl)-1]='\0';
                bm_lower(bm_trim(vl));
                strncpy(cfg_dtbo_dst, vl, sizeof(cfg_dtbo_dst) - 1);
                printf("[BootMenu] Config dtbo.img -> %s\n", cfg_dtbo_dst);
            } else if (!strcmp(kl, "reboot_to") || !strcmp(kl, "reboot-target") ||
                       !strcmp(kl, "reboot")) {
                char vl[32]; strncpy(vl, val, sizeof(vl)-1); vl[sizeof(vl)-1]='\0';
                bm_lower(bm_trim(vl));
                strncpy(cfg_reboot_to, vl, sizeof(cfg_reboot_to) - 1);
                printf("[BootMenu] Config reboot_to=%s\n", cfg_reboot_to);
            } else if (!strcmp(kl, "charge") || !strcmp(kl, "charger") ||
                       !strcmp(kl, "force_charge")) {
                cfg_force_charge = atoi(val) ? 1 : 0;
                printf("[BootMenu] Config force_charge=%d\n", cfg_force_charge);
            } else if (!strcmp(kl, "charge_off") || !strcmp(kl, "charge-sleep") ||
                       !strcmp(kl, "screen_off")) {
                cfg_charge_off = atoi(val);
                if (cfg_charge_off < 0) cfg_charge_off = 0;
                printf("[BootMenu] Config charge_off=%d s\n", cfg_charge_off);
            } else if (!strcmp(kl, "debug") || !strcmp(kl, "hud")) {
                cfg_debug = atoi(val) ? 1 : 0;
                printf("[BootMenu] Config debug=%d\n", cfg_debug);
            } else if (!strcmp(kl, "test") || !strcmp(kl, "text") || !strcmp(kl, "test_mode") ||
                       !strcmp(kl, "testmode") || !strcmp(kl, "demo")) {
                int on = !(!strcmp(val, "0") || !strcmp(val, "off") || !strcmp(val, "false"));
                test_mode = on;
                if (on) test_mode_reason = 2;
                printf("[BootMenu] Config test_mode=%d\n", test_mode);
            }
        }
    }
    fclose(f);
    return rom_count;
}

static void add_action_item(int type, const char *name) {
    ensure_entry_cap(entry_count + 1);
    boot_entry_t *e = &entries[entry_count];
    memset(e, 0, sizeof(*e));
    strncpy(e->name, name, MAX_NAME_LEN - 1);
    e->type = type;
    e->valid = 1;
    entry_count++;
}

/* Append built-in action entries after the ROM list */
static void append_action_items(void) {
    add_action_item(ITEM_RECOVERY, "Recovery");
    add_action_item(ITEM_FASTBOOT, "Fastboot");
    add_action_item(ITEM_FASTBOOTD, "Fastbootd");
    add_action_item(ITEM_EDL, "EDL 9008");
    add_action_item(ITEM_POWEROFF, "关机");
}

/* Resolve default ROM index from cfg_default_name (1-based number or name) */
static void resolve_default(void) {
    default_item_idx = -1;
    if (rom_count <= 0) return;
    if (cfg_default_name[0]) {
        int all_digits = 1;
        for (char *c = cfg_default_name; *c; c++)
            if (!(*c >= '0' && *c <= '9') && *c != ' ') { all_digits = 0; break; }
        if (all_digits) {
            int n = atoi(cfg_default_name) - 1;
            if (n >= 0 && n < rom_count) { default_item_idx = n; return; }
        }
        for (int i = 0; i < rom_count; i++) {
            if (!strcmp(entries[i].name, cfg_default_name)) { default_item_idx = i; return; }
        }
    }
    default_item_idx = 0;
}

/* ============ Input handling ============ */
#define MAX_INPUT_DEVICES 16
static int input_fds[MAX_INPUT_DEVICES];
static int input_count = 0;
static int touch_x = -1, touch_y = -1;
static int touch_active = 0;

static int raw_touch_x = -1, raw_touch_y = -1;
static int touch_abs_max_x = 0, touch_abs_max_y = 0;

/* Some touch drivers report raw sensor coordinates instead of display pixels;
   remember the ABS maxima and scale whatever comes in. */
static void probe_touch_range(int fd) {
    struct input_absinfo ai;
    int mx = 0, my = 0;
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ai) == 0 && ai.maximum > 0) mx = ai.maximum;
    else if (ioctl(fd, EVIOCGABS(ABS_X), &ai) == 0 && ai.maximum > 0) mx = ai.maximum;
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ai) == 0 && ai.maximum > 0) my = ai.maximum;
    else if (ioctl(fd, EVIOCGABS(ABS_Y), &ai) == 0 && ai.maximum > 0) my = ai.maximum;
    if (mx > 0) touch_abs_max_x = mx;
    if (my > 0) touch_abs_max_y = my;
}

static int map_x(int v) {
    if (touch_abs_max_x <= 0 || touch_abs_max_x == fb_width) return v;
    if (v < 0) return 0;
    return (int)((long long)v * fb_width / touch_abs_max_x);
}
static int map_y(int v) {
    if (touch_abs_max_y <= 0 || touch_abs_max_y == fb_height) return v;
    if (v < 0) return 0;
    return (int)((long long)v * fb_height / touch_abs_max_y);
}

static int open_input_devices(void) {
    DIR *dir = opendir("/dev/input");
    if (!dir) {
        /* Try creating and scanning */
        return -1;
    }
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && input_count < MAX_INPUT_DEVICES) {
        if (strncmp(ent->d_name, "event", 5) != 0) continue;
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) {
            /* Get device name */
            char name[256] = "unknown";
            ioctl(fd, EVIOCGNAME(sizeof(name)), name);
            printf("[BootMenu] Input: %s -> %s\n", path, name);
            probe_touch_range(fd);
            input_fds[input_count++] = fd;
        }
    }
    closedir(dir);
    printf("[BootMenu] Touch range: %d x %d (fb %d x %d)\n",
           touch_abs_max_x, touch_abs_max_y, fb_width, fb_height);
    return input_count;
}

static void close_input_devices(void) {
    for (int i = 0; i < input_count; i++) close(input_fds[i]);
    input_count = 0;
}

/* Input event codes */
#define INPUT_NONE    0
#define INPUT_VOL_UP  1
#define INPUT_VOL_DN  2
#define INPUT_SELECT  3
#define INPUT_TOUCH   4
#define INPUT_TOUCH_DOWN 5   /* finger landed, gives instant visual feedback */

static long long power_down_ms = -1;                 /* KEY_POWER held since (ms) */
static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static int power_held_ms(void) {
    return power_down_ms < 0 ? 0 : (int)(now_ms() - power_down_ms);
}
static int touch_start_x = -1, touch_start_y = -1;   /* finger down point */
static int touch_have_sx = 0, touch_have_sy = 0;
static int touch_swipe = 0, touch_swipe_dy = 0;      /* last gesture result */
static int gesture_down_x = -1, gesture_down_y = -1; /* where the tap started */
static int touch_down_reported = 0;
#define SWIPE_MIN 110  /* vertical travel that really counts as a swipe */

static void touch_state_reset(void) {
    touch_active = 0;
    touch_down_reported = 0;
    touch_x = -1; touch_y = -1;
    touch_start_x = -1; touch_start_y = -1;
    touch_have_sx = touch_have_sy = 0;
}

/* Finish a touch: publish end point + gesture origin, classify swipe. */
static int touch_finish(int *ox, int *oy) {
    if (touch_x < 0 || touch_y < 0) { touch_state_reset(); return 0; }
    *ox = touch_x; *oy = touch_y;
    if (touch_have_sx && touch_have_sy) {
        gesture_down_x = touch_start_x;
        gesture_down_y = touch_start_y;
        touch_swipe_dy = touch_y - touch_start_y;
    } else {
        gesture_down_x = touch_x;
        gesture_down_y = touch_y;
        touch_swipe_dy = 0;
    }
    touch_swipe = (touch_swipe_dy > SWIPE_MIN || touch_swipe_dy < -SWIPE_MIN);
    touch_state_reset();
    return 1;
}

static int wait_input(int timeout_ms, int *out_touch_x, int *out_touch_y) {
    fd_set rfds;
    struct timeval tv;
    int max_fd = 0;
    FD_ZERO(&rfds);
    for (int i = 0; i < input_count; i++) {
        FD_SET(input_fds[i], &rfds);
        if (input_fds[i] > max_fd) max_fd = input_fds[i];
    }
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    int ret = select(max_fd + 1, &rfds, NULL, NULL, &tv);
    if (ret <= 0) return INPUT_NONE;

    /* Drain every ready device in one go so touch and keys never starve
       each other, and keep the first meaningful event as the result. */
    int result = INPUT_NONE;
    for (int i = 0; i < input_count; i++) {
        if (!FD_ISSET(input_fds[i], &rfds)) continue;
        struct input_event ev;
        while (read(input_fds[i], &ev, sizeof(ev)) == sizeof(ev)) {
            if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                if (ev.value == 1) {
                    touch_active = 1;
                    touch_x = -1; touch_y = -1;
                    touch_have_sx = touch_have_sy = 0;
                } else if (ev.value == 0 && touch_active) {
                    if (touch_finish(out_touch_x, out_touch_y))
                        result = INPUT_TOUCH;
                }
                continue;
            }
            if (ev.type == EV_KEY) {
                if (ev.code == KEY_POWER) {
                    if (ev.value == 1) power_down_ms = now_ms();
                    else if (ev.value == 0) power_down_ms = -1;
                }
                if (ev.value == 1) {
                    int code = INPUT_NONE;
                    switch (ev.code) {
                        case KEY_VOLUMEUP:   code = INPUT_VOL_UP; break;
                        case KEY_VOLUMEDOWN: code = INPUT_VOL_DN; break;
                        case KEY_POWER:
                        case KEY_HOME:
                        case KEY_ENTER:
                        case KEY_MENU:       code = INPUT_SELECT; break;
                    }
                    if (code != INPUT_NONE && result == INPUT_NONE) result = code;
                }
            } else if (ev.type == EV_ABS) {
                if (ev.code == ABS_X || ev.code == ABS_MT_POSITION_X) {
                    raw_touch_x = ev.value;
                    touch_x = map_x(ev.value);
                    if (touch_active && !touch_have_sx) {
                        touch_start_x = touch_x; touch_have_sx = 1;
                    }
                } else if (ev.code == ABS_Y || ev.code == ABS_MT_POSITION_Y) {
                    raw_touch_y = ev.value;
                    touch_y = map_y(ev.value);
                    if (touch_active && !touch_have_sy) {
                        touch_start_y = touch_y; touch_have_sy = 1;
                    }
                } else if (ev.code == ABS_MT_TRACKING_ID) {
                    if (ev.value >= 0) {
                        touch_active = 1;
                        touch_x = -1; touch_y = -1;
                        touch_have_sx = touch_have_sy = 0;
                        touch_down_reported = 0;
                    } else if (touch_active) {
                        if (touch_finish(out_touch_x, out_touch_y))
                            result = INPUT_TOUCH;
                    }
                }
            }
            if (touch_active && touch_have_sx && touch_have_sy && !touch_down_reported) {
                touch_down_reported = 1;
                gesture_down_x = touch_start_x;
                gesture_down_y = touch_start_y;
                if (out_touch_x) *out_touch_x = touch_start_x;
                if (out_touch_y) *out_touch_y = touch_start_y;
                if (result == INPUT_NONE) result = INPUT_TOUCH_DOWN;
            }
        }
    }
    return result;
}

/* ============ Partition flashing ============ */
static char g_flash_err[220];
static void set_flash_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_flash_err, sizeof g_flash_err, fmt, ap);
    va_end(ap);
}
static int flash_file_to_device(const char *src_path, const char *dev_path, const char *label) {
    int src_fd = open(src_path, O_RDONLY);
    if (src_fd < 0) {
        printf("[BootMenu] ERROR: Cannot open %s: %s\n", src_path, strerror(errno));
        set_flash_err("open src errno=%d %s", errno, src_path);
        return -1;
    }
    struct stat st;
    if (fstat(src_fd, &st) < 0) {
        close(src_fd);
        return -1;
    }
    long long total = st.st_size;
    int dst_fd = open(dev_path, O_WRONLY | O_SYNC);
    if (dst_fd < 0) {
        printf("[BootMenu] ERROR: Cannot open %s: %s\n", dev_path, strerror(errno));
        close(src_fd);
        return -1;
    }
    printf("[BootMenu] Flashing %s (%lld bytes) to %s\n", label, total, dev_path);
    unsigned char buf[262144]; /* 256KB buffer */
    long long written = 0;
    ssize_t n;
    while ((n = read(src_fd, buf, sizeof(buf))) > 0) {
        ssize_t w = write(dst_fd, buf, n);
        if (w != n) {
            printf("[BootMenu] ERROR: Write failed: %s\n", strerror(errno));
            set_flash_err("write dst errno=%d", errno);
            close(src_fd);
            close(dst_fd);
            return -1;
        }
        written += w;
        /* Update progress */
        int pct = (int)(written * 100 / total);
        printf("\r[BootMenu] %s: %d%% (%lld/%lld)", label, pct, written, total);
        fflush(stdout);
    }
    printf("\n");
    fsync(dst_fd);
    close(src_fd);
    close(dst_fd);
    printf("[BootMenu] %s flash complete\n", label);
    return 0;
}

/* Repack a v0 boot image onto the v1 header already present on the target
 * partition (recovery only accepts v1 headers on this device). */
static unsigned bm_rd32(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}
static void bm_wr32(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}
static void bm_wr64(unsigned char *p, unsigned long long v) {
    for (int i = 0; i < 8; i++) p[i] = (unsigned char)(v >> (8 * i));
}
static int bm_copy_range(int sfd, int dfd, off_t off, size_t len) {
    static unsigned char buf[262144];
    while (len) {
        size_t n = len > sizeof buf ? sizeof buf : len;
        ssize_t r = pread(sfd, buf, n, off);
        if (r <= 0) return -1;
        if (write(dfd, buf, (size_t)r) != r) return -1;
        off += r;
        len -= (size_t)r;
    }
    return 0;
}
static int bm_pad_zeros(int dfd, off_t from, off_t to) {
    static unsigned char zeros[65536];
    while (from < to) {
        off_t n = to - from;
        if (n > (off_t)sizeof zeros) n = (off_t)sizeof zeros;
        if (write(dfd, zeros, (size_t)n) != n) return -1;
        from += n;
    }
    return 0;
}

/* Flash a boot image; v0 sources are rewrapped with the partition header. */
static int flash_boot_image(const char *src_path, const char *dev_path, const char *label) {
    int sfd = open(src_path, O_RDONLY);
    if (sfd < 0) return flash_file_to_device(src_path, dev_path, label);
    struct stat ss;
    if (fstat(sfd, &ss) < 0) { close(sfd); return -1; }
    unsigned char sh[4096];
    if (pread(sfd, sh, sizeof sh, 0) != (ssize_t)sizeof sh || memcmp(sh, "ANDROID!", 8)) {
        close(sfd);
        return flash_file_to_device(src_path, dev_path, label);
    }
    unsigned spage = bm_rd32(sh + 36);
    if (spage < 512 || spage > 65536) spage = 4096;
    unsigned sk = bm_rd32(sh + 8), sr = bm_rd32(sh + 16);
    unsigned shv = bm_rd32(sh + 40);
    if (shv == 1 || sk == 0) {
        close(sfd);
        return flash_file_to_device(src_path, dev_path, label);
    }
    int dfd = open(dev_path, O_RDWR | O_SYNC);
    if (dfd < 0) { set_flash_err("rw open dst errno=%d %s", errno, dev_path); close(sfd); return -1; }
    off_t part = lseek(dfd, 0, SEEK_END);
    unsigned char tpl[4096];
    if (part <= 0 || pread(dfd, tpl, sizeof tpl, 0) != (ssize_t)sizeof tpl ||
        memcmp(tpl, "ANDROID!", 8) || bm_rd32(tpl + 40) != 1) {
        close(dfd);
        close(sfd);
        return flash_file_to_device(src_path, dev_path, label);
    }
    unsigned page = bm_rd32(tpl + 36);
    if (page < 512 || page > 65536) page = 4096;
    unsigned rds = bm_rd32(tpl + 0x660);
    unsigned rdo = bm_rd32(tpl + 0x664);
    unsigned hs = bm_rd32(tpl + 0x66c);
    unsigned char *dtbo = NULL;
    if (rds && rdo) {
        dtbo = malloc(rds);
        if (!dtbo || pread(dfd, dtbo, rds, (off_t)rdo) != (ssize_t)rds) {
            free(dtbo);
            close(dfd);
            close(sfd);
            return flash_file_to_device(src_path, dev_path, label);
        }
    }
    if (sr && sr < 1024) sr = 0;   /* placeholder ramdisk */
    unsigned long long kpal = ((unsigned long long)sk + page - 1) / page * page;
    unsigned long long rpal = ((unsigned long long)sr + page - 1) / page * page;
    unsigned long long dtbo_off = page + kpal + rpal;
    unsigned ram_src = spage + (unsigned)kpal;

    unsigned char hdr[65536];
    if (page > sizeof hdr) { set_flash_err("page too large %u", page); free(dtbo); close(dfd); close(sfd); return -1; }
    memcpy(hdr, tpl, page);
    bm_wr32(hdr + 8, sk);
    bm_wr32(hdr + 16, sr);
    bm_wr32(hdr + 24, 0);
    bm_wr32(hdr + 36, page);
    bm_wr32(hdr + 40, 1);
    bm_wr32(hdr + 0x660, rds);
    bm_wr64(hdr + 0x664, dtbo_off);
    bm_wr32(hdr + 0x66c, hs ? hs : 1648);
    bm_wr32(hdr + 0x670, 0);

    printf("[BootMenu] %s: v0 -> v1 wrap kernel=%u ramdisk=%u dtbo=%u\n", label, sk, sr, rds);
    if (lseek(dfd, 0, SEEK_SET) < 0) { set_flash_err("seek0 errno=%d", errno); }
    int rc = 0;
    if (write(dfd, hdr, page) != (ssize_t)page) { set_flash_err("hdr write errno=%d", errno); rc = -1; }
    if (!rc && bm_copy_range(sfd, dfd, spage, sk)) { set_flash_err("kernel copy errno=%d", errno); rc = -1; }
    if (!rc && sr && bm_copy_range(sfd, dfd, ram_src, sr)) { set_flash_err("ramdisk copy errno=%d", errno); rc = -1; }
    if (!rc && bm_pad_zeros(dfd, (off_t)(page + kpal + rpal), (off_t)dtbo_off)) { set_flash_err("pad errno=%d", errno); rc = -1; }
    if (!rc && rds && write(dfd, dtbo, rds) != (ssize_t)rds) { set_flash_err("dtbo write errno=%d", errno); rc = -1; }
    /* Keep the stale tail: it may still carry the AVB block the bootloader wants. */
    if (!rc) fsync(dfd);
    free(dtbo);
    close(dfd);
    close(sfd);
    if (rc) {
        printf("[BootMenu] ERROR: rewrapped write failed\n");
        return -1;
    }
    printf("[BootMenu] %s flash complete (%lld bytes, v1 header)\n", label, (long long)ss.st_size);
    return 0;
}

/* ============ Reboot / power actions ============ */
#include <sys/syscall.h>
#include <linux/reboot.h>

static void bm_sync(void) { sync(); }

static void sysrq_trigger(char c) {
    int fd = open("/proc/sysrq-trigger", O_WRONLY);
    if (fd >= 0) { write(fd, &c, 1); close(fd); }
}

static void write_bcb(const char *cmd) {
    int fd = open(MISC_DEV, O_WRONLY | O_SYNC);
    if (fd < 0) return;
    unsigned char msg[2048];
    memset(msg, 0, sizeof(msg));
    if (cmd) strncpy((char *)msg, cmd, sizeof(msg) - 1);
    write(fd, msg, sizeof(msg));
    fsync(fd);
    close(fd);
}

static void clear_bcb(void) { write_bcb(NULL); }

static void restart2(const char *arg) {
    bm_sync();
    syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
            LINUX_REBOOT_CMD_RESTART2, (char *)arg);
}

static void reboot_cmd(int cmd) {
    bm_sync();
    syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd, NULL);
}

static void hang_forever(void) {
    while (1) sleep(1);
}

/* Boot the currently-installed recovery (OrangeFox), no flashing */
static void reboot_recovery(void) {
    bm_log("[BootMenu] Rebooting to recovery...\n");
    restart2("recovery");
    usleep(300000);
    write_bcb("boot-recovery");
    reboot_cmd(LINUX_REBOOT_CMD_RESTART);
    usleep(300000);
    sysrq_trigger('b');
    hang_forever();
}

static void reboot_fastboot(void) {
    bm_log("[BootMenu] Rebooting to fastboot/bootloader...\n");
    restart2("bootloader");
    usleep(300000);
    write_bcb("bootonce-bootloader");
    restart2("bootloader");
    usleep(300000);
    reboot_cmd(LINUX_REBOOT_CMD_RESTART);
    sysrq_trigger('b');
    hang_forever();
}

/* Userspace fastboot (fastbootd) is served by the recovery image. */
static void reboot_fastbootd(void) {
    bm_log("[BootMenu] Rebooting to fastbootd...\n");
    write_bcb("boot-fastboot");
    restart2("recovery");
    usleep(300000);
    reboot_cmd(LINUX_REBOOT_CMD_RESTART);
    sysrq_trigger('b');
    hang_forever();
}

static const char *recovery_img_path(void) {
    if (access("/data/setboot/recovery.img", R_OK) == 0) return "/data/setboot/recovery.img";
    if (access("/bmdata/setboot/recovery.img", R_OK) == 0) return "/bmdata/setboot/recovery.img";
    return NULL;
}

/* Show a message and return after a key press or timeout. */
static void wait_dismiss(int ms) {
    int waited = 0;
    while (waited < ms) {
        int tx, ty;
        int in = wait_input(500, &tx, &ty);
        if (in == INPUT_SELECT || in == INPUT_TOUCH) break;
        waited += 500;
    }
}

/* Qualcomm Emergency Download mode (EDL / 9008) */
static void reboot_edl(void) {
    bm_log("[BootMenu] Rebooting to EDL (9008 emergency download)...\n");
    restart2("edl");
    usleep(400000);
    restart2("emergency");
    usleep(400000);
    restart2("9008");
    usleep(400000);
    /* Some Qualcomm kernels expose an EDL restart node */
    int fd = open("/sys/class/android_usb/android0/boot_mode", O_WRONLY);
    if (fd >= 0) { write(fd, "edl", 3); close(fd); }
    bm_log("[BootMenu] EDL reboot not honored by kernel; falling back to fastboot\n");
    reboot_fastboot();
    hang_forever();
}

static void reboot_system(void) {
    bm_log("[BootMenu] Normal reboot (back to BootMenu on boot partition)...\n");
    clear_bcb();
    reboot_cmd(LINUX_REBOOT_CMD_RESTART);
    usleep(300000);
    restart2("");
    sysrq_trigger('b');
    hang_forever();
}

static void power_off(void) {
    bm_log("[BootMenu] Powering off...\n");
    reboot_cmd(LINUX_REBOOT_CMD_POWER_OFF);
    usleep(300000);
    restart2("poweroff");
    usleep(300000);
    sysrq_trigger('o');
    hang_forever();
}

/* Execute the selected menu entry (ROM flash or built-in action) */
static void activate_entry(int idx) {
    boot_entry_t *ent = &entries[idx];
    bm_log("[BootMenu] Activate idx=%d type=%d name='%s'\n", idx, ent->type, ent->name);
    switch (ent->type) {
        case ITEM_RECOVERY:
            /* Not reached from main: ITEM_RECOVERY exits the menu (see activate:).
             * Kept here only as a defensive fallback. */
            fb_close(); close_input_devices();
            reboot_recovery();
            break;
        case ITEM_FASTBOOT:
            fb_close(); close_input_devices();
            reboot_fastboot();
            break;
        case ITEM_FASTBOOTD:
            fb_close(); close_input_devices();
            reboot_fastbootd();
            break;
        case ITEM_EDL:
            fb_close(); close_input_devices();
            reboot_edl();
            break;
        case ITEM_REBOOT:
            fb_close(); close_input_devices();
            reboot_system();
            break;
        case ITEM_POWEROFF:
            fb_close(); close_input_devices();
            power_off();
            break;
        case ITEM_CHARGE:
            /* Power down; the kernel then boots the charger UI when plugged in */
            fb_close(); close_input_devices();
            power_off();
            break;
        case ITEM_ROM:
        default:
            break; /* handled by caller (flash flow) */
    }
}

/* Back-compat name used by the flash flow */
static void do_reboot(void) { reboot_recovery(); }

/* ============ Menu rendering ============ */
/* Menu item geometry (dynamic: unlimited entries, scrollable list) */
typedef struct { int header; int item; int y; int h; } row_t;
static row_t *menu_rows = NULL;
static int menu_rows_cap = 0;
static int menu_row_count = 0;
static int menu_max_visible = 1;   /* max item rows that fit on one screen */
static int menu_total_rows = 1;    /* total global rows incl. section header */
static int scroll_top = 0;         /* first visible global row index */
static int menu_item_height = 64;
static int menu_item_width = 0;
static int menu_x = 0;
static int menu_y = 0;
static int menu_gap = 12;
static int menu_header_h = 44;

static void ensure_rows_cap(int need) {
    if (need <= menu_rows_cap) return;
    int nc = menu_rows_cap ? menu_rows_cap : 24;
    while (nc < need) nc *= 2;
    row_t *np = realloc(menu_rows, (size_t)nc * sizeof(row_t));
    if (!np) return;
    menu_rows = np;
    menu_rows_cap = nc;
}

/* Global row index of an entry (the section header occupies the slot at rom_count) */
static int row_of(int item) {
    if (rom_count > 0 && rom_count < entry_count && item >= rom_count) return item + 1;
    return item;
}

/* Map a global row index to an item index, or -1 for the section header */
static int item_of_row(int r) {
    if (rom_count > 0 && rom_count < entry_count) {
        if (r == rom_count) return -1;
        if (r > rom_count) return r - 1;
    }
    return r;
}

/* Build the row descriptors for the visible window starting at scroll_top */
static void build_visible_rows(int start_y) {
    int scrolling = (menu_total_rows > menu_max_visible);
    int visible = scrolling ? menu_max_visible : menu_total_rows;
    ensure_rows_cap(menu_max_visible + 2);
    menu_row_count = 0;
    int y = start_y;
    for (int i = 0; i < visible; i++) {
        int gr = scroll_top + i;
        if (gr >= menu_total_rows) break;
        int item = item_of_row(gr);
        if (item < 0) {
            menu_rows[menu_row_count].header = 1;
            menu_rows[menu_row_count].item = -1;
            menu_rows[menu_row_count].y = y;
            menu_rows[menu_row_count].h = menu_header_h;
            menu_row_count++;
            y += menu_header_h;
            continue;
        }
        menu_rows[menu_row_count].header = 0;
        menu_rows[menu_row_count].item = item;
        menu_rows[menu_row_count].y = y;
        menu_rows[menu_row_count].h = menu_item_height;
        menu_row_count++;
        y += menu_item_height + menu_gap;
    }
}

/* Keep the selection visible, then keep scroll_top in range */
static void clamp_scroll(void) {
    if (entry_count <= 0) { scroll_top = 0; return; }
    int max_vis = menu_max_visible;
    int srow = row_of(selected);
    if (menu_total_rows <= max_vis) { scroll_top = 0; return; }
    if (srow < scroll_top) scroll_top = srow;
    else if (srow >= scroll_top + max_vis) scroll_top = srow - max_vis + 1;
    if (scroll_top < 0) scroll_top = 0;
    if (scroll_top + max_vis > menu_total_rows)
        scroll_top = menu_total_rows - max_vis;
    if (scroll_top < 0) scroll_top = 0;
    build_visible_rows(menu_y);
}

static void calc_menu_layout(void) {
    menu_item_width = fb_width * 3 / 4;
    if (menu_item_width > 820) menu_item_width = 820;
    menu_x = (fb_width - menu_item_width) / 2;
    int top_reserve = 190, bottom_reserve = 140;
    int avail = fb_height - top_reserve - bottom_reserve;
    menu_total_rows = entry_count + ((rom_count > 0 && rom_count < entry_count) ? 1 : 0);
    int n = entry_count > 0 ? entry_count : 1;
    /* Row height: fit all if possible, clamped to a readable range */
    int h = (avail - menu_header_h - n * menu_gap) / n;
    if (h > 112) h = 112;
    if (h < 56) h = 56;
    menu_item_height = h;
    menu_max_visible = (avail - menu_header_h) / (h + menu_gap);
    if (menu_max_visible < 1) menu_max_visible = 1;
    /* Determine layout mode */
    int scrolling = (menu_total_rows > menu_max_visible);
    int start_y;
    if (scrolling) {
        /* Scroll mode: fixed row height, list starts at the top reserve */
        start_y = top_reserve;
        menu_y = start_y;
        clamp_scroll();
    } else {
        scroll_top = 0;
        /* Fit mode: vertically center the whole block */
        int total_h = menu_header_h + n * (h + menu_gap);
        start_y = top_reserve + (avail - total_h) / 2;
        if (start_y < top_reserve) start_y = top_reserve;
        menu_y = start_y;
        build_visible_rows(start_y);
    }
}

/* Map a touch point to an item index, or -1 */
static int item_at_xy(int tx, int ty) {
    for (int r = 0; r < menu_row_count; r++) {
        if (menu_rows[r].header) continue;
        int y = menu_rows[r].y, h = menu_rows[r].h;
        if (ty >= y && ty <= y + h && tx >= menu_x && tx <= menu_x + menu_item_width)
            return menu_rows[r].item;
    }
    return -1;
}

static void menu_panel(int x, int y, int w, int h, unsigned int solid, int alpha) {
    if (bg_buf) fill_rect_alpha(x, y, w, h, solid, alpha);
    else        fill_rect(x, y, w, h, solid);
}

/* ==================== v1.0 glass home screen ==================== */

#define CARD_ROM    0
#define CARD_ADV    1
#define CARD_ACTION 2
#define CARD_BACK   3

typedef struct { int x, y, w, h, item, kind; } gcard_t;

static gcard_t gcards[40];
static int gcard_count;
static int g_adv_open;
static int g_scroll;
static int g_btn_x, g_btn_y, g_btn_w, g_btn_h;
static int g_adv_y, g_adv_h;
static int g_card_h;
static int g_vis_rows, g_total_rows;

static void render_menu_classic(int cd_remaining);

static int collect_actions(int *out, int cap) {
    int n = 0;
    for (int i = 0; i < entry_count && n < cap; i++)
        if (entries[i].type != ITEM_ROM && entries[i].type != ITEM_DEMO) out[n++] = i;
    return n;
}

static void px_grid_layout(void);
static void px_set_icon_sz(int s);
static void px_set_bar_icon_sz(int s);

/* Pixel style list: one wide row per item, no launch button, panel row pinned to the bottom. */
static void px_grid_layout(void) {
    gcard_count = 0;
    int W = fb_width, H = fb_height;
    int pad = W * 56 / 1000;
    int gap = H * 18 / 1000;
    int cw = W - pad * 2;
    g_btn_x = pad; g_btn_y = H + 8; g_btn_w = cw; g_btn_h = 0;
    int area_top = H * 118 / 1000;
    int adv_h_base = H * 70 / 1000;

    int idxs[36], n = 0;
    if (g_adv_open) {
        int act[36];
        int na = collect_actions(act, 32);
        for (int i = 0; i < na && n < 36; i++) idxs[n++] = act[i];
    } else {
        for (int i = 0; i < entry_count && n < 36; i++)
            if (entries[i].type == ITEM_ROM || entries[i].type == ITEM_DEMO)
                idxs[n++] = i;
    }

    g_total_rows = n;
    g_vis_rows = n;
    g_scroll = 0;
    int rows = n < 1 ? 1 : n;
    int ch = 0, isz = 0;
    /* Two passes: the icon size fixes the bottom bar height, which feeds back into row height. */
    for (int pass = 0; pass < 2; pass++) {
        int avail = g_adv_y - gap - area_top;
        if (avail < 100) avail = 100;
        ch = (avail - gap * (rows - 1)) / rows;
        if (ch > H * 186 / 1000) ch = H * 186 / 1000;
        if (ch < H * 90 / 1000) ch = H * 90 / 1000;
        isz = ch * 46 / 100;
        if (isz > cw * 30 / 100) isz = cw * 30 / 100;
        if (isz < 40) isz = 40;
        g_adv_h = adv_h_base;
        g_adv_y = H - H * 18 / 1000 - g_adv_h;
    }
    px_set_icon_sz(isz);
    px_set_bar_icon_sz(g_adv_h * 40 / 100 < 56 ? 56 : g_adv_h * 40 / 100);
    g_card_h = ch;

    int avail = g_adv_y - gap - area_top;
    if (avail < 100) avail = 100;
    int block = rows * ch + gap * (rows - 1);
    int y0 = area_top + (avail - block) / 2;
    for (int i = 0; i < n; i++) {
        gcard_t *c = &gcards[gcard_count++];
        c->x = pad;
        c->y = y0 + i * (ch + gap);
        c->w = cw; c->h = ch;
        c->item = idxs[i];
        c->kind = CARD_ROM;
    }
    gcard_t *adv = &gcards[gcard_count++];
    adv->x = pad; adv->y = g_adv_y; adv->w = W - pad * 2; adv->h = g_adv_h;
    adv->item = -1; adv->kind = g_adv_open ? CARD_BACK : CARD_ADV;
}

static void glass_layout(void) {
    if (ui_style == STYLE_PIXEL) { px_grid_layout(); return; }
    gcard_count = 0;
    int W = fb_width, H = fb_height;
    int is_px = (ui_style == STYLE_PIXEL);
    int pad = is_px ? W * 56 / 1000 : W * 48 / 1000;
    int cw = W - pad * 2;
    int area_top = is_px ? H * 205 / 1000 : H * 272 / 1000;
    int btn_h = is_px ? 0 : H * 70 / 1000;
    int btn_y = is_px ? H + 8 : H - H * 186 / 1000;
    g_btn_x = pad; g_btn_y = btn_y; g_btn_w = cw; g_btn_h = btn_h;
    g_adv_h = is_px ? H * 56 / 1000 : H * 60 / 1000;
    g_adv_y = is_px ? H - H * 16 / 1000 - g_adv_h : btn_y - H * 20 / 1000 - g_adv_h;
    int adv_y = (g_adv_open && !is_px) ? btn_y : g_adv_y;
    int adv_h = (g_adv_open && !is_px) ? btn_h : g_adv_h;
    int area_bot = adv_y - H * 14 / 1000;
    if (is_px) {
        area_top = H * 205 / 1000;
    } else if (g_adv_open) area_top = H * 250 / 1000;

    int idxs[36], n = 0;
    if (g_adv_open) {
        int act[36];
        int na = collect_actions(act, 32);
        for (int i = 0; i < na; i++) idxs[n++] = act[i];
    } else {
        for (int i = 0; i < entry_count && n < 36; i++)
            if (entries[i].type == ITEM_ROM || entries[i].type == ITEM_DEMO) idxs[n++] = i;
    }

    int gap = is_px ? H * 16 / 1000 : H * 12 / 1000;
    int avail = area_bot - area_top;
    if (avail < 100) avail = 100;
    g_total_rows = n;
    if (n < 1) {
        g_card_h = H * 100 / 1000;
        g_vis_rows = 0;
        g_scroll = 0;
        gcard_t *adv0 = &gcards[gcard_count++];
        adv0->x = pad; adv0->y = adv_y; adv0->w = cw; adv0->h = adv_h;
        adv0->item = -1; adv0->kind = g_adv_open ? CARD_BACK : CARD_ADV;
        return;
    }

    int hh = (avail - gap * (n - 1)) / n;
    int vis = n;
    if (hh < H * 64 / 1000) {
        hh = H * 72 / 1000;
        vis = (avail + gap) / (hh + gap);
        if (vis < 1) vis = 1;
        if (vis > n) vis = n;
    }
    if (hh > (is_px ? H * 175 / 1000 : H * 120 / 1000))
        hh = is_px ? H * 175 / 1000 : H * 120 / 1000;
    g_card_h = hh;
    g_vis_rows = vis;

    int sel_pos = 0;
    for (int i = 0; i < n; i++) if (idxs[i] == selected) sel_pos = i;
    if (vis < n) {
        if (sel_pos < g_scroll) g_scroll = sel_pos;
        if (sel_pos >= g_scroll + vis) g_scroll = sel_pos - vis + 1;
        if (g_scroll > n - vis) g_scroll = n - vis;
        if (g_scroll < 0) g_scroll = 0;
    } else g_scroll = 0;

    int block = vis * (hh + gap) - gap;
    int y0 = area_top + (avail - block) / 2;
    if (y0 < area_top) y0 = area_top;
    for (int s = 0; s < vis && g_scroll + s < n; s++) {
        gcard_t *c = &gcards[gcard_count++];
        c->x = pad; c->y = y0 + s * (hh + gap); c->w = cw; c->h = hh;
        c->item = idxs[g_scroll + s]; c->kind = CARD_ROM;
    }
    gcard_t *adv = &gcards[gcard_count++];
    adv->x = pad; adv->y = adv_y; adv->w = cw; adv->h = adv_h;
    adv->item = -1; adv->kind = g_adv_open ? CARD_BACK : CARD_ADV;
}

/* Touch hit test for the glass layout: returns item index, or -2 for the
 * bottom button, -1 for nothing, -3 advanced card, -4 back card */
static int glass_hit(int tx, int ty) {
    if (!g_adv_open && ty >= g_btn_y && ty <= g_btn_y + g_btn_h &&
        tx >= g_btn_x && tx <= g_btn_x + g_btn_w) return -2;
    for (int i = 0; i < gcard_count; i++) {
        gcard_t *c = &gcards[i];
        if (tx >= c->x && tx <= c->x + c->w && ty >= c->y && ty <= c->y + c->h) {
            if (c->kind == CARD_ROM) return c->item;
            if (c->kind == CARD_ADV) return -3;
            if (c->kind == CARD_BACK) return -4;
        }
    }
    return -1;
}

#include "ui_pixel.h"

static void draw_check(int cx, int cy, int s, unsigned int color) {
    int t = s / 6; if (t < 2) t = 2;
    thick_line(cx - s / 2, cy - s / 10, cx - s / 8, cy + s / 3, t, color, 255);
    thick_line(cx - s / 8, cy + s / 3, cx + s / 2, cy - s / 3, t, color, 255);
}

static void draw_chevron(int cx, int cy, int s, unsigned int color, int dir) {
    int t = s / 7; if (t < 2) t = 2;
    if (dir >= 0) {
        thick_line(cx - s / 2, cy - s / 2, cx + s / 2, cy, t, color, 255);
        thick_line(cx + s / 2, cy, cx - s / 2, cy + s / 2, t, color, 255);
    } else {
        thick_line(cx + s / 2, cy - s / 2, cx - s / 2, cy, t, color, 255);
        thick_line(cx - s / 2, cy, cx + s / 2, cy + s / 2, t, color, 255);
    }
}

static void draw_gear(int cx, int cy, int r, unsigned int color, int alpha) {
    for (int i = 0; i < 8; i++) {
        double a = i * 3.14159265358979 / 4.0;
        int bx = cx + (int)(cos(a) * (r * 72 / 100));
        int by = cy + (int)(sin(a) * (r * 72 / 100));
        int sz = r / 3; if (sz < 3) sz = 3;
        rrect(bx - sz / 2, by - sz / 2, sz, sz, sz / 4, color, alpha);
    }
    draw_arc(cx, cy, r * 66 / 100, r / 7, 0, 360, color, alpha);
    draw_arc(cx, cy, r * 34 / 100, r / 9, 0, 360, color, alpha);
}

static void draw_power_glyph(int cx, int cy, int r, unsigned int color) {
    draw_arc(cx, cy, r * 70 / 100, r / 10, -60, 240, color, 255);
    thick_line(cx, cy - r, cx, cy - r / 3, r / 5, color, 255);
}

static void glass_battery(int right, int y) {
    int w = fb_width * 62 / 1000, h = w * 45 / 100;
    int x = right - w - 10;
    int pctv = battery_pct; if (pctv < 0) pctv = 0; if (pctv > 100) pctv = 100;
    if (battery_pct >= 0) {
        char pb[12];
        if (battery_charging) snprintf(pb, sizeof(pb), "%d%%+", pctv);
        else                  snprintf(pb, sizeof(pb), "%d%%", pctv);
        int fpx = h * 96 / 100;
        int tw = ui_text_w(pb, fpx);
        ui_text(x - tw - h * 26 / 100, y + (h - fpx) / 2, pb,
                pctv <= 20 ? 0xe85c4b : G_TEXT_DIM, fpx);
    }
    rrect_stroke(x, y, w, h, h / 3, G_TEXT_DIM, 2, 220);
    fill_rect(x + w + 4, y + h / 3, 6, h / 3, G_TEXT_DIM);
    int pct = battery_pct;
    if (pct < 0) pct = 0; if (pct > 100) pct = 100;
    int iw = (w - 8) * pct / 100;
    if (iw > 0)
        rrect(x + 4, y + 4, iw, h - 8, (h - 8) / 3,
              pct <= 20 ? 0xe85c4b : (battery_charging ? G_OK : T_hi), 255);
    if (battery_charging) {
        /* "+" badge inside the cell so plugged-in state is unmistakable */
        int gx = x + w / 2, gy = y + h / 2;
        int arm = h * 26 / 100, th = h * 9 / 100;
        if (th < 3) th = 3;
        fill_rect(gx - arm, gy - th / 2, arm * 2, th, 0xffffff);
        fill_rect(gx - th / 2, gy - arm, th, arm * 2, 0xffffff);
    }
}

static void rrect_blur(int x, int y, int w, int h, int r, int white_a);

static void glass_card(gcard_t *c) {
    int r = c->h * 20 / 100;
    int sel = (c->kind == CARD_ROM && c->item == selected);
    if (c->kind == CARD_ADV || c->kind == CARD_BACK) sel = 0;
    if (sel) rrect(c->x - 3, c->y - 3, c->w + 6, c->h + 6, r + 3, T_hi, 255);
    rrect_blur(c->x, c->y, c->w, c->h, r, sel ? 238 : 198);
    if (!sel) rrect_stroke(c->x, c->y, c->w, c->h, r, G_CARD_BORDER, 1, 200);

    int isz = c->h * 44 / 100;
    int ix = c->x + c->h * 15 / 100;
    int iy = c->y + (c->h - isz) / 2;

    if (c->kind == CARD_ROM &&
        (entries[c->item].type == ITEM_ROM || entries[c->item].type == ITEM_DEMO)) {
        boot_entry_t *e = &entries[c->item];
        draw_entry_icon(e, ix, iy, isz, 0);
        int px = c->h * 21 / 100;
        if (px < 36) px = 36; if (px > 48) px = 48;
        int tx = ix + isz + c->h * 7 / 100;
        ui_text_fit(tx, c->y + (c->h - px) / 2, e->name, G_TEXT, px,
                    c->x + c->w - tx - c->h * 26 / 100);
        if (sel) {
            int ccx = c->x + c->w - c->h * 30 / 100;
            draw_check(ccx, c->y + c->h / 2, c->h * 22 / 100, T_hi);
        }
    } else if (c->kind == CARD_ADV || c->kind == CARD_BACK) {
        int gs = c->h * 24 / 100;
        if (c->kind == CARD_ADV) {
#if EXIT_ON_ADV
            draw_power_glyph(c->x + c->h * 30 / 100, c->y + c->h / 2, gs, G_TEXT_DIM);
#else
            draw_gear(c->x + c->h * 30 / 100, c->y + c->h / 2, gs, G_TEXT_DIM, 255);
#endif
        } else {
            draw_chevron(c->x + c->h * 30 / 100, c->y + c->h / 2, gs * 2 / 3, G_TEXT_DIM, -1);
        }
        int px = c->h * 26 / 100; if (px < 32) px = 32;
        int tx = c->x + c->h * 62 / 100;
        ui_text(tx, c->y + (c->h - px) / 2,
                c->kind == CARD_ADV ? (EXIT_ON_ADV ? "退出菜单" : "高级选项") : "返回",
                G_TEXT, px);
        /* the back card already has a leading chevron; a trailing one is noise */
    } else {
        /* CARD_ACTION: power actions get a letter tile */
        boot_entry_t *e = &entries[c->item];
        rrect(ix, iy, isz, isz, isz * 15 / 100,
              e->type == ITEM_POWEROFF || e->type == ITEM_CHARGE ? 0xeef2fa : T_accent_soft, 255);
        char letter[4] = {0};
        switch (e->type) {
        case ITEM_RECOVERY: letter[0] = 'R'; break;
        case ITEM_FASTBOOT: letter[0] = 'F'; break;
        case ITEM_FASTBOOTD: letter[0] = 'F'; break;
        case ITEM_EDL:      letter[0] = 'E'; break;
        case ITEM_REBOOT:   letter[0] = 'B'; break;
        case ITEM_POWEROFF: letter[0] = 'P'; break;
        case ITEM_CHARGE:   letter[0] = 'C'; break;
        default:            letter[0] = '?'; break;
        }
        int lpx = isz * 44 / 100;
        ui_text_centered(ix + isz / 2, iy + (isz - lpx) / 2, letter, T_hi, lpx);
        int px = c->h * 22 / 100; if (px < 32) px = 32; if (px > 56) px = 56;
        int tx = ix + isz + c->h * 7 / 100;
        ui_text_fit(tx, c->y + (c->h - px) / 2, e->name, G_TEXT, px,
                    c->x + c->w - tx - c->h * 26 / 100);
    }
}

/* ---- dirty-region refresh: repaint only the cards whose state changed ---- */
static int card_index_for_sel(int sel) {
    for (int i = 0; i < gcard_count; i++)
        if (gcards[i].kind == CARD_ROM && gcards[i].item == sel) return i;
    return -1;
}

static void blit_bg_rect(int x, int y, int w, int h) {
    if (!glass_bg || !canvas) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fb_width) w = fb_width - x;
    if (y + h > fb_height) h = fb_height - y;
    if (w <= 0 || h <= 0) return;
    int swap = !display_is_drm;
    for (int jj = 0; jj < h; jj++) {
        const unsigned char *src = glass_bg + ((size_t)(y + jj) * fb_width + x) * 3;
        unsigned char *dst = fb_mem + (size_t)(y + jj) * fb_line_length + (size_t)x * 4;
        if (swap) {
            for (int ii = 0; ii < w; ii++) {
                dst[ii*4] = src[ii*3+2]; dst[ii*4+1] = src[ii*3+1];
                dst[ii*4+2] = src[ii*3]; dst[ii*4+3] = 0xFF;
            }
        } else {
            for (int ii = 0; ii < w; ii++) {
                dst[ii*4] = src[ii*3]; dst[ii*4+1] = src[ii*3+1];
                dst[ii*4+2] = src[ii*3+2]; dst[ii*4+3] = 0xFF;
            }
        }
    }
}

static void patch_card(int idx) {
    if (idx < 0 || idx >= gcard_count) return;
    gcard_t *c = &gcards[idx];
    int pad = 8;
    blit_bg_rect(c->x - pad, c->y - pad, c->w + pad * 2, c->h + pad * 2);
    glass_card(c);
}

/* Repaint only the two cards that changed selection. Returns 0 when that
   is not safe (no canvas, bg image in use, card scrolled off screen) so the
   caller can fall back to a full render. */
static int patch_selection(int old_sel, int new_sel) {
    if (!canvas || ui_style != STYLE_GLASS || bg_buf) return 0;
    int a = card_index_for_sel(old_sel);
    int b = card_index_for_sel(new_sel);
    if (b < 0) return 0;
    if (a >= 0 && a != b) patch_card(a);
    if (a != b) patch_card(b);
    drm_flush();
    return 1;
}


static void render_glass(int cd) {
    draw_background();
    glass_layout();
    int W = fb_width, H = fb_height;
    int cap_px = W * 25 / 1000; if (cap_px < 18) cap_px = 18;
    int cap_y = H * 118 / 1000;
    int title_px = W * 76 / 1000;
    int sub_px = W * 24 / 1000;

    ui_text_spaced(W / 2, cap_y, g_adv_open ? "POWER OPTIONS" : "TRIPLE BOOT",
                   G_TEXT_DIM, cap_px, cap_px / 3);
    ui_text_centered(W / 2, cap_y + cap_px + H * 12 / 1000,
                     g_adv_open ? "高级选项" : "选择启动系统", G_TEXT, title_px);

    char sub[256];
    if (test_mode) {
        if (test_mode_reason == 1) snprintf(sub, sizeof(sub), "演示模式 | 未找到配置文件");
        else                       snprintf(sub, sizeof(sub), "测试模式 | 点按不刷写");
    } else if (g_adv_open) {
        snprintf(sub, sizeof(sub), "电源动作 | 点按执行");
    } else {
        snprintf(sub, sizeof(sub), "%d 个系统 | 音量键或滑动切换", rom_count);
    }
    ui_text_centered(W / 2, cap_y + cap_px + H * 12 / 1000 + title_px + H * 18 / 1000,
                     sub, G_TEXT_DIM, sub_px);

    glass_battery(W - W * 48 / 1000, H * 55 / 1000);

    for (int i = 0; i < gcard_count; i++) glass_card(&gcards[i]);

    /* scroll hints */
    if (g_scroll > 0 && !g_adv_open)
        draw_chevron(W / 2, gcards[0].y - H * 12 / 1000, 26, T_hi, -1);
    if (!g_adv_open && g_total_rows > 0 && g_vis_rows > 0 &&
        g_scroll + g_vis_rows < g_total_rows && gcards[g_vis_rows - 1].kind == CARD_ROM)
        draw_chevron(W / 2, gcards[g_vis_rows - 1].y + g_card_h + H * 5 / 1000, 26, T_hi, 1);

    /* launch button (hidden while the advanced panel is open) */
    int bh = g_btn_h, by = g_btn_y;
    if (!g_adv_open) rrect(g_btn_x, by, g_btn_w, bh, bh / 2, T_hi, 255);
    char lbl[192];
    if (g_adv_open) snprintf(lbl, sizeof(lbl), "返回");
    else if (selected >= 0 && selected < entry_count && entries[selected].valid)
        snprintf(lbl, sizeof(lbl), "启动 %s", entries[selected].name);
    else snprintf(lbl, sizeof(lbl), "启动");
    int bpx = bh * 30 / 100; if (bpx < 34) bpx = 34; if (bpx > 52) bpx = 52;
    while (bpx > 30 && ui_text_w(lbl, bpx) > g_btn_w - W * 12 / 100) bpx -= 2;
    if (!g_adv_open) ui_text_centered(W / 2, by + (bh - bpx) / 2, lbl, 0xffffff, bpx);

    if (cd >= 0 && cfg_timeout > 0 && !g_adv_open) {
        double frac = (double)cd / cfg_timeout;
        if (frac < 0) frac = 0; if (frac > 1) frac = 1;
        int fw = (int)(g_btn_w * frac);
        if (fw > 0) rrect(g_btn_x, by, fw, bh, bh / 2, 0xffffff, 60);
    }

    /* footer */
    int fy = by + bh + H * 24 / 1000;
    if (cd >= 0 && default_item_idx >= 0 && default_item_idx < entry_count && !g_adv_open) {
        char cds[192];
        snprintf(cds, sizeof(cds), "默认 %d 秒后启动 %s", cd, entries[default_item_idx].name);
        ui_text_centered(W / 2, fy, cds, T_hi, W * 27 / 1000);
        fy += W * 32 / 1000;
    }
    ui_text_centered(W / 2, fy,
                     g_adv_open ? "点按执行 | 滑动返回"
                                : (test_mode ? "测试模式 | 点按不刷写" : "触屏或按键操作"),
                     G_TEXT_DIM, W * 26 / 1000);
    char foot[96];
    snprintf(foot, sizeof(foot), "BootMenu v%s | by半杯苏打", BOOTMENU_VERSION);
    ui_text_centered(W / 2, fy + H * 40 / 1000, foot, G_TEXT_DIM, W * 23 / 1000);
        if (cfg_debug) {
        char dbg[200];
        snprintf(dbg, sizeof(dbg), "T %d,%d hit %d sel %d bat %d chg %d src %d max %dx%d",
                 touch_x, touch_y, glass_hit(touch_x, touch_y), selected,
                 battery_pct, battery_charging, battery_src,
                 touch_abs_max_x, touch_abs_max_y);
        fill_rect_alpha(0, 0, fb_width, 56, 0x101218, 210);
        ui_text(16, 14, dbg, 0x39d0ff, 26);
    }
drm_flush();
}

static void render_menu(int cd_remaining) {
    if (ui_style == STYLE_GLASS) render_glass(cd_remaining);
    else if (ui_style == STYLE_PIXEL) render_pixel(cd_remaining);
    else render_menu_classic(cd_remaining);
}

static void render_menu_classic(int cd_remaining) {
    draw_background();
    /* Title */
    char title[64];
    snprintf(title, sizeof(title), "BootMenu v%s  by\xE5\x8D\x8A\xE6\x9D\xAF\xE8\x8B\x8F\xE6\x89\x93", BOOTMENU_VERSION);
    draw_text_centered(fb_width / 2, 56, title, T_title);
    draw_text_centered(fb_width / 2, 92, "Multi-Boot Selector", T_dim);
    /* Battery (top-right); read once via read_battery() in main */
    draw_battery(fb_width - 36, 58);

    /* Countdown / default line */
    int list_top = menu_y;
    if (cd_remaining >= 0 && default_item_idx >= 0 && default_item_idx < rom_count) {
        char cd[160];
        snprintf(cd, sizeof(cd), "\xE9\xBB\x98\xE8\xAE\xA4 %d s  %s",   /* 默认 N s */
                 cd_remaining, entries[default_item_idx].name);
        draw_text_centered(fb_width / 2, 128, cd, T_accent);
        int bar_w = menu_item_width, bar_h = 10;
        int bx = menu_x, by = 150;
        menu_panel(bx, by, bar_w, bar_h, COLOR_PROGRESS_BG, 180);
        double frac = (cfg_timeout > 0) ? (double)cd_remaining / cfg_timeout : 0;
        if (frac < 0) frac = 0; if (frac > 1) frac = 1;
        fill_rect(bx, by, (int)(bar_w * frac), bar_h, T_accent);
        list_top = menu_y + 10;
    } else {
        char sub[64];
        snprintf(sub, sizeof(sub), "%d system(s) + power actions", rom_count);
        draw_text_centered(fb_width / 2, 128, sub, T_dim);
    }
    (void)list_top;

    /* Rows */
    for (int r = 0; r < menu_row_count; r++) {
        if (menu_rows[r].header) {
            int hy = menu_rows[r].y + menu_rows[r].h / 2 - 8;
            const char *htxt = "\xE5\xBC\x95\xE5\xAF\xBC / \xE7\x94\xB5\xE6\xBA\x90"; /* 引导 / 电源 */
            int tw = text_width(htxt);
            int cx = fb_width / 2;
            draw_hline(menu_x, hy + 8, (menu_item_width - tw) / 2 - 24, T_dim);
            draw_hline(cx + tw / 2 + 24, hy + 8, (menu_item_width - tw) / 2 - 24, T_dim);
            draw_text_centered(cx, hy, htxt, T_accent);
            continue;
        }
        int idx = menu_rows[r].item;
        int y = menu_rows[r].y;
        int is_sel = (idx == selected);
        int is_action = (entries[idx].type != ITEM_ROM && entries[idx].type != ITEM_DEMO);
        unsigned int bg_col = is_sel ? T_hi : (is_action ? COLOR_ACTION : T_panel);
        unsigned int txt_col = is_sel ? T_hi_text : T_text;
        unsigned int border_col = is_sel ? T_hi_text : (is_action ? T_accent : T_border);
        menu_panel(menu_x, y, menu_item_width, menu_item_height, bg_col, is_sel ? 220 : 170);
        draw_rect(menu_x, y, menu_item_width, menu_item_height, border_col);
        if (is_sel) fill_rect(menu_x, y, 6, menu_item_height, T_title);

        int ty = y + (menu_item_height - 16) / 2;
        if (!is_action) {
            char num[8];
            snprintf(num, sizeof(num), "%d.", idx + 1);
            draw_text(menu_x + 20, ty, num, is_sel ? T_hi_text : T_dim);
        } else {
            draw_text(menu_x + 20, ty, ">", is_sel ? T_title : T_accent);
        }
        draw_text(menu_x + 60, ty, entries[idx].name, txt_col);

        /* Default badge for ROM entries */
        if (!is_action && idx == default_item_idx) {
            const char *db = "\xE9\xBB\x98\xE8\xAE\xA4"; /* 默认 */
            int dw = text_width(db);
            draw_text(menu_x + menu_item_width - dw - 22, ty, db,
                      is_sel ? T_hi_text : T_title);
        }
    }

    /* Scroll indicators when the list is longer than the screen */
    if (menu_total_rows > menu_max_visible) {
        if (scroll_top > 0)
            draw_text_centered(fb_width / 2, menu_y - 22, "^ more", T_accent);
        int last_y = menu_y;
        for (int r = 0; r < menu_row_count; r++)
            if (menu_rows[r].y + menu_rows[r].h > last_y) last_y = menu_rows[r].y + menu_rows[r].h;
        if (scroll_top + menu_row_count < menu_total_rows)
            draw_text_centered(fb_width / 2, last_y + 6, "v more", T_accent);
    }

    /* Footer instructions */
    int footer_y = fb_height - 92;
    draw_text_centered(fb_width / 2, footer_y,
                       "Vol+/- Navigate      Power / Touch Select", T_dim);
    draw_text_centered(fb_width / 2, footer_y + 24,
                       "Recovery / Fastboot / EDL / Reboot / Poweroff in the list", T_dim);
    draw_text_centered(fb_width / 2, footer_y + 46,
                       "Config: /data/setboot/file.txt", T_dim);
    drm_flush();
}

/* ==================== v1.0 charge screen / boot animation ==================== */

/* Resolve a partition name ("boot", "recovery", ...) to its device node */
static const char *part_dev_path(const char *dst) {
    static char dev[192];
    if (!dst || !dst[0]) dst = "recovery";
    if (!strncmp(dst, "/dev/", 5)) { snprintf(dev, sizeof(dev), "%s", dst); }
    else snprintf(dev, sizeof(dev), "/dev/block/bootdevice/by-name/%s", dst);
    return dev;
}

static void reboot_to_target(const char *t) {
    if (!t || !t[0]) t = "system";
    bm_log("[BootMenu] reboot target: %s\n", t);
    if (!strcmp(t, "recovery"))                            reboot_recovery();
    else if (!strcmp(t, "fastboot") || !strcmp(t, "bootloader")) reboot_fastboot();
    else if (!strcmp(t, "edl") || !strcmp(t, "9008"))      reboot_edl();
    else if (!strcmp(t, "poweroff") || !strcmp(t, "off"))  power_off();
    else                                                    reboot_system();
    hang_forever();
}

static void add_demo_entry(const char *name, int kind) {
    ensure_entry_cap(entry_count + 1);
    boot_entry_t *e = &entries[entry_count];
    memset(e, 0, sizeof(*e));
    strncpy(e->name, name, MAX_NAME_LEN - 1);
    snprintf(e->icon, MAX_PATH_LEN - 1, "demo:%d", kind);
    e->type = ITEM_DEMO;
    e->valid = 1;
    entry_count++;
}

static void setup_demo_entries(void) {
    entry_count = 0;
    rom_count = 0;
    add_demo_entry("Android", 0);
    add_demo_entry("Windows", 1);
    add_demo_entry("Linux", 2);
    add_demo_entry("iOS", 3);
    rom_count = 4;
}

/* Off-mode charging screen ("关机充电") */
static void render_charge_screen(void) {
    /* Official-style off-mode charging: pure black, outlined battery, big % */
    int W = fb_width, H = fb_height;
    fill_rect(0, 0, W, H, 0x000000);

    int pct = battery_pct < 0 ? 0 : battery_pct;
    if (pct > 100) pct = 100;
    if (ui_style == STYLE_PIXEL) { px_charge(pct, charge_page_charging); drm_flush(); return; }

    int bw = W * 54 / 100, bh = bw * 44 / 100;
    int cx = W / 2, cy = H * 42 / 100;
    int bx = cx - bw / 2, by = cy - bh / 2;
    int r = bh * 15 / 100;

    /* battery shell */
    rrect_stroke(bx, by, bw, bh, r, 0x5a5f66, 6, 255);
    /* nub */
    rrect(bx + bw + 3, cy - bh * 13 / 100, W * 2 / 100, bh * 26 / 100, W * 1 / 100, 0x54585e, 255);

    /* fill bar, horizontal like the stock charger screen */
    int pad = bh * 6 / 100;
    int inx = bx + pad, iny = by + pad;
    int inw = bw - pad * 2, inh = bh - pad * 2;
    /* empty track so an unfilled cell still reads as a battery */
    rrect(inx, iny, inw, inh, r - pad, 0x1b1f26, 255);
    int fillw = inw * pct / 100;
    unsigned int fg = pct <= 15 ? 0xff453a : 0x32d74b;
    if (fillw > 0) rrect(inx, iny, fillw, inh, r - pad, fg, 255);
    if (pct <= 15) {
        /* keep a faint track so an almost empty cell still reads as a battery */
        rrect_stroke(bx, by, bw, bh, r, 0xff453a, 2, 60);
    }

    /* lightning bolt in the middle -- drawn only while power is actually
       flowing, so unplugging makes it disappear */
    if (charge_page_charging) {
        int sc = bh * 46 / 100;
        unsigned int boltc = (fillw > 0 && pct > 15) ? 0xffffff : fg;
        thick_line(cx + sc / 7, cy - sc / 2, cx - sc / 5, cy + sc / 14, sc / 6, boltc, 255);
        thick_line(cx - sc / 5, cy + sc / 14, cx + sc / 9, cy + sc / 14, sc / 6, boltc, 255);
        thick_line(cx + sc / 9, cy + sc / 14, cx - sc / 7, cy + sc / 2, sc / 6, boltc, 255);
    }

    /* percentage (big face) */
    char pbuf[16];
    snprintf(pbuf, sizeof(pbuf), "%d%%", pct);
    int ppx = W * 96 / 1000;
    ui_text_big_centered(cx, by + bh + H * 44 / 1000, pbuf, 0xffffff, ppx);

    /* state line */
    ui_text_centered(cx, by + bh + H * 44 / 1000 + ppx + H * 22 / 1000,
                     charge_page_charging ? "正在充电" : "请连接电源",
                     0xd3d7dc, W * 30 / 1000);

    ui_text_centered(cx, H * 84 / 100, "长按电源键 3 秒进入启动菜单", 0x8b9098, W * 25 / 1000);
    char foot[96];
    snprintf(foot, sizeof(foot), "BootMenu v%s | by半杯苏打", BOOTMENU_VERSION);
    ui_text_centered(cx, H * 89 / 100, foot, 0x6a6f77, W * 23 / 1000);
    drm_flush();
}

/* Boot animation played right after a system is chosen */
static void play_boot_anim(boot_entry_t *e) {
    if (ui_style == STYLE_PIXEL) { px_boot_anim(e ? e->name : "BootMenu"); return; }
    draw_background();
    int W = fb_width, H = fb_height, cx = W / 2;
    int isz = W * 24 / 100;
    int cy = H * 34 / 100;
    if (e) draw_entry_icon(e, cx - isz / 2, cy - isz / 2, isz, 0);
    else {
        rrect(cx - isz / 2, cy - isz / 2, isz, isz, isz * 15 / 100, T_accent_soft, 255);
    }
    glow_circle(cx, cy, isz * 9 / 10, T_hi, 18);
    int ty = cy + isz / 2 + H * 10 / 100;
    ui_text_centered(cx, ty, "正在加载", G_TEXT, W * 32 / 1000);
    if (e) {
        int nw = ui_text_w(e->name, W * 26 / 1000);
        int nx = (nw > W * 60 / 100) ? (cx - W * 30 / 100) : (cx - nw / 2);
        ui_text_fit(nx, ty + W * 36 / 1000 + H * 7 / 1000, e->name, G_TEXT_DIM, W * 26 / 1000, W * 60 / 100);
    }
    ui_text_spaced(cx, H * 82 / 100, "BOOT MENU V1.0", G_TEXT_DIM, W * 22 / 1000, W * 8 / 1000);

    int rx = cx, ry = ty + W * 36 / 1000 + H * 7 / 1000 + W * 34 / 1000 + H * 34 / 1000;
    int rr = W * 48 / 1000;

#ifdef HOST_TEST
    draw_arc(rx, ry, rr, rr / 8, 30, 170, T_hi, 255);
    draw_arc(rx, ry, rr, rr / 8, 210, 350, T_hi, 90);
    drm_flush();
#else
    unsigned char *snap = malloc(fb_size);
    if (snap) memcpy(snap, fb_mem, fb_size);
    for (int f = 0; f < 20; f++) {
        if (snap) memcpy(fb_mem, snap, fb_size);
        int a0 = f * 24;
        draw_arc(rx, ry, rr, rr / 8, a0, a0 + 140, T_hi, 255);
        draw_arc(rx, ry, rr, rr / 8, a0 + 180, a0 + 320, T_hi, 90);
        drm_flush();
        usleep(38000);
    }
    if (snap) free(snap);
#endif
}

static void render_flash_screen(const char *name, const char *status, int progress) {
    if (ui_style == STYLE_PIXEL) { px_flash(name, status, progress); return; }
    draw_background();
    if (ui_style == STYLE_GLASS) {
        int W = fb_width, H = fb_height, cx = W / 2;
        ui_text_spaced(cx, H * 152 / 1000, "WRITING IMAGE", G_TEXT_DIM, W * 25 / 1000, W * 8 / 1000);
        ui_text_centered(cx, H * 200 / 1000, name, G_TEXT, W * 58 / 1000);
        int cw = W * 78 / 100, chh = H * 12 / 100;
        int bx = (W - cw) / 2, by = H * 42 / 100;
        int r = chh * 12 / 100;
        rrect_shadow(bx, by, cw, chh, r, 10, T_shadow_alpha);
        rrect(bx, by, cw, chh, r, 0xffffff, T_card_alpha);
        rrect_stroke(bx, by, cw, chh, r, G_CARD_BORDER, 1, 200);
        int barw = cw - W * 10 / 100, barh = H * 2 / 100;
        int px0 = bx + (cw - barw) / 2, py0 = by + chh * 58 / 100;
        rrect(px0, py0, barw, barh, barh / 2, G_ACCENT_SOFT, 255);
        if (progress > 0)
            rrect(px0, py0, barw * progress / 100, barh, barh / 2, T_hi, 255);
        char pct[24];
        snprintf(pct, sizeof(pct), "%d%%", progress);
        int pp = W * 52 / 1000;
        ui_text(bx + (cw - ui_text_w(pct, pp)) / 2, by + chh * 20 / 100, pct, T_hi, pp);
        if (status) ui_text_centered(cx, by + chh + W * 62 / 1000, status, G_TEXT_DIM, W * 28 / 1000);
        char foot[96];
        snprintf(foot, sizeof(foot), "BootMenu v%s | by半杯苏打", BOOTMENU_VERSION);
        ui_text_centered(cx, H * 88 / 100, foot, G_TEXT_DIM, W * 23 / 1000);
        drm_flush();
        return;
    }
    draw_text_centered(fb_width / 2, fb_height / 2 - 80, "Flashing Boot Image", T_title);
    draw_text_centered(fb_width / 2, fb_height / 2 - 50, name, T_text);
    /* Progress bar */
    int bar_w = fb_width * 2 / 3;
    int bar_h = 32;
    int bar_x = (fb_width - bar_w) / 2;
    int bar_y = fb_height / 2;
    fill_rect(bar_x, bar_y, bar_w, bar_h, COLOR_PROGRESS_BG);
    if (progress > 0) {
        fill_rect(bar_x, bar_y, bar_w * progress / 100, bar_h, COLOR_PROGRESS_FG);
    }
    draw_rect(bar_x, bar_y, bar_w, bar_h, T_dim);
    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", progress);
    draw_text_centered(fb_width / 2, bar_y + 8, pct, T_hi_text);
    if (status) {
        draw_text_centered(fb_width / 2, bar_y + bar_h + 20, status, T_text);
    }
    drm_flush();
}

static void render_error_screen(const char *msg) {
    if (ui_style == STYLE_PIXEL) { px_error(msg); return; }
    draw_background();
    draw_text_centered(fb_width / 2, fb_height / 2 - 40, "ERROR", COLOR_STATUS_ERR);
    draw_text_centered(fb_width / 2, fb_height / 2, msg, T_text);
    draw_text_centered(fb_width / 2, fb_height / 2 + 40,
                       "Press Power to continue", T_dim);
    drm_flush();
}

/* ============ Main ============ */
#ifndef HOST_TEST
static void power_off(void);

/* charger cable state lives with the battery globals (see charge_cable) */
static int charger_cable_present(void) {
    const char *on[] = { "usb/online", "pc_port/online", "ac/online",
                         "dc/online", "wireless/online" };
    for (unsigned i = 0; i < sizeof(on) / sizeof(on[0]); i++) {
        char pp[160];
        snprintf(pp, sizeof(pp), "/sys/class/power_supply/%s", on[i]);
        if (read_int_file(pp) > 0) return 1;
    }
    return 0;
}

/* DPMS on/off for the connector.  DRM_MODE_DPMS_ON = 0, _OFF = 3. */
static void screen_set_power(int on) {
    if (!display_is_drm || drm_fd < 0 || !drm_dpms_prop) return;
    struct drm_mode_obj_set_property sp;
    memset(&sp, 0, sizeof(sp));
    sp.obj_id = drm_connector_id;
    sp.obj_type = DRM_MODE_OBJECT_CONNECTOR;
    sp.prop_id = drm_dpms_prop;
    sp.value = on ? 0 : 3;
    ioctl(drm_fd, DRM_IOCTL_MODE_OBJ_SETPROPERTY, &sp);
}

static void charge_loop(void) {
    int last_pct = -2, last_chg = -1, drawn = 0;
    int screen_on = 1;
    int unplug_announced = 0;
    long long idle_at = now_ms();
    long long unplug_at = -1;
    while (1) {
        read_battery();
        int cable = charger_cable_present();
        /* charge icon follows the cable; keep the boot-time assumption only
           until the first real reading, so it does not blink at startup */
        if (cable) {
            unplug_at = -1;
            charge_page_charging = 1;
            unplug_announced = 0;
        }
        else {
            charge_page_charging = 0;
            if (unplug_at < 0) unplug_at = now_ms();
        }

        /* unplugged: light the panel up once so the user actually sees the
           bolt vanish and "请连接电源", even if the page had dimmed */
        if (!cable && !unplug_announced) {
            unplug_announced = 1;
            idle_at = now_ms();
            if (!screen_on) { screen_on = 1; screen_set_power(1); }
            drawn = 0;
        }

        if (screen_on && (!drawn || battery_pct != last_pct ||
                          charge_page_charging != last_chg)) {
            render_charge_screen();
            last_pct = battery_pct; last_chg = charge_page_charging; drawn = 1;
        }

        int tx = -1, ty = -1;
        int in = wait_input(150, &tx, &ty);
        if (in != INPUT_NONE) {
            if (!screen_on) {
                screen_on = 1;
                screen_set_power(1);
                drawn = 0;
            }
            idle_at = now_ms();
        }

        /* v1.0: only a 3 second power-key hold opens the boot menu */
        if (power_held_ms() >= 3000) {
            power_down_ms = -1;
            if (!screen_on) screen_set_power(1);
            return;
        }

        /* cable gone for 10 s: power off, like the stock charger */
        if (!cable && unplug_at > 0 && now_ms() - unplug_at >= 10000) {
            bm_log("[BootMenu] charge page: unplugged for 10s, powering off\n");
            screen_set_power(1);
            power_off();
        }

        if (screen_on && cfg_charge_off > 0 &&
            now_ms() - idle_at >= (long long)cfg_charge_off * 1000) {
            screen_set_power(0);
            screen_on = 0;
            bm_log("[BootMenu] charge page: panel off after %d s idle\n", cfg_charge_off);
        }
    }
}


static int move_selection(int dir) {
    int ri[64], n = 0;
    if (g_adv_open) {
        n = collect_actions(ri, 64);
    } else {
        for (int i = 0; i < entry_count && n < 64; i++)
            if (entries[i].type == ITEM_ROM || entries[i].type == ITEM_DEMO) ri[n++] = i;
    }
    if (n < 1) return selected;
    int pos = 0;
    for (int i = 0; i < n; i++) if (ri[i] == selected) pos = i;
    return ri[(pos + dir + n) % n];
}

int main(int argc, char **argv) {
    set_selinux_permissive();
#ifdef FIRST_STAGE_CHARGER
    /* We are /first_stage.sh inside the Android boot ramdisk.  Normal boots
       must fall through untouched, otherwise the phone will not boot. */
    first_stage_mounts();
    {
        char cb0[1024] = {0};
        FILE *cf0 = fopen("/proc/cmdline", "r");
        if (cf0) { if (!fgets(cb0, sizeof(cb0), cf0)) cb0[0] = 0; fclose(cf0); }
        int chg0 = strstr(cb0, "androidboot.mode=charger") ||
                   strstr(cb0, "androidboot.mode=poweroff_charging") ||
                   strstr(cb0, "androidboot.mode=charge") ||
                   strstr(cb0, "bootreason=charger") ||
                   strstr(cb0, "poweroff_charging") ||
                   strstr(cb0, "qcom,charger");
        if (!chg0) return 0;   /* not charging: hand control back to init */
    }
#endif
    bm_log("[BootMenu] Starting BootMenu v%s\n", BOOTMENU_VERSION);
    bm_log("[BootMenu] Device: Redmi K20 Pro (raphael)\n");
    usleep(500000);
    load_ext_font(FONT_PATH);
    bm_log("[BootMenu] Extended font: %d glyphs loaded\n", ext_glyph_count);

    /* Off-mode charging detection: keep this before fb_init so it is logged
     * even when the display never comes up. */
    {
        char cb[1024] = {0};
        FILE *cf = fopen("/proc/cmdline", "r");
        if (cf) {
            if (!fgets(cb, sizeof(cb), cf)) cb[0] = 0;
            fclose(cf);
        }
        bm_log("[BootMenu] cmdline: %.900s\n", cb);
        if (strstr(cb, "androidboot.mode=charger") ||
            strstr(cb, "androidboot.mode=poweroff_charging") ||
            strstr(cb, "androidboot.mode=charge") ||
            strstr(cb, "bootreason=charger") ||
            strstr(cb, "poweroff_charging") ||
            strstr(cb, "qcom,charger"))
            charger_boot = 1;
    }
    if (charger_boot) bm_log("[BootMenu] Off-mode charging detected\n");

    if (fb_init() < 0) {
        bm_log("[BootMenu] FATAL: No framebuffer, exiting to recovery\n");
        return 0;
    }
    open_input_devices();
    bm_log("[BootMenu] %d input devices opened\n", input_count);

    ensure_data_mounted();
    /* Config is optional: no file (or a trailing "test") means test mode */
    int cfg_rc = parse_config(CONFIG_PATH);
    if (cfg_rc < 0) {
        test_mode = 1;
        test_mode_reason = 1;
        bm_log("[BootMenu] No config found, entering test/demo mode\n");
    }
    if (test_mode) setup_demo_entries();
    append_action_items();
    resolve_default();
    bm_log("[BootMenu] %d ROM(s), %d total items, test=%d, default idx=%d timeout=%d\n",
           rom_count, entry_count, test_mode, default_item_idx, cfg_timeout);
    bm_log("[BootMenu] boot.img -> %s, dtbo.img -> %s, reboot -> %s\n",
           cfg_boot_dst, cfg_dtbo_dst, cfg_reboot_to);

    if (cfg_theme_path[0]) load_theme(cfg_theme_path);
    else {
        FILE *tf = fopen(THEME_AUTO_PATH, "r");
        if (tf) { fclose(tf); load_theme(THEME_AUTO_PATH); }
    }

    read_battery();

    if (cfg_force_charge) {
        charger_boot = 1;
        bm_log("[BootMenu] force charge screen requested by config\n");
    }
#ifdef FORCE_CHARGE_PAGE
    /* this binary is installed as /system/bin/charger: the system only execs it
       in off-mode charging, so always land on the charge page */
    charger_boot = 1;
#endif
    if (charger_boot) charge_loop();

    calc_menu_layout();
    selected = (default_item_idx >= 0) ? default_item_idx : 0;
    if (rom_count < 1 && !test_mode) selected = 0;
    clamp_scroll();

    int cd_active = (cfg_timeout > 0 && default_item_idx >= 0 && !test_mode);
    int cd_ms = cfg_timeout * 1000;
    int cd_left = cfg_timeout;
    int last_shown = cd_left;
    bm_log("[BootMenu] countdown active=%d timeout=%d default=%d\n",
           cd_active, cfg_timeout, default_item_idx);
    render_menu(cd_active ? cd_left : -1);

    while (1) {
    menu_again:
        int tx = -1, ty = -1;
        int inp = wait_input(cd_active ? 200 : 400, &tx, &ty);
        if (inp == INPUT_NONE) {
            static int idle_ticks = 0;
            if (++idle_ticks >= 8) {   /* ~3s: refresh battery, repaint on change */
                idle_ticks = 0;
                int p0 = battery_pct, c0 = battery_charging;
                read_battery();
                if (battery_pct != p0 || battery_charging != c0) render_menu(-1);
            }
            if (cd_active) {
                cd_ms -= 200;
                int now = (cd_ms + 99) / 1000;
                if (now < 0) now = 0;
                if (now != last_shown) {
                    cd_left = now;
                    last_shown = now;
                    render_menu(cd_left);
                }
                if (cd_ms <= 0) {
                    bm_log("[BootMenu] Countdown elapsed, booting '%s'\n",
                           entries[default_item_idx].name);
                    selected = default_item_idx;
                    goto activate;
                }
            }
            continue;
        }
        int was_active = cd_active;
        cd_active = 0;
        if (was_active) bm_log("[BootMenu] countdown cancelled by input %d\n", inp);
        switch (inp) {
        case INPUT_VOL_UP:
        case INPUT_VOL_DN: {
            int dir = (inp == INPUT_VOL_UP) ? -1 : 1;
            int old_sel = selected;
            if (ui_style != STYLE_CLASSIC) selected = move_selection(dir);
            else selected = (selected + (dir > 0 ? 1 : -1) + entry_count) % entry_count;
            clamp_scroll();
            if (!patch_selection(old_sel, selected)) render_menu(-1);
            break;
        }
        case INPUT_SELECT:
            if (test_mode) {   /* demo mode never launches anything */
                bm_log("[BootMenu] Test mode: launch blocked\n");
                render_menu(-1);
                break;
            }
            if (g_adv_open && ui_style != STYLE_CLASSIC) { g_adv_open = 0; render_menu(-1); break; }
            goto activate;
        case INPUT_TOUCH_DOWN: {
            if (ui_style != STYLE_CLASSIC && ui_style != STYLE_PIXEL) {
                int hit = glass_hit(tx, ty);
                if (cfg_debug || (hit >= 0 && hit < entry_count && hit != selected)) {
                    int old_sel = selected;
                    if (hit >= 0 && hit < entry_count) selected = hit;
                    if (!patch_selection(old_sel, selected)) render_menu(-1);
                }
            }
            break;
        }
        case INPUT_TOUCH: {
            if (ui_style != STYLE_CLASSIC) {
                if (touch_swipe) {
                    int old_sel = selected;
                    selected = move_selection(touch_swipe_dy < 0 ? 1 : -1);
                    if (!patch_selection(old_sel, selected)) render_menu(-1);
                    break;
                }
                int hx = (gesture_down_x >= 0) ? gesture_down_x : tx;
                int hy = (gesture_down_y >= 0) ? gesture_down_y : ty;
                int hit = glass_hit(hx, hy);
                /* Sheet navigation must work even in test mode, otherwise the
                   bottom card looks dead ("advanced options does nothing"). */
                if (hit == -3) {
#if EXIT_ON_ADV
                    bm_log("[BootMenu] Exit row tapped, leaving the menu\n");
                    fb_close();
                    close_input_devices();
                    return 0;
#else
                    g_adv_open = 1;
                    int act[32], na = collect_actions(act, 32);
                    selected = na ? act[0] : selected;
                    render_menu(-1);
                    break;
#endif
                }
                if (hit == -4 || (hit == -2 && g_adv_open)) {
                    g_adv_open = 0;
                    selected = default_item_idx >= 0 ? default_item_idx : 0;
                    render_menu(-1);
                    break;
                }
                if (hit == -2) {   /* launch button */
                    if (test_mode) {
                        bm_log("[BootMenu] Test mode: launch blocked\n");
                        render_menu(-1);
                        break;
                    }
                    goto activate;
                }
                if (hit >= 0) {
                    if (ui_style == STYLE_PIXEL && hit != selected) {
                        int old_sel = selected;
                        selected = hit;
                        if (!patch_selection(old_sel, selected)) render_menu(-1);
                        break;
                    }
                    selected = hit;
                    if (test_mode) {
                        bm_log("[BootMenu] Test mode: tap hit=%d, launch blocked\n", hit);
                        render_menu(-1);
                        break;
                    }
                    goto activate;
                }
                break;
            }
            int touch_idx = item_at_xy(tx, ty);
            if (touch_idx >= 0) {
                selected = touch_idx;
                if (test_mode) { render_menu(-1); break; }
                goto activate;
            }
            if (was_active) render_menu(-1);
            break;
        }
        default:
            if (was_active) render_menu(-1);
            break;
        }
    }

activate:
    if (entries[selected].type == ITEM_ROM && cfg_direct_name[0] &&
        !strcmp(entries[selected].name, cfg_direct_name)) {
        bm_log("[BootMenu] Direct boot '%s': handing over to init\n", entries[selected].name);
        play_boot_anim(&entries[selected]);
        fb_close();
        close_input_devices();
        usleep(300000);
        return 4;
    }
    if (entries[selected].type == ITEM_RECOVERY ||
        entries[selected].type == ITEM_FASTBOOTD) {
        int fd_mode = entries[selected].type == ITEM_FASTBOOTD;
        const char *title = fd_mode ? "Fastbootd" : "Recovery";
        const char *rimg = recovery_img_path();
        bm_log("[BootMenu] %s selected, exiting to %s\n", title,
               fd_mode ? "fastbootd" : "OrangeFox recovery");
        if (access("/system/bin/recovery", X_OK) != 0) {
            /* Boot partition: the recovery partition may hold another payload
               (Windows UEFI). Put the real recovery image back first. */
            if (!rimg) {
                render_error_screen("No recovery.img found");
                wait_dismiss(8000);
                fb_close();
                close_input_devices();
                return 0;
            }
            char rdev[160];
            snprintf(rdev, sizeof(rdev), "%s", part_dev_path("recovery"));
            bm_log("[BootMenu] Restoring %s to %s\n", rimg, rdev);
            render_flash_screen(title, "Restoring recovery", 10);
            if (flash_file_to_device(rimg, rdev, "recovery.img") < 0) {
                render_error_screen("recovery.img write failed");
                wait_dismiss(8000);
                fb_close();
                close_input_devices();
                return 0;
            }
            render_flash_screen(title, "Rebooting", 100);
            sleep(1);
            fb_close();
            close_input_devices();
            if (fd_mode) reboot_fastbootd();
            reboot_recovery();
            return 0;
        }
        /* Recovery env: the stock recovery binary is here, hand over to init. */
        render_flash_screen(title, "Starting", 100);
        sleep(1);
        fb_close();
        close_input_devices();
        usleep(500000);
        return 0;
    }
    if (entries[selected].type != ITEM_ROM) {
        activate_entry(selected);
        hang_forever();
    }

do_flash: {
    boot_entry_t *ent = &entries[selected];
    const char *bdst = ent->boot_dst[0] ? ent->boot_dst : cfg_boot_dst;
    const char *ddst = ent->dtbo_dst[0] ? ent->dtbo_dst : cfg_dtbo_dst;
    const char *rt   = ent->reboot_to[0] ? ent->reboot_to : cfg_reboot_to;
    char bdev[160], ddev[160], status[256];
    snprintf(bdev, sizeof(bdev), "%s", part_dev_path(bdst));
    snprintf(ddev, sizeof(ddev), "%s", part_dev_path(ddst));
    bm_log("[BootMenu] Selected: '%s' boot=%s -> %s, dtbo=%s -> %s, reboot=%s\n",
           ent->name, ent->boot_img, bdev, ent->dtbo_img, ddev, rt);

    play_boot_anim(ent);

    snprintf(status, sizeof(status), "正在写入 boot.img 到 %s", bdst);
    render_flash_screen(ent->name, status, 0);
    if (flash_boot_image(ent->boot_img, bdev, "boot.img") < 0) {
        snprintf(status, sizeof(status), "写入失败: %s", g_flash_err[0] ? g_flash_err : "unknown");
        render_error_screen(status);
        int waited = 0;
        while (waited < 8000) {
            int tx, ty;
            int in = wait_input(500, &tx, &ty);
            if (in == INPUT_SELECT || in == INPUT_TOUCH) break;
            waited += 500;
        }
        fb_close();
        close_input_devices();
        return 0;
    }
    if (ent->dtbo_img[0]) {
        snprintf(status, sizeof(status), "正在写入 dtbo.img 到 %s", ddst);
        render_flash_screen(ent->name, status, 50);
        if (flash_file_to_device(ent->dtbo_img, ddev, "dtbo.img") < 0) {
            render_error_screen("写入 dtbo.img 失败，请检查镜像");
            int waited = 0;
            while (waited < 8000) {
                int tx, ty;
                int in = wait_input(500, &tx, &ty);
                if (in == INPUT_SELECT || in == INPUT_TOUCH) break;
                waited += 500;
            }
            fb_close();
            close_input_devices();
            return 0;
        }
    }
    snprintf(status, sizeof(status), "写入完成，正在重启到 %s", rt);
    render_flash_screen(ent->name, status, 100);
    sleep(1);
    fb_close();
    close_input_devices();
    reboot_to_target(rt);
    return 0;
}
}
#else
/* ================= HOST UI PREVIEW (not on device) ================= */
static void write_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror("ppm"); return; }
    fprintf(f, "P6\n%d %d\n255\n", fb_width, fb_height);
    for (int y = 0; y < fb_height; y++) {
        unsigned char *row = fb_mem + y * fb_line_length;
        for (int x = 0; x < fb_width; x++)
            fwrite(&row[x*4], 1, 3, f); /* XBGR memory order = R,G,B */
    }
    fclose(f);
}

static char shot_dir[512];

static void shot(const char *name) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s.ppm", shot_dir[0] ? shot_dir : ".", name);
    write_ppm(path);
}

int main(int argc, char **argv) {
    /* args: config.txt [theme.conf] [selected_idx] [out_dir] */
    fb_width = 1080; fb_height = 2340; fb_bpp = 32;
    fb_line_length = fb_width * 4; fb_size = fb_line_length * fb_height;
    fb_mem = calloc(1, fb_size);
    canvas = fb_mem;          /* host preview: canvas == frame so dirty
                                 region refresh can be exercised */
    display_is_drm = 1; drm_fd = -1;
    if (argc > 4) snprintf(shot_dir, sizeof(shot_dir), "%s", argv[4]);
    load_ext_font("/nonexistent/font.hex");

    int rc = (argc > 1) ? parse_config(argv[1]) : -1;
    if (rc < 0) { test_mode = 1; test_mode_reason = 1; }
    if (test_mode) setup_demo_entries();
    append_action_items();
    resolve_default();
    if (argc > 2 && argv[2][0]) load_theme(argv[2]);
    battery_pct = 72; battery_charging = 0;

    selected = 0;
    if (argc > 3 && argv[3][0]) {
        int s2 = atoi(argv[3]);
        if (s2 >= 0 && s2 < entry_count) selected = s2;
    }
    calc_menu_layout();

    render_menu(-1);
    shot("home");
    /* dirty-region test: move selection 0 -> 2 using only two card patches */
    if (getenv("BM_PATCH")) {
        int old_sel = selected;
        selected = 2;
        if (patch_selection(old_sel, selected)) shot("patch");
        else printf("PATCH_FALLBACK\n");
        selected = old_sel;
        render_menu(-1);
    }
    battery_pct = 23; battery_charging = 1;
    render_menu(7);
    shot("home_countdown");

    {
        g_adv_open = 1;
        int act[32], na = collect_actions(act, 32);
        selected = na ? act[0] : selected;
        render_menu(-1);
        shot("advanced");
        g_adv_open = 0;
    }

    selected = (rom_count > 0) ? (rom_count > 1 ? 1 : 0) : 0;
    play_boot_anim(&entries[selected]);
    shot("anim");
    if (getenv("BM_ARC_STRIP")) {
        for (int i = 0; i < 8; i++) {
            char nm[64];
            fill_rect(0, 0, fb_width, fb_height, PX_BG);
            px_spinner_frame(i * 45);
            snprintf(nm, sizeof(nm), "arc%d", i);
            shot(nm);
        }
    }

    render_flash_screen(entries[selected].name, "正在写入 boot.img 到 recovery", 45);
    shot("flash");

    battery_pct = 64; battery_charging = 1;
    render_charge_screen();
    shot("charge");

    printf("HOST_PREVIEW ok: rom=%d total=%d default=%d timeout=%d style=%d test=%d\n",
           rom_count, entry_count, default_item_idx, cfg_timeout, ui_style, test_mode);
    return 0;
}
#endif
