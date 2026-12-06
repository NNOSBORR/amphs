#include <pch/pch.hpp>
#include "../recorder.hpp"
#include "../recorder_feedback.hpp"
#include <core/settings.hpp>
#include <filesystem>
#include <array>
#include <utilities/diag.hpp>
#ifndef AMPHS_PREVIEW
#include "../recorder_map.hpp"
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/rendering/rendering.hpp>
#include <utilities/memory/memory.hpp>
#include <protection/game_addresses.hpp>
#include "../movement_events.hpp"
#include "../pixel_surf_feedback.hpp"
#endif

namespace features::movement::recorder {
namespace {
std::mutex mutex;
snapshot view{{},{},mode::idle,0,"Select a route or record a new one",activity::idle,0,0.f,{},{},false};
std::unique_ptr<route> recording;
// Finalized command history only: bounded to sixteen seconds, never persisted
// unless Record explicitly includes a recent grounded approach.
struct recent_commands {
    static constexpr std::size_t capacity=1024;
    struct item {frame value;bool anchor{};};
    std::array<item,capacity> frames{};
    std::size_t head{},count{};std::uintptr_t pawn{};std::intptr_t command{};
    std::string map;float gravity{};
    void clear(){head=count=0;pawn=0;command=0;map.clear();gravity=0.f;}
    const item& at(std::size_t i)const{return frames[(head+i)%capacity];}
    bool continuous(const playback_sample& current,std::uintptr_t player,std::intptr_t number)const {
        return count&&pawn==player&&map==current.map&&std::fabs(gravity-current.gravity)<=.1f
            &&number==command+1&&distance(current.position,at(count-1).value.position)<=128.f;
    }
    void push(frame value,const playback_sample& current,std::uintptr_t player,std::intptr_t number,bool anchor) {
        if(count&&number==command&&pawn==player&&map==current.map)return;
        if(!continuous(current,player,number))clear();
        if(count==capacity){head=(head+1)%capacity;--count;}
        frames[(head+count)%capacity]={std::move(value),anchor};++count;
        pawn=player;command=number;map=current.map;gravity=current.gravity;
    }
    std::size_t append_approach(std::vector<frame>& destination,const playback_sample& current,std::uintptr_t player,std::intptr_t number)const {
        if(!continuous(current,player,number))return 0;
        for(std::size_t n=count;n>0;--n)if(at(n-1).anchor) {
            for(std::size_t i=n-1;i<count;++i)destination.push_back(at(i).value);
            return count-(n-1);
        }
        return 0;
    }
} recent;
std::atomic<std::uint64_t> live_buttons_value{};
std::atomic<long long> live_buttons_ms{};
bool recording_announced{},awaiting_anchor{},suppressed_physical_duck{},restore_physical_duck{};
float command_duck_amount=-1.f;

enum class action {none,record,play};
action pending{};
std::chrono::steady_clock::time_point pending_since{};
std::string pending_name="New route",current_map;
std::intptr_t last_command{};
std::uintptr_t pawn_identity{};
std::uint64_t replay_buttons{},release_buttons{},activation_buttons{};
std::size_t last_replay_index{};
// Pixel surf stretches of the playing route (command_replay_early).
std::vector<std::uint8_t> pixel_mask;const route* pixel_mask_route{};std::int64_t early_command{-1};
bool saving{},aligning{};
unsigned alignment_ticks{},alignment_air_ticks{},replay_soft{};
// Id of the start the "ready" toast was shown for; re-armed after leaving it.
std::string ready_announced;unsigned ready_lost_ticks{};
std::uint64_t library_revision{};
constexpr std::size_t catalog_limit=256,cache_budget=64*1024*1024;
struct catalog_item {entry info;std::shared_ptr<const route> initial,data;std::size_t bytes{};};
using catalog_list=std::vector<catalog_item>;
std::shared_ptr<const catalog_list> catalog=std::make_shared<const catalog_list>();
bool catalog_initialized{},catalog_refreshing{};
std::string pending_route;
std::uint64_t play_load_generation{};
unsigned play_workers{};
playback_sample last_sample{};
std::chrono::steady_clock::time_point last_sample_time{},map_probe_time{};
bool persist(const route& r,std::string& error);
bool read_file(const std::filesystem::path& path,route& r,std::string& error);
void refresh_background_locked();
float start_radius() {
    const float value=settings::g_movement.m_recorder.start_radius.value;
    return std::isfinite(value)?std::clamp(value,16.f,128.f):64.f;
}
std::size_t route_bytes(const route& r) {
    std::size_t bytes=sizeof(route)+r.frames.capacity()*sizeof(frame)+r.id.capacity()+r.name.capacity()+r.map.capacity();
    for(const auto& f:r.frames)bytes+=f.subticks.capacity()*sizeof(subtick);
    return bytes;
}
catalog_item make_item(const std::shared_ptr<const route>& r) {
    auto head=std::make_shared<route>();head->id=r->id;head->name=r->name;head->map=r->map;
    head->tick_interval=r->tick_interval;head->gravity=r->gravity;
    head->frames.push_back(r->frames.front());std::vector<subtick>().swap(head->frames.front().subticks);
    return {{r->id,r->name,r->map,r->duration(),r->frames.size()},std::move(head),r,route_bytes(*r)};
}
void bound_cache(catalog_list& entries,const std::string& keep={}) {
    std::size_t bytes=0;for(const auto& e:entries)if(e.data)bytes+=e.bytes;
    for(auto& e:entries)if(bytes>cache_budget&&e.data&&e.info.id!=keep){bytes-=e.bytes;e.data.reset();}
}
void install_route_locked(const std::shared_ptr<const route>& r) {
    auto next=std::make_shared<catalog_list>(*catalog);
    std::erase_if(*next,[&](const catalog_item& e){return e.info.id==r->id;});
    if(next->size()>=catalog_limit)next->erase(next->begin());
    next->push_back(make_item(r));bound_cache(*next,r->id);
    std::sort(next->begin(),next->end(),[](const auto& a,const auto& b){return a.info.id<b.info.id;});catalog=std::move(next);
    std::erase_if(view.library,[&](const entry& e){return e.id==r->id;});
    view.library.push_back({r->id,r->name,r->map,r->duration(),r->frames.size()});
    std::sort(view.library.begin(),view.library.end(),[](const auto& a,const auto& b){return a.name<b.name;});++library_revision;
}
std::string map_identity(std::string_view name) {
    const auto leaf=name.find_last_of("/\\");
    if(leaf!=std::string_view::npos)name.remove_prefix(leaf+1);
    const std::string result(name);return text_valid(result,128)?result:std::string{};
}
void publish_locked(std::string message,activity stage,feedback::context source=feedback::context::general) {
    view.status=std::move(message);view.stage=stage;
    if(stage==activity::error)feedback::emit(feedback::kind::error,view.status,source);
    diag::writef(diag::level::info,"[movement recorder] %s mode=%d stage=%d frames=%zu map=%s",
        view.status.c_str(),static_cast<int>(view.state),static_cast<int>(view.stage),view.captured_count,current_map.c_str());
}
std::string new_id() {
    static std::atomic<unsigned> serial{};
    return std::to_string(std::chrono::system_clock::now().time_since_epoch().count())+"-"+std::to_string(++serial);
}
std::filesystem::path directory() {
    wchar_t base[32768]{};
    const auto size=GetEnvironmentVariableW(L"LOCALAPPDATA",base,static_cast<DWORD>(std::size(base)));
    if(!size||size>=std::size(base))return {};
    return std::filesystem::path(base)/L"amphs"/L"movements";
}
void status(std::string text) {std::scoped_lock lock(mutex);publish_locked(std::move(text),activity::error);}
void save_background_locked(std::shared_ptr<const route> saved,const std::string& reason) {
    try {
        saving=true;publish_locked(reason+" - saving locally",activity::saving);
        std::thread([saved=std::move(saved),reason] {
            std::string error;bool ok=false;
            try {ok=persist(*saved,error);}catch(...){error="Cannot save movement file";}
            std::scoped_lock lock(mutex);saving=false;
            if(ok) {
                install_route_locked(saved);
                feedback::emit(feedback::kind::saved,saved->name);
                publish_locked(reason+" - saved locally",activity::saved);
            } else publish_locked(error+"; recording retained - retry Save",activity::error);
        }).detach();
    } catch(...) {saving=false;publish_locked("Unable to schedule save; recording retained - retry Save",activity::error);}
}
void finish_locked(const std::string& message,activity result=activity::error) {
    const bool was_playback=view.state==mode::playing||pending==action::play;
    const bool completed=was_playback&&message=="Playback complete";
    const bool cancelled=was_playback&&(message=="Playback stopped: menu opened"||message=="Playback stopped: attack or use input"
        ||message=="Movement recorder disabled"||message=="Stopped"||message=="Movement cancelled");
    std::shared_ptr<const route> captured;
    if(recording&&!recording->frames.empty()) {
        captured=std::shared_ptr<const route>(recording.release());view.selected=captured;
        view.captured_count=captured->frames.size();view.elapsed_seconds=captured->duration();view.map=captured->map;
    }
    recording.reset();recording_announced=false;awaiting_anchor=false;recent.clear();restore_physical_duck|=suppressed_physical_duck;suppressed_physical_duck=false;aligning=false;alignment_ticks=0;alignment_air_ticks=0;replay_soft=0;activation_buttons=0;
    release_buttons|=replay_buttons;replay_buttons=0;
    view.state=mode::idle;view.cursor=0;pending=action::none;
    pending_route.clear();++play_load_generation;
    last_command=0;pawn_identity=0;
    if(captured){feedback::emit(feedback::kind::stopped,message);save_background_locked(std::move(captured),message);}
    else if(!saving) {
        publish_locked(message,cancelled?activity::idle:result,was_playback?feedback::context::playback:feedback::context::general);
        if(completed)feedback::emit(feedback::kind::playback_complete,view.selected?view.selected->name:message,feedback::context::playback);
        else if(cancelled)feedback::emit(feedback::kind::notice,message,feedback::context::playback);
    }
}
bool read_file(const std::filesystem::path& path,route& r,std::string& error) {
    std::error_code ec;const auto size=std::filesystem::file_size(path,ec);
    if(ec||!size||size>max_bytes){error="Invalid route file size";return false;}
    std::ifstream in(path,std::ios::binary);
    if(!in){error="Cannot open route file";return false;}
    std::string bytes(static_cast<std::size_t>(size),'\0');
    if(!in.read(bytes.data(),static_cast<std::streamsize>(bytes.size()))){error="Cannot read route file";return false;}
    in.close(); // Parsing and delayed worker publication must not lock the route against deletion.
    return deserialize(bytes,r,error);
}
bool persist(const route& r,std::string& error) {
    const auto bytes=serialize(r);if(bytes.empty()){error="Route is invalid or exceeds 8 MiB";return false;}
    const auto dir=directory();if(dir.empty()){error="Local application data directory is unavailable";return false;}
    std::error_code ec;std::filesystem::create_directories(dir,ec);
    if(ec){error="Cannot create movement library";return false;}
    const auto path=dir/(r.id+".movement.json"),tmp=dir/(r.id+"."+new_id()+".tmp");
    {
        std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
        if(!out||!out.write(bytes.data(),static_cast<std::streamsize>(bytes.size()))||!out.flush()) {
            error="Cannot write movement file";std::filesystem::remove(tmp,ec);return false;
        }
    }
    // A complete validated file replaces the previous revision in one operation.
    if(!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp,ec);error="Cannot commit movement file";return false;
    }
    return true;
}
void refresh_background_locked() {
    if(catalog_refreshing)return;
    try {
        catalog_refreshing=true;const auto revision=library_revision;
        std::thread([revision] {
            std::vector<entry> entries;auto loaded=std::make_shared<catalog_list>();std::string failure;
            try {
                const auto dir=directory();std::error_code ec;
                if(dir.empty())failure="Local application data directory is unavailable";
                else if(std::filesystem::exists(dir,ec)) {
                    std::size_t inspected=0,cached=0;
                    for(std::filesystem::directory_iterator it(dir,ec),end;!ec&&it!=end&&inspected<catalog_limit;it.increment(ec)) {
                        if(!it->is_regular_file(ec)||!it->path().filename().string().ends_with(".movement.json"))continue;
                        ++inspected;route r;std::string error;
                        if(!read_file(it->path(),r,error)||it->path().filename().string()!=r.id+".movement.json")continue;
                        auto item=make_item(std::make_shared<const route>(std::move(r)));
                        if(cached+item.bytes<=cache_budget)cached+=item.bytes;else item.data.reset();
                        entries.push_back(item.info);loaded->push_back(std::move(item));
                    }
                }
                if(ec)failure="Unable to read some movement files";
                std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.name<b.name;});
                std::sort(loaded->begin(),loaded->end(),[](const auto& a,const auto& b){return a.info.id<b.info.id;});
            }catch(...){failure="Unable to refresh movement library";}
            std::scoped_lock lock(mutex);catalog_refreshing=false;
            if(revision!=library_revision)return;
            catalog_initialized=true;
            if(failure.empty()){view.library=std::move(entries);catalog=std::move(loaded);++library_revision;}
            else publish_locked(failure,activity::error);
        }).detach();
    }catch(...){catalog_refreshing=false;catalog_initialized=true;publish_locked("Unable to schedule movement library refresh",activity::error);}
}
}
snapshot inspect(){
    std::scoped_lock lock(mutex);
    if(!catalog_initialized&&!catalog_refreshing)refresh_background_locked();
    if(pending==action::record&&std::chrono::steady_clock::now()-pending_since>std::chrono::seconds(3))
        finish_locked("No movement commands received - spawn alive on a server, then press Record again");
    auto out=view;out.catalog_loading=catalog_refreshing||play_workers!=0;return out;
}
void request_record(std::string name) {
    std::scoped_lock lock(mutex);
#ifdef AMPHS_PREVIEW
    publish_locked("Recording is available inside the game",activity::error);
#else
    if(view.state!=mode::idle||saving){if(!saving)publish_locked("Stop the current session first",activity::error);return;}
    pending_name=text_valid(name,96)?std::move(name):"New route";
    pending=action::record;pending_since=std::chrono::steady_clock::now();view.captured_count=0;view.elapsed_seconds=0.f;view.map=current_map;
    publish_locked("Waiting for the next movement command to begin recording",activity::pending);
#endif
}
void request_play() {
    std::scoped_lock lock(mutex);
#ifdef AMPHS_PREVIEW
    publish_locked("Route playback is available inside the game",activity::error);
#else
    if(view.state!=mode::idle||saving){if(!saving)publish_locked("Stop the current session first",activity::error);return;}
    if(pending==action::record){publish_locked("Waiting for the recording request to begin",activity::pending);return;}
    pending_route.clear();++play_load_generation;
    pending=action::play;publish_locked("Close the menu to play the nearest eligible route",activity::pending);
#endif
}
void request_stop(){std::scoped_lock lock(mutex);finish_locked(recording?"Recording stopped":pending==action::record?"Recording cancelled before first command":"Stopped",activity::idle);}
void request_cancel() {
    std::scoped_lock lock(mutex);
    if(view.state==mode::playing||pending==action::play)finish_locked("Movement cancelled",activity::idle);
}
void refresh_library() {
    std::scoped_lock lock(mutex);refresh_background_locked();
}
bool select(const std::string& id) {
    if(!safe_id(id)){status("Invalid route identity");return false;}
    const auto dir=directory();if(dir.empty()){status("Local library unavailable");return false;}
    route r;std::string error;if(!read_file(dir/(id+".movement.json"),r,error)||r.id!=id){status(error.empty()?"Route identity mismatch":error);return false;}
    std::scoped_lock lock(mutex);
    if(view.state!=mode::idle||saving){if(!saving)publish_locked("Stop before changing routes",activity::error);return false;}
    pending=action::none;pending_route.clear();++play_load_generation;view.selected=std::make_shared<const route>(std::move(r));view.cursor=0;
    install_route_locked(view.selected);
    view.captured_count=view.selected->frames.size();view.elapsed_seconds=view.selected->duration();view.map=view.selected->map;
    publish_locked("Route loaded",activity::idle);return true;
}
bool save_selected(const std::string& name) {
    route copy;{
        std::scoped_lock lock(mutex);
        if(view.state!=mode::idle||saving||!view.selected){if(!saving)publish_locked("Stop a recording before saving",activity::error);return false;}
        copy=*view.selected;
    }
    if(!text_valid(name,96)){status("Use a route name of 1-96 characters");return false;}
    copy.name=name;std::string error;
    if(!persist(copy,error)){status(error);return false;}
    {std::scoped_lock lock(mutex);auto saved=std::make_shared<const route>(std::move(copy));install_route_locked(saved);
        if(view.selected&&view.selected->id==saved->id&&view.state==mode::idle)view.selected=std::move(saved);publish_locked("Route saved locally",activity::saved);}
    return true;
}
bool delete_local(const std::string& id) {
    if(!safe_id(id)){status("Invalid route identity");return false;}
    std::scoped_lock lock(mutex);
    if(view.state!=mode::idle||saving){if(!saving)publish_locked("Stop before removing a route",activity::error);return false;}
    const auto dir=directory();if(dir.empty()){publish_locked("Local library unavailable",activity::error);return false;}
    std::error_code ec;const bool removed=std::filesystem::remove(dir/(id+".movement.json"),ec);
    if(ec||!removed){publish_locked("Cannot remove route file",activity::error);return false;}
    std::filesystem::remove(dir/(id+".pose.bin"),ec); // Optional skeleton side file.
    std::erase_if(view.library,[&](const entry& e){return e.id==id;});
    auto next=std::make_shared<catalog_list>(*catalog);std::erase_if(*next,[&](const auto& e){return e.info.id==id;});catalog=std::move(next);
    ++library_revision;
    if(view.selected&&view.selected->id==id){view.selected.reset();view.captured_count=0;view.elapsed_seconds=0.f;view.map.clear();}
    pending=action::none;pending_route.clear();++play_load_generation;view.nearby={};publish_locked("Local route removed",activity::idle);return true;
}
bool import_route(const std::string& bytes,const std::string& name) {
    route copy;std::string error;if(!deserialize(bytes,copy,error)){status(error);return false;}
    // Imports always get an independent local identity; a cloud document cannot overwrite another file.
    copy.id=new_id();if(!name.empty()){if(!text_valid(name,96)){status("Invalid route name");return false;}copy.name=name;}
    {std::scoped_lock lock(mutex);if(view.state!=mode::idle||saving){if(!saving)publish_locked("Stop before importing a route",activity::error);return false;}}
    if(!persist(copy,error)){status(error);return false;}
    {std::scoped_lock lock(mutex);auto imported=std::make_shared<const route>(std::move(copy));install_route_locked(imported);
        if(view.state==mode::idle){view.selected=std::move(imported);pending=action::none;pending_route.clear();++play_load_generation;view.cursor=0;
        view.captured_count=view.selected->frames.size();view.elapsed_seconds=view.selected->duration();view.map=view.selected->map;}
        publish_locked("Route imported locally",activity::saved);}
    return true;
}
std::uint64_t live_buttons() {
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return now-live_buttons_ms.load(std::memory_order_relaxed)<=250?live_buttons_value.load(std::memory_order_relaxed):0;
}
bool recording_progress(std::string& id,std::size_t& frames,float& tick) {
    std::scoped_lock lock(mutex);
    if(!recording||recording->frames.empty())return false;
    id=recording->id;frames=recording->frames.size();tick=recording->tick_interval;return true;
}
std::filesystem::path library_directory(){return directory();}
std::string export_selected(){std::shared_ptr<const route> route;{std::scoped_lock lock(mutex);route=view.selected;}return route?serialize(*route):std::string{};}
void unavailable(const char* reason){std::scoped_lock lock(mutex);recent.clear();last_sample.alive=false;view.nearby={};if(view.state!=mode::idle||pending!=action::none)finish_locked(reason);}
void level_changed(const std::string& map){std::scoped_lock lock(mutex);recent.clear();if(view.state!=mode::idle||pending!=action::none)finish_locked("Map changed - session stopped");current_map=map_identity(map);release_buttons=0;restore_physical_duck=false;suppressed_physical_duck=false;last_sample={};view.nearby={};}

#ifndef AMPHS_PREVIEW
namespace {
detail::movement_event_tracker events;
detail::pixel_feedback_observer pixel_events;
bool record_down{},play_down{},stop_down{},cancel_down{};
bool raw_interruption{};
std::string play_key_label(int key);
std::uint64_t raw_buttons{};
float incoming_pitch{},incoming_yaw{},emitted_pitch{},emitted_yaw{};
playback_sample sample() {
    const auto local=systems::g_local.get();const auto& p=systems::g_prediction.pre();
    const auto scale=local.pawn?memory::safe_read<float>(local.pawn+SCHEMA("C_BaseEntity","m_flGravityScale"_hash)):std::nullopt;
    const auto gravity=CONVAR("sv_gravity");
    return {{p.networked_origin.x,p.networked_origin.y,p.networked_origin.z},
        {p.networked_velocity.x,p.networked_velocity.y,p.networked_velocity.z},p.flags,current_map,
        cstypes::tick_interval,scale&&gravity?*scale*gravity->get<float>():0.f,local.is_alive,command_duck_amount};
}
const catalog_item* nearest_item(const playback_sample& current,bool eligible_only) {
    const catalog_item* best=nullptr;float best_distance=eligible_only?start_radius()+.001f:256.f;
    if(!current.alive||!finite(current.position,1000000.f))return nullptr;
    for(const auto& e:*catalog) {
        if(e.info.map!=current.map||!e.initial||e.initial->frames.empty())continue;
        const auto& p=e.initial->frames.front().position;const float d=std::hypot(current.position.x-p.x,current.position.y-p.y);
        if(d>best_distance+.0001f)continue;
        if(eligible_only&&!acquisition_gate(*e.initial,current,start_radius()).empty())continue;
        if(!best||d<best_distance-.0001f||(std::fabs(d-best_distance)<=.0001f&&e.info.id<best->info.id)) {best=&e;best_distance=d;}
    }
    return best;
}
void update_nearby_locked(const playback_sample& current) {
    last_sample=current;last_sample_time=std::chrono::steady_clock::now();
    const auto* candidate=nearest_item(current,true);if(!candidate)candidate=nearest_item(current,false);
    if(!candidate){view.nearby={};return;}
    const auto reason=acquisition_gate(*candidate->initial,current,start_radius());
    view.nearby={candidate->info.id,candidate->info.name,reason,distance(current.position,candidate->initial->frames.front().position),reason.empty()};
}
void load_play_route_locked(const std::string& id) {
    if(play_workers)return;
    try {
        const auto generation=++play_load_generation,revision=library_revision;pending_route=id;++play_workers;
        publish_locked("Loading nearby route - stay at its start marker",activity::pending);
        std::thread([id,generation,revision] {
            route loaded;std::string error;bool ok=false;
            try {const auto dir=directory();ok=!dir.empty()&&read_file(dir/(id+".movement.json"),loaded,error)&&loaded.id==id;}
            catch(...){error="Unable to load nearby route";}
            std::scoped_lock lock(mutex);--play_workers;
            if(generation!=play_load_generation||pending!=action::play||pending_route!=id)return;
            const bool exists=std::any_of(catalog->begin(),catalog->end(),[&](const auto& e){return e.info.id==id;});
            if(!exists){finish_locked("Nearby route no longer exists");return;}
            if(revision!=library_revision)return; // Re-evaluate the current catalog on the next command.
            if(ok)install_route_locked(std::make_shared<const route>(std::move(loaded)));
            else finish_locked(error.empty()?"Nearby route file is unavailable":error);
        }).detach();
    }catch(...){if(play_workers)--play_workers;finish_locked("Unable to schedule nearby route loading");}
}
void release_owned(systems::input::usercmd* cmd) {
    if((!release_buttons&&!restore_physical_duck)||!cmd)return;
    const auto base=cmd->csgo_user_cmd.mutable_base();if(!base)return;
    const auto release=release_buttons&~raw_buttons;
    cmd->buttons.value&=~release;cmd->buttons.value_changed|=release;
    for(unsigned bit=0;bit<64;++bit)if(release&(1ull<<bit)) {
        const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
        if(!step)continue;step->set_button(1ull<<bit);step->set_pressed(false);step->set_when(0.f);
    }
    if(restore_physical_duck&&(raw_buttons&cstypes::command_buttons::in_duck)) {
        const auto duck=cstypes::command_buttons::in_duck;
        cmd->buttons.value|=duck;cmd->buttons.value_changed|=duck;
        if(const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves())) {
            step->set_button(duck);step->set_pressed(true);step->set_when(0.f);
        }
    }
    release_buttons=0;restore_physical_duck=false;
}
}
void command_begin(void* command) {
    auto* cmd=static_cast<systems::input::usercmd*>(command);if(!cmd)return;
    std::scoped_lock lock(mutex);auto& cfg=settings::g_movement.m_recorder;
    const bool menu=rendering::g_menu.is_open();
    // Snapshot pose before movement assists/prediction modify the pawn. The
    // command's DUCK bit is an action, not the pose at the start of that command.
    command_duck_amount=-1.f;
    const auto pose_pawn=systems::g_local.get().pawn;
    const auto services_offset=SCHEMA("C_BasePlayerPawn","m_pMovementServices"_hash);
    const auto duck_offset=SCHEMA("CCSPlayer_MovementServices","m_flDuckAmount"_hash);
    if(pose_pawn&&services_offset>0&&duck_offset>0) {
        const auto services=memory::safe_read<std::uintptr_t>(pose_pawn+services_offset);
        if(services&&*services)if(const auto amount=memory::safe_read<float>(*services+duck_offset);
            amount&&std::isfinite(*amount)&&*amount>=0.f&&*amount<=1.f)command_duck_amount=*amount;
    }
    if(menu||!cfg.enabled.value)recent.clear();
    // Play is an action, never an armed feature. Old checkbox/toggle profiles
    // must not launch a route on the first command without a fresh key press.
    const auto normalize=[](auto& setting,bool& down) {
        if(setting.armed||setting.bind.mode!=xui::bind_mode::hold_on) {
            setting.armed=false;setting.value=false;setting.bind.active=false;
            setting.bind.mode=xui::bind_mode::hold_on;down=false;
        }
    };
    normalize(cfg.play,play_down);normalize(cfg.record,record_down);normalize(cfg.stop,stop_down);normalize(cfg.cancel,cancel_down);
    if(const auto base=cmd->csgo_user_cmd.base();base&&base->viewangles()) {
        incoming_pitch=base->viewangles()->x();incoming_yaw=base->viewangles()->y();
    }
    raw_buttons=cmd->buttons.value;
    live_buttons_value.store(raw_buttons,std::memory_order_relaxed);
    live_buttons_ms.store(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),std::memory_order_relaxed);
    const bool cancel_edge=cfg.cancel.value&&!cancel_down;
    cancel_down=cfg.cancel.value;
    if(cancel_edge&&!menu&&(view.state==mode::playing||pending==action::play)) {
        record_down=cfg.record.value;play_down=cfg.play.value;stop_down=cfg.stop.value;
        finish_locked("Movement cancelled",activity::idle);release_owned(cmd);return;
    }
    // The last route command has already been emitted. A subsequent menu or
    // attack input belongs to normal play and cannot retroactively fail it.
    if(view.state==mode::playing&&view.selected&&!aligning&&view.cursor>=view.selected->frames.size()
       &&last_command&&cmd->command_number!=last_command) {
        record_down=cfg.record.value;play_down=cfg.play.value;stop_down=cfg.stop.value;
        finish_locked("Playback complete",activity::idle);release_owned(cmd);return;
    }
    raw_interruption=(raw_buttons&(cstypes::command_buttons::in_attack|cstypes::command_buttons::in_second_attack|cstypes::command_buttons::in_use))!=0;
    const bool record_edge=cfg.record.value&&!record_down,play_edge=cfg.play.value&&!play_down,stop_edge=cfg.stop.value&&!stop_down;
    activation_buttons&=raw_buttons;
    if(play_edge&&!menu&&view.state==mode::idle) {
        if(cfg.play.bind.key==VK_LBUTTON)activation_buttons=cstypes::command_buttons::in_attack;
        else if(cfg.play.bind.key==VK_RBUTTON)activation_buttons=cstypes::command_buttons::in_second_attack;
    }
    raw_interruption=(raw_buttons&~activation_buttons&(cstypes::command_buttons::in_attack|cstypes::command_buttons::in_second_attack|cstypes::command_buttons::in_use))!=0;
    record_down=cfg.record.value;play_down=cfg.play.value;stop_down=cfg.stop.value;
    if(!menu&&stop_edge)finish_locked(recording?"Recording stopped":"Stopped",activity::idle);
    if(!cfg.enabled.value) {view.nearby={};if(view.state!=mode::idle||pending!=action::none)finish_locked("Movement recorder disabled");release_owned(cmd);return;}
    if(!catalog_initialized&&!catalog_refreshing)refresh_background_locked();
    if(menu&&view.state==mode::playing){finish_locked("Playback stopped: menu opened");release_owned(cmd);return;}
    if(view.state==mode::idle&&!stop_edge&&!menu&&!saving) {
        if(record_edge){pending=action::record;pending_since=std::chrono::steady_clock::now();pending_name="New route";publish_locked("Record bind pressed",activity::pending);}
        else if(play_edge){pending=action::play;pending_route.clear();++play_load_generation;publish_locked("Play nearest route bind pressed",activity::pending);}
    }
    if(menu&&pending==action::play){release_owned(cmd);return;}
    if(current_map.empty()&&!rendering::g_widgets.s_map_name.empty())current_map=map_identity(rendering::g_widgets.s_map_name);
    if(current_map.empty()&&(pending!=action::none||std::chrono::steady_clock::now()-map_probe_time>std::chrono::seconds(1))) {
        map_probe_time=std::chrono::steady_clock::now();
        char map[129]{};
        if(native::read_current_map(addresses::globals::source2engine_to_client,map,sizeof(map))) {
            current_map=map_identity(map);
            diag::writef(diag::level::info,"[movement recorder] current map resolved from engine: %s",current_map.c_str());
        }
    }
    const auto local=systems::g_local.get();
    const auto current=sample();
    update_nearby_locked(current);
    // Starts sit at the feet: announce readiness so the player need not look down.
    if(view.state==mode::idle&&pending==action::none&&cfg.ready_alert.value&&!menu) {
        if(view.nearby.eligible) {
            ready_lost_ticks=0;
            if(ready_announced!=view.nearby.id) {
                ready_announced=view.nearby.id;
                const auto key=play_key_label(cfg.play.bind.key);
                feedback::emit(feedback::kind::ready,(key.empty()?std::string{"set a play bind for "}:"press ["+key+"] to play ")+view.nearby.name,feedback::context::playback);
            }
        } else if(!ready_announced.empty()&&++ready_lost_ticks>64){ready_announced.clear();feedback::clear_playback();}
    }
    if(view.state==mode::idle&&pending==action::none){release_owned(cmd);return;}
    const auto move_type=local.pawn?memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash)):std::nullopt;
    if(!current.alive||!move_type||*move_type==cstypes::move_type::noclip||current.map.empty()||current.gravity<=0.f) {
        if(view.state!=mode::idle||pending!=action::none)finish_locked(current.map.empty()?"Current map unavailable - map identity could not be verified":
            !current.alive?"Recording unavailable: player is not alive":!move_type?"Recording unavailable: movement type could not be read":
            *move_type==cstypes::move_type::noclip?"Recording unavailable during noclip":"Recording unavailable: gravity could not be read");
        release_owned(cmd);return;
    }
    if(view.state!=mode::idle&&(pawn_identity!=local.pawn||(last_command&&cmd->command_number!=last_command&&cmd->command_number!=last_command+1)))
        finish_locked("Session stopped: command continuity changed");
    if(pending==action::record) {
        recording_announced=false;awaiting_anchor=false;recording=std::make_unique<route>();recording->id=new_id();recording->name=pending_name;
        recording->map=current.map;recording->gravity=current.gravity;recording->tick_interval=current.tick_interval;
        recording->frames.reserve(max_frames);view.state=mode::recording;view.cursor=0;
        last_command=0;pawn_identity=local.pawn;if(!recent.count){events.reset();pixel_events.reset();}pending=action::none;
        view.captured_count=0;view.elapsed_seconds=0.f;view.map=current.map;publish_locked("Recording movement",activity::recording);
    } else if(pending==action::play) {
        if(catalog_refreshing&&catalog->empty()&&!view.selected){release_owned(cmd);return;}
        const catalog_item* nearby=nullptr;
        if(!pending_route.empty()) {
            const auto it=std::find_if(catalog->begin(),catalog->end(),[&](const auto& e){return e.info.id==pending_route;});
            if(it!=catalog->end())nearby=&*it;
            if(!nearby){finish_locked("Nearby route no longer exists");release_owned(cmd);return;}
            if(const auto error=acquisition_gate(*nearby->initial,current,start_radius());!error.empty()){finish_locked(error);release_owned(cmd);return;}
        } else nearby=nearest_item(current,true);
        if(nearby&&!nearby->data){load_play_route_locked(nearby->info.id);release_owned(cmd);return;}
        std::shared_ptr<const route> target=nearby?nearby->data:nullptr;
        if(!target&&view.selected&&acquisition_gate(*view.selected,current,start_radius()).empty())target=view.selected;
        pending=action::none;pending_route.clear();
        if(!target) {
            const auto reason=!view.nearby.id.empty()?view.nearby.reason:view.selected?acquisition_gate(*view.selected,current,start_radius()):"No nearby route - move to a saved start marker";
            feedback::emit(feedback::kind::notice,reason,feedback::context::playback);
            publish_locked(reason,activity::idle,feedback::context::playback);
        } else {
            feedback::clear_playback();recent.clear();
            view.selected=std::move(target);view.captured_count=view.selected->frames.size();view.elapsed_seconds=view.selected->duration();view.map=view.selected->map;
            const auto& start=view.selected->frames.front();
            const bool stationary=(start.flags&1)&&distance(start.velocity,{})<=1.f;
            aligning=!playback_gate(*view.selected,current,0).empty()
                ||(stationary&&(distance(current.position,start.position)>.35f||distance(current.velocity,{})>4.f));
            alignment_ticks=0;alignment_air_ticks=0;replay_soft=0;ready_announced=view.selected->id;ready_lost_ticks=0;
            view.state=mode::playing;view.cursor=0;last_command=0;pawn_identity=local.pawn;publish_locked((aligning?"Aligning to route start: ":"Playing nearest route: ")+view.selected->name,activity::playing);
        }
    }
    release_owned(cmd);
}
bool command_replay(void* command) {
    auto* cmd=static_cast<systems::input::usercmd*>(command);if(!cmd)return false;
    std::scoped_lock lock(mutex);
    if(view.state!=mode::playing||!view.selected){release_owned(cmd);return false;}
    if(early_command>=0&&cmd->command_number==early_command) {
        early_command=-1;
        // Applied before pixel surf; the solver steered it: keep its keys/yaw.
        if(g_pixel_surf.active_this_tick()) {
            view.status="Playing (pixel surf live)";
            return true;
        }
        // The solver did not act: re-apply the recorded frame (duplicate path).
    }
    const bool duplicate=last_command&&cmd->command_number==last_command;
    const auto index=duplicate?last_replay_index:view.cursor;
    if(!aligning&&index>=view.selected->frames.size()) {finish_locked("Playback complete",activity::idle);release_owned(cmd);return false;}
    if(settings::g_movement.m_recorder.stop_on_attack.value&&(raw_interruption
       ||(cmd->buttons.value&~activation_buttons&(cstypes::command_buttons::in_attack|cstypes::command_buttons::in_second_attack)))) {
        finish_locked("Playback stopped: attack or use input");release_owned(cmd);return false;
    }
    const auto current=sample();
    frame alignment_frame;const frame* chosen=nullptr;
    if(aligning) {
        const auto& start=view.selected->frames.front();
        auto at_start=current;at_start.position=start.position;at_start.velocity=start.velocity;at_start.duck_amount=start.duck_amount;
        const auto environment=playback_gate(*view.selected,at_start,0);
        // Pressing Play mid-jump or while stepping off a ledge edge is common:
        // wait up to 1.5 s to land instead of failing on the first airborne tick.
        const bool grounded=(current.flags&1)!=0;
        if(!duplicate)alignment_air_ticks=grounded?0:alignment_air_ticks+1;
        if(!environment.empty()||distance(current.position,start.position)>start_radius()+64.f
           ||(grounded&&std::fabs(current.position.z-start.position.z)>2.f)||alignment_air_ticks>96
           ||(!duplicate&&++alignment_ticks>384)) {
            finish_locked(environment.empty()?"Alignment stopped: blocked, moved away or timed out":environment);release_owned(cmd);return false;
        }
        if(grounded&&distance(current.position,start.position)<=.35f&&distance(current.velocity,{})<=4.f
           &&(start.duck_amount<0.f||(current.duck_amount>=0.f&&std::fabs(current.duck_amount-start.duck_amount)<=.05f))) {
            aligning=false;last_command=0;publish_locked("Playing nearest route: "+view.selected->name,activity::playing);
        } else {
            alignment_frame=start;alignment_frame.subticks.clear();
            const auto duck=cstypes::command_buttons::in_duck;
            const bool want_duck=start.duck_amount>=.95f||(start.duck_amount<0.f&&(raw_buttons&duck));
            const bool previous_duck=alignment_ticks<=1?(current.duck_amount>.05f||(raw_buttons&duck)):(replay_buttons&duck)!=0;
            const bool duck_edge=(start.duck_amount>=0.f&&alignment_ticks<=1)||want_duck!=previous_duck;
            alignment_frame.buttons=want_duck?duck:0;
            alignment_frame.changed=(replay_buttons^alignment_frame.buttons)&~duck;
            if(duck_edge)alignment_frame.changed|=duck;alignment_frame.scroll=0;
            // Proportional position control plus velocity damping. These are ordinary
            // wish-move commands; no player position or velocity is ever written.
            const float wx=(start.position.x-current.position.x)*.5f-current.velocity.x*.025f;
            const float wy=(start.position.y-current.position.y)*.5f-current.velocity.y*.025f;
            const float yaw=start.yaw*std::numbers::pi_v<float>/180.f;
            alignment_frame.forward=std::clamp(wx*std::cos(yaw)+wy*std::sin(yaw),-.95f,.95f);
            alignment_frame.left=std::clamp(-wx*std::sin(yaw)+wy*std::cos(yaw),-.95f,.95f);
            alignment_frame.up=0.f;
            // Native input quantizes partial analog values. Encode the desired
            // fraction as full-amplitude subtick pulses, as slowwalk does.
            const float fw=alignment_frame.forward,left=alignment_frame.left;
            const auto seed=systems::g_prediction.pre().last_movement_impulses;
            alignment_frame.impulses={seed.x,seed.y,seed.z};
            const float fw_sign=fw>0.f?1.f:fw<0.f?-1.f:0.f;
            const float left_sign=left>0.f?1.f:left<0.f?-1.f:0.f;
            alignment_frame.subticks.push_back({0.f,0,false,fw_sign-seed.x,left_sign-seed.y,0.f,0.f,31});
            if(duck_edge)alignment_frame.subticks.push_back({0.f,duck,want_duck,0.f,0.f,0.f,0.f,7});
            if(fw_sign)alignment_frame.subticks.push_back({std::fabs(fw),0,false,-fw_sign,0.f,0.f,0.f,31});
            if(left_sign)alignment_frame.subticks.push_back({std::fabs(left),0,false,0.f,-left_sign,0.f,0.f,31});
            std::stable_sort(alignment_frame.subticks.begin(),alignment_frame.subticks.end(),[](const auto& a,const auto& b){return a.when<b.when;});
            alignment_frame.forward=0.f;alignment_frame.left=0.f;chosen=&alignment_frame;
        }
    }
    if(!chosen) {
        auto soft=replay_soft;const auto error=replay_gate(*view.selected,current,index,soft);
        if(!duplicate)replay_soft=soft;
        if(!error.empty()) {
            if(index<view.selected->frames.size()) {
                const auto& expected=view.selected->frames[index];
                diag::writef(diag::level::info,"[movement recorder] divergence cmd=%lld frame=%zu/%zu pos=(%.3f,%.3f,%.3f)/(%.3f,%.3f,%.3f) vel=(%.3f,%.3f,%.3f)/(%.3f,%.3f,%.3f) flags=%u/%u yaw=%.3f incoming=(%.3f,%.3f) last_sent=(%.3f,%.3f)",
                    static_cast<long long>(cmd->command_number),index,view.selected->frames.size(),current.position.x,current.position.y,current.position.z,
                    expected.position.x,expected.position.y,expected.position.z,current.velocity.x,current.velocity.y,current.velocity.z,
                    expected.velocity.x,expected.velocity.y,expected.velocity.z,current.flags,expected.flags,expected.yaw,incoming_pitch,incoming_yaw,emitted_pitch,emitted_yaw);
            }
            finish_locked(error,error=="Playback complete"?activity::idle:activity::error);release_owned(cmd);return false;
        }
        chosen=&view.selected->frames[index];
    }
    const auto& f=*chosen;
    const auto base=cmd->csgo_user_cmd.mutable_base();
    if(!base||!base->mutable_viewangles()){finish_locked("Playback stopped: input unavailable");release_owned(cmd);return false;}
    auto* field=base->mutable_subtick_moves();
    if(!field||field->m_current_size<0||field->m_current_size>32){finish_locked("Playback stopped: invalid subticks");release_owned(cmd);return false;}
    replay_command live{cmd->buttons.value&~activation_buttons,cmd->buttons.value_changed&~activation_buttons,cmd->buttons.value_scroll&~activation_buttons,{}},composed;
    for(int i=0;i<field->m_current_size;++i) {
        const auto s=base->mutable_subtick_moves(i);if(!s){finish_locked("Playback stopped: invalid live subtick");release_owned(cmd);return false;}
        live.subticks.push_back({s->when(),s->button()&~activation_buttons,s->pressed(),s->analog_forward_delta(),s->analog_left_delta(),s->pitch_delta(),s->yaw_delta(),s->m_has_bits.bits[0]});
    }
    const auto impulses=systems::g_prediction.pre().last_movement_impulses;
    if(!compose_replay(f,live,{impulses.x,impulses.y,impulses.z},composed)) {
        finish_locked("Playback stopped: subtick budget or input invalid");release_owned(cmd);return false;
    }
    // Reserve before touching an existing chain; an allocation failure leaves the live input intact.
    const int original_count=field->m_current_size;
    while(field->m_current_size<static_cast<int>(composed.subticks.size())) {
        if(!systems::g_input.acquire_subtick_step(field)) {
            field->m_current_size=original_count;finish_locked("Playback stopped: subtick allocation failed");release_owned(cmd);return false;
        }
    }
    for(std::size_t i=0;i<composed.subticks.size();++i)if(!field->m_rep||!field->m_rep->elements[i]) {
        field->m_current_size=original_count;finish_locked("Playback stopped: subtick storage unavailable");release_owned(cmd);return false;
    }
    field->m_current_size=0;
    for(const auto& s:composed.subticks) {
        const auto step=systems::g_input.acquire_subtick_step(field);
        step->set_button(s.button);step->set_pressed(s.pressed);step->set_when(s.when);
        step->set_analog_forward_delta(s.forward);step->set_analog_left_delta(s.left);
        step->set_pitch_delta(s.pitch);step->set_yaw_delta(s.yaw);
        step->m_has_bits.bits[0]=s.fields;
    }
    suppressed_physical_duck=(raw_buttons&cstypes::command_buttons::in_duck)&&!(composed.buttons&cstypes::command_buttons::in_duck);
    cmd->buttons.value=composed.buttons;
    cmd->buttons.value_changed=composed.changed;
    cmd->buttons.value_scroll=composed.scroll;
    base->set_forwardmove(f.forward);base->set_leftmove(f.left);base->set_upmove(f.up);
    base->mutable_viewangles()->set_x(f.pitch);base->mutable_viewangles()->set_y(f.yaw);
    emitted_pitch=base->viewangles()->x();emitted_yaw=base->viewangles()->y();
    if(!duplicate&&!aligning&&(index==0||index%64==0))
        diag::writef(diag::level::info,"[movement recorder] replay cmd=%lld frame=%zu/%zu incoming=(%.3f,%.3f) recorded=(%.3f,%.3f) sent=(%.3f,%.3f) steps=%zu assist_events=%u camera=%d",
            static_cast<long long>(cmd->command_number),index,view.selected->frames.size(),incoming_pitch,incoming_yaw,
            f.pitch,f.yaw,emitted_pitch,emitted_yaw,composed.subticks.size(),f.events,settings::g_movement.m_recorder.camera.value?1:0);
    systems::g_prediction.set_last_applied_yaw(f.yaw);
    if(settings::g_movement.m_recorder.camera.value)systems::g_input.set_view_angles({f.pitch,f.yaw,0.f});
    replay_buttons=f.buttons;
    if(!duplicate){last_command=cmd->command_number;last_replay_index=index;view.cursor=aligning?0:index+1;}
    view.status=aligning?"Aligning to start - press Stop to cancel":"Playing";return true;
}
bool command_replay_early(void* command) {
    auto* cmd=static_cast<systems::input::usercmd*>(command);if(!cmd)return false;
    {
        std::scoped_lock lock(mutex);
        early_command=-1;
        if(view.state!=mode::playing||!view.selected||aligning)return false;
        if(pixel_mask_route!=view.selected.get()) {pixel_mask=pixel_assist_mask(*view.selected);pixel_mask_route=view.selected.get();}
        const bool duplicate=last_command&&cmd->command_number==last_command;
        const auto index=duplicate?last_replay_index:view.cursor;
        if(index>=pixel_mask.size()||!pixel_mask[index])return false;
    }
    if(!command_replay(command))return false;
    std::scoped_lock lock(mutex);
    if(view.state!=mode::playing)return false;
    early_command=cmd->command_number;
    return true;
}
void command_capture(void* command) {
    auto* cmd=static_cast<systems::input::usercmd*>(command);if(!cmd)return;
    std::scoped_lock lock(mutex);
    const bool capturing=view.state==mode::recording&&recording;
    const bool buffering=view.state==mode::idle&&settings::g_movement.m_recorder.enabled.value&&!rendering::g_menu.is_open();
    if(!capturing&&!buffering){recent.clear();return;}
    if(capturing&&cmd->command_number==last_command)return;
    const auto fail=[&](const char* reason){recent.clear();if(capturing)finish_locked(reason);};
    const auto local=systems::g_local.get();const auto& p=systems::g_prediction.pre();const auto current=sample();
    const auto move_type=local.pawn?memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash)):std::nullopt;
    if(!current.alive||current.map.empty()||!move_type||*move_type==cstypes::move_type::noclip||current.gravity<=0.f) {
        fail("Recording stopped: player or movement environment unavailable");return;
    }
    const auto base=cmd->csgo_user_cmd.mutable_base();
    if(!base||!base->viewangles()){fail("Recording stopped: input unavailable");return;}
    if(capturing&&(current.map!=recording->map||std::fabs(current.gravity-recording->gravity)>.1f)) {fail("Recording stopped: movement environment changed");return;}
    frame f;f.position=current.position;f.velocity=current.velocity;f.flags=p.flags;f.duck_amount=current.duck_amount;
    f.impulses={p.last_movement_impulses.x,p.last_movement_impulses.y,p.last_movement_impulses.z};
    f.pitch=base->viewangles()->x();f.yaw=std::remainder(base->viewangles()->y(),360.f);
    f.forward=base->forwardmove();f.left=base->leftmove();f.up=base->upmove();
    f.buttons=cmd->buttons.value&movement_mask;f.changed=cmd->buttons.value_changed&movement_mask;f.scroll=cmd->buttons.value_scroll&movement_mask;
    if(base->subtick_moves_size()<0||base->subtick_moves_size()>32){fail("Recording stopped: invalid subtick count");return;}
    for(int i=0;i<base->subtick_moves_size();++i) {
        const auto s=base->mutable_subtick_moves(i);if(!s){fail("Recording stopped: invalid subtick");return;}
        f.subticks.push_back({s->when(),s->button()&movement_mask,s->pressed(),s->analog_forward_delta(),s->analog_left_delta(),s->pitch_delta(),s->yaw_delta(),s->m_has_bits.bits[0]});
    }
    const auto health=memory::safe_read<int>(local.pawn+SCHEMA("C_BaseEntity","m_iHealth"_hash));
    const bool edge=g_edgebug.active_this_tick(),jump=g_jumpbug.active_this_tick();
    const bool pixel=pixel_events.observe({local.pawn,cmd->command_number,local.team,
        f.position.x,f.position.y,f.position.z,f.velocity.z,current.gravity,!(p.flags&1),g_pixel_surf.active_this_tick()});
    f.events=(edge?edge_attempt:0u)|(jump?jump_attempt:0u)|(g_pixel_surf.contact_confirmed()?pixel_contact:0u)
        |(g_pixel_surf.active_this_tick()?pixel_drive:0u);
    const auto batch=events.observe({local.pawn,cmd->command_number,local.team,health?*health:0,f.position.z,f.velocity.z,
        (p.flags&1)!=0,pixel,edge,jump,(f.buttons&cstypes::command_buttons::in_jump)!=0,current.gravity});
    for(int i=0;i<batch.count;++i)switch(batch.entries[i].kind) {
        case detail::movement_event_kind::edge_bug:f.events|=edge_success;break;
        case detail::movement_event_kind::jump_bug:f.events|=jump_success;break;
        case detail::movement_event_kind::pixel_start:f.events|=pixel_start;break;
        case detail::movement_event_kind::pixel_end:f.events|=pixel_end;break;
    }
    if(!valid_frame(f)) {
        diag::writef(diag::level::info,"[movement recorder] invalid frame cmd=%lld events=%u buttons=%llx/%llx/%llx steps=%zu angles=(%.3f,%.3f) move=(%.3f,%.3f,%.3f) impulses=(%.3f,%.3f,%.3f) duck=%.3f",
            static_cast<long long>(cmd->command_number),f.events,static_cast<unsigned long long>(f.buttons),static_cast<unsigned long long>(f.changed),
            static_cast<unsigned long long>(f.scroll),f.subticks.size(),f.pitch,f.yaw,f.forward,f.left,f.up,f.impulses.x,f.impulses.y,f.impulses.z,f.duck_amount);
        for(const auto& s:f.subticks)diag::writef(diag::level::info,"[movement recorder] invalid frame step when=%.5f button=%llx pressed=%d move=(%.3f,%.3f) angles=(%.3f,%.3f) fields=%u",
            s.when,static_cast<unsigned long long>(s.button),s.pressed?1:0,s.forward,s.left,s.pitch,s.yaw,s.fields);
        fail("Recording stopped: unsupported movement data");return;
    }
    const bool grounded_anchor=*move_type==cstypes::move_type::walk&&(f.flags&1)&&distance(f.velocity,{})<=1.f
        &&(f.duck_amount<0.f||f.duck_amount<=.05f||f.duck_amount>=.95f);
    if(buffering){recent.push(std::move(f),current,local.pawn,cmd->command_number,grounded_anchor);return;}
    if(recording->frames.empty()) {
        const auto prefix=grounded_anchor?0:recent.append_approach(recording->frames,current,local.pawn,cmd->command_number);
        if(prefix) {
            diag::writef(diag::level::info,"[movement recorder] included grounded approach frames=%zu seconds=%.3f command=%lld",
                prefix,static_cast<float>(prefix)*recording->tick_interval,static_cast<long long>(cmd->command_number));
            view.status="Recording movement - included recent grounded approach";
        } else if(!grounded_anchor) {
            // A moving, airborne or mid-crouch first frame can never pass the
            // acquisition gate (2 u / 8 u/s by hand), so the route would be
            // unplayable. Hold the capture until the player is at rest instead.
            if(!awaiting_anchor) {
                awaiting_anchor=true;
                feedback::emit(feedback::kind::notice,"stand still on the ground to start recording");
            }
            view.status="Waiting for a stable grounded start - stand still to begin";
            last_command=cmd->command_number;return;
        }
        awaiting_anchor=false;recent.clear();
    }
    if(!recording->frames.empty()&&distance(f.position,recording->frames.back().position)>128.f) {finish_locked("Recording stopped: player teleported");return;}
    recording->frames.push_back(std::move(f));last_command=cmd->command_number;view.cursor=recording->frames.size();
    view.captured_count=recording->frames.size();view.elapsed_seconds=recording->duration();
    if(!recording_announced)feedback::emit(feedback::kind::started,recording->name);
    if(!recording_announced)diag::writef(diag::level::info,"[movement recorder] first frame captured command=%lld subticks=%zu",
        static_cast<long long>(cmd->command_number),recording->frames.front().subticks.size());
    recording_announced=true;
    if(recording->frames.size()>=max_frames)finish_locked("128 second recording limit reached",activity::idle);
}
namespace {
float ghost_clock() {
    static const auto epoch=std::chrono::steady_clock::now();
    return std::chrono::duration<float>(std::chrono::steady_clock::now()-epoch).count();
}
// One loop is the route plus a one second rest on its final frame.
float ghost_time(const route& r){return std::fmod(ghost_clock(),r.duration()+1.f);}
ghost_pose pose_at(const route& r,float t) {
    const auto& frames=r.frames;const float duration=r.duration();
    const float at=std::clamp(t,0.f,duration)/r.tick_interval;
    const auto i=std::min<std::size_t>(static_cast<std::size_t>(at),frames.size()-1),j=std::min(i+1,frames.size()-1);
    const float k=std::clamp(at-static_cast<float>(i),0.f,1.f);const auto& a=frames[i];const auto& b=frames[j];
    ghost_pose out;
    out.position={a.position.x+(b.position.x-a.position.x)*k,a.position.y+(b.position.y-a.position.y)*k,a.position.z+(b.position.z-a.position.z)*k};
    out.yaw=a.yaw+std::remainder(b.yaw-a.yaw,360.f)*k;out.pitch=a.pitch+(b.pitch-a.pitch)*k;
    out.duck=a.duck_amount>=0.f?a.duck_amount:((a.buttons&cstypes::command_buttons::in_duck)?1.f:0.f);
    out.speed=std::hypot(a.velocity.x,a.velocity.y);out.time=std::min(t,duration);out.finished=t>duration;
    return out;
}
void draw_runner(xdraw::draw_list& draw,float x,float y,xdraw::color tint) {
    // Screen-space vector figure, anchored to a real world-space route start.
    // Fixed geometry keeps the marker legible without loading an SVG per frame.
    for(int i=0;i<8;++i) {
        const float a=static_cast<float>(i)*std::numbers::pi_v<float>/4.f;
        const float b=static_cast<float>(i+1)*std::numbers::pi_v<float>/4.f;
        draw.line(x+3.f+std::cos(a)*2.7f,y-10.f+std::sin(a)*2.7f,
            x+3.f+std::cos(b)*2.7f,y-10.f+std::sin(b)*2.7f,tint,1.6f);
    }
    const auto segment=[&](float ax,float ay,float bx,float by){draw.line(x+ax,y+ay,x+bx,y+by,tint,1.8f);};
    segment(1,-6,-2,1);segment(0,-4,-5,-5);segment(-5,-5,-8,-1);
    segment(0,-4,5,0);segment(5,0,9,-2);
    segment(-2,1,3,5);segment(3,5,7,10);
    segment(-2,1,-5,7);segment(-5,7,-11,7);
}
xdraw::color rgba(float r,float g,float b,float a) {
    const auto c=[](float v){return static_cast<std::uint8_t>(std::clamp(v,0.f,255.f));};
    return {c(r),c(g),c(b),c(a)};
}
// Marker color from settings (or a rainbow cycle), alpha scaled by `alpha`/255.
template<class config>xdraw::color marker_tint(const config& cfg,float alpha) {
    const auto& c=cfg.marker_color.value;
    const float a=static_cast<float>(c.a)*alpha/255.f;
    if(!cfg.marker_rainbow.value)return rgba(static_cast<float>(c.r),static_cast<float>(c.g),static_cast<float>(c.b),a);
    const float t=ghost_clock()*1.6f;
    return rgba(127.5f+127.5f*std::sin(t),127.5f+127.5f*std::sin(t+2.094f),127.5f+127.5f*std::sin(t+4.188f),a);
}
// Floor ring at the start: solid edge, center dot ring, a sweeping pulse and glow.
void draw_start_ring(xdraw::draw_list& draw,vec3 start,float radius,xdraw::color tint,bool ready,bool glow,float now) {
    constexpr int segments=40;
    const auto ring=[&](xdraw::draw_list& target,float r,xdraw::color col,float thickness) {
        const auto point=[&](int n){const float angle=static_cast<float>(n)*2.f*std::numbers::pi_v<float>/segments;
            return systems::g_view.project({start.x+std::cos(angle)*r,start.y+std::sin(angle)*r,start.z+.3f});};
        auto a=point(0);
        for(int i=0;i<segments;++i) {
            const auto b=point(i+1);
            if(systems::g_view.projection_valid(a)&&systems::g_view.projection_valid(b))target.line(a.x,a.y,b.x,b.y,col,thickness);
            a=b;
        }
    };
    const float base_alpha=static_cast<float>(tint.a)*(ready?1.f:.7f);
    const auto faded=[&](float k){return rgba(static_cast<float>(tint.r),static_cast<float>(tint.g),static_cast<float>(tint.b),base_alpha*k);};
    if(glow) {
        const auto& options=settings::g_movement.m_recorder;
        const auto& g=options.marker_glow_color.value;
        const auto glow_tint=options.marker_rainbow.value||ready?faded(.8f):rgba(static_cast<float>(g.r),static_cast<float>(g.g),static_cast<float>(g.b),static_cast<float>(g.a));
        ring(xdraw::get_glow(xdraw::layer::bottom),radius,glow_tint,4.f);
    }
    ring(draw,radius,faded(1.f),ready?2.2f:1.6f);
    ring(draw,radius*.18f,faded(.9f),1.4f);
    const float sweep=std::fmod(now*(ready?.9f:.55f),1.f);
    ring(draw,radius*(.18f+.82f*sweep),faded(.75f*(1.f-sweep)),1.3f);
}
std::string play_key_label(int key) {
    switch(key) {
    case 0:return {};
    case VK_LBUTTON:return "Mouse 1";
    case VK_RBUTTON:return "Mouse 2";
    case VK_MBUTTON:return "Mouse 3";
    case VK_XBUTTON1:return "Mouse 4";
    case VK_XBUTTON2:return "Mouse 5";
    default:break;
    }
    char name[64]{};
    UINT scan=MapVirtualKeyA(static_cast<UINT>(key),MAPVK_VK_TO_VSC);
    if(key==VK_RCONTROL||key==VK_RMENU||key==VK_INSERT||key==VK_DELETE||key==VK_HOME||key==VK_END
        ||key==VK_PRIOR||key==VK_NEXT||key==VK_LEFT||key==VK_RIGHT||key==VK_UP||key==VK_DOWN)scan|=0x100;
    if(scan&&GetKeyNameTextA(static_cast<LONG>(scan<<16),name,static_cast<int>(sizeof(name)))>0)return name;
    std::snprintf(name,sizeof(name),"Key 0x%02X",key);return name;
}
}
namespace {
std::vector<std::string> preview_loads; // At most two in flight.
// Catalog entries past the cache budget keep only their first frame; load the
// full route in the background so it can be previewed on a later frame.
void request_preview_load_locked(const std::string& id) {
    if(std::find(preview_loads.begin(),preview_loads.end(),id)!=preview_loads.end()||preview_loads.size()>=2)return;
    try {
        preview_loads.push_back(id);
        std::thread([id]{
            route loaded;std::string error;bool ok=false;
            try{const auto dir=directory();ok=!dir.empty()&&read_file(dir/(id+".movement.json"),loaded,error)&&loaded.id==id;}catch(...){}
            std::scoped_lock lock(mutex);std::erase(preview_loads,id);
            const auto it=std::find_if(catalog->begin(),catalog->end(),[&](const auto& e){return e.info.id==id;});
            if(ok&&it!=catalog->end()&&!it->data)install_route_locked(std::make_shared<const route>(std::move(loaded)));
        }).detach();
    }catch(...){std::erase(preview_loads,id);}
}
float preview_radius() {
    const auto& cfg=settings::g_movement.m_recorder;
    return cfg.only_nearby.value?std::clamp(cfg.nearby_radius.value,64.f,4096.f):4096.f;
}
// Routes previewed around the player (path + ghost): the route whose start is
// nearest, or with "all routes" every start in range, nearest first.
std::vector<std::shared_ptr<const route>> preview_routes_locked(const vec3& observer) {
    const auto& cfg=settings::g_movement.m_recorder;
    const float radius=preview_radius();
    const std::size_t limit=cfg.ghost_all.value?6:1;
    struct candidate {float d;std::shared_ptr<const route> r;};
    std::vector<candidate> found;
    const auto consider=[&](const std::shared_ptr<const route>& r) {
        if(!r||r->map!=current_map||r->frames.size()<2)return;
        const float d=distance(observer,r->frames.front().position);
        if(std::isfinite(d)&&d<=radius)found.push_back({d,r});
    };
    // The selected copy may be newer than the catalog's (e.g. just recorded).
    consider(view.selected);
    for(const auto& e:*catalog) {
        if(e.info.map!=current_map||e.info.frame_count<2||(view.selected&&e.info.id==view.selected->id))continue;
        if(e.data){consider(e.data);continue;}
        if(e.initial&&!e.initial->frames.empty()&&distance(observer,e.initial->frames.front().position)<=radius)request_preview_load_locked(e.info.id);
    }
    std::sort(found.begin(),found.end(),[](const auto& a,const auto& b){return a.d==b.d?a.r->id<b.r->id:a.d<b.d;});
    if(found.size()>limit)found.resize(limit);
    std::vector<std::shared_ptr<const route>> out;out.reserve(found.size());
    for(auto& c:found)out.push_back(std::move(c.r));
    return out;
}
}
std::size_t ghost_now(const vec3& observer,std::vector<ghost_pose>& out) {
    out.clear();
    const auto& cfg=settings::g_movement.m_recorder;
    if(!cfg.enabled.value||!cfg.ghost.value)return 0;
    std::vector<std::shared_ptr<const route>> routes;
    {
        std::scoped_lock lock(mutex);
        // The caller supplies the live pawn origin: the command-thread sample is
        // invalidated by unavailable() between commands, which hid the ghost.
        if(recording||view.state!=mode::idle)return 0;
        routes=preview_routes_locked(observer);
    }
    for(const auto& r:routes) {
        auto pose=pose_at(*r,ghost_time(*r));pose.route_id=r->id;pose.tick=r->tick_interval;
        out.push_back(std::move(pose));
    }
    return out.size();
}
bool ghost_input_now(const vec3& observer,ghost_input& out) {
    out={};
    std::shared_ptr<const route> r;std::size_t index{};
    {
        std::scoped_lock lock(mutex);
        if(!settings::g_movement.m_recorder.enabled.value||recording)return false;
        if(view.state==mode::playing&&view.selected&&!aligning) {
            r=view.selected;index=view.cursor?view.cursor-1:0;out.playing=true;
        } else if(view.state==mode::idle) {
            const auto routes=preview_routes_locked(observer);
            if(routes.empty())return false;
            r=routes.front();
        } else return false;
    }
    if(!r||r->frames.empty())return false;
    if(!out.playing)index=static_cast<std::size_t>(std::min(ghost_time(*r),r->duration())/r->tick_interval);
    index=std::min(index,r->frames.size()-1);
    const auto& f=r->frames[index];
    out.name=r->name;out.buttons=f.buttons;out.forward=f.forward;out.left=f.left;
    out.speed=std::hypot(f.velocity.x,f.velocity.y);out.time=static_cast<float>(index)*r->tick_interval;out.duration=r->duration();
    // Look back one second for the most recent of each event.
    const auto window=static_cast<std::size_t>(1.f/r->tick_interval);
    for(std::size_t back=0;back<=window&&back<=index;++back) {
        const auto events=r->frames[index-back].events;const float age=static_cast<float>(back)*r->tick_interval;
        if(out.since_edge<0.f&&(events&edge_success))out.since_edge=age;
        if(out.since_jump<0.f&&(events&jump_success))out.since_jump=age;
        if(out.since_pixel<0.f&&(events&pixel_start))out.since_pixel=age;
    }
    return true;
}
void draw_world(xdraw::draw_list& draw) {
    const auto& cfg=settings::g_movement.m_recorder;
    if(!cfg.enabled.value||(!cfg.world.value&&!cfg.path.value)||!systems::g_view.has_camera())return;
    struct path_point {vec3 position;float speed{};std::uint32_t events{};};
    std::vector<std::vector<path_point>> paths;std::optional<vec3> playing_point,sphere_start;
    std::shared_ptr<const catalog_list> starts;nearby_start nearest;std::string map;bool view_state_idle{};
    const float visible_radius=cfg.only_nearby.value?std::clamp(cfg.nearby_radius.value,64.f,4096.f):4096.f;
    const auto camera=systems::g_view.origin();vec3 observer{camera.x,camera.y,camera.z};
    {
        std::scoped_lock lock(mutex);
        if(!catalog_initialized&&!catalog_refreshing)refresh_background_locked();
        if(view.state==mode::playing&&cfg.hide_playing.value)return;
        starts=catalog;map=current_map;nearest=view.nearby;view_state_idle=view.state==mode::idle&&pending==action::none&&!recording;
        if(last_sample.alive&&std::chrono::steady_clock::now()-last_sample_time<std::chrono::seconds(1))observer=last_sample.position;
        // Recording and playback show their own route; otherwise the same
        // nearest (or all nearby) routes the ghost previews.
        std::vector<const route*> sources;std::vector<std::shared_ptr<const route>> previewed;
        if(recording)sources.push_back(recording.get());
        else if(view.state==mode::playing)sources.push_back(view.selected.get());
        else {previewed=preview_routes_locked(observer);for(const auto& r:previewed)sources.push_back(r.get());}
        for(const route* source:sources) {
            if(!source||source->frames.empty()||source->map!=map||(cfg.only_nearby.value&&distance(observer,source->frames.front().position)>visible_radius))continue;
            const auto stride=std::max<std::size_t>(2,(source->frames.size()+511)/512);
            auto& points=paths.emplace_back();points.reserve(513);
            // Events between samples are folded into the next sample so strided
            // paths still mark every jump/edgebug/pixel success.
            std::uint32_t folded{};
            for(std::size_t i=0;i<source->frames.size();++i) {
                const auto& f=source->frames[i];folded|=f.events;
                if(i%stride&&i+1!=source->frames.size())continue;
                points.push_back({f.position,std::hypot(f.velocity.x,f.velocity.y),folded});folded=0;
            }
            if(recording)sphere_start=source->frames.front().position;
            if(view.state==mode::playing&&view.cursor<source->frames.size())playing_point=source->frames[view.cursor].position;
        }
    }
    const auto project=[](vec3 p){return systems::g_view.project({p.x,p.y,p.z});};
    const auto speed_color=[](float speed,std::uint8_t alpha)->xdraw::color {const auto c=speed_rgb(speed);return {c.r,c.g,c.b,alpha};};
    if(cfg.path.value) {
        const int style=std::clamp(cfg.path_style.value,0,2);
        const float width=std::clamp(cfg.path_width.value,.5f,6.f);
        const float now=ghost_clock();
        const auto& custom=cfg.path_color.value;
        for(const auto& points:paths) {
            const float count=static_cast<float>(std::max<std::size_t>(points.size()-1,1));
            // A bright pulse running start -> end, once every ~3 s.
            const float flow=std::fmod(now*.33f,1.f);
            for(std::size_t i=1;i<points.size();++i) {
                const auto a=project(points[i-1].position),b=project(points[i].position);
                if(!systems::g_view.projection_valid(a)||!systems::g_view.projection_valid(b))continue;
                const float t=static_cast<float>(i)/count;
                float boost=0.f;
                if(cfg.path_flow.value){const float d=(t-flow)/.06f;boost=std::exp(-d*d);}
                xdraw::color tint=style==1?rgba(static_cast<float>(custom.r),static_cast<float>(custom.g),static_cast<float>(custom.b),static_cast<float>(custom.a))
                    :style==2?rgba(127.5f+127.5f*std::sin(now*1.2f+t*6.283f),127.5f+127.5f*std::sin(now*1.2f+t*6.283f+2.094f),127.5f+127.5f*std::sin(now*1.2f+t*6.283f+4.188f),200.f)
                    :speed_color(points[i].speed,170);
                tint=rgba(static_cast<float>(tint.r)+(255.f-static_cast<float>(tint.r))*boost*.6f,static_cast<float>(tint.g)+(255.f-static_cast<float>(tint.g))*boost*.6f,
                    static_cast<float>(tint.b)+(255.f-static_cast<float>(tint.b))*boost*.6f,static_cast<float>(tint.a)+(255.f-static_cast<float>(tint.a))*boost);
                if(cfg.path_glow.value)xdraw::get_glow(xdraw::layer::bottom).line(a.x,a.y,b.x,b.y,rgba(static_cast<float>(tint.r),static_cast<float>(tint.g),static_cast<float>(tint.b),static_cast<float>(tint.a)*.8f),width+3.f);
                draw.line(a.x,a.y,b.x,b.y,tint,width+boost*1.4f);
            }
        }
    }
    if(cfg.path.value)for(const auto& points:paths)for(const auto& p:points) {
        if(!(p.events&(edge_success|jump_success|pixel_start)))continue;
        const auto s=project(p.position);if(!systems::g_view.projection_valid(s))continue;
        const xdraw::color tint=(p.events&edge_success)?xdraw::color{246,120,160,240}:(p.events&jump_success)?xdraw::color{250,214,120,240}:xdraw::color{140,220,250,240};
        draw.circle_filled(s.x,s.y,3.2f,tint);
    }
    if(cfg.world.value) {
        struct marker {const catalog_item* item{};float distance{};};
        std::vector<marker> markers;markers.reserve(starts->size());
        for(const auto& e:*starts)if(e.info.map==map&&e.initial&&!e.initial->frames.empty()) {
            const float d=distance(observer,e.initial->frames.front().position);
            if(std::isfinite(d)&&d<=visible_radius)markers.push_back({&e,d});
        }
        std::sort(markers.begin(),markers.end(),[](const auto& a,const auto& b){return a.distance==b.distance?a.item->info.id<b.item->info.id:a.distance<b.distance;});
        const auto key=play_key_label(cfg.play.bind.key);
        const float now=ghost_clock();
        const auto ready_tint=[](float a){return rgba(132.f,235.f,183.f,a);};
        std::size_t rendered=0;bool card_drawn=false;
        for(const auto& marker:markers) {
            if(rendered>=24)break;
            const auto& item=*marker.item;const auto start=item.initial->frames.front().position;
            const bool closest=item.info.id==nearest.id;
            const bool ready=closest&&nearest.eligible;
            const bool near_start=closest&&marker.distance<=std::max(160.f,start_radius()+64.f);
            // Acquisition ring on the floor, drawn even when the marker above it
            // is off screen (looking down at the feet is where it matters).
            if(near_start)draw_start_ring(draw,start,start_radius(),ready?ready_tint(245.f):marker_tint(cfg,235.f),ready,cfg.marker_glow.value,now);
            const auto p=systems::g_view.project_full({start.x,start.y,start.z+28.f});
            if(!p.on_screen||p.w<=0.f)continue;
            ++rendered;
            const auto tint=ready?ready_tint(245.f):marker_tint(cfg,closest?245.f:190.f);
            draw_runner(draw,p.screen.x,p.screen.y,tint);
            if(!near_start) {
                char label[160]{};std::snprintf(label,sizeof(label),"%s  %.1f m",item.info.name.substr(0,36).c_str(),marker.distance*.0254f);
                draw.text(p.screen.x+15.f,p.screen.y-9.f,label,rgba(220.f,222.f,226.f,closest?235.f:190.f));
                continue;
            }
            // Route card, same look as the menu notifications.
            card_drawn=true;
            char info[96]{};std::snprintf(info,sizeof(info),"%.1f s  \xC2\xB7  %.1f m away",item.info.duration,marker.distance*.0254f);
            const auto& first=item.initial->frames.front().position;
            char gap[48]{};std::snprintf(gap,sizeof(gap),"%.0f u to the start",std::hypot(observer.x-first.x,observer.y-first.y));
            const std::string action=ready?(key.empty()?std::string{"Set a Play bind"}:"["+key+"] to play"):
                nearest.reason.empty()?std::string{"Move to the start marker"}:nearest.reason;
            const std::string name=item.info.name.substr(0,40);
            const char* mode=cfg.camera.value?"camera":"silent";
            const float line2=std::max(xdraw::measure_text(info).first,xdraw::measure_text(name).first+xdraw::measure_text(mode).first+18.f);
            const float line3=xdraw::measure_text(action).first+(ready?xdraw::measure_text(gap).first+18.f:0.f);
            const float width=std::clamp(std::max(line2,line3)+24.f,170.f,380.f),height=62.f;
            const float x=p.screen.x+16.f,y=p.screen.y-34.f;
            draw.rect_filled(x-1.f,y-1.f,width+2.f,height+2.f,rgba(255.f,255.f,255.f,16.f),xdraw::corner_radius{4.f});
            draw.rect_filled(x,y,width,height,rgba(10.f,10.f,12.f,240.f),xdraw::corner_radius{3.f});
            draw.rect_filled(x+3.f,y+height-3.f,width-6.f,2.f,tint,xdraw::corner_radius{1.f});
            draw.text(x+12.f,y+8.f,name,rgba(220.f,222.f,226.f,245.f));
            draw.text(x+width-12.f-xdraw::measure_text(mode).first,y+8.f,mode,tint);
            draw.text(x+12.f,y+25.f,info,rgba(150.f,154.f,164.f,230.f));
            draw.text(x+12.f,y+42.f,action,ready?tint:rgba(226.f,204.f,146.f,235.f));
            if(ready)draw.text(x+width-12.f-xdraw::measure_text(gap).first,y+42.f,gap,rgba(150.f,154.f,164.f,230.f));
        }
        // Ready pill near the crosshair when the card is not in view.
        if(nearest.eligible&&!card_drawn&&view_state_idle&&cfg.ready_alert.value) {
            const auto [sw,sh]=xdraw::viewport_size();
            if(sw>0&&sh>0) {
                const std::string text=(key.empty()?std::string{"Set a Play bind"}:"["+key+"] to play")+"  \xC2\xB7  "+nearest.name.substr(0,32);
                const float pulse=.75f+.25f*std::sin(now*4.f);
                const float w=xdraw::measure_text(text).first+34.f,h=26.f;
                const float x=(static_cast<float>(sw)-w)*.5f,y=static_cast<float>(sh)*.62f;
                draw.rect_filled(x-1.f,y-1.f,w+2.f,h+2.f,rgba(132.f,235.f,183.f,60.f*pulse),xdraw::corner_radius{13.f});
                draw.rect_filled(x,y,w,h,rgba(10.f,10.f,12.f,235.f),xdraw::corner_radius{12.f});
                draw.rect_filled(x+11.f,y+10.f,6.f,6.f,ready_tint(255.f*pulse),xdraw::corner_radius{3.f});
                draw.text(x+24.f,y+5.f,text,rgba(220.f,222.f,226.f,245.f));
            }
        }
    }
    if(cfg.world.value&&sphere_start) {
        const auto start=*sphere_start;
        for(int ring=0;ring<3;++ring)for(int i=0;i<32;++i) {
            const auto point=[&](int k){const float a=static_cast<float>(k)*2.f*std::numbers::pi_v<float>/32.f;
                const float x=std::cos(a)*3.f,y=std::sin(a)*3.f;
                return ring==0?vec3{start.x+x,start.y+y,start.z+3.5f}:ring==1?vec3{start.x+x,start.y,start.z+3.5f+y}:vec3{start.x,start.y+x,start.z+3.5f+y};};
            const auto a=project(point(i)),b=project(point(i+1));
            if(systems::g_view.projection_valid(a)&&systems::g_view.projection_valid(b))draw.line(a.x,a.y,b.x,b.y,{176,191,255,235},1.5f);
        }
    }
    if(playing_point) {
        const auto p=project(*playing_point);
        if(systems::g_view.projection_valid(p)){draw.line(p.x-4,p.y,p.x+4,p.y,{132,235,183,240},2.f);draw.line(p.x,p.y-4,p.x,p.y+4,{132,235,183,240},2.f);}
    }
}
#else
void command_begin(void*){}
bool command_replay(void*){return false;}
bool command_replay_early(void*){return false;}
void command_capture(void*){}
void draw_world(xdraw::draw_list&){}
std::size_t ghost_now(const vec3&,std::vector<ghost_pose>& out){out.clear();return 0;}
bool ghost_input_now(const vec3&,ghost_input& out){out={};return false;}
#endif
}
