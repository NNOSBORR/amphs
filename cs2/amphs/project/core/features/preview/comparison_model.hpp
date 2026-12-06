#pragma once
#include <cstdint>
#include <mutex>

namespace features::preview {
    // Two composition targets borrow ONE native render object. Its native bone
    // palette, root transform and animation are consumed by both draw passes;
    // no copied poses, animation clocks or writes to engine animation state.
    class comparison_model {
    public:
        struct owner {
            std::uint32_t generation{};
            std::uintptr_t entity{};
            std::uint32_t handle{};
            bool operator==(const owner&) const = default;
        };

        template<class Validate>
        std::uintptr_t select(owner primary, int side, std::uintptr_t candidate, Validate validate) {
            std::lock_guard lock{mutex_};
            if (side < 0 || side > 1 || !primary.generation || !primary.entity
                || primary.handle == 0xFFFFFFFFu || primary.handle == 0xFFFFFFFEu) return 0;
            if (!(primary == owner_)) { owner_ = primary; scene_ = 0; sides_ = 0; }
            if (side == 1) {
                if (!candidate || !validate(candidate, primary)) { scene_ = 0; sides_ = 0; return 0; }
                if (scene_ != candidate) { scene_ = candidate; sides_ = 0; }
            }
            if (!scene_ || !validate(scene_, primary)) { scene_ = 0; sides_ = 0; return 0; }
            sides_ |= 1u << side;
            return scene_;
        }

        bool ready(owner primary) {
            std::lock_guard lock{mutex_};
            return primary == owner_ && scene_ && sides_ == 3;
        }

        void clear() {
            std::lock_guard lock{mutex_};
            owner_ = {}; scene_ = 0; sides_ = 0;
        }

        // Diag: estado cru do par (sides_ e scene_) pra achar por que nunca fecha.
        void debug(owner& out_owner, std::uintptr_t& out_scene, unsigned& out_sides) {
            std::lock_guard lock{mutex_};
            out_owner = owner_; out_scene = scene_; out_sides = sides_;
        }

    private:
        std::mutex mutex_;
        owner owner_{};
        std::uintptr_t scene_{};
        unsigned sides_{};
    };
}
