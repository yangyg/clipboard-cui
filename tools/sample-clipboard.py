"""Put a picture on the Windows clipboard, to try ClipVault's picture capture.

    python tools/sample-clipboard.py [width height]

No dependencies: it builds a 24-bit DIB by hand and hands it to the clipboard
with ctypes, the same format Explorer and Paint use when you copy an image.
"""
import ctypes
import struct
import sys
from ctypes import wintypes

CF_DIB = 8
GMEM_MOVEABLE = 0x0002

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

user32.OpenClipboard.argtypes = [wintypes.HWND]
user32.OpenClipboard.restype = wintypes.BOOL
user32.EmptyClipboard.restype = wintypes.BOOL
user32.CloseClipboard.restype = wintypes.BOOL
user32.SetClipboardData.argtypes = [wintypes.UINT, wintypes.HANDLE]
user32.SetClipboardData.restype = wintypes.HANDLE
kernel32.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
kernel32.GlobalAlloc.restype = wintypes.HGLOBAL
kernel32.GlobalLock.argtypes = [wintypes.HGLOBAL]
kernel32.GlobalLock.restype = ctypes.c_void_p
kernel32.GlobalUnlock.argtypes = [wintypes.HGLOBAL]
kernel32.GlobalFree.argtypes = [wintypes.HGLOBAL]


def make_dib(w, h):
    """Gradient with a few bands, bottom-up, 24 bits per pixel."""
    stride = (w * 3 + 3) & ~3
    pixels = bytearray()
    for y in range(h):          # DIB rows run bottom to top
        ty = (h - 1 - y) / max(1, h - 1)
        row = bytearray()
        for x in range(w):
            tx = x / max(1, w - 1)
            r = int(14 + 40 * ty)
            g = int(120 + 90 * tx)
            b = int(200 - 150 * ty)
            if 0.42 < ty < 0.46 or 0.72 < ty < 0.74:
                r, g, b = 250, 250, 250
            row += bytes((b, g, r))   # BGR
        row += b"\x00" * (stride - len(row))
        pixels += row

    header = struct.pack(
        "<IiiHHIIiiII",
        40,        # biSize
        w,         # biWidth
        h,         # biHeight (positive: bottom-up)
        1,         # biPlanes
        24,        # biBitCount
        0,         # biCompression = BI_RGB
        len(pixels),
        2835, 2835,
        0, 0,
    )
    return header + bytes(pixels)


def main():
    w = int(sys.argv[1]) if len(sys.argv) > 1 else 1280
    h = int(sys.argv[2]) if len(sys.argv) > 2 else 800
    dib = make_dib(w, h)

    if not user32.OpenClipboard(None):
        raise SystemExit("the clipboard is busy, try again")
    try:
        user32.EmptyClipboard()
        handle = kernel32.GlobalAlloc(GMEM_MOVEABLE, len(dib))
        if not handle:
            raise SystemExit("out of memory")
        ptr = kernel32.GlobalLock(handle)
        ctypes.memmove(ptr, dib, len(dib))
        kernel32.GlobalUnlock(handle)
        if not user32.SetClipboardData(CF_DIB, handle):
            kernel32.GlobalFree(handle)
            raise SystemExit("the system refused the picture")
    finally:
        user32.CloseClipboard()
    print(f"put a {w}x{h} picture on the clipboard")


if __name__ == "__main__":
    main()
