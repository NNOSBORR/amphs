#pragma once

namespace features::preview {
    // Preview-only pass selection. No temporary settings objects: their
    // constructors register addresses in the global bind registry.
    template<class Config, class Layer, class Overlay, class Original>
    void comparison_passes(int side, const Config& config, Layer layer, Overlay overlay, Original original) {
        if (side == 0) {
            if (config.secondary.enabled.value) layer(config.secondary, true);
            else original(); // Keep the model visible when this preview effect is off.
            return;
        }
        if (config.primary.enabled.value) layer(config.primary, false);
        else original();
        if (config.overlay.enabled.value) overlay(config.overlay);
    }
}
