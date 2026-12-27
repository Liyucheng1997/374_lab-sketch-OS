/*
 * sk2048 — 2048：方向键（或 WASD、按住鼠标滑动）把所有方块推向一边，相同的合二为一
 *
 * 动画怎么做到不卡：滑动只持续 110 毫秒，位置按“现在的时刻”算，而不是“第几帧”——
 * 网页版的模拟器慢，画不满帧时就少画几帧，但总时长不变，手感不会变拖沓。
 * 动画期间来的按键立刻结束当前动画再处理，所以连按也不丢。
 *
 * 方块不是每一帧都重新“手绘”：每种数字先画一次存成贴图，动画时只贴图；整个棋盘先在离屏画布上拼好，
 * 再一次拷进窗口，显示服务器不会看到画了一半的样子。
 *
 * 局面和最高分保存在 ~/.config/sketch/2048.txt，关掉再开可以接着玩。Ctrl+Z / “撤销”退一步。
 *
 * 调试：SK2048_DEBUG=1 每走一步打印 “sk2048: score 分数 格子…”；SK2048_SEED=数字 固定随机数。
 */
#define _GNU_SOURCE
#include <sketch/ui.h>
#include <skutil.h>

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define N      4
#define TILE   92
#define GAP    10
#define BOARD  (N * TILE + (N + 1) * GAP)
#define PAD    18
#define TOP    84
#define W      (BOARD + 2 * PAD)
#define H      (TOP + BOARD + 46)
#define SLIDE_MS 110
#define POP_MS   90

typedef struct { int cell[N][N]; int score; } state;
typedef struct { int v, fx, fy, tx, ty; } mover;       /* 动画：一个方块从 f 滑到 t */

typedef struct {
    sk_app *app;
    sk_ui *ui;
    sk_widget *board, *score, *note, *undo_btn;
    state cur, prev;
    int can_undo, best, over, won;
    mover mv[N * N];
    int nmv;
    int fresh_x, fresh_y;                /* 刚长出来的方块 */
    uint8_t merged[N][N];
    int timer;
    uint64_t t0;
    int dragging, dx0, dy0;
    uint32_t rng;
    int debug;
    sk_canvas *off;                      /* 离屏画布：整个棋盘 */
    sk_canvas *empty;                    /* 空棋盘（底板 + 16 个空格） */
    sk_canvas *sprite[18];               /* 2^1 .. 2^17 的方块贴图 */
} game;

static uint32_t rnd(game *g)
{
    g->rng ^= g->rng << 13;
    g->rng ^= g->rng >> 17;
    g->rng ^= g->rng << 5;
    return g->rng;
}

/* ---------- 规则 ---------- */

static void spawn(game *g)
{
    int free_n = 0;
    for (int i = 0; i < N * N; i++)
        free_n += !g->cur.cell[i / N][i % N];
    if (!free_n)
        return;
    int k = (int)(rnd(g) % (uint32_t)free_n);
    for (int i = 0; i < N * N; i++)
        if (!g->cur.cell[i / N][i % N] && k-- == 0) {
            g->cur.cell[i / N][i % N] = rnd(g) % 10 ? 2 : 4;
            g->fresh_x = i % N;
            g->fresh_y = i / N;
            return;
        }
}

static int stuck(const state *s)
{
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int v = s->cell[y][x];
            if (!v || (x + 1 < N && s->cell[y][x + 1] == v) || (y + 1 < N && s->cell[y + 1][x] == v))
                return 0;
        }
    return 1;
}

/* 往 (dx,dy) 推。四个方向共用一份代码：沿着推的方向从最前面那格开始数 */
static int push(game *g, int dx, int dy)
{
    state next = { .score = g->cur.score };
    int moved = 0;
    g->nmv = 0;
    memset(g->merged, 0, sizeof g->merged);
    for (int line = 0; line < N; line++) {
        int out = 0, last = 0;           /* 下一个空位；上一个放下的、还能合并的数字 */
        for (int i = 0; i < N; i++) {
            int x = dx ? (dx > 0 ? N - 1 - i : i) : line, y = dy ? (dy > 0 ? N - 1 - i : i) : line;
            int v = g->cur.cell[y][x];
            if (!v)
                continue;
            int merge = v == last, slot = merge ? out - 1 : out;
            int tx = dx ? (dx > 0 ? N - 1 - slot : slot) : line, ty = dy ? (dy > 0 ? N - 1 - slot : slot) : line;
            if (merge) {
                next.cell[ty][tx] = v * 2;
                next.score += v * 2;
                g->merged[ty][tx] = 1;
                g->won |= v * 2 == 2048;
                last = 0;                /* 一次只合并一对：2 2 4 推成 4 4，不会一口气变 8 */
            } else {
                next.cell[ty][tx] = v;
                last = v;
                out++;
            }
            moved |= tx != x || ty != y;
            g->mv[g->nmv++] = (mover){ v, x, y, tx, ty };
        }
    }
    if (!moved)
        return 0;
    g->prev = g->cur;
    g->can_undo = 1;
    g->cur = next;
    spawn(g);
    g->best = SK_MAX(g->best, g->cur.score);
    g->over = stuck(&g->cur);
    return 1;
}

/* ---------- 存档 ---------- */

static void save_path(char *dir, size_t dn, char *file, size_t fn)
{
    const char *home = getenv("HOME");
    snprintf(dir, dn, "%s/.config/sketch", home && *home ? home : "/root");
    snprintf(file, fn, "%s/2048.txt", dir);
}

static void save(const game *g)
{
    char dir[256], file[300], t[256];
    save_path(dir, sizeof dir, file, sizeof file);
    int n = snprintf(t, sizeof t, "%d %d", g->best, g->cur.score);
    for (int i = 0; i < N * N; i++)
        n += snprintf(t + n, sizeof t - (size_t)n, " %d", g->cur.cell[i / N][i % N]);
    n += snprintf(t + n, sizeof t - (size_t)n, "\n");
    if (sk_mkdir_p(dir, 0755) != 0 || sk_write_file(file, t, (size_t)n) != 0)
        sk_log("sk2048: 存档失败");
}

static int load(game *g)
{
    char dir[256], file[300];
    save_path(dir, sizeof dir, file, sizeof file);
    char *t = sk_read_file(file, NULL), *p = t;
    int v[2 + N * N], n = 0, tiles = 0;
    while (p && n < 2 + N * N) {
        char *end;
        long x = strtol(p, &end, 10);
        if (end == p || x < 0 || x > 100000000)
            break;
        v[n++] = (int)x;
        p = end;
    }
    free(t);
    if (n >= 1)
        g->best = v[0];
    if (n != 2 + N * N)
        return 0;
    for (int i = 0; i < N * N; i++) {
        int x = v[2 + i];
        if (x && (x < 2 || x > 131072 || (x & (x - 1))))       /* 只认 2 的幂：坏掉的存档不要 */
            return 0;
        tiles += x != 0;
    }
    if (!tiles)
        return 0;
    g->cur.score = v[1];
    for (int i = 0; i < N * N; i++)
        g->cur.cell[i / N][i % N] = v[2 + i];
    g->over = stuck(&g->cur);
    return 1;
}

/* ---------- 画 ---------- */

static sk_color tile_color(int v)
{
    static const sk_color cols[] = { SK_RGB(0x9A, 0xA4, 0x9E), SK_YELLOW, SK_ORANGE, SK_RED, SK_PINK, SK_PURPLE, SK_BLUE, SK_TEAL, SK_GREEN, SK_ORANGE, SK_RED };
    int k = 0;
    while (v > 2 && k < 10) {
        v >>= 1;
        k++;
    }
    return cols[k];
}

static void draw_tile(sk_canvas *c, float x, float y, float size, int v)
{
    uint32_t seed = sk_hash_u32((uint32_t)v, 0x2048u);
    sk_color col = tile_color(v);
    sk_rough_style s;
    sk_rough_default(&s);
    s.seed = seed;
    s.fill_style = SK_FILL_SOLID;
    s.fill = sk_mix(SK_PAPER, col, SK_IS_DARK ? 70 : 60);
    s.stroke_width = 0;
    sk_rough_round_rect(c, x, y, size, size, 10, &s);
    s.fill_style = SK_FILL_HACHURE;            /* 数越大涂得越密 */
    s.fill = SK_WITH_ALPHA(col, 0xA0);
    s.hachure_gap = v >= 512 ? 4.0f : v >= 32 ? 5.5f : 8.0f;
    sk_rough_round_rect(c, x + 2, y + 2, size - 4, size - 4, 9, &s);
    s.fill_style = SK_FILL_NONE;
    s.stroke_width = 1.8f;
    sk_rough_round_rect(c, x, y, size, size, 10, &s);
    char t[12];
    snprintf(t, sizeof t, "%d", v);
    const sk_font *f = sk_font_get(SK_FONT_LARGE);
    sk_rect r = sk_rect_make((int)x, (int)y, (int)size, (int)size);
    int tw = sk_text_width(f, t), th = 34;
    sk_rough_style lab;                         /* 数字底下垫一小片纸，排线不干扰阅读 */
    sk_rough_default(&lab);
    lab.seed = seed + 1;
    lab.stroke_width = 0;
    lab.fill_style = SK_FILL_SOLID;
    lab.fill = SK_WITH_ALPHA(SK_PAPER, 0xD8);
    sk_rough_ellipse(c, x + size / 2, y + size / 2, (float)tw + 26, (float)th + 12, &lab);
    sk_draw_text_in_rect(c, f, r, t, SK_INK, SK_ALIGN_CENTER);
}

static int slot(int i) { return GAP + i * (TILE + GAP); }

#define SPR (TILE + 8)       /* 贴图四周留 4 像素给手绘线条出头 */

static void drop_cache(game *g)
{
    for (size_t i = 0; i < SK_ARRAY_LEN(g->sprite); i++) {
        sk_canvas_free(g->sprite[i]);
        g->sprite[i] = NULL;
    }
    sk_canvas_free(g->empty);
    g->empty = NULL;
}

static const sk_canvas *sprite(game *g, int v)
{
    int k = 0;
    while (v > 1 && k < 17) {
        v >>= 1;
        k++;
    }
    if (!g->sprite[k] && (g->sprite[k] = sk_canvas_new(SPR, SPR))) {
        sk_clear(g->sprite[k], SK_WITH_ALPHA(SK_PAPER_DARK, 0));
        draw_tile(g->sprite[k], 4, 4, TILE, 1 << k);
    }
    return g->sprite[k];
}

static void put_tile(game *g, int x, int y, int v)
{
    const sk_canvas *s = sprite(g, v);
    if (s)
        sk_blit_keyed(g->off, x - 4, y - 4, s, sk_rect_make(0, 0, SPR, SPR));
}

static const sk_canvas *empty_board(game *g)
{
    if (g->empty || !(g->empty = sk_canvas_new(BOARD, BOARD)))
        return g->empty;
    sk_canvas *c = g->empty;
    sk_paper_fill(c, sk_rect_make(0, 0, BOARD, BOARD), SK_PAPER, 3, 0x2050u);
    sk_rough_style s;
    sk_style_pencil(&s, 0x2049u);
    s.fill_style = SK_FILL_SOLID;
    s.fill = SK_PAPER_DARK;
    sk_rough_round_rect(c, 2, 2, BOARD - 4, BOARD - 4, 12, &s);
    s.stroke = SK_INK_FAINT;
    s.stroke_width = 1.0f;
    s.double_stroke = 0;
    s.fill_style = SK_FILL_NONE;
    for (int i = 0; i < N * N; i++) {
        s.seed = 0x3000u + (uint32_t)i;
        sk_rough_round_rect(c, (float)slot(i % N), (float)slot(i / N), TILE, TILE, 10, &s);
    }
    return c;
}

static void board_draw(sk_widget *w, sk_canvas *c, void *user)
{
    game *g = user;
    if (!g->off || !empty_board(g))
        return;
    sk_blit(g->off, 0, 0, g->empty, sk_rect_make(0, 0, BOARD, BOARD));
    int t = g->timer ? (int)(sk_now_ms() - g->t0) : SLIDE_MS + POP_MS;
    if (t < SLIDE_MS) {
        float u = (float)t / SLIDE_MS;
        u = 1 - (1 - u) * (1 - u);
        for (int i = 0; i < g->nmv; i++) {
            const mover *m = &g->mv[i];
            put_tile(g, slot(m->fx) + (int)((float)(slot(m->tx) - slot(m->fx)) * u),
                     slot(m->fy) + (int)((float)(slot(m->ty) - slot(m->fy)) * u), m->v);
        }
    } else {
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) {
                int v = g->cur.cell[y][x], X = slot(x), Y = slot(y);
                if (!v)
                    continue;
                if (t < SLIDE_MS + POP_MS && x == g->fresh_x && y == g->fresh_y) {
                    /* 新方块：从中心“擦”出来 */
                    int half = TILE / 2 * (t - SLIDE_MS) / POP_MS + 4;
                    sk_rect old = sk_push_clip(g->off, sk_rect_make(X + TILE / 2 - half, Y + TILE / 2 - half, 2 * half, 2 * half));
                    put_tile(g, X, Y, v);
                    sk_pop_clip(g->off, old);
                    continue;
                }
                if (t < SLIDE_MS + POP_MS && g->merged[y][x])      /* 合并：闪一圈荧光笔 */
                    sk_fill_rect(g->off, sk_rect_make(X - 4, Y - 4, TILE + 8, TILE + 8), SK_RGBA(0xF7, 0xE4, 0x63, 0xC0));
                put_tile(g, X, Y, v);
            }
    }
    if (g->over) {
        sk_fill_rect(g->off, sk_rect_make(3, 3, BOARD - 6, BOARD - 6), SK_WITH_ALPHA(SK_PAPER, 0xB0));
        sk_draw_text_in_rect(g->off, sk_font_get(SK_FONT_LARGE), sk_rect_make(0, BOARD / 2 - 50, BOARD, 50),
                             "推不动了", SK_INK, SK_ALIGN_CENTER);
        sk_draw_text_in_rect(g->off, sk_font_get(SK_FONT_UI), sk_rect_make(0, BOARD / 2 + 4, BOARD, 30),
                             "按“新的一局”，或者撤销一步换条路", SK_INK_SOFT, SK_ALIGN_CENTER);
    }
    sk_blit(c, w->r.x, w->r.y, g->off, sk_rect_make(0, 0, BOARD, BOARD));
}

/* ---------- 流程 ---------- */

static void refresh(game *g)
{
    char t[96];
    snprintf(t, sizeof t, "得分 %d　最高 %d", g->cur.score, g->best);
    sk_widget_set_text(g->score, t);
    sk_widget_set_text(g->note, g->won ? "合出 2048 了！还可以继续往上推" : "方向键推动方块，相同的数字会合并");
    sk_widget_set_enabled(g->undo_btn, g->can_undo);
    sk_widget_invalidate(g->board);
    if (g->debug) {
        printf("sk2048: score %d", g->cur.score);
        for (int i = 0; i < N * N; i++)
            printf(" %d", g->cur.cell[i / N][i % N]);
        printf(g->over ? " over\n" : "\n");
        fflush(stdout);
    }
}

static void stop_anim(game *g)
{
    if (g->timer)
        sk_app_remove_timer(g->app, g->timer);
    g->timer = 0;
    memset(g->merged, 0, sizeof g->merged);
    g->fresh_x = g->fresh_y = -1;
}

static void on_frame(sk_app *app, void *user)
{
    (void)app;
    game *g = user;
    if (sk_now_ms() - g->t0 >= SLIDE_MS + POP_MS)
        stop_anim(g);
    sk_widget_invalidate(g->board);
}

static void play(game *g, int dx, int dy)
{
    if (g->over)
        return;
    stop_anim(g);
    if (!push(g, dx, dy))
        return;
    g->t0 = sk_now_ms();
    g->timer = sk_app_add_timer(g->app, 16, 1, on_frame, g);
    save(g);
    refresh(g);
}

static void new_game(game *g)
{
    stop_anim(g);
    memset(&g->cur, 0, sizeof g->cur);
    g->can_undo = g->over = g->won = 0;
    spawn(g);
    spawn(g);
    g->fresh_x = g->fresh_y = -1;
}

static void on_new(sk_widget *w, void *user)
{
    (void)w;
    game *g = user;
    new_game(g);
    save(g);
    refresh(g);
    sk_ui_focus(g->ui, NULL);         /* 方向键、空格还是给棋盘用 */
}

static void on_undo(sk_widget *w, void *user)
{
    (void)w;
    game *g = user;
    if (g->can_undo) {
        stop_anim(g);
        g->cur = g->prev;
        g->can_undo = g->over = 0;
        save(g);
        refresh(g);
    }
    sk_ui_focus(g->ui, NULL);
}

static int board_event(sk_widget *w, const sk_event *e, void *user)
{
    (void)w;
    game *g = user;
    if (e->type != SK_EVENT_MOUSE)
        return 0;
    if (e->mouse.kind == SK_MOUSE_DOWN) {
        g->dragging = 1;
        g->dx0 = e->mouse.x;
        g->dy0 = e->mouse.y;
    } else if (e->mouse.kind == SK_MOUSE_UP && g->dragging) {
        int dx = e->mouse.x - g->dx0, dy = e->mouse.y - g->dy0;
        g->dragging = 0;
        if (abs(dx) > 24 || abs(dy) > 24) {
            if (abs(dx) > abs(dy))
                play(g, dx > 0 ? 1 : -1, 0);
            else
                play(g, 0, dy > 0 ? 1 : -1);
        }
    }
    return 1;
}

static int on_event(sk_window *win, const sk_event *e, void *user)
{
    (void)win;
    game *g = user;
    if (e->type == SK_EVENT_THEME) {
        drop_cache(g);
        return 1;
    }
    if (e->type != SK_EVENT_KEY || !e->key.state || (e->key.modifiers & (SK_MOD_ALT | SK_MOD_SUPER)))
        return 0;
    if (e->key.modifiers & SK_MOD_CTRL) {
        if (e->key.keycode != KEY_Z)
            return 0;
        on_undo(NULL, g);
        return 1;
    }
    switch (e->key.keycode) {
    case KEY_LEFT:  case KEY_A: play(g, -1, 0); return 1;
    case KEY_RIGHT: case KEY_D: play(g, 1, 0); return 1;
    case KEY_UP:    case KEY_W: play(g, 0, -1); return 1;
    case KEY_DOWN:  case KEY_S: play(g, 0, 1); return 1;
    case KEY_F2:    on_new(NULL, g); return 1;
    default:        return 0;
    }
}

int main(void)
{
    static game g;
    const char *e = getenv("SK2048_DEBUG");
    g.debug = e && *e && strcmp(e, "0");
    e = getenv("SK2048_SEED");
    g.rng = e && atoi(e) ? (uint32_t)atoi(e) : sk_hash_u32((uint32_t)sk_now_ms(), (uint32_t)getpid()) | 1;
    g.app = sk_app_connect("sk2048");
    if (!g.app)
        return 1;
    sk_window *win = sk_window_create(g.app, "2048", W, H, SK_WIN_CENTER, SK_ORANGE);
    if (!win || !(g.ui = sk_ui_new(win))) {
        sk_app_disconnect(g.app);
        return 1;
    }
    g.off = sk_canvas_new(BOARD, BOARD);
    g.score = sk_label_new(g.ui, sk_rect_make(PAD, 10, W - 2 * PAD, 28), "", SK_FONT_TITLE, SK_ALIGN_LEFT);
    sk_widget *nb = sk_button_new(g.ui, sk_rect_make(PAD, 42, 120, 32), "新的一局", on_new, &g);
    sk_widget_set_accent(nb, SK_GREEN);
    g.undo_btn = sk_button_new(g.ui, sk_rect_make(PAD + 130, 42, 84, 32), "撤销", on_undo, &g);
    sk_widget_set_accent(g.undo_btn, SK_ORANGE);
    g.board = sk_custom_new(g.ui, sk_rect_make(PAD, TOP, BOARD, BOARD), board_draw, board_event, 0, &g);
    g.note = sk_label_new(g.ui, sk_rect_make(PAD, TOP + BOARD + 10, W - 2 * PAD, 26), "", SK_FONT_UI, SK_ALIGN_CENTER);
    sk_label_set_color(g.note, SK_INK_SOFT);
    sk_ui_set_handler(g.ui, on_event, &g);
    if (!load(&g))
        new_game(&g);
    stop_anim(&g);
    refresh(&g);
    int rc = sk_app_run(g.app);
    drop_cache(&g);
    sk_canvas_free(g.off);
    sk_ui_free(g.ui);
    sk_app_disconnect(g.app);
    return rc;
}
