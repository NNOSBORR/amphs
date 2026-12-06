"""Simulacao do canhoto (agente lefthand, 2026-10-05 manha).

Modelo do motor (IDB client 10-03):
  attachment A = osso * (ta, Ra): pos = b.pos + s*Rb*ta, escala s, R = Rb*Ra        (sub_181772790)
  canhoto (pawn m_bLeftHanded, arma != C4): escala |s|, R = R * RF                 (sub_1810C7070)
      RF = diag(-1,1,-1) p/ muzzle_flash, muzzle_flash2, shell_eject, shell_eject2
      RF = diag( 1,-1,-1) p/ o resto (weapon_holster_center, stattrak, nametag)
  CP point_follow = A' * M: pos = A'.pos + A'.escala * R_A' * M.t                 (sub_180BA4EB0 caso 5)
Queremos CP = b.pos + s*Rb*p (= skinning da malha). Matriz do attachment_offset:
  destro  M.t = Ra^T (p - ta);  canhoto M.t = s * F * Ra^T (p - ta), F tem que ser = RF.

Roda com os dados reais de skin_effects_blades.hpp + skin_effects_blade_attachments.hpp.
"""
import re, pathlib
import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[3] / "project/core/features/changer"
blades_src = (ROOT / "skin_effects_blades.hpp").read_text(encoding="utf-8")
atts_src = (ROOT / "skin_effects_blade_attachments.hpp").read_text(encoding="utf-8")

num = r"(-?[\d.]+)f"
atts = {}
for m in re.finditer(r'\{ (\d+), (\d+), "(\w+)", \{ ' + ", ".join([num] * 3) + r" \}, \{ " + ", ".join([num] * 4) + r" \} \}", atts_src):
    d, b, name = int(m[1]), int(m[2]), m[3]
    atts[(d, b)] = (name, np.array([float(m[i]) for i in (4, 5, 6)]), np.array([float(m[i]) for i in (7, 8, 9, 10)]))

blades = []
for line in blades_src.splitlines():
    m = re.match(r"\s*\{ (\d+), (\d+), \{ (.*)", line)
    if not m:
        continue
    pts = [float(x) for x in re.findall(r"(-?[\d.]+)f", m[3])]
    blades.append((int(m[1]), int(m[2]), np.array(pts[:72]).reshape(24, 3)))


def qm(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


D_MUZ = np.diag([-1.0, 1, -1])
D_OTH = np.diag([1.0, -1, -1])
MUZ = {"muzzle_flash", "muzzle_flash2", "shell_eject", "shell_eject2"}
rng = np.random.default_rng(7)


def rand_rot():
    q = rng.normal(size=4)
    return qm(q / np.linalg.norm(q))


def cp_error(pts, name, ta, Ra, s, left, F_ours, s_bind):
    Rb, bp = rand_rot(), rng.normal(size=3) * 100
    RF = D_MUZ if name in MUZ else D_OTH
    err = 0.0
    for p in pts:
        want = bp + s * Rb @ p
        Mt = (s_bind * F_ours @ Ra.T @ (p - ta)) if left else (Ra.T @ (p - ta))
        Apos = bp + s * Rb @ ta
        RA, sc = (Rb @ Ra @ RF, abs(s)) if left else (Rb @ Ra, s)
        err = max(err, np.linalg.norm(Apos + sc * RA @ Mt - want))
    return err


worst = {"destro": 0, "canhoto_fix": 0, "canhoto_v19": 0, "canhoto_sinal_velho": 0}
for d, b, pts in blades:
    a = atts.get((d, b)) or atts.get((d, 1))  # navaja: portador no weapon_offset (pontos ja levados pro cabo)
    if not a:
        continue
    name, ta, q = a
    Ra = qm(q)
    F_fix = D_MUZ if name in MUZ else D_OTH
    worst["destro"] = max(worst["destro"], cp_error(pts, name, ta, Ra, 1, False, F_fix, 1))
    worst["canhoto_fix"] = max(worst["canhoto_fix"], cp_error(pts, name, ta, Ra, -1, True, F_fix, -1))
    worst["canhoto_fix"] = max(worst["canhoto_fix"], cp_error(pts, name, ta, Ra, 1, True, F_fix, 1))  # osso +1 (adaga)
    e19 = cp_error(pts, name, ta, Ra, -1, True, D_MUZ, -1)
    worst["canhoto_v19"] = max(worst["canhoto_v19"], e19)
    worst["canhoto_sinal_velho"] = max(worst["canhoto_sinal_velho"], cp_error(pts, name, ta, Ra, -1, True, F_fix, 1))
    print(f"def {d:4d} bone {b} att {name:22s} v19 erro max {e19:5.2f} u")

print({k: round(v, 4) for k, v in worst.items()})
# Talon: deslocamento do ultimo ponto do contorno visto do attachment, v19 x correto
talon = next(p for d, b, p in blades if d == 523)
dlt = talon[11] - atts[(523, 1)][1]
print("talon ponta: correto", dlt, " v19", D_OTH @ D_MUZ @ dlt, "(X espelhado = print 08:35)")
