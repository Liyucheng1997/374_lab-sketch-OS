/* calc.h — 算式求值（纯计算，不碰界面，方便单独测试） */
#ifndef SKCALC_H
#define SKCALC_H

/* 计算 s（+ - * / ^ % 括号，也认 × ÷ −）。成功返回 0；失败返回 -1，*err 是中文原因 */
int calc_eval(const char *s, double *out, const char **err);
/* 把结果写成人看的样子：整数不带小数点，小数去掉末尾的 0 */
void calc_format(double v, char *buf, int n);

#endif
