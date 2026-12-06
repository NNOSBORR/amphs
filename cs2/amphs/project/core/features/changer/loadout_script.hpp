#pragma once

namespace features::changer::loadout {
// Read-only APIs verified in the installed game's loadout_grid.ts/iteminfo.ts.
// The existing native preview callback transports the snapshot synchronously;
// its reserved slot is intercepted before the engine can treat it as an item ID.
inline constexpr auto script = R"JS((function(){
    if(typeof LoadoutAPI==='undefined' || typeof InventoryAPI==='undefined' ||
       typeof InventoryAPI.PreviewStickerInModelPanel!=='function') return;
    const slots=['secondary0','secondary1','secondary2','secondary3','secondary4',
        'smg0','smg1','smg2','smg3','smg4','rifle0','rifle1','rifle2','rifle3','rifle4',
        'customplayer','clothing_hands','melee','equipment2','c4','musickit','flair0','spray0'];
    function attribute(id,name,fallback){
        const raw=InventoryAPI.GetItemAttributeValue(id,name);
        if(raw===null || raw===undefined || raw==='') return fallback;
        const value=Number(raw);
        return Number.isFinite(value) ? value : fallback;
    }
    try {
        const result=['ct','t'].map(function(team){
            return slots.map(function(slot){
                const side=['musickit','flair0','spray0'].includes(slot)?'noteam':team;
                const id=(slot==='c4' && team==='ct')?'0':String(LoadoutAPI.GetItemID(side,slot)||'0');
                if(id==='0') return {id:'0',def:0};
                const item={id:id,def:Number(InventoryAPI.GetItemDefinitionIndex(id)),
                    paint:Math.round(attribute(id,'set item texture prefab',0)),
                    seed:Math.round(attribute(id,'set item texture seed',0)),
                    wear:attribute(id,'set item texture wear',0.01),
                    stattrak:attribute(id,'kill eater',-1)>=0};
                try { if(typeof InventoryAPI.GetItemInventoryImage==='function')
                    item.image=String(InventoryAPI.GetItemInventoryImage(id)||''); } catch(e) {}
                if(typeof InventoryAPI.GetItemStickerCount==='function' && InventoryAPI.GetItemStickerCount(id)>0){
                    item.st=[];
                    for(let i=0;i<5;++i){
                        const prefix='sticker slot '+i+' ';
                        const kit=Math.round(attribute(id,prefix+'id',0));
                        if(kit>0) item.st.push({sl:i,k:kit,w:attribute(id,prefix+'wear',0),
                            sc:attribute(id,prefix+'scale',1),r:attribute(id,prefix+'rotation',0),
                            x:attribute(id,prefix+'offset x',0),y:attribute(id,prefix+'offset y',0)});
                    }
                }
                const charm=Math.round(attribute(id,'keychain slot 0 id',0));
                if(charm>0) item.kc={id:charm,sd:Math.round(attribute(id,'keychain slot 0 seed',0)),
                    x:attribute(id,'keychain slot 0 offset x',0),y:attribute(id,'keychain slot 0 offset y',0),
                    z:attribute(id,'keychain slot 0 offset z',0)};
                return item;
            });
        });
        const root=$.GetContextPanel();
        const bridge=root.FindChildTraverse('amphs_loadout_bridge') ||
            $.CreatePanel('MapItemPreviewPanel',root,'amphs_loadout_bridge',{visible:false});
        if(bridge) InventoryAPI.PreviewStickerInModelPanel('amphs_loadout:'+JSON.stringify(result),-424242,bridge);
    } catch(e) {}
})();)JS";

// Selo "New" do inventario: itemtile.ts mostra o rotulo quando a session
// property 'recent' do item vale '1' (popup_acknowledge_item.ts grava assim ao
// reconhecer item novo). reveal = abre a tela de item recebido daquele id
// (ShowAcknowledgePopup com ackitemid), so no menu principal. O tipo NAO pode ser
// vazio: mainmenu.ts so monta ackitemid com `itemid && type`, e 'acknowledge' e o
// que vira o titulo "#popup_title_acknowledge" ("Novo item").
// crafted = resultado do contrato de troca local: esvazia os ingredientes (os
// itens ja sairam do SOC) e atualiza o painel do crafting.ts antes do card.
inline std::string mark_new_script(const std::vector<std::uint64_t>& ids, bool reveal, bool crafted = false) {
    std::string list;
    for (const auto id : ids) {
        if (!list.empty()) list += ',';
        list += "'" + std::to_string(id) + "'";
    }
    std::string script = "(function(){if(typeof InventoryAPI==='undefined')return;const ids=[" + list + "];";
    if (crafted)
        script += "try{InventoryAPI.ClearCraftIngredients();$.DispatchEvent('UpdateTradeUpPanel');}catch(e){}";
    script += "for(const id of ids){try{InventoryAPI.SetItemSessionPropertyValue(id,'recent','1');}catch(e){}}"
        "try{$.DispatchEvent('RefreshActiveInventoryList');}catch(e){}";
    if (reveal && !ids.empty())
        script += "try{$.DispatchEvent('ShowAcknowledgePopup','acknowledge',ids[ids.length-1]);"
            "$.DispatchEvent('CSGOPlaySoundEffect','UIPanorama.inventory_new_item','MOUSE');}catch(e){}";
    return script + "})();";
}
}
