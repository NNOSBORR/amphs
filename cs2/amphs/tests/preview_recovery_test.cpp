#include <pch/pch.hpp>
#include <core/features/changer/cosmetic_match.hpp>
#include <core/features/preview/progress.hpp>
#include <core/features/preview/material_key.hpp>
#include <iostream>

static void require(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}

// Real draw-list commands with a minimal COM object: no graphics driver needed
// to prove whether the command outlives the preview that originally owned it.
class tracked_view final : public ID3D11ShaderResourceView {
    ULONG refs = 1;
    bool& destroyed;
public:
    explicit tracked_view(bool& flag) : destroyed(flag) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out=nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto left=--refs;
        if (!left) { destroyed=true; delete this; }
        return left;
    }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** out) override { *out=nullptr; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return E_NOTIMPL; }
    void STDMETHODCALLTYPE GetResource(ID3D11Resource** out) override { *out=nullptr; }
    void STDMETHODCALLTYPE GetDesc(D3D11_SHADER_RESOURCE_VIEW_DESC* out) override { *out={}; }
};

int main() {
    struct attribute { std::uint16_t definition; std::uint32_t bits; };
    std::vector<attribute> desired{{113,5},{299,12},{300,42},{306,456}};
    std::unordered_map<std::uint16_t,std::uint32_t> live{{113,5},{299,0},{300,42},{306,456}};
    auto owned=[](auto id) { return id==113 || id==114 || ((id>=299 && id<=302) || id==306); };
    auto matches=[&](bool pending) {return features::changer::cosmetics::attributes_match(desired,live,owned,pending);};
    require(!matches(false), "A missing charm without a pending operation must be repaired");
    // Rendering runs many times before the 120 ms operation is due: the expected
    // zero ID must not keep restarting material rebuild/preview quiet windows.
    for (int time=0; time<120; time+=8) require(matches(true), "Expected pending charm must not trigger a rebuild loop");
    live[299]=12;
    require(matches(false), "Attachment must match when the delayed operation completes");
    live[299]=13;
    require(!matches(true), "Pending state must not hide another charm ID");
    live[299]=0; live[300]=99;
    require(!matches(true), "Charm position drift must still be detected");
    live[300]=42; live[113]=99;
    require(!matches(true), "Sticker drift must still be detected");
    live[113]=5;live[114]=1;
    require(!matches(true), "Leftover cosmetic attributes must still be detected");
    live.erase(114);live.erase(299);
    require(!matches(true), "Missing attributes are not the intentional zero ID");

    using namespace std::chrono_literals;
    namespace progress=features::preview::progress;
    const auto start=progress::clock::time_point{1s};
    require(progress::coalesce_edit(true,start,start+500ms), "Normal edit must finish before accepting the next sample");
    require(!progress::coalesce_edit(true,start,start+2s), "Failed edit must not lock out future edits forever");
    require(!progress::coalesce_edit(false,start,start), "Idle edits must be accepted");
    require(progress::candidate_expired(true,false,start,start+3s,0), "Missing RT must recover");
    require(!progress::candidate_expired(true,false,start,start+3s,2), "A matched RT gets time to populate");
    require(progress::candidate_expired(true,false,start,start+8s,2), "Matched but unpublished RT must recover too");
    require(!progress::candidate_expired(true,true,start,start+20s,2), "Promoted candidate must never be retired by timeout");

    for (const float wear : {.0001f,.01f,.25f,.5f,.99999f,1.f}) {
        std::unordered_set<std::uint32_t> keys;
        for (std::uint64_t generation=1;generation<=65535;++generation) {
            const auto changed=features::preview::material_key_wear(wear,generation);
            require(changed>=.0001f && changed<=1.f && std::fabs(changed-wear)<.004f, "Preview cache key must keep wear within bounds");
            require(changed!=wear, "Tinted preview must not reuse the default material key");
            require(keys.insert(std::bit_cast<std::uint32_t>(changed)).second, "Consecutive tint edits must get distinct material keys");
        }
        require(features::preview::material_key_wear(wear,0)==wear, "Untinted previews must preserve exact wear");
    }

    bool destroyed=false;
    auto* texture=new tracked_view(destroyed);
    xdraw::draw_list list;
    list.image(0,0,50,50,texture);
    list.image(50,0,50,50,texture);
    texture->Release(); // The preview replaces its SRV before end_frame draws it.
    require(!destroyed, "Queued draw command released its texture before rendering");
    require(list.commands.size()==1, "Retaining ownership must not break draw batching");
    auto copied=list.commands;
    list.clear();
    require(!destroyed, "Copied draw commands must also retain the texture");
    copied.clear();
    require(destroyed, "Clearing all draw commands must release texture ownership");
    std::cout << "PASS: charm delay, preview recovery, native tint keys and real draw-command lifetime\n";
}
