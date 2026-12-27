/*
 * skcalc — 计算器：一张草稿纸，写下整个算式，按等号得到答案
 *
 * 上面的“草稿纸”保留最近几条算过的式子，点一条就能把它的结果接着用。
 * 鼠标点按键或者直接用键盘打字都行；求值在 calc.c。
 *
 * 调试：SKCALC_DEBUG=1 时打印每次计算，格式 “skcalc: 算式 = 结果”。
 */
#include "calc.h"

#include <sketch/ui.h>
#include <skutil.h>

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 340
#define H 520
#define PAPER_H 168
#define NHIST 4
#define EXPR_MAX 96

typedef struct {
    sk_app *app;
    sk_ui  *ui;
    sk_widget *paper;
    char expr[EXPR_MAX];
    char hist[NHIST][EXPR_MAX + 48];
    char res[NHIST][40];
    int  nhist;
    int  fresh;              /* 刚按过等号：接着打数字 = 开始新的算式，打运算符 = 用结果接着算 */
    const char *err;
    int  debug;
} calc_app;

static const char *const keys[20] = {
    "C", "(", ")", "÷",  "7", "8", "9", "×",  "4", "5", "6", "−",  "1", "2", "3", "+",  "0", ".", "⌫", "=",
};

static void put(calc_app *a, const char *t)
{
    int is_op = strchr("+-*/^%", t[0]) || !strcmp(t, "×") || !strcmp(t, "÷") || !strcmp(t, "−");
    if (a->fresh && !is_op)
        a->expr[0] = 0;
    a->fresh = 0;
    a->err = NULL;
    if (strlen(a->expr) + strlen(t) + 1 < sizeof a->expr)
        strcat(a->expr, t);
    sk_widget_invalidate(a->paper);
}

static void backspace(calc_app *a)
{
    int n = (int)strlen(a->expr);
    a->fresh = 0;
    a->err = NULL;
    while (n > 0 && ((unsigned char)a->expr[--n] & 0xC0) == 0x80)       /* 退掉一个完整的 UTF-8 字符 */
        ;
    a->expr[n] = 0;
    sk_widget_invalidate(a->paper);
}

static void clear_all(calc_app *a)
{
    if (!a->expr[0])
        a->nhist = 0;        /* 再按一次 C：连草稿也擦掉 */
    a->expr[0] = 0;
    a->err = NULL;
    a->fresh = 0;
    sk_widget_invalidate(a->paper);
}

static void equals(calc_app *a)
{
    double v;
    if (!a->expr[0] || a->fresh)
        return;
    if (calc_eval(a->expr, &v, &a->err) == 0) {
        if (a->nhist == NHIST) {
            memmove(a->hist[0], a->hist[1], sizeof a->hist - sizeof a->hist[0]);
            memmove(a->res[0], a->res[1], sizeof a->res - sizeof a->res[0]);
            a->nhist--;
        }
        char r[40];
        calc_format(v, r, sizeof r);
        snprintf(a->hist[a->nhist], sizeof a->hist[0], "%s = %s", a->expr, r);
        sk_strlcpy(a->res[a->nhist], r, sizeof a->res[0]);
        if (a->debug)
            printf("skcalc: %s\n", a->hist[a->nhist]);
        sk_strlcpy(a->expr, r, sizeof a->expr);
        a->nhist++;
        a->fresh = 1;
    } else if (a->debug) {
        printf("skcalc: error %s\n", a->err);
    }
    fflush(stdout);
    sk_widget_invalidate(a->paper);
}

static void on_key_button(sk_widget *w, void *user)
{
    calc_app *a = user;
    const char *k = keys[w->id];
    if (!strcmp(k, "C"))
        clear_all(a);
    else if (!strcmp(k, "⌫"))
        backspace(a);
    else if (!strcmp(k, "="))
        equals(a);
    else
        put(a, k);
    /* 不把键盘焦点留在按钮上：否则接着按回车会变成“再点一次这个按钮”，而不是等号 */
    sk_ui_focus(a->ui, NULL);
}

/* 靠右对齐；太长时露出末尾 */
static void text_right(sk_canvas *c, const sk_font *f, sk_rect r, const char *t, sk_color col)
{
    int tw = sk_text_width(f, t);
    sk_rect old = sk_push_clip(c, r);
    sk_draw_text(c, f, r.x + r.w - tw, r.y + (r.h + sk_font_ascent(f)) / 2 - 3, t, col);
    sk_pop_clip(c, old);
}

static void paper_draw(sk_widget *w, sk_canvas *c, void *user)
{
    calc_app *a = user;
    sk_rect r = w->r;
    sk_draw_textbox_frame(c, r, 0, w->seed);
    for (int i = 1; i <= NHIST; i++)
        sk_hline(c, r.x + 6, r.x + r.w - 7, r.y + 4 + i * 25, sk_mix(SK_PAPER, SK_BLUE, 50));
    const sk_font *ui = sk_font_get(SK_FONT_UI);
    for (int i = 0; i < a->nhist; i++)
        text_right(c, ui, sk_rect_make(r.x + 10, r.y + 5 + (NHIST - a->nhist + i) * 25, r.w - 22, 24), a->hist[i], SK_INK_SOFT);
    sk_rect line = sk_rect_make(r.x + 10, r.y + 112, r.w - 24, 46);
    if (a->err)
        text_right(c, sk_font_get(SK_FONT_TITLE), line, a->err, SK_RED);
    else
        text_right(c, sk_font_get(sk_text_width(sk_font_get(SK_FONT_LARGE), a->expr) > line.w ? SK_FONT_TITLE : SK_FONT_LARGE),
                   line, a->expr[0] ? a->expr : "0", a->expr[0] ? SK_INK : SK_INK_FAINT);
}

static int paper_event(sk_widget *w, const sk_event *e, void *user)
{
    calc_app *a = user;
    if (e->type != SK_EVENT_MOUSE || e->mouse.kind != SK_MOUSE_DOWN || e->mouse.button != SK_BUTTON_LEFT)
        return 0;
    int i = (e->mouse.y - w->r.y - 5) / 25 - (NHIST - a->nhist);
    if (i >= 0 && i < a->nhist) {
        a->fresh = 0;
        put(a, a->res[i]);
    }
    return 1;
}

static int on_event(sk_window *win, const sk_event *e, void *user)
{
    (void)win;
    calc_app *a = user;
    if (e->type != SK_EVENT_KEY || !e->key.state || (e->key.modifiers & (SK_MOD_CTRL | SK_MOD_ALT | SK_MOD_SUPER)))
        return 0;
    uint32_t cp = e->key.codepoint;
    if (e->key.keycode == KEY_BACKSPACE) {
        backspace(a);
    } else if (e->key.keycode == KEY_ESC || e->key.keycode == KEY_DELETE) {
        clear_all(a);
    } else if (cp == '\r' || cp == '=') {
        equals(a);
    } else if (cp == '*' || cp == '/' || cp == '-') {
        put(a, cp == '*' ? "×" : cp == '/' ? "÷" : "−");
    } else if ((cp >= '0' && cp <= '9') || (cp && cp < 0x7F && strchr("+^%().", (int)cp))) {
        char t[2] = { (char)cp, 0 };
        put(a, t);
    } else {
        return 0;
    }
    return 1;
}

int main(void)
{
    static calc_app a;
    const char *dbg = getenv("SKCALC_DEBUG");
    a.debug = dbg && *dbg && strcmp(dbg, "0");
    a.app = sk_app_connect("skcalc");
    if (!a.app)
        return 1;
    sk_window *win = sk_window_create(a.app, "计算器", W, H, 0, SK_GREEN);
    if (!win || !(a.ui = sk_ui_new(win))) {
        sk_app_disconnect(a.app);
        return 1;
    }
    a.paper = sk_custom_new(a.ui, sk_rect_make(14, 12, W - 28, PAPER_H), paper_draw, paper_event, 0, &a);
    for (int i = 0; i < 20; i++) {
        sk_widget *b = sk_button_new(a.ui, sk_rect_make(14 + (i % 4) * 79, PAPER_H + 26 + (i / 4) * 64, 74, 58),
                                     strcmp(keys[i], "⌫") ? keys[i] : "退格", on_key_button, &a);
        b->id = i;
        sk_widget_set_accent(b, i == 19 ? SK_ORANGE : i % 4 == 3 ? SK_TEAL : i < 3 || i == 18 ? SK_RED : SK_BLUE);
    }
    sk_ui_set_handler(a.ui, on_event, &a);
    int rc = sk_app_run(a.app);
    sk_ui_free(a.ui);
    sk_app_disconnect(a.app);
    return rc;
}
