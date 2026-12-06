const fs=require('fs'),vm=require('vm'),assert=require('assert');
const source=fs.readFileSync(require('path').join(__dirname,'../project/core/features/misc/impl/scoreboard_weapons.cpp'),'utf8');
const script=source.match(/R"PANORAMA\(([\s\S]*?)\)PANORAMA"/)[1];
class Panel {
 constructor(type,id,parent){this.id=id;this.type=type;this.parent=parent;this.children=[];this.style={};this.classes=new Set();if(parent)parent.children.push(this);}
 IsValid(){return true;} GetParent(){return this.parent;} Children(){return [...this.children];}
 AddClass(c){this.classes.add(c);} SetImage(s){this.image=s;}
 FindChildTraverse(id){if(this.id===id)return this;for(const p of this.children){const f=p.FindChildTraverse(id);if(f)return f;}return null;}
 FindChildrenWithClassTraverse(c){return this.children.flatMap(p=>[...(p.classes.has(c)?[p]:[]),...p.FindChildrenWithClassTraverse(c)]);}
 MoveChildBefore(child,before){this.children=this.children.filter(p=>p!==child);this.children.splice(this.children.indexOf(before),0,child);}
}
let root=new Panel('Panel','HUD'),sb=new Panel('Panel','Scoreboard',root);
function row(id){const p=new Panel('Panel','player-'+id,sb);new Panel('Panel','id-sb-name__nameicons',p);const ping=new Panel('Panel','ping',p);ping.AddClass('sb-row__cell--ping');return p;}
let a=row('76561198000000001'),b=row('76561198000000002');
const context={$:{GetContextPanel:()=>root,CreatePanel:(type,parent,id)=>new Panel(type,id,parent)}};
vm.createContext(context);vm.runInContext(script,context);
const peers=[{xuid:'76561198000000001',account_id:'39734273'},{xuid:'76561198000000002',account_id:'39734274'}];
context.SWeaponManager.badges(peers);
const icon=a.FindChildTraverse('amphs-badge-'+peers[0].xuid);
assert(icon && icon.image.endsWith('/amphs/badge-v2.png'));
assert(a.children.indexOf(icon)<a.children.indexOf(a.FindChildTraverse('ping')));
context.SWeaponManager.badges(peers);assert.strictEqual(a.FindChildTraverse(icon.id),icon,'Panel identity must remain stable');
context.SWeaponManager.badges(peers.slice(0,1));assert.strictEqual(b.FindChildTraverse('amphs-badge-'+peers[1].xuid).style.visibility,'collapse');
context.SWeaponManager.clear();assert.strictEqual(icon.style.visibility,'visible','Weapons toggle must not hide badges');
context.SWeaponManager.clearBadges();assert.strictEqual(icon.style.visibility,'collapse');
sb.children=[];a=row(peers[0].xuid);context.SWeaponManager.badges(peers);
assert(a.FindChildTraverse(icon.id),'Rebuilt scoreboard rows must receive a new icon');
sb.children=[];context.SWeaponManager.badges(peers); // Missing rows are normal during rebuild.
console.log('Scoreboard badge lifecycle: passed');
