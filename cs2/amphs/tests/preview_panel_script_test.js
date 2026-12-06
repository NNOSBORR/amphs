const fs = require('fs');
const vm = require('vm');
const assert = require('assert/strict');
for (const [index, comparison, custom, weapon, loadout, bindFailure, nativeId=123n] of [
    [0,true,false,false,false], [1,false,false,false,false],
    [2,false,true,false,false], [3,false,true,false,true],
    [4,false,false,true,false], [5,false,true,true,false],
    [6,false,false,false,true],
    [5,false,true,true,false,'item'], [5,false,true,true,false,'active'],
    [5,false,true,true,false,'false'], [7,false,true,true,false,null,0x7fff7fff7fff7fffn]]) {
    const panels = [], scheduled = [], probes = [], cameras = [], equipped = [], characters = [], modelProbes = [], boundItems = [];
    const events = [];
    const root = {FindChildTraverse: () => null};
    const context = {
        InventoryAPI: {
            PreviewStickerInModelPanel: (...args) => { events.push('probe'); modelProbes.push(args); },
            GetItemDefinitionName: () => 'weapon_ak47',
            GetLoadoutCategory: () => 'rifle'
        },
        LoadoutAPI: {GetItemID: (team, slot) => `${team}:${slot}`},
        $: {
            GetContextPanel: () => root,
            Schedule: (time, callback) => scheduled.push(callback),
            CreatePanel: (type, parent, id, options) => {
                const data = {};
                const panel = {
                    type, parent, id, options, Data: () => data, IsValid: () => true,
                    SetRenderInterval() {}, SetAttributeString() {}, SetHideStaticGeometry() {},
                    SetHideParticles() {}, SetTransparentBackground() {}, SetReadyForDisplay() {},
                    EquipPlayerWithItem: item => equipped.push(item),
                    SetPlayerCharacterItemID: item => characters.push(item),
                    SetRotation() {}, FireEntityInput() {},
                    SetActiveItem() { if (bindFailure==='active') throw new Error('Fixture native selection failure'); },
                    SetItemItemId: item => {
                        if (bindFailure==='item') throw new Error('Fixture native binding failure');
                        if (bindFailure==='false') return false;
                        events.push('bound'); boundItems.push(item);
                    },
                    SetCSMSplitPlane0DistanceOverride() {}, SetBarnlightShadowScaleOverride() {},
                    TransitionToCamera: (camera,duration) => cameras.push({id,camera,duration}),
                    GetBonePositionInPanelSpace: name => probes.push({id, name})
                };
                panels.push(panel);
                return panel;
            }
        }
    };
    vm.runInNewContext(fs.readFileSync(`preview_panel_${index}.js`,'utf8'),context);
    assert.equal(modelProbes.length,custom && !bindFailure ? 1 : 0,'Capture requires a successfully bound custom weapon or custom agent');
    if (custom && !bindFailure) {
        assert.equal(modelProbes[0][0],weapon ? `amphs_weapon:7:${nativeId}` : 'amphs_model:7');
        assert.equal(modelProbes[0][1],-424243);
        assert.equal(modelProbes[0][2].type,weapon ? 'MapItemPreviewPanel' : 'MapPlayerPreviewPanel');
    }
    if (weapon) {
        const weapons=panels.filter(p => p.type === 'MapItemPreviewPanel');
        assert.equal(weapons.length,1);
        assert.equal(boundItems.length,bindFailure ? 0 : 1,'Native item must bind once, avoiding composite restarts');
        if (!bindFailure) assert.equal(boundItems[0],nativeId,'64-bit temporary ID must remain exact BigInt');
        if (custom && !bindFailure) assert.deepEqual(events,['bound','probe'],'Own preview capture must happen after successful item binding');
        assert.equal(equipped.length,0);
        assert.equal(characters.length,0);
        assert.equal(weapons[0].options['composition-layer-texture-name'],'test_texture');
        continue;
    }
    const players = panels.filter(p => p.type === 'MapPlayerPreviewPanel');
    assert.equal(players.length, comparison ? 2 : 1);
    assert.equal(panels.filter(p => p.type === 'Panel').length,1,'Pair must share teardown container');
    assert.equal(players[0].options['composition-layer-texture-name'],'test_texture');
    assert.equal(players[0].options.playermodel,custom ? "characters/o'brien.vmdl" : 'characters/test.vmdl');
    assert.equal(characters.length,custom ? 0 : players.length,'Custom path must not be overwritten by official agent ID');
    assert.equal(equipped.length,custom ? 0 : loadout ? 2 : players.length,'Inspect must not equip a base official model');
    if (loadout && !custom) assert.deepEqual(equipped,['ct:secondary0','ct:clothing_hands']);
    if (comparison) {
        assert.equal(players[1].options['composition-layer-texture-name'],'test_texture_occluded');
        assert.equal(players[0].parent,players[1].parent);
        for (const key of ['map','camera','playermodel','playername','style','pin-fov','animgraphcharactermode'])
            assert.equal(players[0].options[key], players[1].options[key], `Unaligned ${key}`);
    }
    const firstProbes = scheduled.splice(0);
    for (const callback of firstProbes) callback();
    assert.equal(probes[0].name,comparison ? 'amphs_compare_7_1' : 'amphs_probe_bone');
    if (comparison) assert.equal(probes[1].name,'amphs_compare_7_0');
    assert.equal(cameras.length,comparison ? 2 : 0);
    for (const camera of cameras) {
        assert.equal(camera.camera,players[0].options.camera);
        assert.equal(camera.duration,0,'Comparison cameras must not independently blend');
    }
}
console.log('PASS: production panel JS, post-bind custom weapon capture, failed-bind suppression, agent preservation, official loadout and comparison');
