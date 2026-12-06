"""Check the actual compiled resources, not just authored KV3 strings."""
from pathlib import Path
import argparse
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools/worldfx'))
import kv3

parser = argparse.ArgumentParser()
parser.add_argument('--viewer', default='C:/Users/mahir/tools/Source2Viewer/Source2Viewer-CLI.exe')
parser.add_argument('--game-output', type=Path, default=Path('F:/SteamLibrary/steamapps/common/Counter-Strike Global Offensive/game/csgo_addons/amphs_worldfx'))
args = parser.parse_args()
header = (root/'project/core/resources/particles/worldfx.hpp').read_text()
routes = (root/'project/core/resources/particles/embedded.hpp').read_text()
out = root/'build-clangcl/worldfx-verify'
out.mkdir(parents=True, exist_ok=True)
total = 0
for source in sorted((root/'tools/worldfx/content').rglob('*')):
    if source.suffix not in ('.vpcf', '.vtex'): continue
    relative = source.relative_to(root/'tools/worldfx/content').as_posix()
    compiled = args.game_output/(relative+'_c')
    kind = '_effect' if source.suffix == '.vpcf' else '_texture'
    name = source.stem.removesuffix('_v2') + kind
    body = re.search(r'unsigned char '+name+r'\[\] = \{(.*?)\};', header, re.S).group(1)
    data = bytes(int(x,16) for x in re.findall(r'0x([0-9a-f]{2})', body))
    assert data == compiled.read_bytes(), f'Stale embedded bytes: {name}'
    assert f'"{relative}"' in routes, f'Missing runtime dependency: {relative}'
    total += len(data)
    if source.suffix != '.vpcf': continue
    decoded = out/source.name
    subprocess.run([args.viewer,'-i',str(compiled),'-d','-o',str(decoded)], check=True, capture_output=True)
    particle = kv3.loads(decoded.read_text())
    if source.stem.startswith('lightning_') and source.stem.endswith('_v3'):
        count = 24 if source.stem == 'lightning_native_v3' else 10
        assert particle['m_nMaxParticles'] == count
        emitter = particle['m_Emitters'][0]
        assert emitter['_class'] == 'C_OP_InstantaneousEmitter'
        assert emitter['m_nParticlesToEmit']['m_flLiteralValue'] == count
        assert .02 <= emitter['m_flStartTime']['m_flLiteralValue'] <= .05
        path = next(i for i in particle['m_Initializers'] if i['_class'] == 'C_INIT_CreateSequentialPath')
        assert path['m_flNumToAssign'] == count
        assert len(particle['m_Renderers']) == 2
        for renderer in particle['m_Renderers']:
            assert renderer['_class'] == 'C_OP_RenderRopes' and not renderer.get('m_bDisableOperator',False)
            assert renderer['m_nOutputBlendMode'] == 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
            assert renderer['m_vecTexturesInput'][0]['m_hTexture'] == 'materials/particle/bendibeam.vtex'
        opacity = next(op for op in particle['m_Operators'] if op['_class'] == 'C_OP_RemapCPtoScalar')
        assert opacity['m_nCPInput'] == 8 and opacity['m_nFieldOutput'] == 7
        if source.stem == 'lightning_native_v3':
            assert len(particle['m_Children']) == 3
            assert [str(c['m_ChildRef']) for c in particle['m_Children']] == [f'particles/embedded/lightning_branch{i}_v3.vpcf' for i in range(3)]
        continue
    if source.stem == 'lightning_v2':
        assert particle['m_nMaxParticles'] == 1
        emitter = particle['m_Emitters'][0]
        assert emitter['_class'] == 'C_OP_InstantaneousEmitter' and emitter['m_nParticlesToEmit']['m_flLiteralValue'] == 1
        renderer = particle['m_Renderers'][0]
        assert renderer['m_flRadiusScale']['m_nControlPoint'] == 4
        assert renderer['m_flAlphaScale']['m_nControlPoint'] == 4 and renderer['m_flAlphaScale']['m_nVectorComponent'] == 1
        assert renderer['m_nOutputBlendMode'] == 'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD'
        assert any(i['m_nOutputField'] == 1 and .5 < i['m_InputValue']['m_flLiteralValue'] < 1 for i in particle['m_Initializers'] if i['_class'] == 'C_INIT_InitFloat')
        continue
    if source.stem == 'amphetamine_v2':
        children = [str(c['m_ChildRef']) for c in particle['m_Children']]
        assert children == [f'particles/embedded/{n}_v2.vpcf' for n in ('capsule','tablet','syringe')]
        continue
    if source.stem.startswith('sky_'):
        # Sky objects contract: CP0 lock, CP1 tint, CP2.y sim rate, CP4 size/alpha, no fog, depth-tested.
        assert particle.get('m_bInfiniteBounds') is True
        assert 0 < particle['m_nMaxParticles'] <= 1500
        pre = particle['m_PreEmissionOperators'][-1]
        assert pre['_class'] == 'C_OP_SetSimulationRate'
        speed = pre['m_flSimulationScale']
        assert speed['m_nControlPoint'] == 2 and speed['m_nVectorComponent'] == 1
        lock = next(op for op in particle['m_Operators'] if op['_class'] == 'C_OP_PositionLock')
        assert lock.get('m_TransformInput', {}).get('m_nControlPoint', 0) == 0
        tint = next(op for op in particle['m_Operators'] if op['_class'] == 'C_OP_RemapCPtoVector')
        assert tint['m_nCPInput'] == 1 and tint['m_nFieldOutput'] == 6
        for renderer in particle['m_Renderers']:
            assert renderer['m_nFogType'] == 'PARTICLE_FOG_DISABLED'
            assert not renderer.get('m_bDisableZBuffering', False)
            assert renderer['m_flRadiusScale']['m_nControlPoint'] == 4 and renderer['m_flRadiusScale'].get('m_nVectorComponent', 0) == 0
            assert renderer['m_flAlphaScale']['m_nControlPoint'] == 4 and renderer['m_flAlphaScale']['m_nVectorComponent'] == 1
        continue
    rate = particle['m_Emitters'][0]['m_flEmitRate']
    assert rate['m_nType'] == 'PF_TYPE_CONTROL_POINT_COMPONENT' and rate['m_nControlPoint'] == 2
    assert rate.get('m_nVectorComponent',0) == 0 and rate['m_nMapType'] == 'PF_MAP_TYPE_MULT'
    assert rate['m_flMultFactor'] > 0
    pre = particle['m_PreEmissionOperators'][-1]
    assert pre['_class'] == 'C_OP_SetSimulationRate'
    speed = pre['m_flSimulationScale']
    assert speed['m_nType'] == 'PF_TYPE_CONTROL_POINT_COMPONENT' and speed['m_nControlPoint'] == 2 and speed['m_nVectorComponent'] == 1
    assert 0 < particle['m_nMaxParticles'] <= 10500
    for renderer in particle['m_Renderers']:
        size = renderer['m_flRadiusScale']
        assert size['m_nType'] == 'PF_TYPE_CONTROL_POINT_COMPONENT' and size['m_nControlPoint'] == 4
        assert size.get('m_nVectorComponent',0) == 0 and size['m_nMapType'] == 'PF_MAP_TYPE_MULT'
    movement = next(op for op in particle['m_Operators'] if op['_class'] == 'C_OP_BasicMovement')
    assert movement['m_Gravity']['m_nType'] == 'PVEC_TYPE_CP_VALUE'
    assert movement['m_Gravity']['m_nControlPoint'] == 3
    collision = particle['m_Constraints'][0]
    assert collision['_class'] == 'C_OP_WorldTraceConstraint'
    assert collision['m_flOpStrength']['m_nControlPoint'] == 2
    assert collision['m_flOpStrength']['m_nVectorComponent'] == 2
    if source.stem == 'butterflies_v2':
        sprite = particle['m_Renderers'][0]
        assert sprite['m_bAnimateInFPS'] and sprite['m_flAnimationRate'] == 20
    if source.stem == 'shooting_stars_v2':
        assert any(r['_class'] == 'C_OP_RenderTrails' and r['m_flMaxLength'] >= 100 for r in particle['m_Renderers'])
    if source.stem == 'fireflies_v2':
        pulse = next(op for op in particle['m_Operators'] if op['_class'] == 'C_OP_OscillateScalar')
        assert pulse.get('m_nField', 7) == 7
        assert pulse['m_RateMin'] < 0 < pulse['m_RateMax']
        assert 0 < pulse['m_FrequencyMin'] < pulse['m_FrequencyMax']
        operators = [op['_class'] for op in particle['m_Operators']]
        assert operators.index('C_OP_OscillateScalar') > operators.index('C_OP_FadeInSimple')
    if source.stem.endswith('_controlled'):
        baseline = kv3.loads((root/f'tools/worldfx/baseline/{source.stem.removesuffix("_controlled")}.vpcf').read_text())
        authored = kv3.loads(source.read_text())
        for key in ('m_Initializers',):
            assert authored.get(key) == baseline.get(key), f'Original appearance changed: {source.stem}/{key}'
        for original, updated in zip(baseline['m_Renderers'], authored['m_Renderers'], strict=True):
            assert updated['m_flRadiusScale']['m_flMultFactor'] == original.get('m_flRadiusScale',{}).get('m_flLiteralValue',1.0)
            assert {k:v for k,v in original.items() if k != 'm_flRadiusScale'} == {k:v for k,v in updated.items() if k != 'm_flRadiusScale'}
        original_ops = baseline['m_Operators']
        new_ops = authored['m_Operators']
        for original, updated in zip(original_ops,new_ops,strict=True):
            assert {k:v for k,v in original.items() if k != 'm_Gravity'} == {k:v for k,v in updated.items() if k != 'm_Gravity'}
print(f'PASS: compiled controls, mixed children, complete embedded dependencies and preserved original art/movement; {total} bytes')
