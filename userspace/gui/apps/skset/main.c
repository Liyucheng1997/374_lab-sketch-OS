/*
 * skset — 系统设置：主题、桌面纸张、涂鸦、音量，以及硬盘用了多少
 *
 * 这个程序自己不改任何文件：每次点选都向 sketchd 发一条 SK_REQ_SET_SETTING（sk_app_set_setting），
 * 由 sketchd 检查、保存、生效，再广播给所有应用。我们也从广播里得知别处的改动
 * （比如在任务栏上拖了音量滑块），所以界面永远和系统的真实状态一致。
 *
 * 主题卡片上的小预览是“真”的：临时换上那一套调色板画一遍，再换回来。
 *
 * 调试：SKSET_DEBUG=1 时打印每次选择和各个控件的位置。
 */
#define _GNU_SOURCE
#include <sketch/ui.h>
#include <sksettings.h>
#include <skutil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/statvfs.h>

#define W 640
#define H 548

enum { NTHEME = 3, NPAPER = 4 };
static const struct { const char *key, *name, *hint; } themes[NTHEME] = {
    { "paper", "白纸铅笔", "明亮" }, { "board", "黑板粉笔", "护眼" }, { "auto", "早晚自动", "19 点变黑板" },
};
static const struct { const char *key, *name; } papers[NPAPER] = {
    { "grid", "方格" }, { "ruled", "横线" }, { "blank", "空白" }, { "kraft", "牛皮纸/绿板" },
};

typedef struct {
    sk_app *app;
    sk_ui  *ui;
    sk_widget *theme[NTHEME], *paper[NPAPER], *doodles, *volume, *vol_text, *disk, *disk_text;
    int theme_sel, paper_sel, debug;
    int updating;            /* 正在按广播更新控件：不要再把同样的值发回去 */
} app_state;

static void pick_setting(app_state *a, const char *key, const char *value)
{
    if (a->updating)
        return;
    sk_app_set_setting(a->app, key, value);
    if (a->debug) {
        printf("skset: set %s=%s\n", key, value);
        fflush(stdout);
    }
}

/* ---------- 预览 ---------- */

/* 在 r 里画一个迷你桌面：纸 + 一扇小窗口 */
static void mini_desktop(sk_canvas *c, sk_rect r, int theme, int paper, int window, uint32_t seed)
{
    int saved = sk_theme_get();
    sk_theme_set(theme);
    sk_paper_fill(c, r, paper == 3 ? sk_pal->kraft : SK_DESK_PAPER, 6, seed);
    sk_color line = sk_mix(SK_DESK_GRID, SK_BLUE, 60);
    if (paper == 0)
        for (int x = r.x + 9; x < r.x + r.w; x += 10)
            sk_vline(c, x, r.y, r.y + r.h - 1, line);
    if (paper == 0 || paper == 1)
        for (int y = r.y + 9; y < r.y + r.h; y += 10)
            sk_hline(c, r.x, r.x + r.w - 1, y, line);
    if (window) {
        sk_rough_style s;
        sk_style_pencil(&s, seed);
        s.fill_style = SK_FILL_SOLID;
        s.fill = SK_PAPER;
        s.stroke_width = 1.3f;
        float x = (float)r.x + (float)r.w * 0.2f, y = (float)r.y + (float)r.h * 0.2f;
        float w = (float)r.w * 0.6f, h = (float)r.h * 0.62f;
        sk_rough_rect(c, x, y, w, h, &s);
        s.stroke_width = 0;
        s.fill_style = SK_FILL_HACHURE;
        s.fill = SK_TEAL;
        s.hachure_gap = 3;
        sk_rough_rect(c, x + 1, y + 1, w - 2, 9, &s);
        for (int i = 0; i < 3; i++)
            sk_line_aa(c, x + 7, y + 18 + (float)i * 7, x + w - (float)(8 + i * 11), y + 18 + (float)i * 7, 1.4f, SK_INK_SOFT);
    }
    sk_theme_set(saved);
}

static void card_draw(sk_widget *w, sk_canvas *c, void *user)
{
    app_state *a = user;
    int is_theme = w->id < 100, i = w->id % 100;
    int sel = i == (is_theme ? a->theme_sel : a->paper_sel);
    const sk_font *f = sk_font_get(SK_FONT_UI);
    sk_rect p = sk_rect_make(w->r.x + 5, w->r.y + 5, w->r.w - 10, w->r.h - 34);
    if (is_theme && i == 2) {          /* 自动：左半白天、右半晚上 */
        sk_rect half = p;
        half.w = p.w / 2;
        sk_rect old = sk_push_clip(c, half);
        mini_desktop(c, p, SK_THEME_PAPER, 2, 1, w->seed);
        sk_pop_clip(c, old);
        half.x += half.w;
        half.w = p.w - half.w;
        old = sk_push_clip(c, half);
        mini_desktop(c, p, SK_THEME_BOARD, 2, 1, w->seed);
        sk_pop_clip(c, old);
    } else {
        mini_desktop(c, p, is_theme ? i : sk_theme_get(), is_theme ? 2 : i, is_theme, w->seed);
    }
    sk_rough_style s;
    sk_style_pencil(&s, w->seed);
    s.stroke = sel ? SK_FOCUS : (w->state & SK_STATE_HOVER) ? SK_INK : SK_INK_SOFT;
    s.stroke_width = sel ? 2.6f : 1.3f;
    sk_rough_rect(c, (float)p.x, (float)p.y, (float)p.w, (float)p.h, &s);
    sk_rect tr = sk_rect_make(w->r.x, w->r.y + w->r.h - 27, w->r.w, 24);
    const char *name = is_theme ? themes[i].name : papers[i].name;
    if (!is_theme && i == 3)
        name = SK_IS_DARK ? "绿板" : "牛皮纸";
    if (sel) {
        int tw = sk_text_width(f, name) + 20;
        sk_marker_highlight(c, sk_rect_make(tr.x + (tr.w - tw) / 2, tr.y + 2, tw, 20), SK_HIGHLIGHT, w->seed + 3);
    }
    sk_draw_text_in_rect(c, f, tr, name, SK_INK, SK_ALIGN_CENTER);
}

static void select_card(app_state *a, sk_widget **cards, int n, int *sel, int i)
{
    *sel = i;
    for (int k = 0; k < n; k++)
        sk_widget_invalidate(cards[k]);
}

static int card_event(sk_widget *w, const sk_event *e, void *user)
{
    app_state *a = user;
    int click = e->type == SK_EVENT_MOUSE && e->mouse.kind == SK_MOUSE_DOWN && e->mouse.button == SK_BUTTON_LEFT;
    int key = e->type == SK_EVENT_KEY && e->key.state == 1 && (e->key.codepoint == ' ' || e->key.codepoint == '\r');
    if (e->type == SK_EVENT_MOUSE && (e->mouse.kind == SK_MOUSE_ENTER || e->mouse.kind == SK_MOUSE_LEAVE))
        sk_widget_invalidate(w);
    if (!click && !key)
        return 0;
    int i = w->id % 100;
    if (w->id < 100) {
        select_card(a, a->theme, NTHEME, &a->theme_sel, i);
        pick_setting(a, "theme", themes[i].key);
    } else {
        select_card(a, a->paper, NPAPER, &a->paper_sel, i);
        pick_setting(a, "wallpaper", papers[i].key);
    }
    return 1;
}

/* ---------- 其它控件 ---------- */

static void on_doodles(sk_widget *w, void *user) { pick_setting(user, "doodles", sk_widget_checked(w) ? "1" : "0"); }

static void show_volume(app_state *a, int v)
{
    char t[24];
    snprintf(t, sizeof t, v ? "%d" : "静音", v);
    sk_widget_set_text(a->vol_text, t);
}

static void on_volume(sk_widget *w, void *user)
{
    app_state *a = user;
    char t[16];
    int v = sk_slider_value(w);
    snprintf(t, sizeof t, "%d", v);
    show_volume(a, v);
    pick_setting(a, "volume", t);
}

static void show_disk(app_state *a)
{
    struct statvfs v, root;
    if (statvfs("/root", &v) != 0 || !v.f_blocks)
        return;
    /* /root 和根目录在同一个文件系统上 = 没有接硬盘，文件只在内存里 */
    int in_ram = statvfs("/", &root) == 0 && root.f_fsid == v.f_fsid;
    char used[32], total[32], cap[80];
    uint64_t t = (uint64_t)v.f_blocks * v.f_frsize, u = t - (uint64_t)v.f_bfree * v.f_frsize;
    sk_fmt_size(used, sizeof used, u);
    sk_fmt_size(total, sizeof total, t);
    snprintf(cap, sizeof cap, "已用 %.28s / 共 %.28s", used, total);
    sk_meter_set(a->disk, (int)(u * 1000 / t), cap);
    sk_widget_set_text(a->disk_text, in_ram ? "没有接硬盘：家目录在内存里，关机后文件会消失。"
                                            : "家目录 /root 在硬盘上：关机、重启后文件都还在。");
}

static int on_event(sk_window *win, const sk_event *e, void *user)
{
    (void)win;
    app_state *a = user;
    if (e->type == SK_EVENT_SETTING) {
        a->updating = 1;
        if (!strcmp(e->setting.key, "volume")) {
            sk_slider_set_value(a->volume, atoi(e->setting.value));
            show_volume(a, atoi(e->setting.value));
        } else if (!strcmp(e->setting.key, "doodles")) {
            sk_widget_set_checked(a->doodles, e->setting.value[0] == '1');
        } else if (!strcmp(e->setting.key, "wallpaper")) {
            for (int i = 0; i < NPAPER; i++)
                if (!strcmp(e->setting.value, papers[i].key))
                    select_card(a, a->paper, NPAPER, &a->paper_sel, i);
        }
        a->updating = 0;
        return 1;
    }
    if (e->type == SK_EVENT_THEME && a->theme_sel != 2)       /* 从桌面右键菜单换了主题 */
        a->theme_sel = SK_IS_DARK ? 1 : 0;
    if (e->type == SK_EVENT_FOCUS && e->focused)
        show_disk(a);
    return 0;
}

static void heading(sk_ui *ui, int icon, const char *text, int y)
{
    (void)icon;
    sk_label_new(ui, sk_rect_make(24, y, 200, 28), text, SK_FONT_TITLE, SK_ALIGN_LEFT);
}

static void background(sk_ui *ui, sk_canvas *c, sk_rect dirty, void *user)
{
    (void)ui;
    (void)user;
    sk_paper_fill(c, dirty, SK_PAPER, 3, 0x5E77u);
    static const struct { int y; const char *t; } h[] = { { 14, "主题" }, { 176, "桌面" }, { 330, "声音" }, { 420, "硬盘" } };
    static const sk_color cols[] = { SK_BLUE, SK_ORANGE, SK_PINK, SK_GREEN };
    for (int i = 0; i < 4; i++) {
        int tw = sk_text_width(sk_font_get(SK_FONT_TITLE), h[i].t);
        sk_rough_underline(c, 22, (float)(26 + tw), (float)(h[i].y + 28), SK_WITH_ALPHA(cols[i], 0xC0), 2.0f, 0x5E70u + (uint32_t)i);
    }
}

int main(void)
{
    app_state a;
    memset(&a, 0, sizeof a);
    const char *dbg = getenv("SKSET_DEBUG");
    a.debug = dbg && *dbg && strcmp(dbg, "0");
    a.app = sk_app_connect("skset");
    if (!a.app)
        return 1;
    sk_window *win = sk_window_create(a.app, "系统设置", W, H, SK_WIN_CENTER, SK_TEAL);
    if (!win || !(a.ui = sk_ui_new(win))) {
        sk_app_disconnect(a.app);
        return 1;
    }
    char v[SK_SETTING_VALUE_MAX];
    sk_setting_get("theme", v, sizeof v, "paper");
    for (int i = 0; i < NTHEME; i++)
        if (!strcmp(v, themes[i].key))
            a.theme_sel = i;
    sk_setting_get("wallpaper", v, sizeof v, "grid");
    for (int i = 0; i < NPAPER; i++)
        if (!strcmp(v, papers[i].key))
            a.paper_sel = i;

    heading(a.ui, 0, "主题", 14);
    for (int i = 0; i < NTHEME; i++) {
        a.theme[i] = sk_custom_new(a.ui, sk_rect_make(20 + i * 202, 52, 190, 118), card_draw, card_event, 1, &a);
        a.theme[i]->id = i;
    }
    heading(a.ui, 0, "桌面", 176);
    for (int i = 0; i < NPAPER; i++) {
        a.paper[i] = sk_custom_new(a.ui, sk_rect_make(20 + i * 116, 214, 108, 104), card_draw, card_event, 1, &a);
        a.paper[i]->id = 100 + i;
    }
    a.doodles = sk_checkbox_new(a.ui, sk_rect_make(496, 236, 130, 30), "桌面涂鸦", sk_setting_get_int("doodles", 1),
                                on_doodles, &a);
    heading(a.ui, 0, "声音", 330);
    int vol = sk_setting_get_int("volume", SK_VOLUME_DEFAULT);
    a.volume = sk_slider_new(a.ui, sk_rect_make(26, 372, 440, 30), 0, 100, vol, on_volume, &a);
    sk_widget_set_accent(a.volume, SK_PINK);
    a.vol_text = sk_label_new(a.ui, sk_rect_make(486, 372, 110, 30), "", SK_FONT_TITLE, SK_ALIGN_LEFT);
    show_volume(&a, vol);
    heading(a.ui, 0, "硬盘", 420);
    a.disk = sk_meter_new(a.ui, sk_rect_make(26, 462, 440, 28), SK_GREEN);
    a.disk_text = sk_label_new(a.ui, sk_rect_make(26, 500, 590, 26), "", SK_FONT_UI, SK_ALIGN_LEFT);
    sk_label_set_color(a.disk_text, SK_INK_SOFT);
    show_disk(&a);

    sk_ui_set_background(a.ui, background, &a);
    sk_ui_set_handler(a.ui, on_event, &a);
    int rc = sk_app_run(a.app);
    sk_ui_free(a.ui);
    sk_app_disconnect(a.app);
    return rc;
}
