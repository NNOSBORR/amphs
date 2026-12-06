#include <array>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include "../project/core/systems/movement_trace_layout.hpp"
#include "native_movement_trace.inc"
namespace math {struct vector3 {float x{},y{},z{};};}
namespace systems {
struct tracing {
    struct result {bool all_solid{};float fraction{};};
    struct bbox_collision {math::vector3 mins{},maxs{};};
    struct player_movement_filter {int value{};};
    result trace_player_bbox(const math::vector3&,const math::vector3&,const bbox_collision&,
        const player_movement_filter&,std::uintptr_t) const;
};
bool trace_fn_missing(std::uintptr_t fn,const char*,bool&) {return !fn;}
}
namespace patterns {constexpr int trace_hull=0,trace_hull_context=1;}
std::uintptr_t pattern_values[]{native_target,native_site};
#define PATTERN(x) pattern_values[x]
auto code=native_code;
bool readable=true;
int calls{};
std::uintptr_t seen_context{};
const void *seen_start{},*seen_end{},*seen_bbox{},*seen_filter{};
namespace memory {
template<class T> std::optional<T> safe_read(std::uintptr_t address) {
    assert(address==native_site);
    if(!readable) return {};
    return code;
}
template<class T> T call(std::uintptr_t fn,std::uintptr_t context,systems::tracing::result* result,
    const math::vector3* start,const math::vector3* end,const systems::tracing::bbox_collision* bbox,
    const systems::tracing::player_movement_filter* filter) {
    assert(fn==native_target);++calls;seen_context=context;
    seen_start=start;seen_end=end;seen_bbox=bbox;seen_filter=filter;
    result->fraction=.25f;result->all_solid=false;
}
}
namespace systems {
#ifndef TRACE_BINDING_BODY
#define TRACE_BINDING_BODY "movement_trace_binding.inc"
#endif
#include TRACE_BINDING_BODY
}
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    systems::tracing tracing;
    const math::vector3 start{1,2,3},end{4,5,6};
    const systems::tracing::bbox_collision bbox{};
    const systems::tracing::player_movement_filter filter{};
    constexpr std::uintptr_t services=0x100000;
    auto result=tracing.trace_player_bbox(start,end,bbox,filter,services);
    assert(calls==1 && seen_context==services+native_offset);
    assert(seen_start==&start && seen_end==&end && seen_bbox==&bbox && seen_filter==&filter);
    assert(result.fraction==.25f && !result.all_solid);
    // Reject unavailable or changed layout, wrong target and invalid offsets
    // before calling into the engine with a potentially unrelated object.
    for(int invalid=0;invalid<7;++invalid) {
        code=native_code;readable=true;calls=0;
        pattern_values[0]=native_target;pattern_values[1]=native_site;
        switch(invalid) {
            case 0:pattern_values[0]=0;break;
            case 1:pattern_values[1]=0;break;
            case 2:readable=false;break;
            case 3:code[2]=0x8d;break;
            case 4:code[48]^=1;break;
            case 5:std::memset(code.data()+3,0,4);break;
            case 6:code[3]|=1;break;
        }
        result=tracing.trace_player_bbox(start,end,bbox,filter,services);
        assert(calls==0 && result.all_solid);
    }
    std::cout<<"PASS: production movement trace binding, installed engine context, argument order and fail-closed layout checks\n";
}
