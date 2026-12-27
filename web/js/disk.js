/*
 * disk.js — 虚拟机的硬盘，保存在浏览器里（IndexedDB）
 *
 * v86 的 IDE 硬盘就是一个 ArrayBuffer：虚拟机写扇区 = 改这块内存。标签页一关内存就没了，
 * 所以我们把改过的部分存进 IndexedDB——浏览器给每个网站的一个小数据库，关掉再开还在。
 *
 *   - 32 MB 的盘切成 512 块、每块 64 KB。每次虚拟机写完盘（稍等片刻），拿现在的内容和上次保存的
 *     副本比一比，只把变了的块写进数据库；全是 0 的块不存。
 *   - 所有变了的块在同一个事务里提交：要么全部生效，要么全部不生效。中途关掉标签页也不会
 *     留下“一半新、一半旧”的硬盘。
 *   - 同一块盘不能被两个标签页同时使用（两个内核各写各的，文件系统会坏掉）。用 Web Locks 抢一把锁：
 *     抢不到的标签页用一份副本，能正常使用，但改动不保存。
 */
(function (root) {
    "use strict";

    const DB_NAME = "sketchos-disk";
    const CHUNK = 64 * 1024;
    const SAVE_DELAY = 700;

    function req(r) {
        return new Promise((ok, no) => {
            r.onsuccess = () => ok(r.result);
            r.onerror = () => no(r.error);
        });
    }

    function openDb() {
        const r = indexedDB.open(DB_NAME, 1);
        r.onupgradeneeded = () => {
            r.result.createObjectStore("chunks");
            r.result.createObjectStore("meta");
        };
        return req(r);
    }

    async function pipeBytes(bytes, stream) {
        return new Uint8Array(await new Response(new Blob([bytes]).stream().pipeThrough(stream)).arrayBuffer());
    }
    const isGzip = (b) => b.length > 2 && b[0] === 0x1F && b[1] === 0x8B;
    /** 有些服务器会自动解压 .gz：看开头两个字节决定要不要自己解压 */
    const gunzip = (b) => (isGzip(b) ? pipeBytes(b, new DecompressionStream("gzip")) : Promise.resolve(b));
    const gzip = (b) => pipeBytes(b, new CompressionStream("gzip"));

    /** 是不是 SketchOS 的盘：ext2 魔数 + 卷标（和 userspace/init/disk.c 的检查一样） */
    function isSketchDisk(b) {
        return b.length >= 2048 && b.length % 512 === 0 && b[1024 + 56] === 0x53 && b[1024 + 57] === 0xEF &&
            new TextDecoder().decode(b.subarray(1024 + 120, 1024 + 128)) === "SKETCHOS";
    }

    function sameWords(a, b, from, to) {
        for (let i = from; i < to; i++) if (a[i] !== b[i]) return false;
        return true;
    }

    class SketchDisk {
        /** opts.onState({ mode, savedAt, bytes, error })：mode = "saved" 会保存 / "copy" 别的标签页占用中 / "memory" 不能保存 */
        constructor(opts) {
            this.o = opts || {};
            this.buffer = null;
            this.state = { mode: "memory", savedAt: 0, bytes: 0, error: "" };
            this.saving = null;
            this.timer = 0;
        }

        emit(patch) {
            Object.assign(this.state, patch);
            if (this.o.onState) this.o.onState(this.state);
        }

        /** 准备好硬盘内容，返回 ArrayBuffer（交给 v86）。fetchBase()：下载空硬盘镜像，返回 Uint8Array */
        async open(fetchBase) {
            this.close();
            let owner = false;
            try {
                if (!this.db) this.db = await openDb();
                owner = await this.lock();
                const buf = await this.load();
                if (buf) {
                    this.buffer = buf;
                    this.shadow = new Uint8Array(buf.slice(0));
                }
            } catch (e) {
                this.db = null;                      // 隐私模式等：没有 IndexedDB
                this.emit({ error: String(e && e.message || e) });
            }
            if (!this.buffer) {
                const base = await gunzip(await fetchBase());
                if (!isSketchDisk(base)) throw new Error("硬盘镜像不对");
                this.buffer = base.slice().buffer;
                this.shadow = new Uint8Array(base.length);     // 和全 0 比：第一次保存时存下所有非 0 的块
            }
            this.emit({ mode: this.db ? (owner ? "saved" : "copy") : "memory" });
            if (this.state.mode === "saved" && !this.persistAsked && navigator.storage && navigator.storage.persist) {
                this.persistAsked = true;            // 请浏览器在磁盘紧张时也别清掉我们的数据
                navigator.storage.persist().catch(() => {});
            }
            return this.buffer;
        }

        lock() {
            if (this.locked) return Promise.resolve(true);
            if (!navigator.locks) return Promise.resolve(true);
            return new Promise((ok) => {
                navigator.locks.request("sketchos-disk", { ifAvailable: true }, (l) => {
                    if (!l) return void ok(false);
                    this.locked = true;
                    ok(true);
                    return new Promise(() => {});    // 一直拿着，直到标签页关闭
                }).catch(() => ok(false));
            });
        }

        async load() {
            const t = this.db.transaction(["chunks", "meta"]);
            const chunks = t.objectStore("chunks"), meta = t.objectStore("meta");
            const [info, keys, vals] = await Promise.all([req(meta.get("info")), req(chunks.getAllKeys()), req(chunks.getAll())]);
            if (!info || !info.size) return null;
            const b = new Uint8Array(info.size);
            keys.forEach((k, i) => b.set(new Uint8Array(vals[i]), k * CHUNK));
            this.emit({ savedAt: info.savedAt || 0, bytes: keys.length * CHUNK });
            return b.buffer;
        }

        /** 虚拟机写了盘：过一小会儿再保存（一次操作通常连着写好几个扇区） */
        touched() {
            if (this.state.mode !== "saved") return;
            clearTimeout(this.timer);
            this.timer = setTimeout(() => this.save(), SAVE_DELAY);
        }

        async save() {
            clearTimeout(this.timer);
            if (this.state.mode !== "saved" || !this.buffer) return;
            if (this.saving) {                       // 正在保存：等它完再存一次
                this.again = true;
                return this.saving;
            }
            this.saving = this.write().catch((e) => this.emit({ error: String(e && e.message || e) }));
            await this.saving;
            this.saving = null;
            if (this.again) {
                this.again = false;
                return this.save();
            }
        }

        async write() {
            const now = new Uint8Array(this.buffer), old = this.shadow;
            const a = new Int32Array(this.buffer), b = new Int32Array(old.buffer);
            const dirty = [];
            for (let i = 0; i * CHUNK < now.length; i++)
                if (!sameWords(a, b, i * CHUNK / 4, Math.min((i + 1) * CHUNK, now.length) / 4))
                    dirty.push([i, now.slice(i * CHUNK, (i + 1) * CHUNK)]);
            if (!dirty.length) return;
            const t = this.db.transaction(["chunks", "meta"], "readwrite");
            const done = new Promise((ok, no) => {
                t.oncomplete = ok;
                t.onerror = t.onabort = () => no(t.error || new Error("保存失败"));
            });
            for (const [i, d] of dirty) {
                if (d.every((x) => x === 0)) t.objectStore("chunks").delete(i);
                else t.objectStore("chunks").put(d.buffer, i);
            }
            const savedAt = Date.now();
            t.objectStore("meta").put({ size: now.length, savedAt }, "info");
            const count = req(t.objectStore("chunks").count());
            await done;                              // 事务提交以后才更新副本：失败了下次会重试
            for (const [i, d] of dirty) old.set(d, i * CHUNK);
            this.emit({ savedAt, bytes: (await count) * CHUNK, error: "" });
        }

        /** 旧的虚拟机不用了（重启、关机之后）：最后存一次，然后放手 */
        close() {
            clearTimeout(this.timer);
            this.buffer = this.shadow = null;
        }

        async exportImage() {
            if (!this.buffer) throw new Error("还没有开机，硬盘还没准备好");
            return new Blob([await gzip(new Uint8Array(this.buffer.slice(0)))], { type: "application/gzip" });
        }

        /** 换成另一块盘（导入的备份）；bytes = null 表示清空（恢复出厂）。之后要重新开机 */
        async replace(bytes) {
            let img = null;
            if (bytes) {
                img = await gunzip(bytes);
                if (!isSketchDisk(img)) throw new Error("这不是 SketchOS 的硬盘备份");
            }
            if (!this.db) throw new Error("这个浏览器不能保存硬盘");
            if (!(await this.lock())) throw new Error("SketchOS 正在另一个标签页里使用这块硬盘，先关掉它");
            clearTimeout(this.timer);
            if (this.saving) await this.saving;
            this.close();                            // 从现在起，正在运行的虚拟机再写盘也不会保存了
            const t = this.db.transaction(["chunks", "meta"], "readwrite");
            const done = new Promise((ok, no) => {
                t.oncomplete = ok;
                t.onerror = t.onabort = () => no(t.error);
            });
            t.objectStore("chunks").clear();
            t.objectStore("meta").clear();
            if (img) {
                for (let i = 0; i * CHUNK < img.length; i++) {
                    const d = img.slice(i * CHUNK, (i + 1) * CHUNK);
                    if (d.some((x) => x !== 0)) t.objectStore("chunks").put(d.buffer, i);
                }
                t.objectStore("meta").put({ size: img.length, savedAt: Date.now() }, "info");
            }
            await done;
            this.emit({ savedAt: img ? Date.now() : 0, bytes: 0, error: "" });
        }
    }

    SketchDisk.isSketchDisk = isSketchDisk;
    root.SketchDisk = SketchDisk;
})(typeof window !== "undefined" ? window : globalThis);
