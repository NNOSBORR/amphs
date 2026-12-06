"""Blender (background): renderiza cada FBX de uma lista e anota as animacoes.

  blender -b -P bl_preview.py -- <saida_dir> <fbx1> <fbx2> ...

Saida: <saida_dir>/<nome>.png (3/4 de frente, fundo transparente) + anims.json.
"""
import json
import math
import os
import sys

import bpy
from mathutils import Vector

argv = sys.argv[sys.argv.index('--') + 1:]
out_dir, files = argv[0], argv[1:]
os.makedirs(out_dir, exist_ok=True)
info = {}

for path in files:
    name = os.path.splitext(os.path.basename(path))[0]
    if path.lower().endswith('.blend'):
        bpy.ops.wm.open_mainfile(filepath=path)
        before = set()
        # textura da pasta Textures/ ao lado (os .blend apontam pra caminho da maquina do autor)
        tex_dir = os.path.join(os.path.dirname(os.path.dirname(path)), 'Textures')
        own = os.path.join(tex_dir, name + '_Texture.png')
        for img in bpy.data.images:
            if img.source != 'FILE':
                continue
            cand = os.path.join(tex_dir, os.path.basename(bpy.path.abspath(img.filepath)))
            if os.path.exists(own):
                cand = own            # monstros: 1 textura por modelo, nome = arquivo
            if os.path.exists(cand):
                img.filepath = os.path.abspath(cand)
                img.reload()
        for o in list(bpy.context.scene.objects):
            if o.type in ('CAMERA', 'LIGHT'):
                bpy.data.objects.remove(o)
    else:
        bpy.ops.wm.read_factory_settings(use_empty=True)
        before = set(bpy.data.actions.keys())
        bpy.ops.import_scene.fbx(filepath=path)
    actions = [a.name for a in bpy.data.actions if a.name not in before]
    meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    arm = next((o for o in bpy.context.scene.objects if o.type == 'ARMATURE'), None)
    # pose de repouso / primeiro quadro do idle se existir
    if arm and arm.animation_data is not None:
        idle = next((bpy.data.actions[a] for a in actions if 'idle' in a.lower()), None)
        if idle:
            arm.animation_data.action = idle
        bpy.context.scene.frame_set(1)
    bpy.context.view_layer.update()
    pts = []
    for o in meshes:
        dg = bpy.context.evaluated_depsgraph_get()
        ev = o.evaluated_get(dg)
        me = ev.to_mesh()
        pts += [ev.matrix_world @ v.co for v in me.vertices]
        ev.to_mesh_clear()
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    center = (lo + hi) / 2
    size = max(hi - lo)
    info[name] = {'actions': actions, 'size': [round(x, 3) for x in (hi - lo)], 'bones': len(arm.data.bones) if arm else 0,
                  'tris': sum(len(o.data.polygons) for o in meshes), 'materials': sorted({s.material.name for o in meshes for s in o.material_slots if s.material})}

    scene = bpy.context.scene
    cam_data = bpy.data.cameras.new('cam')
    cam_data.type = 'ORTHO'
    cam_data.ortho_scale = size * 1.25
    cam = bpy.data.objects.new('cam', cam_data)
    scene.collection.objects.link(cam)
    # FBX da Quaternius: frente = -Y (Blender). Camera 3/4 de frente, um pouco de cima
    az, el = math.radians(-60), math.radians(14)
    d = Vector((math.cos(el) * math.cos(az), math.cos(el) * math.sin(az), math.sin(el)))
    cam.location = center + d * size * 4
    cam.rotation_euler = (center - cam.location).to_track_quat('-Z', 'Y').to_euler()
    scene.camera = cam
    sun = bpy.data.lights.new('sun', 'SUN')
    sun.energy = 3.0
    sun_o = bpy.data.objects.new('sun', sun)
    sun_o.rotation_euler = (math.radians(40), 0, math.radians(-30))
    scene.collection.objects.link(sun_o)
    scene.render.engine = 'BLENDER_EEVEE_NEXT' if 'BLENDER_EEVEE_NEXT' in [e.identifier for e in bpy.types.RenderSettings.bl_rna.properties['engine'].enum_items] else 'BLENDER_EEVEE'
    scene.render.film_transparent = True
    scene.render.resolution_x = scene.render.resolution_y = 320
    scene.world = bpy.data.worlds.new('w')
    scene.world.color = (0.55, 0.55, 0.6)
    scene.view_settings.view_transform = 'Standard'
    scene.render.filepath = os.path.join(out_dir, name + '.png')
    bpy.ops.render.render(write_still=True)

with open(os.path.join(out_dir, 'anims.json'), 'w') as f:
    json.dump(info, f, indent=1)
