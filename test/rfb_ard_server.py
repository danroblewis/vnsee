#!/usr/bin/env python3
"""A tiny RFB 3.8 server for testing VNSee off the tablet: Apple Remote Desktop
auth (type 30) with a test user and password, a landscape test picture, raw
encoding, honouring SetPixelFormat (16 or 32 bpp). Logs pointer events.

    python3 rfb_ard_server.py PORT USER PASSWORD [WIDTH HEIGHT]
"""
import hashlib, os, socket, struct, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from PIL import Image, ImageDraw

port, user, pw = int(sys.argv[1]), sys.argv[2], sys.argv[3]
W, H = (int(sys.argv[4]), int(sys.argv[5])) if len(sys.argv) > 5 else (1920, 1200)

img = Image.new("RGB", (W, H), "white")
d = ImageDraw.Draw(img)
d.rectangle([0, 0, W - 1, H - 1], outline="black", width=8)
d.rectangle([0, 0, 300, 120], fill="black")       # top-left marker
d.rectangle([W - 120, H - 300, W - 1, H - 1], fill=(255, 0, 0))  # bottom-right marker
for i, y in enumerate(range(200, H - 100, 60)):
    d.text((60, y), f"line {i}: the quick brown fox jumps over the lazy dog  {W}x{H}", fill="black")
d.line([0, 0, W, H], fill="black", width=3)
px = img.load()

# RFC 3526 1024-bit-ish: use a 1024-bit MODP prime (RFC 2409 group 2), generator 2.
P = int("FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7EDEE386BFB5A899FA5AE9F24117C4B1FE649286651ECE65381FFFFFFFFFFFFFFFF", 16)
KL = 128

def recvn(c, n):
    b = b""
    while len(b) < n:
        x = c.recv(n - len(b))
        if not x:
            raise EOFError
        b += x
    return b

def serve(c):
    c.sendall(b"RFB 003.889\n")
    print("client version", recvn(c, 12))
    c.sendall(bytes([2, 30, 2]) if os.environ.get("OFFER_VNC") else bytes([1, 30]))
    t = recvn(c, 1)[0]
    print("client chose type", t)
    priv = int.from_bytes(os.urandom(KL), "big") % P
    pub = pow(2, priv, P)
    c.sendall(struct.pack(">HH", 2, KL) + P.to_bytes(KL, "big") + pub.to_bytes(KL, "big"))
    ct = recvn(c, 128)
    cpub = int.from_bytes(recvn(c, KL), "big")
    shared = pow(cpub, priv, P).to_bytes(KL, "big")
    key = hashlib.md5(shared).digest()
    dec = Cipher(algorithms.AES(key), modes.ECB()).decryptor()
    plain = dec.update(ct) + dec.finalize()
    u = plain[:64].split(b"\0")[0].decode(errors="replace")
    p = plain[64:].split(b"\0")[0].decode(errors="replace")
    ok = (u == user and p == pw)
    print("ARD auth: user", repr(u), "password", "matches" if p == pw else "WRONG", "->", ok)
    if not ok:
        msg = b"Authentication failed (test server)"
        c.sendall(struct.pack(">II", 1, len(msg)) + msg)
        return
    c.sendall(struct.pack(">I", 0))
    print("shared flag", recvn(c, 1))
    name = b"test"
    c.sendall(struct.pack(">HHBBBBHHHBBB3xI", W, H, 32, 24, 0, 1, 255, 255, 255, 16, 8, 0, len(name)) + name)
    bpp, rs, gs, bs, rm, gm, bm = 32, 16, 8, 0, 255, 255, 255
    while True:
        t = recvn(c, 1)[0]
        if t == 0:
            f = recvn(c, 19)
            bpp, depth, be, tc, rm, gm, bm, rs, gs, bs = struct.unpack(">3xBBBBHHHBBB3x", f)
            print("SetPixelFormat bpp", bpp, "shifts", rs, gs, bs, "max", rm, gm, bm)
        elif t == 2:
            n, = struct.unpack(">xH", recvn(c, 3))
            print("SetEncodings", struct.unpack(">%di" % n, recvn(c, 4 * n)))
        elif t == 3:
            inc, x, y, w, h = struct.unpack(">BHHHH", recvn(c, 9))
            if inc:
                continue
            print("full update request", x, y, w, h)
            out = bytearray()
            fmt = "<H" if bpp == 16 else "<I"
            for yy in range(y, y + h):
                for xx in range(x, x + w):
                    r, g, b = px[xx, yy]
                    v = ((r * rm // 255) << rs) | ((g * gm // 255) << gs) | ((b * bm // 255) << bs)
                    out += struct.pack(fmt, v)
            c.sendall(struct.pack(">BxHHHHHi", 0, 1, x, y, w, h, 0) + bytes(out))
        elif t == 4:
            recvn(c, 7)
        elif t == 5:
            mask, x, y = struct.unpack(">BHH", recvn(c, 5))
            print("pointer", mask, x, y)
        elif t == 6:
            _, n = struct.unpack(">3xI", recvn(c, 7))
            recvn(c, n)
        else:
            print("unknown message", t)
            return

s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("0.0.0.0", port))
s.listen(1)
while True:
    c, a = s.accept()
    print("connection from", a)
    try:
        serve(c)
    except EOFError:
        print("client closed")
    c.close()
