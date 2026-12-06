#include <pch/pch.hpp>

#include "../custom_pet.hpp"
#include "../client_props.hpp"

#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/resources/particles/petfx_rig.hpp>
#if !PETFX_HAS_MONSTERS
// monstros fora do build: tabela de mentira so pra compilar (source animated cai pros fofos)
namespace resources::particles::petfx { inline constexpr monster_def k_monsters[ ]{ { "", "", false, "" } }; }
#endif
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <protection/game_addresses.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Pet 3D (thread do jogo, FSN stage 7).
//  - pets fofos: cada peca (tools/petfx) e um prop_dynamic client-only; a
//    animacao do pet da deltas por peca (gingado, pernas, asas, piscar...) e a
//    composicao pai->filho vira origin/angles/scale de cada prop.
//  - monstrinhos: modelo com esqueleto e sequencias. Um prop por estado
//    (parado / andando) tocando a sequencia em loop; o visivel tem escala
//    cheia e o outro ~0. Acao (pulo, danca, sim, nao) = prop novo sem loop
//    (a sequencia comeca do quadro 0) que some no fim.
//  - modelo proprio: um prop, so movimento de corpo.
// Cerebro: anda PELO RASTRO do jogador (comprimento de arco), entao nao corta
// caminho por parede; chao por trace; orbit/stay param na parede.

namespace features::misc::custom_pet {

	namespace {

		namespace rig = resources::particles::petfx;
		namespace props = features::misc::client_props;
		using clock_type = std::chrono::steady_clock;

		constexpr float k_pi = std::numbers::pi_v<float>;
		constexpr float k_deg = 180.0f / k_pi;
		constexpr float k_unit_per_m = 1.0f / 0.01905f;
		constexpr int k_max_parts = 16;
		constexpr float k_hidden_scale = 0.001f;

		static_assert( std::size( rig::k_pets ) == std::size( k_builtin_names ), "tools/petfx/catalog.py e k_builtin_names fora de ordem" );
#if PETFX_HAS_MONSTERS
		static_assert( std::size( rig::k_monsters ) == std::size( k_monster_names ), "tools/petfx/build_monsters.py e k_monster_names fora de ordem" );
#endif

		float fract( float v ) { return v - std::floor( v ); }

		// ------------------------------------------------------------------
		// matematica (QAngle pitch/yaw/roll em graus; colunas = frente, esquerda, cima)
		// ------------------------------------------------------------------
		struct mat3 { float m[ 3 ][ 3 ]{}; };

		mat3 angle_matrix( float pitch, float yaw, float roll )
		{
			const float p = pitch / k_deg, y = yaw / k_deg, r = roll / k_deg;
			const float sp = std::sin( p ), cp = std::cos( p ), sy = std::sin( y ), cy = std::cos( y ), sr = std::sin( r ), cr = std::cos( r );
			mat3 o{};
			o.m[ 0 ][ 0 ] = cp * cy; o.m[ 0 ][ 1 ] = sp * sr * cy - cr * sy; o.m[ 0 ][ 2 ] = sp * cr * cy + sr * sy;
			o.m[ 1 ][ 0 ] = cp * sy; o.m[ 1 ][ 1 ] = sp * sr * sy + cr * cy; o.m[ 1 ][ 2 ] = sp * cr * sy - sr * cy;
			o.m[ 2 ][ 0 ] = -sp;     o.m[ 2 ][ 1 ] = sr * cp;                o.m[ 2 ][ 2 ] = cr * cp;
			return o;
		}

		mat3 mul( const mat3& a, const mat3& b )
		{
			mat3 o{};
			for ( int i = 0; i < 3; ++i )
				for ( int j = 0; j < 3; ++j )
					o.m[ i ][ j ] = a.m[ i ][ 0 ] * b.m[ 0 ][ j ] + a.m[ i ][ 1 ] * b.m[ 1 ][ j ] + a.m[ i ][ 2 ] * b.m[ 2 ][ j ];
			return o;
		}

		math::vector3 mul( const mat3& a, const math::vector3& v )
		{
			return { a.m[ 0 ][ 0 ] * v.x + a.m[ 0 ][ 1 ] * v.y + a.m[ 0 ][ 2 ] * v.z,
					 a.m[ 1 ][ 0 ] * v.x + a.m[ 1 ][ 1 ] * v.y + a.m[ 1 ][ 2 ] * v.z,
					 a.m[ 2 ][ 0 ] * v.x + a.m[ 2 ][ 1 ] * v.y + a.m[ 2 ][ 2 ] * v.z };
		}

		math::vector3 matrix_angles( const mat3& a )
		{
			const float fx = a.m[ 0 ][ 0 ], fy = a.m[ 1 ][ 0 ], fz = a.m[ 2 ][ 0 ];
			const float xy = std::sqrt( fx * fx + fy * fy );
			if ( xy > 0.001f )
				return { std::atan2( -fz, xy ) * k_deg, std::atan2( fy, fx ) * k_deg, std::atan2( a.m[ 2 ][ 1 ], a.m[ 2 ][ 2 ] ) * k_deg };
			return { std::atan2( -fz, xy ) * k_deg, std::atan2( -a.m[ 0 ][ 1 ], a.m[ 1 ][ 1 ] ) * k_deg, 0.0f };
		}

		float approach_angle( float from, float to, float max_step )
		{
			const float d = std::remainder( to - from, 360.0f );
			return from + std::clamp( d, -max_step, max_step );
		}

		// ------------------------------------------------------------------
		// animacao dos pets fofos: deltas no repouso de cada peca + na raiz
		// ------------------------------------------------------------------
		struct delta
		{
			float pos[ 3 ]{};
			float ang[ 3 ]{};
			float scale{ 1.0f };
		};

		struct root_delta
		{
			float lift{};       // unidades (escala 1)
			float pitch{}, yaw{}, roll{};
			float scale{ 1.0f };
		};

		struct pose_in
		{
			float t{};       // segundos de animacao
			float move{};    // 0 parado .. 1 andando
			float blink{};   // 0 aberto .. 1 fechado
			float turn{};    // velocidade de giro (graus/s, + = esquerda) pra inclinar na curva
		};

		float blink_at( float t, float period = 3.7f )
		{
			const float p = fract( t / period );
			return p > 0.955f ? std::sin( ( p - 0.955f ) / 0.045f * k_pi ) : 0.0f;
		}

		// palpebra: escondida (escala ~0) e cresce cobrindo o olho no piscar
		void lid( delta& d, float blink ) { d.scale = std::max( 0.02f, blink ); }

		// "passo": seno do andar e o quique (sempre positivo) que acompanha
		float step_wave( const pose_in& in, float w ) { return std::sin( in.t * w ) * in.move; }

		// 0 blobby: body, leg_l, leg_r, lid_l, lid_r — gingado, olha em volta, "boing"
		void anim_blobby( const pose_in& in, root_delta& r, delta* d )
		{
			const float s = step_wave( in, 9.0f );
			const float idle = 1.0f - in.move;
			const float hp = std::fmod( in.t, 4.6f );
			const float hop = idle * ( hp < 0.42f ? std::sin( hp / 0.42f * k_pi ) * 3.5f : 0.0f );
			const float land = idle * ( hp >= 0.42f && hp < 0.62f ? std::sin( ( hp - 0.42f ) / 0.2f * k_pi ) : 0.0f );
			r.lift += std::fabs( s ) * 0.8f + hop;
			r.roll += s * 8.0f;
			r.pitch += 5.0f * in.move;
			r.yaw += std::sin( in.t * 0.7f ) * 14.0f * idle;
			r.scale *= 1.0f - 0.05f * land + std::sin( in.t * 2.3f ) * 0.015f * idle;
			d[ 1 ].ang[ 0 ] = -s * 32.0f;
			d[ 2 ].ang[ 0 ] = s * 32.0f;
			d[ 1 ].pos[ 2 ] = std::max( 0.0f, s ) * 0.9f;
			d[ 2 ].pos[ 2 ] = std::max( 0.0f, -s ) * 0.9f;
			lid( d[ 3 ], in.blink );
			lid( d[ 4 ], in.blink );
		}

		// 1 smiley: body, lid_l, lid_r — quica, inclina e de vez em quando da um giro no ar
		void anim_smiley( const pose_in& in, root_delta& r, delta* d )
		{
			const float ph = fract( in.t * ( 1.35f + 0.5f * in.move ) );
			const float air = 4.0f * ph * ( 1.0f - ph );
			const float contact = ph < 0.1f ? 1.0f - ph / 0.1f : ph > 0.9f ? ( ph - 0.9f ) / 0.1f : 0.0f;
			r.lift += air * 7.0f;
			r.scale *= 1.0f - 0.08f * contact + 0.03f * air;
			r.pitch += 9.0f * in.move;
			const float spin = std::fmod( in.t, 6.0f );
			if ( spin < 0.74f ) r.yaw += spin / 0.74f * 360.0f;
			lid( d[ 1 ], in.blink );
			lid( d[ 2 ], in.blink );
		}

		// 2 ghost: body, arm_l, arm_r — flutua, balanca e acena
		void anim_ghost( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			r.lift += 2.0f + std::sin( in.t * 2.0f ) * 1.2f;
			r.roll += std::sin( in.t * 1.3f ) * 6.0f;
			r.pitch += 12.0f * in.move;
			r.yaw += std::sin( in.t * 0.9f ) * 12.0f * idle;
			d[ 1 ].ang[ 2 ] = 25.0f + std::sin( in.t * 5.0f ) * 30.0f;
			d[ 2 ].ang[ 2 ] = -( 25.0f + std::sin( in.t * 5.0f + 1.0f ) * 30.0f );
		}

		// 3 slime: body, core, bubble_0..2, lid_l, lid_r — agacha, pula, treme ate parar; bolhas sobem
		void anim_slime( const pose_in& in, root_delta& r, delta* d )
		{
			const float cyc = fract( in.t * ( 0.85f + 0.6f * in.move ) );
			if ( cyc < 0.18f )
				r.scale *= 1.0f - 0.1f * std::sin( cyc / 0.18f * k_pi * 0.5f );
			else if ( cyc < 0.6f )
			{
				const float s = std::sin( ( cyc - 0.18f ) / 0.42f * k_pi );
				r.lift += s * 6.0f;
				r.scale *= 1.0f + 0.04f * s;
				r.pitch += 10.0f * s * in.move;
			}
			else
			{
				const float s = ( cyc - 0.6f ) / 0.4f;
				r.scale *= 1.0f - 0.08f * std::exp( -s * 5.0f ) * std::cos( s * 18.0f );
			}
			d[ 1 ].pos[ 0 ] = std::sin( in.t * 1.7f ) * 0.6f;
			d[ 1 ].pos[ 1 ] = std::cos( in.t * 1.3f ) * 0.5f;
			for ( int k = 0; k < 3; ++k )
			{
				const float s = fract( in.t * 0.35f + static_cast< float >( k ) * 0.33f );
				d[ 2 + k ].pos[ 2 ] = s * 6.5f;
				d[ 2 + k ].pos[ 0 ] = std::sin( in.t * 2.0f + static_cast< float >( k ) ) * 0.4f;
				d[ 2 + k ].scale = s < 0.85f ? 0.6f + 0.4f * s / 0.85f : std::max( 0.02f, ( 1.0f - s ) / 0.15f );
			}
			lid( d[ 5 ], in.blink );
			lid( d[ 6 ], in.blink );
		}

		// 4 kitty: body, head, tail, leg_fl, leg_fr, leg_bl, leg_br, lid_l, lid_r — trote, rabo, cabeca curiosa
		void anim_kitty( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			const float trot = step_wave( in, 11.0f );
			r.lift += std::fabs( trot ) * 0.6f;
			r.scale *= 1.0f + std::sin( in.t * 2.2f ) * 0.012f * idle;
			d[ 1 ].ang[ 1 ] = std::sin( in.t * 0.6f ) * 22.0f * idle;
			d[ 1 ].ang[ 0 ] = std::sin( in.t * 0.9f ) * 5.0f + trot * 3.0f;
			d[ 1 ].ang[ 2 ] = std::sin( in.t * 0.4f ) * 10.0f * idle;
			d[ 2 ].ang[ 1 ] = std::sin( in.t * ( 3.0f + 3.0f * in.move ) ) * 28.0f;
			d[ 2 ].ang[ 0 ] = -10.0f + std::sin( in.t * 1.7f ) * 8.0f;
			d[ 3 ].ang[ 0 ] = -trot * 32.0f;
			d[ 6 ].ang[ 0 ] = -trot * 32.0f;
			d[ 4 ].ang[ 0 ] = trot * 32.0f;
			d[ 5 ].ang[ 0 ] = trot * 32.0f;
			lid( d[ 7 ], in.blink );
			lid( d[ 8 ], in.blink );
		}

		// 5 bat: body, wing_l, wing_r, foot_l, foot_r, lid_l, lid_r — bate asa e paira
		void anim_bat( const pose_in& in, root_delta& r, delta* d )
		{
			const float flap = std::sin( in.t * ( 12.0f + 4.0f * in.move ) );
			r.lift += std::sin( in.t * 3.0f ) * 1.5f + flap * 0.6f;
			r.pitch += 14.0f * in.move;
			r.yaw += std::sin( in.t * 0.8f ) * 15.0f * ( 1.0f - in.move );
			d[ 1 ].ang[ 2 ] = 8.0f + flap * 48.0f;
			d[ 2 ].ang[ 2 ] = -( 8.0f + flap * 48.0f );
			d[ 1 ].ang[ 1 ] = -flap * 8.0f;
			d[ 2 ].ang[ 1 ] = flap * 8.0f;
			d[ 3 ].ang[ 0 ] = std::sin( in.t * 2.0f ) * 10.0f;
			d[ 4 ].ang[ 0 ] = std::sin( in.t * 2.0f + 1.0f ) * 10.0f;
			lid( d[ 5 ], in.blink );
			lid( d[ 6 ], in.blink );
		}

		// 6 fire wisp: outer, mid, inner, face, ember_0..3 — chama tremula, ponta danca, brasas sobem
		void anim_wisp( const pose_in& in, root_delta& r, delta* d )
		{
			r.lift += std::sin( in.t * 2.5f ) * 1.0f;
			r.pitch += -14.0f * in.move;
			d[ 0 ].scale = 1.0f + std::sin( in.t * 9.0f ) * 0.04f + std::sin( in.t * 13.7f ) * 0.03f;
			d[ 0 ].ang[ 2 ] = std::sin( in.t * 7.0f ) * 4.0f;
			d[ 0 ].ang[ 0 ] = std::sin( in.t * 5.3f ) * 3.0f;
			d[ 1 ].scale = 1.0f + std::sin( in.t * 11.0f + 1.0f ) * 0.06f;
			d[ 1 ].ang[ 2 ] = std::sin( in.t * 8.0f + 1.0f ) * 6.0f;
			d[ 2 ].scale = 1.0f + std::sin( in.t * 15.0f + 2.0f ) * 0.08f;
			for ( int k = 0; k < 4; ++k )
			{
				const float s = fract( in.t * 0.7f + static_cast< float >( k ) * 0.25f );
				const float kf = static_cast< float >( k );
				d[ 4 + k ].pos[ 0 ] = std::sin( kf * 2.1f + in.t * 3.0f ) * 3.0f * ( 0.5f + s );
				d[ 4 + k ].pos[ 1 ] = std::cos( kf * 1.7f + in.t * 2.0f ) * 3.0f * ( 0.5f + s );
				d[ 4 + k ].pos[ 2 ] = s * 12.0f;
				d[ 4 + k ].scale = std::max( 0.02f, 1.0f - s );
			}
		}

		// 7 heart: body — bate "tum-tum", flutua e balanca
		void anim_heart( const pose_in& in, root_delta& r, delta* )
		{
			const float ph = fract( in.t * 1.1f );
			const auto bump = [ & ]( float c, float w ) {
				float x = ph - c;
				x -= std::round( x );
				return std::exp( -( x * x ) / ( w * w ) );
			};
			r.scale *= 1.0f + 0.12f * ( bump( 0.0f, 0.06f ) + 0.7f * bump( 0.18f, 0.06f ) );
			r.lift += std::sin( in.t * 1.8f ) * 1.0f;
			r.yaw += std::sin( in.t * 1.4f ) * 15.0f;
			r.roll += std::sin( in.t * 1.1f ) * 5.0f;
			r.pitch += 8.0f * in.move;
		}

		// 8 star: body, face, spark_0..3 — gira como moeda, brilhos orbitando
		void anim_star( const pose_in& in, root_delta& r, delta* d )
		{
			r.yaw += std::fmod( in.t * 140.0f, 360.0f );
			r.lift += std::sin( in.t * 2.0f ) * 1.2f;
			for ( int k = 0; k < 4; ++k )
			{
				const float a = in.t * 0.8f + static_cast< float >( k ) * k_pi * 0.5f;
				d[ 2 + k ].pos[ 1 ] = std::cos( a ) * 12.0f;
				d[ 2 + k ].pos[ 2 ] = std::sin( a ) * 11.0f;
				d[ 2 + k ].ang[ 2 ] = std::fmod( in.t * 200.0f, 360.0f );
				d[ 2 + k ].scale = std::max( 0.05f, std::sin( in.t * 4.0f + static_cast< float >( k ) * 1.7f ) );
			}
		}

		// 9 ufo: saucer, dome, alien, beam, light_0..5 — inclina, luzes correndo, feixe quando parado
		void anim_ufo( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			r.lift += std::sin( in.t * 1.7f ) * 1.2f;
			r.roll += std::sin( in.t * 1.3f ) * 6.0f;
			r.pitch += 10.0f * in.move + std::sin( in.t * 1.1f ) * 3.0f;
			d[ 2 ].ang[ 1 ] = std::sin( in.t * 0.8f ) * 35.0f;
			d[ 2 ].pos[ 2 ] = std::sin( in.t * 3.0f ) * 0.2f;
			d[ 3 ].scale = std::max( 0.02f, idle * ( 0.92f + 0.08f * std::sin( in.t * 3.0f ) ) );
			const int lit = static_cast< int >( in.t * 6.0f ) % 6;
			for ( int k = 0; k < 6; ++k ) d[ 4 + k ].scale = k == lit ? 1.35f : 0.65f;
		}

		// 10 frog: body, eye_l, eye_r, lid_l, lid_r, back_l, back_r, front_l, front_r, tongue — salta andando, lingua parado
		void anim_frog( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			const float cyc = fract( in.t * 0.95f );
			float ext = 0.0f;
			if ( cyc < 0.2f )
				r.scale *= 1.0f - 0.05f * std::sin( cyc / 0.2f * k_pi * 0.5f ) * in.move;
			else if ( cyc < 0.6f )
			{
				const float s = ( cyc - 0.2f ) / 0.4f;
				ext = std::sin( s * k_pi ) * in.move;
				r.lift += ext * 9.0f;
				r.pitch += ( s - 0.5f ) * 25.0f * in.move;
			}
			r.scale *= 1.0f + std::sin( in.t * 3.0f ) * 0.012f * idle;
			const float tc = fract( in.t / 3.3f );
			const float tongue = tc > 0.86f && tc < 0.96f ? std::sin( ( tc - 0.86f ) / 0.1f * k_pi ) * idle : 0.0f;
			d[ 9 ].pos[ 0 ] = tongue * 8.0f;
			d[ 1 ].ang[ 1 ] = std::sin( in.t * 0.8f ) * 10.0f * idle;
			d[ 2 ].ang[ 1 ] = std::sin( in.t * 0.8f ) * 10.0f * idle;
			d[ 5 ].ang[ 0 ] = -ext * 35.0f;
			d[ 6 ].ang[ 0 ] = -ext * 35.0f;
			d[ 7 ].ang[ 0 ] = -ext * 20.0f;
			d[ 8 ].ang[ 0 ] = -ext * 20.0f;
			lid( d[ 3 ], in.blink );
			lid( d[ 4 ], in.blink );
		}

		// 11 bunny: body, head, ear_l, ear_r, foot_l, foot_r, paw_l, paw_r, lid_l, lid_r — pulinhos, orelhas balancando, fareja
		void anim_bunny( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			const float hp = fract( in.t * ( 1.8f + 0.6f * in.move ) );
			const float air = in.move * std::max( 0.0f, std::sin( hp * k_pi * 2.0f ) );
			r.lift += air * 4.5f;
			r.pitch += ( hp < 0.5f ? -6.0f : 6.0f ) * in.move;
			const float sniff = std::sin( in.t * 14.0f ) * idle * ( fract( in.t / 3.0f ) < 0.35f ? 1.0f : 0.0f );
			d[ 1 ].ang[ 0 ] = sniff * 3.0f + std::sin( in.t * 0.7f ) * 4.0f * idle;
			d[ 1 ].ang[ 1 ] = std::sin( in.t * 0.5f ) * 18.0f * idle;
			const float flop = -air * 25.0f;
			const float tw = fract( in.t / 2.9f );
			const float twitch = tw < 0.12f ? std::sin( tw / 0.12f * k_pi * 3.0f ) * 12.0f : 0.0f;
			d[ 2 ].ang[ 0 ] = flop + std::sin( in.t * 1.6f ) * 4.0f;
			d[ 3 ].ang[ 0 ] = flop + std::sin( in.t * 1.6f + 0.7f ) * 4.0f;
			d[ 2 ].ang[ 2 ] = -twitch;
			d[ 4 ].ang[ 0 ] = air * 30.0f;
			d[ 5 ].ang[ 0 ] = air * 30.0f;
			d[ 6 ].ang[ 0 ] = -air * 25.0f;
			d[ 7 ].ang[ 0 ] = -air * 25.0f;
			lid( d[ 8 ], in.blink );
			lid( d[ 9 ], in.blink );
		}

		// 12 penguin: body, flip_l, flip_r, foot_l, foot_r, lid_l, lid_r — gingado de pinguim, nadadeiras abanando
		void anim_penguin( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			const float s = step_wave( in, 8.0f );
			r.roll += s * 11.0f;
			r.lift += std::fabs( s ) * 0.6f;
			r.yaw += s * 6.0f + std::sin( in.t * 0.6f ) * 12.0f * idle;
			const float happy = idle * ( fract( in.t / 5.0f ) < 0.25f ? std::sin( in.t * 18.0f ) : 0.0f );
			d[ 1 ].ang[ 2 ] = 10.0f + std::fabs( s ) * 30.0f + happy * 25.0f;
			d[ 2 ].ang[ 2 ] = -( 10.0f + std::fabs( s ) * 30.0f + happy * 25.0f );
			d[ 3 ].pos[ 2 ] = std::max( 0.0f, s ) * 0.8f;
			d[ 4 ].pos[ 2 ] = std::max( 0.0f, -s ) * 0.8f;
			lid( d[ 5 ], in.blink );
			lid( d[ 6 ], in.blink );
		}

		// 13 panda: body, head, arm_l, arm_r, leg_l, leg_r, lid_l, lid_r — ginga, acena, cabeca inclina
		void anim_panda( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			const float s = step_wave( in, 7.0f );
			r.roll += s * 7.0f;
			r.lift += std::fabs( s ) * 0.7f;
			r.scale *= 1.0f + std::sin( in.t * 1.9f ) * 0.012f * idle;
			d[ 1 ].ang[ 2 ] = std::sin( in.t * 0.5f ) * 10.0f * idle - s * 4.0f;
			d[ 1 ].ang[ 1 ] = std::sin( in.t * 0.35f ) * 14.0f * idle;
			const float wave = idle * ( fract( in.t / 6.0f ) < 0.3f ? 1.0f : 0.0f );
			d[ 2 ].ang[ 0 ] = -s * 25.0f - wave * 120.0f;
			d[ 2 ].ang[ 2 ] = wave * std::sin( in.t * 12.0f ) * 20.0f;
			d[ 3 ].ang[ 0 ] = s * 25.0f;
			d[ 4 ].ang[ 0 ] = s * 25.0f;
			d[ 5 ].ang[ 0 ] = -s * 25.0f;
			lid( d[ 6 ], in.blink );
			lid( d[ 7 ], in.blink );
		}

		// 14 duck: body, wing_l, wing_r, foot_l, foot_r, lid_l, lid_r — balanca de pato de borracha, asa batendo
		void anim_duck( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			const float s = step_wave( in, 8.5f );
			r.roll += s * 9.0f;
			r.pitch += std::sin( in.t * 1.4f ) * 4.0f * idle + 5.0f * in.move;
			r.lift += std::fabs( s ) * 0.6f;
			const float flap = ( in.move > 0.6f || fract( in.t / 4.0f ) < 0.15f ) ? std::sin( in.t * 20.0f ) : 0.0f;
			d[ 1 ].ang[ 2 ] = 6.0f + flap * 30.0f;
			d[ 2 ].ang[ 2 ] = -( 6.0f + flap * 30.0f );
			d[ 3 ].ang[ 0 ] = -s * 28.0f;
			d[ 4 ].ang[ 0 ] = s * 28.0f;
			lid( d[ 5 ], in.blink );
			lid( d[ 6 ], in.blink );
		}

		// 15 octopus: head, arm_0..5, lid_l, lid_r — tentaculos ondulando em sequencia, boia
		void anim_octopus( const pose_in& in, root_delta& r, delta* d )
		{
			r.lift += std::sin( in.t * 1.6f ) * 1.4f;
			r.pitch += 10.0f * in.move;
			r.roll += std::sin( in.t * 1.1f ) * 4.0f;
			for ( int k = 0; k < 6; ++k )
			{
				const float ph = in.t * ( 3.0f + 3.0f * in.move ) - static_cast< float >( k ) * 1.05f;
				d[ 1 + k ].ang[ 0 ] = std::sin( ph ) * 18.0f - 4.0f;
				d[ 1 + k ].ang[ 2 ] = std::cos( ph ) * 6.0f;
			}
			lid( d[ 7 ], in.blink );
			lid( d[ 8 ], in.blink );
		}

		// 16 bee: body, wing_l, wing_r, lid_l, lid_r — asas zumbindo, oito no ar
		void anim_bee( const pose_in& in, root_delta& r, delta* d )
		{
			const float buzz = std::sin( in.t * 60.0f );
			r.lift += std::sin( in.t * 2.4f ) * 1.6f;
			r.roll += std::sin( in.t * 1.2f ) * 8.0f;
			r.pitch += 10.0f * in.move + std::sin( in.t * 2.4f ) * 3.0f;
			r.yaw += std::sin( in.t * 1.2f ) * 10.0f * ( 1.0f - in.move );
			d[ 1 ].ang[ 2 ] = 20.0f + buzz * 35.0f;
			d[ 2 ].ang[ 2 ] = -( 20.0f + buzz * 35.0f );
			lid( d[ 3 ], in.blink );
			lid( d[ 4 ], in.blink );
		}

		// 17 mushroom: stem, cap, foot_l, foot_r, lid_l, lid_r — pulinho com o chapeu quicando
		void anim_mushroom( const pose_in& in, root_delta& r, delta* d )
		{
			const float ph = fract( in.t * ( 1.0f + 0.8f * in.move ) );
			const float air = std::max( 0.0f, std::sin( ph * k_pi * 2.0f ) ) * ( 0.35f + 0.65f * in.move );
			r.lift += air * 4.0f;
			r.roll += std::sin( in.t * 2.0f ) * 4.0f;
			d[ 1 ].pos[ 2 ] = -air * 0.8f + std::sin( in.t * 9.0f ) * 0.15f;
			d[ 1 ].ang[ 2 ] = std::sin( in.t * 1.5f ) * 6.0f;
			d[ 1 ].ang[ 0 ] = std::sin( in.t * 1.2f ) * 4.0f;
			d[ 2 ].ang[ 0 ] = -std::sin( in.t * 9.0f ) * 25.0f * in.move;
			d[ 3 ].ang[ 0 ] = std::sin( in.t * 9.0f ) * 25.0f * in.move;
			lid( d[ 4 ], in.blink );
			lid( d[ 5 ], in.blink );
		}

		// 18 robot: body, head, eyes, arm_l, arm_r, wheel — rola na roda, cabeca escaneia, olhos piscam
		void anim_robot( const pose_in& in, root_delta& r, delta* d )
		{
			const float idle = 1.0f - in.move;
			r.pitch += 6.0f * in.move;
			r.lift += std::sin( in.t * 9.0f ) * 0.15f * in.move;
			d[ 1 ].ang[ 1 ] = std::sin( in.t * 0.9f ) * 35.0f * idle;
			d[ 1 ].ang[ 2 ] = std::sin( in.t * 0.6f ) * 6.0f * idle;
			d[ 2 ].scale = in.blink > 0.3f ? 0.15f : 1.0f;
			d[ 3 ].ang[ 0 ] = -std::sin( in.t * 6.0f ) * 30.0f * in.move + std::sin( in.t * 1.3f ) * 6.0f * idle;
			d[ 4 ].ang[ 0 ] = std::sin( in.t * 6.0f ) * 30.0f * in.move - std::sin( in.t * 1.3f ) * 6.0f * idle;
			d[ 5 ].ang[ 0 ] = std::fmod( in.t * 420.0f * in.move, 360.0f );
		}

		using anim_fn = void ( * )( const pose_in&, root_delta&, delta* );
		constexpr anim_fn k_anims[ ]{ anim_blobby, anim_smiley, anim_ghost, anim_slime, anim_kitty, anim_bat,
			anim_wisp, anim_heart, anim_star, anim_ufo, anim_frog,
			anim_bunny, anim_penguin, anim_panda, anim_duck, anim_octopus, anim_bee, anim_mushroom, anim_robot };
		static_assert( std::size( k_anims ) == std::size( rig::k_pets ) );

		// movimento extra do combo "animation" (vale pra tudo)
		void apply_motion( int motion, const pose_in& in, root_delta& r, bool simple )
		{
			const float t = in.t;
			switch ( motion )
			{
			case 0:   // auto: pet fofo ja anima sozinho; monstro/modelo proprio ganha passinho + respiracao
				if ( simple )
				{
					r.lift += std::fabs( std::sin( t * 9.0f ) ) * 1.5f * in.move;
					r.roll += std::sin( t * 9.0f ) * 3.0f * in.move;
					r.scale *= 1.0f + std::sin( t * 2.4f ) * 0.012f * ( 1.0f - in.move );
				}
				break;
			case 2: r.lift += std::fabs( std::sin( t * 5.0f ) ) * 5.0f; break;
			case 3:
			{
				const float c = fract( t * 1.1f );
				if ( c < 0.4f ) r.lift += std::sin( c / 0.4f * k_pi ) * 6.0f;
				break;
			}
			case 4: r.lift += 3.0f + std::sin( t * 2.0f ) * 1.5f; break;
			case 5: r.roll += std::sin( t * 6.0f ) * 14.0f; break;
			case 6: r.yaw += std::fmod( t * 200.0f, 360.0f ); break;
			case 7: r.scale *= 1.0f + std::sin( t * 6.0f ) * 0.1f; break;
			case 8: r.roll += std::sin( t * 2.5f ) * 12.0f; r.pitch += std::cos( t * 2.5f ) * 5.0f; break;
			case 9: r.yaw += std::sin( t * 47.0f ) * 4.0f; r.lift += std::fabs( std::sin( t * 31.0f ) ) * 0.4f; break;
			default: break;
			}
		}

		// ------------------------------------------------------------------
		// monstros: sequencias disponiveis ("Idle:2.50,Walk:0.54,...")
		// ------------------------------------------------------------------
		struct seq { std::string name; float seconds{ 1.0f }; };

		std::vector<seq> monster_seqs( int idx )
		{
			std::vector<seq> out{};
			std::string_view s{ rig::k_monsters[ idx ].anims };
			while ( !s.empty( ) )
			{
				const auto comma = s.find( ',' );
				auto item = s.substr( 0, comma );
				seq q{};
				const auto colon = item.find( ':' );
				q.name = std::string{ item.substr( 0, colon ) };
				if ( colon != std::string_view::npos ) q.seconds = std::max( 0.2f, static_cast< float >( std::atof( std::string{ item.substr( colon + 1 ) }.c_str( ) ) ) );
				out.push_back( std::move( q ) );
				if ( comma == std::string_view::npos ) break;
				s.remove_prefix( comma + 1 );
			}
			return out;
		}

		const seq* find_seq( const std::vector<seq>& v, std::string_view n )
		{
			for ( const auto& q : v )
				if ( q.name == n ) return &q;
			return nullptr;
		}

		// ------------------------------------------------------------------
		// estado (so a thread do jogo mexe)
		// ------------------------------------------------------------------
		struct trail_pt { math::vector3 p{}; float s{}; };

		struct state
		{
			// o que esta spawnado
			int spawned_source{ -1 };
			int spawned_index{ -1 };
			std::string spawned_model{};
			bool spawned_shadows{};
			std::vector<std::uint32_t> handles{};     // pecas (fofo) | [parado, andando] (monstro) | [modelo]
			std::uint32_t action_handle{ props::invalid_handle };
			clock_type::time_point action_until{};
			clock_type::time_point next_action{};
			std::vector<seq> seqs{};
			clock_type::time_point retry_at{};
			unsigned failures{};
			int missing_frames{};
			clock_type::time_point spawned_at{};
			int applied_color{ -1 };

			clock_type::time_point last{};
			float t{};

			// cerebro
			bool has{};
			math::vector3 pos{};
			float yaw{};
			float yaw_rate{};
			float moving{};
			float idle_time{};
			float orbit{};
			bool anchor_valid{};
			math::vector3 anchor{};
			float ground_z{};
			bool has_ground{};
			std::deque<trail_pt> trail{};
			float pet_s{};
			math::vector3 last_player{};
			bool has_player{};
			int last_mode{ -1 };

			bool measured{};
			float model_base{ 1.0f };
			float model_floor{};
			float model_height{ 20.0f };
		} g{};

		std::atomic<bool> g_place_request{};
		std::atomic<bool> g_tag_valid{};
		std::atomic<float> g_tag_x{}, g_tag_y{}, g_tag_z{};

		void remove_action( )
		{
			if ( g.action_handle != props::invalid_handle ) props::remove( g.action_handle );
			g.action_handle = props::invalid_handle;
		}

		void despawn( bool remove_entities, const char* reason )
		{
			if ( !g.handles.empty( ) && reason )
				diag::writef( diag::level::info, "[pet] despawn (%s)", reason );
			if ( remove_entities )
			{
				for ( auto& h : g.handles )
					if ( h != props::invalid_handle ) props::remove( h );
				remove_action( );
			}
			g.handles.clear( );
			g.action_handle = props::invalid_handle;
			g.spawned_source = -1;
			g.spawned_index = -1;
			g.spawned_model.clear( );
			g.measured = false;
			g.missing_frames = 0;
			g.applied_color = -1;
			g_tag_valid = false;
		}

		bool spawn( std::uintptr_t pawn, source src, int index, const std::string& model, bool shadows )
		{
			const auto push = [ & ]( std::uint32_t h, const char* what ) {
				if ( h == props::invalid_handle )
				{
					diag::writef( diag::level::warning, "[pet] spawn failed: %s", what );
					return false;
				}
				g.handles.push_back( h );
				return true;
			};
			if ( src == source::cute )
			{
				const auto& def = rig::k_pets[ index ];
				for ( int i = 0; i < def.count && i < k_max_parts; ++i )
					if ( !push( props::spawn_world( pawn, def.parts[ i ].model, shadows ), def.parts[ i ].model ) ) { despawn( true, nullptr ); return false; }
			}
			else if ( src == source::animated )
			{
				const auto& def = rig::k_monsters[ index ];
				g.seqs = monster_seqs( index );
				const auto* idle = find_seq( g.seqs, def.flying ? "Flying" : "Idle" );
				const auto* walk = find_seq( g.seqs, def.flying ? "Flying" : "Walk" );
				const char* idle_name = idle ? idle->name.c_str( ) : "Idle";
				const char* walk_name = walk ? walk->name.c_str( ) : idle_name;
				if ( !push( props::spawn_world_anim( pawn, def.model, shadows, idle_name, true ), def.model ) ) { despawn( true, nullptr ); return false; }
				if ( std::string_view{ walk_name } != idle_name )
					if ( !push( props::spawn_world_anim( pawn, def.model, shadows, walk_name, true ), def.model ) ) { despawn( true, nullptr ); return false; }
			}
			else if ( !push( props::spawn_world( pawn, model.c_str( ), shadows ), model.c_str( ) ) ) { despawn( true, nullptr ); return false; }

			g.spawned_source = static_cast< int >( src );
			g.spawned_index = index;
			g.spawned_model = model;
			g.spawned_shadows = shadows;
			g.spawned_at = clock_type::now( );
			g.next_action = g.spawned_at + std::chrono::seconds( 5 );
			g.applied_color = -1;
			g.missing_frames = 0;
			diag::writef( diag::level::info, "[pet] spawned %s (%d props)",
				src == source::cute ? rig::k_pets[ index ].name : src == source::animated ? rig::k_monsters[ index ].name : model.c_str( ),
				static_cast< int >( g.handles.size( ) ) );
			return true;
		}

		std::optional<math::vector3> origin_of( std::uintptr_t entity )
		{
			const auto node = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
			if ( !node || !*node ) return std::nullopt;
			const auto v = memory::safe_read<math::vector3>( *node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			if ( !v || !std::isfinite( v->x ) || !std::isfinite( v->y ) || !std::isfinite( v->z ) ) return std::nullopt;
			return v;
		}

		// ponto do rastro na posicao de arco `s` (alem do fim = segue ate o jogador)
		math::vector3 trail_at( float s, const math::vector3& player )
		{
			if ( g.trail.empty( ) ) return player;
			if ( s <= g.trail.front( ).s ) return g.trail.front( ).p;
			for ( std::size_t i = 1; i < g.trail.size( ); ++i )
			{
				const auto& a = g.trail[ i - 1 ];
				const auto& b = g.trail[ i ];
				if ( s <= b.s )
				{
					const float k = b.s > a.s ? ( s - a.s ) / ( b.s - a.s ) : 0.0f;
					return a.p + ( b.p - a.p ) * k;
				}
			}
			const auto& last = g.trail.back( );
			const float tail = ( player - last.p ).length( );
			const float k = tail > 0.001f ? std::clamp( ( s - last.s ) / tail, 0.0f, 1.0f ) : 0.0f;
			return last.p + ( player - last.p ) * k;
		}

		// chao de verdade embaixo do pet (escada/rampa): so aceita perto do z esperado
		float ground_at( const math::vector3& p, float expect_z, std::uintptr_t pawn )
		{
			const math::vector3 start{ p.x, p.y, expect_z + 24.0f };
			const math::vector3 end{ p.x, p.y, expect_z - 48.0f };
			const auto tr = systems::g_tracing.trace( start, end, pawn );
			if ( tr.fraction < 1.0f && std::isfinite( tr.end_pos.z ) && std::fabs( tr.end_pos.z - expect_z ) < 40.0f )
				return tr.end_pos.z;
			return expect_z;
		}

		// encurta o caminho ate `to` se tiver parede (orbit / stay here / shoulder)
		math::vector3 clip_to_world( const math::vector3& from, const math::vector3& to, std::uintptr_t pawn, float half )
		{
			const math::vector3 lift{ 0.0f, 0.0f, 10.0f };
			const auto tr = systems::g_tracing.trace_hull( from + lift, to + lift, { -half, -half, 0.0f }, { half, half, half * 2.0f }, pawn );
			if ( tr.all_solid || tr.fraction >= 1.0f || !std::isfinite( tr.end_pos.x ) ) return to;
			auto dir = to - from;
			const float len = dir.length( );
			const float keep = std::max( 0.0f, len * tr.fraction - 2.0f );
			return len > 0.001f ? from + dir * ( keep / len ) : from;
		}

		// tamanho pelos bounds (modelo proprio / monstro): normaliza pra ~20 u
		void measure( std::uintptr_t entity, bool real_size )
		{
			const auto collision = entity + SCHEMA( "C_BaseModelEntity", "m_Collision"_hash );
			const auto mins = memory::safe_read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMins"_hash ) );
			const auto maxs = memory::safe_read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMaxs"_hash ) );
			if ( !mins || !maxs || !std::isfinite( mins->z ) || !std::isfinite( maxs->z ) ) return;
			const float h = maxs->z - mins->z;
			if ( !( h > 0.5f ) || h > 1.0e5f ) return;
			g.model_height = h;
			g.model_base = real_size ? 1.0f : std::clamp( 20.0f / h, 0.02f, 50.0f );
			g.model_floor = -mins->z;
			g.measured = true;
			diag::writef( diag::level::info, "[pet] model height %.1f (mins z %.1f) -> base scale %.3f", h, mins->z, g.model_base );
		}

		void force_chicken_off( )
		{
			if constexpr ( !k_hide_chicken ) return;
			auto& ck = settings::g_misc.m_chicken;
			ck.follower.value = false;
			ck.style.value = false;
			ck.accessories.value = false;
			ck.animation.value = false;
			ck.look_at_me.value = false;
			ck.effect.value = false;
			ck.custom_name.value = false;
			ck.hide_all.value = false;
			for ( auto& grp : ck.m_groups )
			{
				grp.glow.value = grp.name.value = grp.owner.value = grp.stage.value = false;
				grp.distance.value = grp.box.value = grp.owner_line.value = grp.hide.value = false;
				grp.visible.enabled.value = grp.occluded.enabled.value = false;
			}
		}

	} // namespace

	void place_here( ) { g_place_request = true; }

	void on_level_shutdown( )
	{
		// as pecas estao no spawn group do mapa: morrem junto, so esquecer
		despawn( false, nullptr );
		g = state{};
	}

	void on_frame_stage_notify( )
	{
		force_chicken_off( );

		const auto& cfg = settings::g_misc.m_custom_pet;
		const auto local = systems::g_local.get( );
		auto src = static_cast< source >( std::clamp( cfg.source.value, 0, 2 ) );
		if ( !PETFX_HAS_MONSTERS && src == source::animated ) src = source::cute;
		const bool want = cfg.enabled.value && local.is_alive && local.pawn && ( src != source::custom || !cfg.model.value.empty( ) );
		if ( !want )
		{
			if ( !g.handles.empty( ) ) despawn( true, "off/dead" );
			g.has = false;
			g_tag_valid = false;
			return;
		}

		const auto set_origin = PATTERN( patterns::entity_set_abs_origin );
		const auto set_angles = PATTERN( patterns::entity_set_abs_angles );
		const auto set_scale = PATTERN( patterns::entity_set_abs_scale );
		if ( !set_origin || !set_angles || !set_scale ) return;

		const auto now = clock_type::now( );
		const float dt = g.last.time_since_epoch( ).count( ) ? std::clamp( std::chrono::duration<float>( now - g.last ).count( ), 0.0f, 0.1f ) : 0.0f;
		g.last = now;
		g.t += dt * std::clamp( cfg.anim_speed.value, 0.1f, 4.0f );

		// ── spawn / troca ──
		const int index = src == source::cute ? std::clamp( cfg.builtin.value, 0, k_builtin_count - 1 )
			: src == source::animated ? std::clamp( cfg.monster.value, 0, k_monster_count - 1 ) : -1;
		const bool shadows = !cfg.no_shadow.value;
		if ( !g.handles.empty( ) && ( g.spawned_source != static_cast< int >( src ) || g.spawned_index != index
			|| ( src == source::custom && g.spawned_model != cfg.model.value ) || g.spawned_shadows != shadows ) )
			despawn( true, "changed" );

		// peca sumiu (cleanup de round): so recria se continuar sumida por ~0.5 s.
		// Logo depois do spawn o handle pode ainda nao resolver (laco de respawn de 10-18).
		if ( !g.handles.empty( ) )
		{
			bool all = true;
			for ( const auto h : g.handles )
				if ( !props::resolve( h ) ) { all = false; break; }
			g.missing_frames = all ? 0 : g.missing_frames + 1;
			if ( g.missing_frames > 40 && now - g.spawned_at > std::chrono::seconds( 1 ) ) despawn( true, "part lost" );
		}
		if ( g.handles.empty( ) )
		{
			if ( now < g.retry_at ) return;
			if ( !spawn( local.pawn, src, index, src == source::custom ? cfg.model.value : std::string{}, shadows ) )
			{
				++g.failures;
				g.retry_at = now + std::chrono::seconds( std::min( 30u, 1u << std::min( g.failures, 5u ) ) );
				return;
			}
			g.failures = 0;
		}

		// ── cor (material group c0..c9) ──
		int color = std::clamp( cfg.color.value, 0, k_color_count - 1 );
		if ( cfg.rainbow.value )
			color = 1 + static_cast< int >( g.t * std::clamp( cfg.rainbow_speed.value, 0.1f, 10.0f ) ) % ( k_color_count - 1 );
		const bool fresh = now - g.spawned_at < std::chrono::seconds( 2 );   // modelo carrega assincrono: reaplica no comeco
		if ( src != source::custom && ( color != g.applied_color || fresh ) )
		{
			char name[ 4 ]{ 'c', static_cast< char >( '0' + color ), 0, 0 };
			for ( const auto h : g.handles )
				if ( const auto e = props::resolve( h ) ) props::set_material_group( e, name );
			if ( const auto e = props::resolve( g.action_handle ) ) props::set_material_group( e, name );
			g.applied_color = color;
		}

		// ── cerebro ──
		const auto origin = origin_of( local.pawn );
		if ( !origin ) return;
		const auto vel = memory::safe_read<math::vector3>( local.pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) ).value_or( math::vector3{} );
		const auto flags = memory::safe_read<std::uint32_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) ).value_or( 1u );
		const bool on_ground = ( flags & 1u ) != 0;
		if ( on_ground || !g.has_ground )
		{
			g.ground_z = origin->z;
			g.has_ground = true;
		}
		const math::vector3 feet{ origin->x, origin->y, g.ground_z };
		const auto view = systems::g_input.get_view_angles( );
		const float view_yaw = std::isfinite( view.y ) ? view.y : 0.0f;
		const float back = std::clamp( cfg.follow_distance.value, 0.5f, 8.0f ) * k_unit_per_m;

		if ( !g.has_player || g.last_player.distance( *origin ) > 400.0f )
		{
			// rastro novo comeca com um ponto atras de voce: o pet nasce ali, nao dentro do jogador
			const float yaw_r = view_yaw / k_deg;
			auto start = feet - math::vector3{ std::cos( yaw_r ) * back, std::sin( yaw_r ) * back, 0.0f };
			start = clip_to_world( feet, start, local.pawn, 6.0f );
			g.trail.clear( );
			g.trail.push_back( { start, 0.0f } );
			g.trail.push_back( { feet, ( feet - start ).length( ) } );
			g.pet_s = 0.0f;
			g.has = false;
		}
		g.last_player = *origin;
		g.has_player = true;
		if ( on_ground && ( g.trail.empty( ) || ( g.trail.back( ).p - feet ).length_2d( ) >= 12.0f ) )
		{
			const float s = g.trail.empty( ) ? 0.0f : g.trail.back( ).s + ( feet - g.trail.back( ).p ).length( );
			g.trail.push_back( { feet, s } );
			while ( g.trail.size( ) > 500 ) g.trail.pop_front( );
		}

		const auto m = static_cast< mode >( std::clamp( cfg.mode.value, 0, k_mode_count - 1 ) );
		if ( g.last_mode != static_cast< int >( m ) )
		{
			g.last_mode = static_cast< int >( m );
			if ( m == mode::stay_here ) g_place_request = true;
			g.has = false;
		}

		const float size = std::clamp( cfg.size.value, 0.2f, 4.0f );
		const bool needs_measure = src != source::cute;
		if ( needs_measure && !g.measured && !g.handles.empty( ) )
			if ( const auto e = props::resolve( g.handles[ 0 ] ) ) measure( e, src == source::custom && cfg.real_size.value );
		float scale = size * ( needs_measure ? g.model_base : 1.0f );
		float hover = src == source::cute ? rig::k_pets[ index ].hover : src == source::animated && rig::k_monsters[ index ].flying ? 14.0f : 0.0f;
		math::vector3 target{};
		float face_yaw = g.yaw;
		bool snap = false;
		bool along_trail = false;

		switch ( m )
		{
		case mode::follow:
		{
			// anda PELO rastro: posicao = comprimento de arco, nunca corta por parede
			const float player_s = g.trail.empty( ) ? 0.0f : g.trail.back( ).s + ( feet - g.trail.back( ).p ).length( );
			const float want_s = std::max( g.trail.empty( ) ? 0.0f : g.trail.front( ).s, player_s - back );
			if ( !g.has ) g.pet_s = want_s;
			const float gap = want_s - g.pet_s;
			const float speed = std::clamp( std::fabs( gap ) * 3.5f, 0.0f, 900.0f );
			g.pet_s += std::clamp( gap, -speed * dt, speed * dt );
			if ( !g.trail.empty( ) ) g.pet_s = std::max( g.pet_s, g.trail.front( ).s );
			target = trail_at( g.pet_s, feet );
			along_trail = true;
			break;
		}
		case mode::orbit:
		{
			g.orbit += dt * std::clamp( cfg.orbit_speed.value, 0.1f, 5.0f ) * 1.6f;
			const float r = std::clamp( cfg.orbit_radius.value, 0.5f, 6.0f ) * k_unit_per_m;
			target = clip_to_world( feet, feet + math::vector3{ std::cos( g.orbit ) * r, std::sin( g.orbit ) * r, 0.0f }, local.pawn, 5.0f );
			target.z += 6.0f;
			face_yaw = g.orbit * k_deg + 90.0f;
			break;
		}
		case mode::shoulder:
		{
			scale *= 0.35f;
			hover = 0.0f;
			const float yaw_r = view_yaw / k_deg;
			const math::vector3 right{ std::sin( yaw_r ), -std::cos( yaw_r ), 0.0f };
			const float eye_h = ( flags & 2u ) ? 46.0f : 64.0f;
			target = *origin + math::vector3{ 0.0f, 0.0f, eye_h + 2.0f } + right * 12.0f;
			face_yaw = view_yaw;
			snap = true;
			break;
		}
		case mode::stay_here:
		default:
		{
			if ( g_place_request.exchange( false ) || !g.anchor_valid )
			{
				const float yaw_r = view_yaw / k_deg;
				g.anchor = clip_to_world( feet, feet + math::vector3{ std::cos( yaw_r ) * 56.0f, std::sin( yaw_r ) * 56.0f, 0.0f }, local.pawn, 6.0f );
				g.anchor.z = ground_at( g.anchor, feet.z, local.pawn );
				g.anchor_valid = true;
				g.has = false;
			}
			target = g.anchor;
			break;
		}
		}

		const auto prev = g.pos;
		if ( !g.has || snap || along_trail || g.pos.distance( target ) > 700.0f )
		{
			if ( along_trail && g.has )
			{
				// xy vem do rastro; z suaviza e gruda no chao real
				g.pos.x = target.x;
				g.pos.y = target.y;
				const float gz = ground_at( target, target.z, local.pawn );
				g.pos.z += ( gz - g.pos.z ) * std::min( 1.0f, dt * 12.0f );
			}
			else
			{
				g.pos = target;
				if ( along_trail ) g.pos.z = ground_at( target, target.z, local.pawn );
				if ( !g.has ) g.yaw = view_yaw;
			}
			g.has = true;
		}
		else
		{
			auto to = target - g.pos;
			to.z = 0.0f;
			const float d = to.length( );
			const float want_speed = std::clamp( ( d - 2.0f ) * 4.0f, 0.0f, 900.0f );
			if ( d > 0.01f ) g.pos += to * ( std::min( d, want_speed * dt ) / d );
			g.pos.z += ( target.z - g.pos.z ) * std::min( 1.0f, dt * 10.0f );
		}
		const auto step = g.pos - prev;
		const float speed = dt > 0.0f ? std::hypot( step.x, step.y ) / dt : 0.0f;
		const float moving_target = m == mode::orbit ? 1.0f : m == mode::shoulder ? ( std::hypot( vel.x, vel.y ) > 60.0f ? 1.0f : 0.0f ) : ( speed > 20.0f ? 1.0f : 0.0f );
		g.moving += ( moving_target - g.moving ) * std::min( 1.0f, dt * 6.0f );
		g.idle_time = g.moving < 0.2f ? g.idle_time + dt : 0.0f;

		if ( m == mode::follow || m == mode::stay_here )
		{
			const float yaw_to_player = std::atan2( origin->y - g.pos.y, origin->x - g.pos.x ) * k_deg;
			face_yaw = speed > 20.0f ? std::atan2( step.y, step.x ) * k_deg : yaw_to_player;
		}
		const float prev_yaw = g.yaw;
		g.yaw = snap ? face_yaw : approach_angle( g.yaw, face_yaw, 320.0f * std::max( dt, 0.001f ) );
		const float rate = dt > 0.0f ? std::remainder( g.yaw - prev_yaw, 360.0f ) / dt : 0.0f;
		g.yaw_rate += ( rate - g.yaw_rate ) * std::min( 1.0f, dt * 8.0f );

		// ── animacao ──
		const pose_in in{ g.t, std::clamp( g.moving, 0.0f, 1.0f ), blink_at( g.t ), g.yaw_rate };
		root_delta rd{};
		delta d[ k_max_parts ]{};
		if ( src == source::cute ) k_anims[ index ]( in, rd, d );
		apply_motion( std::clamp( cfg.motion.value, 0, k_motion_count - 1 ), in, rd, src != source::cute );
		// inclina pra dentro da curva (fica vivo ao virar)
		rd.roll += std::clamp( -g.yaw_rate * 0.04f, -12.0f, 12.0f ) * in.move;

		// monstro: acao de vez em quando quando parado (pulo, danca, sim, nao)
		int visible_slot = 0;
		if ( src == source::animated )
		{
			if ( g.action_handle != props::invalid_handle && ( now > g.action_until || in.move > 0.5f ) )
				remove_action( );
			if ( g.action_handle == props::invalid_handle && g.idle_time > 2.5f && now > g.next_action && !rig::k_monsters[ index ].flying )
			{
				static constexpr const char* k_actions[ ]{ "Jump", "Dance", "Yes", "No" };
				const int pick = static_cast< int >( fract( std::sin( g.t * 12.9898f ) * 43758.547f ) * 4.0f ) % 4;
				if ( const auto* q = find_seq( g.seqs, k_actions[ pick ] ) )
				{
					g.action_handle = props::spawn_world_anim( local.pawn, rig::k_monsters[ index ].model, shadows, q->name.c_str( ), q->name == "Dance" );
					g.action_until = now + std::chrono::milliseconds( static_cast< int >( q->seconds * ( q->name == "Dance" ? 2.0f : 1.0f ) * 1000.0f ) );
					g.applied_color = -1;
				}
				g.next_action = now + std::chrono::seconds( 6 + static_cast< int >( fract( g.t * 0.37f ) * 6.0f ) );
			}
			visible_slot = g.handles.size( ) > 1 && in.move > 0.5f ? 1 : 0;
		}

		// ── composicao pai -> filho ──
		const auto root_r = angle_matrix( rd.pitch, g.yaw + rd.yaw, rd.roll );
		const float root_s = scale * rd.scale;
		math::vector3 root_t = g.pos + math::vector3{ 0.0f, 0.0f, ( hover + rd.lift ) * scale };
		if ( needs_measure ) root_t.z += g.model_floor * root_s;
		const auto root_angles = matrix_angles( root_r );

		const auto place = [ & ]( std::uintptr_t entity, const math::vector3& pos, const math::vector3& ang, float s ) {
			memory::call<void>( set_origin, entity, &pos );
			memory::call<void>( set_angles, entity, &ang );
			memory::call<void>( set_scale, entity, std::max( s, 0.001f ) );
		};

		if ( src == source::cute )
		{
			mat3 wr[ k_max_parts ]{};
			math::vector3 wt[ k_max_parts ]{};
			float ws[ k_max_parts ]{};
			const auto& def = rig::k_pets[ index ];
			const int count = std::min( static_cast< int >( g.handles.size( ) ), std::min( def.count, k_max_parts ) );
			for ( int i = 0; i < count; ++i )
			{
				const auto& part = def.parts[ i ];
				const int parent = part.parent;
				const auto& pr = parent >= 0 ? wr[ parent ] : root_r;
				const auto& pt = parent >= 0 ? wt[ parent ] : root_t;
				const float ps = parent >= 0 ? ws[ parent ] : root_s;
				const math::vector3 lpos{ part.pos[ 0 ] + d[ i ].pos[ 0 ], part.pos[ 1 ] + d[ i ].pos[ 1 ], part.pos[ 2 ] + d[ i ].pos[ 2 ] };
				const auto lr = angle_matrix( part.ang[ 0 ] + d[ i ].ang[ 0 ], part.ang[ 1 ] + d[ i ].ang[ 1 ], part.ang[ 2 ] + d[ i ].ang[ 2 ] );
				wr[ i ] = mul( pr, lr );
				wt[ i ] = pt + mul( pr, lpos * ps );
				ws[ i ] = ps * d[ i ].scale;
				if ( const auto e = props::resolve( g.handles[ i ] ) ) place( e, wt[ i ], matrix_angles( wr[ i ] ), ws[ i ] );
			}
		}
		else
		{
			const bool action = props::resolve( g.action_handle ) != 0;
			for ( std::size_t i = 0; i < g.handles.size( ); ++i )
				if ( const auto e = props::resolve( g.handles[ i ] ) )
					place( e, root_t, root_angles, !action && static_cast< int >( i ) == visible_slot ? root_s : k_hidden_scale );
			if ( const auto e = props::resolve( g.action_handle ) ) place( e, root_t, root_angles, root_s );
		}

		// nome: um pouco acima do topo
		const float top = needs_measure ? g.model_height * root_s : 22.0f * root_s;
		g_tag_x = root_t.x;
		g_tag_y = root_t.y;
		g_tag_z = root_t.z + top + 3.0f;
		g_tag_valid = true;
	}

	void on_render( xdraw::draw_list& dl )
	{
		const auto& cfg = settings::g_misc.m_custom_pet;
		if ( !cfg.enabled.value || !cfg.name_tag.value || cfg.name.value.empty( ) || !g_tag_valid.load( ) ) return;
		const auto screen = systems::g_view.project( { g_tag_x.load( ), g_tag_y.load( ), g_tag_z.load( ) } );
		if ( !systems::g_view.projection_valid( screen ) ) return;
		const auto [ w, h ] = xdraw::measure_text( cfg.name.value );
		dl.text( std::floor( screen.x - w * 0.5f ), std::floor( screen.y - h ), cfg.name.value, cfg.name_color.value, xdraw::text_style::outlined );
	}

} // namespace features::misc::custom_pet
