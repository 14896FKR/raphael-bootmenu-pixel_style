/* Pixel style renderer (theme style=pixel). Included by bootmenu.c. */
#include "ui_font_pixel.h"

#define PX_BG       0x0b0e13
#define PX_CARD     0x151a22
#define PX_CARD_SEL 0x1d2634
#define PX_LINE     0x2b3442
#define PX_TEXT     0xeef3fa
#define PX_DIM      0x7f8a9b
#define PX_WHITE    0xffffff

static const pxglyph_t *px_find(unsigned int cp) {
    int lo = 0, hi = (int)(sizeof(px_index) / sizeof(px_index[0])) - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (px_index[m].cp == cp) return &px_index[m];
        if (px_index[m].cp < cp) lo = m + 1; else hi = m - 1;
    }
    return 0;
}

static int px_char_adv(unsigned int cp, int scale) {
    if (cp == ' ') return 6 * scale;
    const pxglyph_t *g = px_find(cp);
    return (g ? g->adv : 8) * scale;
}

static int px_text_w(const char *s, int scale) {
    const unsigned char *p = (const unsigned char *)s, *end = p + strlen(s);
    int w = 0; unsigned int cp;
    while (p < end) {
        if (utf8_decode(&p, end, &cp) < 0) break;
        w += px_char_adv(cp, scale);
    }
    return w;
}

/* Draw text with the baseline at y. Glyph rows are LSB-first (bit x = pixel x). */
static void px_text(int x, int baseline, const char *s, int scale, unsigned int color) {
    const unsigned char *p = (const unsigned char *)s, *end = p + strlen(s);
    unsigned int cp; int pen = x;
    if (scale < 1) scale = 1;
    while (p < end) {
        if (utf8_decode(&p, end, &cp) < 0) break;
        if (cp == ' ') { pen += 6 * scale; continue; }
        const pxglyph_t *g = px_find(cp);
        if (!g) { pen += 8 * scale; continue; }
        for (int r = 0; r < g->h; r++) {
            unsigned short row = g->rows[r];
            int c = 0;
            while (c < g->w) {
                if (row & (1u << c)) {
                    int run = 1;
                    while (c + run < g->w && (row & (1u << (c + run)))) run++;
                    fill_rect(pen + (g->ox + c) * scale,
                              baseline + (g->oy + r) * scale,
                              run * scale, scale, color);
                    c += run;
                } else c++;
            }
        }
        pen += g->adv * scale;
    }
}

static void px_text_c(int cx, int baseline, const char *s, int scale, unsigned int color) {
    px_text(cx - px_text_w(s, scale) / 2, baseline, s, scale, color);
}

static void px_border(int x, int y, int w, int h, int t, unsigned int color) {
    fill_rect(x, y, w, t, color);
    fill_rect(x, y + h - t, w, t, color);
    fill_rect(x, y, t, h, color);
    fill_rect(x + w - t, y, t, h, color);
}

/* ---- 16x16 pixel icons ---- */
enum { PXIC_WIN, PXIC_ANDROID, PXIC_RECOVERY, PXIC_BOLT, PXIC_BRICK,
       PXIC_RESET, PXIC_POWER, PXIC_GEAR, PXIC_BACK, PXIC_OS, PXIC_COUNT };

static const char *const px_icons[PXIC_COUNT][16] = {
[PXIC_WIN] = {
    "................",
    "................",
    "..RRRRRR.GGGGGG.",
    "..RRRRRR.GGGGGG.",
    "..RRRRRR.GGGGGG.",
    "..RRRRRR.GGGGGG.",
    "..RRRRRR.GGGGGG.",
    "..RRRRRR.GGGGGG.",
    "................",
    "..BBBBBB.YYYYYY.",
    "..BBBBBB.YYYYYY.",
    "..BBBBBB.YYYYYY.",
    "..BBBBBB.YYYYYY.",
    "..BBBBBB.YYYYYY.",
    "..BBBBBB.YYYYYY.",
    "................",
},
[PXIC_ANDROID] = {
    "................",
    "..a..........a..",
    "...a........a...",
    "..aaaaaaaaaaaa..",
    "..aaaaaaaaaaaa..",
    "..aa..aaaa..aa..",
    "..aaaaaaaaaaaa..",
    "..aaaaaaaaaaaa..",
    "................",
    ".aaaaaaaaaaaaaa.",
    "aaaaaaaaaaaaaaaa",
    "aa.aaaaaaaaaa.aa",
    "aa.aaaaaaaaaa.aa",
    ".a..aaaaaaaa..a.",
    "....aaaaaaaa....",
    "................",
},
[PXIC_RECOVERY] = {
    "................",
    "..a..........a..",
    "...a........a...",
    "..aaaaaaaaaaaa..",
    "..aaaaaaaaaaaa..",
    "..aa..aaaa..aa..",
    "..aaaaaaaaaaaa..",
    "..aaaaaaaaaaaa..",
    "................",
    ".aaaaaaaaaaaaaa.",
    "aaaaaaaeeaaaaaaa",
    "aaaaeeeeeeeeaaaa",
    "aaaaaaaeeaaaaaaa",
    ".a..aaaaaaaa..a.",
    "....aaaaaaaa....",
    "................",
},
[PXIC_BOLT] = {
    "................",
    ".......YYY......",
    "......YYY.......",
    ".....YYY........",
    "....YYY.........",
    "...YYYYYYY......",
    "........YYY.....",
    ".......YYY......",
    "......YYY.......",
    ".....YYY........",
    "....YYY.........",
    "...YYY..........",
    "..YYY...........",
    "..YY............",
    "................",
    "................",
},
[PXIC_BRICK] = {
    "................",
    "................",
    "eeeeeeeeeeeeeeee",
    "eeeeeeeeeeeeeeee",
    "eeeeeeeeeeeeeeee",
    "kkkkkkkkkkkkkkkk",
    "eeeeeeeekeeeeeee",
    "eeeeeeeekeeeeeee",
    "eeeeeeeekeeeeeee",
    "kkkkkkkkkkkkkkkk",
    "eeeeekeeeeeeekee",
    "eeeeekeeeeeeekee",
    "eeeeekeeeeeeekee",
    "................",
    "................",
    "................",
},
[PXIC_RESET] = {
    "................",
    "......wwww......",
    "....wwwwww......",
    "...ww...........",
    "..ww......wwww..",
    "..w........www..",
    ".ww.........w...",
    ".ww...........w.",
    ".ww..........ww.",
    ".ww..........ww.",
    "..w..........w..",
    "..ww........ww..",
    "...ww......ww...",
    "....wwwwwwww....",
    "......wwww......",
    "................",
},
[PXIC_POWER] = {
    "................",
    ".......ww.......",
    ".......ww.......",
    ".......ww.......",
    ".....ww..ww.....",
    "....w......w....",
    "...w........w...",
    "...w........w...",
    "...w........w...",
    "....w......w....",
    ".....ww..ww.....",
    "................",
    "................",
    "................",
    "................",
    "................",
},
[PXIC_GEAR] = {
    "................",
    ".....ww..ww.....",
    ".....wwwwww.....",
    "...wwwwwwwwww...",
    "..wwww....wwww..",
    "..www......www..",
    "wwww........wwww",
    "wwww........wwww",
    "..www......www..",
    "..wwww....wwww..",
    "...wwwwwwwwww...",
    ".....wwwwww.....",
    ".....ww..ww.....",
    "................",
    "................",
    "................",
},
[PXIC_BACK] = {
    "................",
    "................",
    ".........w......",
    "........w.......",
    ".......w........",
    "......w.........",
    ".......w........",
    "........w.......",
    ".........w......",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
},
[PXIC_OS] = {
    "................",
    "................",
    "..wwwwwwwwwwww..",
    "..w..........w..",
    "..w..........w..",
    "..w..........w..",
    "..w..........w..",
    "..w..........w..",
    "..w..........w..",
    "..wwwwwwwwwwww..",
    "................",
    "...wwwwwwwwww...",
    "................",
    "................",
    "................",
    "................",
},
};

static unsigned int px_icon_color(char c) {
    switch (c) {
    case 'w': return 0xf0f4fa;
    case 'd': return 0x7f8a9b;
    case 'a': return 0x3ddc84;
    case 'R': return 0xf25022;
    case 'G': return 0x7fba00;
    case 'B': return 0x00a4ef;
    case 'Y': return 0xffb900;
    case 'e': return 0xe5484d;
    case 'k': return PX_BG;
    default:  return 0;
    }
}

static void px_draw_icon(int id, int x, int y, int size) {
    int s = size / 16; if (s < 1) s = 1;
    int ox = x + (size - 16 * s) / 2, oy = y + (size - 16 * s) / 2;
    const char *const *rows = px_icons[id];
    for (int r = 0; r < 16; r++) {
        for (int c = 0; c < 16; c++) {
            char ch = rows[r][c];
            if (ch == '.' || ch == 0) continue;
            unsigned int col = px_icon_color(ch);
            if (!col) continue;
            fill_rect(ox + c * s, oy + r * s, s, s, col);
        }
    }
}

static int px_name_has(const char *name, const char *needle) {
    size_t nl = strlen(needle);
    for (const char *p = name; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               (p[i] | 0x20) == (needle[i] | 0x20)) i++;
        if (i == nl) return 1;
    }
    return 0;
}

static int px_icon_for_entry(const boot_entry_t *e) {
    if (px_name_has(e->name, "windows")) return PXIC_WIN;
    if (px_name_has(e->name, "android")) return PXIC_ANDROID;
    if (e->type == ITEM_DEMO) {
        if (strstr(e->icon, "demo:1")) return PXIC_WIN;
        if (strstr(e->icon, "demo:0")) return PXIC_ANDROID;
    }
    return PXIC_OS;
}

static int px_icon_for_action(int type) {
    switch (type) {
    case ITEM_RECOVERY: return PXIC_RECOVERY;
    case ITEM_FASTBOOT: return PXIC_BOLT;
    case ITEM_FASTBOOTD: return PXIC_RESET;
    case ITEM_EDL:      return PXIC_BRICK;
    case ITEM_REBOOT:   return PXIC_RESET;
    case ITEM_POWEROFF: return PXIC_POWER;
    case ITEM_CHARGE:   return PXIC_POWER;
    default:            return PXIC_OS;
    }
}

/* ---- official brand marks ---- */
#include "ui_logos.h"

static void px_blend_px(int x, int y, int r, int g, int b, int a) {
    if (a <= 0) return;
    if (x < 0 || x >= fb_width || y < 0 || y >= fb_height) return;
    unsigned char *p = fb_mem + y * fb_line_length + x * (fb_bpp / 8);
    if (fb_bpp == 32) {
        int dr = display_is_drm ? p[0] : p[2];
        int dg = p[1];
        int db = display_is_drm ? p[2] : p[0];
        int nr = dr + (r - dr) * a / 255;
        int ng = dg + (g - dg) * a / 255;
        int nb = db + (b - db) * a / 255;
        if (display_is_drm) { p[0] = nr; p[1] = ng; p[2] = nb; }
        else { p[0] = nb; p[1] = ng; p[2] = nr; }
    } else if (fb_bpp == 24) {
        int dr = p[2], dg = p[1], db = p[0];
        p[2] = dr + (r - dr) * a / 255;
        p[1] = dg + (g - dg) * a / 255;
        p[0] = db + (b - db) * a / 255;
    } else if (fb_bpp == 16) {
        unsigned short c = (unsigned short)(p[0] | (p[1] << 8));
        int dr = ((c >> 11) & 0x1F) * 255 / 31;
        int dg = ((c >> 5) & 0x3F) * 255 / 63;
        int db = (c & 0x1F) * 255 / 31;
        int nr = dr + (r - dr) * a / 255;
        int ng = dg + (g - dg) * a / 255;
        int nb = db + (b - db) * a / 255;
        unsigned short o = (unsigned short)(((nr >> 3) << 11) | ((ng >> 2) << 5) | (nb >> 3));
        p[0] = o & 0xFF; p[1] = (o >> 8) & 0xFF;
    }
}

static unsigned char *px_logo_load(int which, int *w, int *h) {
    static unsigned char *cache[LOGO_COUNT];
    static int cw[LOGO_COUNT], chh[LOGO_COUNT];
    if (which < 0 || which >= LOGO_COUNT) return 0;
    if (!cache[which]) {
        int ch = 0;
        cache[which] = stbi_load_from_memory(px_logo_png[which], px_logo_len[which],
                                             &cw[which], &chh[which], &ch, 4);
        if (cache[which] && which == LOGO_RECOVERY) {
            /* AOSP recovery art ships on opaque black; key it out. */
            for (int i = 0; i < cw[which] * chh[which]; i++) {
                unsigned char *q = cache[which] + i * 4;
                if (q[0] < 24 && q[1] < 24 && q[2] < 24) q[3] = 0;
            }
        }
    }
    *w = cw[which]; *h = chh[which];
    return cache[which];
}

/* Scale to fit the box, bilinear in premultiplied alpha. */
static void px_logo_draw(int which, int bx, int by, int bw, int bh) {
    int sw = 0, sh = 0;
    unsigned char *src = px_logo_load(which, &sw, &sh);
    if (!src || sw <= 0 || sh <= 0) return;
    int dw = bw, dh = bh;
    if ((long long)sw * bh > (long long)sh * bw) dh = bw * sh / sw;
    else dw = bh * sw / sh;
    if (dw < 1 || dh < 1) return;
    int ox = bx + (bw - dw) / 2, oy = by + (bh - dh) / 2;
    for (int j = 0; j < dh; j++) {
        float sy = (j + 0.5f) * sh / dh - 0.5f;
        int y0 = (int)sy; if (y0 < 0) y0 = 0; if (y0 >= sh) y0 = sh - 1;
        int y1 = y0 + 1 < sh ? y0 + 1 : sh - 1;
        float fy = sy - y0; if (fy < 0) fy = 0;
        for (int i = 0; i < dw; i++) {
            float sx = (i + 0.5f) * sw / dw - 0.5f;
            int x0 = (int)sx; if (x0 < 0) x0 = 0; if (x0 >= sw) x0 = sw - 1;
            int x1 = x0 + 1 < sw ? x0 + 1 : sw - 1;
            float fx = sx - x0; if (fx < 0) fx = 0;
            float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy);
            float w01 = (1 - fx) * fy, w11 = fx * fy;
            const unsigned char *p00 = src + (y0 * sw + x0) * 4;
            const unsigned char *p10 = src + (y0 * sw + x1) * 4;
            const unsigned char *p01 = src + (y1 * sw + x0) * 4;
            const unsigned char *p11 = src + (y1 * sw + x1) * 4;
            float a = (p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11) / 255.0f;
            if (a <= 0.004f) continue;
            float r = (p00[0] * p00[3] * w00 + p10[0] * p10[3] * w10 +
                       p01[0] * p01[3] * w01 + p11[0] * p11[3] * w11) / (a * 255.0f);
            float g = (p00[1] * p00[3] * w00 + p10[1] * p10[3] * w10 +
                       p01[1] * p01[3] * w01 + p11[1] * p11[3] * w11) / (a * 255.0f);
            float b = (p00[2] * p00[3] * w00 + p10[2] * p10[3] * w10 +
                       p01[2] * p01[3] * w01 + p11[2] * p11[3] * w11) / (a * 255.0f);
            px_blend_px(ox + i, oy + j, (int)r, (int)g, (int)b, (int)(a * 255.0f + 0.5f));
        }
    }
}

static int px_logo_for_name(const char *name) {
    if (px_name_has(name, "windows")) return LOGO_WIN;
    if (px_name_has(name, "android")) return LOGO_ANDROID;
    if (px_name_has(name, "linux")) return LOGO_LINUX;
    if ((name[0] | 0x20) == 0x69 && (name[1] | 0x20) == 0x6f && (name[2] | 0x20) == 0x73)
        return LOGO_IOS;
    if (px_name_has(name, "apple")) return LOGO_IOS;
    return -1;
}

static int px_logo_for_action(int type) {
    switch (type) {
    case ITEM_RECOVERY: return LOGO_RECOVERY;
    case ITEM_FASTBOOT: return LOGO_FASTBOOT;
    case ITEM_FASTBOOTD: return LOGO_FASTBOOTD;
    case ITEM_EDL:      return LOGO_EDL;
    case ITEM_REBOOT:   return LOGO_RESTART;
    case ITEM_POWEROFF: return LOGO_POWER;
    case ITEM_CHARGE:   return LOGO_POWER;
    default:            return -1;
    }
}

static void px_battery(int right, int y) {
    int bw = 48, bh = 22;
    int bx = right - bw;
    px_border(bx, y, bw, bh, 3, PX_DIM);
    fill_rect(bx + bw, y + bh / 2 - 5, 4, 10, PX_DIM);
    if (battery_pct >= 0) {
        int fill = (bw - 8) * battery_pct / 100;
        if (fill > 0) fill_rect(bx + 4, y + 4, fill, bh - 8, PX_TEXT);
    }
    char txt[16];
    if (battery_pct < 0) snprintf(txt, sizeof(txt), "--%%");
    else snprintf(txt, sizeof(txt), "%d%%", battery_pct);
    int tw = px_text_w(txt, 2);
    px_text(bx - 12 - tw, y + 20, txt, 2, PX_DIM);
}

static const char *px_action_label(int type) {
    switch (type) {
    case ITEM_RECOVERY: return "Recovery";
    case ITEM_FASTBOOT: return "Fastboot";
    case ITEM_FASTBOOTD: return "Fastbootd";
    case ITEM_EDL:      return "EDL 9008";
    case ITEM_REBOOT:   return "Reboot";
    case ITEM_POWEROFF: return "Power off";
    case ITEM_CHARGE:   return "Charge";
    default:            return "";
    }
}

static int g_px_isz = 0;
static int g_px_bar_isz = 0;

static void px_set_icon_sz(int s) { g_px_isz = s; }
static void px_set_bar_icon_sz(int s) { g_px_bar_isz = s; }

static void px_card(const gcard_t *c) {
    int sel = (c->kind == CARD_ROM && c->item == selected);
    fill_rect(c->x, c->y, c->w, c->h, sel ? PX_CARD_SEL : PX_CARD);
    px_border(c->x, c->y, c->w, c->h, sel ? 5 : 2, sel ? PX_WHITE : PX_LINE);

    const char *label = "";
    int icon = PXIC_OS, logo = -1;
    if (c->kind == CARD_ROM) {
        boot_entry_t *e = &entries[c->item];
        label = (e->type == ITEM_ROM || e->type == ITEM_DEMO) ? e->name : px_action_label(e->type);
        if (e->type == ITEM_ROM) logo = px_logo_for_name(e->name);
        else if (e->type == ITEM_DEMO) {
            logo = px_logo_for_name(e->name);
            if (logo < 0) icon = px_icon_for_entry(e);
        } else {
            logo = px_logo_for_action(e->type);
            if (logo < 0) icon = px_icon_for_action(e->type);
        }
    } else if (c->kind == CARD_ADV) {
        logo = EXIT_ON_ADV ? LOGO_POWER : LOGO_COG;
        label = EXIT_ON_ADV ? "Exit" : "Advanced";
    } else {
        logo = LOGO_BACK;
        label = "Back";
    }

    int is_bar = (c->kind == CARD_ADV || c->kind == CARD_BACK);
    int isz = g_px_isz > 0 ? g_px_isz : c->h * 46 / 100;
    if (is_bar && g_px_bar_isz > 0) isz = g_px_bar_isz;
    if (isz > c->h - 12) isz = c->h - 12;
    if (isz < 40) isz = 40;
    int pad = c->h * 9 / 100;
    if (pad < 18) pad = 18;

    int scale = isz >= 160 ? 4 : 3;
    while (scale > 2 && px_text_w(label, scale) > c->w - pad * 3 - isz) scale--;

    int iy = c->y + (c->h - isz) / 2;
    int tw = px_text_w(label, scale);
    int gx = c->x + c->w * 30 / 100 - isz / 2;
    if (gx < c->x + pad) gx = c->x + pad;
    int col_ref = g_px_isz > 0 ? g_px_isz : isz;
    int tx = c->x + c->w * 30 / 100 + col_ref / 2 + pad;
    int ty = iy + isz / 2 + 7 * scale;

    if (logo >= 0) px_logo_draw(logo, gx, iy, isz, isz);
    else if (icon >= 0) px_draw_icon(icon, gx, iy, isz);
    px_text(tx, ty, label, scale, sel ? PX_WHITE : PX_TEXT);
}

/* Built-in fallback config in use (wrapper wrote the marker). */
static int px_no_config(void) {
#ifdef HOST_TEST
    return getenv("BM_NOCONF") != 0;
#else
    return access("/data/.bmdflt", F_OK) == 0;
#endif
}

static void render_pixel(int cd) {
    glass_layout();
    int W = fb_width, H = fb_height;
    fill_rect(0, 0, W, H, PX_BG);

    px_battery(W - W * 56 / 1000, H * 52 / 1000);

    for (int i = 0; i < gcard_count; i++) px_card(&gcards[i]);
    if (px_no_config() && !g_adv_open) {
        px_text_c(W / 2, g_adv_y - H * 118 / 1000, "NO CONFIG FOUND", 3, 0xe5484d);
        px_text_c(W / 2, g_adv_y - H * 76 / 1000, "PUT file.txt IN /cache/setboot", 2, PX_DIM);
        px_text_c(W / 2, g_adv_y - H * 42 / 1000, "OR /data/setboot", 2, PX_DIM);
    }

    if (cd >= 0 && cfg_timeout > 0 && !g_adv_open) {
        int fw = W * cd / cfg_timeout;
        if (fw > 0) fill_rect(0, H - 12, fw, 12, PX_WHITE);
    }

    if (cfg_debug) {
        char dbg[200];
        snprintf(dbg, sizeof(dbg), "T %d,%d hit %d sel %d bat %d chg %d src %d max %dx%d",
                 touch_x, touch_y, glass_hit(touch_x, touch_y), selected,
                 battery_pct, battery_charging, battery_src,
                 touch_abs_max_x, touch_abs_max_y);
        fill_rect(0, 0, W, 52, 0x101218);
        px_text(16, 40, dbg, 2, 0x39d0ff);
    }
    drm_flush();
}

/* Smooth spinner: two rotating arcs, same feel as the glass anim. */
static void px_spinner_frame(int a0) {
    int W = fb_width, H = fb_height;
    int rx = W / 2, ry = H * 76 / 100, rr = W * 52 / 1000;
    int thick = rr / 15;
    if (thick < 3) thick = 3;
    /* Material style: the head sweeps 90..250 degrees while it rotates. */
    double ph = 6.2831853 * (a0 % 360) / 360.0;
    int sweep = 90 + (int)(160.0 * (0.5 - 0.5 * cos(ph)));
    draw_arc(rx, ry, rr, thick, a0, a0 + sweep, PX_TEXT, 255);
}

/* Boot transition: brand logo, name and spinner. */
static void px_boot_anim(const char *name) {
    int W = fb_width, H = fb_height;
    int lg = px_logo_for_name(name);
    int isz = W * 34 / 100;
    for (int f = 0; f < 24; f++) {
        fill_rect(0, 0, W, H, PX_BG);
        if (lg >= 0) {
            px_logo_draw(lg, (W - isz) / 2, H * 28 / 100, isz, isz);
        } else {
            fill_rect((W - isz) / 2, H * 28 / 100, isz, isz, PX_CARD);
        }
        px_text_c(W / 2, H * 64 / 100, name, 4, PX_TEXT);
        px_spinner_frame(f * 15);
        drm_flush();
        usleep(55000);
    }
}

/* Off-mode charging page in the pixel style. */
static void px_charge(int pct, int charging) {
    int W = fb_width, H = fb_height;
    fill_rect(0, 0, W, H, PX_BG);

    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    int bw = W * 54 / 100, bh = bw * 44 / 100;
    int cx = W / 2, cy = H * 42 / 100;
    int bx = cx - bw / 2, by = cy - bh / 2;
    int t = W * 6 / 1000; if (t < 4) t = 4;

    px_border(bx, by, bw, bh, t, 0x5a5f66);
    fill_rect(bx + bw + 3, cy - bh * 13 / 100, W * 2 / 100, bh * 26 / 100, 0x54585e);

    int pad = bh * 8 / 100;
    int inw = bw - pad * 2, inh = bh - pad * 2;
    fill_rect(bx + pad, by + pad, inw, inh, 0x1b1f26);
    int fillw = inw * pct / 100;
    unsigned int fg = pct <= 15 ? 0xff453a : 0x32d74b;
    if (fillw > 0) fill_rect(bx + pad, by + pad, fillw, inh, fg);
    if (pct <= 15) px_border(bx, by, bw, bh, t, 0xff453a);

    if (charging) {
        int bs = bh * 46 / 100;
        px_draw_icon(PXIC_BOLT, cx - bs / 2, cy - bs / 2, bs);
    }

    char pbuf[16];
    snprintf(pbuf, sizeof(pbuf), "%d%%", pct);
    int base = by + bh + H * 96 / 1000;
    px_text_c(cx, base, pbuf, 7, PX_TEXT);
    px_text_c(cx, base + H * 74 / 1000, charging ? "CHARGING" : "PLUG IN CHARGER",
              3, 0xd3d7dc);
    px_text_c(cx, H * 850 / 1000, "HOLD POWER 3S FOR MENU", 2, PX_DIM);
    px_text_c(cx, H * 900 / 1000, "BOOTMENU v" BOOTMENU_VERSION, 2, PX_DIM);
}

static void px_flash(const char *name, const char *status, int progress) {
    int W = fb_width, H = fb_height;
    fill_rect(0, 0, W, H, PX_BG);
    int s = W * 62 / 1000 / 16; if (s < 3) s = 3;
    px_text_c(W / 2, H * 400 / 1000, name, s, PX_TEXT);

    int bw = W * 78 / 100, bh = 40;
    int bx = (W - bw) / 2, by = H * 460 / 1000;
    px_border(bx, by, bw, bh, 4, PX_LINE);
    if (progress > 0) fill_rect(bx + 8, by + 8, (bw - 16) * progress / 100, bh - 16, PX_WHITE);

    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", progress);
    px_text_c(W / 2, by + bh + 72, pct, 3, PX_TEXT);
    (void)status;
    drm_flush();
}

static void px_error(const char *msg) {
    int W = fb_width, H = fb_height;
    fill_rect(0, 0, W, H, PX_BG);
    px_text_c(W / 2, H * 440 / 1000, "ERROR", 4, 0xe5484d);
    px_text_c(W / 2, H * 500 / 1000, msg, 3, PX_TEXT);
    drm_flush();
}
