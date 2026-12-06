import re, collections, json
t = open("items_game.txt", encoding="utf8").read()
t = re.sub(r"//[^\n]*", "", t)
tok = re.findall(r'"([^"]*)"|([{}])', t)
def parse(i):
    d = []
    while i < len(tok):
        s, b = tok[i]
        if b == "}": return d, i + 1
        key = s; i += 1
        s2, b2 = tok[i]
        if b2 == "{":
            v, i = parse(i + 1)
        else:
            v = s2; i += 1
        d.append((key, v))
    return d, i
root, _ = parse(0)
ig = dict(root)["items_game"]
pk_blocks = [v for k, v in ig if k == "paint_kits"]
print("paint_kits blocks", len(pk_blocks))
styles = collections.Counter(); nostyle = []
kits = {}
for b in pk_blocks:
    for kid, kv in b:
        if not isinstance(kv, list): continue
        d = dict((k, v) for k, v in kv if not isinstance(v, list))
        kits[kid] = d
        st = d.get("style")
        styles[st] += 1
        if st is None: nostyle.append((kid, d.get("name")))
print(styles); print(len(nostyle), nostyle[:40])
json.dump(kits, open("kits.json", "w"))
for s in "123456789":
    print(s, [d.get("name") for k, d in kits.items() if d.get("style") == s][:6])
print(set(k for d in kits.values() for k in d))
