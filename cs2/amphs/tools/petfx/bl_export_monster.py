"""Blender (background): exporta um monstro da Quaternius pro pipeline do petfx.

  blender -b <Monstro.blend> -P bl_export_monster.py -- <saida_dir> <textures_dir> <altura_alvo_m>

- religa a textura (Textures/<Nome>_Texture.png)
- gira o modelo pra frente = +X (Quaternius = -Y) e escala pra altura alvo
- <saida>/mesh.fbx (malha + esqueleto, sem animacao)
- <saida>/anim_<Acao>.fbx (uma por acao, so o take dela)
- <saida>/info.json (acoes, quadros, fps, altura)
"""
import json
import math
import os
import sys

import bpy
from mathutils import Matrix

argv = sys.argv[sys.argv.index('--') + 1:]
out_dir, tex_dir, target_h = argv[0], argv[1], float(argv[2])
os.makedirs(out_dir, exist_ok=True)
name = os.path.splitext(os.path.basename(bpy.data.filepath))[0]

own = os.path.join(tex_dir, name + '_Texture.png')
for img in bpy.data.images:
    if img.source == 'FILE' and os.path.exists(own):
        img.filepath = os.path.abspath(own)
        img.reload()

scene = bpy.context.scene
for o in list(scene.objects):
    if o.type in ('CAMERA', 'LIGHT'):
        bpy.data.objects.remove(o)
arm = next(o for o in scene.objects if o.type == 'ARMATURE')
meshes = [o for o in scene.objects if o.type == 'MESH']
actions = [a for a in bpy.data.actions]

# altura no repouso (sem acao)
if arm.animation_data:
    arm.animation_data.action = None
for pb in arm.pose.bones:
    pb.matrix_basis = Matrix.Identity(4)
bpy.context.view_layer.update()
zs = []
for o in meshes:
    dg = bpy.context.evaluated_depsgraph_get()
    ev = o.evaluated_get(dg)
    me = ev.to_mesh()
    zs += [(ev.matrix_world @ v.co).z for v in me.vertices]
    ev.to_mesh_clear()
height = max(zs) - min(zs)
k = target_h / height

# gira (-Y -> +X) e escala na raiz: o pai de tudo e o objeto armature
roots = [o for o in scene.objects if o.parent is None]
for o in roots:
    o.matrix_world = Matrix.Rotation(math.radians(90), 4, 'Z') @ Matrix.Scale(k, 4) @ o.matrix_world
objs = [o for o in scene.objects if o.type in ('ARMATURE', 'MESH', 'EMPTY')]
for o in scene.objects:
    o.hide_set(False)
    o.hide_viewport = False
    o.select_set(o in objs)
bpy.context.view_layer.objects.active = arm
with bpy.context.temp_override(active_object=arm, object=arm, selected_objects=objs, selected_editable_objects=objs):
    if arm.mode != 'OBJECT':
        bpy.ops.object.mode_set(mode='OBJECT')
    bpy.ops.object.transform_apply(location=False, rotation=True, scale=True)

common = dict(use_selection=False, apply_unit_scale=True, apply_scale_options='FBX_SCALE_ALL', add_leaf_bones=False,
              bake_space_transform=False, object_types={'ARMATURE', 'MESH'}, use_armature_deform_only=True,
              path_mode='STRIP', mesh_smooth_type='FACE')
bpy.ops.export_scene.fbx(filepath=os.path.join(out_dir, 'mesh.fbx'), bake_anim=False, **common)

info = {'name': name, 'height_m': target_h, 'actions': {}}
for act in actions:
    arm.animation_data_create()
    arm.animation_data.action = act
    f0, f1 = (int(round(x)) for x in act.frame_range)
    scene.frame_start, scene.frame_end = f0, f1
    safe = act.name.replace('|', '_').replace(' ', '_').replace('.', '_')
    bpy.ops.export_scene.fbx(filepath=os.path.join(out_dir, f'anim_{safe}.fbx'), bake_anim=True, bake_anim_use_all_actions=False,
                             bake_anim_use_nla_strips=False, bake_anim_force_startend_keying=True, bake_anim_simplify_factor=0.0, **common)
    info['actions'][safe] = {'frames': [f0, f1], 'fps': scene.render.fps}

with open(os.path.join(out_dir, 'info.json'), 'w') as f:
    json.dump(info, f, indent=1)
print('EXPORTED', name, len(actions), 'actions, scale', k)
