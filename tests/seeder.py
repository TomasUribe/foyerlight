"""A tiny BitTorrent seeder for tests: serves one generated two-file torrent over localhost.
usage: seeder.py [--corrupt] [--fast] [--encrypted | --negotiate-plain] (these two hang up on plain peers) [--utp [--lossy]] (uTP only); prints "<infohash> <port>" then serves until killed."""
import hashlib, random, socket, struct, sys, threading, time
PL, BL = 65536, 16384
rnd = random.Random(7)
small, big = rnd.randbytes(100_000), rnd.randbytes(9_000_001)
data = small + big
def ben(v):
    if isinstance(v, int): return b"i%de" % v
    if isinstance(v, str): v = v.encode()
    if isinstance(v, bytes): return b"%d:%s" % (len(v), v)
    if isinstance(v, list): return b"l" + b"".join(map(ben, v)) + b"e"
    return b"d" + b"".join(ben(k) + ben(v[k]) for k in sorted(v)) + b"e"
pieces = b"".join(hashlib.sha1(data[i:i+PL]).digest() for i in range(0, len(data), PL))
info = ben({"name": "t", "piece length": PL, "pieces": pieces, "files": [{"length": len(small), "path": ["a.txt"]}, {"length": len(big), "path": ["v", "film.mkv"]}], "pad": "x" * 20000})
ih = hashlib.sha1(info).digest(); corrupt, fast = "--corrupt" in sys.argv, "--fast" in sys.argv
P = int("FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A63A36210000000000090563", 16)
sha = lambda *a: hashlib.sha1(b"".join(a)).digest()
def rc4(key):
    s = list(range(256)); j = 0
    for i in range(256): j = (j + s[i] + key[i % 20]) & 255; s[i], s[j] = s[j], s[i]
    def gen():
        i = j = 0
        while True: i = (i + 1) & 255; j = (j + s[i]) & 255; s[i], s[j] = s[j], s[i]; yield s[(s[i] + s[j]) & 255]
    g = gen(); [next(g) for _ in range(1024)]; return lambda b: bytes(x ^ next(g) for x in b)
class Wrapped:
    """Accepts an encrypted connection, then behaves like the socket and file the seeder uses."""
    def __init__(self, c, f, select):
        x = rnd.getrandbits(160); y = int.from_bytes(f.read(96), "big"); c.sendall(pow(2, x, P).to_bytes(96, "big") + rnd.randbytes(rnd.randrange(513)))
        S = pow(y, x, P).to_bytes(96, "big"); w = f.read(20)
        while w != sha(b"req1", S): w = w[1:] + f.read(1); assert len(w) == 20
        assert f.read(20) == bytes(a ^ b for a, b in zip(sha(b"req2", ih), sha(b"req3", S)))
        self.d, self.e, self.c, self.f = rc4(sha(b"keyA", S, ih)), rc4(sha(b"keyB", S, ih)), c, f
        assert self.d(f.read(8)) == bytes(8) and self.d(f.read(4))[3] & select; self.d(f.read(int.from_bytes(self.d(f.read(2)), "big")))
        self.buf = self.d(f.read(int.from_bytes(self.d(f.read(2)), "big"))); pad = rnd.randrange(513)
        c.sendall(self.e(bytes(8) + bytes([0, 0, 0, select]) + struct.pack(">H", pad) + bytes(pad)))
        if select == 1: self.d = self.e = lambda b: b
    def read(self, n):
        a, self.buf = self.buf[:n], self.buf[n:]; return a + self.d(self.f.read(n - len(a))) if len(a) < n else a
    def sendall(self, b): self.c.sendall(self.e(b))
    def close(self): self.c.close()
def serve(c):
    f = c.makefile("rb")
    if "--encrypted" in sys.argv or "--negotiate-plain" in sys.argv:
        if c.recv(20, socket.MSG_PEEK | socket.MSG_WAITALL) == b"\x13BitTorrent protocol": f.close(); c.close(); return
        try: c = f = Wrapped(c, f, 2 if "--encrypted" in sys.argv else 1)
        except Exception as e: print("encrypted handshake failed:", repr(e), file=sys.stderr); f.close(); c.close(); return
    def msg(i, b=b""): c.sendall(struct.pack(">IB", len(b) + 1, i) + b)
    try:
        h = f.read(68); assert h[28:48] == ih
        c.sendall(b"\x13BitTorrent protocol" + bytes([0, 0, 0, 0, 0, 0x10, 0, 4 if fast else 0]) + ih + b"-TS0001-" + rnd.randbytes(12))
        n = len(pieces) // 20
        if fast: msg(14)
        else:
            bits = bytearray((n + 7) // 8)
            for i in range(n): bits[i // 8] |= 0x80 >> (i % 8)
            msg(5, bytes(bits))
        msg(20, b"\0" + ben({"m": {"ut_metadata": 3}, "metadata_size": len(info)}))
        first = True
        while True:
            l, = struct.unpack(">I", f.read(4))
            if not l: continue
            b = f.read(l); i, b = b[0], b[1:]
            if i == 2: msg(1)
            elif i == 6:
                p, o, k = struct.unpack(">III", b); d = data[p*PL+o:p*PL+o+k]
                if corrupt and p == 3: d = b"\0" * len(d)
                msg(7, struct.pack(">II", p, o) + d)
            elif i == 20 and b[0] == 3:
                k = int(b.split(b"piecei")[1].split(b"e")[0]); d = info[k*BL:(k+1)*BL]
                msg(20, b"\x01" + ben({"msg_type": 1, "piece": k, "total_size": len(info)}) + d)
    except Exception: c.close()
class Utp:
    """A plain uTP responder, separate from the C++ one: fixed window, timed resends, optional loss and reordering."""
    def __init__(self, sk, addr, syn):
        self.sk, self.addr, (self.sid,), (self.ack,) = sk, addr, struct.unpack(">H", syn[2:4]), struct.unpack(">H", syn[16:18])
        self.seq, self.buf, self.ooo, self.out, self.over, self.cv = rnd.randrange(65536), b"", {}, {}, False, threading.Condition(threading.RLock()); self.first = self.seq
        self.tx(2, self.seq); threading.Thread(target=self.resend, daemon=True).start()
    def tx(self, kind, seq, body=b""):
        p = struct.pack(">BBHIIIHH", kind << 4 | 1, 0, self.sid, int(time.time() * 1e6) & 0xffffffff, 1, 1 << 20, seq, self.ack) + body
        if lossy and rnd.random() < .04: return
        if lossy and rnd.random() < .05: threading.Timer(.01, self.sk.sendto, (p, self.addr)).start()
        else: self.sk.sendto(p, self.addr)
    def on(self, p):
        kind, ext, _, _, _, _, seq, ack = struct.unpack(">BBHIIIHH", p[:20]); kind >>= 4; body = p[20:]; have = set()
        while ext:
            nxt, n = body[0], body[1]
            if ext == 1: have = {(ack + 2 + i) & 65535 for i in range(n * 8) if body[2 + i // 8] >> (i % 8) & 1}
            ext, body = nxt, body[2 + n:]
        with self.cv:
            for q in [q for q in self.out if q in have or (ack - q) & 65535 < 32768]: del self.out[q]
            if kind == 4: self.tx(2, self.first)
            elif kind in (1, 3): self.over = True
            elif kind == 0:
                if 0 < (seq - self.ack) & 65535 < 32768: self.ooo[seq] = body
                while (self.ack + 1) & 65535 in self.ooo: self.ack = (self.ack + 1) & 65535; self.buf += self.ooo.pop(self.ack)
                self.tx(2, self.seq)
            self.cv.notify_all()
    def resend(self):
        while not self.over:
            time.sleep(.03)
            with self.cv:
                for q, v in list(self.out.items())[:32]:
                    if time.time() - v[1] > .12: v[1] = time.time(); self.tx(0, q, v[0])
    def recv(self, n, flags=0):
        with self.cv:
            while len(self.buf) < n:
                if self.over: raise EOFError
                self.cv.wait(1)
            r = self.buf[:n]
            if not flags & socket.MSG_PEEK: self.buf = self.buf[n:]
            return r
    read = recv
    def makefile(self, _): return self
    def sendall(self, b):
        for i in range(0, len(b), 1300):
            with self.cv:
                while len(self.out) >= 64 and not self.over: self.cv.wait(1)
                if self.over: raise EOFError
                self.out[self.seq] = [b[i:i+1300], time.time()]; q = self.seq; self.seq = (q + 1) & 65535; self.tx(0, q, b[i:i+1300])
    def close(self):
        if not self.over: self.over = True; self.sk.sendto(struct.pack(">BBHIIIHH", 0x11, 0, self.sid, 0, 0, 0, self.seq, self.ack), self.addr)
lossy = "--lossy" in sys.argv
if "--utp" in sys.argv:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20); s.bind(("127.0.0.1", 0)); print(ih.hex(), s.getsockname()[1], hashlib.sha1(big).hexdigest(), flush=True); live = {}
    while True:
        p, a = s.recvfrom(4096)
        if len(p) < 20 or p[0] & 15 != 1: continue
        kind, cid = p[0] >> 4, struct.unpack(">H", p[2:4])[0]; k = (a, cid if kind == 4 else (cid - 1) & 65535)
        if lossy and rnd.random() < .04: continue
        if k in live: live[k].on(p)
        elif kind == 4: live[k] = Utp(s, a, p); threading.Thread(target=serve, args=(live[k],), daemon=True).start()
s = socket.create_server(("127.0.0.1", 0)); print(ih.hex(), s.getsockname()[1], hashlib.sha1(big).hexdigest(), flush=True)
while True: threading.Thread(target=serve, args=(s.accept()[0],), daemon=True).start()
