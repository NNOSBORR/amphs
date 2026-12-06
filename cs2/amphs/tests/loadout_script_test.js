const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const header = fs.readFileSync(path.join(__dirname,'../project/core/features/changer/loadout_script.hpp'),'utf8');
const script = header.split('R"JS(')[1].split(')JS"')[0];
let payload, fail = false;
const calls = [];
const context = {
    $: {GetContextPanel: () => ({FindChildTraverse: () => null}),
        CreatePanel: (type,root,id,options) => {assert.equal(type,'MapItemPreviewPanel'); assert.equal(options.visible,false); return {}; }},
    LoadoutAPI: {GetItemID(team, slot) {
        calls.push([team, slot]);
        if (fail) throw Error('inventory unavailable');
        return team === 'ct' ? '18000000000000000001' : '18000000000000000002';
    }},
    InventoryAPI: {
        GetItemDefinitionIndex: id => id.endsWith('1') ? 61 : 4,
        GetItemAttributeValue: (id, key) => key === 'set item texture prefab' ? '42' : '',
        PreviewStickerInModelPanel(message, slot) {
            assert.equal(slot, -424242);
            assert.ok(message.startsWith('amphs_loadout:'));
            payload = JSON.parse(message.slice(14));
        }
    }
};
vm.runInNewContext(script, context);
assert.equal(payload.length, 2);
assert.equal(payload[0].length, 23);
assert.equal(payload[0][0].id, '18000000000000000001');
assert.equal(payload[0][0].paint, 42);
assert.equal(payload[0][0].stattrak, false);
assert.equal(payload[0][0].wear, .01);
assert.equal(payload[0][19].id, '0'); // CT has no C4.
assert.ok(calls.some(([team,slot]) => team === 'noteam' && slot === 'musickit'));
assert.deepEqual(calls.filter(([team]) => team === 'ct').slice(0, 5).map(([,slot]) => slot),
    ['secondary0','secondary1','secondary2','secondary3','secondary4']);
payload = undefined;
fail = true;
vm.runInNewContext(script, context);
assert.equal(payload, undefined); // Failed reads must not erase a valid snapshot.
vm.runInNewContext(script, {$:context.$});
console.log('PASS: production Panorama script, team/slot order, exact IDs, global rail and unavailable API');
