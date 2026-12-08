#!/usr/bin/env python3
"""A fake AppLoad QTFB server at /tmp/qtfb.sock (Linux): hands out a shared-memory
framebuffer and saves it as a PNG (OUT) after updates. Sends a tap at TAP=x,y
after a few seconds, if set.

    OUT=/work/test/out.png python3 fake_qtfb.py
"""
import mmap, os, socket, struct, threading, time, zlib

OUT = os.environ.get("OUT", "/tmp/qtfb.png")
W, H = int(os.environ.get("FB_W", 1404)), int(os.environ.get("FB_H", 1872))

def save_png(buf, w, h):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        row = memoryview(buf)[y * w * 2:(y + 1) * w * 2]
        for x in range(w):
            v = row[2 * x] | (row[2 * x + 1] << 8)
            raw += bytes(((v >> 11) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3))
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) \
        + chunk(b"IDAT", zlib.compress(bytes(raw), 1)) + chunk(b"IEND", b"")
    open(OUT, "wb").write(png)

try:
    os.unlink("/tmp/qtfb.sock")
except FileNotFoundError:
    pass
s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
s.bind("/tmp/qtfb.sock")
s.listen(4)
key = 0
while True:
    c, _ = s.accept()
    m = c.recv(64)
    typ = m[0]
    w, h = W, H
    if typ == 2:
        _, fmt, w, h = struct.unpack("<iBxHH", m[4:14])
    key += 1
    size = w * h * 2
    fd = os.open("/dev/shm/qtfb_%d" % key, os.O_RDWR | os.O_CREAT, 0o600)
    os.ftruncate(fd, size)
    mm = mmap.mmap(fd, size)
    print("init type", typ, "size", w, h, flush=True)
    c.send(struct.pack("<B7xiiQ", 0, key, 0, size)[:24])
    def tapper(c=c):
        tap = os.environ.get("TAP")
        if not tap:
            return
        time.sleep(float(os.environ.get("TAP_DELAY", 6)))
        x, y = map(int, tap.split(","))
        for t in (0x10, 0x11):
            c.send(struct.pack("<B7xiiiii", 4, t, 0, x, y, 0))
            time.sleep(0.2)
    threading.Thread(target=tapper, daemon=True).start()
    def reader(c=c, mm=mm, w=w, h=h):
        n = 0
        while True:
            m = c.recv(64)
            if not m:
                break
            if m[0] == 1:
                n += 1
                t, x, y, uw, uh = struct.unpack("<iiiii", m[4:24])
                print("update", t, x, y, uw, uh, flush=True)
                save_png(mm, w, h)
            elif m[0] == 3:
                print("terminate", flush=True)
                break
        save_png(mm, w, h)
        print("client gone", flush=True)
    threading.Thread(target=reader).start()
