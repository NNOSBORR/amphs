#include <pch/pch.hpp>
#include <core/features/features.hpp>
#include <core/features/preview/attachment_drag.hpp>
#include <core/features/preview/progress.hpp>
#include <iostream>
#include <core/features/changer/loadout.hpp>
namespace menu_editor_test {
int team=3;
int active_loadout_team() { return team; }
features::changer::loadout::snapshot game_loadout{};
features::preview::attachment_drag::draft<settings::changer::applied_skin> cosmetic_draft{};
#include "editor_draft_body.inc"
}


namespace features::preview {
placement_result fixture_placement;
placement_result get_placement() { return fixture_placement; }
void set_placement_seed(float,float,float) {}
void set_placement_pick(float,float,bool) {}
}
namespace charm_test {
namespace preview=features::preview;
int native_place_kind{},native_place_slot{-1},native_place_team{};
std::int16_t native_place_def{};
bool native_place_armed{},native_place_dragging{};
float native_place_seen[4]{};
std::chrono::steady_clock::time_point native_place_heartbeat;
settings::changer::applied_sticker native_place_anchor;
settings::changer::applied_keychain native_place_anchor_kc;
struct { std::int16_t selected_def{9}; } loadout_ui;
int active_loadout_team() {return 3;}
struct { bool find_keychain(int id) {return id==12;} } g_econ_item_system;
#include "charm_placement_body.inc"
}

static void require(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
static bool approximately(float a, float b) { return std::abs(a-b) < .0001f; }

int main() {
    namespace drag = features::preview::attachment_drag;
    using skin = settings::changer::applied_skin;

    {
        using namespace charm_test;
        skin edited{}; edited.keychain={true,12,42,0.f,0.f,0.f};
        auto& result=features::preview::fixture_placement;
        result={true,true,0,15.338f,1.242f,11.264f,0.f,0.f}; // actual scope pick in P27456
        native_place_session(2,0,edited);
        require(edited.keychain.offset_x==0.f,"Opening placement must reject stale results");
        native_place_armed=true;
        for (const auto position : {drag::delta{15.283f,1.240f,11.266f}, drag::delta{32.5f,-1.4f,4.1f},
                drag::delta{-17.5f,12.5f,-11.5f}}) {
            result.offset_x=position.x;result.offset_y=position.y;result.offset_z=position.z;
            native_place_dragging=true;
            native_place_session(2,0,edited);
            require(edited.keychain.offset_x==position.x && edited.keychain.offset_y==position.y
                && edited.keychain.offset_z==position.z,"Native charm position was clipped at a former slider boundary");
            native_place_dragging=false;
            native_place_session(2,0,edited);
            require(native_place_anchor_kc==edited.keychain,"Release must rebuild from the complete final position");
            auto queued=edited;
            require(validate_charm(queued) && queued==edited,"Add item changed the final charm position");
            // Exercise the actual preview protobuf writer and decode independently.
            preview::keychain charm{true,12,42,position.x,position.y,position.z};
            proto_writer writer;add_keychain(writer,charm);auto bytes=writer.take();
            std::size_t cursor=0;
            auto varint=[&]() {std::uint64_t n=0;unsigned shift=0;std::uint8_t b;
                do {require(cursor<bytes.size(),"Truncated proto");b=bytes[cursor++];n|=std::uint64_t(b&127)<<shift;shift+=7;} while(b&128);return n;};
            require(varint()==162,"Wrong preview keychain field");auto size=varint();
            require(cursor+size==bytes.size(),"Invalid keychain payload size");
            float xyz[3]{};
            while(cursor<bytes.size()) {
                auto tag=varint();
                if ((tag&7)==0) {varint();continue;}
                require((tag&7)==5 && cursor+4<=bytes.size(),"Unexpected keychain wire type");
                std::uint32_t b=0;for(unsigned i=0;i<4;++i)b|=std::uint32_t(bytes[cursor++])<<(8*i);
                if ((tag>>3)>=7 && (tag>>3)<=9)xyz[(tag>>3)-7]=std::bit_cast<float>(b);
            }
            require(xyz[0]==position.x && xyz[1]==position.y && xyz[2]==position.z,"Preview serialized a different attachment position");
        }
        const auto saved=edited;
        result.offset_x=std::numeric_limits<float>::quiet_NaN();
        native_place_session(2,0,edited);
        require(edited==saved,"Invalid native sample changed the charm");
        for(float bad : {std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
            auto invalid=saved;invalid.keychain.offset_z=bad;
            require(!validate_charm(invalid),"Add item accepted a nonfinite position");
        }
    }
    skin live{};
    live.paint_kit_id = 84;
    live.keychain = {true, 12, 42, 0.f, 0.f, 0.f};
    live.stickers[2] = {true, 10, .1f, 1.f, 0.f, 0.f, 0.f};
    const auto original = live;
    {
        using namespace menu_editor_test;
        auto& committed = settings::g_changer.skins.for_team(3);
        committed[4] = original;
        editor_team = 3; editor_active = true; editor_skins = committed;
        skin_edit(4).paint_kit_id = 174;
        skin_edit(4).custom_colors = true;
        skin_edit(4).colors[0] = 0xff0000ff;
        cosmetic_draft.begin(skin_view(4),4,3);
        cosmetic_draft.value.keychain.offset_x = 3.f;
        finish_cosmetic_edit();
        require(skin_view(4).keychain.offset_x==3.f, "Released charm drag must reach the Add item draft");
        require(committed.at(4)==original, "Clicks, colors and released drags must not change the equipped item");
        const auto submitted = skin_view(4); // Add item receives a snapshot.
        skin_edit(4).paint_kit_id = 84;
        require(submitted.paint_kit_id==174 && submitted.keychain.offset_x==3.f, "Queued Add item must retain its selected paint and final charm position");
        editor_active=false; editor_skins.clear();
        require(skin_view(4)==original, "Back/close must restore the committed loadout");
        team=2;
        require(!skin_map().contains(4), "CT preview changes must never leak to T");
        team=3; committed.clear();
    }
    drag::pointer_tracker pointer;
    pointer.begin(10.f,20.f);
    auto move=pointer.consume(12.f,25.f);
    require(move.x==2.f && move.y==5.f,"Pointer begins without jumping");
    move=pointer.consume(80.f,90.f);
    require(move.x==68.f && move.y==65.f,"Skipped render samples retain the entire mouse motion");
    move=pointer.consume(82.f,91.f);
    require(move.x==2.f && move.y==1.f,"Release consumes the last movement");
    move=pointer.consume(82.f,91.f);
    require(move.x==0.f && move.y==0.f,"Stationary cursor never reapplies a displacement");
    drag::draft<skin> draft;
    draft.begin(live, 4, 3);
    require(!draft.changed(), "Opening the editor must not create an override");
    require(draft.matches(4,3) && !draft.matches(4,2) && !draft.matches(9,3), "Draft must belong to exactly one team and weapon");

    // Five seconds of mouse movement: preview consumes draft samples while the
    // equipped weapon sees no cosmetic changes and therefore needs no rebuild.
    namespace progress = features::preview::progress;
    using namespace std::chrono_literals;
    auto start = progress::clock::time_point{1s}, sample_start = start;
    bool in_flight = false;
    unsigned samples = 0;
    for (int frame=0; frame<300; ++frame) {
        const auto d = drag::texture_delta(.25f, -.1f, 210.f, 200.f, 1.f, 1.f);
        draft.value.stickers[2].offset_x += d.x;
        const auto c = drag::charm_delta(d, 0.f, 0.f, false);
        draft.value.keychain.offset_x += c.x;
        draft.value.keychain.offset_z += c.z;
        const auto now = start + frame * 16ms;
        if (in_flight && now - sample_start >= 600ms) in_flight = false;
        if (!progress::coalesce_edit(in_flight, sample_start, now)) {
            ++samples; sample_start = now; in_flight = true;
            require(draft.value != live, "Preview must consume the edited state before release");
        }
        require(live == original, "Dragging must not repeatedly reapply a live charm");
    }
    require(samples > 5, "Continuous input must not starve completed preview samples");
    require(draft.can_commit(live), "Release must commit the final position");
    live = draft.value;
    require(!draft.can_commit(live), "The same edit must not commit twice");
    require(live.paint_kit_id == original.paint_kit_id && live.keychain.seed == original.keychain.seed &&
            live.stickers[0] == original.stickers[0], "Placement must preserve skin, seed and other slots");

    draft.begin(original, 4, 3);
    draft.value.keychain.offset_x = 2.f;
    live = original; live.paint_kit_id = 999;
    require(!draft.can_commit(live), "Inventory/profile changes must win over stale drag state");
    auto normal = drag::texture_delta(21.f,20.f,210.f,200.f,1.f,1.f);
    auto zoom = drag::texture_delta(21.f,20.f,210.f,200.f,.5f,.5f);
    require(approximately(normal.x,2.f*zoom.x) && approximately(normal.y,2.f*zoom.y), "Zoom must provide finer positioning");
    require(approximately(drag::texture_delta(21,20,210,200,.25f,1).x,.025f), "Aspect crop must scale horizontal motion");
    auto c = drag::charm_delta(normal,0,0,false);
    require(approximately(c.x,2) && approximately(c.y,0) && approximately(c.z,-2), "Charm movement must use X/Z in the side view");
    c = drag::charm_delta(normal,0,0,true);
    require(approximately(c.x,0) && approximately(c.y,-2) && approximately(c.z,0), "Ctrl drag must change only depth in the side view");
    c = drag::charm_delta({.1f,0,0},90,0,false);
    require(approximately(c.x,0) && approximately(c.y,-2), "Rotated camera must transform charm movement");
    require(approximately(drag::texture_delta(10,10,0,0,1,1).x,0), "Collapsed previews cannot produce invalid offsets");
    std::cout << "PASS: isolated live edits, continuous preview sampling, team identity, zoom and charm axes\n";
}
