/*
 * settings.c — 系统设置：主题、桌面纸张、涂鸦、音量
 *
 * sketchd 是设置文件唯一的写者（见 common/sksettings.h）。任何地方想改设置——桌面右键菜单、
 * 任务栏的音量面板、“设置”应用发来的 SK_REQ_SET_SETTING——都走 settings_set()：
 *     检查值是否合法 → 生效 → 写进文件 → 广播 SK_EV_SETTING 给所有应用
 * 主题的广播值是“正在生效的”主题：选了 auto（早晚自动切换）时，应用只需要知道现在该用哪一套颜色。
 */
#define _GNU_SOURCE
#include "sketchd.h"
#include "sksettings.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define VOLUME_SAVE_DELAY 500      /* 拖动音量滑块时每秒会变几十次：停下来半秒后才写文件 */

enum { MODE_PAPER = 0, MODE_BOARD, MODE_AUTO, MODE_COUNT };
static const char *const g_mode_names[MODE_COUNT] = { "paper", "board", "auto" };

static int      g_mode;
static int      g_volume = SK_VOLUME_DEFAULT;
static int      g_unmuted = SK_VOLUME_DEFAULT;     /* 静音之前的音量 */
static uint64_t g_save_at;

static int effective_theme(void)
{
    if (g_mode != MODE_AUTO)
        return g_mode == MODE_BOARD ? SK_THEME_BOARD : SK_THEME_PAPER;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    return tm.tm_hour >= 19 || tm.tm_hour < 7 ? SK_THEME_BOARD : SK_THEME_PAPER;
}

static void apply_theme(void)
{
    if (!sk_theme_set(effective_theme()))
        return;
    /* 所有预先画好的图层都是旧颜色：全部重画一遍 */
    menu_close_all();
    desktop_redraw();
    taskbar_redraw();
    wm_theme_changed();
    comp_damage_all();
    server_broadcast_setting("theme", SK_IS_DARK ? "board" : "paper");
}

static void save(const char *key, const char *value)
{
    if (sk_setting_set(key, value) != 0)
        sk_log("settings: 保存 %s 失败: %s", key, strerror(errno));
}

static void save_volume(void)
{
    char v[16];
    g_save_at = 0;
    snprintf(v, sizeof v, "%d", g_volume);
    save("volume", v);
}

void settings_init(void)
{
    char v[SK_SETTING_VALUE_MAX];
    sk_setting_get("theme", v, sizeof v, "paper");
    for (int i = 0; i < MODE_COUNT; i++)
        if (strcmp(v, g_mode_names[i]) == 0)
            g_mode = i;
    sk_theme_set(effective_theme());
    sk_setting_get("wallpaper", v, sizeof v, "grid");
    desktop_set_wallpaper(v);
    desktop_set_doodles(sk_setting_get_int("doodles", 1));
    g_volume = SK_CLAMP(sk_setting_get_int("volume", SK_VOLUME_DEFAULT), 0, 100);
    if (g_volume)
        g_unmuted = g_volume;
    sk_sound_set_volume(g_volume);       /* 没有声卡时失败，无所谓 */
}

void settings_shutdown(void)
{
    if (g_save_at)
        save_volume();
}

int settings_set(const char *key, const char *value)
{
    if (strcmp(key, "theme") == 0) {
        for (int i = 0; i < MODE_COUNT; i++)
            if (strcmp(value, g_mode_names[i]) == 0) {
                g_mode = i;
                save(key, value);
                apply_theme();
                return 0;
            }
        return -1;
    }
    if (strcmp(key, "wallpaper") == 0) {
        if (desktop_set_wallpaper(value) != 0)
            return -1;
    } else if (strcmp(key, "doodles") == 0) {
        if (strcmp(value, "0") && strcmp(value, "1"))
            return -1;
        desktop_set_doodles(value[0] == '1');
    } else if (strcmp(key, "volume") == 0) {
        char *end;
        long n = strtol(value, &end, 10);
        if (!*value || *end)
            return -1;
        settings_set_volume((int)SK_CLAMP(n, 0, 100));
        return 0;
    } else {
        return -1;
    }
    save(key, value);
    server_broadcast_setting(key, value);
    return 0;
}

void settings_toggle_theme(void) { settings_set("theme", SK_IS_DARK ? "paper" : "board"); }

int settings_volume(void) { return g_volume; }

void settings_set_volume(int percent)
{
    percent = SK_CLAMP(percent, 0, 100);
    if (percent == g_volume)
        return;
    g_volume = percent;
    if (percent)
        g_unmuted = percent;
    sk_sound_set_volume(percent);
    g_save_at = skd_now_ms() + VOLUME_SAVE_DELAY;
    char v[16];
    snprintf(v, sizeof v, "%d", percent);
    server_broadcast_setting("volume", v);
    taskbar_volume_changed();
    panel_volume_changed();
}

void settings_toggle_mute(void) { settings_set_volume(g_volume ? 0 : g_unmuted); }

int settings_timeout_ms(void)
{
    if (!g_save_at)
        return -1;
    uint64_t now = skd_now_ms();
    return now >= g_save_at ? 0 : (int)(g_save_at - now);
}

void settings_tick(void)
{
    if (g_save_at && skd_now_ms() >= g_save_at)
        save_volume();
}

void settings_minute(void) { apply_theme(); }     /* auto 模式：看看是不是该换了 */
