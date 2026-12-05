/* Pre-init wrapper: run the boot menu before Android init.
 *
 * This kernel has no CONFIG_DEVTMPFS, so /dev is a tmpfs we populate from
 * sysfs ourselves (block devices, DRM card, input event nodes).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

static void set_label_like(const char *tmpl, const char *dst) {
    char buf[256];
    ssize_t n = getxattr(tmpl, "security.selinux", buf, sizeof buf);
    if (n > 0) setxattr(dst, "security.selinux", buf, (size_t)n, 0);
}

static int logfd = -1;
static int kmsgfd = -1;
static char logbuf[3072];
static int loglen = 0;

static void logf(const char *fmt, ...) {
    char tmp[256];
    va_list ap0;
    va_start(ap0, fmt);
    int m = vsnprintf(tmp, sizeof tmp, fmt, ap0);
    va_end(ap0);
    if (m > 0) {
        int room = (int)sizeof logbuf - loglen - 1;
        if (m > room) m = room;
        if (m > 0) {
            memcpy(logbuf + loglen, tmp, (size_t)m);
            loglen += m;
            logbuf[loglen] = 0;
        }
    }
    if (logfd < 0 && kmsgfd < 0) return;
    if (m > 0) {
        ssize_t w = 0;
        if (kmsgfd >= 0) w = write(kmsgfd, tmp, (size_t)m);
        if (logfd >= 0) w = write(logfd, tmp, (size_t)m);
        (void)w;
    }
}

static void mkdir_p(const char *p) {
    char buf[300];
    snprintf(buf, sizeof buf, "%s", p);
    for (char *q = buf + 1; *q; q++) {
        if (*q == '/') {
            *q = 0;
            mkdir(buf, 0755);
            *q = '/';
        }
    }
    mkdir(buf, 0755);
}

static int write_str(const char *path, const char *v) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    ssize_t w = write(fd, v, strlen(v));
    close(fd);
    return w < 0 ? -1 : 0;
}

static int read_file(const char *path, char *buf, int len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, (size_t)len - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    return (int)n;
}

static void bl_max_write(void) {
    DIR *d = opendir("/sys/class/backlight");
    if (!d) return;
    struct dirent *e;
    char path[256];
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char mx[32] = "2047";
        snprintf(path, sizeof path, "/sys/class/backlight/%s/max_brightness", e->d_name);
        if (read_file(path, mx, sizeof mx) < 0) snprintf(mx, sizeof mx, "2047");
        snprintf(path, sizeof path, "/sys/class/backlight/%s/brightness", e->d_name);
        write_str(path, mx);
        break;
    }
    closedir(d);
}

/* Create device nodes for every entry in sysdir that owns a "dev" file. */
static int mknod_all(const char *sysdir, const char *outdir, mode_t type) {
    DIR *d = opendir(sysdir);
    if (!d) return 0;
    mkdir_p(outdir);
    int made = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char devpath[256], devbuf[64], node[300];
        snprintf(devpath, sizeof devpath, "%s/%s/dev", sysdir, e->d_name);
        if (read_file(devpath, devbuf, sizeof devbuf) < 0) continue;
        unsigned maj = 0, min = 0;
        if (sscanf(devbuf, "%u:%u", &maj, &min) != 2) continue;
        snprintf(node, sizeof node, "%s/%s", outdir, e->d_name);
        mknod(node, type | 0660, makedev(maj, min));
        made++;
    }
    closedir(d);
    return made;
}

static void add_symlink(const char *part, const char *dev) {
    char l[256];
    snprintf(l, sizeof l, "/dev/block/bootdevice/by-name/%s", part);
    symlink(dev, l);
    snprintf(l, sizeof l, "/dev/block/by-name/%s", part);
    symlink(dev, l);
}

static void link_by_name(void) {
    DIR *d = opendir("/sys/class/block");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char path[256], buf[1024], part[128] = "";
        snprintf(path, sizeof path, "/sys/class/block/%s/uevent", e->d_name);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        ssize_t n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n <= 0) continue;
        buf[n] = 0;
        char *p = strstr(buf, "PARTNAME=");
        if (!p) continue;
        p += 9;
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        snprintf(part, sizeof part, "%s", p);
        if (!part[0]) continue;
        char dev[160];
        snprintf(dev, sizeof dev, "/dev/block/%s", e->d_name);
        add_symlink(part, dev);
    }
    closedir(d);
}

static int wait_path(const char *path, int ms) {
    for (int i = 0; i < ms; i += 100) {
        if (access(path, F_OK) == 0) return 1;
        usleep(100 * 1000);
    }
    return 0;
}

static int copy_file(const char *src, const char *dst) {
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (out < 0) { close(in); return -1; }
    char buf[1 << 16];
    ssize_t n;
    while ((n = read(in, buf, sizeof buf)) > 0) {
        if (write(out, buf, (size_t)n) != n) break;
    }
    close(in);
    close(out);
    return 0;
}

/* Config from the ramdisk: used only when userdata is unreadable. */
static int stage_tmpfs(void) {
    mkdir_p("/data");
    if (mount("tmpfs", "/data", "tmpfs", 0, "size=96m") != 0) return 0;
    mkdir_p("/data/setboot");
    mkdir_p("/data/setboot/windows");
    copy_file("/stage/file.txt", "/data/setboot/file.txt");
    copy_file("/stage/theme.conf", "/data/setboot/theme.conf");
    copy_file("/stage/windows/boot.img", "/data/setboot/windows/boot.img");
    int m = open("/data/.bmdflt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (m >= 0) close(m);
    return 1;
}


/* Resolve a partition to a block node. Some raphael partitions (cache, misc)
 * carry only PARTUUID in uevent, so ueventd creates no by-name link for them. */
static const char *blk(const char *part) {
    static char buf[160];
    snprintf(buf, sizeof buf, "/dev/block/bootdevice/by-name/%s", part);
    if (access(buf, F_OK) == 0) return buf;
    snprintf(buf, sizeof buf, "/dev/block/by-name/%s", part);
    if (access(buf, F_OK) == 0) return buf;
    static const struct { const char *n; const char *d; } fb[] = {
        {"cache", "/dev/block/sda29"},
        {"misc", "/dev/block/sda11"}
    };
    for (unsigned i = 0; i < sizeof fb / sizeof fb[0]; i++)
        if (strcmp(part, fb[i].n) == 0) return fb[i].d;
    return buf;
}

/* Config in the cache partition: /cache/setboot, bind-mounted at /data/setboot. */
/* Detect the filesystem only; unknown layouts are left untouched. */
static const char *fs_probe(const char *dev) {
    int fd = open(dev, O_RDONLY);
    if (fd < 0) return 0;
    unsigned char b[4] = {0, 0, 0, 0};
    const char *t = 0;
    if (pread(fd, b, 2, 1080) == 2 && b[0] == 0x53 && b[1] == 0xEF) {
        t = "ext4";
    } else if (pread(fd, b, 4, 1024) == 4 &&
               b[0] == 0x10 && b[1] == 0x20 && b[2] == 0xf5 && b[3] == 0xf2) {
        t = "f2fs";
    }
    close(fd);
    return t;
}

static int cache_mount(void) {
    const char *dev = blk("cache");
    const char *fs = fs_probe(dev);
    if (!fs) {
        logf("BMW cache fs unknown, left untouched dev=%s\n", dev);
        return 0;
    }
    mkdir_p("/tmp/cache");
    int rc = mount(dev, "/tmp/cache", fs, MS_RDONLY, "");
    if (rc != 0) {
        logf("BMW cache ro mount failed errno=%d\n", errno);
        rc = mount(dev, "/tmp/cache", fs, 0, "");
    }
    if (rc != 0) {
        logf("BMW cache mount failed dev=%s errno=%d\n", dev, errno);
        return 0;
    }
    if (access("/tmp/cache/setboot/file.txt", R_OK) != 0) {
        logf("BMW cache no setboot errno=%d\n", errno);
        umount("/tmp/cache");
        return 0;
    }
    return 1;
}

int main(void) {
#ifdef HANG_TEST
    for (;;) sleep(1);
#endif
    mkdir_p("/dev");
    mount("tmpfs", "/dev", "tmpfs", 0, "mode=0755");
    mkdir_p("/proc");
    mount("proc", "/proc", "proc", 0, "");
    mkdir_p("/sys");
    mount("sysfs", "/sys", "sysfs", 0, "");

    mknod("/dev/null", S_IFCHR | 0666, makedev(1, 3));
    mknod("/dev/zero", S_IFCHR | 0666, makedev(1, 5));
    mknod("/dev/console", S_IFCHR | 0600, makedev(5, 1));
    mknod_all("/sys/class/block", "/dev/block", S_IFBLK);
    mknod_all("/sys/class/drm", "/dev/dri", S_IFCHR);
    mknod_all("/sys/class/input", "/dev/input", S_IFCHR);

    mkdir_p("/dev/block/bootdevice");
    mkdir_p("/dev/block/bootdevice/by-name");
    mkdir_p("/dev/block/by-name");
    link_by_name();

    kmsgfd = open("/dev/kmsg", O_WRONLY);
    bl_max_write();

    int link = access("/dev/block/bootdevice/by-name/userdata", F_OK) == 0;
    int mounted = 0;
    if (link) {
        mkdir_p("/bmdata");
        mounted = mount("/dev/block/bootdevice/by-name/userdata", "/bmdata", "f2fs", 0, "") == 0;
        if (mounted) {
            mkdir_p("/bmdata/local");
            mkdir_p("/bmdata/local/tmp");
            rename("/bmdata/local/tmp/bm_boot.log", "/bmdata/local/tmp/bm_boot.prev.log");
            logfd = open("/bmdata/local/tmp/bm_boot.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (logfd >= 0) {
                fchmod(logfd, 0666);
                set_label_like("/bmdata/local/tmp", "/bmdata/local/tmp/bm_boot.log");
            }
        }
    }

    int cache = cache_mount();
    if (cache && logfd < 0) {
        rename("/tmp/cache/bm_boot.log", "/tmp/cache/bm_boot.prev.log");
        logfd = open("/tmp/cache/bm_boot.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (logfd >= 0) fchmod(logfd, 0666);
    }
    int stage = 0;
    if (cache) {
        mkdir_p("/data");
        mkdir_p("/data/setboot");
        if (mount("/tmp/cache/setboot", "/data/setboot", (const char *)0, MS_BIND, (const void *)0) == 0) stage = 3;
    }
    if (!stage) {
        int real_cfg = mounted && access("/bmdata/setboot/file.txt", R_OK) == 0;
        if (real_cfg) {
            mkdir_p("/data");
            symlink("/bmdata/setboot", "/data/setboot");
            stage = 2;
        } else {
            stage = stage_tmpfs();
        }
    }
    logf("BMW link=%d mount=%d cache=%d stage=%d log=%d\n", link, mounted, cache, stage, logfd >= 0);

    int drm = wait_path("/dev/dri/card0", 6000);
    logf("BMW dri=%d file=%d win=%d\n", drm,
         access("/data/setboot/file.txt", R_OK) == 0,
         access("/data/setboot/windows/boot.img", R_OK) == 0);
    {
        DIR *d = opendir("/data/setboot");
        struct dirent *e;
        logf("BMW dir:");
        if (d) { while ((e = readdir(d))) if (e->d_name[0] != 0x2e) logf(" %s", e->d_name); closedir(d); }
        logf("\n");
        d = opendir("/data/setboot/windows");
        logf("BMW dirwin:");
        if (d) { while ((e = readdir(d))) if (e->d_name[0] != 0x2e) logf(" %s", e->d_name); closedir(d); }
        logf("\n");
    }

    int code = 0;
    if (!link) code = 2;
    else if (!stage) code = 3;
    else if (!drm) code = 4;

    if (code) {
        logf("BMW skip menu code=%d\n", code);
    } else {
        wait_path("/dev/input/event0", 2000);
        pid_t p = fork();
        if (p == 0) {
            if (logfd >= 0) {
                dup2(logfd, 1);
                dup2(logfd, 2);
            } else if (kmsgfd >= 0) {
                dup2(kmsgfd, 1);
                dup2(kmsgfd, 2);
            }
            execl("/bootmenu", "/bootmenu", (char *)0);
            _exit(127);
        }
        if (p < 0) {
            logf("BMW fork failed\n");
        } else {
            int st = 0;
            waitpid(p, &st, 0);
            int rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
            logf("BMW menu rc=%d\n", rc);
        }
    }
    if (logfd >= 0) close(logfd);
    if (kmsgfd >= 0) close(kmsgfd);
    {
        int mfd = open(blk("misc"), O_WRONLY);
        if (mfd >= 0) {
            static const char hdr[] = "BMWLOG1\n";
            if (pwrite(mfd, hdr, sizeof hdr - 1, 4096) >= 0 && loglen > 0)
                pwrite(mfd, logbuf, (size_t)loglen, 4096 + (off_t)(sizeof hdr - 1));
            fsync(mfd);
            close(mfd);
        }
    }

    umount("/data/setboot");
    umount("/tmp/cache");
    umount("/bmdata");
    umount("/data");
    umount("/sys");
    umount("/proc");
    umount("/dev");
    execl("/init.real", "/init", (char *)0);
    return 1;
}
