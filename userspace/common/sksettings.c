/*
 * sksettings.c — 系统设置文件和系统音量（格式与约定见 sksettings.h）
 */
#define _GNU_SOURCE
#include "sksettings.h"
#include "skutil.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>
#include <unistd.h>

static void settings_path(char *dir, size_t dn, char *file, size_t fn)
{
    const char *home = getenv("HOME");
    snprintf(dir, dn, "%s/.config/sketch", home && *home ? home : "/root");
    snprintf(file, fn, "%s/settings.conf", dir);
}

/* 如果 line 是 “key=值”，返回指向值的指针，否则 NULL */
static char *match_key(char *line, const char *key)
{
    size_t n = strlen(key);
    line += strspn(line, " \t");
    if (strncmp(line, key, n) != 0)
        return NULL;
    line += n;
    line += strspn(line, " \t");
    return *line == '=' ? line + 1 : NULL;
}

int sk_setting_get(const char *key, char *buf, size_t n, const char *def)
{
    char dir[PATH_MAX / 2], file[PATH_MAX];
    settings_path(dir, sizeof dir, file, sizeof file);
    sk_strlcpy(buf, def ? def : "", n);
    char *text = sk_read_file(file, NULL);
    if (!text)
        return 0;
    int found = 0;
    char *save = NULL;
    for (char *l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        char *v = match_key(l, key);
        if (v) {
            sk_strlcpy(buf, sk_trim(v), n);
            found = 1;
        }
    }
    free(text);
    return found;
}

int sk_setting_get_int(const char *key, int def)
{
    char buf[SK_SETTING_VALUE_MAX];
    if (!sk_setting_get(key, buf, sizeof buf, NULL) || !buf[0])
        return def;
    char *end;
    long v = strtol(buf, &end, 10);
    return *end || v < INT_MIN || v > INT_MAX ? def : (int)v;
}

int sk_setting_set(const char *key, const char *value)
{
    char dir[PATH_MAX / 2], file[PATH_MAX], tmp[PATH_MAX + 8];
    settings_path(dir, sizeof dir, file, sizeof file);
    if (sk_mkdir_p(dir, 0755) != 0)
        return -1;
    snprintf(tmp, sizeof tmp, "%s.tmp", file);
    FILE *f = fopen(tmp, "we");
    if (!f)
        return -1;
    /* 其它行（包括注释和不认识的键）原样保留 */
    char *text = sk_read_file(file, NULL);
    char *save = NULL;
    int done = 0;
    for (char *l = text ? strtok_r(text, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
        if (!match_key(l, key)) {
            fprintf(f, "%s\n", l);
        } else if (!done) {
            fprintf(f, "%s=%s\n", key, value);
            done = 1;
        }
    }
    free(text);
    if (!done)
        fprintf(f, "%s=%s\n", key, value);
    int bad = ferror(f);
    if (fclose(f) != 0 || bad || rename(tmp, file) != 0) {
        int e = errno;
        unlink(tmp);
        errno = e;
        return -1;
    }
    return 0;
}

/*
 * 混音器的 0..100 是按分贝排的：50 不是“一半响”，而是低了约 30 dB，几乎听不见。
 * 所以把 1..100 映射到上面那 40%，拖动滑块时听起来才是均匀变化的；0 就是真正的静音。
 * OSS 的音量值：低字节左声道、第二个字节右声道。
 */
int sk_sound_set_volume(int percent)
{
    percent = SK_CLAMP(percent, 0, 100);
    int fd = open("/dev/mixer", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    int raw = percent ? 60 + percent * 40 / 100 : 0;
    int v = raw | raw << 8, full = 100 | 100 << 8;
    int r = ioctl(fd, MIXER_WRITE(SOUND_MIXER_VOLUME), &v);
    if (ioctl(fd, MIXER_WRITE(SOUND_MIXER_PCM), &full) != 0)
        r = -1;
    close(fd);
    return r;
}
