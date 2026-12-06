#include <pch/pch.hpp>
#include "../game_hud.hpp"
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/features/preview/preview.hpp>
#include <utilities/logging/logging.hpp>
#include <chrono>
#include <cstdio>
#include <string>

namespace features::misc::game_hud {
namespace {
using clock_t_ = std::chrono::steady_clock;

// Gerente injetado no contexto JS da HUD (fica vivo entre RunScripts, igual ao
// SWeaponManager do scoreboard_weapons). apply(cfg) e idempotente: o C++ reenvia
// a cada 2s pra cobrir HUD recriada. Rainbow e alertas de vida/municao rodam
// DENTRO da Panorama via $.Schedule — nada de RunScript por frame. No tick so
// toca painel guardado, apos IsValid( ), sem traversal (o crash do scoreboard
// era traversal durante o teardown da HUD).
//
// Cor = washColor nos .hud-colorize-wash (o mesmo que o cl_hud_color usa);
// glow = text-shadow / img-shadow; esconder = opacity (visibility e do CSS nativo).
// Grupos de cor: 0 vida, 1 colete, 2 municao, 3 dinheiro, 4 resto.
//
// `v` versiona o gerente: reinjetar a DLL com a HUD viva troca o objeto antigo
// (o `gen` aleatorio faz o tick antigo morrer sozinho).
constexpr const char* k_manager_js = R"JS(
var AmphsHudEv,AmphsHudRarWas;if(AmphsHudRarWas===undefined)AmphsHudRarWas=null;
if(typeof AmphsHud==='undefined'||AmphsHud.v!==7){var AmphsHud={v:7,sf:null,sfOn:true,alSrc:null,alLab:null,dn:null,mnP:null,lastHp:-1,flashT:0,gen:Math.floor(Math.random()*1e9),was:false,list:[],cfg:null,hpL:null,amB:null,sbList:null};
AmphsHud.ok=function(p){return !!p&&p.IsValid();};
AmphsHud.top=function(){var r=$.GetContextPanel();while(r&&r.GetParent())r=r.GetParent();return r;};
AmphsHud.st=function(p,k,v){if(!AmphsHud.ok(p))return;try{p.style[k]=v;}catch(e){}};
AmphsHud.all=function(root,cls,k,v){if(!AmphsHud.ok(root))return;var a=root.FindChildrenWithClassTraverse(cls);for(var i=0;i<a.length;++i)AmphsHud.st(a[i],k,v);};
AmphsHud.hx=function(v){var s=Math.round(Math.max(0,Math.min(1,v))*255).toString(16);return s.length<2?'0'+s:s;};
AmphsHud.hsv=function(h,a){h=h-Math.floor(h);var i=Math.floor(h*6),f=h*6-i,q=1-.7*f,t=1-.7*(1-f),r,g,b;
switch(i%6){case 0:r=1;g=t;b=.3;break;case 1:r=q;g=1;b=.3;break;case 2:r=.3;g=1;b=t;break;case 3:r=.3;g=q;b=1;break;case 4:r=t;g=.3;b=1;break;default:r=1;g=.3;b=q;}
var x=AmphsHud.hx;return '#'+x(r)+x(g)+x(b)+a;};
AmphsHud.group=function(p,ha,mo){var q=p;for(var n=0;AmphsHud.ok(q)&&n<40;++n){if(q===mo)return 3;if(q===ha)return 4;
if(q.id==='HealthBar'||q.BHasClass('hud-HA-health'))return 0;if(q.BHasClass('hud-HA-armor'))return 1;if(q.BHasClass('hud-WPN-main'))return 2;q=q.GetParent();}return 4;};
AmphsHud.collect=function(r,ha,mo,all){var A=AmphsHud,L=[],seen=[];
var add=function(p,g){if(!A.ok(p)||seen.indexOf(p)>=0)return;seen.push(p);L.push({p:p,g:g});};
var roots=[ha,mo];for(var k=0;k<roots.length;++k){if(!A.ok(roots[k]))continue;var w=roots[k].FindChildrenWithClassTraverse('hud-colorize-wash');for(var i=0;i<w.length;++i)add(w[i],A.group(w[i],ha,mo));}
if(A.ok(ha))add(ha.FindChildTraverse('HealthBar'),0);
if(all){var w2=r.FindChildrenWithClassTraverse('hud-colorize-wash');for(var j=0;j<w2.length;++j)add(w2[j],4);}
A.hpL=null;A.amB=A.ok(ha)?ha.FindChildTraverse('AmmoClipBar'):null;
A.arL=null;A.clL=null;A.rsL=null;A.wpn=null;
if(A.ok(ha)){var ls=ha.FindChildrenWithClassTraverse('hud-HA-health_or_ammo-label');for(var m=0;m<ls.length;++m){var gm=A.group(ls[m],ha,mo);if(gm===0&&!A.hpL)A.hpL=ls[m];if(gm===2&&!A.clL)A.clL=ls[m];}
var al=ha.FindChildrenWithClassTraverse('hud-HA-armor-label');for(var n=0;n<al.length;++n)if(A.group(al[n],ha,mo)===1){A.arL=al[n];break;}
A.rsL=ha.FindChildTraverse('HudReserveAmmoCounter');var wp=ha.FindChildrenWithClassTraverse('hud-WPN-main');A.wpn=wp.length?wp[0]:null;}
if(A.sf)for(var z=0;z<A.sf.paint.length;++z)add(A.sf.paint[z].p,A.sf.paint[z].g);
return L;};
AmphsHud.team=function(ha){var q=ha;for(var n=0;AmphsHud.ok(q)&&n<12;++n){if(q.BHasClass('HUD--team--ct'))return 1;if(q.BHasClass('HUD--team--terrorist'))return 2;q=q.GetParent();}return 0;};
AmphsHud.sbTeamOf=function(p){for(var n=0;AmphsHud.ok(p)&&n<12;++n){if(p.BHasClass('sb-team--CT'))return 1;if(p.BHasClass('sb-team--TERRORIST'))return 2;p=p.GetParent();}return 0;};
AmphsHud.scoreboard=function(root,on){var A=AmphsHud;if(!A.ok(root))return;var sb=root.id==='Scoreboard'?root:root.FindChildTraverse('Scoreboard');
if(!A.ok(sb)){if(A.sbList&&!on)A.sbList=null;return;}
var mains=sb.FindChildrenWithClassTraverse('sb-main'),main=mains.length?mains[0]:null;
if(!on){if(A.sbList){for(var i=0;i<A.sbList.length;++i)A.st(A.sbList[i],'backgroundColor',null);A.sbList=null;}if(A.ok(main)){A.st(main,'backgroundColor',null);A.st(main,'borderRadius',null);}return;}
if(A.ok(main)){A.st(main,'backgroundColor','#080a0cd2');A.st(main,'borderRadius','0px');}
var rows=sb.FindChildrenWithClassTraverse('sb-row'),cc=0,tc=0,L=[];
for(var i=0;i<rows.length;++i){var rw=rows[i];if(!A.ok(rw)||rw.BHasClass('sb-row--labels'))continue;var tm=A.sbTeamOf(rw);if(tm===0)continue;var odd;
if(tm===1){odd=cc++%2===1;A.st(rw,'backgroundColor',odd?'#4a80c422':'#4a80c410');}else{odd=tc++%2===1;A.st(rw,'backgroundColor',odd?'#d2a04b26':'#d2a04b12');}L.push(rw);}
A.sbList=L;};
AmphsHud.state=function(){var A=AmphsHud,c=A.cfg,s={h:false,a:false,hp:-1,fl:false,team:0},now=Date.now()/1000;
if(A.ok(A.hpL)){var h=parseInt(A.hpL.text,10);if(!isNaN(h))s.hp=h;}
if(s.hp>=0){if(c.df&&A.lastHp>=0&&s.hp<A.lastHp)A.flashT=now+.35;A.lastHp=s.hp;}
s.fl=c.df&&now<A.flashT;
if(c.lh>0&&s.hp>0)s.h=s.hp<=c.lh;
if(c.la>0&&A.ok(A.amB)){var v=A.amB.value;s.a=typeof v==='number'&&v>=0&&v<=c.la;}
if(c.tc)s.team=A.team(A.ha);
return s;};
AmphsHud.grad=function(hp,a){var t=Math.max(0,Math.min(1,hp/100)),x=AmphsHud.hx;return '#'+x(t<.5?1:2-2*t)+x(t<.5?2*t:1)+x(.15)+a;};
AmphsHud.paint=function(){var A=AmphsHud,c=A.cfg,t=Date.now()/1000,s=A.state(),red='#ff2828'+A.hx(.35+.65*Math.abs(Math.sin(t*6))),base=t*.15*c.sp;
var teamCol=s.team===1?'#6fa0ff'+c.al:(s.team===2?'#f0b33c'+c.al:null);
for(var i=0;i<A.list.length;++i){var e=A.list[i],p=e.p;if(!A.ok(p))continue;var col;
if(e.g===0&&s.fl)col='#ffffff'+c.al;
else if((e.g===0&&s.h)||(e.g===2&&s.a))col=red;
else if(e.g===0&&c.hg&&s.hp>=0)col=A.grad(s.hp,c.al);
else if(c.rb)col=A.hsv(base+(c.rw?i*.025:0),c.al);
else if(teamCol)col=teamCol;
else col=c.cols[e.g];
A.st(p,'washColor',col);
var sh=c.gl?('0px 0px '+Math.round(4+10*c.gs)+'px '+(1+3*c.gs).toFixed(1)+' '+(c.gc||col)):null;
if(p.paneltype==='Label')A.st(p,'textShadow',sh);else if(p.paneltype==='Image')A.st(p,'imgShadow',sh);}};
AmphsHud.tick=function(g){var A=AmphsHud,c=A.cfg;if(g!==A.gen||!c||!c.on)return;A.paint();
if(c.st===1)A.sfUpdate();
if(c.rb||c.lh>0||c.la>0||c.df||c.hg||c.tc||c.st===1)$.Schedule(c.rb||c.df?.05:.1,function(){AmphsHud.tick(g);});};
AmphsHud.layout=function(r,ha,mo,c){var A=AmphsHud,on=!!(c&&c.on),cl=on&&c.cl,sw=cl&&c.sw,s=on?c.sc:1,hd=on?c.hd:[],op=on&&c.op<1?c.op.toFixed(2):null;
var L=sw?'right':'left',R=sw?'left':'right',mg=cl?(c.mg+'px'):null;
A.st(ha,'width',cl?'100%':null);A.all(ha,'hud-HA','width',cl?'100%':null);
A.all(ha,'hud-HA-main-container','horizontalAlign',cl?L:null);A.all(ha,'hud-HA-main-container','marginRight',cl?(sw?mg:'0px'):null);A.all(ha,'hud-HA-main-container','marginLeft',cl?(sw?'0px':mg):null);
A.all(ha,'hud-WPN-main','horizontalAlign',cl?R:null);A.all(ha,'hud-WPN-main','marginLeft',cl?(sw?mg:'0px'):null);A.all(ha,'hud-WPN-main','marginRight',cl?(sw?'0px':mg):null);
A.all(ha,'hud-HA__stroke','opacity',cl?'0':null);A.all(ha,'hud-HA-center','opacity',(cl||hd[1])?'0':null);
A.st(ha,'marginBottom',on&&c.oy>0?((16+c.oy)+'px'):null);A.st(ha,'opacity',op);
A.st(mo,'transform',cl?('translate3d(0px,'+(-(90+c.oy))+'px,0px)'):null);A.st(mo,'opacity',hd[4]?'0':op);
var sc=(s!==1)?('scale3d('+s+','+s+',1)'):null,oL=sw?'100% 50%':'0% 50%',oR=sw?'0% 50%':'100% 50%';
A.all(ha,'hud-HA-main-container','transformOrigin',sc?(cl?oL:'100% 50%'):null);A.all(ha,'hud-HA-main-container','transform',sc);
A.all(ha,'hud-WPN-main','transformOrigin',sc?(cl?oR:'0% 50%'):null);A.all(ha,'hud-WPN-main','transform',sc);
var f=function(p,k){A.st(p,'opacity',hd[k]?'0':null);},fc=function(cls,k){A.all(ha,cls,'opacity',hd[k]?'0':null);};
if(A.ok(ha)){f(ha.FindChildTraverse('hud-HA__kills'),0);f(ha.FindChildTraverse('HealthBar'),2);f(ha.FindChildTraverse('ExpectedBombHealthBar'),2);f(ha.FindChildTraverse('AmmoClipBar'),3);
fc('hud-HA-health',9);fc('hud-HA-armor',10);fc('hud-WPN-ammo-reserve',11);}
f(r.FindChildTraverse('HudRadar'),5);f(r.FindChildTraverse('HudDeathNotice'),6);f(r.FindChildTraverse('HudTeamCounter'),7);f(r.FindChildTraverse('HudWeaponSelection'),8);
f(r.FindChildTraverse('HudChat'),12);f(r.FindChildTraverse('HudAlerts'),13);f(r.FindChildTraverse('Status'),14);f(r.FindChildTraverse('HudDamageIndicator'),15);f(r.FindChildTraverse('HudHealthBars'),16);f(r.FindChildTraverse('HudBottomGradient'),17);};
AmphsHud.mk=function(type,parent,id,st){var p=$.CreatePanel(type,parent,id);for(var k in st)AmphsHud.st(p,k,st[k]);p.hittest=false;return p;};
// Estilo scaleform (CS:GO 2018). Desenho nosso: placas = gradiente CSS, icones = os vsvg que o proprio CS2 ja embarca.
AmphsHud.I={hp:'s2r://panorama/images/hud/health_cross.vsvg',ar:'s2r://panorama/images/hud/armor.vsvg',am:'s2r://panorama/images/hud/bullets.vsvg',buy:'s2r://panorama/images/icons/ui/buyzone.vsvg',ct:'s2r://panorama/images/icons/ct_logo.vsvg',t:'s2r://panorama/images/icons/t_logo.vsvg'};
AmphsHud.img=function(parent,src,w,h,st){var p=AmphsHud.mk('Image',parent,'',st||{});try{p.SetImage(src);}catch(e){}try{p.SetScaling('stretch-to-fit-preserve-aspect');}catch(e){}AmphsHud.st(p,'width',w+'px');AmphsHud.st(p,'height',h+'px');return p;};
// dir 0 = cheio na esquerda, 1 = cheio na direita; cheio ate `stop`, some ate a borda.
AmphsHud.fade=function(dir,col,stop){return 'gradient( linear, '+(dir?'100% 0%, 0% 0%':'0% 0%, 100% 0%')+', from( '+col+' ), color-stop( '+stop+', '+col+' ), to( #00000000 ) )';};
AmphsHud.plateBg=function(dir){return AmphsHud.fade(dir,'#000000cc',.45);};
AmphsHud.num=function(size){return {fontFamily:'Stratum2',fontWeight:'bold',fontSize:size+'px',color:'#ffffff',verticalAlign:'center',textAlign:'left'};};
AmphsHud.sfKill=function(ha,mo){var A=AmphsHud,ctx=$.GetContextPanel(),ids=['AmphsSfHealth','AmphsSfAmmo','AmphsSfMoney','AmphsSfAlert'],roots=[ha,mo,ctx];
for(var i=0;i<roots.length;++i){if(!A.ok(roots[i]))continue;for(var j=0;j<ids.length;++j){var p=roots[i].FindChildTraverse(ids[j]);if(A.ok(p))p.DeleteAsync(0);}}A.sf=null;};
AmphsHud.sfBuild=function(ha,mo){var A=AmphsHud,ctx=$.GetContextPanel();if(!A.ok(ha)||!A.ok(ctx))return;
if(A.sf&&A.ok(A.sf.hp)&&A.ok(A.sf.am)&&A.ok(A.sf.mn)&&A.ok(A.sf.al))return;
A.sfKill(ha,mo);var P=[],tag=function(p,g){P.push({p:p,g:g});return p;};
// vida + colete: placa 55px no canto inferior esquerdo
var hp=A.mk('Panel',ha,'AmphsSfHealth',{width:'440px',height:'55px',horizontalAlign:'left',verticalAlign:'bottom',flowChildren:'right',backgroundColor:A.plateBg(0)});
tag(A.img(hp,A.I.hp,22,22,{marginLeft:'18px',verticalAlign:'center'}),0);
var hpT=tag(A.mk('Label',hp,'',A.num(42)),0);A.st(hpT,'width','66px');A.st(hpT,'marginLeft','10px');
var track=A.mk('Panel',hp,'',{width:'80px',height:'6px',marginLeft:'2px',verticalAlign:'center',backgroundColor:'#00000077'});
var fill=tag(A.mk('Panel',track,'',{width:'100%',height:'100%',backgroundColor:'#ffffff'}),0);
var shield=tag(A.img(hp,A.I.ar,22,22,{marginLeft:'20px',verticalAlign:'center'}),1);
var arT=tag(A.mk('Label',hp,'',A.num(42)),1);A.st(arT,'width','90px');A.st(arT,'marginLeft','28px');
// municao: placa espelhada no canto inferior direito
var am=A.mk('Panel',ha,'AmphsSfAmmo',{width:'330px',height:'55px',horizontalAlign:'right',verticalAlign:'bottom',backgroundColor:A.plateBg(1)});
var row=A.mk('Panel',am,'',{horizontalAlign:'right',verticalAlign:'center',flowChildren:'right',marginRight:'90px'});
var clT=tag(A.mk('Label',row,'',A.num(42)),2);
var rsT=tag(A.mk('Label',row,'',A.num(22)),2);A.st(rsT,'verticalAlign','bottom');A.st(rsT,'marginBottom','8px');A.st(rsT,'marginLeft','22px');
var mags=tag(A.img(row,A.I.am,16,20,{verticalAlign:'bottom',marginBottom:'9px',marginLeft:'3px'}),2);
// dinheiro: faixa na lateral esquerda com o carrinho verde (so na buyzone)
var mn=A.mk('Panel',ctx,'AmphsSfMoney',{width:'250px',height:'39px',horizontalAlign:'left',verticalAlign:'top',marginTop:'385px',flowChildren:'right',zIndex:'20',backgroundColor:A.fade(0,'#000000e6',.7)});
var buy=A.img(mn,A.I.buy,28,28,{marginLeft:'9px',verticalAlign:'center',washColor:'#7cc213',opacity:'0'});
var mnT=tag(A.mk('Label',mn,'',A.num(31)),3);A.st(mnT,'fontFamily','Stratum2 Bold Monodigit');A.st(mnT,'marginLeft','26px');
// alerta: barra 700px no topo com o emblema do time
var al=A.mk('Panel',ctx,'AmphsSfAlert',{width:'700px',height:'45px',horizontalAlign:'center',verticalAlign:'top',marginTop:'88px',zIndex:'20',opacity:'0',transitionProperty:'opacity',transitionDuration:'0.3s',
backgroundColor:'gradient( linear, 0% 0%, 100% 0%, from( #000000a8 ), color-stop( 0.85, #00000090 ), to( #00000000 ) )'});
var alI=A.img(al,A.I.t,40,40,{marginLeft:'3px',verticalAlign:'center',opacity:'0'});
var alT=A.mk('Label',al,'',{width:'100%',horizontalAlign:'center',verticalAlign:'center',textAlign:'center',fontFamily:'Stratum2',fontWeight:'bold',fontSize:'32px',color:'#ffffff',textTransform:'uppercase',textShadow:'1px 1px 2px 1.0 #00000088'});
A.sf={hp:hp,am:am,mn:mn,al:al,hpT:hpT,arT:arT,fill:fill,shield:shield,clT:clT,rsT:rsT,mags:mags,mnT:mnT,buy:buy,alI:alI,alT:alT,crit:false,alTm:-1,paint:P};};
AmphsHud.sfLayout=function(ha,mo,c){var A=AmphsHud,on=!!(c&&c.on&&c.st===1),hd=c?c.hd:[];
if(!on){if(!A.sfOn)return;A.sfOn=false;A.all(ha,'hud-HA','opacity',null);
// v6 escondia os filhos do HudMoney: devolve. Opacidade do HudMoney/HudAlerts fica com o layout( ) (rodou antes).
if(A.ok(mo)){var c0=mo.Children();for(var i=0;i<c0.length;++i)A.st(c0[i],'opacity',null);}return;}
A.sfOn=true;A.all(ha,'hud-HA','opacity','0');A.st(mo,'opacity','0');A.st(A.alSrc,'opacity','0');
if(!A.sf)return;
A.st(ha,'width','100%');A.st(ha,'marginBottom','0px');A.st(ha.FindChildTraverse('hud-HA__kills'),'opacity','0');
var sc=c.sc!==1?('scale3d('+c.sc+','+c.sc+',1)'):null,s=A.sf;
A.st(s.hp,'transformOrigin','0% 100%');A.st(s.hp,'transform',sc);A.st(s.hp,'marginBottom',c.oy+'px');A.st(s.hp,'opacity',hd[9]?'0':null);
A.st(s.am,'transformOrigin','100% 100%');A.st(s.am,'transform',sc);A.st(s.am,'marginBottom',c.oy+'px');
A.st(s.mn,'transformOrigin','0% 0%');A.st(s.mn,'transform',sc);
A.st(s.al,'transformOrigin','50% 0%');A.st(s.al,'transform',sc);};
AmphsHud.hasUp=function(p,cls){for(var n=0;AmphsHud.ok(p)&&n<12;++n){if(p.BHasClass(cls))return true;p=p.GetParent();}return false;};
AmphsHud.money=function(){try{var x=typeof GameStateAPI.GetHudPlayerXuid==='function'?GameStateAPI.GetHudPlayerXuid():'';if(!x||x==='0')x=GameStateAPI.GetLocalPlayerXuid();var m=GameStateAPI.GetPlayerMoney(x);return typeof m==='number'?m:-1;}catch(e){return -1;}};
AmphsHud.sfUpdate=function(){var A=AmphsHud,s=A.sf,c=A.cfg;if(!s||!A.ok(s.hp))return;
var tx=function(p){return A.ok(p)?String(p.text):'';};
var hp=tx(A.hpL),ar=tx(A.arL),cl=tx(A.clL),rs=tx(A.rsL);
s.hpT.text=hp;s.arT.text=ar;
var h=parseInt(hp,10);A.st(s.fill,'width',(isNaN(h)?0:Math.max(0,Math.min(100,h)))+'%');
// vida critica: placa puxa pro vermelho (igual ao scaleform)
var crit=!isNaN(h)&&h>0&&h<=25;if(crit!==s.crit){s.crit=crit;A.st(s.hp,'backgroundColor',crit?A.fade(0,'#7a0000d8',.45):A.plateBg(0));}
var a=parseInt(ar,10),hideA=c.hd[10];A.st(s.shield,'opacity',hideA?'0':(a>0?null:'0.35'));A.st(s.arT,'opacity',hideA?'0':null);
var noAmmo=A.hasUp(A.wpn,'HUD--holding-0ammo')||cl===''||cl==='-1',noRes=noAmmo||A.hasUp(A.wpn,'HUD--holding-1ammo');
A.st(s.am,'opacity',(noAmmo||c.hd[11])?'0':null);s.clT.text=cl;s.rsT.text=noRes?'':('/ '+rs);A.st(s.mags,'opacity',noRes?'0':null);
var m=A.money();if(m>=0)s.mnT.text='$'+m;A.st(s.mn,'opacity',(m<0||c.hd[4])?'0':null);
A.st(s.buy,'opacity',A.ok(A.mnP)&&A.mnP.BHasClass('money__in-buy-zone')?'1':'0');
// alerta: espelha texto/estado do CSGOHudAlerts nativo (que fica invisivel)
var box=A.ok(A.alLab)?A.alLab.GetParent():null,at=A.ok(A.alLab)?String(A.alLab.text||''):'',vis=A.ok(box)&&!box.BHasClass('AlertHidden')&&at!==''&&!c.hd[13];
if(vis&&s.alT.text!==at)s.alT.text=at;A.st(s.al,'opacity',vis?'1':'0');
var tm=A.team(A.ha);if(tm!==s.alTm){s.alTm=tm;try{s.alI.SetImage(tm===1?A.I.ct:A.I.t);}catch(e){}A.st(s.alI,'opacity',tm?'0.85':'0');}};
// killfeed: fundo escuro sem blur, nomes nas cores do CS:GO. Notices sao reaproveitadas, entao reestiliza todas a cada morte.
AmphsHud.sfFeed=function(on){var A=AmphsHud;if(!A.ok(A.dn))return;var ch=A.dn.Children();
for(var i=0;i<ch.length;++i){var n=ch[i];if(!A.ok(n))continue;var k=n.BHasClass('DeathNotice_Killer'),v=n.BHasClass('DeathNotice_Victim');
var bg=n.FindChildrenWithClassTraverse('DeathNoticeBG');for(var j=0;j<bg.length;++j)A.st(bg[j],'backgroundColor',on&&!v?(k?'#000000c8':'#00000080'):null);
A.all(n,'DeathNoticeBGGradient','opacity',on?'0':null);
var nm=['Attacker','Assister','Victim'];for(var q=0;q<nm.length;++q){var l=n.FindChildTraverse(nm[q]);if(!A.ok(l))continue;
A.st(l,'color',on?(l.BHasClass('DeathNoticeCTColor')?'#b5d4ee':(l.BHasClass('DeathNoticeTColor')?'#ead18a':null)):null);}}};
// placar do topo: caixa preta solida no tempo/placar, sem barra de vida nos avatares
AmphsHud.sfTeam=function(r,on){var A=AmphsHud,tc=r.FindChildTraverse('HudTeamCounter');if(!A.ok(tc))return;
var v=function(id,k,val){A.st(tc.FindChildTraverse(id),k,on?val:null);};
v('ScoreAndTimeAndBombBG','opacity','0');v('ScoreAndTime','backgroundColor','#000000d4');
v('TimerText','fontSize','23px');v('ScoreCT','fontSize','22px');v('ScoreT','fontSize','22px');v('ScoreCT','color','#6f9ec4');v('ScoreT','color','#b99636');
A.all(tc,'healthbar-container','opacity',on?'0':null);};
// nome da arma pela raridade (cl_weapon_selection_rarity_color, nativo); devolve o valor do usuario ao desligar
AmphsHud.sfRarity=function(on){try{if(on&&AmphsHudRarWas===null){AmphsHudRarWas=GameInterfaceAPI.GetSettingString('cl_weapon_selection_rarity_color')||'0';GameInterfaceAPI.ConsoleCommand('cl_weapon_selection_rarity_color 1');}
else if(!on&&AmphsHudRarWas!==null){GameInterfaceAPI.ConsoleCommand('cl_weapon_selection_rarity_color '+AmphsHudRarWas);AmphsHudRarWas=null;}}catch(e){}};
AmphsHud.apply=function(c){var A=AmphsHud,r=A.top();if(!r)return;
var ha=r.FindChildTraverse('jsHudHealthArmorAmmoMore'),mo=r.FindChildTraverse('HudMoney');
A.gen++;A.ha=ha;
A.scoreboard(r,!!(c&&c.sb));
var sfon=!!(c.on&&c.st===1);
A.alSrc=r.FindChildTraverse('HudAlerts');A.alLab=A.ok(A.alSrc)?A.alSrc.FindChildTraverse('AlertText'):null;
var dnr=r.FindChildTraverse('HudDeathNotice');A.dn=A.ok(dnr)?dnr.FindChildTraverse('VisibleNotices'):null;
A.mnP=null;if(A.ok(mo)){if(mo.BHasClass('money'))A.mnP=mo;else{var mp=mo.FindChildrenWithClassTraverse('money');A.mnP=mp.length?mp[0]:null;}}
if(sfon)A.sfBuild(ha,mo);else if(A.sf||A.ok(A.ok(ha)?ha.FindChildTraverse('AmphsSfHealth'):null)||A.ok($.GetContextPanel().FindChildTraverse('AmphsSfMoney')))A.sfKill(ha,mo);
if(sfon||A.sfOn){A.sfTeam(r,sfon);A.sfFeed(sfon);}A.sfRarity(sfon);
var old=A.list;A.cfg=c;A.list=A.collect(r,ha,mo,c.on&&c.ca);
if(c.log)$.Msg('[amphs] game hud: health/ammo='+A.ok(ha)+' money='+A.ok(mo)+' alerts='+A.ok(A.alLab)+' feed='+A.ok(A.dn)+' painted='+A.list.length+' on='+c.on+' st='+c.st);
// "colorize whole hud" desligado: devolve a cor nativa pro que saiu da lista.
for(var i=0;i<old.length;++i){var p=old[i].p,keep=false;for(var j=0;j<A.list.length&&!keep;++j)keep=A.list[j].p===p;
if(!keep){A.st(p,'washColor',null);A.st(p,'textShadow',null);A.st(p,'imgShadow',null);}}
if(!c.on){if(A.was){for(var k=0;k<A.list.length;++k){var q=A.list[k].p;A.st(q,'washColor',null);A.st(q,'textShadow',null);A.st(q,'imgShadow',null);}A.layout(r,ha,mo,null);A.sfLayout(ha,mo,null);}A.was=false;return;}
A.was=true;var lc=c;if(c.st===1){lc={};for(var key in c)lc[key]=c[key];lc.cl=false;lc.sc=1;lc.oy=0;}
A.layout(r,ha,mo,lc);A.sfLayout(ha,mo,c);A.tick(A.gen);};
if(AmphsHudEv){try{$.UnregisterForUnhandledEvent('Player_Death',AmphsHudEv);}catch(e){}}
AmphsHudEv=$.RegisterForUnhandledEvent('Player_Death',function(){var f=function(){if(typeof AmphsHud!=='undefined'&&AmphsHud.cfg&&AmphsHud.cfg.on&&AmphsHud.cfg.st===1)AmphsHud.sfFeed(true);};$.Schedule(.05,f);$.Schedule(.4,f);});}
)JS";

clock_t_::time_point g_block_until{};
clock_t_::time_point g_last_send{};
std::string g_last_cfg{};
bool g_active{};

void append_color(std::string& out, xdraw::color c) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "'#%02x%02x%02x%02x'", c.r, c.g, c.b, c.a);
    out += buf;
}

std::string build_cfg(bool on, bool sb) {
    const auto& cfg = settings::g_misc.m_hud.m_game_hud;
    const auto b = [](bool v) { return v ? "true" : "false"; };
    const auto main = cfg.color.value;
    const bool sep = cfg.separate_colors.value;

    char head[400];
    std::snprintf(head, sizeof head,
        "{on:%s,sb:%s,st:%d,cl:%s,rb:%s,rw:%s,gl:%s,ca:%s,tc:%s,hg:%s,df:%s,sw:%s,al:'%02x',sp:%.2f,gs:%.2f,sc:%.2f,op:%.2f,oy:%.0f,mg:%.0f,lh:%d,la:%.2f,",
        b(on), b(sb), std::clamp(cfg.hud_style.value, 0, 1), b(cfg.classic_layout.value), b(cfg.rainbow.value), b(cfg.rainbow_wave.value), b(cfg.glow.value),
        b(cfg.colorize_all.value), b(cfg.team_color.value), b(cfg.health_gradient.value),
        b(cfg.damage_flash.value), b(cfg.swap_sides.value), main.a,
        std::clamp(cfg.rainbow_speed.value, .2f, 4.f), std::clamp(cfg.glow_strength.value, .1f, 1.f),
        std::clamp(cfg.scale.value, .6f, 2.f), std::clamp(cfg.opacity.value, .1f, 1.f),
        std::clamp(cfg.offset_y.value, 0.f, 600.f), std::clamp(cfg.side_margin.value, 0.f, 400.f),
        cfg.low_health.value ? std::clamp(cfg.low_health_threshold.value, 1, 100) : 0,
        cfg.low_ammo.value ? std::clamp(cfg.low_ammo_threshold.value, 1, 100) / 100.f : 0.f);

    std::string s = head;
    s += "cols:[";
    const xdraw::color cols[]{
        sep ? cfg.health_color.value : main, sep ? cfg.armor_color.value : main,
        sep ? cfg.ammo_color.value : main, sep ? cfg.money_color.value : main, main};
    for (std::size_t i = 0; i < std::size(cols); ++i) {
        if (i) s += ',';
        append_color(s, cols[i]);
    }
    s += "],gc:";
    if (cfg.glow.value && cfg.custom_glow_color.value) append_color(s, cfg.glow_color.value);
    else s += "''";
    s += ",hd:[";
    for (std::size_t i = 0; i < 18; ++i) {
        if (i) s += ',';
        s += b(i < 9 ? cfg.hide[i] : cfg.hide_extra[i - 9]);
    }
    s += ']';
    return s;
}
} // namespace

void on_level_change() {
    // HUD Panorama sendo derrubada/recriada: RunScript agora itera painel freed
    // (mesmo crash do scoreboard_weapons). Espera e reaplica depois.
    g_block_until = clock_t_::now() + std::chrono::milliseconds{2500};
    g_last_cfg.clear();
}

void on_main_thread() {
    const auto& cfg = settings::g_misc.m_hud.m_game_hud;
    const auto now = clock_t_::now();
    if (now < g_block_until) return;

    // Vale tambem morto/espectando (a HUD mostra o player assistido).
    const bool valid = systems::g_local.get().is_valid();
    const bool on = cfg.enabled.value && valid;
    const bool sb = cfg.csgo_scoreboard.value && valid;
    const bool any = on || sb;
    const std::string key = build_cfg(on, sb);

    const bool changed = key != g_last_cfg;
    // Nada ligado e nada mudou: nao fala com o V8.
    if (!changed && !any) return;
    // Desligado sem nunca ter aplicado nada: nada pra restaurar.
    if (!any && !g_active) { g_last_cfg = key; return; }
    // Reenvio periodico cobre HUD recriada (reconnect/hud reload) sem evento.
    if (!changed && now - g_last_send < std::chrono::seconds{2}) return;

    std::string script = k_manager_js;
    script += "AmphsHud.apply(";
    script += key;
    script += changed ? ",log:true});" : ",log:false});";

    g_last_send = now;
    const bool sent = features::preview::run_hud_panorama_script(script.c_str());
    if (changed)
        logging::console::print(xs("[game hud] apply on={} sent={}\n"), on, sent);
    if (sent) {
        g_last_cfg = key;
        g_active = any;
    }
}
} // namespace features::misc::game_hud
