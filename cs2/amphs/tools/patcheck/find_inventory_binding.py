# Re-derives the constants in project/core/features/changer/inventory_binding.hpp from a client.dll
# (RTTI vtables + prologue/branch signatures). Usage: python find_inventory_binding.py <client.dll>
import pefile, re, struct, sys
path = sys.argv[1]
pe = pefile.PE(path, fast_load=True)
img = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
print("ts", hex(pe.FILE_HEADER.TimeDateStamp), "size", hex(pe.OPTIONAL_HEADER.SizeOfImage))
secs = {s.Name.rstrip(b'\0').decode(): (s.VirtualAddress, s.VirtualAddress + s.Misc_VirtualSize) for s in pe.sections}
text = secs['.text']; rdata = secs['.rdata']
q = lambda r: struct.unpack_from('<Q', img, r)[0]
d = lambda r: struct.unpack_from('<I', img, r)[0]
i32 = lambda r: struct.unpack_from('<i', img, r)[0]

def td(name):
    off = img.find(b'.?AV' + name.encode() + b'@@\0')
    if off < 0: off = img.find(b'.?AV' + name.encode() + b'@GCSDK@@\0')
    return off - 16 if off >= 0 else None

def vtable(name):
    t = td(name)
    # COL: sig=1, offset=0, cd, td_rva, cd_rva, self_rva
    for m in re.finditer(re.escape(struct.pack('<I', t)), img[rdata[0]:rdata[1]]):
        col = rdata[0] + m.start() - 12
        if d(col) == 1 and d(col + 4) == 0 and d(col + 20) == col:
            ref = img.find(struct.pack('<Q', base + col), rdata[0], rdata[1])
            if ref >= 0: return ref + 8
    return None

vt = {n: vtable(n) for n in ['CCSInventoryManager', 'CCSPlayerInventory', 'CEconItem', 'CGCClientSharedObjectTypeCache']}
for k, v in vt.items(): print(k, hex(v) if v else None)
mgr, inv, item, cache = vt.values()
out = {}
out['manager_vtable'] = mgr; out['inventory_vtable'] = inv; out['item_vtable'] = item; out['cache_vtable'] = cache
out['equip_item'] = q(mgr + 69*8) - base
out['local_inventory'] = q(mgr + 72*8) - base
out['item_type'] = q(item + 8) - base
out['cache_add'] = q(cache + 8) - base

T = img[text[0]:text[1]]
def riprefs(target, ops=rb'[\x48\x4c][\x8d\x89\x8b]'):
    res = []
    for m in re.finditer(ops + rb'[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]', T):
        r = text[0] + m.start()
        if r + 7 + i32(r + 3) == target: res.append(r)
    return res

# manager global object: lea reg,[mgr_vtable] then mov [rip+X],reg
cands = set()
for r in riprefs(mgr, rb'[\x48\x4c]\x8d'):
    for j in range(r + 7, r + 40):
        if img[j] in (0x48, 0x4c) and img[j+1] == 0x89 and (img[j+2] & 0xc7) == 5:
            cands.add(j + 7 + i32(j + 3)); break
print("manager obj candidates", [hex(c) for c in cands])
out['manager_rva'] = sorted(cands)

# create_item: allocator prologue, followed by item vtable lea within 0x60 bytes
ci = []
for m in re.finditer(re.escape(bytes([0x48,0x83,0xec,0x28,0xb9,0x48,0,0,0])), T):
    r = text[0] + m.start()
    for j in range(r, r + 0x80):
        if img[j] in (0x48,0x4c) and img[j+1] == 0x8d and (img[j+2]&0xc7)==5 and j+7+i32(j+3) == item:
            ci.append(r); break
out['create_item'] = ci

# set_attribute: function referencing TD ISchemaAttributeTypeBase<unsigned int>
t = img.find(b'.?AV?$ISchemaAttributeTypeBase@I@@\0') - 16
refs = riprefs(t)
sa = []
for r in refs:
    # walk back to prologue
    for s in range(r, r - 0x400, -1):
        if img[s:s+10] == bytes([0x48,0x89,0x6c,0x24,0x20,0x57,0x41,0x56,0x41,0x57]) and img[s-1] in (0xcc, 0xc3, 0x90):
            sa.append((hex(r), s)); break
print("set_attribute TD refs", [hex(x) for x in refs], sa)
out['set_attribute'] = sorted({s for _, s in sa})

# unlock
un = []
for m in re.finditer(rb'\xe8....\x84\xc0\x75\x09\x83\xfd\x38\x0f\x85', T, re.S):
    r = text[0] + m.start()
    ret = r + 5; tgt = ret + i32(r + 1)
    un.append((ret, tgt, img[ret:ret+13].hex(), img[tgt:tgt+15].hex()))
out['unlock'] = [(hex(a), hex(b), c, e) for a, b, c, e in un]
for k, v in out.items():
    print(k, hex(v) if isinstance(v, int) else ([hex(x) if isinstance(x,int) else x for x in v]))
