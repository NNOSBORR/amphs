const fs=require('node:fs');
const vm=require('node:vm');
const assert=require('node:assert/strict');
const source=fs.readFileSync(process.argv[2],'utf8');
const id='76561197960278073';
function run(targets,identities,fail=false){
  const commands=[],messages=[];
  const panel={};
  const context={
    $:{GetContextPanel:()=>({FindChildTraverse:()=>panel}),CreatePanel:()=>panel},
    GameStateAPI:{GetKickTargets:()=>{if(fail)throw Error('unavailable');return targets;},GetPlayerXuidStringFromPlayerSlot:slot=>identities[slot]},
    GameInterfaceAPI:{ConsoleCommand:command=>commands.push(command)},
    InventoryAPI:{PreviewStickerInModelPanel:(message,slot,target)=>{assert.equal(slot,-424242);assert.equal(target,panel);messages.push(message);}}
  };
  vm.runInNewContext(source,context,{timeout:1000});return {commands,messages};
}
assert.deepEqual(run({Other:3,Selected:7},{3:'76561197960278074',7:id}),{commands:['callvote Kick 7'],messages:[`amphs_vote:${id}:sent`]});
assert.deepEqual(run({SameName:7},{7:'76561197960278074'}),{commands:[],messages:[`amphs_vote:${id}:ineligible`]});
assert.deepEqual(run({},{}),{commands:[],messages:[`amphs_vote:${id}:ineligible`]});
assert.deepEqual(run({Bad:'7;quit',TooLarge:1000},{'7;quit':id,1000:id}),{commands:[],messages:[`amphs_vote:${id}:ineligible`]});
assert.deepEqual(run({}, {},true),{commands:[],messages:[`amphs_vote:${id}:unavailable`]});
console.log('PASS: production vote script, native eligible targets, exact Steam identity, slot reuse, malformed slots and unavailable API');
