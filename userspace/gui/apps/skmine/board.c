/*
 * board.c — 扫雷的规则：布雷、连片翻开、插旗、胜负
 *
 * 连片翻开用一个显式的“待办队列”，不用递归：最坏情况要翻几百格，每格递归一层的话会占很多栈。
 */
#include "board.h"

#include <string.h>

#define FOR_AROUND(b, x, y, i, j)                                             \
    for (int j = (y) > 0 ? (y) - 1 : 0; j <= (y) + 1 && j < (b)->h; j++)      \
        for (int i = (x) > 0 ? (x) - 1 : 0; i <= (x) + 1 && i < (b)->w; i++)

static uint32_t next(board *b)
{
    b->rng ^= b->rng << 13;
    b->rng ^= b->rng >> 17;
    b->rng ^= b->rng << 5;
    return b->rng;
}

void board_new(board *b, int w, int h, int mines, uint32_t seed)
{
    memset(b, 0, sizeof *b);
    b->w = w;
    b->h = h;
    b->mines = mines;
    b->rng = seed ? seed : 1;
}

static void lay_mines(board *b, int sx, int sy)
{
    int left = b->mines;
    while (left > 0) {
        int x = (int)(next(b) % (uint32_t)b->w), y = (int)(next(b) % (uint32_t)b->h);
        int near = x >= sx - 1 && x <= sx + 1 && y >= sy - 1 && y <= sy + 1;
        if (near || (b->cell[y][x] & CELL_MINE))
            continue;
        b->cell[y][x] |= CELL_MINE;
        FOR_AROUND(b, x, y, i, j)
            b->num[j][i]++;
        left--;
    }
}

static void lose(board *b, int x, int y, cell_fn changed, void *user)
{
    b->state = ST_LOST;
    b->cell[y][x] |= CELL_BOOM;
    for (int j = 0; j < b->h; j++)
        for (int i = 0; i < b->w; i++)
            if (b->cell[j][i] & (CELL_MINE | CELL_FLAG))
                changed(i, j, user);
}

static void open_cells(board *b, int x, int y, cell_fn changed, void *user)
{
    static uint16_t queue[MINE_MAX_W * MINE_MAX_H];
    int head = 0, tail = 0;
    if (b->cell[y][x] & (CELL_OPEN | CELL_FLAG))
        return;
    b->cell[y][x] |= CELL_OPEN;            /* 入队时就标记，同一格不会进队两次，队列不会溢出 */
    queue[tail++] = (uint16_t)(y * MINE_MAX_W + x);
    while (head < tail) {
        int cx = queue[head] % MINE_MAX_W, cy = queue[head] / MINE_MAX_W;
        head++;
        changed(cx, cy, user);
        if (b->cell[cy][cx] & CELL_MINE) {
            lose(b, cx, cy, changed, user);
            return;
        }
        b->opened++;
        if (b->num[cy][cx])
            continue;
        FOR_AROUND(b, cx, cy, i, j)
            if (!(b->cell[j][i] & (CELL_OPEN | CELL_FLAG))) {
                b->cell[j][i] |= CELL_OPEN;
                queue[tail++] = (uint16_t)(j * MINE_MAX_W + i);
            }
    }
}

static void check_win(board *b, cell_fn changed, void *user)
{
    if (b->state != ST_PLAYING || b->opened != b->w * b->h - b->mines)
        return;
    b->state = ST_WON;
    for (int j = 0; j < b->h; j++)         /* 赢了：剩下的雷自动插上旗 */
        for (int i = 0; i < b->w; i++)
            if ((b->cell[j][i] & (CELL_MINE | CELL_FLAG)) == CELL_MINE) {
                b->cell[j][i] |= CELL_FLAG;
                b->flags++;
                changed(i, j, user);
            }
}

void board_open(board *b, int x, int y, cell_fn changed, void *user)
{
    if (b->state >= ST_WON || (b->cell[y][x] & (CELL_FLAG | CELL_OPEN)))
        return;
    if (b->state == ST_READY) {
        lay_mines(b, x, y);
        b->state = ST_PLAYING;
    }
    open_cells(b, x, y, changed, user);
    check_win(b, changed, user);
}

void board_toggle_flag(board *b, int x, int y, cell_fn changed, void *user)
{
    if (b->state >= ST_WON || (b->cell[y][x] & CELL_OPEN))
        return;
    b->cell[y][x] ^= CELL_FLAG;
    b->flags += (b->cell[y][x] & CELL_FLAG) ? 1 : -1;
    changed(x, y, user);
}

void board_chord(board *b, int x, int y, cell_fn changed, void *user)
{
    if (b->state != ST_PLAYING || !(b->cell[y][x] & CELL_OPEN) || !b->num[y][x])
        return;
    int flags = 0;
    FOR_AROUND(b, x, y, i, j)
        flags += (b->cell[j][i] & CELL_FLAG) != 0;
    if (flags != b->num[y][x])
        return;
    FOR_AROUND(b, x, y, i, j)
        if (b->state == ST_PLAYING)
            open_cells(b, i, j, changed, user);
    check_win(b, changed, user);
}
