/*
 * disk.c — 让家目录 /root 住进硬盘里：关机、重启、刷新网页后文件还在
 *
 * SketchOS 的根文件系统是 initramfs：整个住在内存里，断电就没了。真正的 Linux 发行版会在这时
 * “换根”到硬盘上；我们只把会被用户改动的 /root 搬过去，系统程序仍然每次从镜像里来——
 * 这样系统永远是干净的、升级只要换镜像，用户的文件又不会丢。
 *
 *   1. 找盘：/dev/sda（IDE 硬盘，v86 和 QEMU 的默认接法）或 /dev/vda（virtio）。
 *      只认超级块里卷标是 SKETCHOS 的 ext2 盘——万一谁把自己的硬盘接了进来，绝不能乱动。
 *   2. 挂载到 /mnt/disk。用“同步”方式 (MS_SYNCHRONOUS)：每次写文件都立刻落到盘上。慢一些，但网页版的
 *      “断电”就是关掉标签页，不会给内核机会把缓存写回去。
 *   3. 第一次用这块盘时，把镜像里的 /root（欢迎.txt、示例……）整个复制过去。先复制到临时名字再
 *      rename：复制到一半断电的话，下次开机会重来，而不是得到半个家目录。
 *   4. 绑定挂载 (bind mount)：把 /mnt/disk/root 这个目录“再挂一次”到 /root。之后访问 /root 就是访问硬盘。
 *
 * 任何一步失败都只是退回到“文件在内存里”，系统照常开机。
 */
#define _GNU_SOURCE
#include "sinit.h"
#include "skutil.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define DISK_LABEL "SKETCHOS"
#define DISK_MNT   "/mnt/disk"

static int g_mounted, g_bound;

/* ext2 超级块在盘的第 1024 字节处：偏移 56 是魔数 0xEF53（小端），偏移 120 是 16 字节的卷标 */
static int is_our_disk(const char *dev)
{
    unsigned char sb[136];
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    ssize_t n = pread(fd, sb, sizeof sb, 1024);
    close(fd);
    return n == (ssize_t)sizeof sb && sb[56] == 0x53 && sb[57] == 0xEF &&
           strncmp((const char *)sb + 120, DISK_LABEL, 16) == 0;
}

/* 运行一个命令并等它结束，返回退出码（被信号杀死算失败） */
static int run_wait(char *const argv[])
{
    pid_t pid = fork();
    if (pid == 0) {
        execv(argv[0], argv);
        _exit(127);
    }
    if (pid < 0)
        return -1;
    int st;
    while (waitpid(pid, &st, 0) < 0)
        if (errno != EINTR)
            return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int seed_home(void)
{
    struct stat st;
    if (stat(DISK_MNT "/root", &st) == 0)
        return 0;
    sk_log("第一次使用这块硬盘：把 /root 复制过去");
    char *const rm[] = { "/bin/rm", "-rf", DISK_MNT "/root.new", NULL };
    char *const cp[] = { "/bin/cp", "-a", "/root", DISK_MNT "/root.new", NULL };
    run_wait(rm);
    if (run_wait(cp) != 0) {
        sk_log("复制 /root 到硬盘失败");
        return -1;
    }
    return rename(DISK_MNT "/root.new", DISK_MNT "/root");
}

void disk_setup(void)
{
    static const char *const devs[] = { "/dev/sda", "/dev/vda", "/dev/sdb" };
    const char *dev = NULL;
    for (size_t i = 0; i < SK_ARRAY_LEN(devs) && !dev; i++)
        if (is_our_disk(devs[i]))
            dev = devs[i];
    if (!dev) {
        sk_log_console("disk none, /root is in memory");
        return;
    }
    sk_mkdir_p(DISK_MNT, 0755);
    if (mount(dev, DISK_MNT, "ext2", MS_SYNCHRONOUS | MS_NOATIME | MS_NOSUID | MS_NODEV, NULL) != 0) {
        sk_log_console("disk %s mount failed: %s", dev, sk_strerror(errno));
        return;
    }
    g_mounted = 1;
    if (seed_home() != 0 || mount(DISK_MNT "/root", "/root", NULL, MS_BIND, NULL) != 0) {
        sk_log_console("disk %s unusable: %s", dev, sk_strerror(errno));
        return;
    }
    g_bound = 1;
    /* 网页靠这一行知道“文件会保存下来”（docs/开发规范.md 4.6） */
    sk_log_console("disk %s mounted on /root", dev);
}

void disk_teardown(void)
{
    if (g_bound && umount2("/root", 0) != 0)
        umount2("/root", MNT_DETACH);
    if (g_mounted && umount2(DISK_MNT, 0) != 0) {
        /* 还有谁占着：至少改成只读，让内核把超级块标记为“干净” */
        if (mount(NULL, DISK_MNT, NULL, MS_REMOUNT | MS_RDONLY, NULL) != 0)
            sk_log("卸载硬盘失败: %s", sk_strerror(errno));
    }
}
