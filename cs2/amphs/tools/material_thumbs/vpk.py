import struct, sys, os

CS2 = r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo"

def read_cstr(f):
    b = bytearray()
    while True:
        c = f.read(1)
        if not c or c == b"\0":
            return b.decode("utf-8", "replace")
        b += c

def entries(dirfile):
    out = {}
    with open(dirfile, "rb") as f:
        sig, ver, tree = struct.unpack("<III", f.read(12))
        if ver == 2:
            f.read(16)
        while True:
            ext = read_cstr(f)
            if not ext:
                break
            while True:
                path = read_cstr(f)
                if not path:
                    break
                while True:
                    name = read_cstr(f)
                    if not name:
                        break
                    crc, pre, arc, off, ln, term = struct.unpack("<IHHIIH", f.read(18))
                    predata = f.read(pre)
                    full = (path.strip() + "/" if path.strip() not in ("", " ") else "") + name + "." + ext
                    out[full] = (arc, off, ln, predata)
    return out

def extract(dirfile, ent):
    arc, off, ln, pre = ent
    if arc == 0x7FFF:
        raise Exception("embedded in dir not supported")
    base = dirfile[:-8]
    with open(f"{base}_{arc:03d}.vpk", "rb") as f:
        f.seek(off)
        return pre + f.read(ln)

if __name__ == "__main__":
    which = sys.argv[1]
    d = os.path.join(CS2, which)
    e = entries(d)
    if sys.argv[2] == "list":
        pat = sys.argv[3] if len(sys.argv) > 3 else ""
        for k in sorted(e):
            if pat in k:
                print(k, e[k][2])
    elif sys.argv[2] == "get":
        data = extract(d, e[sys.argv[3]])
        open(sys.argv[4], "wb").write(data)
        print(len(data))
