/*
 * skmine — 扫雷
 *
 *   左键翻开，右键插旗，双击（或中键）已翻开的数字 = 翻开周围其余的格子。F2 / 空格 = 新的一局。
 *   三种难度；每种难度的最快用时记在 ~/.config/sketch/mines.txt 里。
 *
 * 规则在 board.c，这里只管画和输入。每次操作只重画变化了的格子。
 *
 * 调试：SKMINE_DEBUG=1 打印每次操作后的状态和棋盘；SKMINE_SEED=数字 固定布雷。
 */
#define _GNU_SOURCE
#include "board.h"

#include <sketch/ui.h>
#include <skutil.h>

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CELL   32
#define PAD    16
#define TOP    96

static const struct { const char *name; int w, h, mines; } levels[3] = {
    { "初级", 9, 9, 10 }, { "中级", 16, 16, 40 }, { "高级", 22, 16, 66 },
};

typedef struct {
    sk_app *app;
    sk_window *win;
    sk_ui *ui;
    sk_widget *grid, *tabs, *face, *left, *clock, *note;
    board b;
    int level, best[3];
    int timer, seconds;
    uint64_t start_ms;
    int hx, hy;              /* 指针所在的格子，-1 = 没有 */
    int seed, debug;
    uint32_t games;
} mine_app;

/* ---------- 最好成绩 ---------- */

static void best_path(char *dir, size_t dn, char *file, size_t fn)
{
    const char *home = getenv("HOME");
    snprintf(dir, dn, "%s/.config/sketch", home && *home ? home : "/root");
    snprintf(file, fn, "%s/mines.txt", dir);
}

static void best_load(mine_app *m)
{
    char dir[256], file[300];
    best_path(dir, sizeof dir, file, sizeof file);
    char *t = sk_read_file(file, NULL);
    if (t)
        sscanf(t, "%d %d %d", &m->best[0], &m->best[1], &m->best[2]);
    free(t);
}

static void best_save(mine_app *m)
{
    char dir[256], file[300], t[64];
    best_path(dir, sizeof dir, file, sizeof file);
    int n = snprintf(t, sizeof t, "%d %d %d\n", m->best[0], m->best[1], m->best[2]);
    if (sk_mkdir_p(dir, 0755) != 0 || sk_write_file(file, t, (size_t)n) != 0)
        sk_log("skmine: 保存成绩失败");
}

/* ---------- 画 ---------- */

static sk_rect cell_rect(const mine_app *m, int x, int y)
{
    return sk_rect_make(m->grid->r.x + x * CELL, m->grid->r.y + y * CELL, CELL, CELL);
}

static void draw_flag(sk_canvas *c, sk_rect r, uint32_t seed)
{
    float x = (float)r.x, y = (float)r.y;
    sk_rough_style s;
    sk_style_pencil(&s, seed);
    s.stroke_width = 1.6f;
    s.double_stroke = 0;
    s.roughness = 0.5f;
    sk_rough_line(c, x + 12, y + 7, x + 12, y + 25, &s);
    sk_rough_line(c, x + 8, y + 25, x + 18, y + 25, &s);
    sk_pointf p[3] = { { x + 12, y + 7 }, { x + 24, y + 12 }, { x + 12, y + 17 } };
    s.fill_style = SK_FILL_SOLID;
    s.fill = SK_RED;
    s.stroke_width = 1.2f;
    sk_rough_polygon(c, p, 3, &s);
}

static void draw_mine(sk_canvas *c, sk_rect r, uint32_t seed) { sk_draw_icon(c, SK_ICON_MINE, r.x + 4, r.y + 4, 24, seed); }

static void draw_cell(mine_app *m, sk_canvas *c, int x, int y)
{
    static const sk_color numc[9] = { 0, SK_BLUE, SK_GREEN, SK_RED, SK_PURPLE, SK_ORANGE, SK_TEAL, SK_PINK, SK_YELLOW };
    sk_rect r = cell_rect(m, x, y);
    uint8_t v = m->b.cell[y][x];
    uint32_t seed = sk_hash_u32((uint32_t)(y * 64 + x), 0x3155u);
    int over = m->b.state >= ST_WON;
    if (v & CELL_OPEN) {
        if (v & CELL_BOOM)
            sk_fill_rect(c, sk_rect_inset(r, 2, 2), SK_WITH_ALPHA(SK_RED, 0x70));
        if (v & CELL_MINE) {
            draw_mine(c, r, seed);
        } else if (m->b.num[y][x]) {
            char t[2] = { (char)('0' + m->b.num[y][x]), 0 };
            sk_color col = sk_accent_ink(numc[m->b.num[y][x]]);
            sk_rect tr = sk_rect_make(r.x, r.y, r.w, r.h);
            sk_draw_text_in_rect(c, sk_font_get(SK_FONT_TITLE), tr, t, col, SK_ALIGN_CENTER);
            sk_draw_text_in_rect(c, sk_font_get(SK_FONT_TITLE), sk_rect_offset(tr, 1, 0), t, col, SK_ALIGN_CENTER);
        }
        return;
    }
    /* 没翻开：一块用排线涂过的小方块 */
    sk_rough_style s;
    sk_style_hatched(&s, SK_WITH_ALPHA(SK_TEAL, x == m->hx && y == m->hy && !over ? 0xF0 : 0x80), seed);
    s.stroke = SK_INK_SOFT;
    s.stroke_width = 1.2f;
    s.double_stroke = 0;
    s.roughness = 0.5f;
    s.hachure_gap = 4.5f;
    sk_rough_round_rect(c, (float)r.x + 2.5f, (float)r.y + 2.5f, CELL - 5, CELL - 5, 4, &s);
    if (v & CELL_FLAG) {
        draw_flag(c, r, seed);
        if (m->b.state == ST_LOST && !(v & CELL_MINE)) {       /* 插错了：打叉 */
            sk_line_aa(c, (float)r.x + 6, (float)r.y + 6, (float)r.x + CELL - 6, (float)r.y + CELL - 6, 2.4f, SK_RED);
            sk_line_aa(c, (float)r.x + CELL - 6, (float)r.y + 6, (float)r.x + 6, (float)r.y + CELL - 6, 2.4f, SK_RED);
        }
    } else if (m->b.state == ST_LOST && (v & CELL_MINE)) {
        draw_mine(c, r, seed);
    }
}

static void grid_draw(sk_widget *w, sk_canvas *c, void *user)
{
    mine_app *m = user;
    sk_rect clip = c->clip;
    sk_color line = sk_mix(SK_PAPER, SK_BLUE, 60);
    for (int x = 0; x <= m->b.w; x++)
        sk_vline(c, w->r.x + x * CELL, w->r.y, w->r.y + w->r.h, line);
    for (int y = 0; y <= m->b.h; y++)
        sk_hline(c, w->r.x, w->r.x + w->r.w, w->r.y + y * CELL, line);
    for (int y = 0; y < m->b.h; y++)
        for (int x = 0; x < m->b.w; x++)
            if (!sk_rect_empty(sk_rect_intersect(cell_rect(m, x, y), clip)))
                draw_cell(m, c, x, y);
}

/* 笑脸按钮：平时微笑，赢了戴墨镜，输了晕过去 */
static void face_draw(sk_widget *w, sk_canvas *c, void *user)
{
    mine_app *m = user;
    float cx = (float)w->r.x + (float)w->r.w / 2, cy = (float)w->r.y + (float)w->r.h / 2;
    sk_rough_style s;
    sk_style_hatched(&s, SK_WITH_ALPHA(SK_YELLOW, (w->state & SK_STATE_HOVER) ? 0xFF : SK_IS_DARK ? 0x70 : 0xB0), w->seed);
    s.hachure_gap = 3.5f;
    sk_rough_circle(c, cx, cy, 36, &s);
    sk_color ink = SK_INK;
    if (m->b.state == ST_LOST) {
        for (int k = -1; k <= 1; k += 2) {
            float x = cx + (float)k * 7;
            sk_line_aa(c, x - 3, cy - 7, x + 3, cy - 1, 1.8f, ink);
            sk_line_aa(c, x + 3, cy - 7, x - 3, cy - 1, 1.8f, ink);
        }
        sk_circle_aa(c, cx, cy + 8, 3, 1.6f, ink);
        return;
    }
    if (m->b.state == ST_WON) {
        sk_fill_rect(c, sk_rect_make((int)cx - 12, (int)cy - 7, 10, 6), ink);
        sk_fill_rect(c, sk_rect_make((int)cx + 2, (int)cy - 7, 10, 6), ink);
        sk_line_aa(c, cx - 14, cy - 7, cx + 14, cy - 7, 1.8f, ink);
    } else {
        sk_fill_circle_aa(c, cx - 6, cy - 4, 2, ink);
        sk_fill_circle_aa(c, cx + 6, cy - 4, 2, ink);
    }
    sk_pointf mouth[4] = { { cx - 8, cy + 5 }, { cx - 3, cy + 10 }, { cx + 3, cy + 10 }, { cx + 8, cy + 5 } };
    sk_brush_stroke(c, mouth, 4, 1.8f, 1.8f, ink, 0, 7);
}

/* ---------- 流程 ---------- */

static void changed(int x, int y, void *user)
{
    mine_app *m = user;
    sk_ui_invalidate(m->ui, cell_rect(m, x, y));
}

static void dump(mine_app *m, const char *what)
{
    static const char *const st[] = { "ready", "playing", "won", "lost" };
    if (!m->debug)
        return;
    printf("skmine: %s %s opened=%d flags=%d\n", what, st[m->b.state], m->b.opened, m->b.flags);
    for (int y = 0; y < m->b.h; y++) {
        printf("skmine: row ");
        for (int x = 0; x < m->b.w; x++) {
            uint8_t v = m->b.cell[y][x];
            putchar(v & CELL_MINE ? '*' : (v & CELL_OPEN) ? '0' + m->b.num[y][x] : '.');
        }
        putchar('\n');
    }
    fflush(stdout);
}

static void update_labels(mine_app *m)
{
    char t[96];
    snprintf(t, sizeof t, "剩 %d", m->b.mines - m->b.flags);
    sk_widget_set_text(m->left, t);
    snprintf(t, sizeof t, "%d 秒", m->seconds);
    sk_widget_set_text(m->clock, t);
    if (m->b.state == ST_LOST)
        snprintf(t, sizeof t, "踩到雷了！点笑脸再来一局");
    else if (m->b.state == ST_WON)
        snprintf(t, sizeof t, m->best[m->level] == m->seconds ? "赢了！%d 秒，最快纪录" : "赢了！用了 %d 秒", m->seconds);
    else if (m->best[m->level])
        snprintf(t, sizeof t, "左键翻开 右键插旗 · 最快 %d 秒", m->best[m->level]);
    else
        snprintf(t, sizeof t, "左键翻开 · 右键插旗");
    sk_widget_set_text(m->note, t);
}

static void stop_timer(mine_app *m)
{
    if (m->timer)
        sk_app_remove_timer(m->app, m->timer);
    m->timer = 0;
}

static void on_tick(sk_app *app, void *user)
{
    (void)app;
    mine_app *m = user;
    m->seconds = SK_MIN((int)((sk_now_ms() - m->start_ms) / 1000), 9999);
    update_labels(m);
}

static void new_game(mine_app *m)
{
    stop_timer(m);
    uint32_t seed = m->seed ? (uint32_t)m->seed : sk_hash_u32((uint32_t)sk_now_ms(), (uint32_t)getpid() + ++m->games);
    board_new(&m->b, levels[m->level].w, levels[m->level].h, levels[m->level].mines, seed);
    m->seconds = 0;
    m->hx = m->hy = -1;
    update_labels(m);
    sk_widget_invalidate(m->grid);
    sk_widget_invalidate(m->face);
}

static void after_move(mine_app *m, int before, const char *what)
{
    if (before == ST_READY && m->b.state != ST_READY) {
        m->start_ms = sk_now_ms();
        m->timer = sk_app_add_timer(m->app, 1000, 1, on_tick, m);
    }
    if (m->b.state >= ST_WON && before < ST_WON) {
        stop_timer(m);
        m->seconds = SK_MAX(1, (int)((sk_now_ms() - m->start_ms + 500) / 1000));
        if (m->b.state == ST_WON && (!m->best[m->level] || m->seconds < m->best[m->level])) {
            m->best[m->level] = m->seconds;
            best_save(m);
        }
        sk_widget_invalidate(m->face);
    }
    update_labels(m);
    dump(m, what);
}

static int grid_event(sk_widget *w, const sk_event *e, void *user)
{
    mine_app *m = user;
    if (e->type != SK_EVENT_MOUSE)
        return 0;
    int x = (e->mouse.x - w->r.x) / CELL, y = (e->mouse.y - w->r.y) / CELL;
    int in = e->mouse.x >= w->r.x && e->mouse.y >= w->r.y && x < m->b.w && y < m->b.h && e->mouse.kind != SK_MOUSE_LEAVE;
    int nx = in ? x : -1, ny = in ? y : -1;
    if (nx != m->hx || ny != m->hy) {
        int ox = m->hx, oy = m->hy;
        m->hx = nx;
        m->hy = ny;
        if (ox >= 0)
            changed(ox, oy, m);
        if (nx >= 0)
            changed(nx, ny, m);
    }
    if (e->mouse.kind != SK_MOUSE_DOWN || !in)
        return 1;
    int before = m->b.state;
    if (e->mouse.button == SK_BUTTON_RIGHT) {
        board_toggle_flag(&m->b, x, y, changed, m);
        after_move(m, before, "flag");
    } else if (e->mouse.button == SK_BUTTON_MIDDLE || (e->mouse.clicks == 2 && (m->b.cell[y][x] & CELL_OPEN))) {
        board_chord(&m->b, x, y, changed, m);
        after_move(m, before, "chord");
    } else {
        board_open(&m->b, x, y, changed, m);
        after_move(m, before, "open");
    }
    return 1;
}

static int face_event(sk_widget *w, const sk_event *e, void *user)
{
    if (e->type == SK_EVENT_MOUSE && (e->mouse.kind == SK_MOUSE_ENTER || e->mouse.kind == SK_MOUSE_LEAVE))
        sk_widget_invalidate(w);
    if (e->type != SK_EVENT_MOUSE || e->mouse.kind != SK_MOUSE_DOWN || e->mouse.button != SK_BUTTON_LEFT)
        return 0;
    new_game(user);
    dump(user, "new");
    return 1;
}

static int on_event(sk_window *win, const sk_event *e, void *user)
{
    (void)win;
    if (e->type == SK_EVENT_KEY && e->key.state == 1 && (e->key.keycode == KEY_F2 || e->key.codepoint == ' ')) {
        new_game(user);
        dump(user, "new");
        return 1;
    }
    return 0;
}

static int win_w(int level) { return SK_MAX(levels[level].w * CELL + 2 * PAD, 340); }
static int win_h(int level) { return TOP + levels[level].h * CELL + 44; }

static int build(mine_app *m);

/* 换难度：窗口大小也要变。协议里窗口尺寸由服务器说了算（用户拖动时），程序想换尺寸就开一扇新窗口 */
static void on_level(sk_widget *w, void *user)
{
    mine_app *m = user;
    int l = sk_tabs_active(w);
    if (l == m->level)
        return;
    int old_level = m->level;
    sk_window *old_win = m->win;
    sk_ui *old_ui = m->ui;
    stop_timer(m);
    m->level = l;
    if (build(m) != 0) {                     /* 开不出新窗口：留在原来的难度 */
        m->level = old_level;
        m->win = old_win;
        m->ui = old_ui;
        return;
    }
    sk_window_destroy(old_win);
    sk_ui_free(old_ui);
    dump(m, "new");
}

static void flag_icon_draw(sk_widget *w, sk_canvas *c, void *user)
{
    (void)user;
    draw_flag(c, w->r, w->seed);
}

static int build(mine_app *m)
{
    static const char *const names[3] = { "初级", "中级", "高级" };
    int W = win_w(m->level), H = win_h(m->level);
    m->win = sk_window_create(m->app, "扫雷", W, H, SK_WIN_CENTER, SK_TEAL);
    if (!m->win)
        return -1;
    m->ui = sk_ui_new(m->win);
    if (!m->ui) {
        sk_window_destroy(m->win);
        return -1;
    }
    int gw = levels[m->level].w * CELL, gh = levels[m->level].h * CELL;
    m->tabs = sk_tabs_new(m->ui, sk_rect_make(PAD - 6, 4, W - 2 * PAD + 12, 32), names, 3, NULL, m);
    sk_tabs_set_active(m->tabs, m->level);
    sk_widget_set_callbacks(m->tabs, NULL, on_level, m);
    sk_custom_new(m->ui, sk_rect_make(PAD, 50, CELL, CELL), flag_icon_draw, NULL, 0, m);
    m->left = sk_label_new(m->ui, sk_rect_make(PAD + 34, 46, 80, 40), "", SK_FONT_TITLE, SK_ALIGN_LEFT);
    m->clock = sk_label_new(m->ui, sk_rect_make(W - PAD - 100, 46, 100, 40), "", SK_FONT_TITLE, SK_ALIGN_RIGHT);
    m->face = sk_custom_new(m->ui, sk_rect_make(W / 2 - 21, 45, 42, 42), face_draw, face_event, 0, m);
    m->grid = sk_custom_new(m->ui, sk_rect_make((W - gw) / 2, TOP, gw, gh), grid_draw, grid_event, 0, m);
    m->note = sk_label_new(m->ui, sk_rect_make(PAD, TOP + gh + 10, W - 2 * PAD, 26), "", SK_FONT_UI, SK_ALIGN_CENTER);
    sk_label_set_color(m->note, SK_INK_SOFT);
    sk_ui_set_handler(m->ui, on_event, m);
    new_game(m);
    if (m->debug) {
        printf("skmine: geom grid %d %d %d\n", m->grid->r.x, m->grid->r.y, CELL);
        fflush(stdout);
    }
    return 0;
}

int main(void)
{
    static mine_app m;
    const char *e = getenv("SKMINE_DEBUG");
    m.debug = e && *e && strcmp(e, "0");
    e = getenv("SKMINE_SEED");
    m.seed = e ? atoi(e) : 0;
    m.app = sk_app_connect("skmine");
    if (!m.app)
        return 1;
    best_load(&m);
    if (build(&m) != 0) {
        sk_app_disconnect(m.app);
        return 1;
    }
    int rc = sk_app_run(m.app);
    sk_ui_free(m.ui);
    sk_app_disconnect(m.app);
    return rc;
}
