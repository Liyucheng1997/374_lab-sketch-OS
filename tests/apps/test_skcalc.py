#!/usr/bin/env python3
"""
test_skcalc.py — 计算器 skcalc 的自动化测试（不需要 QEMU）
    eval      键盘输入算式：优先级、括号、乘方、百分号、负号、小数误差、各种错误
    mouse     点按键；按等号之后接着算；点历史记录
    python3 tests/apps/test_skcalc.py --bin <bin 目录> --out <截图目录>
"""
from apptest import check, App, settle, shot, run_tests, os

CASES = [
    ("1+2*3", "1+2×3 = 7"), ("(1+2)*3", "(1+2)×3 = 9"), ("2^3^2", "2^3^2 = 512"), ("-2^2", "−2^2 = -4"),
    ("50%*8", "50%×8 = 4"), ("0.1+0.2", "0.1+0.2 = 0.3"), ("7/2", "7÷2 = 3.5"), ("2*-3", "2×−3 = -6"),
    ("(1+2", "(1+2 = 3"), ("10-2-3", "10−2−3 = 5"),
]
ERRORS = [("1/0", "不能除以 0"), ("1+", "算式没写完"), ("1..2", "小数点不对"), ("2)", "算式不对"), ("9^9^9", "结果太大")]


def start(d, args):
    app = App(d, [os.path.join(args.bin, "skcalc")], env={"SKCALC_DEBUG": "1"})
    win = d.wait_window(timeout=10, title="计算器")
    settle(d, win)
    return app, win


def test_eval(d, args):
    app, win = start(d, args)
    for text, want in CASES:
        d.key(win, "esc")
        d.type_text(win, text + "\n")
        line = app.expect(r"^skcalc: ")
        check(line == "skcalc: " + want, "%s → %s（得到 %s）" % (text, want, line))
    for text, want in ERRORS:
        d.key(win, "esc")
        d.type_text(win, text + "\n")
        line = app.expect(r"^skcalc: ") or ""
        check(line.startswith("skcalc: error " + want), "%s → 报错“%s”（得到 %s）" % (text, want, line))
    settle(d, win)
    shot(d, win, args, "skcalc-error")
    app.stop()


def button(i):
    """第 i 个按键的中心（main.c 的布局：4 列、每个 74x58、间隔 79/64）"""
    return 14 + (i % 4) * 79 + 37, 168 + 26 + (i // 4) * 64 + 29


def test_mouse(d, args):
    app, win = start(d, args)
    for i in (4, 7, 5, 19):                       # 7 × 8 =
        d.click(win, *button(i))
    check(app.expect(r"^skcalc: ") == "skcalc: 7×8 = 56", "用鼠标点 7 × 8 =")
    d.type_text(win, "+4\n")
    check(app.expect(r"^skcalc: ") == "skcalc: 56+4 = 60", "接着打 +4 回车：用上一次的结果")
    d.type_text(win, "5\n")
    check(app.expect(r"^skcalc: ") == "skcalc: 5 = 5", "按过等号后打数字：开始新的算式")
    d.key(win, "esc")
    d.click(win, 200, 12 + 5 + 1 * 25 + 12)       # 3 条历史靠下排：第 2 行 = 7×8 = 56
    d.type_text(win, "-6\n")
    check(app.expect(r"^skcalc: ") == "skcalc: 56−6 = 50", "点历史里的一条：接着用它的结果")
    settle(d, win)
    shot(d, win, args, "skcalc-light")
    d.setting("theme", "board")
    settle(d, win)
    shot(d, win, args, "skcalc-board")
    app.stop()


if __name__ == "__main__":
    run_tests([("eval", test_eval), ("mouse", test_mouse)])
