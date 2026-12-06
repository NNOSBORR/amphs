"""Inspect the supplied extreme-pitch hypothesis using installed tier0 math.

Runs in this Python process only: no attachment, injection or game mutation.
Passing this check establishes bounded trigonometry, not exploit validity or
server-side acceptance of a command.
"""
import argparse
import ctypes
import hashlib
import math
import os
from pathlib import Path
import struct

parser = argparse.ArgumentParser()
parser.add_argument('--bin', type=Path, default=Path(
    r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\bin\win64'))
args = parser.parse_args()
path = args.bin.resolve() / 'tier0.dll'
print('tier0 SHA256:', hashlib.sha256(path.read_bytes()).hexdigest())
with os.add_dll_directory(str(path.parent)):
    library = ctypes.CDLL(str(path))
    sincos = library.V_sincosf
    sincos.argtypes = [ctypes.c_float, ctypes.POINTER(ctypes.c_float), ctypes.POINTER(ctypes.c_float)]
    sincos.restype = None
    maximum = struct.unpack('<f', bytes.fromhex('ffff7f7f'))[0]
    # Client AngleVectors at 0x18173EEC0 multiplies in float32 before calling
    # tier0 V_sincosf. Reproduce that rounding, not Python's double arithmetic.
    scale = ctypes.c_float(math.pi / 180).value
    for pitch in (0.0, 89.0, 180.0, maximum):
        radians = ctypes.c_float(ctypes.c_float(pitch).value * scale).value
        sine, cosine = ctypes.c_float(), ctypes.c_float()
        sincos(radians, ctypes.byref(sine), ctypes.byref(cosine))
        length = math.hypot(sine.value, cosine.value)
        print(f'pitch={pitch:.9g} radians={radians:.9g} sin={sine.value:.9g} cos={cosine.value:.9g} length={length:.9g}')
        assert math.isfinite(sine.value) and math.isfinite(cosine.value)
        assert abs(sine.value) <= 1 and abs(cosine.value) <= 1
        assert abs(length - 1) < 1e-6
print('PASS: FLT_MAX pitch reaches a finite unit direction in the installed math routine')
