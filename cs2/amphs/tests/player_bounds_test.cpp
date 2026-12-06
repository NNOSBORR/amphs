#include "../project/core/features/esp/player_bounds.hpp"
#include <cstdlib>
#include <iostream>
#include <limits>

using namespace features::esp;
static void check(bool pass, const char* why) {
    if (!pass) { std::cerr << why << '\n'; std::exit(1); }
}
int main() {
    using item_geometry::vec3;
    using item_geometry::matrix;
    const matrix ortho{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const vec3 lo{-0.2f,-0.4f,-0.1f}, hi{0.2f,0.4f,0.1f};
    auto box=player_bounds::project(lo,hi,{},ortho,1000,1000);
    check(box.valid && std::abs(box.left-400)<.01f && std::abs(box.bottom-700)<.01f,"Normal box changed");
    // Partial box with a true corner beyond the former -384 clamp. Its center
    // and border endpoints must remain attached to the actual projection.
    const vec3 large_lo{-2,-1,-.1f}, large_hi{0,1,.1f};
    box=player_bounds::project(large_lo,large_hi,{},ortho,1000,1000);
    check(box.valid && box.left==-500 && box.right==500,"Partial box was clamped into an artificial corner");
    check((box.left+box.right)*.5f==0,"Partial box label anchor shifted");
    for(vec3 origin:{vec3{-4,0,0},vec3{4,0,0},vec3{0,-4,0},vec3{0,4,0}})
        check(!player_bounds::project(lo,hi,origin,ortho,1000,1000).valid,"Fully off-screen box accepted");
    check(!player_bounds::project({-3,-1,-1},{-1,1,1},{},ortho,1000,1000).valid,"Zero viewport overlap accepted");
    auto perspective=ortho; perspective[3]={0,0,1,0};
    check(!player_bounds::project(lo,hi,{},perspective,1000,1000).valid,"Eye-plane crossing accepted");
    check(!player_bounds::project(lo,hi,{0,0,-1},perspective,1000,1000).valid,"Behind-camera box accepted");
    check(!player_bounds::project(lo,hi,{0,0,.101f},perspective,1000,1000).valid,"Near-singular box accepted");
    check(!player_bounds::project({-10,-10,-1},{10,10,1},{},ortho,1000,1000).valid,"Excessive geometry accepted");
    check(!player_bounds::project(hi,lo,{},ortho,1000,1000).valid,"Reversed bounds accepted");
    check(!player_bounds::project(lo,lo,{},ortho,1000,1000).valid,"Degenerate hull accepted");
    const auto nan=std::numeric_limits<float>::quiet_NaN();
    check(!player_bounds::project(lo,hi,{nan,0,0},ortho,1000,1000).valid,"Invalid origin accepted");
    auto bad=ortho; bad[0][0]=nan;
    check(!player_bounds::project(lo,hi,{},bad,1000,1000).valid,"Invalid matrix accepted");
    check(!player_bounds::project(lo,hi,{},ortho,nan,1000).valid,"Invalid viewport accepted");
    check(!player_bounds::project(lo,hi,{},ortho,0,1000).valid,"Empty viewport accepted");
    // Camera sweep through left/right edges: accepted boxes must match the raw
    // projection, without a sticky corner at the old clamp boundary.
    unsigned accepted=0, rejected=0;
    for(int i=-400;i<=400;++i) {
        auto frame=perspective; frame[0][3]=i*.01f;
        box=player_bounds::project(lo,hi,{0,0,2},frame,1000,1000);
        const auto raw=item_geometry::project(lo,hi,{0,0,2},{},frame,1000,1000);
        if(!box.valid) { ++rejected; continue; }
        ++accepted;
        check(box.left==raw.left && box.right==raw.right && box.top==raw.top && box.bottom==raw.bottom,
            "Camera sweep relocated a border");
    }
    check(accepted>0 && rejected>0,"Sweep did not cover viewport transitions");
    std::cout << "PASS: player bounds, unclamped anchors, 801 camera positions, near-plane and invalid-input rejection\n";
}
