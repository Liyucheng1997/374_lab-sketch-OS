/* board.h — 扫雷的棋盘规则（不碰界面） */
#ifndef SKMINE_BOARD_H
#define SKMINE_BOARD_H

#include <stdint.h>

#define MINE_MAX_W 22
#define MINE_MAX_H 16

enum { CELL_MINE = 1, CELL_OPEN = 2, CELL_FLAG = 4, CELL_BOOM = 8 };
enum { ST_READY = 0, ST_PLAYING, ST_WON, ST_LOST };

typedef struct {
    int     w, h, mines;
    int     state, opened, flags;
    uint32_t rng;
    uint8_t cell[MINE_MAX_H][MINE_MAX_W];
    uint8_t num[MINE_MAX_H][MINE_MAX_W];      /* 周围有几颗雷 */
} board;

/* 有格子变化时回调，界面据此只重画这一格 */
typedef void (*cell_fn)(int x, int y, void *user);

void board_new(board *b, int w, int h, int mines, uint32_t seed);
/* 翻开一格。第一下才布雷，并且保证它和周围一圈没有雷；空格会连片翻开 */
void board_open(board *b, int x, int y, cell_fn changed, void *user);
void board_toggle_flag(board *b, int x, int y, cell_fn changed, void *user);
/* 在已翻开的数字上双击：周围插的旗够数了，就把其余的都翻开 */
void board_chord(board *b, int x, int y, cell_fn changed, void *user);

#endif
