#include <pch/pch.hpp>
#include <cstring>
#include <span>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../pixel_ledge.hpp"
#include "../texture_seam.hpp"
#include "../rn_mesh.hpp"

// Texture Bug v33 (texture_seam.hpp): open seams of the wall's collision
// mesh, read through the trace result (rn_mesh.hpp).
namespace features::movement {
    namespace {
        using namespace detail;
        using namespace detail::rn;
        // RnMesh reading (shape/pose/BVH/triangles): rn_mesh.hpp.
        constexpr int k_max_triangles=512, k_max_shapes=4;

        // ------------------------------------------------------------ stats
        struct seam_stats {
            unsigned cmds{}, rising{}, no_wall{}, shapes{}, ray_shapes{}, not_mesh{}, bad_layout{}, no_pose{}, meshes{};
            unsigned triangles{}, on_wall{}, rows{}, open_rows{}, welded_rows{}, no_seam{}, picks{};
            unsigned radar_rows{}, radar_row_hits{}, radar_sweeps{}, radar_sweep_hits{}, radar_floor{}, welded_trials{}, chain_catches{};
            unsigned approach{}, final_cmds{}, sims{}, ticks{}, catch_runs{}, final_found{}, final_none{}, warm_hits{}, cut{}, catch_slide{}, catch_stuck{};
            unsigned hold_cmds{}, hold_slide{}, hold_found{}, hold_partial{}, hold_none{}, real_catches{}, real_hold_ticks{}, best_hold{};
            unsigned verified{}; float err_xy{}, err_z{}, err_vz{}, err_peak{};
            float us_sum{}, us_peak{};
            char pose_kinds[4]{};
            std::chrono::steady_clock::time_point next{};
        };
        void flush(seam_stats& s) {
            const auto now=std::chrono::steady_clock::now();
            if(now<s.next) return;
            const auto next=now+std::chrono::seconds(5);
            if(!s.cmds) {s.next=next;return;}
            const float v=static_cast<float>(std::max(1u,s.verified));
            diag::writef(diag::level::info,
                "[tb v33] cmds=%u rising=%u no_wall=%u mesh=(shapes=%u,ray=%u,meshes=%u,not_mesh=%u,bad=%u,no_pose=%u,pose=%s)"
                " tris=%u on_wall=%u rows=(all=%u,open=%u,welded_only=%u) radar=(rows=%u,row_hits=%u,sweeps=%u,sweep_hits=%u,floor=%u) no_seam=%u picks=%u welded_trials=%u"
                " approach=%u final=(cmds=%u,sims=%u,ticks=%u,catch_runs=%u,found=%u,none=%u,warm=%u,cut=%u,slide=%u,stuck=%u)"
                " hold=(cmds=%u,slide=%u,found=%u,partial=%u,none=%u) real=(catches=%u,chain=%u,hold_ticks=%u,best=%u)"
                " verify=(n=%u,xy=%.5f,z=%.5f,vz=%.3f,peak=%.5f) us_avg=%.0f us_peak=%.0f",
                s.cmds,s.rising,s.no_wall,s.shapes,s.ray_shapes,s.meshes,s.not_mesh,s.bad_layout,s.no_pose,s.pose_kinds[0] ? s.pose_kinds : "-",
                s.triangles,s.on_wall,s.rows,s.open_rows,s.welded_rows,
                s.radar_rows,s.radar_row_hits,s.radar_sweeps,s.radar_sweep_hits,s.radar_floor,s.no_seam,s.picks,s.welded_trials,
                s.approach,s.final_cmds,s.sims,s.ticks,s.catch_runs,s.final_found,s.final_none,s.warm_hits,s.cut,s.catch_slide,s.catch_stuck,
                s.hold_cmds,s.hold_slide,s.hold_found,s.hold_partial,s.hold_none,s.real_catches,s.chain_catches,s.real_hold_ticks,s.best_hold,
                s.verified,s.err_xy/v,s.err_z/v,s.err_vz/v,s.err_peak,
                s.us_sum/static_cast<float>(std::max(1u,s.cmds-s.rising)),s.us_peak);
            s={};
            s.next=next;
        }

        // ---------------------------------------------------- attempt log
        // [tb attempt N]: one block per approach to a seam, one row per command.
        struct attempt_row {
            std::intptr_t cmd{}; char phase{}; int t{}; float dz{}, gap{}, vn{}, va{}, vz{};
            int slices{}; float into{}, along{}; bool first{};
            float g_pre{}, v_cross{}; int runs{}, catches{};
            char predicted{'-'};
        };
        struct attempt_log {
            unsigned number{};
            bool open{};
            std::uintptr_t pawn{};
            float seam_z{}; seam_vec normal{}; int open_edges{}, welded_edges{}; int radar{};
            float start_vz{}, start_gap{};
            int rows{}, dropped{}, held{}, best_held{};
            bool caught{};
            std::array<attempt_row,48> row{};
            void begin(std::uintptr_t p,float z,seam_vec n,int o,int w,float vz,float gap) {
                *this=attempt_log{number+1,true,p,z,n,o,w,0,vz,gap};
            }
            attempt_row* add() {
                if(!open) return nullptr;
                if(rows<static_cast<int>(row.size())) return &row[rows++];
                ++dropped;return nullptr;
            }
            void end(const char* why) {
                if(!open) return;
                open=false;
                diag::writef(diag::level::info,"[tb attempt %u] end=%s seam_z=%.3f normal=(%.3f,%.3f) edges=(open=%d,welded=%d) radar=%d"
                    " start=(vz=%.1f,gap=%.5f) caught=%d held=%d best_held=%d rows=%d dropped=%d",
                    number,why,seam_z,normal.x,normal.y,open_edges,welded_edges,radar,start_vz,start_gap,caught?1:0,held,best_held,rows,dropped);
                for(int i=0;i<rows;++i) {
                    const auto& r=row[i];
                    diag::writef(diag::level::info,"[tb attempt %u] cmd=%lld %c t=%d dz=%.4f gap=%.5f vn=%.4f va=%.3f vz=%.2f"
                        " in=(k=%d,%s,into=%.4f,along=%.3f) g_pre=%.4f v_cross=%.3f runs=%d catches=%d pred=%c",
                        number,static_cast<long long>(r.cmd),r.phase,r.t,r.dz,r.gap,r.vn,r.va,r.vz,
                        r.slices,r.first ? "first" : "last",r.into,r.along,r.g_pre,r.v_cross,r.runs,r.catches,r.predicted);
                }
            }
        };

        struct seam_memory {
            std::uintptr_t pawn{}; std::intptr_t command{};
            bool valid{};
            float seam_z{}; seam_vec normal{};
            bool has_params{}; float g_pre{seam_pre_gaps[0]}, v_cross{seam_cross_speeds[0]}; bool slide{true}; float prev_vz{};
            int hold_c1{-1}, hold_c2{-1};
            bool holding{}; float hold_z{}; int hold_ticks{}; bool hold_slide{};
            bool predicted{}; systems::prediction::chain_tick expect{};
        };
    }

    bool texture_seam::drive(systems::input::usercmd* cmd,detail::seam_drive& out)
    {
        static seam_stats stats{};
        static attempt_log attempt{};
        static seam_memory memory_state{};
        struct flush_guard { ~flush_guard() { flush(stats); } } flusher{};
        out={};
        if(!cmd) {memory_state={};attempt.end("reset");return false;}
        ++stats.cmds;
        const auto t0=std::chrono::steady_clock::now();
        const auto elapsed=[&] { return std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count(); };
        struct time_guard {
            seam_stats& s; std::chrono::steady_clock::time_point start;
            ~time_guard() {
                const float us=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-start).count();
                s.us_sum+=us; s.us_peak=std::max(s.us_peak,us);
            }
        } timer{stats,t0};

        const auto local=systems::g_local.get();
        const auto& state=systems::g_prediction.pre();
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if(!local.pawn || !base || !base->viewangles()) return false;
        const auto origin=to_seam(state.networked_origin);
        const auto velocity=to_seam(state.networked_velocity);
        if(!finite3(origin) || !finite3(velocity)) return false;
        const bool live=memory_state.valid && memory_state.pawn==local.pawn && cmd->command_number-memory_state.command==1;
        // Verify last command's engine prediction against the real state.
        if(live && memory_state.predicted) {
            const float exy=std::hypot(origin.x-memory_state.expect.origin.x,origin.y-memory_state.expect.origin.y);
            const float ez=std::fabs(origin.z-memory_state.expect.origin.z);
            const float evz=std::fabs(velocity.z-memory_state.expect.velocity.z);
            if(std::isfinite(exy) && std::isfinite(ez) && std::isfinite(evz)) {
                ++stats.verified;stats.err_xy+=exy;stats.err_z+=ez;stats.err_vz+=evz;
                stats.err_peak=std::max(stats.err_peak,std::max(exy,ez));
            }
        }
        memory_state.predicted=false;
        if(!live) {memory_state.holding=false;memory_state.hold_ticks=0;}

        const auto probe=detail::make_contact_probe(local.pawn);
        if(!probe) {attempt.end("probe");memory_state.valid=false;return false;}
        const auto& box=probe->bbox;
        const float ext_x=std::max(-box.mins.x,box.maxs.x),ext_y=std::max(-box.mins.y,box.maxs.y);
        const float view_yaw=base->viewangles()->y();
        const bool duck=(cmd->buttons.value & cstypes::command_buttons::in_duck)!=0;

        // Air stuck signature (checked against the seam height below).
        const float speed_xy=std::hypot(velocity.x,velocity.y);
        // Held on the seam: air stuck (|v_xy| < 1) or sliding like the pixel
        // surf hover (vz -6.2, along speed kept).
        const bool stuck_now=velocity.z<=.5f && velocity.z>=-8.f;
        (void)speed_xy;
        if(velocity.z>.5f) {
            ++stats.rising;memory_state.valid=false;attempt.end("rising");return false;
        }

        // ---- wall: nearest face around the hull (lock direction first)
        auto thin_probe=*probe;
        thin_probe.bbox={{-ledge_thin,-ledge_thin,0.f},{ledge_thin,ledge_thin,ledge_thin}};
        const auto thin_trace=[&](seam_vec a,seam_vec b,face_hit& h)->bool {
            const auto r=thin_probe.trace(to_math(a),to_math(b));
            if(r.all_solid || !std::isfinite(r.fraction) || !(r.fraction<1.f) || r.fraction<0.f) return false;
            const auto n=to_seam(r.normal);
            if(!finite3(n) || std::fabs(n.z)>=ledge_face_flat) return false;
            h.point={a.x+(b.x-a.x)*r.fraction,a.y+(b.y-a.y)*r.fraction,a.z+(b.z-a.z)*r.fraction};
            h.normal=n;
            read_hit_fields(&r,h);
            if(!valid_ptr(h.shape)) {
                // The movement hull trace may not fill the shape: a plain ray
                // along the same path (world + static props) does.
                const auto ray=systems::g_tracing.trace(to_math(a),to_math(b),local.pawn,probe->trace_mask);
                if(!ray.all_solid && std::isfinite(ray.fraction) && ray.fraction<1.f && ray.fraction>=0.f
                    && ray.normal.x*r.normal.x+ray.normal.y*r.normal.y+ray.normal.z*r.normal.z>.98f) {
                    read_hit_fields(&ray,h);
                    h.point={a.x+(b.x-a.x)*ray.fraction,a.y+(b.y-a.y)*ray.fraction,a.z+(b.z-a.z)*ray.fraction};
                    ++stats.ray_shapes;
                }
            }
            return true;
        };
        constexpr float reach=32.f;      // engage from afar: the approach law pulls the hull in
        const float mid_z=origin.z+std::min(36.f,box.maxs.z*.5f);
        std::optional<face_hit> wall{};
        seam_vec wall_dir{};
        const auto try_dir=[&](seam_vec d) {
            const float e=ledge_extent(to_math(d),ext_x,ext_y);
            face_hit h{};
            if(!thin_trace({origin.x,origin.y,mid_z},{origin.x+d.x*(e+reach),origin.y+d.y*(e+reach),mid_z},h)) return;
            const float flat=std::hypot(h.normal.x,h.normal.y);
            if(!(flat>.5f) || -(d.x*h.normal.x+d.y*h.normal.y)/flat<ledge_face_facing) return;
            const float dist=std::hypot(h.point.x-origin.x,h.point.y-origin.y);
            if(!wall || dist<std::hypot(wall->point.x-origin.x,wall->point.y-origin.y)) {wall=h;wall_dir=d;}
        };
        if(live && memory_state.valid) try_dir({-memory_state.normal.x,-memory_state.normal.y,0.f});
        if(!wall) for(int k=0;k<8;++k) {
            const float a=static_cast<float>(k)*(std::numbers::pi_v<float>/4.f);
            try_dir({std::cos(a),std::sin(a),0.f});
        }
        if(!wall) {++stats.no_wall;memory_state.valid=false;attempt.end("no-wall");return false;}
        seam_vec n{wall->normal.x,wall->normal.y,0.f};
        {
            const float flat=std::hypot(n.x,n.y);
            n={n.x/flat,n.y/flat,0.f};
            if(std::fabs(n.x)<1.e-4f) n={0.f,n.y>=0.f ? 1.f : -1.f,0.f};
            else if(std::fabs(n.y)<1.e-4f) n={n.x>=0.f ? 1.f : -1.f,0.f,0.f};
        }
        const seam_vec tangent{-n.y,n.x,0.f};

        // ---- collision meshes along the wall below the feet (seam rows live
        // in the LOWER mesh, usually another shape than the face at mid height)
        std::array<face_hit,k_max_shapes> shapes{};
        int shape_count=0;
        const auto add_shape=[&](const face_hit& h) {
            if(!valid_ptr(h.shape)) return;
            for(int i=0;i<shape_count;++i) if(shapes[i].shape==h.shape) return;
            if(shape_count<k_max_shapes) shapes[shape_count++]=h;
        };
        add_shape(*wall);
        {
            const float e=ledge_extent(to_math(wall_dir),ext_x,ext_y);
            for(const float h:{2.f,-6.f,-20.f,-44.f,-80.f,-128.f}) {
                face_hit fh{};
                const float z=origin.z+h;
                if(thin_trace({origin.x,origin.y,z},{origin.x+wall_dir.x*(e+reach),origin.y+wall_dir.y*(e+reach),z},fh)
                    && fh.normal.x*n.x+fh.normal.y*n.y>.98f*std::hypot(fh.normal.x,fh.normal.y)) add_shape(fh);
            }
        }
        stats.shapes+=static_cast<unsigned>(shape_count);
        const float centre=origin.x*tangent.x+origin.y*tangent.y;
        const float half=ledge_extent(to_math(tangent),ext_x,ext_y);
        // World query box: along the hull +-24, feet+8 .. feet-160, the face +-1.
        float plane_d=0.f;
        bool have_plane=false;
        std::array<seam_triangle,k_max_triangles> tris{};
        int tri_count=0;
        for(int s=0;s<shape_count;++s) {
            mesh_view m{};
            const auto fail=open_mesh(shapes[s].shape,m);
            if(fail==mesh_fail::not_mesh) {++stats.not_mesh;continue;}
            if(fail!=mesh_fail::none) {++stats.bad_layout;continue;}
            float d{};
            const auto pose=find_pose(m,shapes[s],d);
            if(!pose) {++stats.no_pose;continue;}
            ++stats.meshes;
            {
                const char k[2]{pose->kind,0};
                if(!std::strchr(stats.pose_kinds,pose->kind) && std::strlen(stats.pose_kinds)<3) std::strcat(stats.pose_kinds,k);
            }
            if(!have_plane) {plane_d=d;have_plane=true;}
            const float face=plane_d;
            seam_vec lo{},hi{};
            seam_vec wlo{1.e30f,1.e30f,origin.z-seam_max_drop-2.f},whi{-1.e30f,-1.e30f,origin.z+8.f};
            for(const float a:{centre-half-24.f,centre+half+24.f}) for(const float off:{-1.f,1.f}) {
                const float x=n.x*(face+off)+tangent.x*a,y=n.y*(face+off)+tangent.y*a;
                wlo.x=std::min(wlo.x,x);wlo.y=std::min(wlo.y,y);whi.x=std::max(whi.x,x);whi.y=std::max(whi.y,y);
            }
            local_box(*pose,m,wlo,whi,lo,hi);
            query_bvh(m,lo,hi,[&](int t) {
                if(tri_count>=k_max_triangles) return false;
                std::array<seam_vec,3> v{};std::uint8_t open{};
                if(!read_triangle(m,t,v,open)) return true;
                for(auto& x:v) x=to_world(*pose,m,x);
                tris[tri_count++]=seam_triangle{v,open};
                return true;
            });
        }
        if(!have_plane) {memory_state.valid=false;attempt.end("no-mesh");return false;}
        stats.triangles+=static_cast<unsigned>(tri_count);
        const seam_vec plane_point{n.x*plane_d,n.y*plane_d,0.f};
        auto rows=collect_seam_rows(std::span<const seam_triangle>(tris.data(),static_cast<std::size_t>(tri_count)),n,plane_point);
        const auto gap_of=[&](seam_vec o) { return (o.x-plane_point.x)*n.x+(o.y-plane_point.y)*n.y-ledge_extent(to_math(n),ext_x,ext_y); };
        {
            // ---- hull radar (Solace "seam ahead ... sweep meeting the face"):
            // the real hull, moved to gap 0.015 (inside the reject skin), swept
            // down the face. A stop with a +z normal is a seam the engine holds;
            // the same sweep 1 u out must not stop there (that is a floor/ledge).
            constexpr float radar_gap=.015f,control_gap=1.f,radar_depth=96.f;
            const float shift0=-gap_of(origin);
            const auto at=[&](float g,float z) { return seam_vec{origin.x+n.x*(shift0+g),origin.y+n.y*(shift0+g),z}; };
            const auto sweep=[&](seam_vec a,seam_vec b,float& hit_z)->bool {
                const auto r=probe->trace(to_math(a),to_math(b));
                if(r.all_solid || !std::isfinite(r.fraction) || !(r.fraction<1.f) || r.fraction<0.f || !(r.normal.z>=.95f)) return false;
                hit_z=a.z+(b.z-a.z)*r.fraction;
                return true;
            };
            int tested=0;
            for(int r=0;r<rows.count && tested<4;++r) {
                auto& row=rows.rows[r];
                const float above=origin.z-row.z;
                if(row.open>0 || !(above>=1.f/64.f) || above>seam_max_drop) continue;
                ++tested;++stats.radar_rows;
                // The catch needs the hull to ENTER the reject skin in the same
                // move (a sweep parallel to the face is rejected by the SAT):
                // from just outside 0.0273 to just inside, over 2 u of fall.
                float hz{},cz{};
                bool hit=false;
                constexpr std::array<std::array<float,2>,3> lanes{{{.0285f,.0265f},{.029f,.025f},{radar_gap,radar_gap}}};
                for(const auto& lane:lanes)
                    if(sweep(at(lane[0],row.z+1.f),at(lane[1],row.z-1.f),hz) && std::fabs(hz-(row.z+1.f/32.f))<=.1f) {hit=true;break;}
                if(!hit) continue;
                if(sweep(at(control_gap,row.z+1.f),at(control_gap,row.z-1.f),cz) && std::fabs(cz-hz)<.05f) {++stats.radar_floor;continue;}
                row.catches=true;++stats.radar_row_hits;
                if(row.span_count<seam_max_spans) row.spans[row.span_count++]={centre-half,centre+half};
            }
            ++stats.radar_sweeps;
            float hz{},cz{};
            if(sweep(at(radar_gap,origin.z),at(radar_gap,origin.z-radar_depth),hz)) {
                const bool floor=sweep(at(control_gap,origin.z),at(control_gap,origin.z-radar_depth),cz) && std::fabs(cz-hz)<.5f;
                if(floor) ++stats.radar_floor;
                else {++stats.radar_sweep_hits;add_radar_row(rows,hz-1.f/32.f,centre,half);}
            }
        }
        stats.on_wall+=static_cast<unsigned>(rows.on_wall);
        stats.rows+=static_cast<unsigned>(rows.count);
        for(int r=0;r<rows.count;++r) {
            if(rows.rows[r].open>0) ++stats.open_rows;
            else if(rows.rows[r].welded>0) ++stats.welded_rows;
        }
        // A catch observed now: feet at a row + 1/32..1/16 with the fall
        // stopped right after falling (prev vz). Welded rows only hold that one
        // tick (hold probe 10-17 00:4x: every input falls - stuck, the upper
        // wall triangle is no longer rejected), so the chain goes on to the
        // next row below, keeping the along speed.
        if(live && memory_state.prev_vz<-20.f && velocity.z>=-8.f && velocity.z<=.5f) for(int r=0;r<rows.count;++r) {
            const float above=origin.z-rows.rows[r].z;
            if(above>0.f && above<.07f) {++stats.chain_catches;attempt.caught=true;break;}
        }
        memory_state.prev_vz=velocity.z;
        auto pick=pick_seam_row(rows,origin.z,centre,half);
        // No open / radar row: the nearest welded one below the feet - the
        // engine search at the crossing is the judge (in game 10-16 every row
        // was welded). 0.2 above = never the row it is resting on.
        if(!pick) {
            pick=pick_seam_row(rows,origin.z,centre,half,.2f,seam_max_drop,true);
            if(pick) ++stats.welded_trials;
        }
        if(!pick) {++stats.no_seam;memory_state.valid=false;attempt.end("no-open-seam");return false;}
        ++stats.picks;
        const auto& row=rows.rows[pick->row];
        const float seam_z=pick->z;
        const float gap=gap_of(origin);
        const float vn_in=-(velocity.x*n.x+velocity.y*n.y);
        const float va=velocity.x*tangent.x+velocity.y*tangent.y;
        const float dz=origin.z-seam_z;
        // Too far from the face to steer in before the seam (the approach law
        // moves at most seam_approach_limit u/s inward).
        const bool same_seam=live && memory_state.valid && std::fabs(memory_state.seam_z-seam_z)<.05f
            && memory_state.normal.x*n.x+memory_state.normal.y*n.y>.98f;
        if(!same_seam) {
            attempt.end("seam-changed");
            attempt.begin(local.pawn,seam_z,n,row.open,row.welded,velocity.z,gap);
            attempt.radar=row.catches ? 1 : 0;
            memory_state.has_params=false;memory_state.hold_c1=memory_state.hold_c2=-1;
            memory_state.holding=false;memory_state.hold_ticks=0;
        }
        memory_state.pawn=local.pawn;memory_state.command=cmd->command_number;memory_state.valid=true;
        memory_state.seam_z=seam_z;memory_state.normal=n;

        // ---- physics for the law / pulses
        const auto accel_var=CONVAR("sv_airaccelerate");
        const auto speed=memory::safe_read<float>(probe->services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
        if(!accel_var || !speed || !std::isfinite(*speed) || *speed<=0.f) return false;
        const float friction=std::isfinite(state.surface_friction) && state.surface_friction>0.f ? state.surface_friction : 1.f;
        const float accel_tick=accel_var->get<float>()*(*speed)*friction/64.f;
        const float slice_gain=accel_tick/64.f;
        const float gravity=probe->gravity;
        if(!(slice_gain>0.f) || !(gravity>0.f)) return false;

        // Encode a wall-frame input into a simulated / committed tick.
        struct encoded { systems::prediction::chain_input in{}; ledge_single_key key{}; int slices{}; bool first{}; };
        const auto encode=[&](const seam_input& i)->encoded {
            encoded e{};
            e.in.yaw=view_yaw;e.in.duck=duck;e.in.whole_tick=true;
            e.slices=i.slices;e.first=i.first;
            if(i.slices<=0) return e;
            const auto dir=seam_world_dir(n,i);
            e.key=ledge_encode_single_key(to_math(dir),view_yaw);
            if(!e.key.valid) {e.slices=0;return e;}
            e.in.yaw=view_yaw+e.key.yaw_delta;
            if(i.slices>=64) {e.in.forward=e.key.forward;e.in.left=e.key.left;return e;}
            e.in.pulse_button=e.key.button;
            if(i.first) {e.in.pulse_when=0.f;e.in.pulse_release=static_cast<float>(i.slices)/64.f;}
            else e.in.pulse_when=1.f-static_cast<float>(i.slices)/64.f;
            return e;
        };
        // Pulses need 3 subtick steps in the command (simulation and commit).
        bool steps_ok=true;
        while(base->subtick_moves_size()<3) {
            const auto extra=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
            if(!extra) {steps_ok=false;break;}
            extra->set_button(0);extra->set_pressed(false);extra->set_when(1.f);extra->set_yaw_delta(0.f);
            extra->set_analog_forward_delta(0.f);extra->set_analog_left_delta(0.f);
        }
        if(!steps_ok) return false;

        // The law (closed loop) for one simulated / real state.
        const auto law=[&](seam_vec o,seam_vec v,float g_pre,float v_cross,bool slide,int* t_out=nullptr)->seam_input {
            const int t=seam_ticks_to_cross(o.z-seam_z,v.z,gravity);
            if(t_out) *t_out=t;
            const float gp=gap_of(o);
            const float in=-(v.x*n.x+v.y*n.y);
            const float al=v.x*tangent.x+v.y*tangent.y;
            const float target=seam_inward_target(t<0 ? 64 : t,gp,in,g_pre,v_cross);
            if(t==0) return {};
            // Slide (pixel surf on the seam): keep the along speed; air stuck: brake it.
            return seam_pulse_for(in,al,target,slide ? al : 0.f,slice_gain);
        };
        auto* row_log=attempt.add();
        if(row_log) {
            row_log->cmd=cmd->command_number;row_log->dz=dz;row_log->gap=gap;row_log->vn=vn_in;row_log->va=va;row_log->vz=velocity.z;
        }
        seam_input chosen{};
        char phase='A';
        std::optional<systems::prediction::chain_tick> expect{};
        int t_now=-1;

        const bool in_band=dz>=-1.e-3f && dz<=seam_catch_dz_high;
        // At the face (attempts 5/10 at 19:xx: "held" 3 u off the wall at an apex).
        const bool hold_now=stuck_now && in_band && gap<=.1f
            ; // the hover may settle 1/32 higher than the catch (pixel: seam+1/16)
        if(hold_now) {
            // ---- hold: 2-tick lookahead over pulse pairs (warm pair first)
            phase='H';
            ++stats.hold_cmds;
            if(!memory_state.holding) {memory_state.holding=true;memory_state.hold_z=origin.z;}
            ++memory_state.hold_ticks;
            attempt.held=memory_state.hold_ticks;attempt.best_held=std::max(attempt.best_held,attempt.held);
            stats.best_hold=std::max(stats.best_hold,static_cast<unsigned>(memory_state.hold_ticks));
            ++stats.real_hold_ticks;
            if(memory_state.hold_ticks==1) {++stats.real_catches;attempt.caught=true;}
            // Sliding (pixel surf on the seam): full-tick keys in the zero-accel
            // cone / nudges; air stuck (|v_xy| < 1): 1/64 pulses.
            const auto wish_var=CONVAR("sv_air_max_wishspeed");
            const float cap=wish_var ? wish_var->get<float>() : 30.f;
            const bool slide=speed_xy>=cap+1.f;
            if(slide!=memory_state.hold_slide) {memory_state.hold_c1=memory_state.hold_c2=-1;memory_state.hold_slide=slide;}
            if(slide) ++stats.hold_slide;
            struct hold_opt { bool slide{}; seam_hold_option pulse{}; float add{}, side{}; };
            std::array<hold_opt,96> options{};
            int option_count=0;
            if(slide) {
                for(const float add:seam_slide_adds) for(const float side:{-1.f,1.f})
                    options[option_count++]=hold_opt{true,{},add,side};
                options[option_count++]=hold_opt{false,seam_hold_option{0,0.f,1.f,true}};
            } else {
                std::array<seam_hold_option,96> pulses{};
                const int pulse_count=seam_hold_options(pulses);
                for(int i=0;i<pulse_count && option_count<static_cast<int>(options.size());++i) options[option_count++]=hold_opt{false,pulses[i]};
            }
            const auto hold_input=[&](const hold_opt& o,seam_vec v)->std::optional<seam_input> {
                if(!o.slide) return seam_hold_input(o.pulse);
                return seam_slide_input(n,v,cap,o.add,o.side);
            };
            std::array<int,96> order1{};int n1=0;
            if(memory_state.hold_c1>=0) order1[n1++]=memory_state.hold_c1;
            if(memory_state.hold_c2>=0 && memory_state.hold_c2!=memory_state.hold_c1) order1[n1++]=memory_state.hold_c2;
            for(int i=0;i<option_count;++i) if(i!=memory_state.hold_c1 && i!=memory_state.hold_c2) order1[n1++]=i;
            std::array<int,14> order2{};int n2=0;
            if(memory_state.hold_c2>=0) order2[n2++]=memory_state.hold_c2;
            for(int i=0;i<12 && n2<13;++i) if(i!=memory_state.hold_c2) order2[n2++]=i;
            order2[n2++]=option_count-1;    // nothing
            int best_c1=-1,best_c2=-1,partial_c1=-1;
            systems::prediction::chain_tick first_tick{},partial_tick{},tick0{};
            int ticks=0,held_ticks=0,current=-1;
            seam_vec sim_v=velocity;
            std::array<bool,96> dead{};      // c1 that already failed its own tick
            const auto settle_pair=[&](int c) {
                const int a=order1[c/n2];
                if(held_ticks>=2 && best_c1<0) {best_c1=a;best_c2=order2[c%n2];first_tick=tick0;}
                else if(held_ticks>=1 && partial_c1<0) {partial_c1=a;partial_tick=tick0;}
                if(held_ticks==0) dead[static_cast<std::size_t>(a)]=true;
            };
            const int ran=systems::g_prediction.simulate_batch(cmd,local,n1*n2,2,
                [&](int c,int i) {
                    const int a=order1[c/n2],b=order2[c%n2];
                    if(dead[static_cast<std::size_t>(a)]) return systems::prediction::chain_input{std::numeric_limits<float>::quiet_NaN()};
                    const auto in=hold_input(options[i==0 ? a : b],i==0 ? velocity : sim_v);
                    if(!in) return systems::prediction::chain_input{std::numeric_limits<float>::quiet_NaN()};
                    return encode(*in).in;
                },
                [&](int,int i,const systems::prediction::chain_tick& t) {
                    ++ticks;
                    sim_v=to_seam(t.velocity);
                    const bool held=(t.flags & cstypes::entity_flags::on_ground)==0 && t.origin.z-seam_z>=-1.e-3f && t.origin.z-seam_z<=seam_catch_dz_high
                        && t.velocity.z>=-8.f && t.velocity.z<=.5f;
                    if(held) {++held_ticks;if(i==0) tick0=t;}
                    return held;
                },
                [&](int c) {
                    if(current>=0 && !dead[static_cast<std::size_t>(order1[current/n2])]) settle_pair(current);
                    if(best_c1>=0) return false;
                    if(ticks>=ledge_tick_budget || elapsed()>=ledge_time_budget_us) {++stats.cut;return false;}
                    held_ticks=0;current=c;
                    return true;
                });
            if(ran>0 && best_c1<0 && current>=0 && !dead[static_cast<std::size_t>(order1[current/n2])]) settle_pair(current);
            stats.sims+=static_cast<unsigned>(std::max(ran,0));stats.ticks+=static_cast<unsigned>(ticks);
            if(row_log) row_log->runs=std::max(ran,0);
            if(best_c1>=0) {
                ++stats.hold_found;
                chosen=hold_input(options[best_c1],velocity).value_or(seam_input{});
                memory_state.hold_c1=best_c1;memory_state.hold_c2=best_c2;
                expect=first_tick;
                if(row_log) row_log->predicted='H';
            } else if(partial_c1>=0) {
                ++stats.hold_partial;
                chosen=hold_input(options[partial_c1],velocity).value_or(seam_input{});
                memory_state.hold_c1=partial_c1;
                expect=partial_tick;
                if(row_log) row_log->predicted='h';
            } else {
                ++stats.hold_none;
                memory_state.holding=false;
                if(row_log) {row_log->phase='H';row_log->predicted='x';}
                // [tb hold probe N]: what one tick of each kind of input does
                // from the caught state (in game 10-16 23:1x nothing held a
                // single tick while the simulator holds 60+).
                static unsigned probe_dumps{};
                if(probe_dumps<40) {
                    ++probe_dumps;
                    struct probe { bool first{}; int k{}; float psi{}; };
                    std::array<probe,25> probes{};
                    int pc=0;
                    for(const bool first:{true,false}) for(const int k:{1,4,16,64}) for(const float psi:{1.f,10.f,90.f})
                        if(!(k==64 && !first)) probes[pc++]={first,k,psi};
                    probes[pc++]={true,0,0.f};
                    std::array<systems::prediction::chain_tick,25> res{};
                    std::array<bool,25> got{};
                    const int pr=systems::g_prediction.simulate_batch(cmd,local,pc,1,
                        [&](int c,int) {
                            const auto& p=probes[c];
                            if(p.k<=0) return encode(seam_input{}).in;
                            const float r=p.psi*(std::numbers::pi_v<float>/180.f);
                            return encode(seam_input{p.k,std::sin(r),std::cos(r),p.first}).in;
                        },
                        [&](int c,int,const systems::prediction::chain_tick& t) { res[c]=t;got[c]=true;return false; },
                        [&](int) { return true; });
                    diag::writef(diag::level::info,"[tb hold probe %u] from dz=%.5f gap=%.5f v=(%.3f,%.3f,%.3f) steps=%d ran=%d",
                        attempt.number,dz,gap,velocity.x,velocity.y,velocity.z,base->subtick_moves_size(),pr);
                    for(int c=0;c<pc;++c) {
                        if(!got[c]) continue;
                        const auto o=to_seam(res[c].origin),v=to_seam(res[c].velocity);
                        diag::writef(diag::level::info,"[tb hold probe %u] %s k=%d psi=%.0f -> dz=%.5f vz=%.3f vxy=%.3f gap=%.5f gnd=%d",
                            attempt.number,probes[c].first ? "first" : "last",probes[c].k,probes[c].psi,o.z-seam_z,v.z,
                            std::hypot(v.x,v.y),gap_of(o),(res[c].flags & cstypes::entity_flags::on_ground)!=0 ? 1 : 0);
                    }
                }
                attempt.end("hold-lost");
                return false;
            }
        } else {
            if(dz<0.f) {memory_state.valid=false;attempt.end(attempt.caught ? "fell" : "missed");return false;}
            memory_state.holding=false;memory_state.hold_ticks=0;
            const int t=seam_ticks_to_cross(dz,velocity.z,gravity);
            t_now=t;
            if(t<0) {attempt.end("no-crossing");return false;}
            // Out of reach: the law caps the inward speed; (t-1) ticks at
            // seam_approach_limit must cover the gap.
            if(gap>seam_approach_limit*static_cast<float>(std::max(t-1,1))/64.f+1.f) {
                if(row_log) {row_log->phase='R';row_log->t=t;}
                memory_state.valid=false;attempt.end("out-of-reach");return false;
            }
            float g_pre=memory_state.has_params ? memory_state.g_pre : seam_pre_gaps[0];
            float v_cross=memory_state.has_params ? memory_state.v_cross : seam_cross_speeds[0];
            if(t>=1 && t<=seam_final_ticks) {
                // ---- final: engine search over (g_pre, v_cross), closed loop.
                phase='F';
                ++stats.final_cmds;
                struct cand { float g{}, v{}; bool slide{}; };
                std::array<cand,1+2*seam_pre_gaps.size()*seam_cross_speeds.size()+24> cands{};
                int count=0;
                if(memory_state.has_params) cands[count++]={g_pre,v_cross,memory_state.slide};
                for(const bool sl:{true,false}) for(const float g:seam_pre_gaps) for(const float v:seam_cross_speeds) cands[count++]={g,v,sl};
                std::array<bool,cands.size()> caught{};
                std::array<systems::prediction::chain_tick,cands.size()> firsts{};
                seam_vec last_o=origin,last_v=velocity;
                seam_tracker tracker{};
                int ticks=0,processed=0,catches=0;
                int refine_from=-1;
                const auto settle=[&](int c) {
                    caught[c]=tracker.catch_tick>=0;
                    if(caught[c]) ++catches;
                    processed=c+1;
                };
                const int ran=systems::g_prediction.simulate_batch(cmd,local,static_cast<int>(cands.size()),t+1,
                    [&](int c,int i) {
                        const auto s_o=i==0 ? origin : last_o;
                        const auto s_v=i==0 ? velocity : last_v;
                        return encode(law(s_o,s_v,cands[c].g,cands[c].v,cands[c].slide)).in;
                    },
                    [&](int c,int i,const systems::prediction::chain_tick& tk) {
                        ++ticks;
                        if(i==0) firsts[c]=tk;
                        last_o=to_seam(tk.origin);last_v=to_seam(tk.velocity);
                        const bool go=tracker.feed(i,last_o,last_v,(tk.flags & cstypes::entity_flags::on_ground)!=0);
                        return go && tracker.catch_tick<0;
                    },
                    [&](int c) {
                        if(c>0) settle(c-1);
                        // Warm candidate still catches: keep it.
                        if(c==1 && memory_state.has_params && caught[0]) {++stats.warm_hits;return false;}
                        if(c>=count) {
                            // Refine: bisect the catching interval of the first
                            // g_pre that caught (v between a catch and its
                            // neighbours on the grid).
                            if(refine_from<0) {
                                int first=-1;
                                for(int k=0;k<count;++k) if(caught[k]) {first=k;break;}
                                if(first<0) return false;
                                refine_from=first;
                                const float g=cands[first].g;
                                const bool sl=cands[first].slide;
                                float lo=cands[first].v,hi=cands[first].v,below=0.f,above=1.f;
                                for(int k=0;k<count;++k) if(cands[k].g==g && cands[k].slide==sl) {
                                    if(caught[k]) {lo=std::min(lo,cands[k].v);hi=std::max(hi,cands[k].v);}
                                }
                                for(int k=0;k<count;++k) if(cands[k].g==g && cands[k].slide==sl && !caught[k]) {
                                    if(cands[k].v<lo) below=std::max(below,cands[k].v);
                                    if(cands[k].v>hi) above=std::min(above,cands[k].v);
                                }
                                // Queue: midpoints toward the misses, then the centre.
                                int q=count;
                                for(int s=1;s<=3 && q+2<static_cast<int>(cands.size());++s) {
                                    const float f=static_cast<float>(s)/4.f;
                                    cands[q++]={g,lo-(lo-below)*f,sl};
                                    cands[q++]={g,hi+(above-hi)*f,sl};
                                }
                                count=q;
                                if(c>=count) return false;
                            } else return false;
                        }
                        if(ticks>=ledge_tick_budget || elapsed()>=ledge_time_budget_us) {++stats.cut;return false;}
                        tracker=seam_tracker{seam_z,velocity.z};
                        last_o=origin;last_v=velocity;
                        return true;
                    });
                if(ran>processed) settle(ran-1);
                stats.sims+=static_cast<unsigned>(std::max(ran,0));stats.ticks+=static_cast<unsigned>(ticks);
                stats.catch_runs+=static_cast<unsigned>(catches);
                if(row_log) {row_log->runs=std::max(ran,0);row_log->catches=catches;}
                // Pick: the centre of the catching v range of the chosen g_pre.
                int best=-1;
                if(catches>0) {
                    if(caught[0] && memory_state.has_params) best=0;
                    else {
                        float g=0.f;bool have=false,sl=false;float lo=0.f,hi=0.f;
                        for(int k=0;k<processed;++k) if(caught[k]) {
                            if(!have) {g=cands[k].g;sl=cands[k].slide;lo=hi=cands[k].v;have=true;}
                            else if(cands[k].g==g && cands[k].slide==sl) {lo=std::min(lo,cands[k].v);hi=std::max(hi,cands[k].v);}
                        }
                        const float mid=(lo+hi)*.5f;
                        for(int k=0;k<processed;++k) if(caught[k] && cands[k].g==g && cands[k].slide==sl
                            && (best<0 || std::fabs(cands[k].v-mid)<std::fabs(cands[best].v-mid))) best=k;
                    }
                }
                if(best>=0) {
                    ++stats.final_found;
                    g_pre=cands[best].g;v_cross=cands[best].v;
                    memory_state.has_params=true;memory_state.g_pre=g_pre;memory_state.v_cross=v_cross;memory_state.slide=cands[best].slide;
                    if(cands[best].slide) ++stats.catch_slide; else ++stats.catch_stuck;
                    expect=firsts[best];
                    if(row_log) row_log->predicted='C';
                } else {
                    ++stats.final_none;
                    if(row_log) row_log->predicted='-';
                }
            } else ++stats.approach;
            // Slide first (the user wants to go forward): no catch holds on a
            // welded seam either way, so the chain keeps the along speed.
            chosen=law(origin,velocity,g_pre,v_cross,memory_state.has_params ? memory_state.slide : true,&t_now);
            if(row_log) {row_log->g_pre=g_pre;row_log->v_cross=v_cross;}
        }
        if(row_log) {
            row_log->phase=phase;row_log->t=t_now;row_log->slices=chosen.slices;row_log->into=chosen.into;
            row_log->along=chosen.along;row_log->first=chosen.first;
        }
        // A catch observed now (the previous command's crossing).

        // ---- commit (same layout the simulation used)
        const auto e=encode(chosen);
        const auto angles=base->mutable_viewangles();
        if(!angles) return false;
        const int steps=base->subtick_moves_size();
        constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        const auto replaced=movement_buttons | cstypes::command_buttons::in_jump;
        for(int i=0;i<steps;++i) {
            const auto s=base->mutable_subtick_moves(i);
            if(!s) return false;
            s->set_analog_forward_delta(0.f);s->set_analog_left_delta(0.f);s->set_yaw_delta(0.f);s->set_pitch_delta(0.f);
            if(i<3) {s->set_button(0);s->set_pressed(false);} else s->set_button(s->button() & ~replaced);
            s->set_when(i==0 ? 0.f : 1.f);
        }
        const auto impulses=state.last_movement_impulses;
        std::uintptr_t wanted=0,changed=0;
        if(e.slices>=64) {
            base->mutable_subtick_moves(0)->set_analog_forward_delta(e.key.forward-impulses.x);
            base->mutable_subtick_moves(0)->set_analog_left_delta(e.key.left-impulses.y);
            base->set_forwardmove(e.key.forward);base->set_leftmove(e.key.left);
            wanted=static_cast<std::uintptr_t>(e.key.button);
        } else {
            base->mutable_subtick_moves(0)->set_analog_forward_delta(0.f-impulses.x);
            base->mutable_subtick_moves(0)->set_analog_left_delta(0.f-impulses.y);
            base->set_forwardmove(0.f);base->set_leftmove(0.f);
            if(e.slices>0) {
                const float slice=static_cast<float>(e.slices)/64.f;
                if(e.first) {
                    base->mutable_subtick_moves(0)->set_button(e.key.button);base->mutable_subtick_moves(0)->set_pressed(true);
                    base->mutable_subtick_moves(1)->set_button(e.key.button);base->mutable_subtick_moves(1)->set_pressed(false);
                    base->mutable_subtick_moves(1)->set_when(slice);
                } else {
                    base->mutable_subtick_moves(1)->set_button(e.key.button);base->mutable_subtick_moves(1)->set_pressed(true);
                    base->mutable_subtick_moves(1)->set_when(1.f-slice);
                    base->mutable_subtick_moves(2)->set_button(e.key.button);base->mutable_subtick_moves(2)->set_pressed(false);
                }
                changed=static_cast<std::uintptr_t>(e.key.button);
            }
        }
        angles->set_x(std::clamp(angles->x(),-89.f,89.f));
        angles->set_y(std::remainder(e.in.yaw,360.f));
        angles->set_z(0.f);
        if(expect) {memory_state.predicted=true;memory_state.expect=*expect;}
        out.drove=true;out.replaced=replaced;out.wanted=wanted;out.changed=changed;
        out.normal=n;out.gap=gap;out.seam_z=seam_z;out.phase=phase;
        out.reason=phase=='H' ? "tb-seam-hold" : phase=='F' ? "tb-seam-final" : "tb-seam-approach";
        return true;
    }
}
