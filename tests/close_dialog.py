"""Closes one named dialog belonging to one process. usage: close_dialog.py TITLE NRO_PATH"""
import ctypes as C, re, subprocess, sys, time
def sh(*a): return subprocess.run(a, capture_output=True, text=True).stdout
X = C.CDLL("libX11.so.6"); X.XOpenDisplay.restype = C.c_void_p; X.XInternAtom.argtypes = [C.c_void_p, C.c_char_p, C.c_int]; X.XInternAtom.restype = C.c_ulong
X.XSendEvent.argtypes = [C.c_void_p, C.c_ulong, C.c_int, C.c_long, C.c_void_p]; X.XFlush.argtypes = [C.c_void_p]
class CM(C.Structure): _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("send", C.c_int), ("dpy", C.c_void_p), ("win", C.c_ulong), ("mt", C.c_ulong), ("fmt", C.c_int), ("l", C.c_long * 5), ("pad", C.c_long * 24)]
d = X.XOpenDisplay(None)
for _ in range(60):
    pids = {p for p in sh("pgrep", "-f", sys.argv[2]).split()}
    for w in re.findall(r"0x[0-9a-f]+", sh("xprop", "-root", "_NET_CLIENT_LIST")):
        o = sh("xprop", "-id", w, "_NET_WM_PID", "WM_NAME"); m = re.search(r"= (\d+)", o)
        if m and m[1] in pids and sys.argv[1] in o:
            e = CM(33, 0, 1, d, int(w, 16), X.XInternAtom(d, b"WM_PROTOCOLS", 0), 32); e.l[0] = X.XInternAtom(d, b"WM_DELETE_WINDOW", 0)
            X.XSendEvent(d, int(w, 16), 0, 0, C.byref(e)); X.XFlush(d); print("closed", w); sys.exit()
    time.sleep(.5)
print("dialog not seen")
