#!/usr/bin/env python3
"""
test_skmine.py — 扫雷 skmine 的自动化测试（不需要 QEMU）
被测程序在 SKMINE_DEBUG=1 时每步打印棋盘（雷用 * 标出来），测试照着它把一局下完。
    win       第一下不会踩雷；把没有雷的格子都翻开就赢；成绩写进文件
    lose      插旗的格子点不开；踩雷就输；空格键重来
    chord     在数字上双击，翻开周围其余的格子
    level     换到中级：窗口变大；黑板主题截图
    python3 tests/apps/test_skmine.py --bin <bin 目录> --out <截图目录>
"""
from apptest import check, App, settle, shot, run_tests, temp_home, shutil, os, re, md


class Game:
    def __init__(self, d, args, home, seed=7):
        self.d = d
        self.app = App(d, [os.path.join(args.bin, "skmine")],
                       env={"SKMINE_DEBUG": "1", "SKMINE_SEED": str(seed), "HOME": home})
        self.geom()

    def geom(self):
        m = re.search(r"grid (\d+) (\d+) (\d+)", self.app.expect(r"^skmine: geom"))
        self.gx, self.gy, self.c = map(int, m.groups())
        self.win = self.d.wait_window(timeout=10, title="扫雷")
        settle(self.d, self.win)

    def at(self, x, y):
        return self.gx + x * self.c + self.c // 2, self.gy + y * self.c + self.c // 2

    def state(self, rows=9):
        m = re.search(r"skmine: (\w+) (\w+) opened=(\d+) flags=(-?\d+)", self.app.expect(r"^skmine: \w+ \w+ opened"))
        self.st, self.opened, self.flags = m.group(2), int(m.group(3)), int(m.group(4))
        self.rows = [self.app.expect(r"^skmine: row").split("row ")[1] for _ in range(rows)]
        return self.st

    def click(self, x, y, button=md.BTN_LEFT, clicks=1):
        self.d.click(self.win, *self.at(x, y), button=button, clicks=clicks)
        return self.state(len(getattr(self, "rows", [0] * 9)))


def test_win(d, args):
    home = temp_home()
    g = Game(d, args, home)
    g.click(4, 4)
    check(g.st == "playing" and g.rows[4][4] == "0", "第一下点开的是空格（周围一圈没有雷）")
    check("".join(g.rows).count("*") == 10, "初级有 10 颗雷")
    check(g.opened > 9, "空格连片翻开（%d 格）" % g.opened)
    shot(d, g.win, args, "skmine-playing")
    for y in range(9):
        for x in range(9):
            if g.st == "playing" and g.rows[y][x] == ".":
                g.click(x, y)
    check(g.st == "won" and g.opened == 71, "翻开所有没有雷的格子就赢了")
    settle(d, g.win)
    shot(d, g.win, args, "skmine-won")
    p = os.path.join(home, ".config", "sketch", "mines.txt")
    check(os.path.exists(p) and int(open(p).read().split()[0]) >= 1, "最快用时写进了文件")
    g.app.stop()
    shutil.rmtree(home)


def test_lose(d, args):
    home = temp_home()
    g = Game(d, args, home)
    g.click(4, 4)
    x, y = next((x, y) for y in range(9) for x in range(9) if g.rows[y][x] == "*")
    g.click(x, y, md.BTN_RIGHT)
    check(g.flags == 1, "右键插旗")
    g.click(x, y)
    check(g.st == "playing", "插了旗的格子点不开")
    g.click(x, y, md.BTN_RIGHT)
    g.click(x, y)
    check(g.st == "lost" and g.flags == 0, "拔掉旗再点：踩雷，输了")
    settle(d, g.win)
    shot(d, g.win, args, "skmine-lost")
    d.key(g.win, "space")
    check(g.state() == "ready" and g.opened == 0, "空格键重新开始")
    g.app.stop()
    shutil.rmtree(home)


def test_chord(d, args):
    home = temp_home()
    g = Game(d, args, home)
    g.click(4, 4)
    around = lambda x, y: [(i, j) for j in range(max(0, y - 1), min(9, y + 2)) for i in range(max(0, x - 1), min(9, x + 2))]
    done = False
    for y in range(9):
        for x in range(9):
            near = around(x, y)
            closed = [p for p in near if g.rows[p[1]][p[0]] == "."]
            mines = [p for p in near if g.rows[p[1]][p[0]] == "*"]
            if not done and g.rows[y][x] in "12345" and closed and mines:
                for p in mines:
                    g.click(p[0], p[1], md.BTN_RIGHT)
                before = g.opened
                g.click(x, y, clicks=2)
                check(g.st != "lost" and g.opened >= before + len(closed), "双击数字：周围 %d 格都翻开了" % len(closed))
                done = True
    check(done, "找到了可以双击的数字")
    g.app.stop()
    shutil.rmtree(home)


def test_level(d, args):
    home = temp_home()
    g = Game(d, args, home)
    old = g.win.w
    d.click(g.win, 14 + 62 + 30, 22)               # 第二个标签“中级”
    g.geom()
    check(g.win.w > old and len(d.windows) == 1, "换到中级：换成了更大的窗口，旧窗口关掉了")
    g.state(16)
    g.click(8, 8)
    check(g.st == "playing" and "".join(g.rows).count("*") == 40, "中级 40 颗雷")
    d.setting("theme", "board")
    settle(d, g.win)
    shot(d, g.win, args, "skmine-board")
    d.close(g.win)
    check(g.app.wait() == 0, "关掉窗口正常退出")
    shutil.rmtree(home)


if __name__ == "__main__":
    run_tests([("win", test_win), ("lose", test_lose), ("chord", test_chord), ("level", test_level)])
