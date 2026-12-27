/*
 * calc.c — 递归下降的算式求值
 *
 * 编译器读代码用的就是这一招：每一级优先级写成一个函数，低优先级的调用高优先级的，
 * “先乘除后加减”就自然体现在函数的调用层次里：
 *     式 = 项 { (+|-) 项 }
 *     项 = 幂 { (*|/) 幂 }
 *     幂 = 负号 [ ^ 幂 ]            右结合：2^3^2 = 2^(3^2)
 *     负号 = - 负号 | 原子 { % }    % 表示除以 100
 *     原子 = 数字 | ( 式 )
 */
#include "calc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *p; const char *err; int depth; } parser;

static double expr(parser *s);

static double fail(parser *s, const char *why)
{
    if (!s->err)
        s->err = why;
    return 0;
}

/* 下一个符号是不是 a（或它的“印刷体”b）；是就吃掉 */
static int take(parser *s, char a, const char *b)
{
    while (*s->p == ' ')
        s->p++;
    if (*s->p == a) {
        s->p++;
        return 1;
    }
    size_t n = b ? strlen(b) : 0;
    if (n && strncmp(s->p, b, n) == 0) {
        s->p += n;
        return 1;
    }
    return 0;
}

static double atom(parser *s)
{
    if (take(s, '(', NULL)) {
        if (++s->depth > 64)
            return fail(s, "括号太多了");
        double v = expr(s);
        s->depth--;
        /* 末尾漏写的右括号自动补上，和真的计算器一样 */
        if (!take(s, ')', NULL) && *s->p)
            return fail(s, "算式不对");
        return v;
    }
    /* 自己认数字：strtod 还会接受 inf、nan、0x10 这些计算器不该有的写法 */
    if (!((*s->p >= '0' && *s->p <= '9') || *s->p == '.'))
        return fail(s, *s->p ? "算式不对" : "算式没写完");
    char num[64];
    int n = 0, dots = 0;
    while (((*s->p >= '0' && *s->p <= '9') || *s->p == '.') && n < 62) {
        dots += *s->p == '.';
        num[n++] = *s->p++;
    }
    if (dots > 1 || (dots == 1 && n == 1))
        return fail(s, "小数点不对");
    if ((*s->p == 'e' || *s->p == 'E') && ((s->p[1] >= '0' && s->p[1] <= '9') || ((s->p[1] == '+' || s->p[1] == '-') && s->p[2] >= '0' && s->p[2] <= '9')))
        do
            num[n++] = *s->p++;
        while (n < 62 && ((*s->p >= '0' && *s->p <= '9') || ((*s->p == '-' || *s->p == '+') && (num[n - 1] | 32) == 'e')));
    num[n] = 0;
    return strtod(num, NULL);
}

static double power(parser *s);

static double unary(parser *s)
{
    if (take(s, '-', "−")) {
        if (++s->depth > 64)
            return fail(s, "算式不对");
        double v = -power(s);            /* -2^2 = -(2^2) */
        s->depth--;
        return v;
    }
    double v = atom(s);
    while (take(s, '%', NULL))
        v /= 100;
    return v;
}

static double power(parser *s)
{
    double v = unary(s);
    if (!take(s, '^', NULL))
        return v;
    if (++s->depth > 64)
        return fail(s, "算式不对");
    double e = power(s);
    s->depth--;
    return pow(v, e);
}

static double term(parser *s)
{
    double v = power(s);
    while (!s->err) {
        if (take(s, '*', "×")) {
            v *= power(s);
        } else if (take(s, '/', "÷")) {
            double d = power(s);
            if (d == 0 && !s->err)
                return fail(s, "不能除以 0");
            v /= d;
        } else {
            break;
        }
    }
    return v;
}

static double expr(parser *s)
{
    double v = term(s);
    while (!s->err) {
        if (take(s, '+', NULL))
            v += term(s);
        else if (take(s, '-', "−"))
            v -= term(s);
        else
            break;
    }
    return v;
}

int calc_eval(const char *text, double *out, const char **err)
{
    parser s = { text, NULL, 0 };
    double v = expr(&s);
    while (*s.p == ' ')
        s.p++;
    if (!s.err && *s.p)
        s.err = "算式不对";
    if (!s.err && !isfinite(v))
        s.err = "结果太大或没有意义";
    if (err)
        *err = s.err;
    if (s.err)
        return -1;
    *out = v;
    return 0;
}

void calc_format(double v, char *buf, int n)
{
    /* 二进制小数表示不了 0.1：0.1+0.2 = 0.30000000000000004。只显示 12 位有效数字，把这个尾巴藏起来 */
    if (v == 0)
        v = 0;                      /* -0 → 0 */
    snprintf(buf, (size_t)n, "%.12g", v);
}
