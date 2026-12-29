"""The dashboard backdrop: ps5/pic0.png (3840x2160) to ps5/pic0.dds, BC7 in a DX10 DDS with a game's own header
layout (linear size, one mip, DXGI_FORMAT_BC7_UNORM, a 2D texture). Needs pillow and etcpak (pip).

  python ps5/tools/make_backdrop.py [in.png] [out.dds]
"""
import struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main():
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "ps5/pic0.png"
    dst = Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / "ps5/pic0.dds"
    from PIL import Image
    import etcpak
    im = Image.open(src).convert("RGBA")
    if im.size != (3840, 2160):
        im = im.resize((3840, 2160), Image.LANCZOS)
    w, h = im.size
    data = etcpak.compress_bc7(im.tobytes(), w, h)
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000   # caps, height, width, pixelformat, mipmapcount, linearsize
    hdr = b"DDS " + struct.pack("<7I", 124, flags, h, w, len(data), 1, 1) + b"\0" * 44
    hdr += struct.pack("<8I", 32, 0x4, int.from_bytes(b"DX10", "little"), 0, 0, 0, 0, 0)   # pixel format: FOURCC DX10
    hdr += struct.pack("<5I", 0x1000, 0, 0, 0, 0)   # caps: texture
    hdr += struct.pack("<5I", 98, 3, 0, 1, 1)       # DXGI_FORMAT_BC7_UNORM, TEXTURE2D, array of 1, alpha straight (depth 1 and alpha 1 as in titles whose wallpaper shows)
    dst.write_bytes(hdr + data)
    print(f"{dst}: {w}x{h} BC7, {dst.stat().st_size} bytes")


if __name__ == "__main__":
    main()
