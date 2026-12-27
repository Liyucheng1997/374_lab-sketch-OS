#!/usr/bin/env python3
"""
test_skset.py — 系统设置 skset 的自动化测试（不需要 QEMU；模拟显示服务器代替 sketchd 广播设置）
    pick      点主题卡片、纸张卡片、涂鸦、拖音量滑块 → 发出正确的 SET_SETTING 请求
    follow    别处改了设置（广播）→ 界面跟着变，而且不会把同样的值再发回去
    load      启动时读设置文件
    python3 tests/apps/test_skset.py --bin <bin 目录> --out <截图目录>
"""
from apptest import check, App, settle, shot, pixel, run_tests, temp_home, shutil, os


def start(d, args, conf=""):
    home = temp_home()
    os.makedirs(os.path.join(home, ".config", "sketch"))
    with open(os.path.join(home, ".config", "sketch", "settings.conf"), "w") as f:
        f.write(conf)
    app = App(d, [os.path.join(args.bin, "skset")], env={"SKSET_DEBUG": "1", "HOME": home})
    win = d.wait_window(timeout=10, title="系统设置")
    settle(d, win)
    return app, win, home


def test_pick(d, args):
    app, win, home = start(d, args)
    shot(d, win, args, "skset-paper")
    light = pixel(win, 400, 20)
    d.click(win, 20 + 202 + 95, 100)
    settle(d, win)
    check(d.settings == [("theme", "board")], "点“黑板粉笔”：%s" % d.settings)
    check(sum(pixel(win, 400, 20)) < sum(light) - 300, "自己的窗口也变成了黑板")
    shot(d, win, args, "skset-board")
    d.click(win, 20 + 116 + 50, 250)
    d.click(win, 510, 251)
    settle(d, win)
    check(d.settings[1:] == [("wallpaper", "ruled"), ("doodles", "0")], "换横线、关涂鸦：%s" % d.settings[1:])
    d.settings.clear()
    d.drag(win, 26 + 352, 387, 26 + 120, 387)
    settle(d, win)
    vals = [int(v) for k, v in d.settings if k == "volume"]
    check(vals and 15 < vals[-1] < 40, "音量滑块：%s" % vals[-3:])
    app.stop()
    shutil.rmtree(home)


def test_follow(d, args):
    app, win, home = start(d, args)
    d.setting("volume", "10")
    d.setting("wallpaper", "kraft")
    d.setting("doodles", "0")
    d.setting("theme", "board")
    settle(d, win)
    shot(d, win, args, "skset-follow")
    check(d.settings == [], "跟随广播，不回发：%s" % d.settings)
    check(app.alive(), "程序还在运行")
    app.stop()
    shutil.rmtree(home)


def test_load(d, args):
    app, win, home = start(d, args, "# 注释\ntheme = auto\nwallpaper=blank\nvolume=0\n")
    shot(d, win, args, "skset-load")
    d.click(win, 20 + 116 * 2 + 50, 250)
    settle(d, win)
    check(d.settings == [("wallpaper", "blank")], "点已经选中的卡片也没关系")
    app.stop()
    shutil.rmtree(home)


if __name__ == "__main__":
    run_tests([("pick", test_pick), ("follow", test_follow), ("load", test_load)])
