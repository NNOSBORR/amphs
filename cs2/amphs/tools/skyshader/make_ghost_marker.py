"""Marcador do chams "ghost hp" -> assets/shader_markers/ghost_hp.vtex_c.

13 x 19 RGBA8888 sem mip: dimensao fora da faixa dos shader materials
(12 x 20..), entao o hook de SRV do sky_shader reconhece este sozinho e troca o
PS do draw pelo do ghost hp (corte do modelo na altura da vida).

Uso: python -I make_ghost_marker.py   (precisa Pillow + resourcecompiler do CS2)
"""
import os
import pathlib
import shutil
import subprocess
import sys

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import make_shader_materials as msm  # noqa: E402

NAME = "ghost_hp"
W, H = 13, 19


def main() -> int:
    os.makedirs(msm.CONTENT, exist_ok=True)
    Image.new("RGBA", (W, H), (200, 220, 255, 255)).save(os.path.join(msm.CONTENT, NAME + ".png"))
    vtex_src = os.path.join(msm.CONTENT, NAME + ".vtex")
    with open(vtex_src, "w", newline="\n") as f:
        f.write(msm.VTEX.format(name=NAME))
    r = subprocess.run([msm.RC, "-nop4", "-game", msm.vpk.CS2, "-i", vtex_src],
                       cwd=os.path.dirname(msm.RC), capture_output=True, text=True, errors="ignore")
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:], file=sys.stderr)
        return 1
    src = os.path.join(msm.GAME_OUT, NAME + ".vtex_c")
    t = msm.vtex.info(open(src, "rb").read())
    assert (t["w"], t["h"], t["mips"]) == (W, H, 1), t
    msm.ASSETS.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, msm.ASSETS / (NAME + ".vtex_c"))
    print(f"[ghost marker] {W}x{H} fmt {t['fmt']} -> {msm.ASSETS / (NAME + '.vtex_c')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
