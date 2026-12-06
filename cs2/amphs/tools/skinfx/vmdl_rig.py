"""Read bones/attachments of a stock .vmdl_c (via Source2Viewer-CLI) and express points in root bone space."""
import re, subprocess, sys, tempfile
from pathlib import Path
import numpy as np

CS2 = Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo')
CLI = r'C:\Users\mahir\Tools\Source2Viewer\Source2Viewer-CLI.exe'
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'material_thumbs'))
import vpk  # noqa: E402

_entries = None


def dump(rel):
    global _entries
    pak = str(CS2 / 'pak01_dir.vpk')
    if _entries is None:
        _entries = vpk.entries(pak)
    data = vpk.extract(pak, _entries[rel])
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp) / 'm.vmdl_c'; p.write_bytes(data)
        return subprocess.run([CLI, '-i', str(p), '-a'], capture_output=True, text=True, encoding='utf-8', errors='replace').stdout


def vecs(block):
    return [list(map(float, m.split(','))) for m in re.findall(r'\[ ([-0-9., e]+) \]', block)]


def quat_mat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


class Rig:
    def __init__(self, text):
        sk = text[text.index('m_modelSkeleton'):]
        self.names = re.findall(r'"([^"]+)"', re.search(r'm_boneName = \s*\[([^\]]*)\]', sk).group(1))
        self.parent = list(map(int, re.findall(r'-?\d+', re.search(r'm_nParent = \s*\[([^\]]*)\]', sk).group(1))))
        self.pos = vecs(re.search(r'm_bonePosParent = \s*\[(.*?)\]\s*\n\s*m_boneRotParent', sk, re.S).group(1))
        self.rot = vecs(re.search(r'm_boneRotParent = \s*\[(.*?)\]\s*\n\s*m_boneScaleParent', sk, re.S).group(1))
        self.text = text

    def world(self, i):
        """model-space (R, t) of bone i"""
        R, t = quat_mat(self.rot[i]), np.array(self.pos[i])
        p = self.parent[i]
        if p < 0:
            return R, t
        PR, pt = self.world(p)
        return PR @ R, PR @ t + pt

    def attachment(self, name):
        i = self.text.find(f'm_name = "{name}"')
        if i < 0:
            return None
        seg = self.text[i:i + 1500]
        bone = re.search(r'm_influenceNames = \s*\[\s*"([^"]*)"', seg).group(1)
        off = vecs(re.search(r'm_vInfluenceOffsets = \s*\[(.*?)\]\s*\n\s*m_influenceWeights', seg, re.S).group(1))[0]
        R, t = self.world(self.names.index(bone))
        return R @ np.array(off) + t

    def to_root(self, p):
        """model-space point -> root bone (bone 0) local space"""
        R, t = self.world(0)
        return R.T @ (np.asarray(p) - t)
