#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>

#include "../world.hpp"

// Screen fx: estado dos efeitos de borda (hit effect + movement events). O
// desenho e' todo no postfx (postfx_ps_screen.hlsl); aqui so o relogio e os
// parametros congelados no disparo.

namespace features::world {

    namespace {

        float finite_or( float value, float fallback, float low, float high )
        {
            return std::isfinite( value ) ? std::clamp( value, low, high ) : fallback;
        }

    } // namespace

    void screen_fx::trigger( int slot, const params& p )
    {
        if ( slot < 0 || slot >= k_slots ) return;

        params clean = p;
        clean.style = std::clamp( p.style, 0, k_style_count - 1 );
        clean.duration = finite_or( p.duration, 0.75f, 0.1f, 5.0f );
        clean.strength = finite_or( p.strength, 0.6f, 0.0f, 1.0f );
        for ( auto& c : clean.color ) c = finite_or( c, 1.0f, 0.0f, 1.0f );

        std::lock_guard lock( this->m_mutex );
        auto& s = this->m_slots[ slot ];
        s.active = true;
        s.p = clean;
        s.start = std::chrono::steady_clock::now( );
        // Seed por disparo: hits seguidos nao repetem o mesmo ruido.
        s.seed = static_cast< float >( ( ++this->m_counter * 2654435761u ) % 1000u ) / 1000.0f;
    }

    void screen_fx::fire_hit( )
    {
        const auto& cfg = settings::g_misc.m_impacts;
        params p{};
        p.style = cfg.hit_effect_style.value;
        p.color = cfg.hit_effect_color.value.to_float( );
        p.rainbow = cfg.hit_effect_rainbow.value;
        p.duration = cfg.hit_effect_duration.value;
        p.strength = cfg.hit_effect_strength.value / 100.0f;
        this->trigger( hit, p );
    }

    void screen_fx::fire_movement( int slot )
    {
        const auto& logs = settings::g_movement.m_events;
        const settings::movement::event_feedback* outputs[ ]{ &logs.pixel, &logs.edge, &logs.jump };
        if ( slot < pixel_surf || slot > jump_bug ) return;
        const auto& cfg = *outputs[ slot - pixel_surf ];
        params p{};
        p.style = cfg.style.value;
        p.color = cfg.color.value.to_float( );
        p.rainbow = cfg.rainbow.value;
        p.duration = std::clamp( cfg.duration.value, 0.1f, 2.0f );
        p.strength = std::clamp( cfg.strength.value, 1.0f, 100.0f ) / 100.0f;
        this->trigger( slot, p );
    }

    void screen_fx::clear( )
    {
        std::lock_guard lock( this->m_mutex );
        for ( auto& s : this->m_slots ) s.active = false;
    }

    screen_fx::snapshot screen_fx::get( ) const
    {
        snapshot out{};
        const auto now = std::chrono::steady_clock::now( );

        std::lock_guard lock( this->m_mutex );
        for ( auto& s : this->m_slots )
        {
            if ( !s.active ) continue;
            const float elapsed = std::chrono::duration<float>( now - s.start ).count( );
            if ( !( elapsed >= 0.0f ) || elapsed >= s.p.duration )
            {
                // get() e' const, mas expirar aqui evita outra varredura na thread do jogo.
                const_cast< state& >( s ).active = false;
                continue;
            }
            auto& e = out.entries[ out.count++ ];
            e.p = s.p;
            e.elapsed = elapsed;
            e.progress = elapsed / s.p.duration;
            e.seed = s.seed;
        }
        return out;
    }

} // namespace features::world
