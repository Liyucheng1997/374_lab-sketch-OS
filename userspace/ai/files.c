/*
 * files.c — 和网页互传文件：把真实电脑上的文件拖进网页 → 出现在 /root/下载；反过来也能把文件存到真实电脑
 *
 * 虚拟机没有网卡，但第二个串口已经通着网页（见 bridge.c），文件就从这根“线”上走：
 *
 *   网页 → skaid   PUT <编号> <字节数> <文件名>     要送来一个文件
 *                  DATA <编号> <base64>             一段内容（每段最多 3 KB，变成 4 KB 的文字）
 *                  FIN <编号> <1|0>                 送完了；1 = 这一批的最后一个
 *   skaid → 网页   ACK <编号> <已收到的字节数>       网页据此显示进度，也据此控制发送速度
 *                  GOT <编号> <保存到的路径> / NAK <编号> <原因>
 *                  SAVE <字节数> <文件名>\n<原始内容>\n     请浏览器“下载”这个文件
 *
 * 为什么收的方向要用 base64？那个方向是按行解析的，二进制数据里可能恰好有换行符。
 * 为什么要 ACK？串口没有流量控制，内核的输入缓冲区只有 4 KB 左右：网页一口气把几兆字节全倒进来，
 * 我们来不及读的部分就丢了。收到一段确认一段，在途的数据永远不会超过缓冲区。
 */
#include "skaid.h"

#include <sketch/client.h>
#include <skutil.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define DOWNLOAD_DIR "/root/下载"

static struct {
    int  id, fd;
    long size, got;
    char path[PATH_MAX], tmp[PATH_MAX];
} g_in = { .fd = -1 };

static void nak(int id, const char *why)
{
    char *e = skai_escape(why);
    bridge_printf("NAK %d %s\n", id, e ? e : "");
    free(e);
}

static void abort_in(void)
{
    if (g_in.fd < 0)
        return;
    close(g_in.fd);
    unlink(g_in.tmp);
    g_in.fd = -1;
}

/* 只留文件名部分；不许藏进隐藏文件，也不许跳出下载目录 */
static void safe_name(const char *in, char *out, size_t n)
{
    const char *base = in;
    for (const char *p = in; *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    while (*base == '.')
        base++;
    sk_strlcpy(out, *base ? base : "文件", n);
    for (char *p = out; *p; p++)
        if ((unsigned char)*p < 0x20 || *p == 0x7F)
            *p = '_';
}

void files_put(char *line)              /* "编号 字节数 文件名" */
{
    char *p, name[200];
    int id = (int)strtol(line, &p, 10);
    long size = strtol(p, &p, 10);
    while (*p == ' ')
        p++;
    skai_unescape(p);
    abort_in();
    safe_name(p, name, sizeof name);
    if (size < 0 || sk_mkdir_p(DOWNLOAD_DIR, 0755) != 0) {
        nak(id, "无法创建“下载”文件夹");
        return;
    }
    struct statvfs v;
    if (statvfs(DOWNLOAD_DIR, &v) == 0 && (uint64_t)v.f_bavail * v.f_frsize < (uint64_t)size + 65536) {
        nak(id, "虚拟机的硬盘放不下这个文件");
        return;
    }
    /* 重名时变成 “照片 (2).ppm”，不覆盖已有的文件 */
    const char *dot = strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    snprintf(g_in.path, sizeof g_in.path, "%s/%s", DOWNLOAD_DIR, name);
    for (int k = 2; access(g_in.path, F_OK) == 0 && k < 1000; k++)
        snprintf(g_in.path, sizeof g_in.path, "%s/%.*s (%d)%s", DOWNLOAD_DIR, stem, name, k, name + stem);
    snprintf(g_in.tmp, sizeof g_in.tmp, "%s/.传输中", DOWNLOAD_DIR);
    g_in.fd = open(g_in.tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (g_in.fd < 0) {
        nak(id, sk_strerror(errno));
        return;
    }
    g_in.id = id;
    g_in.size = size;
    g_in.got = 0;
    bridge_printf("ACK %d 0\n", id);
}

static int b64(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

void files_data(char *line)             /* "编号 base64" */
{
    char *p;
    int id = (int)strtol(line, &p, 10);
    if (g_in.fd < 0 || id != g_in.id)
        return;
    while (*p == ' ')
        p++;
    /* 原地解码：4 个字符变 3 个字节，写的位置永远不会追上读的位置 */
    unsigned char *o = (unsigned char *)p;
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (; *p && *p != '='; p++) {
        int v = b64(*p);
        if (v < 0) {
            abort_in();
            nak(id, "传输出错（数据损坏）");
            return;
        }
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            o[n++] = (unsigned char)(acc >> bits);
        }
    }
    for (size_t k = 0; k < n; ) {
        ssize_t w = write(g_in.fd, o + k, n - k);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            int e = errno;
            abort_in();
            nak(id, sk_strerror(e));
            return;
        }
        k += (size_t)w;
    }
    g_in.got += (long)n;
    bridge_printf("ACK %d %ld\n", id, g_in.got);
}

/* 送完以后打开文件管理器，让用户马上看到它们。和 open_app 工具一样，作为客户端请 sketchd 启动 */
static void show_downloads(void)
{
    sk_app *app = sk_app_connect("skaid");
    if (!app)
        return;                          /* 没有图形界面 */
    sk_app_launch(app, "files", DOWNLOAD_DIR);
    sk_app_disconnect(app);
}

void files_fin(char *line)              /* "编号 是不是最后一个" */
{
    char *p;
    int id = (int)strtol(line, &p, 10);
    int last = atoi(p);
    if (g_in.fd >= 0 && id == g_in.id) {
        int bad = g_in.got != g_in.size;
        if (close(g_in.fd) != 0)
            bad = 1;
        g_in.fd = -1;
        if (bad || rename(g_in.tmp, g_in.path) != 0) {
            unlink(g_in.tmp);
            nak(id, "文件不完整");
        } else {
            sk_log("收到文件 %s（%ld 字节）", g_in.path, g_in.got);
            char *e = skai_escape(g_in.path);
            bridge_printf("GOT %d %s\n", id, e ? e : "");
            free(e);
        }
    }
    if (last)
        show_downloads();
}

/* 把虚拟机里的文件交给浏览器下载。成功返回 NULL，否则返回原因 */
const char *files_export(const char *path)
{
    bridge_state st = bridge_get_state();
    if (st != BRIDGE_READY && st != BRIDGE_NOKEY)
        return "只有网页版能把文件存到真实的电脑上";
    struct stat sb;
    if (stat(path, &sb) != 0)
        return sk_strerror(errno);
    if (!S_ISREG(sb.st_mode))
        return "只能下载普通文件，不能下载文件夹";
    if (sb.st_size > FILES_MAX)
        return "文件太大了（最多 16 MB）";
    size_t n = 0;
    char *d = sk_read_file(path, &n);
    if (!d)
        return sk_strerror(errno);
    const char *base = strrchr(path, '/');
    char *e = skai_escape(base ? base + 1 : path);
    int r = bridge_printf("SAVE %zu %s\n", n, e ? e : "file");
    if (r == 0)
        r = bridge_write(d, n);
    if (r == 0)
        r = bridge_write("\n", 1);
    free(e);
    free(d);
    return r == 0 ? NULL : "写串口失败";
}
