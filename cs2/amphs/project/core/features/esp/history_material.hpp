#pragma once
#include <string>
#include <string_view>

namespace features::esp::detail {
    // Keep shader, texture, blending and depth TEST exactly as selected. Only
    // depth writes/prepass must be disabled for poses drawn behind the live model.
    inline std::string history_material(std::string kv) {
        for(const std::string_view flag:{"F_DISABLE_Z_WRITE","F_DISABLE_Z_PREPASS"}) {
            const auto at=kv.find(flag);
            if(at!=std::string::npos) {
                const auto equals=kv.find('=',at+flag.size());
                const auto value=equals==std::string::npos?equals:kv.find_first_not_of(" \t",equals+1);
                if(value!=std::string::npos) kv.replace(value,1,"1");
            } else {
                const auto close=kv.rfind('}');
                if(close!=std::string::npos) kv.insert(close,std::string(flag)+" = 1\n");
            }
        }
        return kv;
    }
}
