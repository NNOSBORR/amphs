import struct, sys, os, lz4.block
from PIL import Image
import vpk

FMT = {1: ("bcn", 1, 8), 2: ("bcn", 3, 16), 20: ("bcn", 7, 16), 27: ("bcn", 4, 8), 21: ("bcn", 5, 16),
       4: ("raw", "RGBA", 4), 28: ("raw", "BGRA", 4), 19: ("bcn", 6, 16)}

def info(data):
    blocks_off = struct.unpack_from("<I", data, 8)[0] + 8
    count = struct.unpack_from("<I", data, 12)[0]
    blocks = {}
    for i in range(count):
        p = blocks_off + i * 12
        t = data[p:p + 4].decode()
        off, size = struct.unpack_from("<II", data, p + 4)
        blocks[t] = (p + 4 + off, size)
    ds, dsz = blocks["DATA"]
    r = ds
    ver, flags = struct.unpack_from("<HH", data, r); r += 4
    r += 16
    w, h, depth = struct.unpack_from("<HHH", data, r); r += 6
    fmt, mips = struct.unpack_from("<BB", data, r); r += 2
    r += 4
    ex_off_pos = r
    ex_off, ex_cnt = struct.unpack_from("<II", data, r); r += 8
    extra = {}
    if ex_cnt:
        p = ex_off_pos + ex_off
        for i in range(ex_cnt):
            t, o, s = struct.unpack_from("<III", data, p)
            extra[t] = data[p + 4 + o: p + 4 + o + s + 512]
            p += 12
    return dict(w=w, h=h, depth=depth, fmt=fmt, mips=mips, flags=flags, data_start=ds + dsz, extra=extra, size=len(data))

def mip_bytes(fmt, w, h):
    kind, a, b = FMT[fmt]
    if kind == "bcn":
        return max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * b
    return w * h * b

def decode(data, out_png=None, max_side=256):
    t = info(data)
    fmt = t["fmt"]
    if fmt not in FMT:
        return t, None
    comp = None
    if 4 in t["extra"]:
        e = t["extra"][4]
        unk1, unk2, n = struct.unpack_from("<iii", e, 0)
        comp = list(struct.unpack_from("<%di" % n, e, 12))
    pos = t["data_start"]
    img = None
    faces = 6 if (t["flags"] & 4) else 1
    for m in range(t["mips"] - 1, -1, -1):
        w = max(1, t["w"] >> m); h = max(1, t["h"] >> m)
        raw_size = mip_bytes(fmt, w, h) * faces * max(1, t["depth"] >> m)
        if comp:
            csz = comp[m]
            chunk = data[pos:pos + csz]; pos += csz
            buf = chunk if csz >= raw_size else lz4.block.decompress(chunk, uncompressed_size=raw_size)
        else:
            buf = data[pos:pos + raw_size]; pos += raw_size
        if m == 0:
            kind, a, b = FMT[fmt]
            one = mip_bytes(fmt, w, h)
            if kind == "bcn":
                img = Image.frombytes({4:"L",5:"RGB",6:"RGBF"}.get(a,"RGBA"), (w, h), buf[:one], "bcn", a).convert("RGBA")
            else:
                img = Image.frombytes("RGBA", (w, h), buf[:one], "raw", a)
    if img and out_png:
        im = img.copy(); im.thumbnail((max_side, max_side))
        im.save(out_png)
    return t, img

if __name__ == "__main__":
    d = os.path.join(vpk.CS2, "pak01_dir.vpk")
    e = vpk.entries(d)
    os.makedirs("prev", exist_ok=True)
    for name in sys.argv[1:]:
        data = vpk.extract(d, e[name])
        try:
            t, img = decode(data, os.path.join("prev", name.replace("/", "__") + ".png"))
            print(name, t["w"], t["h"], "fmt", t["fmt"], "mips", t["mips"], "flags", t["flags"], "ok" if img else "nofmt")
        except Exception as ex:
            print(name, "ERR", ex)
