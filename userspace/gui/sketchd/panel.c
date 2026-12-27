/*
 * panel.c — 任务栏右边弹出的两张小纸片：日历（点时钟）和音量（点喇叭）
 *
 * 和菜单一样是“弹层”：画在自己的小画布上，合成时盖在最上面。同一时间只开一张；
 * 点外面、按 Esc 就收起来。输入由 menu.c 转交过来（它负责决定谁先拿到事件）。
 */
#include "sketchd.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define PANEL_SEED 0xCA1E4DA5u

enum { PANEL_NONE = 0, PANEL_CALENDAR, PANEL_VOLUME };

static skd_popup g_pop;
static int       g_kind;
static int       g_year, g_mon;               /* 日历正在看的年月（g_mon: 0..11） */
static int       g_hover = -1, g_pressed = -1; /* 0 上个月 1 下个月 2 回到今天 / 音量：0 喇叭 */
static int       g_dragging;

static struct tm today(void)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    return tm;
}

/* ---------- 日历 ---------- */

#define CAL_W    306
#define CAL_H    352
#define CAL_X    18
#define CAL_Y    118
#define CAL_CW   38
#define CAL_CH   32

static sk_rect cal_button(int i)
{
    if (i == 2)
        return sk_rect_make(CAL_X, 72, 150, 28);
    return sk_rect_make(CAL_W - SKD_POPUP_SHADOW - 82 + i * 34, 72, 30, 28);
}

static int days_in_month(int y, int m)
{
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : d[m];
}

/* 某年某月 1 日是星期几（0 = 星期一）。mktime 会顺便把 tm_wday 算好 */
static int first_weekday(int y, int m)
{
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = y - 1900;
    tm.tm_mon = m;
    tm.tm_mday = 1;
    tm.tm_hour = 12;
    mktime(&tm);
    return (tm.tm_wday + 6) % 7;
}

static void render_calendar(sk_canvas *c)
{
    static const char *const wd[] = { "一", "二", "三", "四", "五", "六", "日" };
    sk_font *big = sk_font_get(SK_FONT_LARGE), *tf = sk_font_get(SK_FONT_TITLE), *ui = sk_font_get(SK_FONT_UI);
    struct tm now = today();
    char s[64];

    snprintf(s, sizeof s, "%02d:%02d", now.tm_hour, now.tm_min);
    sk_draw_text(c, big, CAL_X, 46, s, SK_INK);
    int tx = CAL_X + sk_text_width(big, s) + 16;
    snprintf(s, sizeof s, "星期%s", wd[(now.tm_wday + 6) % 7]);
    sk_draw_text(c, ui, tx, 28, s, SK_INK_SOFT);
    snprintf(s, sizeof s, "%d 月 %d 日", now.tm_mon + 1, now.tm_mday);
    sk_draw_text(c, ui, tx, 48, s, SK_INK_SOFT);
    sk_draw_separator(c, CAL_X, CAL_W - SKD_POPUP_SHADOW - 16, 62, PANEL_SEED + 1);

    snprintf(s, sizeof s, "%d 年 %d 月", g_year, g_mon + 1);
    sk_rect tr = cal_button(2);
    sk_draw_text_in_rect(c, tf, tr, s, SK_INK, SK_ALIGN_LEFT);
    if (g_hover == 2)
        sk_rough_underline(c, (float)tr.x, (float)(tr.x + sk_text_width(tf, s)), (float)(tr.y + tr.h - 2),
                           SK_WITH_ALPHA(SK_BLUE, 0xB0), 1.6f, PANEL_SEED + 2);
    for (int i = 0; i < 2; i++) {
        int st = (g_hover == i ? SK_STATE_HOVER : 0) | (g_pressed == i ? SK_STATE_PRESSED : 0);
        sk_rect r = cal_button(i);
        sk_draw_button_frame(c, r, st, SK_TEAL, PANEL_SEED + 3 + (uint32_t)i);
        float cx = (float)r.x + (float)r.w / 2, cy = (float)r.y + (float)r.h / 2, d = i ? 3.5f : -3.5f;
        sk_line_aa(c, cx - d, cy - 6, cx + d, cy, 2.0f, SK_INK);
        sk_line_aa(c, cx + d, cy, cx - d, cy + 6, 2.0f, SK_INK);
    }

    for (int i = 0; i < 7; i++)
        sk_draw_text_in_rect(c, ui, sk_rect_make(CAL_X + i * CAL_CW, CAL_Y - 8, CAL_CW, 26), wd[i],
                             i >= 5 ? sk_accent_ink(SK_RED) : SK_INK_SOFT, SK_ALIGN_CENTER);
    int first = first_weekday(g_year, g_mon), n = days_in_month(g_year, g_mon);
    for (int d = 1; d <= n; d++) {
        int k = first + d - 1;
        sk_rect r = sk_rect_make(CAL_X + (k % 7) * CAL_CW, CAL_Y + 20 + (k / 7) * CAL_CH, CAL_CW, CAL_CH);
        int is_today = d == now.tm_mday && g_mon == now.tm_mon && g_year == now.tm_year + 1900;
        if (is_today) {
            /* 今天：像在挂历上那样用红笔圈一圈 */
            sk_rough_style st;
            sk_style_hatched(&st, SK_WITH_ALPHA(SK_RED, 0x60), PANEL_SEED + 9);
            st.stroke = SK_RED;
            st.stroke_width = 1.9f;
            st.hachure_gap = 4;
            sk_rough_ellipse(c, (float)r.x + (float)r.w / 2, (float)r.y + (float)r.h / 2, 33, 27, &st);
        }
        snprintf(s, sizeof s, "%d", d);
        sk_draw_text_in_rect(c, ui, r, s, is_today ? SK_INK : k % 7 >= 5 ? sk_accent_ink(SK_RED) : SK_INK, SK_ALIGN_CENTER);
    }
}

static void shift_month(int delta)
{
    int m = g_year * 12 + g_mon + delta;
    if (m < 1970 * 12 || m >= 2100 * 12)
        return;
    g_year = m / 12;
    g_mon = m % 12;
}

/* ---------- 音量 ---------- */

#define VOL_W   286
#define VOL_H   78
#define VOL_X0  70
#define VOL_X1  212

static sk_rect vol_icon(void) { return sk_rect_make(14, 16, 40, 40); }

static void render_volume(sk_canvas *c)
{
    int v = settings_volume();
    sk_rect ir = vol_icon();
    if (g_hover == 0)
        sk_marker_highlight(c, sk_rect_inset(ir, 2, 6), SK_HIGHLIGHT, PANEL_SEED + 20);
    sk_draw_icon(c, v ? SK_ICON_SOUND : SK_ICON_MUTE, ir.x + 5, ir.y + 5, 30, PANEL_SEED + 21);
    float y = 36, x = VOL_X0 + (float)(VOL_X1 - VOL_X0) * (float)v / 100.0f;
    sk_rough_style s;
    sk_style_pencil(&s, PANEL_SEED + 22);
    s.stroke = SK_INK_FAINT;
    sk_rough_line(c, VOL_X0, y, VOL_X1, y, &s);
    if (v) {
        s.seed++;
        s.stroke = SK_PINK;
        s.stroke_width = 4.0f;
        sk_rough_line(c, VOL_X0, y, x, y, &s);
    }
    sk_style_hatched(&s, SK_PAPER, PANEL_SEED + 24);
    s.fill_style = SK_FILL_SOLID;
    sk_rough_circle(c, x, y, 17, &s);
    char t[16];
    snprintf(t, sizeof t, "%d", v);
    sk_draw_text_in_rect(c, sk_font_get(SK_FONT_TITLE), sk_rect_make(VOL_X1 + 12, 20, 48, 32), t, SK_INK,
                         SK_ALIGN_CENTER);
}

static void volume_from_x(int x) { settings_set_volume((x - VOL_X0) * 100 / (VOL_X1 - VOL_X0)); }

void panel_volume_changed(void)
{
    if (g_kind == PANEL_VOLUME)
        panel_render();
}

/* ---------- 公共 ---------- */

void panel_render(void)
{
    if (!g_pop.visible)
        return;
    sk_canvas *c = g_pop.c;
    sk_reset_clip(c);
    sk_clear(c, SK_WITH_ALPHA(SK_DESK_PAPER, 0));
    popup_paper(c, g_pop.r.w, g_pop.r.h, SK_PAPER, PANEL_SEED);
    if (g_kind == PANEL_CALENDAR)
        render_calendar(c);
    else
        render_volume(c);
    comp_damage(g_pop.r);
}

static void open_panel(int kind, int w, int h, int right)
{
    int again = g_kind == kind;
    menu_close_all();
    if (again)
        return;                      /* 再点一次 = 收起来 */
    int y = skd_screen_h() - SKD_TASKBAR_H - SKD_TEAR_H - h - 2;
    if (popup_alloc(&g_pop, sk_rect_make(right - w, SK_MAX(y, 2), w, h)) < 0)
        return;
    g_kind = kind;
    g_hover = g_pressed = -1;
    g_dragging = 0;
    panel_render();
    wm_refresh_cursor();
}

void panel_toggle_calendar(void)
{
    struct tm t = today();
    g_year = t.tm_year + 1900;
    g_mon = t.tm_mon;
    open_panel(PANEL_CALENDAR, CAL_W, CAL_H, skd_screen_w() - 6);
}

void panel_toggle_volume(int anchor_x)
{
    open_panel(PANEL_VOLUME, VOL_W, VOL_H, SK_MIN(anchor_x + VOL_W / 2, skd_screen_w() - 6));
}

int panel_is_open(void) { return g_kind != PANEL_NONE; }

void panel_close(void)
{
    if (!g_kind)
        return;
    g_kind = PANEL_NONE;
    popup_hide(&g_pop);
    wm_refresh_cursor();
}

void panel_paint(sk_canvas *dst, sk_rect r) { popup_blit(&g_pop, dst, r); }

static int target_at(int x, int y)
{
    x -= g_pop.r.x;
    y -= g_pop.r.y;
    if (g_kind == PANEL_VOLUME)
        return sk_rect_contains(vol_icon(), x, y) ? 0 : -1;
    for (int i = 0; i < 3; i++)
        if (sk_rect_contains(cal_button(i), x, y))
            return i;
    return -1;
}

int panel_pointer_motion(int x, int y)
{
    if (g_dragging) {
        volume_from_x(x - g_pop.r.x);
        return 1;
    }
    int t = target_at(x, y);
    if (t != g_hover) {
        g_hover = t;
        panel_render();
    }
    return sk_rect_contains(g_pop.r, x, y);
}

void panel_pointer_down(int x, int y, uint32_t button)
{
    if (!sk_rect_contains(g_pop.r, x, y)) {
        panel_close();
        return;
    }
    if (button != SK_BUTTON_LEFT)
        return;
    g_pressed = target_at(x, y);
    int lx = x - g_pop.r.x;
    if (g_kind == PANEL_VOLUME && g_pressed < 0 && lx >= VOL_X0 - 12 && lx <= VOL_X1 + 12) {
        g_dragging = 1;
        volume_from_x(lx);
    }
    panel_render();
}

void panel_pointer_up(int x, int y)
{
    int was = g_pressed;
    g_pressed = -1;
    g_dragging = 0;
    if (!g_kind)
        return;
    if (was >= 0 && was == target_at(x, y)) {
        if (g_kind == PANEL_VOLUME) {
            settings_toggle_mute();
        } else if (was < 2) {
            shift_month(was ? 1 : -1);
        } else {
            struct tm t = today();
            g_year = t.tm_year + 1900;
            g_mon = t.tm_mon;
        }
    }
    panel_render();
}

void panel_wheel(int delta)
{
    if (g_kind == PANEL_VOLUME) {
        settings_set_volume(settings_volume() + (delta > 0 ? 5 : -5));
    } else if (g_kind == PANEL_CALENDAR) {
        shift_month(delta > 0 ? -1 : 1);
        panel_render();
    }
}

void panel_key(uint32_t keycode)
{
    switch (keycode) {
    case KEY_ESC:
        panel_close();
        break;
    case KEY_LEFT: case KEY_DOWN: case KEY_PAGEUP:
        panel_wheel(g_kind == PANEL_VOLUME ? -1 : 1);
        break;
    case KEY_RIGHT: case KEY_UP: case KEY_PAGEDOWN:
        panel_wheel(g_kind == PANEL_VOLUME ? 1 : -1);
        break;
    default:
        break;
    }
}
