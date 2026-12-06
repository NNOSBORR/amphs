"""Extrai a colisao do mundo de um mapa CS2 (world_physics.vmdl_c, bloco PHYS) em triangulos.

Uso (rodar sempre com -I; os dados extraidos ficam fora desta pasta):
    python -I extract.py de_mirage [--out C:/Users/mahir/cs2_mapdata] [--game "F:/.../game/csgo"]

Gera em <out>/<mapa>/:
    raw/maps/<mapa>/world_physics.vmdl_c   (copia extraida do vpk pelo Source2Viewer-CLI)
    raw/phys.txt                           (dump KV3 texto do bloco PHYS)
    collision.npz                          verts f32[N,3], tris i32[M,3], tri_attr u8, tri_src u8 (0 mesh,1 hull),
                                           tri_part i32 (indice do mesh/hull), tri_mat i16 (surfaceprop), tri_player u8
                                           (1 bloqueia player, 2 sky, 0 nao), tri_edge_real u8 (bits: aresta i=(t[i],t[i+1])
                                           e aresta real; nos hulls as diagonais do leque nao sao arestas)
    collision.json                         tabela de atributos + contagens

Somente leitura do jogo: o vpk e lido pelo CLI, nada e escrito na pasta do jogo.
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kv3text  # noqa: E402

CLI = r'C:\Users\mahir\Tools\Source2Viewer\Source2Viewer-CLI.exe'
GAME = r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo'
OUT = r'C:\Users\mahir\cs2_mapdata'

# Camadas (InteractAs) que o hull do player trata como solidas. MASK_PLAYERSOLID do CS2 =
# solid | playerclip | window | passbullets | (player/npc/physics). ladder tambem bloqueia o hull.
PLAYER_LAYERS = {'playerclip', 'window', 'passbullets', 'ladder'}
# sky: o toolsskybox bloqueia o player, mas fica fora do mapa jogavel -> marcado a parte (tri_player=2)


def classify_attr(a):
    """1 = bloqueia player, 2 = sky (bloqueia, mas e skybox), 0 = nao bloqueia."""
    group = a.get('m_CollisionGroupString', '').lower()
    inter = {s.lower() for s in a.get('m_InteractAsStrings', [])}
    excl = {s.lower() for s in a.get('m_InteractExcludeStrings', [])}
    if 'player' in excl:
        return 0
    if 'sky' in inter:
        return 2
    if group == 'default' and not inter:
        return 1
    if inter & PLAYER_LAYERS:
        return 1
    return 0  # npcclip puro, csgo_grenadeclip, etc.


def run_cli(args):
    r = subprocess.run([CLI] + args, capture_output=True, text=True, encoding='utf-8', errors='replace')
    if r.returncode != 0:
        raise RuntimeError('Source2Viewer-CLI falhou: %s\n%s' % (' '.join(args), r.stdout[-2000:] + r.stderr[-2000:]))
    return r.stdout


def ensure_dump(mapname, game, out_dir):
    raw = os.path.join(out_dir, 'raw')
    vmdl = os.path.join(raw, 'maps', mapname, 'world_physics.vmdl_c')
    txt = os.path.join(raw, 'phys.txt')
    vpk = os.path.join(game, 'maps', mapname + '.vpk')
    if not os.path.isfile(vmdl):
        os.makedirs(raw, exist_ok=True)
        run_cli(['-i', vpk, '-f', 'maps/%s/world_physics.vmdl_c' % mapname, '-o', raw])
    if not os.path.isfile(txt) or os.path.getmtime(txt) < os.path.getmtime(vmdl):
        dump = run_cli(['-i', vmdl, '-b', 'PHYS'])
        with open(txt, 'w', encoding='utf-8') as f:
            f.write(dump)
    return vmdl, txt


def f32(blob):
    return np.frombuffer(blob, dtype='<f4')


def mesh_tris(m):
    verts = f32(m['m_Vertices']).reshape(-1, 3)
    tris = np.frombuffer(m['m_Triangles'], dtype='<i4').reshape(-1, 3)
    mats = m.get('m_Materials') or []
    mats = np.asarray(mats, dtype=np.int16) if len(mats) else None
    return verts, tris, mats


def hull_polys(h):
    """RnHull: half-edges {next,twin,origin,face} u8; faces = 1 edge u8 cada; planes = n.xyz,d."""
    pos = h.get('m_VertexPositions')
    if pos is None or (isinstance(pos, list) and not pos):
        # formato antigo: m_Vertices = float3
        verts = f32(h['m_Vertices']).reshape(-1, 3)
    else:
        verts = f32(pos).reshape(-1, 3)
    edges = np.frombuffer(h['m_Edges'], dtype=np.uint8).reshape(-1, 4)
    faces = np.frombuffer(h['m_Faces'], dtype=np.uint8)
    planes = f32(h['m_Planes']).reshape(-1, 4)
    polys = []
    for fi, e0 in enumerate(faces):
        poly, e, guard = [], int(e0), 0
        while True:
            poly.append(int(edges[e, 2]))
            e = int(edges[e, 0])
            guard += 1
            if e == e0 or guard > 256:
                break
        polys.append(poly)
    return verts, polys, planes


def extract(mapname, game=GAME, out=OUT, quiet=False):
    out_dir = os.path.join(out, mapname)
    t0 = time.time()
    _, txt = ensure_dump(mapname, game, out_dir)
    with open(txt, encoding='utf-8') as f:
        text = f.read()
    root = kv3text.parse(text[text.index('--- Data for block "PHYS" ---'):])
    attrs = root['m_collisionAttributes']
    attr_class = [classify_attr(a) for a in attrs]

    V, T, A, S, P, MAT, R = [], [], [], [], [], [], []
    NODES, node_start, tri_start, MID = [], [0], [], []
    nv = 0
    nt = 0
    bad_hull_faces = 0
    for part in root['m_parts']:
        shape = part['m_rnShape']
        for mi, me in enumerate(shape.get('m_meshes', [])):
            verts, tris, mats = mesh_tris(me['m_Mesh'])
            V.append(verts)
            T.append(tris + nv)
            nv += len(verts)
            n = len(tris)
            nodes = me['m_Mesh'].get('m_Nodes') or b''
            nodes = np.frombuffer(nodes, dtype='<u4').reshape(-1, 8) if len(nodes) else np.zeros((0, 8), np.uint32)
            NODES.append(nodes)
            node_start.append(node_start[-1] + len(nodes))
            tri_start.append(nt)
            MID.append(np.full(n, len(tri_start) - 1, np.int32))
            nt += n
            A.append(np.full(n, me['m_nCollisionAttributeIndex'], np.uint8))
            S.append(np.zeros(n, np.uint8))
            R.append(np.full(n, 7, np.uint8))
            P.append(np.full(n, mi, np.int32))
            MAT.append(mats if mats is not None and len(mats) == n else np.full(n, me['m_nSurfacePropertyIndex'], np.int16))
        for hi, hu in enumerate(shape.get('m_hulls', [])):
            verts, polys, planes = hull_polys(hu['m_Hull'])
            tri, real = [], []
            for fi, poly in enumerate(polys):
                if len(poly) < 3:
                    bad_hull_faces += 1
                    continue
                # fan; garantir winding com a normal do plano da face (para fora)
                a = verts[poly[0]]
                pedges = {frozenset((poly[i], poly[(i + 1) % len(poly)])) for i in range(len(poly))}
                for k in range(1, len(poly) - 1):
                    t = [poly[0], poly[k], poly[k + 1]]
                    nrm = np.cross(verts[t[1]] - a, verts[t[2]] - a)
                    if fi < len(planes) and np.dot(nrm, planes[fi, :3]) < 0:
                        t = [t[0], t[2], t[1]]
                    tri.append(t)
                    # bit i = aresta (t[i], t[i+1]) e aresta real do poligono (nao diagonal do leque)
                    real.append(sum(1 << i for i in range(3) if frozenset((t[i], t[(i + 1) % 3])) in pedges))
            if not tri:
                continue
            tri = np.asarray(tri, np.int32)
            V.append(verts)
            T.append(tri + nv)
            nv += len(verts)
            n = len(tri)
            A.append(np.full(n, hu['m_nCollisionAttributeIndex'], np.uint8))
            S.append(np.ones(n, np.uint8))
            R.append(np.asarray(real, np.uint8))
            P.append(np.full(n, hi, np.int32))
            MAT.append(np.full(n, hu['m_nSurfacePropertyIndex'], np.int16))
            MID.append(np.full(n, -1, np.int32))
            nt += n

    verts = np.concatenate(V).astype(np.float32)
    tris = np.concatenate(T).astype(np.int32)
    tri_attr = np.concatenate(A)
    tri_player = np.asarray(attr_class, np.uint8)[tri_attr]
    np.savez_compressed(os.path.join(out_dir, 'collision.npz'), verts=verts, tris=tris, tri_attr=tri_attr,
                        tri_src=np.concatenate(S), tri_part=np.concatenate(P), tri_mat=np.concatenate(MAT),
                        tri_player=tri_player, tri_edge_real=np.concatenate(R),
                        mesh_nodes=np.concatenate(NODES) if NODES else np.zeros((0, 8), np.uint32),
                        mesh_node_start=np.asarray(node_start, np.int32), mesh_tri_start=np.asarray(tri_start, np.int32),
                        tri_mesh=np.concatenate(MID))
    shape = root['m_parts'][0]['m_rnShape']
    info = {
        'map': mapname,
        'meshes': len(shape.get('m_meshes', [])),
        'hulls': len(shape.get('m_hulls', [])),
        'verts': int(len(verts)),
        'tris': int(len(tris)),
        'tris_player': int((tri_player == 1).sum()),
        'tris_sky': int((tri_player == 2).sum()),
        'bad_hull_faces': bad_hull_faces,
        'attributes': [{
            'index': i,
            'group': a.get('m_CollisionGroupString'),
            'interact_as': a.get('m_InteractAsStrings', []),
            'interact_exclude': a.get('m_InteractExcludeStrings', []),
            'blocks_player': attr_class[i],
            'tris_mesh': int(((tri_attr == i) & (np.concatenate(S) == 0)).sum()),
            'tris_hull': int(((tri_attr == i) & (np.concatenate(S) == 1)).sum()),
        } for i, a in enumerate(attrs)],
        'surface_property_hashes': root.get('m_surfacePropertyHashes', []),
        'seconds': round(time.time() - t0, 1),
    }
    with open(os.path.join(out_dir, 'collision.json'), 'w', encoding='utf-8') as f:
        json.dump(info, f, indent=1)
    if not quiet:
        print(json.dumps({k: v for k, v in info.items() if k != 'surface_property_hashes'}, indent=1))
    return info


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('maps', nargs='+')
    ap.add_argument('--game', default=GAME)
    ap.add_argument('--out', default=OUT)
    a = ap.parse_args()
    for m in a.maps:
        extract(m, a.game, a.out)
