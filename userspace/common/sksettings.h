/*
 * sksettings.h — 系统设置：一个 “键=值” 的文本文件，加上系统音量
 *
 * 设置保存在 ~/.config/sketch/settings.conf。只有 sketchd 会写它：应用想改设置时向 sketchd 发
 * SK_REQ_SET_SETTING，由 sketchd 保存、生效，再用 SK_EV_SETTING 告诉所有应用——
 * “一个写者”就不会有两个程序同时改文件、互相覆盖的问题。读则谁都可以直接读。
 *
 *   键          值                              含义
 *   theme       paper | board | auto            白纸铅笔 / 黑板粉笔 / 晚上 19 点到早上 7 点用黑板
 *   wallpaper   grid | ruled | blank | kraft    桌面纸张
 *   doodles     1 | 0                           桌面上的涂鸦（太阳、纸飞机……）
 *   volume      0..100                          系统音量
 */
#ifndef SKSETTINGS_H
#define SKSETTINGS_H

#include <stddef.h>

#define SK_SETTING_KEY_MAX   32
#define SK_SETTING_VALUE_MAX 64
#define SK_VOLUME_DEFAULT    80

/* 读一项设置到 buf；没有时填默认值 def 并返回 0，找到返回 1 */
int sk_setting_get(const char *key, char *buf, size_t n, const char *def);
int sk_setting_get_int(const char *key, int def);
/* 写一项设置（先写临时文件再 rename，断电也不会留下写了一半的文件）。成功 0 */
int sk_setting_set(const char *key, const char *value);

/* 把声卡混音器调到 percent（0..100）。没有声卡返回 -1 */
int sk_sound_set_volume(int percent);

#endif
