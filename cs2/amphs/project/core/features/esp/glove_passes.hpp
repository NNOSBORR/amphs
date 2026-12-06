#pragma once
#include "primitive_buffer.hpp"
#include <core/settings.hpp>

namespace features::esp::detail {
    // Dentro do modelo de arms so existem duas coisas: manga/pele e luva. Por isso
    // a decisao e por ALLOWLIST de manga, e o resto e luva.
    //
    // Procurar "glove" no nome NAO serve: a luva com skin perde o nome de luva. O
    // paint vem de gloves/paints/<kit>.vcompmat e o material montado em runtime sai
    // como compmat_<n>.vmat — era exatamente isso que deixava a chams de luva sem
    // efeito com skin equipada.
    //
    // Manga/pele sao sempre material de arquivo, com nome fixo:
    //   characters/models/shared/arms/bare_arms/materials/bare_arm_133.vmat
    //   characters/models/<agente>/sleeve/materials/sleeve_st6_variantg.vmat
    //   characters/models/tm_phoenix_heavy/sleeve/materials/tm_heavy_riot_arms.vmat
    //   characters/models/tm_professional/sleeve/materials/professional_watch_gold.vmat
    // Os dois ultimos nao tem token nenhum no nome do arquivo, entao a PASTA
    // /sleeve/ tambem conta. Em troca "arm" nao pode ser testado no caminho
    // inteiro: toda luva mora debaixo de .../arms/.
    inline bool glove_material_name(std::string_view name) {
        if (name.find("/sleeve/") != std::string_view::npos) return false;
        const auto slash = name.find_last_of("/\\");
        const auto file = slash == std::string_view::npos ? name : name.substr(slash + 1);
        for (const auto* token : { "sleeve", "bare_arm", "_arm", "arm_" })
            if (file.find(token) != std::string_view::npos) return false;
        return true;
    }

    template<class Original, class IsGlove, class Find>
    void glove_passes(std::uintptr_t address, const settings::esp::chams_config& arms,
        const settings::esp::chams_layer& gloves, const settings::esp::chams_layer& gloves_overlay,
        Original original, IsGlove is_glove, Find find) {
        const auto before = read_primitive_buffer(address);
        original();
        const auto base = read_primitive_buffer(address);
        if (!before || !base || base->count() < before->count() || base->count() - before->count() > 4096)
            return;
        const auto arm_material = arms.primary.enabled.value ? find(settings::esp::to_visible_cham(arms.primary.material.value), arms.primary.color.value, 0) : 0;
        const auto glove_material = gloves.enabled.value ? find(settings::esp::to_visible_cham(gloves.material.value), gloves.color.value, 2) : 0;
        for (int i = before->count(); i < base->count(); ++i) {
            const auto primitive = memory::safe_read<mesh_primitive>(base->at(i));
            if (!primitive) continue;
            const bool glove = is_glove(primitive->material);
            const auto material = glove ? glove_material : arm_material;
            if (material) replace_primitive(base->at(i), material, glove ? gloves.color.value : arms.primary.color.value);
        }
        // Overlay: cada metade leva o material da layer dela. Quem esta com a layer
        // desligada nao entra no pass e e removido pela compactacao abaixo.
        const auto arms_overlay_material = arms.overlay.enabled.value ? find(settings::esp::to_visible_cham(arms.overlay.material.value), arms.overlay.color.value, 1) : 0;
        const auto glove_overlay_material = gloves_overlay.enabled.value ? find(settings::esp::to_visible_cham(gloves_overlay.material.value), gloves_overlay.color.value, 3) : 0;
        if (!arms_overlay_material && !glove_overlay_material) return;

        original();
        const auto overlay = read_primitive_buffer(address);
        if (!overlay || overlay->count() < base->count()) return;
        const auto rollback = [&] {
            (void)memory::safe_write(address + offsetof(primitive_output_buffer, fixed_count), base->fixed_count);
            (void)memory::safe_write(address + offsetof(primitive_output_buffer, overflow_count), base->overflow_count);
        };
        if (overlay->count() - base->count() > 4096) { rollback(); return; }
        int kept = base->count();
        for (int i = base->count(); i < overlay->count(); ++i) {
            const auto primitive = memory::safe_read<mesh_primitive>(overlay->at(i));
            if (!primitive) { rollback(); return; }
            const bool glove = is_glove(primitive->material);
            const auto material = glove ? glove_overlay_material : arms_overlay_material;
            if (!material) continue;
            const auto target = overlay->at(kept++);
            if (!memory::safe_write(target, *primitive)) { rollback(); return; }
            replace_primitive(target, material, glove ? gloves_overlay.color.value : arms.overlay.color.value);
            mark_primitive_last(target);
        }
        // Compact only this appended pass, preserving the fixed/overflow split.
        const auto fixed = std::min(kept, overlay->fixed_count);
        (void)memory::safe_write(address + offsetof(primitive_output_buffer, fixed_count), fixed);
        (void)memory::safe_write(address + offsetof(primitive_output_buffer, overflow_count), kept - fixed);
    }
}
