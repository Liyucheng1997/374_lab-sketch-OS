#!/usr/bin/env python3
"""
test_sk2048.py — 2048 的自动化测试（不需要 QEMU）
    rules     用存档摆好局面，检查推动、合并（一次只合并一对）、得分、撤销、推不动时什么也不发生
    over      没有空格也没有相同的相邻数字 → 结束；撤销可以继续
    save      关掉再开，局面和最高分还在；坏掉的存档当作没有
    python3 tests/apps/test_sk2048.py --bin <bin 目录> --out <截图目录>
"""
from apptest import check, App, settle, shot, run_tests, temp_home, shutil, os


def start(d, args, home, cells=None, best=0, score=0):
    p = os.path.join(home, ".config", "sketch")
    os.makedirs(p, exist_ok=True)
    if cells is not None:
        with open(os.path.join(p, "2048.txt"), "w") as f:
            f.write(" ".join(map(str, [best, score] + cells)) + "\n")
    app = App(d, [os.path.join(args.bin, "sk2048")], env={"SK2048_DEBUG": "1", "SK2048_SEED": "5", "HOME": home})
    win = d.wait_window(timeout=10, title="2048")
    settle(d, win)
    return app, win


def state(app, timeout=3):
    line = app.expect(r"^sk2048: score", timeout=timeout)
    if not line:
        return None
    p = line.replace(" over", "").split()
    return int(p[2]), [int(v) for v in p[3:]], line.endswith("over")


Z = [0, 0, 0, 0]


def test_rules(d, args):
    home = temp_home()
    app, win = start(d, args, home, [2, 2, 4, 0, 4, 4, 4, 4, 2, 0, 0, 2] + Z)
    state(app)
    d.key(win, "left")
    sc, c, _ = state(app)
    check(c[0:2] == [4, 4], "2 2 4 → 4 4（一次只合并一对）")
    check(c[4:6] == [8, 8], "4 4 4 4 → 8 8")
    check(c[8] == 4, "2 _ _ 2 → 4")
    check(sc == 4 + 8 + 8 + 4, "得分是合成出来的数字之和（%d）" % sc)
    check(sum(1 for v in c if v) == 6, "又长出一个新方块")
    settle(d, win)
    shot(d, win, args, "sk2048-light")
    d.key(win, "ctrl+z")
    check(state(app)[:2] == (0, [2, 2, 4, 0, 4, 4, 4, 4, 2, 0, 0, 2] + Z), "Ctrl+Z 退回上一步")
    app.stop()
    app, win = start(d, args, home, [2, 0, 0, 0] * 4)
    state(app)
    d.key(win, "left")
    check(state(app, 0.6) is None, "推不动的方向：什么也不发生")
    x, y = 200, 300
    d.drag(win, x, y, x + 120, y + 8)
    sc, c, _ = state(app)
    check([c[3], c[7], c[11], c[15]] == [2] * 4, "按住鼠标往右滑 = 往右推")
    app.stop()
    shutil.rmtree(home)


def test_over(d, args):
    home = temp_home()
    app, win = start(d, args, home, [2, 4, 8, 16, 4, 8, 16, 32, 8, 64, 8, 64, 16, 32, 64, 64])
    state(app)
    d.key(win, "right")
    sc, c, over = state(app)
    check(c[15] == 128 and sc == 128, "64 64 → 128")
    # 右下角合并后最左边空出一格，长出 2 或 4；上面是 8、右边是 16，不能再合并
    check(over, "填满且没有可合并的：结束")
    settle(d, win)
    shot(d, win, args, "sk2048-over")
    d.setting("theme", "board")
    settle(d, win)
    shot(d, win, args, "sk2048-board")
    d.key(win, "ctrl+z")
    check(state(app)[2] is False, "撤销之后可以继续")
    app.stop()
    shutil.rmtree(home)


def test_save(d, args):
    home = temp_home()
    app, win = start(d, args, home, [1024, 1024, 0, 0] + Z * 3, best=5000)
    state(app)
    d.key(win, "left")
    sc, c, _ = state(app)
    check(c[0] == 2048, "1024 + 1024 = 2048")
    settle(d, win)
    d.close(win)
    check(app.wait() == 0, "正常退出")
    app, win = start(d, args, home)
    check(state(app)[:2] == (sc, c), "重新打开：局面还在")
    app.stop()
    app, win = start(d, args, home, [3, 0, 0, 0] + Z * 3)
    check(sum(1 for v in state(app)[1] if v) == 2, "坏掉的存档（3 不是 2 的幂）：开始新的一局")
    app.stop()
    shutil.rmtree(home)


if __name__ == "__main__":
    run_tests([("rules", test_rules), ("over", test_over), ("save", test_save)])
