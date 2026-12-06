"""Monstrinhos animados da Quaternius (CC0, "Cute Animated Monsters", D:\\PetAssets\\monsters)
-> modelos do CS2 com esqueleto e sequencias (models/amphs/pets/m_<nome>/<nome>.vmdl).

Chamado pelo generate.py (--build). Sozinho:  python build_monsters.py
Precisa do Blender portatil (export FBX) e do scikit-free (so PIL/numpy).
"""
from pathlib import Path
import colorsys
import json
import subprocess

import sys

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from texlib import BODY_GRAY  # noqa: E402

PACK = Path(r'D:\PetAssets\monsters\Cute Animated Monsters - Aug 2020')
EXPORT = Path(r'D:\PetAssets\export')
BLENDER = Path(r'D:\ValorantPort\tools\blender-4.5.14-windows-x64\blender.exe')
HERE = Path(__file__).resolve().parent
HEIGHT_M = 0.508   # ~20 unidades do jogo

# ORDEM ACOPLADA com k_builtin_names (C++), depois dos 20 pets proprios. So APPEND.
MONSTERS = ['Alien', 'Alien_Tall', 'Bee', 'Chicken', 'Crab', 'Cthulhu', 'Cyclops', 'Deer', 'Demon',
            'Ghost', 'GreenDemon', 'Mushroom', 'Panda', 'Penguin', 'Pig', 'Skull', 'YellowDragon', 'Yeti']
FLYING = {'Bee', 'Cthulhu', 'YellowDragon'}   # Bat saiu a pedido (10-18)
LOOPING = {'Idle', 'Walk', 'Flying', 'Dance', 'Swimming'}
# acoes que o pet usa (o resto nao entra no modelo)
WANTED = ['Idle', 'Walk', 'Flying', 'Jump', 'Dance', 'Yes', 'No', 'HitRecieve']


def export(name):
    out = EXPORT / name
    if (out / 'info.json').exists():
        return json.loads((out / 'info.json').read_text())
    r = subprocess.run([str(BLENDER), '-b', str(PACK / 'Blends' / f'{name}.blend'), '-P', str(HERE / 'bl_export_monster.py'), '--',
                        str(out), str(PACK / 'Textures'), str(HEIGHT_M)], capture_output=True, text=True, errors='replace')
    if 'EXPORTED' not in r.stdout:
        raise SystemExit(f'export falhou: {name}\n{r.stdout[-1500:]}\n{r.stderr[-800:]}')
    return json.loads((out / 'info.json').read_text())


def recolor_texture(src, color_path, mask_path):
    """Corpo (matiz dominante, ou areas claras se o bicho e branco/cinza) vira cinza +
    mascara de tint; olho/boca/dente ficam com a cor original. Devolve a cor base."""
    img = np.asarray(Image.open(src).convert('RGB'), np.float32) / 255.0
    hsv = np.asarray(Image.open(src).convert('HSV'), np.float32) / 255.0
    h, s, v = hsv[..., 0], hsv[..., 1], hsv[..., 2]
    sat = (s > 0.22) & (v > 0.15)
    if sat.mean() > 0.3:
        hist, edges = np.histogram(h[sat], bins=36, range=(0, 1))
        peak = (edges[hist.argmax()] + edges[hist.argmax() + 1]) / 2
        dh = np.abs(((h - peak) + 0.5) % 1.0 - 0.5)
        mask = (dh < 0.08) & (s > 0.15) & (v > 0.12)
    else:
        mask = (v > 0.5) & (s < 0.3)
    lum = img @ np.array([0.299, 0.587, 0.114], np.float32)
    base = np.median(img[mask], axis=0) if mask.any() else np.array([0.8, 0.8, 0.8])
    base_l = max(float(base @ np.array([0.299, 0.587, 0.114])), 0.05)
    g = np.clip(BODY_GRAY * lum / base_l, 0, 1)
    out = img.copy()
    out[mask] = g[mask][:, None]
    Image.fromarray((out * 255).astype(np.uint8)).save(color_path)
    Image.fromarray((mask * 255).astype(np.uint8)).resize((img.shape[1] // 2, img.shape[0] // 2)).save(mask_path)
    r, gg, b = (int(round(x * 255)) for x in base)
    return (r << 16) | (gg << 8) | b


def vmdl_text(rel, mats, anims):
    T = '\t'
    groups = ''.join(
        f'{T*5}{{\n{T*6}_class = "MaterialGroup"\n{T*6}name = "c{i}"\n{T*6}remaps = \n{T*6}[\n'
        f'{T*7}{{\n{T*8}from = "{mats[0]}"\n{T*8}to = "{m}"\n{T*7}}},\n{T*6}]\n{T*5}}},\n' for i, m in enumerate(mats))
    anim_items = ''.join(
        f'{T*5}{{\n{T*6}_class = "AnimFile"\n{T*6}name = "{a}"\n{T*6}source_filename = "{rel}/anim_{a}.fbx"\n'
        f'{T*6}fade_in_time = 0.15\n{T*6}fade_out_time = 0.15\n{T*6}looping = {"true" if a in LOOPING else "false"}\n'
        f'{T*6}delta = false\n{T*6}worldSpace = false\n{T*6}hidden = false\n{T*6}take = 0\n{T*5}}},\n' for a in anims)
    return f'''<!-- kv3 encoding:text:version{{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}} format:modeldoc28:version{{fb63b6ca-f435-4aa0-a2c7-c66ddc651dca}} -->
{{
{T}rootNode =
{T}{{
{T*2}_class = "RootNode"
{T*2}children =
{T*2}[
{T*3}{{
{T*4}_class = "MaterialGroupList"
{T*4}children =
{T*4}[
{T*5}{{
{T*6}_class = "DefaultMaterialGroup"
{T*6}remaps = [  ]
{T*6}use_global_default = true
{T*6}global_default_material = "{mats[0]}"
{T*5}}},
{groups}{T*4}]
{T*3}}},
{T*3}{{
{T*4}_class = "RenderMeshList"
{T*4}children =
{T*4}[
{T*5}{{
{T*6}_class = "RenderMeshFile"
{T*6}name = "body"
{T*6}filename = "{rel}/mesh.fbx"
{T*6}import_scale = 1.0
{T*5}}},
{T*4}]
{T*3}}},
{T*3}{{
{T*4}_class = "AnimationList"
{T*4}children =
{T*4}[
{anim_items}{T*4}]
{T*4}default_root_bone_name = ""
{T*3}}},
{T*2}]
{T*2}model_archetype = ""
{T*2}primary_associated_entity = ""
{T*2}anim_graph_name = ""
{T*2}base_model_name = ""
{T}}}
}}
'''


def build(content_root, rel_root, shared_rel, vmat_text, palette_color, palettes):
    """Escreve fontes de todos os monstros. Devolve [(nome, vmdl_rel, anims, voa)]."""
    import shutil

    table = []
    for name in MONSTERS:
        info = export(name)
        slug = 'm_' + name.lower()
        rel = f'{rel_root}/{slug}'
        out = content_root / rel
        out.mkdir(parents=True, exist_ok=True)
        anims = [a for a in WANTED if a in info['actions']]
        src = EXPORT / name
        shutil.copy2(src / 'mesh.fbx', out / 'mesh.fbx')
        for a in anims:
            shutil.copy2(src / f'anim_{a}.fbx', out / f'anim_{a}.fbx')
        base = recolor_texture(PACK / 'Textures' / f'{name}_Texture.png', out / 'body_color.png', out / 'body_mask.png')
        spec = {'tex': 'texture', 'base': base, 'recolor': True, 'rough': 0.6}
        mats = []
        for i in range(len(palettes)):
            vname = 'body' if i == 0 else f'body_c{i}'
            c = [x / BODY_GRAY for x in palette_color(base, i)]
            m = max(c)
            tint = [x / m for x in c] if m > 1.0 else c
            (out / f'{vname}.vmat').write_text(vmat_text(spec, f'{rel}/body_color.png', f'{rel}/body_mask.png', shared_rel, tint), encoding='utf-8')
            mats.append(f'{rel}/{vname}.vmat')
        (out / f'{slug}.vmdl').write_text(vmdl_text(rel, mats, anims), encoding='utf-8')
        table.append((name, f'{rel}/{slug}.vmdl', anims, name in FLYING))
    return table


if __name__ == '__main__':
    for n in MONSTERS:
        print(n, list(export(n)['actions']))
