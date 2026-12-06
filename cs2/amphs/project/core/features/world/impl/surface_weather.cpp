#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <span>
#include <string_view>
#include <unordered_map>
#include "../surface_weather.hpp"
#include "../weather_types.hpp"
#include "material_clone.hpp"

// Visao geral e o "por que nao por pixel" em ../surface_weather.hpp.
//
// Fluxo:
//   render (on_draw, varias threads) -> le o material da primitiva (+0x20) e
//     so faz LOOKUP numa tabela de vereditos ja publicada (sem lock, sem ler
//     memoria do material). Desconhecido: joga na fila de pendentes e deixa o
//     draw como esta. Chao com clone pronto: troca +0x20/+0x28 (o
//     primitive_scope do hook restaura depois do draw); sem clone, marca pedido.
//   jogo (on_frame_stage, stage 7) -> classifica os pendentes (nome, tabela de
//     parametros, familia do shader) com leitura VALIDADA por VirtualQuery,
//     publica o veredito; precache das texturas do jogo, uma por frame; cria
//     os clones pedidos com orcamento de tempo. Mudou cor/sparkle/reflexo:
//     espera o slider assentar (250 ms) e recria por cima; o clone velho
//     continua desenhando ate o novo existir (sem piscar).
//
// Nada aqui cria material fora da thread do jogo, nada usa thread_local, nada
// lanca excecao (std::format so com formato fixo).

namespace features::world::surface_weather {

	namespace {

		using namespace material_clone;

		// ── texturas do PROPRIO jogo (pak01) ─────────────────────────────────
		// Neve do csgo_environment(_blend): a do de_cbble nevado (update
		// 2026-11-17), compartilhada no pak01 — materials/cbble/snow/
		// snow_cover_1.vmat. A "alternate height" e a que os *_snow_blend usam
		// como camada de neve (borda da mistura). Antes: ground/snow01.
		constexpr const char* k_snow_env_color = "materials/cbble/snow/snow_cover_1_color_psd_e2852df7.vtex";
		constexpr const char* k_snow_env_normal = "materials/cbble/snow/snow_cover_1_normal_psd_25e6fd0f.vtex";
		constexpr const char* k_snow_env_height = "materials/cbble/snow/snow_cover_1_height_psd_eb7dee7e.vtex";
		constexpr const char* k_snow_env_blend_height = "materials/cbble/snow/snow_cover_1_alternate_height_psd_55bcef6b.vtex";
		// Cor da neve nas outras familias: so albedo, mesma do cbble. A normal
		// continua a empacotada pra lightmappedgeneric (snow01_expensive.vmat):
		// normal/roughness num canal so; o mesmo empacotamento serve no g_tNormal
		// do csgo_complex / vertexlitgeneric (hash identico nas duas familias,
		// ex. *_7444c7b4 e *_ab72ac96). A normal do cbble e HemiOct do
		// environment — formato diferente, nao serve ali.
		constexpr const char* k_snow_color = "materials/cbble/snow/snow_cover_1_color_psd_e2852df7.vtex";
		constexpr const char* k_snow_normal = "materials/ground/snow01_normal_psd_1dd48397.vtex";
		constexpr const char* k_default_metal = "materials/default/default_metal_tga_af1d7118.vtex";
		// Normal plana + roughness constante (lisa -> agua), compiladas pelo jogo:
		// 0.0 (tvebstest / blendsnow_blacktop layer2), 0.039, 0.078, 0.118.
		constexpr std::array k_flat_gloss{
			"materials/models/props_interiors/tvebstest_vmat_g_tnormal_ab72ac96.vtex",
			"materials/lobby_mapveto/mapveto_inferno_vmat_g_tnormal_9901dba8.vtex",
			"materials/models/props/de_nuke/hr_nuke/nuke_light_fixture/nuke_fluorescent_light_color_vmat_g_tnormal_216df894.vtex",
			"materials/decals/offrestmens_vmat_g_tlayer1normalroughness_7444c7b4.vtex" };
		constexpr std::array k_precache_list{
			k_snow_env_color, k_snow_env_normal, k_snow_env_height, k_snow_env_blend_height, k_snow_normal, k_default_metal,
			k_flat_gloss[ 0 ], k_flat_gloss[ 1 ], k_flat_gloss[ 2 ], k_flat_gloss[ 3 ] };

		// ── settings ─────────────────────────────────────────────────────────

		[[nodiscard]] bool weather_effect_on( world_weather::type t )
		{
			const auto& w = settings::g_world.m_weather;
			if ( !w.enabled.value ) return false;
			const int i = world_weather::index( t );
			if ( i < 0 || static_cast< std::size_t >( i ) >= std::size( w.effects.values ) ) return false;
			return w.selection_initialized.value ? static_cast< bool >( w.effects.values[ i ] ) : w.type.value == t;
		}

		[[nodiscard]] bool snow_wanted( )
		{
			const auto& w = settings::g_world.m_weather;
			// 10-11: com a neve funda (malha 3D) ligada, o material sai: a malha +
			// a pintura do object snow cobrem todo plano ao ar livre, e a troca de
			// material pegava a malha inteira (parede junto, print da Mirage).
			if ( w.deep_snow.value ) return false;
			return w.snow_cover.value || ( w.snow_cover_auto.value && weather_effect_on( world_weather::type::snow ) );
		}

		// Com a neve funda ligada a troca de chao sai, mas a neve por direcao da
		// face (so topo de parede/telhado/prop, decidido pelo shader) continua:
		// nao tem o problema da malha inteira branca.
		[[nodiscard]] bool tops_only_wanted( )
		{
			const auto& w = settings::g_world.m_weather;
			return w.deep_snow.value && !w.snow_cover_tops_off.value
				&& ( w.snow_cover.value || ( w.snow_cover_auto.value && weather_effect_on( world_weather::type::snow ) ) );
		}

		[[nodiscard]] bool wet_wanted( )
		{
			const auto& w = settings::g_world.m_weather;
			const bool raining = weather_effect_on( world_weather::type::rain ) || w.rain_droplets.value;
			return w.puddles.value || ( w.puddles_auto.value && raining );
		}

		[[nodiscard]] float clamp01( float value, float fallback ) noexcept
		{
			return std::isfinite( value ) ? std::clamp( value, 0.0f, 1.0f ) : fallback;
		}

		// Cobertura em 3 niveis (o slider "coverage"):
		//   1 = chao externo (ground/sand/asphalt/road/dirt/gravel/cobble/...)
		//   2 = + telhados e escadas
		//   3 = + todo piso (floor/tile floor/flr/rug/carpet; inclui interno)
		[[nodiscard]] std::uint8_t tier_for( float amount, float fallback ) noexcept
		{
			const auto value = clamp01( amount, fallback );
			return value < 0.25f ? 1 : value < 0.5f ? 2 : 3;
		}

		[[nodiscard]] std::uint32_t quantize( float value, float steps ) noexcept
		{
			return static_cast< std::uint32_t >( std::lround( clamp01( value, 0.0f ) * steps ) );
		}

		[[nodiscard]] std::uint32_t mix_signature( std::uint32_t a, std::uint32_t b ) noexcept
		{
			auto h = a * 0x9E3779B1u ^ ( b + 0x7F4A7C15u + ( a << 6 ) + ( a >> 2 ) );
			h ^= h >> 15;
			h *= 0x2C1B3C6Du;
			h ^= h >> 12;
			return h | 1u; // 0 = "nunca construido"
		}

		struct mode_state
		{
			bool snow{};
			bool wet{};
			bool objects{};              // "snow on objects": props planos ao ar livre
			bool tops{};                 // neve nativa por direcao da face (familias env)
			float spread{};              // g_flFacingDirectionMaskSpread (do coverage)
			std::uint8_t snow_tier{};
			std::uint8_t wet_tier{};
			std::uint32_t snow_sig{};
			std::uint32_t wet_sig{};
			std::array<float, 4> snow_color{ 1.0f, 1.0f, 1.0f, 1.0f };
			float sparkle{};
			float reflection{};
			float patches{};
		};

		// A assinatura e exatamente o que entra no KV do clone, quantizado grosso
		// (10 passos; cor em 5 bits por canal) e os valores usados no build SAO
		// os quantizados: mesma assinatura = mesmo material, sempre. Antes (20
		// passos, cor exata) arrastar um slider gerava um clone novo por chao a
		// cada parada de 250 ms — o "built=143 pra 15 chaos" do log de 10-07.
		[[nodiscard]] float step10( float value, float fallback ) noexcept
		{
			return static_cast< float >( quantize( clamp01( value, fallback ), 10.0f ) ) / 10.0f;
		}

		[[nodiscard]] mode_state current_mode( )
		{
			const auto& w = settings::g_world.m_weather;
			mode_state m{};
			const bool tops_only = tops_only_wanted( );
			m.snow = snow_wanted( ) || tops_only;
			m.wet = wet_wanted( );
			if ( m.snow )
			{
				// "snow on objects" agora e' o pass no MEIO do frame do postfx_depth
				// (neve so no topo de props, antes dos translucidos). Trocar o
				// material inteiro do prop aqui deixaria a lateral branca e dobraria.
				m.objects = false;
				m.snow_tier = tops_only ? 0 : tier_for( w.snow_cover_amount.value, 0.6f ); // 0 = nenhum piso por nome
				const auto color = w.snow_cover_color.value.to_float( );
				for ( int i = 0; i < 4; ++i )
				{
					m.snow_color[ i ] = std::round( clamp01( color[ i ], 1.0f ) * 31.0f ) / 31.0f;
				}
				m.sparkle = step10( w.snow_cover_sparkle.value, 0.5f );
				m.tops = !w.snow_cover_tops_off.value;
				// Spread dos *_snow_blend do cbble: 0.45 (porta/coluna) .. 0.61
				// (telhado). Maior = mais neve descendo pela face.
				const auto coverage = step10( w.snow_cover_amount.value, 0.6f );
				m.spread = m.tops ? 0.45f + 0.17f * coverage : 0.0f;
				m.snow_sig = mix_signature( quantize( m.snow_color[ 0 ], 31.0f ) | ( quantize( m.snow_color[ 1 ], 31.0f ) << 5 )
					| ( quantize( m.snow_color[ 2 ], 31.0f ) << 10 ),
					quantize( m.sparkle, 10.0f ) | ( m.tops ? ( 0x100u | ( quantize( coverage, 10.0f ) << 9 ) ) : 0u ) );
			}
			if ( m.wet )
			{
				m.wet_tier = tier_for( w.puddles_amount.value, 0.3f );
				m.reflection = step10( w.puddles_reflection.value, 0.5f );
				m.patches = step10( w.puddles_ripple.value, 0.6f );
				m.wet_sig = mix_signature( quantize( m.reflection, 10.0f ), quantize( m.patches, 10.0f ) + 1000u );
			}
			return m;
		}

		struct classification
		{
			family fam{};
			std::uint8_t tier{};
			bool shader_from_probe{};
			const char* why{ "" };
			char shader[ 48 ]{};         // nome do .vfx quando a sonda achou (dump)
		};

		// Uma vez por material, SO na thread do jogo. false = falha de leitura
		// (tenta de novo em outro tick; 3 falhas = deixa o material em paz).
		[[nodiscard]] bool classify( std::uintptr_t material, char* name, std::size_t name_size, classification& out )
		{
			if ( !material_name( material, name, name_size ) )
			{
				return false;
			}

			out = {};
			out.tier = floor_tier( name );
			// Rejeitado pelo nome continua lendo a tabela: o dump do mapa mostra
			// familia/shader de TODO material desenhado (diagnostico de cobertura).
			const bool name_rejected = !out.tier;

			material_scan scan{};
			if ( !scan_material( material, scan ) )
			{
				out.tier = 0;
				out.why = "no kv table";
				return true;
			}
			if ( scan.shader_found )
			{
				std::memcpy( out.shader, scan.shader, std::min( std::strlen( scan.shader ), sizeof( out.shader ) - 1 ) );
			}
			// Transparente, recortado (cerca/folhagem), decal/overlay, emissivo e
			// animado ficam como estao: o clone opaco de neve viraria bloco solido.
			if ( scan.special( ) )
			{
				out.tier = 0;
				out.why = scan.special_why( );
				return true;
			}
			out.shader_from_probe = scan.shader_found;
			out.fam = scan.fam;

			if ( out.fam == family::none )
			{
				out.tier = 0;
				out.why = scan.shader_found ? "unsupported shader" : "unknown shader";
			}
			else if ( name_rejected )
			{
				out.why = "name blacklist";
			}
			else
			{
				out.why = family_name( out.fam );
			}
			return true;
		}

		// ── slots (um por material candidato do mapa) ────────────────────────

		// Material que nao e piso pelo nome (parede, acabamento, telhado, prop) mas
		// e csgo_environment(_blend): so recebe a neve por direcao da face.
		constexpr std::uint8_t k_tier_facing = 6;

		[[nodiscard]] bool env_like( family fam ) noexcept
		{
			return fam == family::env || fam == family::env_blend;
		}

		constexpr std::size_t k_slots = 4096;
		constexpr std::uint16_t k_not_floor = 0xFFFF;
		constexpr std::size_t k_create_cap = 6000; // por mapa
		constexpr std::size_t k_clone_cache = 4;   // assinaturas guardadas por slot/modo

		struct cached_clone
		{
			std::uintptr_t material{};
			std::uint32_t sig{};
		};

		struct slot
		{
			std::atomic<std::uintptr_t> original{};
			std::atomic<std::uintptr_t> snow{};      // clone em uso (render le)
			std::atomic<std::uintptr_t> wet{};
			std::atomic<std::uint32_t> snow_sig{};
			std::atomic<std::uint32_t> wet_sig{};
			std::atomic<std::uint32_t> snow_failed_sig{};
			std::atomic<std::uint32_t> wet_failed_sig{};
			std::atomic<std::uint8_t> request{}; // bit0 neve, bit1 molhado
			std::atomic<std::uint8_t> tier{};
			// Escritos e lidos so pela thread do jogo.
			family fam{};
			char shader[ 48 ]{};
			char name[ 112 ]{};
			// Clones ja construidos neste mapa por assinatura: voltar o slider
			// pra um valor visitado reusa, nao constroi de novo.
			std::array<cached_clone, k_clone_cache> snow_cache{};
			std::array<cached_clone, k_clone_cache> wet_cache{};
			std::uint8_t snow_cache_next{};
			std::uint8_t wet_cache_next{};
		};

		std::array<slot, k_slots> g_slots{};
		std::atomic<std::uint32_t> g_slot_count{};

		// ── tabelas publicadas (escritor unico = thread do jogo) ─────────────
		// Open addressing, so insercao; limpa so no level_shutdown. O jogo grava
		// value e DEPOIS key (release); o render le key (acquire) e value. Sem
		// lock, sem alocacao, sem ler memoria do engine no render.
		constexpr std::size_t k_table_size = 16384; // potencia de 2
		constexpr std::size_t k_table_limit = 12000;
		constexpr std::size_t k_max_probe = 64;

		struct verdict_entry
		{
			std::atomic<std::uintptr_t> key{};
			std::atomic<std::uint16_t> value{ k_not_floor };
		};

		[[nodiscard]] std::size_t hash_pointer( std::uintptr_t pointer ) noexcept
		{
			std::uint64_t h = pointer;
			h ^= h >> 33;
			h *= 0xFF51AFD7ED558CCDull;
			h ^= h >> 33;
			return static_cast< std::size_t >( h );
		}

		struct verdict_table
		{
			std::array<verdict_entry, k_table_size> entries{};
			std::size_t used{};          // thread do jogo
			std::atomic<bool> full{};

			// Qualquer thread. false = ainda sem veredito.
			[[nodiscard]] bool find( std::uintptr_t key, std::uint16_t& value ) const
			{
				auto index = hash_pointer( key );
				for ( std::size_t step = 0; step < k_max_probe; ++step, ++index )
				{
					const auto& entry = entries[ index & ( k_table_size - 1 ) ];
					const auto stored = entry.key.load( std::memory_order_acquire );
					if ( stored == key )
					{
						value = entry.value.load( std::memory_order_relaxed );
						return true;
					}
					if ( !stored ) return false;
				}
				return false;
			}

			// Thread do jogo.
			bool insert( std::uintptr_t key, std::uint16_t value )
			{
				if ( used >= k_table_limit )
				{
					full.store( true, std::memory_order_relaxed );
					return false;
				}
				auto index = hash_pointer( key );
				for ( std::size_t step = 0; step < k_max_probe; ++step, ++index )
				{
					auto& entry = entries[ index & ( k_table_size - 1 ) ];
					const auto stored = entry.key.load( std::memory_order_relaxed );
					if ( stored == key ) return true;
					if ( stored ) continue;
					entry.value.store( value, std::memory_order_relaxed );
					entry.key.store( key, std::memory_order_release );
					++used;
					return true;
				}
				return false;
			}

			void clear( )
			{
				for ( auto& entry : entries )
				{
					entry.key.store( 0, std::memory_order_release );
					entry.value.store( k_not_floor, std::memory_order_relaxed );
				}
				used = 0;
				full.store( false, std::memory_order_relaxed );
			}
		};

		verdict_table g_materials{};   // material -> indice do slot | k_not_floor
		verdict_table g_objects{};     // scene object -> bits k_obj_*

		// ── filas de pendentes (render -> jogo) ──────────────────────────────
		// Direto-mapeadas pelo hash do ponteiro: o mesmo desconhecido visto em
		// todo draw cai sempre no mesmo slot (dedup de graca). Colisao so
		// sobrescreve — o perdedor volta no proximo frame.
		constexpr std::size_t k_pending = 4096; // menos colisao no primeiro frame do mapa
		std::array<std::atomic<std::uintptr_t>, k_pending> g_pending{};
		std::atomic<bool> g_pending_dirty{};
		std::array<std::atomic<std::uintptr_t>, k_pending> g_pending_objects{};
		std::array<std::atomic<std::uintptr_t>, k_pending> g_pending_object_material{}; // so pro log
		std::atomic<bool> g_pending_objects_dirty{};

		void enqueue( std::uintptr_t material )
		{
			auto& pending = g_pending[ hash_pointer( material ) & ( k_pending - 1 ) ];
			if ( pending.load( std::memory_order_relaxed ) != material )
			{
				pending.store( material, std::memory_order_relaxed );
			}
			if ( !g_pending_dirty.load( std::memory_order_relaxed ) )
			{
				g_pending_dirty.store( true, std::memory_order_relaxed );
			}
		}

		void enqueue_object( std::uintptr_t object, std::uintptr_t material )
		{
			const auto index = hash_pointer( object ) & ( k_pending - 1 );
			auto& pending = g_pending_objects[ index ];
			if ( pending.load( std::memory_order_relaxed ) != object )
			{
				g_pending_object_material[ index ].store( material, std::memory_order_relaxed );
				pending.store( object, std::memory_order_relaxed );
			}
			if ( !g_pending_objects_dirty.load( std::memory_order_relaxed ) )
			{
				g_pending_objects_dirty.store( true, std::memory_order_relaxed );
			}
		}

		// Esvazia uma fila com orcamento. false = sobrou (dirty religado).
		template < typename Handler >
		void drain_queue( std::array<std::atomic<std::uintptr_t>, k_pending>& queue, std::atomic<bool>& dirty,
			std::chrono::steady_clock::time_point deadline, int max_items, Handler&& handler )
		{
			if ( !dirty.exchange( false, std::memory_order_relaxed ) )
			{
				return;
			}
			int done = 0;
			for ( std::size_t i = 0; i < k_pending; ++i )
			{
				auto& pending = queue[ i ];
				if ( !pending.load( std::memory_order_relaxed ) ) continue;
				if ( done >= max_items || std::chrono::steady_clock::now( ) >= deadline )
				{
					dirty.store( true, std::memory_order_relaxed ); // resto no proximo tick
					return;
				}
				const auto value = pending.exchange( 0, std::memory_order_relaxed );
				if ( !value ) continue;
				handler( value, i );
				++done;
			}
		}

		// ── objetos de cena: ceu aberto + forma ──────────────────────────────
		// Layout por RE (ida_work/cs2_20261007/sceneobject_bounds.md,
		// scenesystem.dll 2026-10-07):
		//   primitiva +0x18 = CSceneObject* dono do draw; +0x00 (SO em aggregate)
		//     = lista de fragmentos visiveis do frame {+0x10 u16* idx, +0x24 u32 n}
		//     — memoria do alocador por frame, so vale durante o draw.
		//   CSceneObject +0x20 = registro de bounds de MUNDO (48 B: mins f4, maxs
		//     f4, flags, +0x28 back == obj; o array realoca e libera o antigo, por
		//     isso o back e conferido); +0x80 bit 0x20 = bounds infinitos; +0xB8 =
		//     scene world (0 = sem bounds).
		//   CAggregateSceneObject (geometria do mapa): AABB de MUNDO por fragmento
		//     (32 B: mins xyz, pad, maxs xyz, pad) no array de +0x180, contagens em
		//     +0x178 e +0x194; dado do mapa, estavel enquanto ele vive.
		// O voto de layout por floats (10-07 manha) saiu: a caixa nunca esteve
		// dentro do objeto.
		//
		// Quem le o que:
		//   jogo   -> objeto (vtable, registro, fragmentos) com vmem; caixas
		//             copiadas 1x; traces pra cima; vereditos publicados.
		//   render -> so +0x18 e, em primitiva de aggregate JA registrado, a lista
		//             de fragmentos visiveis (o mesmo que o DrawArray do aggregate le
		//             nesse draw), com teto de contagem e indice < nº de fragmentos.
		// Sem veredito: nome de piso aplica provisorio (aparece na hora); o teste
		// so corrige. Primitiva de aggregate decide por maioria dos fragmentos
		// visiveis ja testados (filtrar a lista esconderia geometria; ver o .md).
		constexpr std::uint16_t k_obj_known = 1;
		constexpr std::uint16_t k_obj_outdoor = 2;
		constexpr std::uint16_t k_obj_vertical = 4;
		constexpr std::uint16_t k_obj_flat = 8;
		constexpr std::uint16_t k_obj_aggregate = 0x8000; // valor = flag | slot do aggregate
		constexpr std::uint16_t k_obj_provisional = k_obj_known | 0x10; // sem caixa: nome aplica, generico nao
		constexpr float k_trace_length = 4096.0f;
		constexpr float k_open_distance = 640.0f;
		constexpr std::uintptr_t k_sky_mask = 0x1c3003;

		constexpr std::uintptr_t k_obj_bounds_record = 0x20;
		constexpr std::uintptr_t k_obj_flags = 0x80;
		constexpr std::uint64_t k_obj_flag_infinite_bounds = 0x20;
		constexpr std::uintptr_t k_obj_scene_world = 0xB8;
		constexpr std::uintptr_t k_record_back = 0x28;
		constexpr std::uintptr_t k_agg_fragment_count_a = 0x178;
		constexpr std::uintptr_t k_agg_fragment_bounds = 0x180;
		constexpr std::uintptr_t k_agg_fragment_count_b = 0x194;
		constexpr std::uintptr_t k_list_indices = 0x10;
		constexpr std::uintptr_t k_list_count = 0x24;
		constexpr std::uint32_t k_list_cap = 4096;

		enum class sky_state : std::uint8_t { unresolved, on, off };
		std::atomic<sky_state> g_sky{ sky_state::unresolved }; // vale pra sessao
		std::uintptr_t g_aggregate_vtable{};                     // thread do jogo (antes do store de g_sky)

		struct object_box
		{
			float mins[ 3 ]{};
			float maxs[ 3 ]{};
		};

		[[nodiscard]] bool valid_box( const object_box& b ) noexcept
		{
			int sized = 0;
			for ( int i = 0; i < 3; ++i )
			{
				if ( !std::isfinite( b.mins[ i ] ) || !std::isfinite( b.maxs[ i ] ) ) return false;
				if ( std::fabs( b.mins[ i ] ) > 65536.0f || std::fabs( b.maxs[ i ] ) > 65536.0f ) return false;
				const auto extent = b.maxs[ i ] - b.mins[ i ];
				if ( extent < 0.0f || extent > 65536.0f ) return false;
				if ( extent > 0.5f ) ++sized;
			}
			return sized >= 1;
		}

		// Thread do jogo, 1x por sessao: vtable do aggregate por RTTI (o RVA do
		// .md, 0x5E4628, so entra no log pra conferencia).
		void resolve_sky( )
		{
			if ( g_sky.load( std::memory_order_relaxed ) != sky_state::unresolved ) return;
			const auto base = memory::get_module_base( "scenesystem.dll" );
			const auto vtable = base ? memory::find_vtable_by_rtti( base, "CAggregateSceneObject" ) : 0;
			if ( !vtable )
			{
				g_sky.store( sky_state::off, std::memory_order_release );
				diag::writef( diag::level::warning, "[world snow] CAggregateSceneObject vtable not found -> sky test OFF (name-only)" );
				logging::console::print( xs( "[world snow] sky test unavailable (aggregate vtable not found)" ) );
				return;
			}
			g_aggregate_vtable = vtable;
			g_sky.store( sky_state::on, std::memory_order_release );
			diag::writef( diag::level::info, "[world snow] CAggregateSceneObject vtable at scenesystem+0x%llX (RE 2026-10-07: +0x5E4628)",
				static_cast< unsigned long long >( vtable - base ) );
		}

		// ── vereditos por fragmento de aggregate ─────────────────────────────

		constexpr std::size_t k_max_aggregates = 2048;
		constexpr std::size_t k_max_fragments = std::size_t{ 1 } << 19;
		constexpr std::uint8_t k_frag_known = 1;
		constexpr std::uint8_t k_frag_outdoor = 2;
		constexpr std::uint8_t k_frag_vertical = 4;
		constexpr std::uint8_t k_frag_flat = 8;

		struct aggregate_slot
		{
			std::atomic<std::uintptr_t> object{};  // publicado por ultimo (release)
			std::atomic<std::uint32_t> count{};
			std::atomic<std::uint32_t> base{};     // inicio em g_fragments
			std::vector<object_box> boxes{};       // thread do jogo (copia das caixas)
		};
		std::array<aggregate_slot, k_max_aggregates> g_aggregates{};
		std::uint32_t g_aggregate_count{};          // thread do jogo
		std::array<std::atomic<std::uint8_t>, k_max_fragments> g_fragments{};
		std::uint32_t g_fragments_used{};           // thread do jogo

		// Fila de prioridade render -> jogo: fragmentos VISIVEIS sem veredito.
		std::array<std::atomic<std::uint32_t>, k_pending> g_pending_fragments{};
		std::atomic<bool> g_pending_fragments_dirty{};

		void enqueue_fragment( std::uint32_t slot, std::uint32_t fragment )
		{
			const auto key = ( ( slot + 1 ) << 16 ) | ( fragment & 0xFFFF );
			auto& pending = g_pending_fragments[ hash_pointer( key ) & ( k_pending - 1 ) ];
			if ( pending.load( std::memory_order_relaxed ) != key )
			{
				pending.store( key, std::memory_order_relaxed );
			}
			if ( !g_pending_fragments_dirty.load( std::memory_order_relaxed ) )
			{
				g_pending_fragments_dirty.store( true, std::memory_order_relaxed );
			}
		}

		// Render: 1 = maioria dos fragmentos visiveis ja testados aceita clima,
		// 0 = nao, -1 = sem informacao (provisorio).
		// facing: neve por direcao da face — parede/fragmento em pe tambem vale
		// (o shader so pinta o que olha pra cima); so o teto decide.
		[[nodiscard]] int aggregate_verdict( std::uintptr_t mesh, std::uintptr_t object, std::uint32_t slot, bool generic, bool facing )
		{
			if ( slot >= k_max_aggregates ) return -1;
			const auto& a = g_aggregates[ slot ];
			if ( a.object.load( std::memory_order_acquire ) != object ) return -1;
			const auto count = a.count.load( std::memory_order_relaxed );
			const auto base = a.base.load( std::memory_order_relaxed );
			if ( !count || base + count > k_max_fragments ) return -1;

			// Mesmas leituras do DrawArray do aggregate neste draw: lista do
			// frame (+0x00), contagem (+0x24) e indices u16 (+0x10).
			const auto list = memory::safe_read<std::uintptr_t>( mesh );
			if ( !list || !*list ) return -1;
			const auto n = memory::safe_read<std::uint32_t>( *list + k_list_count );
			const auto indices = memory::safe_read<std::uintptr_t>( *list + k_list_indices );
			if ( !n || !indices || !*indices || *n == 0 || *n > k_list_cap ) return -1;

			std::uint32_t known = 0, yes = 0;
			for ( std::uint32_t k = 0; k < *n; ++k )
			{
				const auto fragment = memory::safe_read<std::uint16_t>( *indices + k * sizeof( std::uint16_t ) );
				if ( !fragment ) return known ? ( yes * 2 >= known ? 1 : 0 ) : -1;
				if ( *fragment >= count ) continue;
				const auto v = g_fragments[ base + *fragment ].load( std::memory_order_relaxed );
				if ( !( v & k_frag_known ) )
				{
					enqueue_fragment( slot, *fragment );
					continue;
				}
				++known;
				if ( facing ? ( v & k_frag_outdoor ) != 0
					: ( v & k_frag_outdoor ) && !( v & k_frag_vertical ) && ( !generic || ( v & k_frag_flat ) ) ) ++yes;
			}
			if ( !known ) return -1;
			return yes * 2 >= known ? 1 : 0;
		}

		// ── teste de ceu (thread do jogo) ────────────────────────────────────

		std::uint32_t g_tick_traces{};  // thread do jogo (estatistica do tick)
		std::uint64_t g_sky_traces{};   // thread do jogo (total do mapa)

		struct sky_sample
		{
			int open{};
			int total{};
			float min_hit{ 1.0e9f };
			float max_hit{};
		};

		// from_floor: fragmento de mapa — o chao fica embaixo da caixa (um
		// fragmento de sala inclui o teto), entao o raio sai de mins.z + 8; se
		// nascer dentro de solido, refaz de cima da caixa. Prop: de cima.
		[[nodiscard]] sky_sample sky_test( const object_box& b, bool from_floor )
		{
			sky_sample out{};
			const auto pawn = systems::g_local.get( ).pawn;
			const auto dx = b.maxs[ 0 ] - b.mins[ 0 ];
			const auto dy = b.maxs[ 1 ] - b.mins[ 1 ];
			const auto top = b.maxs[ 2 ] + 6.0f;
			const auto bottom = from_floor ? std::min( b.mins[ 2 ] + 8.0f, top ) : top;
			const auto cast_from = [ & ]( float x, float y, float z, float& fraction ) -> bool
				{
					const auto result = systems::g_tracing.trace( math::vector3{ x, y, z }, math::vector3{ x, y, z + k_trace_length }, pawn, k_sky_mask );
					++g_tick_traces;
					++g_sky_traces;
					if ( !std::isfinite( result.fraction ) ) return false;
					fraction = std::clamp( result.fraction, 0.0f, 1.0f );
					return true;
				};
			const auto cast = [ & ]( float u, float v )
				{
					const auto x = b.mins[ 0 ] + dx * u;
					const auto y = b.mins[ 1 ] + dy * v;
					float fraction{};
					if ( !cast_from( x, y, bottom, fraction ) ) { ++out.total; return; }
					if ( from_floor && fraction < 0.001f && bottom < top && !cast_from( x, y, top, fraction ) ) { ++out.total; return; }
					++out.total;
					const auto hit = fraction * k_trace_length;
					out.min_hit = std::min( out.min_hit, hit );
					out.max_hit = std::max( out.max_hit, hit );
					if ( fraction >= 0.999f || hit >= k_open_distance ) ++out.open;
				};
			const auto wide = std::max( dx, dy );
			if ( wide <= 128.0f )
			{
				cast( 0.5f, 0.5f ); // pequeno: 1 raio
				return out;
			}
			if ( wide <= 512.0f )
			{
				cast( 0.5f, 0.5f );
				cast( 0.2f, 0.2f ); cast( 0.8f, 0.2f ); cast( 0.2f, 0.8f ); cast( 0.8f, 0.8f );
				return out;
			}
			const int n = wide > 1024.0f ? 4 : 3;
			for ( int i = 0; i < n; ++i )
			{
				for ( int j = 0; j < n; ++j )
				{
					cast( ( static_cast< float >( i ) + 0.5f ) / static_cast< float >( n ), ( static_cast< float >( j ) + 0.5f ) / static_cast< float >( n ) );
				}
			}
			return out;
		}

		struct shape
		{
			bool vertical{};
			bool flat{};
		};

		[[nodiscard]] shape shape_of( const object_box& box ) noexcept
		{
			const auto dx = box.maxs[ 0 ] - box.mins[ 0 ];
			const auto dy = box.maxs[ 1 ] - box.mins[ 1 ];
			const auto dz = box.maxs[ 2 ] - box.mins[ 2 ];
			const auto thin = std::min( dx, dy );
			const auto wide = std::max( dx, dy );
			shape out{};
			// Painel/porta/tabua em pe: alto e fino (o "piso" na vertical do A).
			out.vertical = dz > 32.0f && thin < 48.0f && dz > 1.5f * std::max( thin, 1.0f );
			// "Plano" libera material GENERICO (sem nome de piso): estrito.
			out.flat = dz <= 24.0f || ( dz <= 96.0f && dz <= 0.15f * wide );
			return out;
		}

		// Estatistica (thread do jogo).
		std::uint32_t g_object_logs{};
		std::uint32_t g_object_count{};
		std::uint32_t g_object_outdoor{};
		std::uint32_t g_fragment_total{};
		std::uint32_t g_fragment_tested{};
		std::uint32_t g_fragment_outdoor{};
		std::uint32_t g_fragment_vertical{};
		std::chrono::steady_clock::time_point g_sky_started{};
		bool g_sky_started_set{};
		bool g_sky_done_logged{};

		[[nodiscard]] const char* slot_name_of( std::uintptr_t material );

		// Fila de trabalho do teste (thread do jogo): fragmentos e objetos
		// comuns, do mais perto da camera pro mais longe.
		struct sky_work
		{
			std::uintptr_t object{};          // objeto comum (0 = fragmento)
			std::uintptr_t material{};        // so pro log
			std::uint32_t aggregate{};        // slot (fragmento)
			std::uint32_t fragment{};
			object_box box{};
			float distance2{};
		};
		std::vector<sky_work> g_work{};                                  // thread do jogo
		std::unordered_map<std::uintptr_t, std::uint8_t> g_work_seen{};  // thread do jogo (objetos)
		bool g_work_dirty{};                                             // thread do jogo
		math::vector3 g_work_sorted_at{};                                // thread do jogo
		std::chrono::steady_clock::time_point g_work_sorted_time{};      // thread do jogo

		void test_fragment( std::uint32_t slot, std::uint32_t fragment )
		{
			auto& a = g_aggregates[ slot ];
			const auto base = a.base.load( std::memory_order_relaxed );
			auto& cell = g_fragments[ base + fragment ];
			if ( cell.load( std::memory_order_relaxed ) & k_frag_known ) return;
			const auto& box = a.boxes[ fragment ];
			const auto form = shape_of( box );
			const auto sky = sky_test( box, true );
			const bool outdoor = sky.total > 0 && sky.open * 2 >= sky.total;
			std::uint8_t verdict = k_frag_known;
			if ( outdoor ) verdict |= k_frag_outdoor;
			if ( form.vertical ) verdict |= k_frag_vertical;
			if ( form.flat ) verdict |= k_frag_flat;
			cell.store( verdict, std::memory_order_release );
			++g_fragment_tested;
			if ( outdoor ) ++g_fragment_outdoor;
			if ( form.vertical ) ++g_fragment_vertical;
		}

		void test_object( const sky_work& w )
		{
			const auto form = shape_of( w.box );
			const auto sky = sky_test( w.box, false );
			const bool outdoor = sky.total > 0 && sky.open * 2 >= sky.total;
			std::uint16_t verdict = k_obj_known;
			if ( outdoor ) verdict |= k_obj_outdoor;
			if ( form.vertical ) verdict |= k_obj_vertical;
			if ( form.flat ) verdict |= k_obj_flat;
			(void) g_objects.insert( w.object, verdict );
			++g_object_count;
			if ( outdoor ) ++g_object_outdoor;
			if ( g_object_logs++ < 300 )
			{
				const auto& box = w.box;
				diag::writef( diag::level::info,
					"[world snow] obj %p mat='%s' box=(%.0f %.0f %.0f)-(%.0f %.0f %.0f) dist=%.0f open=%d/%d hit=[%.0f..%.0f] -> %s%s%s",
					reinterpret_cast< void* >( w.object ), slot_name_of( w.material ),
					box.mins[ 0 ], box.mins[ 1 ], box.mins[ 2 ], box.maxs[ 0 ], box.maxs[ 1 ], box.maxs[ 2 ],
					std::sqrt( w.distance2 ), sky.open, sky.total, sky.min_hit > 1.0e8f ? 0.0f : sky.min_hit, sky.max_hit,
					outdoor ? "outdoor" : "indoor", form.vertical ? " vertical" : "", form.flat ? " flat" : "" );
			}
		}

		[[nodiscard]] bool read_box( std::uintptr_t address, std::size_t max_offset, object_box& out )
		{
			const auto mins = vmem::read<std::array<float, 3>>( address );
			const auto maxs = vmem::read<std::array<float, 3>>( address + max_offset );
			if ( !mins || !maxs ) return false;
			for ( int i = 0; i < 3; ++i ) { out.mins[ i ] = ( *mins )[ i ]; out.maxs[ i ] = ( *maxs )[ i ]; }
			return valid_box( out );
		}

		void register_aggregate( std::uintptr_t object )
		{
			const auto count_a = vmem::read<std::uint32_t>( object + k_agg_fragment_count_a );
			const auto count_b = vmem::read<std::uint32_t>( object + k_agg_fragment_count_b );
			std::uintptr_t bounds{};
			const auto n = count_a && count_b ? std::min( *count_a, *count_b ) : 0u;
			if ( !n || n > 65535 || !vmem::pointer( object + k_agg_fragment_bounds, bounds )
				|| !vmem::readable( bounds, static_cast< std::size_t >( n ) * 32 ) )
			{
				diag::writef( diag::level::warning, "[world snow] aggregate %p unreadable (counts %u/%u) -> provisional",
					reinterpret_cast< void* >( object ), count_a ? *count_a : 0u, count_b ? *count_b : 0u );
				(void) g_objects.insert( object, k_obj_provisional );
				return;
			}
			if ( g_aggregate_count >= k_max_aggregates || g_fragments_used + n > k_max_fragments )
			{
				(void) g_objects.insert( object, k_obj_provisional );
				return;
			}

			const auto slot = g_aggregate_count++;
			auto& a = g_aggregates[ slot ];
			a.boxes.assign( n, object_box{} );
			const auto base = g_fragments_used;
			g_fragments_used += n;
			std::uint32_t valid = 0;
			for ( std::uint32_t i = 0; i < n; ++i )
			{
				auto& cell = g_fragments[ base + i ];
				if ( read_box( bounds + static_cast< std::uintptr_t >( i ) * 32, 0x10, a.boxes[ i ] ) )
				{
					cell.store( 0, std::memory_order_relaxed );
					++valid;
				}
				else
				{
					cell.store( static_cast< std::uint8_t >( k_frag_known | k_frag_outdoor ), std::memory_order_relaxed ); // provisorio
				}
			}
			a.base.store( base, std::memory_order_relaxed );
			a.count.store( n, std::memory_order_relaxed );
			a.object.store( object, std::memory_order_release );
			(void) g_objects.insert( object, static_cast< std::uint16_t >( k_obj_aggregate | slot ) );
			g_fragment_total += n;

			const auto camera = systems::g_view.origin( );
			for ( std::uint32_t i = 0; i < n; ++i )
			{
				if ( g_fragments[ base + i ].load( std::memory_order_relaxed ) & k_frag_known ) continue;
				sky_work w{};
				w.aggregate = slot;
				w.fragment = i;
				w.box = a.boxes[ i ];
				const float c[ 3 ]{ 0.5f * ( w.box.mins[ 0 ] + w.box.maxs[ 0 ] ) - camera.x, 0.5f * ( w.box.mins[ 1 ] + w.box.maxs[ 1 ] ) - camera.y,
					0.5f * ( w.box.mins[ 2 ] + w.box.maxs[ 2 ] ) - camera.z };
				w.distance2 = c[ 0 ] * c[ 0 ] + c[ 1 ] * c[ 1 ] + c[ 2 ] * c[ 2 ];
				g_work.push_back( w );
			}
			g_work_dirty = true;
			if ( !g_sky_started_set )
			{
				g_sky_started_set = true;
				g_sky_started = std::chrono::steady_clock::now( );
			}
			diag::writef( diag::level::info, "[world snow] aggregate #%u %p fragments=%u valid=%u (counts %u/%u)",
				slot, reinterpret_cast< void* >( object ), n, valid, *count_a, *count_b );
		}

		// Objeto novo visto pelo render (thread do jogo).
		void take_object( std::uintptr_t object, std::uintptr_t material )
		{
			std::uint16_t known{};
			if ( g_objects.find( object, known ) ) return;
			if ( g_work_seen.size( ) > 16384 || !g_work_seen.emplace( object, 1 ).second ) return;

			std::uintptr_t vtable{};
			if ( !vmem::readable( object, 0xC0 ) || !vmem::pointer( object, vtable ) )
			{
				(void) g_objects.insert( object, k_obj_provisional );
				return;
			}
			if ( vtable == g_aggregate_vtable )
			{
				register_aggregate( object );
				return;
			}

			// Objeto comum: registro de bounds de mundo, com as tres validacoes.
			std::uintptr_t record{}, world{};
			const auto flags = vmem::read<std::uint64_t>( object + k_obj_flags );
			object_box box{};
			const auto back = vmem::pointer( object + k_obj_bounds_record, record ) ? vmem::read<std::uintptr_t>( record + k_record_back ) : std::nullopt;
			if ( !vmem::pointer( object + k_obj_scene_world, world ) || !flags || ( *flags & k_obj_flag_infinite_bounds )
				|| !record || !back || *back != object || !read_box( record, 0x10, box ) )
			{
				(void) g_objects.insert( object, k_obj_provisional );
				return;
			}
			sky_work w{};
			w.object = object;
			w.material = material;
			w.box = box;
			const auto camera = systems::g_view.origin( );
			const float c[ 3 ]{ 0.5f * ( box.mins[ 0 ] + box.maxs[ 0 ] ) - camera.x, 0.5f * ( box.mins[ 1 ] + box.maxs[ 1 ] ) - camera.y,
				0.5f * ( box.mins[ 2 ] + box.maxs[ 2 ] ) - camera.z };
			w.distance2 = c[ 0 ] * c[ 0 ] + c[ 1 ] * c[ 1 ] + c[ 2 ] * c[ 2 ];
			g_work.push_back( w );
			g_work_dirty = true;
		}

		void resort_work( std::chrono::steady_clock::time_point now )
		{
			if ( g_work.empty( ) ) return;
			const auto camera = systems::g_view.origin( );
			const float m[ 3 ]{ camera.x - g_work_sorted_at.x, camera.y - g_work_sorted_at.y, camera.z - g_work_sorted_at.z };
			const bool moved = m[ 0 ] * m[ 0 ] + m[ 1 ] * m[ 1 ] + m[ 2 ] * m[ 2 ] > 256.0f * 256.0f;
			if ( !g_work_dirty && !moved ) return;
			if ( now - g_work_sorted_time < std::chrono::milliseconds{ 250 } && !g_work_dirty ) return;
			for ( auto& w : g_work )
			{
				const float c[ 3 ]{ 0.5f * ( w.box.mins[ 0 ] + w.box.maxs[ 0 ] ) - camera.x, 0.5f * ( w.box.mins[ 1 ] + w.box.maxs[ 1 ] ) - camera.y,
					0.5f * ( w.box.mins[ 2 ] + w.box.maxs[ 2 ] ) - camera.z };
				w.distance2 = c[ 0 ] * c[ 0 ] + c[ 1 ] * c[ 1 ] + c[ 2 ] * c[ 2 ];
			}
			std::sort( g_work.begin( ), g_work.end( ),
				[ ]( const sky_work& a, const sky_work& b ) { return a.distance2 > b.distance2; } ); // perto no FIM
			g_work_dirty = false;
			g_work_sorted_at = camera;
			g_work_sorted_time = now;
		}

		// Uma passada por tick: fragmentos visiveis sem veredito primeiro, depois
		// objetos novos do render, depois a fila do mais perto pro mais longe.
		void process_objects( std::chrono::steady_clock::time_point deadline, int max_drain )
		{
			if ( !systems::g_local.get( ).pawn ) return; // traces precisam do jogo vivo
			resolve_sky( );
			if ( g_sky.load( std::memory_order_relaxed ) != sky_state::on )
			{
				g_work.clear( );
				return;
			}

			if ( g_pending_fragments_dirty.exchange( false, std::memory_order_relaxed ) )
			{
				for ( auto& pending : g_pending_fragments )
				{
					if ( !pending.load( std::memory_order_relaxed ) ) continue;
					if ( std::chrono::steady_clock::now( ) >= deadline )
					{
						g_pending_fragments_dirty.store( true, std::memory_order_relaxed );
						break;
					}
					const auto key = pending.exchange( 0, std::memory_order_relaxed );
					if ( !key ) continue;
					const auto slot = ( key >> 16 ) - 1;
					const auto fragment = key & 0xFFFF;
					if ( slot >= g_aggregate_count || fragment >= g_aggregates[ slot ].boxes.size( ) ) continue;
					test_fragment( slot, fragment );
				}
			}

			drain_queue( g_pending_objects, g_pending_objects_dirty, deadline, max_drain,
				[ ]( std::uintptr_t object, std::size_t index )
				{
					take_object( object, g_pending_object_material[ index ].load( std::memory_order_relaxed ) );
				} );

			const auto now = std::chrono::steady_clock::now( );
			resort_work( now );
			while ( !g_work.empty( ) && std::chrono::steady_clock::now( ) < deadline )
			{
				const auto w = g_work.back( );
				g_work.pop_back( );
				if ( w.object ) test_object( w );
				else if ( w.aggregate < g_aggregate_count && w.fragment < g_aggregates[ w.aggregate ].boxes.size( ) ) test_fragment( w.aggregate, w.fragment );
			}

			if ( g_work.empty( ) && g_sky_started_set && !g_sky_done_logged && g_fragment_total )
			{
				g_sky_done_logged = true;
				const auto spent = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now( ) - g_sky_started ).count( );
				const auto pct = g_fragment_tested ? 100.0 * g_fragment_outdoor / g_fragment_tested : 0.0;
				diag::writef( diag::level::info,
					"[world snow] sky test done: aggregates=%u fragments=%u tested=%u outdoor=%.0f%% vertical=%u | objects=%u outdoor=%u | traces=%llu in %.0f ms",
					g_aggregate_count, g_fragment_total, g_fragment_tested, pct, g_fragment_vertical, g_object_count, g_object_outdoor,
					static_cast< unsigned long long >( g_sky_traces ), spent );
				logging::console::print( xs( "[world snow] sky test: {} aggregates, {} fragments ({:.0f}% outdoor) in {:.0f} ms" ),
					g_aggregate_count, g_fragment_total, pct, spent );
			}
		}

		// ── registro de material (thread do jogo) ────────────────────────────

		std::unordered_map<std::uintptr_t, std::uint8_t> g_attempts{}; // thread do jogo
		std::uint32_t g_floor_logs{};        // thread do jogo
		std::uint32_t g_dump_logs{};         // thread do jogo
		bool g_probe_logged{};               // thread do jogo
		bool g_slots_full_warned{};          // thread do jogo

		const char* slot_name_of( std::uintptr_t material )
		{
			std::uint16_t index{};
			if ( !material || !g_materials.find( material, index ) || index == k_not_floor
				|| index >= g_slot_count.load( std::memory_order_relaxed ) ) return "?";
			return g_slots[ index ].name;
		}

		void register_material( std::uintptr_t material )
		{
			std::uint16_t known{};
			if ( g_materials.find( material, known ) )
			{
				return;
			}

			char name[ 192 ]{};
			classification result{};
			if ( !classify( material, name, sizeof( name ), result ) )
			{
				if ( g_attempts.size( ) > 4096 ) g_attempts.clear( );
				if ( ++g_attempts[ material ] >= 3 )
				{
					(void) g_materials.insert( material, k_not_floor ); // ilegivel: fica vanilla
				}
				return;
			}

			// Dump de TODO material desenhado com o clima ligado (1x por mapa):
			// base pra ver por que um chao ficou de fora.
			if ( g_dump_logs++ < 3000 )
			{
				diag::writef( diag::level::info, "[world snow] mat tier=%u family=%s shader=%s why=%s '%s'",
					static_cast< unsigned >( result.tier ), family_name( result.fam ), result.shader[ 0 ] ? result.shader : "?",
					result.why, name );
			}

			if ( result.tier == 0 && env_like( result.fam ) && facing_candidate( name ) )
			{
				result.tier = k_tier_facing;
				result.why = "facing";
			}
			if ( result.tier == 0 || result.fam == family::none )
			{
				(void) g_materials.insert( material, k_not_floor );
				return;
			}

			const auto index = g_slot_count.load( std::memory_order_relaxed );
			if ( index >= k_slots )
			{
				if ( !g_slots_full_warned )
				{
					g_slots_full_warned = true;
					logging::console::print( xs( "[world snow] floor slots full ({}), remaining floors stay vanilla" ), k_slots );
				}
				(void) g_materials.insert( material, k_not_floor );
				return;
			}

			auto& s = g_slots[ index ];
			s.fam = result.fam;
			s.tier.store( result.tier, std::memory_order_relaxed );
			const auto* shader = family_shader( result.fam );
			std::memset( s.shader, 0, sizeof( s.shader ) );
			std::memset( s.name, 0, sizeof( s.name ) );
			std::memcpy( s.shader, shader, std::min( std::strlen( shader ), sizeof( s.shader ) - 1 ) );
			std::memcpy( s.name, name, std::min( std::strlen( name ), sizeof( s.name ) - 1 ) );
			s.snow_cache = {};
			s.wet_cache = {};
			s.snow_cache_next = 0;
			s.wet_cache_next = 0;
			s.snow.store( 0, std::memory_order_relaxed );
			s.wet.store( 0, std::memory_order_relaxed );
			s.snow_sig.store( 0, std::memory_order_relaxed );
			s.wet_sig.store( 0, std::memory_order_relaxed );
			s.snow_failed_sig.store( 0, std::memory_order_relaxed );
			s.wet_failed_sig.store( 0, std::memory_order_relaxed );
			s.request.store( 0, std::memory_order_relaxed );
			s.original.store( material, std::memory_order_release );
			g_slot_count.store( index + 1, std::memory_order_release );
			if ( !g_materials.insert( material, static_cast< std::uint16_t >( index ) ) )
			{
				return; // tabela cheia: slot orfao, inofensivo (ninguem acha)
			}

			if ( !g_probe_logged )
			{
				g_probe_logged = true;
				diag::writef( diag::level::info, "[world snow] shader name from material table: %s",
					result.shader_from_probe ? "probe ok" : "probe failed, signature fallback (csgo_complex floors skipped)" );
			}
			if ( g_floor_logs++ < 600 )
			{
				diag::writef( diag::level::info, "[world snow] floor #%u tier=%u family=%s '%s'",
					static_cast< unsigned >( index ), static_cast< unsigned >( result.tier ), result.why, name );
			}
		}

		std::uint32_t g_tick_classified{}; // thread do jogo (estatistica do tick)

		void drain_pending( std::chrono::steady_clock::time_point deadline, int max_items )
		{
			drain_queue( g_pending, g_pending_dirty, deadline, max_items,
				[ ]( std::uintptr_t material, std::size_t ) { register_material( material ); ++g_tick_classified; } );
		}

		// ── criacao do clone (thread do jogo) ────────────────────────────────

		[[nodiscard]] const char* flat_gloss_for( float reflection ) noexcept
		{
			if ( reflection > 0.75f ) return k_flat_gloss[ 0 ];
			if ( reflection > 0.5f ) return k_flat_gloss[ 1 ];
			if ( reflection > 0.25f ) return k_flat_gloss[ 2 ];
			return k_flat_gloss[ 3 ];
		}

		void apply_snow( family fam, override_set& o, const mode_state& m )
		{
			const std::array<float, 4> white{ 1.0f, 1.0f, 1.0f, 0.0f };
			const std::array<float, 4> tint{ m.snow_color[ 0 ], m.snow_color[ 1 ], m.snow_color[ 2 ], 0.0f };
			o.set_vector( "g_vColorTint", tint );

			switch ( fam )
			{
			case family::env:
			case family::env_blend:
				for ( int layer = 1; layer <= 3; ++layer )
				{
					const auto suffix = std::to_string( layer );
					if ( !o.has( "g_tColor" + suffix ) ) continue;
					o.set_texture( "g_tColor" + suffix, k_snow_env_color );
					o.set_texture( "g_tNormal" + suffix, k_snow_env_normal );
					if ( o.has( "g_tHeight" + suffix ) ) o.set_texture( "g_tHeight" + suffix, k_snow_env_height );
					o.set_int( "g_nColorCorrectionMode" + suffix, 0 );
					o.set_vector( "g_vTextureColorTint" + suffix, white );
					o.set_int( "g_bMetalness" + suffix, 0 );
					o.set_float( "g_fTextureRoughnessBrightness" + suffix, 1.0f - 0.55f * m.sparkle );
					o.set_float( "g_fTextureRoughnessContrast" + suffix, 1.0f );
					// Brilho de cristal de gelo do proprio shader (g_bSnowLayerN, igual
					// ao snow_cover_1/snow_fresh do cbble).
					o.set_int( "g_bSnowLayer" + suffix, 1 );
				}
				if ( o.has( "F_SHARED_COLOR_OVERLAY" ) ) o.set_int( "F_SHARED_COLOR_OVERLAY", 0 );
				o.set_float( "g_flSnowGlintIntensity", 2.0f * m.sparkle );
				o.set_float( "g_flSnowGlintSparkle", 1.0f );
				o.set_float( "g_flSnowGlintTwinkleAmount", 0.02f );
				o.set_float( "g_flSnowGlintTwinkleSpeed", 5.0f );
				break;

			case family::lmg:
				o.set_texture( "g_tColor", k_snow_color );
				o.set_texture( "g_tLayer1NormalRoughness", k_snow_normal );
				o.set_vector( "g_vLayer1Tint", white );
				if ( o.has( "g_tLayer2Color" ) ) o.set_texture( "g_tLayer2Color", k_snow_color );
				if ( o.has( "g_tLayer2NormalRoughness" ) ) o.set_texture( "g_tLayer2NormalRoughness", k_snow_normal );
				if ( o.has( "g_vLayer2Tint" ) ) o.set_vector( "g_vLayer2Tint", white );
				o.set_float( "g_flMetalness", 0.0f );
				if ( o.has( "F_DETAILTEXTURE" ) ) o.set_int( "F_DETAILTEXTURE", 0 );
				if ( m.sparkle > 0.3f )
				{
					o.set_int( "F_SPECULAR_INDIRECT", 1 );
					o.set_int( "F_SPECULAR_DIRECT", 1 );
				}
				break;

			case family::complex:
			case family::vlg:
				o.set_texture( "g_tColor", k_snow_color );
				o.set_texture( "g_tNormal", k_snow_normal );
				if ( fam == family::vlg && o.has( "g_tMetalness" ) ) o.set_texture( "g_tMetalness", k_default_metal );
				if ( o.has( "F_METALNESS_TEXTURE" ) ) o.set_int( "F_METALNESS_TEXTURE", 0 );
				if ( fam == family::complex ) o.set_float( "g_flMetalness", 0.0f );
				if ( o.has( "F_TINT_MASK" ) ) o.set_int( "F_TINT_MASK", 0 );
				if ( o.has( "F_DETAIL_TEXTURE" ) ) o.set_int( "F_DETAIL_TEXTURE", 0 );
				if ( o.has( "F_DECAL_TEXTURE" ) ) o.set_int( "F_DECAL_TEXTURE", 0 );
				if ( fam == family::vlg && m.sparkle > 0.3f )
				{
					o.set_int( "F_SPECULAR_INDIRECT", 1 );
					o.set_int( "F_SPECULAR_DIRECT", 1 );
				}
				break;

			default:
				break;
			}
		}

		// Neve por direcao da face, copiada dos *_snow_blend do de_cbble (vmat_c
		// decodificados 2026-11-17, ex. brick_wall_12a_snow_blend_1):
		//   shader csgo_environment_blend, F_USE_NEW_BLENDING, camada de neve N com
		//   F_BLEND_BY_FACING_DIRECTION_N = 1, g_bSnowLayerN = 1,
		//   g_nVertexColorModeN = 2 (a camada de neve NAO segue a pintura de vertice
		//   — e o que faltava no dead-end de 10-07), spread ~0.5, softness ~0.2.
		// csgo_environment (1 camada) vira _blend com a neve na camada 2: o layout
		// de vertice dos dois e identico (VertexPaintBlendParams/TexCoord2 nos
		// dois); _blend de 2 camadas ganha a 3; de 3 camadas tem a 3 trocada.
		void apply_facing( family fam, override_set& o, const mode_state& m )
		{
			const int layer = fam == family::env ? 2 : 3;
			const auto n = std::to_string( layer );
			if ( layer == 3 ) o.set_int( "F_ENABLE_LAYER_3", 1 );
			o.set_int( "F_USE_NEW_BLENDING", 1 );
			o.set_int( "F_BLEND_BY_FACING_DIRECTION_" + n, 1 );
			o.set_int( "g_bSnowLayer" + n, 1 );
			o.set_int( "g_nVertexColorMode" + n, 2 );
			o.set_int( "g_bMetalness" + n, 0 );
			o.set_int( "g_bModelTint" + n, 0 );
			if ( o.has( "g_nUVSet1" ) ) o.set_int( "g_nUVSet" + n, o.integer( "g_nUVSet1", 1 ) );

			o.set_texture( "g_tColor" + n, k_snow_env_color );
			o.set_texture( "g_tNormal" + n, k_snow_env_normal );
			o.set_texture( "g_tHeight" + n, k_snow_env_blend_height );

			const std::array<float, 4> tint{ m.snow_color[ 0 ], m.snow_color[ 1 ], m.snow_color[ 2 ], 0.0f };
			o.set_vector( "g_vTextureColorTint" + n, tint );
			o.set_vector( "g_vTexCoordScale" + n, { 1.0f, 1.0f, 0.0f, 0.0f } );
			o.set_vector( "g_vTexCoordCenter" + n, { 0.5f, 0.5f, 0.0f, 0.0f } );
			o.set_vector( "g_vTexCoordOffset" + n, { 0.0f, 0.0f, 0.0f, 0.0f } );
			o.set_float( "g_flTexCoordRotation" + n, 0.0f );

			o.set_float( "g_flFacingDirectionMaskSpread" + n, m.spread );
			o.set_float( "g_vFacingDirectionMaskSoftness" + n, 0.22f );
			o.set_float( "g_vFacingDirectionMaskNormalMapStrength" + n, 0.85f );
			o.set_float( "g_flHorizontalSurfaceTolerance", 32.0f );
			o.set_float( "g_flBlendSoftness" + n, 0.08f );
			o.set_float( "g_flHeightMapScale" + n, 2.0f );
			o.set_float( "g_flHeightMapZeroPoint" + n, 0.576f );
			o.set_float( "g_flUnderlyingHeightMapInfluence" + n, 0.047f );
			o.set_float( "g_flAOCombine" + n, 1.0f );
			o.set_float( "g_flAOReplace" + n, 0.0f );
			o.set_float( "g_flNormalCombine" + n, 1.0f );
			o.set_float( "g_flNormalReplace" + n, 0.0f );
			o.set_float( "g_flRoughnessCombine" + n, 1.0f );
			o.set_float( "g_flRoughnessReplace" + n, 0.0f );
			o.set_float( "g_flWetnessDarkeningStrength" + n, 1.0f );

			o.set_float( "g_flSnowGlintIntensity", 2.0f * m.sparkle );
			o.set_float( "g_flSnowGlintSparkle", 1.0f );
			o.set_float( "g_flSnowGlintTwinkleAmount", 0.02f );
			o.set_float( "g_flSnowGlintTwinkleSpeed", 5.0f );
		}

		void apply_wet( family fam, override_set& o, const mode_state& m )
		{
			// Molhado escurece o albedo (agua absorve) e alisa a superficie: o
			// reflexo especular vem dos cubemaps e luzes do proprio mapa.
			// 10-07: era 0.18 + 0.22*refl — piso de ladrilho claro/escuro (A da
			// mirage) virava xadrez preto e branco. Escurecer menos e deixar a
			// lamina d'agua (roughness) fazer o "molhado".
			const float darken = 1.0f - ( 0.10f + 0.12f * m.reflection );
			const auto scaled = [ darken ]( std::array<float, 4> v )
				{
					v[ 0 ] *= darken; v[ 1 ] *= darken; v[ 2 ] *= darken;
					return v;
				};
			const std::array<float, 4> white{ 1.0f, 1.0f, 1.0f, 0.0f };

			switch ( fam )
			{
			case family::env:
			case family::env_blend:
				// Constantes de runtime do csgo_environment: mantem normal map e
				// a variacao da roughness da textura (contraste = "patches").
				for ( int layer = 1; layer <= 3; ++layer )
				{
					const auto suffix = std::to_string( layer );
					if ( !o.has( "g_tColor" + suffix ) ) continue;
					const auto mode_key = "g_nColorCorrectionMode" + suffix;
					const bool corrected = o.integer( mode_key, 0 ) == 1;
					const auto brightness = corrected ? o.scalar( "g_fTextureColorBrightness" + suffix, 1.0f ) : 1.0f;
					const auto saturation = corrected ? o.scalar( "g_fTextureColorSaturation" + suffix, 1.0f ) : 1.0f;
					const auto contrast = corrected ? o.scalar( "g_fTextureColorContrast" + suffix, 1.0f ) : 1.0f;
					o.set_int( mode_key, 1 );
					o.set_float( "g_fTextureColorBrightness" + suffix, brightness * darken );
					o.set_float( "g_fTextureColorSaturation" + suffix, saturation * 1.05f );
					o.set_float( "g_fTextureColorContrast" + suffix, contrast );
					if ( !corrected ) o.set_vector( "g_vTextureColorTint" + suffix, white );
					// Contraste da roughness era x(1 + 1.5*patches): em ladrilho com
					// roughness diferente por peca, as escuras viravam espelho preto e
					// as claras ficavam foscas (xadrez). Teto bem mais baixo.
					o.set_float( "g_fTextureRoughnessBrightness" + suffix,
						o.scalar( "g_fTextureRoughnessBrightness" + suffix, 1.0f ) * ( 1.0f - 0.6f * m.reflection ) );
					o.set_float( "g_fTextureRoughnessContrast" + suffix,
						o.scalar( "g_fTextureRoughnessContrast" + suffix, 1.0f ) * ( 1.0f + 0.35f * m.patches ) );
				}
				break;

			case family::lmg:
			{
				o.set_vector( "g_vLayer1Tint", scaled( o.vector( "g_vLayer1Tint", white ) ) );
				const bool layered = o.has( "g_tLayer2NormalRoughness" );
				if ( layered ) o.set_vector( "g_vLayer2Tint", scaled( o.vector( "g_vLayer2Tint", white ) ) );
				if ( m.reflection > 0.05f )
				{
					// Normal plana e lisa = lamina d'agua. "patches" alto num blend
					// de 2 camadas: so a camada 2 vira poca (segue a pintura de
					// vertice do artista), a 1 fica so escurecida.
					// 10-11 (xadrez amarelo/preto no neon): o especular DIRETO do lmg
					// vem do lightmap direcional, um texel por quadrado; num espelho
					// (roughness 10/255, reflection > .5) cada texel estoura ou apaga.
					// Sem F_SPECULAR_DIRECT forcado e roughness >= 20/255 (o que o
					// silent hill usava e ficou liso); o reflexo vem do cubemap.
					const auto* gloss = flat_gloss_for( std::min( m.reflection, 0.5f ) );
					if ( !( layered && m.patches >= 0.5f ) ) o.set_texture( "g_tLayer1NormalRoughness", gloss );
					if ( layered ) o.set_texture( "g_tLayer2NormalRoughness", gloss );
					o.set_int( "F_SPECULAR_INDIRECT", 1 );
					if ( o.has( "F_SPECULAR_DIRECT" ) ) o.set_int( "F_SPECULAR_DIRECT", 0 );
				}
				break;
			}

			case family::complex:
			case family::vlg:
				o.set_vector( "g_vColorTint", scaled( o.vector( "g_vColorTint", white ) ) );
				if ( m.reflection > 0.05f )
				{
					o.set_texture( "g_tNormal", flat_gloss_for( m.reflection ) );
					if ( fam == family::vlg )
					{
						o.set_int( "F_SPECULAR_INDIRECT", 1 );
						o.set_int( "F_SPECULAR_DIRECT", 1 );
					}
				}
				break;

			default:
				break;
			}
		}

		// ── estado da thread do jogo ─────────────────────────────────────────

		std::size_t g_precache_next{};          // thread do jogo
		bool g_textures_ready{};                // thread do jogo
		std::uint32_t g_seen_snow_sig{};        // thread do jogo
		std::uint32_t g_seen_wet_sig{};         // thread do jogo
		std::chrono::steady_clock::time_point g_snow_sig_since{};
		std::chrono::steady_clock::time_point g_wet_sig_since{};
		std::size_t g_created{};                // thread do jogo
		std::size_t g_failed{};                 // thread do jogo
		std::size_t g_reused{};                 // thread do jogo (clone do cache, sem build)
		bool g_was_on{};                        // thread do jogo
		bool g_new_map{ true };                 // thread do jogo (primeiro tick depois do level_shutdown)
		std::chrono::steady_clock::time_point g_warm_until{};
		double g_tick_build_ms{};               // thread do jogo (soma do tick)
		double g_tick_build_max_ms{};           // thread do jogo (maior build do tick)

		// Metrica do "quanto demora pra aparecer" (10-07): do enable / mapa
		// novo ate nao faltar clima em nenhum draw por 30 ticks seguidos.
		struct warmup_stats
		{
			bool active{};
			const char* trigger{ "" };
			std::chrono::steady_clock::time_point start{};
			double textures_ms{ -1.0 };
			double first_clone_ms{ -1.0 };
			int ticks{};
			int missing_ticks{};
			int clean_streak{};
			int classified{};
			int builds{};
			double build_total_ms{};
			double build_max_ms{};
			int traces{};
		};
		warmup_stats g_warm{};                   // thread do jogo
		std::atomic<bool> g_frame_missing{};     // render -> jogo

		[[nodiscard]] double ms_since( std::chrono::steady_clock::time_point start )
		{
			return std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now( ) - start ).count( );
		}
		std::uint32_t g_build_cursor{};         // thread do jogo
		std::uint32_t g_map_serial{};           // thread do jogo
		bool g_cap_warned{};                    // thread do jogo
		std::chrono::steady_clock::time_point g_next_summary{};
		std::size_t g_reported_created{ static_cast< std::size_t >( -1 ) };
		std::uint32_t g_build_logs{};           // thread do jogo
		bool g_facing_kv_logged{};              // thread do jogo (1x por sessao)
		std::vector<param> g_param_scratch{};   // thread do jogo

		// Uma textura por frame: o precache e sincrono e algumas tem ~1.3 MB.
		[[nodiscard]] bool ensure_textures( )
		{
			if ( g_textures_ready ) return true;
			if ( !can_precache( ) )
			{
				return false;
			}
			// Todas de uma vez no primeiro tick do enable / mapa (antes era 1 por
			// frame, 10 frames sem nenhum clone). Custo medido no warm-up.
			const auto start = std::chrono::steady_clock::now( );
			while ( g_precache_next < k_precache_list.size( ) )
			{
				precache_texture( k_precache_list[ g_precache_next++ ] );
			}
			g_textures_ready = true;
			const auto spent = ms_since( start );
			if ( g_warm.active ) g_warm.textures_ms = spent;
			diag::writef( diag::level::info, "[world snow] game snow/wet textures precached (%zu) in %.2f ms", k_precache_list.size( ), spent );
			return true;
		}

		[[nodiscard]] std::uintptr_t build_clone( slot& s, std::uintptr_t original, bool snow, const mode_state& m )
		{
			if ( g_created >= k_create_cap )
			{
				if ( !g_cap_warned )
				{
					g_cap_warned = true;
					logging::console::print( xs( "[world snow] material cap reached ({} this map) — rebuilds paused until map change" ), k_create_cap );
				}
				return 0;
			}

			if ( !read_params( original, g_param_scratch ) )
			{
				return 0;
			}

			override_set overrides{ g_param_scratch };
			const bool facing = snow && m.tops && env_like( s.fam );
			if ( facing ) apply_facing( s.fam, overrides, m );
			else if ( snow ) apply_snow( s.fam, overrides, m );
			else apply_wet( s.fam, overrides, m );
			const auto kv = overrides.build( facing ? "csgo_environment_blend.vfx" : s.shader );

			const auto signature = snow ? m.snow_sig : m.wet_sig;
			const auto name = std::format( "materials/amphs_world/{}_{}_{:x}_{:08x}.vmat",
				snow ? "snow" : "wet", g_map_serial, original, signature );
			const auto build_start = std::chrono::steady_clock::now( );
			const auto material = systems::materials::load( kv.c_str( ), name.c_str( ) );
			const auto build_ms = ms_since( build_start );
			g_tick_build_ms += build_ms;
			g_tick_build_max_ms = std::max( g_tick_build_max_ms, build_ms );
			++g_created;
			if ( g_build_logs++ < 300 )
			{
				diag::writef( diag::level::info, "[world %s] %s '%s' family=%s%s kv=%zu %.2f ms -> %p",
					snow ? "snow" : "wet", material ? "built" : "FAILED", s.name, family_name( s.fam ), facing ? " facing" : "",
					kv.size( ), build_ms, reinterpret_cast< void* >( material ) );
				// KV inteiro do 1o clone por direcao: pra conferir o combo no log.
				if ( facing && !g_facing_kv_logged )
				{
					g_facing_kv_logged = true;
					// writef corta em 2 KB: manda em pedacos.
					for ( std::size_t at = 0; at < kv.size( ); at += 1800 )
					{
						const auto part = kv.substr( at, 1800 );
						diag::writef( diag::level::info, "[world snow] facing kv %zu: %s", at / 1800, part.c_str( ) );
					}
				}
			}
			return material;
		}

	} // namespace

	bool active( )
	{
		return snow_wanted( ) || tops_only_wanted( ) || wet_wanted( );
	}

	void on_draw( std::uintptr_t batch, int batch_count )
	{
		if ( !batch || batch_count <= 0 || batch_count > ( 1 << 20 ) )
		{
			return;
		}

		const auto mode = current_mode( );
		if ( !mode.snow && !mode.wet )
		{
			return;
		}

		bool missing = false; // algum chao deste batch ficou sem clima (metrica de warm-up)
		for ( int i = 0; i < batch_count; ++i )
		{
			// Primitiva do scenesystem: 0x70 bytes, material em +0x20 e copia em +0x28.
			// Unica leitura de memoria do engine no render: o array que o proprio
			// DrawArray recebeu (mesmo acesso do world chams), nunca o material.
			const auto mesh = batch + static_cast< std::size_t >( i ) * 0x70;
			const auto material = memory::safe_read<std::uintptr_t>( mesh + 0x20 );
			if ( !material || !*material )
			{
				continue;
			}

			// So lookup: nenhuma leitura do material aqui (thread de render).
			std::uint16_t index{};
			if ( !g_materials.find( *material, index ) )
			{
				if ( !g_materials.full.load( std::memory_order_relaxed ) )
				{
					enqueue( *material ); // jogo classifica; este draw fica vanilla
					missing = true;
				}
				continue;
			}
			if ( index == k_not_floor || index >= g_slot_count.load( std::memory_order_acquire ) )
			{
				continue;
			}

			auto& s = g_slots[ index ];
			if ( s.original.load( std::memory_order_acquire ) != *material )
			{
				continue;
			}

			const auto tier = s.tier.load( std::memory_order_relaxed );
			const bool generic_world = tier == k_tier_generic_world;
			const bool generic_prop = tier == k_tier_generic_prop;
			const bool generic = generic_world || generic_prop;
			const auto sky = g_sky.load( std::memory_order_relaxed );
			// Neve por direcao da face: todo material env(_blend) ao ar livre, o
			// shader escolhe onde pousa. Sem teste de ceu, nao (pintaria dentro
			// de casa): cai na regra antiga de piso. s.fam foi escrito antes do
			// store release de original/slot_count (acquire acima).
			const bool facing = mode.snow && mode.tops && env_like( s.fam ) && sky != sky_state::off;
			// Genericos so com teste de ceu de verdade.
			if ( ( generic || tier == k_tier_facing ) && sky == sky_state::off )
			{
				continue;
			}
			const bool want_snow = mode.snow
				&& ( facing || ( generic_prop ? mode.objects : generic_world ? mode.snow_tier >= 3 : tier <= mode.snow_tier ) );
			const bool want_wet = mode.wet && !generic_prop
				&& ( generic_world ? mode.wet_tier >= 3 : tier <= mode.wet_tier );
			if ( !want_snow && !want_wet )
			{
				continue;
			}

			// Ceu aberto + forma, por scene object (+0x18 da primitiva) e, em
			// aggregate, pelos fragmentos visiveis deste draw. Sem veredito:
			// nome de piso aplica PROVISORIO (aparece na hora); generico espera.
			if ( sky != sky_state::off )
			{
				const auto object = memory::safe_read<std::uintptr_t>( mesh + 0x18 );
				std::uint16_t verdict{};
				const bool have = object && *object && g_objects.find( *object, verdict );
				int decision = -1; // -1 sem informacao, 0 nao, 1 sim
				if ( !have )
				{
					if ( object && *object && !g_objects.full.load( std::memory_order_relaxed ) )
					{
						enqueue_object( *object, *material );
					}
				}
				else if ( verdict & k_obj_aggregate )
				{
					decision = aggregate_verdict( mesh, *object, verdict & 0x7FFFu, generic, facing && want_snow );
				}
				else if ( verdict != k_obj_provisional )
				{
					decision = facing && want_snow ? ( ( verdict & k_obj_outdoor ) ? 1 : 0 )
						: ( verdict & k_obj_outdoor ) && !( verdict & k_obj_vertical ) && ( !generic || ( verdict & k_obj_flat ) ) ? 1 : 0;
				}
				if ( decision == 0 )
				{
					continue;
				}
				// Sem veredito: generico e neve por direcao esperam o teste (a
				// por direcao pintaria piso/parapeito de dentro de casa).
				if ( decision < 0 && ( generic || facing ) )
				{
					if ( !have || ( verdict & k_obj_aggregate ) ) missing = true;
					continue;
				}
			}

			const bool use_snow = want_snow; // senao, molhado (want_wet garantido acima)

			const std::uint8_t bit = use_snow ? 1u : 2u;
			const auto replacement = use_snow ? s.snow.load( std::memory_order_acquire ) : s.wet.load( std::memory_order_acquire );
			const auto built_sig = use_snow ? s.snow_sig.load( std::memory_order_relaxed ) : s.wet_sig.load( std::memory_order_relaxed );
			if ( !replacement || built_sig != ( use_snow ? mode.snow_sig : mode.wet_sig ) )
			{
				// Pede (ou repede) o clone; o velho, se houver, segue desenhando.
				if ( !( s.request.load( std::memory_order_relaxed ) & bit ) )
				{
					s.request.fetch_or( bit, std::memory_order_relaxed );
				}
			}
			if ( !replacement )
			{
				missing = true;
				continue;
			}

			(void) memory::safe_write<std::uintptr_t>( mesh + 0x20, replacement );
			(void) memory::safe_write<std::uintptr_t>( mesh + 0x28, replacement );
		}
		if ( missing && !g_frame_missing.load( std::memory_order_relaxed ) )
		{
			g_frame_missing.store( true, std::memory_order_relaxed );
		}
	}

	void on_frame_stage( )
	{
		const auto mode = current_mode( );
		const auto now = std::chrono::steady_clock::now( );
		if ( !mode.snow && !mode.wet )
		{
			if ( g_was_on )
			{
				g_was_on = false;
				g_seen_snow_sig = 0;
				g_seen_wet_sig = 0;
				g_warm.active = false;
			}
			return;
		}

		// Warm-up: enable ou mapa novo ganham orcamento maior por 3 s.
		if ( !g_was_on || g_new_map )
		{
			g_warm = {};
			g_warm.active = true;
			g_warm.trigger = g_new_map ? "map load" : "enable";
			g_warm.start = now;
			g_warm_until = now + std::chrono::seconds{ 3 };
			g_was_on = true;
			g_new_map = false;
		}
		const bool warm = now < g_warm_until;

		// Estado das paginas so vale dentro deste tick.
		vmem::reset_cache( );
		g_tick_classified = 0;
		g_tick_traces = 0;
		g_tick_build_ms = 0.0;
		g_tick_build_max_ms = 0.0;
		(void) ensure_textures( );
		drain_pending( now + std::chrono::microseconds{ warm ? 4000 : 1000 }, warm ? 2048 : 128 );
		process_objects( std::chrono::steady_clock::now( ) + std::chrono::microseconds{ warm ? 4000 : 1500 }, warm ? 4096 : 512 );

		const auto count = g_slot_count.load( std::memory_order_acquire );
		if ( g_textures_ready && count )
		{
			// Primeira assinatura depois de enable/mapa: sem espera. So mudanca
			// de slider espera assentar (cada passo viraria um clone por chao).
			constexpr auto k_settle = std::chrono::milliseconds{ 450 };
			if ( mode.snow && mode.snow_sig != g_seen_snow_sig )
			{
				g_snow_sig_since = g_seen_snow_sig ? now : now - k_settle;
				g_seen_snow_sig = mode.snow_sig;
			}
			if ( mode.wet && mode.wet_sig != g_seen_wet_sig )
			{
				g_wet_sig_since = g_seen_wet_sig ? now : now - k_settle;
				g_seen_wet_sig = mode.wet_sig;
			}
			const bool snow_ready = mode.snow && now - g_snow_sig_since >= k_settle;
			const bool wet_ready = mode.wet && now - g_wet_sig_since >= k_settle;

			// Clones construidos ADIANTADO: todo slot com nome de piso dentro da
			// cobertura atual (sem esperar o primeiro draw pedir). Generico so
			// sob pedido do render (precisa de objeto plano ao ar livre).
			const auto deadline = std::chrono::steady_clock::now( ) + std::chrono::microseconds{ warm ? 8000 : 2500 };
			const int max_builds = warm ? 64 : 8;
			int builds = 0;
			for ( int pass = 0; pass < 2 && builds < max_builds; ++pass )
			{
				for ( std::uint32_t index = 0; index < count && builds < max_builds; ++index )
				{
					if ( std::chrono::steady_clock::now( ) >= deadline ) break;
					auto& s = g_slots[ index ];
					const auto original = s.original.load( std::memory_order_acquire );
					if ( !original ) continue;
					const auto tier = s.tier.load( std::memory_order_relaxed );
					const bool generic = tier == k_tier_generic_world || tier == k_tier_generic_prop;
					// Neve por direcao (todo env do mapa, centenas): so sob pedido do
					// render, como os genericos — nada de clonar o que nao aparece.
					const bool on_request = generic || tier == k_tier_facing || ( mode.snow && mode.tops && env_like( s.fam ) );
					if ( on_request != ( pass == 1 ) ) continue;
					const auto request = s.request.load( std::memory_order_relaxed );
					const bool snow_wanted_here = mode.snow && ( on_request ? ( request & 1 ) != 0 : tier <= mode.snow_tier );
					const bool wet_wanted_here = mode.wet && !snow_wanted_here
						&& ( generic ? ( request & 2 ) != 0 : tier <= mode.wet_tier );

					const auto handle = [ & ]( bool snow )
						{
							const std::uint8_t bit = snow ? 1u : 2u;
							const auto want = snow ? mode.snow_sig : mode.wet_sig;
							auto& built = snow ? s.snow : s.wet;
							auto& built_sig = snow ? s.snow_sig : s.wet_sig;
							auto& failed_sig = snow ? s.snow_failed_sig : s.wet_failed_sig;
							auto& cache = snow ? s.snow_cache : s.wet_cache;
							auto& cache_next = snow ? s.snow_cache_next : s.wet_cache_next;
							const auto done = [ & ]( ) { s.request.fetch_and( static_cast< std::uint8_t >( ~bit ), std::memory_order_relaxed ); };
							if ( ( built.load( std::memory_order_relaxed ) && built_sig.load( std::memory_order_relaxed ) == want )
								|| failed_sig.load( std::memory_order_relaxed ) == want )
							{
								done( );
								return;
							}
							for ( const auto& entry : cache )
							{
								if ( entry.material && entry.sig == want )
								{
									built_sig.store( want, std::memory_order_relaxed );
									built.store( entry.material, std::memory_order_release );
									++g_reused;
									done( );
									return;
								}
							}
							if ( g_created >= k_create_cap && built.load( std::memory_order_relaxed ) )
							{
								done( );
								return;
							}
							const auto material = build_clone( s, original, snow, mode );
							++builds;
							if ( g_warm.active ) ++g_warm.builds;
							if ( material )
							{
								if ( g_warm.active && g_warm.first_clone_ms < 0.0 ) g_warm.first_clone_ms = ms_since( g_warm.start );
								cache[ cache_next++ % k_clone_cache ] = { material, want };
								built_sig.store( want, std::memory_order_relaxed );
								built.store( material, std::memory_order_release );
							}
							else
							{
								failed_sig.store( want, std::memory_order_relaxed );
								++g_failed;
							}
							done( );
						};

					if ( snow_wanted_here && snow_ready ) handle( true );
					if ( wet_wanted_here && wet_ready && builds < max_builds ) handle( false );
				}
			}
		}

		// Metrica do warm-up.
		const bool missing = g_frame_missing.exchange( false, std::memory_order_relaxed );
		if ( g_warm.active )
		{
			++g_warm.ticks;
			g_warm.classified += static_cast< int >( g_tick_classified );
			g_warm.traces += static_cast< int >( g_tick_traces );
			g_warm.build_total_ms += g_tick_build_ms;
			g_warm.build_max_ms = std::max( g_warm.build_max_ms, g_tick_build_max_ms );
			if ( missing ) { ++g_warm.missing_ticks; g_warm.clean_streak = 0; }
			else ++g_warm.clean_streak;
			const auto elapsed = ms_since( g_warm.start );
			if ( g_warm.clean_streak >= 30 || elapsed > 30000.0 )
			{
				g_warm.active = false;
				diag::writef( diag::level::info,
					"[world snow] warm-up (%s): steady at %.0f ms%s | textures %.1f ms | first clone %.0f ms | ticks %d, with missing floors %d | "
					"classified %d | clones %d (total %.1f ms, max %.2f ms) | objects %u (%u outdoor), fragments %u/%u tested, traces %d | sky test %s",
					g_warm.trigger, elapsed, g_warm.clean_streak >= 30 ? "" : " (TIMEOUT)", g_warm.textures_ms, g_warm.first_clone_ms,
					g_warm.ticks, g_warm.missing_ticks, g_warm.classified, g_warm.builds, g_warm.build_total_ms, g_warm.build_max_ms,
					g_object_count, g_object_outdoor, g_fragment_tested, g_fragment_total, g_warm.traces,
					g_sky.load( std::memory_order_relaxed ) == sky_state::on ? "on"
					: g_sky.load( std::memory_order_relaxed ) == sky_state::unresolved ? "unresolved" : "off" );
				logging::console::print( xs( "[world snow] ready in {:.0f} ms ({} clones, {} ticks with missing floors)" ),
					elapsed, g_warm.builds, g_warm.missing_ticks );
			}
		}

		// Resumo no console, no maximo a cada 2 s e so quando mudou.
		if ( now >= g_next_summary && g_created + g_reused + g_object_count + g_fragment_tested != g_reported_created )
		{
			g_next_summary = now + std::chrono::seconds{ 2 };
			g_reported_created = g_created + g_reused + g_object_count + g_fragment_tested;
			logging::console::print( xs( "[world {}] slots={} built={} reused={} failed={} objects={} fragments={}/{} (snow tier<={} wet tier<={})" ),
				mode.snow ? "snow" : "wet", count, g_created - g_failed, g_reused, g_failed, g_object_count, g_fragment_tested, g_fragment_total,
				static_cast< unsigned >( mode.snow_tier ), static_cast< unsigned >( mode.wet_tier ) );
		}
	}

	void on_level_shutdown( )
	{
		// Ordem: slots primeiro (render que ainda tenha um indice velho ve
		// original == 0 e desiste), depois a tabela e a fila.
		g_slot_count.store( 0, std::memory_order_release );
		for ( auto& s : g_slots )
		{
			s.original.store( 0, std::memory_order_release );
			s.snow.store( 0, std::memory_order_relaxed );
			s.wet.store( 0, std::memory_order_relaxed );
			s.snow_sig.store( 0, std::memory_order_relaxed );
			s.wet_sig.store( 0, std::memory_order_relaxed );
			s.snow_failed_sig.store( 0, std::memory_order_relaxed );
			s.wet_failed_sig.store( 0, std::memory_order_relaxed );
			s.request.store( 0, std::memory_order_relaxed );
			s.tier.store( 0, std::memory_order_relaxed );
		}
		g_materials.clear( );
		g_objects.clear( );
		for ( auto& pending : g_pending )
		{
			pending.store( 0, std::memory_order_relaxed );
		}
		for ( auto& pending : g_pending_objects )
		{
			pending.store( 0, std::memory_order_relaxed );
		}
		g_pending_dirty.store( false, std::memory_order_relaxed );
		g_pending_objects_dirty.store( false, std::memory_order_relaxed );
		for ( auto& s : g_slots )
		{
			s.snow_cache = {};
			s.wet_cache = {};
		}
		g_object_logs = 0;
		g_object_count = 0;
		g_object_outdoor = 0;
		g_dump_logs = 0;
		g_reused = 0;
		// Aggregates: objeto primeiro (render que ainda ache o slot ve != e
		// desiste), depois contagens e vereditos dos fragmentos.
		for ( std::uint32_t i = 0; i < g_aggregate_count && i < k_max_aggregates; ++i )
		{
			g_aggregates[ i ].object.store( 0, std::memory_order_release );
			g_aggregates[ i ].count.store( 0, std::memory_order_relaxed );
			g_aggregates[ i ].boxes = {};
		}
		for ( std::uint32_t i = 0; i < g_fragments_used && i < k_max_fragments; ++i )
		{
			g_fragments[ i ].store( 0, std::memory_order_relaxed );
		}
		for ( auto& pending : g_pending_fragments )
		{
			pending.store( 0, std::memory_order_relaxed );
		}
		g_pending_fragments_dirty.store( false, std::memory_order_relaxed );
		g_aggregate_count = 0;
		g_fragments_used = 0;
		g_fragment_total = 0;
		g_fragment_tested = 0;
		g_fragment_outdoor = 0;
		g_fragment_vertical = 0;
		g_sky_traces = 0;
		g_sky_started_set = false;
		g_sky_done_logged = false;
		g_work = {};
		g_work_seen.clear( );
		g_work_dirty = false;
		g_new_map = true;
		g_seen_snow_sig = 0;
		g_seen_wet_sig = 0;
		g_warm.active = false;
		g_frame_missing.store( false, std::memory_order_relaxed );
		g_attempts.clear( );
		g_slots_full_warned = false;
		g_floor_logs = 0;
		vmem::reset_cache( );

		// Texturas e materiais criados morrem com o mapa: precache de novo no
		// proximo, e o nome dos clones leva o serial do mapa (nunca reusa nome).
		g_textures_ready = false;
		g_precache_next = 0;
		g_created = 0;
		g_failed = 0;
		g_cap_warned = false;
		g_build_cursor = 0;
		g_build_logs = 0;
		g_reported_created = static_cast< std::size_t >( -1 );
		++g_map_serial;
		g_param_scratch.clear( );
	}

} // namespace features::world::surface_weather
