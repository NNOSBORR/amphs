"""Author compact world particle sources and original vector sprite artwork."""
from pathlib import Path
import math
import kv3

ROOT = Path(__file__).resolve().parent
CONTENT = ROOT / 'content'
HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'

def random_float(field, low, high):
    return f'''{{ _class = "C_INIT_InitFloat" m_nOutputField = {field}
        m_InputValue = {{ m_nType = "PF_TYPE_RANDOM_UNIFORM" m_flRandomMin = {low} m_flRandomMax = {high} }} }}'''

def vector(values):
    return '{ m_nType = "PVEC_TYPE_LITERAL" m_vLiteralValue = [ ' + ', '.join(map(str, values)) + ' ] }'

def effect(name, cap, rate, radius, velocity, lifetime, spin):
    initializers = ',\n'.join([
        '{ _class = "C_INIT_CreateWithinBox" m_vecMin = ' + vector([-420, -420, -60]) + ' m_vecMax = ' + vector([420, 420, 360]) + ' }',
        random_float(1, *lifetime), random_float(3, *radius), random_float(7, .65, 1.0),
        random_float(4, 0, 360), random_float(5, -spin, spin),
        '{ _class = "C_INIT_VelocityRandom" m_LocalCoordinateSystemSpeedMin = ' + vector(velocity[0]) + ' m_LocalCoordinateSystemSpeedMax = ' + vector(velocity[1]) + ' }',
    ])
    return HEADER + f'''{{
    _class = "CParticleSystemDefinition"
    m_nBehaviorVersion = 12
    m_nMaxParticles = {cap * 3}
    m_PreEmissionOperators = [ {{ _class = "C_OP_SetSimulationRate" m_flSimulationScale = {{ m_nType = "PF_TYPE_CONTROL_POINT_COMPONENT" m_nControlPoint = 2 m_nVectorComponent = 1 }} }} ]
    m_Emitters = [ {{ _class = "C_OP_ContinuousEmitter" m_flEmitRate = {{ m_nType = "PF_TYPE_CONTROL_POINT_COMPONENT" m_nControlPoint = 2 m_nVectorComponent = 0 m_nMapType = "PF_MAP_TYPE_MULT" m_flMultFactor = {rate} }} }} ]
    m_Initializers = [ {initializers} ]
    m_Operators = [
        {{ _class = "C_OP_BasicMovement" }},
        {{ _class = "C_OP_SpinUpdate" }},
        {{ _class = "C_OP_FadeAndKill" }},
        {{ _class = "C_OP_FadeInSimple" m_flFadeInTime = 0.15 }},
        {{ _class = "C_OP_OscillateVector" m_RateMin = [ -0.1, -0.1, -0.04 ] m_RateMax = [ 0.1, 0.1, 0.04 ]
            m_FrequencyMin = [ 0.15, 0.15, 0.2 ] m_FrequencyMax = [ 0.5, 0.5, 0.7 ] }},
        {{ _class = "C_OP_RemapCPtoVector" m_nCPInput = 1 m_nFieldOutput = 6
            m_vInputMax = [ 255.0, 255.0, 255.0 ] m_vOutputMax = [ 1.0, 1.0, 1.0 ] }}
    ]
    m_Renderers = [ {{
        _class = "C_OP_RenderSprites"
        m_vecTexturesInput = [ {{ m_hTexture = resource:"materials/particles/amphs_world_v2/{name}.vtex" }} ]
        m_flSelfIllumAmount = {{ m_nType = "PF_TYPE_LITERAL" m_flLiteralValue = 1.0 }}
    }} ]
}}
'''

ART = {
    'sakura': '''<defs><linearGradient id="petal" x1=".2" y1="0" x2=".8" y2="1"><stop stop-color="#fff7fc"/><stop offset=".6" stop-color="#f9bed4"/><stop offset="1" stop-color="#e78aad"/></linearGradient></defs>
    <path d="M49 116 C34 86 24 55 38 29 C46 13 59 9 68 13 L72 20 L79 16 C95 28 98 47 90 66 C81 88 62 103 49 116Z" fill="url(#petal)"/>
    <path d="M50 110 C58 77 77 51 74 26" fill="none" stroke="#fff9fc" stroke-opacity=".48" stroke-width="1.5"/>
    <path d="M50 110 Q48 76 40 51 Q50 67 58 75" fill="#f29fbd" fill-opacity=".25"/>''',
    'ash': '''<path d="M51 22 L77 28 L88 43 L99 51 L87 65 L93 83 L68 105 L50 93 L32 99 L28 76 L35 59 L25 44Z" fill="#c8c4be" fill-opacity=".8"/>
    <path d="M51 30 L66 48 L53 68 L37 75 L41 52Z" fill="#f3eee8" fill-opacity=".5"/>
    <path d="M67 55 L86 51 L77 81 L63 94 L58 73Z" fill="#8c8780" fill-opacity=".6"/>''',
    'butterflies': '''<defs><linearGradient id="wing" x2="0" y2="1"><stop stop-color="#ffffff"/><stop offset="1" stop-color="#b7c4dd"/></linearGradient></defs>
    <g fill="url(#wing)" stroke="#67748b" stroke-width="2" stroke-linejoin="round">
    <path d="M61 62 C47 22 16 8 10 23 C2 44 13 66 38 68 C12 76 20 106 34 105 C47 105 55 84 61 70Z"/>
    <path d="M67 62 C81 22 112 8 118 23 C126 44 115 66 90 68 C116 76 108 106 94 105 C81 105 73 84 67 70Z"/>
    </g><g fill="none" stroke="#7d8ba4" stroke-width="1.5" stroke-opacity=".75">
    <path d="M59 62 Q35 49 16 26 M57 64 Q30 61 13 48 M57 73 L31 96 M69 62 Q93 49 112 26 M71 64 Q98 61 115 48 M71 73 L97 96"/>
    </g><g fill="#f5f8ff"><ellipse cx="25" cy="34" rx="4" ry="6"/><ellipse cx="103" cy="34" rx="4" ry="6"/>
    <circle cx="33" cy="85" r="4"/><circle cx="95" cy="85" r="4"/></g>
    <path d="M63 49 Q54 34 51 38 M65 49 Q74 34 77 38" fill="none" stroke="#c0cce1" stroke-width="2"/>
    <ellipse cx="64" cy="66" rx="3.5" ry="23" fill="#dce5f4"/><circle cx="64" cy="45" r="4" fill="#edf3ff"/>''',
}

ART.update({
    'shooting_stars': '''<defs><radialGradient id="star"><stop stop-color="#ffffff"/><stop offset=".18" stop-color="#e0efff"/><stop offset=".45" stop-color="#9ccfff" stop-opacity=".65"/><stop offset="1" stop-color="#7d9fff" stop-opacity="0"/></radialGradient></defs><circle cx="64" cy="64" r="61" fill="url(#star)"/><path d="M64 25 L69 58 L103 64 L69 70 L64 103 L59 70 L25 64 L59 58Z" fill="#fff" fill-opacity=".85"/>''',
    'fireflies': '''<defs><radialGradient id="glow"><stop stop-color="#ffffc7" stop-opacity=".95"/><stop offset=".22" stop-color="#eeff83" stop-opacity=".8"/><stop offset=".5" stop-color="#d4f460" stop-opacity=".25"/><stop offset="1" stop-color="#a9dc43" stop-opacity="0"/></radialGradient></defs>
    <circle cx="64" cy="74" r="53" fill="url(#glow)"/>
    <g fill="#e9efcc" fill-opacity=".48"><ellipse cx="53" cy="56" rx="9" ry="17" transform="rotate(-38 53 56)"/><ellipse cx="75" cy="56" rx="9" ry="17" transform="rotate(38 75 56)"/></g>
    <ellipse cx="64" cy="62" rx="4" ry="12" fill="#8d9950"/><circle cx="64" cy="49" r="4" fill="#aab279"/>
    <ellipse cx="64" cy="75" rx="7" ry="10" fill="#f1ff9e"/><ellipse cx="64" cy="76" rx="3.5" ry="6" fill="#ffffe8"/>''',
    'autumn_leaves': '''<defs><linearGradient id="leaf" x1="0" y1="0" x2=".8" y2="1"><stop stop-color="#ffd56c"/><stop offset=".45" stop-color="#e99638"/><stop offset="1" stop-color="#ad4822"/></linearGradient></defs>
    <path d="M63 104 L44 98 L44 91 L22 85 L31 74 L12 50 L31 53 L30 40 L48 56 L48 31 L55 35 L65 8 L74 35 L81 30 L80 54 L100 39 L98 54 L117 50 L98 73 L106 82 L83 89 L84 97 L69 104Z" fill="url(#leaf)" stroke="#a54e29" stroke-width="1.3" stroke-linejoin="round"/>
    <path d="M61 120 Q69 83 65 22 M67 69 L37 48 M67 79 L26 59 M67 88 L38 83 M68 66 L93 48 M68 77 L103 59 M68 90 L91 82" fill="none" stroke="#8e4929" stroke-opacity=".65" stroke-width="2" stroke-linecap="round"/>
    <path d="M63 96 Q63 63 63 35" fill="none" stroke="#ffdd91" stroke-opacity=".65" stroke-width="1.5"/>''',
    'capsule': '''<g transform="rotate(35 64 64)"><rect x="43" y="13" width="42" height="102" rx="21" fill="#f5f4ff" stroke="#8d80bd" stroke-width="2"/>
    <path d="M43 64 V34 A21 21 0 0 1 85 34 V64Z" fill="#b09aea"/><path d="M43 64 H85" stroke="#796fa0" stroke-width="2"/>
    <path d="M52 32 Q52 23 61 22 M52 40 V54" fill="none" stroke="white" stroke-opacity=".75" stroke-width="4" stroke-linecap="round"/></g>''',
    'tablet': '''<g transform="rotate(-28 64 64)"><ellipse cx="64" cy="68" rx="43" ry="36" fill="#aca6ba"/>
    <ellipse cx="64" cy="60" rx="43" ry="36" fill="#f2edf8" stroke="#d0c6dd" stroke-width="2"/>
    <path d="M29 60 H99" stroke="#a49ab7" stroke-width="5"/><path d="M31 57 H97" stroke="#fff" stroke-width="2"/>
    <path d="M33 44 Q52 22 81 34" fill="none" stroke="#fff" stroke-width="4" stroke-linecap="round"/></g>''',
    'syringe': '''<g transform="rotate(35 64 64)" stroke-linejoin="round"><path d="M64 89 V119" stroke="#d5e7f5" stroke-width="3"/>
    <path d="M59 80 H69 V94 H59Z" fill="#b99adf"/><rect x="49" y="27" width="30" height="57" rx="4" fill="#e8f3fa" stroke="#9caac3" stroke-width="2"/>
    <path d="M51 55 H77 V80 H51Z" fill="#c49be6"/><path d="M54 31 V76" stroke="#fff" stroke-width="3"/>
    <path d="M69 38 H77 M66 47 H77 M69 57 H77 M66 66 H77" fill="none" stroke="#7181a3" stroke-width="2"/>
    <path d="M43 28 H85 M64 12 V25 M52 11 H76" fill="none" stroke="#c1cfe5" stroke-width="5" stroke-linecap="round"/></g>''',
})

def environment_controls(data, name):
    # Render-time scaling updates live particles and preserves each renderer's base radius.
    for renderer in data.get('m_Renderers', []):
        scale = renderer.get('m_flRadiusScale', {}).get('m_flLiteralValue', 1.0)
        renderer['m_flRadiusScale'] = {'m_nType':'PF_TYPE_CONTROL_POINT_COMPONENT',
            'm_nControlPoint':4, 'm_nVectorComponent':0,
            'm_nMapType':'PF_MAP_TYPE_MULT', 'm_flMultFactor':scale}
    for op in data.get('m_Operators', []):
        if op['_class'] == 'C_OP_BasicMovement':
            op['m_Gravity'] = {'m_nType':'PVEC_TYPE_CP_VALUE', 'm_nControlPoint':3}
    # Preserve original rain/snow contact behavior; decorative sprites bounce/slide.
    constraints = data.setdefault('m_Constraints', [])
    if not constraints:
        constraints.append({'_class':'C_OP_WorldTraceConstraint',
            'm_nCollisionMode':'COLLISION_MODE_PER_PARTICLE_TRACE',
            'm_nCollisionModeMin':'COLLISION_MODE_PER_PARTICLE_TRACE',
            'm_nTraceSet':'PARTICLE_TRACE_SET_STATIC', 'm_CollisionGroupName':'DEBRIS',
            'm_bWorldOnly':True, 'm_bKillonContact':name == 'shooting_stars',
            'm_flBounceAmount':{'m_flLiteralValue':.25}, 'm_flSlideAmount':{'m_flLiteralValue':.7}})
    for op in constraints:
        op['m_flOpStrength'] = {'m_nType':'PF_TYPE_CONTROL_POINT_COMPONENT','m_nControlPoint':2,'m_nVectorComponent':2}
    return data

def controlled_baseline(name):
    data = kv3.loads((ROOT / f'baseline/{name}.vpcf').read_text())
    # Keep original art/movement. Normalize saturated emitters to their original
    # steady population so the quantity slider scales count rather than a capped rate.
    life = data.get('m_flConstantLifespan', 1.0)
    for init in data.get('m_Initializers', []):
        if init.get('_class') == 'C_INIT_InitFloat' and init.get('m_nOutputField') == 1:
            value = init['m_InputValue']
            life = (value['m_flRandomMin'] + value['m_flRandomMax']) * .5 if value.get('m_nType') == 'PF_TYPE_RANDOM_UNIFORM' else value.get('m_flLiteralValue', 1.0)
    cap = data['m_nMaxParticles']
    for emitter in data['m_Emitters']:
        assert emitter['_class'] == 'C_OP_ContinuousEmitter'
        rate = min(emitter['m_flEmitRate']['m_flLiteralValue'], cap / max(life, .1))
        emitter['m_flEmitRate'] = {'m_nType':'PF_TYPE_CONTROL_POINT_COMPONENT','m_nControlPoint':2,'m_nVectorComponent':0,'m_nMapType':'PF_MAP_TYPE_MULT','m_flMultFactor':rate}
    data['m_nMaxParticles'] = cap * 3
    data.setdefault('m_PreEmissionOperators', []).append({'_class':'C_OP_SetSimulationRate','m_flSimulationScale':{'m_nType':'PF_TYPE_CONTROL_POINT_COMPONENT','m_nControlPoint':2,'m_nVectorComponent':1}})
    return HEADER + kv3.dumps(environment_controls(data, name)) + '\n'


ART['hearts'] = '''<defs><linearGradient id="heart" x1=".3" y1="0" x2=".7" y2="1"><stop stop-color="#ffb3d1"/><stop offset=".55" stop-color="#ff4d8b"/><stop offset="1" stop-color="#d81b5c"/></linearGradient></defs>
    <path d="M64 112 C30 88 8 66 8 42 C8 24 22 12 38 12 C50 12 59 19 64 29 C69 19 78 12 90 12 C106 12 120 24 120 42 C120 66 98 88 64 112Z" fill="url(#heart)"/>
    <ellipse cx="38" cy="34" rx="14" ry="9" transform="rotate(-35 38 34)" fill="#ffffff" fill-opacity=".55"/>'''

def main():
    # Original branching bolt, with a narrow white core and soft blue corona.
    branches = [
        ('M73 1 L66 9 L69 13 L59 20 L63 25 L54 32 L59 36 L46 47 L51 51 L41 60 L45 66 L34 79 L38 83 L29 99 L32 103 L24 116 L21 127',1.0),
        ('M59 20 L75 28 L73 32 L86 41 L82 46 L94 57 L91 63 L102 77',.55),
        ('M46 47 L33 48 L35 52 L24 59 L27 62 L16 77 L12 79',.55),
        ('M41 60 L53 69 L57 68 L64 80 L71 82 L69 90 L80 104 L83 117',.45),
        ('M86 41 L99 42 L103 48 L112 53 L119 62',.25),
        ('M24 59 L17 56 L10 61 L4 65',.25),
        ('M64 80 L58 91 L60 96 L52 106',.22),
        ('M29 99 L18 102 L21 107 L12 115',.2)]
    ART['lightning'] = '<defs><filter id="corona"><feGaussianBlur stdDeviation="1.7"/></filter></defs>' + ''.join(
        f'<path d="{path}" fill="none" stroke="{color}" stroke-width="{width*scale}" stroke-opacity="{alpha}" stroke-linecap="round" stroke-linejoin="round" {extra}/>'
        for color,width,alpha,extra in [('#759bff',4,.55,'filter="url(#corona)"'),('#b4d7ff',1.5,.9,''),('#ffffff',.6,1,'')]
        for path,scale in branches)
    textures = CONTENT / 'materials/particles/amphs_world_v2'
    particles = CONTENT / 'particles/embedded'
    textures.mkdir(parents=True, exist_ok=True)
    particles.mkdir(parents=True, exist_ok=True)
    template = (ROOT / '../../assets/amphs-badge.vtex').resolve().read_text(encoding='utf-8-sig')
    for name, art in ART.items():
        (textures / f'{name}.svg').write_text('<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">' + art + '</svg>', encoding='utf-8')
        vtex = template.replace('panorama/images/icons/amphs/badge-v2.png', f'materials/particles/amphs_world_v2/{name}.png').replace('"64"', '"128"')
        if name == 'lightning': vtex = vtex.replace('"128"', '"512"')
        (textures / f'{name}.vtex').write_text(vtex, encoding='utf-8')
    # Eight frames with fixed canvas/pivot, only the wings contract. The native
    # sheet compiler packages the loop and UV rectangles into the VTEX resource.
    wings, body = ART['butterflies'].split('<path d="M63 49', 1)
    frames = []
    for i in range(8):
        width = .15 + .85 * (.5 + .5 * math.cos(math.tau * i / 8))
        art = f'<g transform="translate(64 0) scale({width:.4f} 1) translate(-64 0)">{wings}</g><path d="M63 49' + body
        frame = f'butterflies_f{i:02}'
        (textures/f'{frame}.svg').write_text('<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">'+art+'</svg>')
        frames.append(f'frame {frame}.png 0.05')
    (textures/'butterflies.mks').write_text('sequence 0\nloop\n'+'\n'.join(frames)+'\n')
    vtex = (textures/'butterflies.vtex').read_text().replace('butterflies.png','butterflies.mks').replace('"128"','"1024"')
    (textures/'butterflies.vtex').write_text(vtex)
    bolt = {
        '_class':'CParticleSystemDefinition', 'm_nBehaviorVersion':12, 'm_nMaxParticles':1,
        'm_Emitters':[{'_class':'C_OP_InstantaneousEmitter','m_nParticlesToEmit':{'m_flLiteralValue':1.0}}],
        'm_Initializers':[
            {'_class':'C_INIT_CreateWithinBox','m_vecMin':{'m_vLiteralValue':[0,0,0]},'m_vecMax':{'m_vLiteralValue':[0,0,0]}},
            {'_class':'C_INIT_InitFloat','m_nOutputField':1,'m_InputValue':{'m_flLiteralValue':.68}},
            {'_class':'C_INIT_InitFloat','m_nOutputField':3,'m_InputValue':{'m_flLiteralValue':1.0}}],
        'm_Operators':[{'_class':'C_OP_FadeAndKill'},
            {'_class':'C_OP_RemapCPtoVector','m_nCPInput':1,'m_nFieldOutput':6,
                'm_vInputMax':[255.0,255.0,255.0],'m_vOutputMax':[1.0,1.0,1.0]}],
        'm_Renderers':[{'_class':'C_OP_RenderSprites',
            'm_vecTexturesInput':[{'m_hTexture':kv3.Resource('materials/particles/amphs_world_v2/lightning.vtex')}],
            'm_nOutputBlendMode':'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD',
            'm_flSelfIllumAmount':{'m_flLiteralValue':1.0},
            'm_flRadiusScale':{'m_nType':'PF_TYPE_CONTROL_POINT_COMPONENT','m_nControlPoint':4,'m_nVectorComponent':0},
            'm_flAlphaScale':{'m_nType':'PF_TYPE_CONTROL_POINT_COMPONENT','m_nControlPoint':4,'m_nVectorComponent':1}}]}
    (particles/'lightning_v2.vpcf').write_text(HEADER + kv3.dumps(bolt), encoding='utf-8')
    # Native rope particles, using the game's storm beam texture. Unlike the
    # shipped legacy storm definitions, these renderers are actually enabled.
    # Delay birth slightly so all endpoint CPs exist before sequential emission.
    def lightning_rope(start, end, count, radius, jitter):
        return {
            '_class':'CParticleSystemDefinition', 'm_nBehaviorVersion':12,
            'm_nMaxParticles':count,
            'm_Emitters':[{'_class':'C_OP_InstantaneousEmitter',
                'm_flStartTime':{'m_flLiteralValue':.035},
                'm_nParticlesToEmit':{'m_flLiteralValue':float(count)}}],
            'm_Initializers':[
                {'_class':'C_INIT_CreateSequentialPath','m_flNumToAssign':float(count),
                 'm_PathParams':{'m_nStartControlPointNumber':start,'m_nEndControlPointNumber':end}},
                {'_class':'C_INIT_PositionOffset','m_OffsetMin':[-jitter,-jitter,-jitter*.4],
                 'm_OffsetMax':[jitter,jitter,jitter*.4]},
                {'_class':'C_INIT_InitFloat','m_nOutputField':1,'m_InputValue':{'m_flLiteralValue':.72}},
                {'_class':'C_INIT_InitFloat','m_nOutputField':3,'m_InputValue':{'m_flLiteralValue':radius}},
                {'_class':'C_INIT_InitFloat','m_nOutputField':7,'m_InputValue':{'m_flLiteralValue':1.0}}],
            'm_Operators':[
                {'_class':'C_OP_Decay'},
                {'_class':'C_OP_RemapCPtoVector','m_nCPInput':9,'m_nFieldOutput':6,
                 'm_vInputMax':[255.,255.,255.],'m_vOutputMax':[1.,1.,1.]},
                {'_class':'C_OP_RemapCPtoScalar','m_nCPInput':8,'m_nField':0,'m_nFieldOutput':7,
                 'm_flInputMin':0.,'m_flInputMax':1.,'m_flOutputMin':0.,'m_flOutputMax':1.}],
            'm_Renderers':[
                {'_class':'C_OP_RenderRopes','m_flOverbrightFactor':gain,'m_flRadiusScale':width,
                 'm_flTextureVWorldSize':200.,'m_nMinTesselation':1,'m_nMaxTesselation':1,
                 'm_bDisableOperator':False,'m_nOutputBlendMode':'PARTICLE_OUTPUT_BLEND_MODE_ADD',
                 'm_vecTexturesInput':[{'m_hTexture':kv3.Resource('materials/particle/bendibeam.vtex')}]}
                for width,gain in [(1.,12.),(4.,1.2)]]}
    native_bolt = lightning_rope(0,1,24,3.5,18.)
    native_bolt['m_Children'] = []
    for i in range(3):
        name = f'lightning_branch{i}_v3'
        native_bolt['m_Children'].append({'m_ChildRef':kv3.Resource(f'particles/embedded/{name}.vpcf')})
        (particles/f'{name}.vpcf').write_text(HEADER + kv3.dumps(lightning_rope(2+i*2,3+i*2,10,1.8,9.)),encoding='utf-8')
    (particles/'lightning_native_v3.vpcf').write_text(HEADER + kv3.dumps(native_bolt),encoding='utf-8')
    configs = {
        'sakura': (720, 80, (2.0, 4.5), ([-10, -8, -26], [14, 10, -12]), (7.0, 10.0), 35),
        'ash': (1050, 120, (.5, 1.4), ([-6, -5, -12], [8, 6, -4]), (7.0, 10.0), 18),
        'butterflies': (180, 20, (3.5, 6.0), ([-14, -14, -3], [14, 14, 8]), (7.0, 11.0), 12),
        'fireflies': (240, 24, (2.5, 4.0), ([-7, -7, -2], [7, 7, 5]), (8.0, 12.0), 6),
        'autumn_leaves': (540, 60, (3.5, 6.5), ([-12, -9, -24], [16, 12, -10]), (7.0, 10.0), 40),
        'hearts': (600, 60, (2.5, 5.0), ([-9, -9, -16], [9, 9, -7]), (7.0, 10.0), 25),
        'shooting_stars': (18, 2, (2.5, 4.0), ([-380, -90, -100], [-240, 90, -45]), (1.2, 2.5), 0),
    }
    for name in ('capsule', 'tablet', 'syringe'):
        configs[name] = (80, 8, (3.0, 5.5), ([-8, -8, -9], [8, 8, 1]), (7.0, 10.0), 22)
    for name in ('snow', 'rain', 'stars'):
        (particles / f'{name}_controlled.vpcf').write_text(controlled_baseline(name), encoding='utf-8')
    parent = {'_class':'CParticleSystemDefinition', 'm_nBehaviorVersion':12, 'm_nMaxParticles':1, 'm_Children':[{'m_ChildRef':kv3.Resource(f'particles/embedded/{name}_v2.vpcf')} for name in ('capsule', 'tablet', 'syringe')]}
    (particles / 'amphetamine_v2.vpcf').write_text(HEADER + kv3.dumps(parent), encoding='utf-8')
    for name, config in configs.items():
        data = kv3.loads(effect(name, *config))
        if name == 'fireflies':
            # Apply flicker after the lifetime fades so they do not overwrite it.
            data['m_Operators'].insert(4, {'_class':'C_OP_OscillateScalar', 'm_nField':7,
                'm_RateMin':-.5, 'm_RateMax':.5, 'm_FrequencyMin':.4, 'm_FrequencyMax':1.2})
        if name == 'butterflies':
            data['m_Renderers'][0].update({'m_flAnimationRate':20.0,'m_bAnimateInFPS':True,'m_bBlendFramesSeq0':True})
        if name == 'shooting_stars':
            data['m_Initializers'][0]['m_vecMin'] = {'m_vLiteralValue':[-1200,-1200,500]}
            data['m_Initializers'][0]['m_vecMax'] = {'m_vLiteralValue':[1200,1200,1100]}
            data['m_Initializers'].append({'_class':'C_INIT_InitFloat','m_nOutputField':10,'m_InputValue':{'m_flLiteralValue':.45}})
            trail = dict(data['m_Renderers'][0])
            trail.update({'_class':'C_OP_RenderTrails','m_flMinLength':30.0,'m_flMaxLength':180.0})
            data['m_Renderers'].append(trail)
        source = HEADER + kv3.dumps(environment_controls(data, name))
        (particles / f'{name}_v2.vpcf').write_text(source, encoding='utf-8')
    print('Generated world particle artwork, fireflies, autumn leaves and quantity/speed controls.')

if __name__ == '__main__':
    main()
