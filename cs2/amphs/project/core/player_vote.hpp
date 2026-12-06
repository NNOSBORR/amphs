#pragma once
#include <core/player_list.hpp>
#include <mutex>
#include <chrono>
#include <algorithm>
#include <charconv>
#include <utility>

namespace player_vote {
inline std::mutex mutex;
inline std::uint64_t pending{},target{};
inline std::chrono::steady_clock::time_point expires{},last_request{};
inline std::string result;
enum class name_phase { idle, editing, queued, changing, ready, voting, holding, restoring };
struct temporary_name {
    name_phase phase{name_phase::idle};
    std::string desired, original;
    std::chrono::steady_clock::time_point deadline{}, retry{}, apply_after{};
    bool vote_requested{};
};
inline temporary_name name_change;
inline bool has_temporary_name(){std::scoped_lock lock(mutex);return name_change.phase!=name_phase::idle;}
// Match controller names are at most 127 bytes. The value is passed to the
// existing setinfo hook as data, never interpolated into console/JavaScript.
inline bool valid_name(std::string_view name) {
    if(name.empty() || name.size()>127 || name.find_first_not_of(' ')==std::string_view::npos)return false;
    for(std::size_t i=0;i<name.size();) {
        const auto lead=static_cast<unsigned char>(name[i++]);
        if(lead<0x20 || lead==0x7f)return false;
        if(lead<0x80)continue;
        unsigned count{},point{},minimum{};
        if(lead>=0xc2 && lead<=0xdf){count=1;point=lead&31;minimum=0x80;}
        else if(lead>=0xe0 && lead<=0xef){count=2;point=lead&15;minimum=0x800;}
        else if(lead>=0xf0 && lead<=0xf4){count=3;point=lead&7;minimum=0x10000;}
        else return false;
        if(i+count>name.size())return false;
        while(count--){const auto next=static_cast<unsigned char>(name[i++]);if((next&0xc0)!=0x80)return false;point=(point<<6)|(next&63);}
        if(point<minimum || point>0x10ffff || (point>=0xd800 && point<=0xdfff) || (point>=0x80 && point<=0x9f))return false;
    }
    return true;
}
inline void restore_name() {
    pending=0;name_change.vote_requested=false;
    if(name_change.original.empty())name_change={};
    else if(name_change.phase!=name_phase::restoring) {
        name_change.phase=name_phase::restoring;name_change.deadline={};name_change.retry={};
    }
}
inline void clear(){std::scoped_lock lock(mutex);restore_name();target=0;result.clear();expires={};last_request={};}
inline bool present(std::uint64_t id) {
    if(!player_list::valid_id(id))return false;
    const auto roster=player_list::snapshot();
    return std::any_of(roster.begin(),roster.end(),[&](const auto& p){return p.id==id;});
}
// Selecting/typing stages the local name only. It must never submit a vote.
inline bool stage_name(std::uint64_t id,std::string name,std::chrono::milliseconds delay={}) {
    if(!valid_name(name) || !present(id))return false;
    std::scoped_lock lock(mutex);
    auto& state=name_change;
    if(state.vote_requested)return false;
    // A new selection supersedes an unfinished restore, preserving its original.
    if(state.phase!=name_phase::idle && state.phase!=name_phase::restoring && target!=id)return false;
    if(state.phase!=name_phase::idle && state.phase!=name_phase::restoring && state.desired==name)return true;
    const auto now=std::chrono::steady_clock::now();
    target=id;pending=0;expires={};
    state.desired=std::move(name);state.phase=name_phase::queued;
    state.apply_after=delay.count()?now+delay:std::chrono::steady_clock::time_point{};state.deadline=now+delay+std::chrono::seconds(5);
    // Preserve the first original across all subsequent edits in this session.
    result="Applying your temporary name...";
    return true;
}
inline void pause_preview() {
    std::scoped_lock lock(mutex);
    if(name_change.phase!=name_phase::idle && name_change.phase!=name_phase::restoring && !name_change.vote_requested) {
        name_change.phase=name_phase::editing;name_change.desired.clear();
        result="Type or choose a valid temporary name.";
    }
}
inline void cancel_preview() {
    std::scoped_lock lock(mutex);
    if(name_change.phase!=name_phase::idle && name_change.phase!=name_phase::restoring && !name_change.vote_requested) {
        restore_name();result="Temporary name cancelled; restoring previous name.";
    }
}
// Explicit manual edits take ownership; no old vote/restore may overwrite them.
inline std::string release_to_manual() {
    std::scoped_lock lock(mutex);
    auto original=std::move(name_change.original);
    name_change={};pending=0;expires={};
    result="Temporary operation stopped; manual name changer is active.";
    return original;
}
inline bool restore_previous() {
    std::scoped_lock lock(mutex);
    if(name_change.original.empty())return false;
    restore_name();expires={};result="Restoring your previous name...";return true;
}
inline std::string diagnostic() {
    std::scoped_lock lock(mutex);
    return "phase="+std::to_string(static_cast<int>(name_change.phase))+" vote="+
        std::to_string(name_change.vote_requested)+" status="+result;
}
inline bool request(std::uint64_t id) {
    if(!present(id))return false;
    std::scoped_lock lock(mutex);const auto now=std::chrono::steady_clock::now();
    if(name_change.phase!=name_phase::idle || now-last_request<std::chrono::seconds(3))return false;
    target=pending=id;last_request=now;expires=now+std::chrono::seconds(3);result="Checking vote eligibility...";
    return true;
}
inline bool request_custom(std::uint64_t id,std::string name) {
    if(!valid_name(name) || !present(id))return false;
    std::scoped_lock lock(mutex);const auto now=std::chrono::steady_clock::now();
    auto& state=name_change;
    if(state.vote_requested || state.phase==name_phase::restoring || now-last_request<std::chrono::seconds(3))return false;
    if(state.phase!=name_phase::idle && (target!=id || state.desired!=name))return false;
    if(state.phase==name_phase::idle)state={name_phase::queued,std::move(name),{},now+std::chrono::seconds(5),{},{}};
    target=id;last_request=now;state.vote_requested=true;pending=0;expires={};
    result="Waiting for your temporary name...";
    return true;
}
struct name_action {bool hold{};std::string submit;};
// Called only by the game-thread name changer. No engine calls under our mutex.
// Observing the replicated controller name gates the vote; timeout never votes.
inline name_action update_name(std::string_view current,std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now(),bool controller_available=true) {
    const auto roster=player_list::snapshot();
    std::scoped_lock lock(mutex);
    auto& state=name_change;
    if(state.phase==name_phase::idle)return {};
    if(state.phase==name_phase::editing || state.phase==name_phase::queued || state.phase==name_phase::changing || state.phase==name_phase::ready || state.phase==name_phase::voting) {
        if(std::none_of(roster.begin(),roster.end(),[](const auto& p){return p.id==target;})) {
            result="Vote cancelled: player left the match.";expires={};restore_name();
        } else if(state.phase!=name_phase::editing && state.phase!=name_phase::ready && now>=state.deadline) {
            result=state.phase==name_phase::voting?"Vote request expired.":"Vote cancelled: name change was not confirmed.";
            expires={};restore_name();
        }
    }
    if(state.phase==name_phase::idle)return {};
    if(state.phase==name_phase::queued && now>=state.apply_after && valid_name(current)) {
        if(state.original.empty())state.original=current;
        state.phase=name_phase::changing;
        return {true,state.desired};
    }
    if(state.phase==name_phase::changing && current==state.desired) {
        state.phase=name_phase::ready;result="Temporary name applied. Ready to vote.";
    }
    if(state.phase==name_phase::ready && state.vote_requested && current==state.desired) {
        state.phase=name_phase::voting;state.deadline=expires=now+std::chrono::seconds(3);
        pending=target;result="Checking vote eligibility...";
    }
    if(state.phase==name_phase::ready && current!=state.desired) {
        state.phase=name_phase::queued;state.apply_after=now;
        state.deadline=now+std::chrono::seconds(5);
    }
    if(state.phase==name_phase::holding && now>=state.deadline)restore_name();
    if(state.phase==name_phase::restoring) {
        // A missing controller is a map gap; an unreadable name on a live
        // controller must still submit the saved original and expire normally.
        // Neither case may indefinitely suspend the manual name changer.
        if(!controller_available)return {};
        if(state.deadline.time_since_epoch().count() && current==state.original) {
            state={};return {};
        }
        if(state.deadline.time_since_epoch().count() && now>=state.deadline) {
            result="Previous name restoration was not confirmed.";state={};return {};
        }
        if(now>=state.retry) {
            if(!state.deadline.time_since_epoch().count())state.deadline=now+std::chrono::seconds(5);
            state.retry=now+std::chrono::seconds(1);return {true,state.original};
        }
    }
    return {true,{}};
}
inline std::uint64_t take() {
    std::scoped_lock lock(mutex);
    const auto id=std::exchange(pending,0);
    return std::chrono::steady_clock::now()<expires?id:0;
}
inline void complete(std::uint64_t id,std::string_view code) {
    std::scoped_lock lock(mutex);
    if(id!=target || std::chrono::steady_clock::now()>=expires) return;
    result=code=="sent"?"Vote requested; the server decides.":code=="ineligible"?"Player is not eligible for a kick vote.":"Voting is unavailable right now.";
    expires={};
    if(name_change.phase==name_phase::voting) {
        if(code=="sent") {name_change.phase=name_phase::holding;name_change.deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);}
        else restore_name();
    }
}
inline std::string feedback(std::uint64_t id) {
    std::scoped_lock lock(mutex);
    if(id!=target) {
        if(name_change.phase!=name_phase::idle)return "Finishing another name operation: "+result;
        return {};
    }
    if(expires.time_since_epoch().count() && std::chrono::steady_clock::now()>=expires)return "Vote request expired; try again.";
    return result;
}
inline std::string script(std::uint64_t id) {
    if(!player_list::valid_id(id))return {};
    // Use the game's current eligible targets and XUID mapping, never a name or
    // guessed controller index. The server remains authoritative for the vote.
    return "(function(){var id='"+std::to_string(id)+R"JS(';var outcome='ineligible';
    if(typeof InventoryAPI==='undefined' || typeof InventoryAPI.PreviewStickerInModelPanel!=='function')return;
    var root=$.GetContextPanel();
    var bridge=root.FindChildTraverse('amphs_vote_bridge') || $.CreatePanel('MapItemPreviewPanel',root,'amphs_vote_bridge',{visible:false});
    if(!bridge)return;
    try {
        var targets=GameStateAPI.GetKickTargets();
        var names=Object.keys(targets);
        for(var i=0;i<names.length;i++) {
            var slot=targets[names[i]];
            if(!/^\d+$/.test(String(slot)))continue;
            if(Number(slot)<0 || Number(slot)>=64)continue;
            if(String(GameStateAPI.GetPlayerXuidStringFromPlayerSlot(slot))!==id)continue;
            GameInterfaceAPI.ConsoleCommand('callvote Kick '+slot);outcome='sent';break;
        }
    }catch(e){outcome='unavailable';}
    InventoryAPI.PreviewStickerInModelPanel('amphs_vote:'+id+':'+outcome,-424242,bridge);
})();)JS";
}
inline void receive(std::string_view text) {
    constexpr std::string_view prefix="amphs_vote:";
    if(!text.starts_with(prefix))return;
    text.remove_prefix(prefix.size());const auto split=text.find(':');
    if(split==std::string_view::npos || split>20)return;
    std::uint64_t id{};
    const auto parsed=std::from_chars(text.data(),text.data()+split,id);
    if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+split)return;
    complete(id,text.substr(split+1));
}
}
