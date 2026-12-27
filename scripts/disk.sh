#!/bin/bash
# 第 5½ 步：生成一块空硬盘的镜像 → out/disk.img.gz
#
# 32 MB 的 ext2 文件系统，卷标 SKETCHOS（sinit 只认这个卷标，见 userspace/init/disk.c）。
# 几乎全是 0，gzip 之后只有几十 KB。网页版把它解压后当作虚拟机的硬盘，改动保存在浏览器里；
# QEMU 版第一次运行时解压成 out/disk.img，以后一直用它。
set -euo pipefail
source "$(dirname "$0")/env.sh"
command -v mke2fs >/dev/null || die "找不到 mke2fs，请运行：sudo apt install e2fsprogs"
mkdir -p "$OUT"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
truncate -s 32M "$TMP/disk.img"
# 固定 UUID 和时间：同样的输入得到同样的镜像。去掉 resize_inode 等用不到的特性，留给文件的空间更多
SOURCE_DATE_EPOCH=1735689600 E2FSPROGS_FAKE_TIME=1735689600 \
    mke2fs -q -F -t ext2 -b 1024 -N 4096 -m 0 -L SKETCHOS -O none,filetype,sparse_super \
    -U 5ce7c405-0000-4000-8000-000000000001 -E hash_seed=5ce7c405-0000-4000-8000-000000000002 "$TMP/disk.img"
gzip -9n < "$TMP/disk.img" > "$OUT/disk.img.gz"
log "空硬盘: out/disk.img.gz ($(du -h "$OUT/disk.img.gz" | cut -f1))"
