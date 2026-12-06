#pragma once

// Pecas comuns de quem troca material do MAPA no draw do scenesystem por um
// clone no MESMO shader (surface_weather.cpp: neve/molhado; world_theme.cpp:
// texturas de tema). Extraido de surface_weather.cpp em 2026-10-14.
//
// Regras (crash 2026-10-07 00:15, ver surface_weather.cpp): tudo aqui roda SO
// na thread do jogo; nenhuma leitura de material sem VirtualQuery antes (vmem);
// nada de excecao; std::format so com formato fixo.

#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <protection/game_addresses.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace features::world::material_clone {

	inline constexpr const char* k_kv3_header =
		"<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} "
		"format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";

	// ── leitura VALIDADA da memoria do engine (SO thread do jogo) ────────────
	// Antes de qualquer deref, VirtualQuery tem que dizer pagina comitada e
	// legivel (cache por pagina; quem usa zera a cada tick com reset_cache).
	namespace vmem {

		inline constexpr std::uintptr_t k_min = 0x10000;
		inline constexpr std::uintptr_t k_max = 0x00007FFFFFFEFFFFull;
		inline constexpr std::uintptr_t k_page = 0x1000;

		struct page_state
		{
			std::uintptr_t page{};
			std::uint8_t state{}; // 0 vazio, 1 legivel, 2 nao
		};
		inline std::array<page_state, 256> g_pages{}; // thread do jogo

		inline void reset_cache( ) { g_pages.fill( {} ); }

		[[nodiscard]] inline bool protect_readable( DWORD protect ) noexcept
		{
			if ( protect & ( PAGE_GUARD | PAGE_NOACCESS ) ) return false;
			return ( protect & ( PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ
				| PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY ) ) != 0;
		}

		[[nodiscard]] inline bool page_readable( std::uintptr_t page )
		{
			auto& cached = g_pages[ ( page >> 12 ) & ( g_pages.size( ) - 1 ) ];
			if ( cached.state && cached.page == page ) return cached.state == 1;
			MEMORY_BASIC_INFORMATION info{};
			const bool ok = VirtualQuery( reinterpret_cast< const void* >( page ), &info, sizeof( info ) ) == sizeof( info )
				&& info.State == MEM_COMMIT && protect_readable( info.Protect );
			cached = { page, static_cast< std::uint8_t >( ok ? 1 : 2 ) };
			return ok;
		}

		[[nodiscard]] inline bool readable( std::uintptr_t address, std::size_t size )
		{
			if ( !size || address < k_min || address > k_max || size > k_max - address ) return false;
			const auto first = address & ~( k_page - 1 );
			const auto last = ( address + size - 1 ) & ~( k_page - 1 );
			for ( auto page = first;; page += k_page )
			{
				if ( !page_readable( page ) ) return false;
				if ( page == last ) return true;
			}
		}

		template < typename T >
		[[nodiscard]] std::optional<T> read( std::uintptr_t address )
		{
			if ( !readable( address, sizeof( T ) ) ) return std::nullopt;
			T value{};
			std::memcpy( &value, reinterpret_cast< const void* >( address ), sizeof( T ) );
			return value;
		}

		// Le um ponteiro e exige que ele mesmo caia no intervalo de usuario.
		[[nodiscard]] inline bool pointer( std::uintptr_t address, std::uintptr_t& out )
		{
			const auto value = read<std::uintptr_t>( address );
			if ( !value || *value < k_min || *value > k_max ) return false;
			out = *value;
			return true;
		}

		// String C: ASCII imprimivel, terminada dentro do buffer; cada pagina
		// nova e validada ANTES do byte ser lido. Sem terminador = nao e string.
		[[nodiscard]] inline bool string( std::uintptr_t address, char* out, std::size_t out_size )
		{
			if ( !out || out_size < 2 ) return false;
			out[ 0 ] = 0;
			for ( std::size_t i = 0; i + 1 < out_size; ++i )
			{
				const auto at = address + i;
				if ( ( i == 0 || ( at & ( k_page - 1 ) ) == 0 ) && !readable( at, 1 ) ) return false;
				const auto c = *reinterpret_cast< const volatile char* >( at );
				if ( c == 0 )
				{
					out[ i ] = 0;
					return i > 0;
				}
				const auto u = static_cast< unsigned char >( c );
				if ( u < 0x20 || u > 0x7E ) return false;
				out[ i ] = c;
			}
			out[ out_size - 1 ] = 0;
			return false;
		}

		// Ponteiro de funcao: tem que cair em imagem (DLL) comitada e executavel.
		[[nodiscard]] inline bool code( std::uintptr_t address )
		{
			if ( address < k_min || address > k_max ) return false;
			MEMORY_BASIC_INFORMATION info{};
			if ( VirtualQuery( reinterpret_cast< const void* >( address ), &info, sizeof( info ) ) != sizeof( info ) ) return false;
			return info.State == MEM_COMMIT && info.Type == MEM_IMAGE && !( info.Protect & PAGE_GUARD )
				&& ( info.Protect & ( PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY ) ) != 0;
		}

		// Mesmo layout de systems::materials::read_kv_table (count +0x18,
		// array +0x20, stride 0x40, teto 4096), com o array inteiro validado.
		[[nodiscard]] inline bool kv_table( std::uintptr_t material, int& count, std::uintptr_t& table )
		{
			const auto kv_count = read<int>( material + 0x18 );
			std::uintptr_t kv_array{};
			if ( !kv_count || *kv_count <= 0 || *kv_count > 4096 || !pointer( material + 0x20, kv_array ) ) return false;
			if ( !readable( kv_array, static_cast< std::size_t >( *kv_count ) * 0x40 ) ) return false;
			count = *kv_count;
			table = kv_array;
			return true;
		}

		// Nome do parametro (+0x28), como systems::materials::read_kv_name.
		[[nodiscard]] inline bool kv_name( std::uintptr_t entry, char* out, std::size_t out_size )
		{
			std::uintptr_t name{};
			return pointer( entry + 0x28, name ) && string( name, out, out_size );
		}

		// Caminho da textura, como systems::materials::get_texture_path:
		// handle (+0x10) -> resource (+0x08) -> char*.
		[[nodiscard]] inline bool texture_path( std::uintptr_t entry, char* out, std::size_t out_size )
		{
			std::uintptr_t handle{}, resource{}, path{};
			return pointer( entry + 0x10, handle ) && pointer( handle + 0x08, resource )
				&& pointer( resource, path ) && string( path, out, out_size );
		}

	} // namespace vmem

	// ── familias de shader suportadas ────────────────────────────────────────
	// So shaders cujo clone pode manter o MESMO shader do original (layout de
	// vertice e lightmap identicos). Levantamento dos mapas oficiais:
	// dust2/mirage/anubis/vertigo/office = lightmappedgeneric (+ props
	// vertexlitgeneric), nuke = complex, inferno/ancient/train/italy =
	// environment(_blend).
	enum class family : std::uint8_t { none, env, env_blend, lmg, complex, vlg };

	[[nodiscard]] inline const char* family_shader( family value ) noexcept
	{
		switch ( value )
		{
		case family::env: return "csgo_environment.vfx";
		case family::env_blend: return "csgo_environment_blend.vfx";
		case family::lmg: return "csgo_lightmappedgeneric.vfx";
		case family::complex: return "csgo_complex.vfx";
		case family::vlg: return "csgo_vertexlitgeneric.vfx";
		default: return "";
		}
	}

	[[nodiscard]] inline const char* family_name( family value ) noexcept
	{
		switch ( value )
		{
		case family::env: return "env";
		case family::env_blend: return "env_blend";
		case family::lmg: return "lmg";
		case family::complex: return "complex";
		case family::vlg: return "vlg";
		default: return "none";
		}
	}

	// ── nome do material ─────────────────────────────────────────────────────

	// vfunc 0 do material devolve o nome. Material, vtable e a funcao validados
	// (a funcao tem que estar numa imagem executavel).
	[[nodiscard]] inline bool read_name_pointer( std::uintptr_t material, std::uintptr_t& out )
	{
		std::uintptr_t vtable{}, function{};
		if ( !vmem::readable( material, 0x30 ) || !vmem::pointer( material, vtable )
			|| !vmem::pointer( vtable, function ) || !vmem::code( function ) )
		{
			return false;
		}
		const auto name = reinterpret_cast< const char*( __fastcall* )( std::uintptr_t ) >( function )( material );
		out = reinterpret_cast< std::uintptr_t >( name );
		return out != 0;
	}

	// Nome canonico: minusculo, '/', sem ".vmat"/".vmat_c".
	[[nodiscard]] inline bool material_name( std::uintptr_t material, char* out, std::size_t out_size )
	{
		std::uintptr_t raw{};
		if ( !material || !read_name_pointer( material, raw ) || !vmem::string( raw, out, out_size ) )
		{
			return false;
		}
		std::size_t length = 0;
		for ( ; out[ length ]; ++length )
		{
			auto c = out[ length ];
			if ( c == '\\' ) c = '/';
			else if ( c >= 'A' && c <= 'Z' ) c = static_cast< char >( c + ( 'a' - 'A' ) );
			out[ length ] = c;
		}
		const std::string_view view{ out, length };
		if ( view.ends_with( ".vmat_c" ) ) out[ length - 7 ] = 0;
		else if ( view.ends_with( ".vmat" ) ) out[ length - 5 ] = 0;
		return out[ 0 ] != 0;
	}

	// ── classificacao de chao por nome ───────────────────────────────────────

	[[nodiscard]] inline bool contains( std::string_view text, std::string_view token ) noexcept
	{
		return text.find( token ) != std::string_view::npos;
	}

	[[nodiscard]] inline bool contains_any( std::string_view text, std::span<const std::string_view> tokens ) noexcept
	{
		for ( const auto token : tokens )
		{
			if ( contains( text, token ) ) return true;
		}
		return false;
	}

	// "dirt" que nao seja "dirty" (parede suja nao e chao de terra).
	[[nodiscard]] inline bool has_dirt_word( std::string_view leaf ) noexcept
	{
		for ( auto pos = leaf.find( "dirt" ); pos != std::string_view::npos; pos = leaf.find( "dirt", pos + 1 ) )
		{
			if ( pos + 4 >= leaf.size( ) || leaf[ pos + 4 ] != 'y' ) return true;
		}
		return false;
	}

	// Classes sem palavra de piso no nome (so com teste de ceu + forma do
	// objeto: ver surface_weather on_draw). Generico de mundo entra no nivel 3
	// de cobertura; generico de prop so com "snow on objects".
	inline constexpr std::uint8_t k_tier_generic_world = 4;
	inline constexpr std::uint8_t k_tier_generic_prop = 5;

	// 0 = blacklist (parede/acabamento/decal/...); 1..3 = nivel de cobertura
	// (1 chao externo, 2 + telhados e escadas, 3 + todo piso); 4/5 = generico
	// (mundo/prop) sem palavra de piso. Tokens tirados das listas de material
	// dos 11 mapas oficiais (world nodes de dust2, mirage, inferno, nuke,
	// ancient, anubis, overpass, vertigo, train, italy, office) — relatorio 10-06.
	[[nodiscard]] inline std::uint8_t floor_tier( std::string_view path ) noexcept
	{
		constexpr std::string_view path_veto[]{
			"characters/", "weapons/", "sticker", "skybox", "/sky_", "3dsky", "/effects/", "/particle",
			"/decals/", "/overlays/", "/tools/", "/dev/", "materials/amphs_", "panorama", "/ui/", "/spray", "/blood" };
		if ( contains_any( path, path_veto ) ) return 0;

		const auto slash = path.rfind( '/' );
		const auto leaf = slash == std::string_view::npos ? path : path.substr( slash + 1 );
		if ( leaf.empty( ) ) return 0;

		// Paredes, acabamento, props e tudo que nao e piso. Substring no nome
		// da folha; os falsos positivos conhecidos (campground, playground,
		// background, mudbrick, sandstone, sandbag) ficam aqui de proposito.
		// Cuidado com substring: "tree" casa "street", "arrow" casa "narrow",
		// "door" casa "outdoor"/"indoor" — por isso as grafias com '_' e o
		// tratamento separado de "door" abaixo.
		constexpr std::string_view leaf_veto[]{
			"wall", "wll", "plaster", "ceiling", "trim", "facade", "window", "glass", "column", "pillar",
			"beam", "ornament", "sign", "panel", "duct", "railing", "_rail", "rail_", "fence", "siding",
			"corrugated", "pebbledash", "stucco", "cabinet", "counter", "pylon", "decal", "overlay", "stain_",
			"_stain", "stains", "stripe", "tape", "marking", "_arrow", "arrow_", "logo", "card", "water",
			"liquid", "puddle", "caustic", "foliage", "leaf", "leaves", "tree_", "_tree", "trees", "bush",
			"ivy", "vine", "plant", "flower", "chain", "wire", "cable", "sky", "light", "lamp",
			"glow", "emit", "crate", "barrel", "pipe", "frame", "awning", "fabric", "cloth", "curtain",
			"banner", "poster", "manhole", "drain", "hatch", "grate", "grating", "bench", "table", "chair",
			"shelf", "rope", "ladder", "scaffold", "statue", "sculpt", "fountain", "vent", "dish", "equip",
			"gutter", "dormer", "outlet", "tire", "chalk", "grinder", "cinderblock", "campground", "playground" };
		constexpr std::string_view leaf_veto_more[]{
			"background", "mudbrick", "sandstone", "sandbag", "machine", "mural", "smudge", "_ac_", "_ac0", "_fan", "fan_", "slide_" };
		if ( contains_any( leaf, leaf_veto ) || contains_any( leaf, leaf_veto_more ) ) return 0;
		{
			// "door" sozinho veta; dentro de outdoor/indoor nao.
			std::size_t doors = 0, allowed = 0;
			for ( auto pos = leaf.find( "door" ); pos != std::string_view::npos; pos = leaf.find( "door", pos + 1 ) ) ++doors;
			for ( auto pos = leaf.find( "outdoor" ); pos != std::string_view::npos; pos = leaf.find( "outdoor", pos + 1 ) ) ++allowed;
			for ( auto pos = leaf.find( "indoor" ); pos != std::string_view::npos; pos = leaf.find( "indoor", pos + 1 ) ) ++allowed;
			if ( doors > allowed ) return 0;
		}
		if ( leaf == "black" || leaf.starts_with( "black_" ) || contains( leaf, "black_simple" ) || contains( leaf, "black_unlit" ) ) return 0;

		constexpr std::string_view strong[]{
			"ground", "floor", "flr", "stair", "step", "asphalt", "sidewalk", "pavement", "paver", "cobble", "road" };
		// Tijolo so e chao quando o nome diz (hr_dust_brick_ground_02).
		if ( contains( leaf, "brick" ) && !contains_any( leaf, strong ) ) return 0;

		const bool model = contains( path, "/models/" ) || path.starts_with( "models/" );
		if ( model )
		{
			// Prop: so pecas de chao/escada/telhado declaradas no nome.
			constexpr std::string_view model_ground[]{
				"ground", "rubble", "paver", "cobble", "sidewalk", "asphalt", "road" };
			constexpr std::string_view model_roof[]{ "roof", "stair", "step", "shingle" };
			if ( contains_any( leaf, model_ground ) ) return 1;
			if ( contains_any( leaf, model_roof ) ) return 2;
			if ( contains( leaf, "floor" ) ) return 3;
			return k_tier_generic_prop;
		}

		constexpr std::string_view ground[]{
			"ground", "sand", "asphalt", "blacktop", "road", "street", "sidewalk", "pavement", "paver",
			"paving", "cobble", "gravel", "mud", "soil", "terrain", "grass", "moss", "mulch", "trail",
			"rubble", "debris", "snow", "woodchip", "clay", "ballast", "tarmac", "plaza", "courtyard", "parking_lot",
			// 10-07: lajes/ladrilhos de pedra (mirage: bombsite A, calcada da base
			// TR). "tile" de parede ja caiu no veto ("wall"); interno sai no teste
			// de ceu, nao no nome.
			"tile", "slab", "marble", "flagstone", "walkway", "pavers" };
		if ( contains_any( leaf, ground ) || has_dirt_word( leaf ) ) return 1;

		constexpr std::string_view roof_stairs[]{ "roof", "shingle", "stair", "step" };
		if ( contains_any( leaf, roof_stairs ) ) return 2;

		constexpr std::string_view floors[]{ "floor", "flr", "carpet", "rug", "deck" };
		if ( contains_any( leaf, floors ) ) return 3;
		return k_tier_generic_world;
	}

	// Neve "por direcao da face" (2026-11-17, igual ao de_cbble nevado): vale pra
	// QUALQUER material csgo_environment(_blend) — parede, acabamento, telhado,
	// estatua, caixote — porque o proprio shader decide pela normal onde a neve
	// pousa. Fica de fora so o que nao e superficie solida opaca do mapa.
	[[nodiscard]] inline bool facing_candidate( std::string_view path ) noexcept
	{
		constexpr std::string_view path_veto[]{
			"characters/", "weapons/", "sticker", "skybox", "/sky_", "3dsky", "/effects/", "/particle",
			"/decals/", "/overlays/", "/tools/", "/dev/", "materials/amphs_", "panorama", "/ui/", "/spray", "/blood" };
		if ( contains_any( path, path_veto ) ) return false;
		const auto slash = path.rfind( '/' );
		const auto leaf = slash == std::string_view::npos ? path : path.substr( slash + 1 );
		if ( leaf.empty( ) ) return false;
		// Ja e neve (o proprio cbble) ou nao recebe neve: agua, vidro, luz, decal,
		// folhagem, pano/corda/fio.
		constexpr std::string_view leaf_veto[]{
			"snow", "water", "liquid", "puddle", "caustic", "glass", "light", "lamp", "glow", "emit", "decal",
			"overlay", "stain", "foliage", "leaf", "leaves", "fabric", "cloth", "curtain", "banner", "poster",
			"rope", "wire", "cable", "chain", "sky", "black_unlit", "nodraw", "toolsblack" };
		return !contains_any( leaf, leaf_veto );
	}

	// ── tabela de parametros do material ─────────────────────────────────────

	// Valor inteiro de um param (F_*, g_n*, g_b*). O layout exato do valor int
	// no CMaterialParam nao foi validado: aceita float inteiro em +0x00 (o que
	// o world chams le) OU o mesmo slot com bits de int pequeno.
	[[nodiscard]] inline std::optional<int> read_int_param( std::uintptr_t entry )
	{
		const auto raw = vmem::read<std::uint32_t>( entry );
		if ( !raw ) return std::nullopt;
		float as_float{};
		std::memcpy( &as_float, &*raw, sizeof( as_float ) );
		if ( std::isfinite( as_float ) && std::fabs( as_float ) <= 1.0e6f && as_float == std::floor( as_float ) )
		{
			return static_cast< int >( as_float );
		}
		const auto as_int = static_cast< std::int32_t >( *raw );
		if ( as_int >= -65536 && as_int <= 65536 ) return as_int;
		return std::nullopt;
	}

	// Nome do .vfx na entrada "shader" da tabela: o campo que guarda o char*
	// nao e conhecido, entao os qwords da entrada sao testados — SO com o
	// ponteiro validado (vmem). Depois de 3 acertos no mesmo offset ele e
	// travado e nenhum outro campo e lido de novo (vale pra sessao inteira,
	// compartilhado por quem usa este header).
	inline int g_shader_offset = -1;                    // thread do jogo
	inline std::array<std::uint8_t, 8> g_shader_hits{}; // thread do jogo

	[[nodiscard]] inline bool shader_at( std::uintptr_t entry, std::uintptr_t offset, char* out, std::size_t out_size )
	{
		std::uintptr_t pointer{};
		char buffer[ 96 ]{};
		if ( !vmem::pointer( entry + offset, pointer ) || !vmem::string( pointer, buffer, sizeof( buffer ) ) ) return false;
		for ( auto* c = buffer; *c; ++c )
		{
			if ( *c >= 'A' && *c <= 'Z' ) *c = static_cast< char >( *c + ( 'a' - 'A' ) );
		}
		const std::string_view view{ buffer };
		if ( !view.ends_with( ".vfx" ) ) return false;
		const auto slash = view.find_last_of( "/\\" );
		const auto base = slash == std::string_view::npos ? view : view.substr( slash + 1 );
		if ( base.size( ) + 1 > out_size ) return false;
		std::memcpy( out, base.data( ), base.size( ) );
		out[ base.size( ) ] = 0;
		return true;
	}

	[[nodiscard]] inline bool probe_shader_name( std::uintptr_t entry, char* out, std::size_t out_size )
	{
		if ( g_shader_offset >= 0 )
		{
			return shader_at( entry, static_cast< std::uintptr_t >( g_shader_offset ), out, out_size );
		}
		for ( std::uintptr_t offset = 0; offset < 0x40; offset += 8 )
		{
			if ( offset == 0x28 ) continue; // +0x28 = nome do parametro
			if ( !shader_at( entry, offset, out, out_size ) ) continue;
			if ( ++g_shader_hits[ offset / 8 ] >= 3 )
			{
				g_shader_offset = static_cast< int >( offset );
				diag::writef( diag::level::info, "[material clone] shader name field locked at +0x%X of the 'shader' param entry",
					static_cast< unsigned >( offset ) );
			}
			return true;
		}
		return false;
	}

	// Tudo que os classificadores olham na tabela de parametros do material.
	struct material_scan
	{
		family fam{};
		bool shader_found{};
		char shader[ 64 ]{};
		bool has_color{}, has_normal{}, has_ao{}, has_metal_tex{};
		bool has_color1{}, has_normal1{}, has_height1{}, has_color2{}, has_height2{}, has_layer1_nr{};
		bool f_translucent{}, f_alpha{}, f_blend{}, f_additive{}, f_decal{}, f_overlay{}, f_lit{}, f_self_illum{}, f_anim{}, f_metal_tex{};

		// Transparente, recortado (cerca/folhagem), decal/overlay, emissivo e
		// animado: um clone opaco viraria bloco solido.
		[[nodiscard]] bool special( ) const noexcept
		{
			return f_translucent || f_alpha || f_blend || f_additive || f_decal || f_overlay || f_lit || f_self_illum || f_anim;
		}
		[[nodiscard]] const char* special_why( ) const noexcept
		{
			return f_translucent ? "flags:translucent" : f_alpha ? "flags:alphatest" : f_decal || f_overlay || f_blend ? "flags:decal/overlay"
				: f_self_illum || f_lit ? "flags:emissive" : "flags";
		}
	};

	// false = sem tabela legivel. A familia sai do nome do shader (sonda) ou,
	// sem ele, da assinatura de parametros (levantada nos ~10k materiais do
	// pak01): lightmappedgeneric e environment sao unicos; vertexlitgeneric
	// colide so com character/weapon/static_overlay, que filtro de nome/flags
	// tira. csgo_complex NAO: mesma assinatura de csgo_simple/foliage/decals —
	// sem o nome do shader, fica de fora.
	[[nodiscard]] inline bool scan_material( std::uintptr_t material, material_scan& out )
	{
		out = {};
		int count{};
		std::uintptr_t table{};
		if ( !vmem::kv_table( material, count, table ) ) return false;

		for ( int i = 0; i < count; ++i )
		{
			const auto entry = table + static_cast< std::uintptr_t >( i ) * 0x40;
			char param[ 96 ]{};
			if ( !vmem::kv_name( entry, param, sizeof( param ) ) ) continue;
			const std::string_view p{ param };

			if ( p == "shader" )
			{
				out.shader_found = probe_shader_name( entry, out.shader, sizeof( out.shader ) );
				continue;
			}
			if ( p == "g_tColor" ) out.has_color = true;
			else if ( p == "g_tNormal" ) out.has_normal = true;
			else if ( p == "g_tAmbientOcclusion" ) out.has_ao = true;
			else if ( p == "g_tMetalness" ) out.has_metal_tex = true;
			else if ( p == "g_tColor1" ) out.has_color1 = true;
			else if ( p == "g_tNormal1" ) out.has_normal1 = true;
			else if ( p == "g_tHeight1" ) out.has_height1 = true;
			else if ( p == "g_tColor2" ) out.has_color2 = true;
			else if ( p == "g_tHeight2" ) out.has_height2 = true;
			else if ( p == "g_tLayer1NormalRoughness" ) out.has_layer1_nr = true;
			else if ( p.starts_with( "F_" ) )
			{
				const auto value = read_int_param( entry );
				if ( !value || *value == 0 ) continue;
				if ( p == "F_TRANSLUCENT" ) out.f_translucent = true;
				else if ( p == "F_ALPHA_TEST" ) out.f_alpha = true;
				else if ( p == "F_BLEND_MODE" ) out.f_blend = true;
				else if ( p == "F_ADDITIVE_BLEND" ) out.f_additive = true;
				else if ( p == "F_DECAL" || p == "F_DECAL_TEXTURE_ONLY" ) out.f_decal = true;
				else if ( p == "F_OVERLAY" ) out.f_overlay = true;
				else if ( p == "F_LIT" ) out.f_lit = true;
				else if ( p == "F_SELF_ILLUM" ) out.f_self_illum = true;
				else if ( p == "F_TEXTURE_ANIMATION" ) out.f_anim = true;
				else if ( p == "F_METALNESS_TEXTURE" ) out.f_metal_tex = true;
			}
		}

		if ( out.shader_found )
		{
			const std::string_view s{ out.shader };
			if ( s == "csgo_environment.vfx" ) out.fam = family::env;
			else if ( s == "csgo_environment_blend.vfx" ) out.fam = family::env_blend;
			else if ( s == "csgo_lightmappedgeneric.vfx" ) out.fam = family::lmg;
			else if ( s == "csgo_complex.vfx" ) out.fam = family::complex;
			else if ( s == "csgo_vertexlitgeneric.vfx" ) out.fam = family::vlg;
			else out.fam = family::none;
		}
		else if ( out.has_layer1_nr ) out.fam = family::lmg;
		else if ( out.has_color1 && out.has_normal1 && out.has_height1 ) out.fam = out.has_color2 && out.has_height2 ? family::env_blend : family::env;
		else if ( out.has_color && out.has_normal && out.has_ao && out.has_metal_tex && !out.f_metal_tex ) out.fam = family::vlg;
		else out.fam = family::none;
		return true;
	}

	// ── clone: parametros do original + overrides ────────────────────────────

	struct param
	{
		std::string name;
		enum class kind : std::uint8_t { texture, integer, scalar, vector } type{};
		std::string texture;
		int integer{};
		std::array<float, 4> vector{};
	};

	[[nodiscard]] inline bool safe_resource_path( std::string_view path ) noexcept
	{
		if ( path.empty( ) || path.size( ) > 400 ) return false;
		for ( const unsigned char c : path )
		{
			if ( c < 0x20 || c == '"' || c == '\'' || c == '\\' ) return false;
		}
		return true;
	}

	// Variaveis derivadas (expressao do proprio shader): nunca copiar.
	[[nodiscard]] inline bool is_derived( std::string_view name ) noexcept
	{
		if ( name.starts_with( "g_m" ) || contains( name, "Xform" ) || contains( name, "ScaleByModel" ) ) return true;
		constexpr std::string_view exact[]{
			"g_bWetness", "g_flReflectance", "g_nVisualization", "g_vBiplanarTexCoordScale",
			"g_bRenderBackfaceNormals", "g_bDontFlipBackfaceNormals" };
		for ( const auto e : exact )
		{
			if ( name == e ) return true;
		}
		constexpr std::string_view prefixes[]{
			"g_bAdjustBaseColor", "g_bBorderBlend", "g_bBorderRoughness", "g_bColorOverlay",
			"g_bMaskVertexColor", "g_bVertexColorEnabled" };
		for ( const auto prefix : prefixes )
		{
			if ( name.starts_with( prefix ) ) return true;
		}
		return false;
	}

	[[nodiscard]] inline bool read_params( std::uintptr_t material, std::vector<param>& out )
	{
		int count{};
		std::uintptr_t table{};
		if ( !vmem::kv_table( material, count, table ) ) return false;
		out.clear( );
		out.reserve( static_cast< std::size_t >( count ) );
		for ( int i = 0; i < count; ++i )
		{
			const auto entry = table + static_cast< std::uintptr_t >( i ) * 0x40;
			char raw_name[ 128 ]{};
			if ( !vmem::kv_name( entry, raw_name, sizeof( raw_name ) ) ) continue;
			const std::string_view name{ raw_name };
			if ( name == "shader" || is_derived( name ) ) continue;

			param p{};
			p.name = name;
			if ( name.starts_with( "g_t" ) )
			{
				// So g_t* e textura: nada de seguir +0x10 de param que nao e.
				char path[ 512 ]{};
				if ( !vmem::texture_path( entry, path, sizeof( path ) ) || !safe_resource_path( path ) ) continue;
				p.type = param::kind::texture;
				p.texture = path;
			}
			else if ( name.starts_with( "F_" ) || name.starts_with( "g_n" ) || name.starts_with( "g_b" ) )
			{
				const auto value = read_int_param( entry );
				if ( !value ) continue;
				p.type = param::kind::integer;
				p.integer = name.starts_with( "g_b" ) ? ( *value ? 1 : 0 ) : *value;
			}
			else if ( name.starts_with( "g_f" ) )
			{
				const auto value = vmem::read<float>( entry );
				if ( !value || !std::isfinite( *value ) ) continue;
				p.type = param::kind::scalar;
				p.vector[ 0 ] = *value;
			}
			else if ( name.starts_with( "g_v" ) )
			{
				const auto value = vmem::read<std::array<float, 4>>( entry );
				if ( !value ) continue;
				bool finite = true;
				for ( const auto v : *value ) finite = finite && std::isfinite( v );
				if ( !finite ) continue;
				p.type = param::kind::vector;
				p.vector = *value;
			}
			else
			{
				continue; // TextureColor1 & cia sao de compilacao
			}
			out.push_back( std::move( p ) );
		}
		return !out.empty( );
	}

	class override_set
	{
	public:
		explicit override_set( const std::vector<param>& params ) : m_params( params ) { }

		[[nodiscard]] const param* find( std::string_view name ) const
		{
			for ( const auto& p : m_params )
			{
				if ( p.name == name ) return &p;
			}
			return nullptr;
		}
		[[nodiscard]] bool has( std::string_view name ) const { return find( name ) != nullptr; }
		[[nodiscard]] float scalar( std::string_view name, float fallback ) const
		{
			const auto* p = find( name );
			return p && p->type == param::kind::scalar ? p->vector[ 0 ] : fallback;
		}
		[[nodiscard]] int integer( std::string_view name, int fallback ) const
		{
			const auto* p = find( name );
			return p && p->type == param::kind::integer ? p->integer : fallback;
		}
		[[nodiscard]] std::array<float, 4> vector( std::string_view name, std::array<float, 4> fallback ) const
		{
			const auto* p = find( name );
			return p && p->type == param::kind::vector ? p->vector : fallback;
		}

		void set( std::string_view name, std::string value )
		{
			for ( auto& [ key, text ] : m_values )
			{
				if ( key == name ) { text = std::move( value ); return; }
			}
			m_values.emplace_back( std::string{ name }, std::move( value ) );
		}
		void set_texture( std::string_view name, const char* path ) { set( name, std::format( "resource:\"{}\"", path ) ); }
		void set_int( std::string_view name, int value ) { set( name, std::format( "{}", value ) ); }
		void set_float( std::string_view name, float value ) { set( name, std::format( "{:.6f}", value ) ); }
		void set_vector( std::string_view name, const std::array<float, 4>& v )
		{
			set( name, std::format( "[{:.6f}, {:.6f}, {:.6f}, {:.6f}]", v[ 0 ], v[ 1 ], v[ 2 ], v[ 3 ] ) );
		}

		[[nodiscard]] std::string build( const char* shader ) const
		{
			std::string kv = k_kv3_header;
			kv += std::format( "shader = \"{}\"\n", shader );
			for ( const auto& p : m_params )
			{
				bool overridden = false;
				for ( const auto& [ key, text ] : m_values )
				{
					if ( key == p.name ) { overridden = true; break; }
				}
				if ( overridden ) continue;
				switch ( p.type )
				{
				case param::kind::texture: kv += std::format( "{} = resource:\"{}\"\n", p.name, p.texture ); break;
				case param::kind::integer: kv += std::format( "{} = {}\n", p.name, p.integer ); break;
				case param::kind::scalar: kv += std::format( "{} = {:.6f}\n", p.name, p.vector[ 0 ] ); break;
				case param::kind::vector:
					kv += std::format( "{} = [{:.6f}, {:.6f}, {:.6f}, {:.6f}]\n", p.name, p.vector[ 0 ], p.vector[ 1 ], p.vector[ 2 ], p.vector[ 3 ] );
					break;
				}
			}
			for ( const auto& [ key, text ] : m_values )
			{
				kv += key;
				kv += " = ";
				kv += text;
				kv += '\n';
			}
			kv += "}\n";
			return kv;
		}

	private:
		const std::vector<param>& m_params;
		std::vector<std::pair<std::string, std::string>> m_values;
	};

	// Precache sincrono de uma textura do jogo (algumas tem ~1.3 MB; quem chama
	// controla o orcamento). Sem os patterns/resource system: nao faz nada.
	inline void precache_texture( const char* path )
	{
		struct buffer_string
		{
			std::uint32_t unknown1{};
			std::uint32_t unknown2{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown3{};
			std::uintptr_t unknown4{};
		} buffer{};

		const auto init_path = PATTERN( patterns::init_particle_path_buffer );
		const auto precache = PATTERN( patterns::resource_system_precache );
		if ( !init_path || !precache || !addresses::globals::resource_system )
		{
			return;
		}
		memory::call<void>( init_path, &buffer, path );
		buffer.unknown4 = 'xetv';
		memory::call<void>( precache, addresses::globals::resource_system, &buffer, "" );
	}

	[[nodiscard]] inline bool can_precache( )
	{
		return addresses::globals::resource_system
			&& PATTERN( patterns::init_particle_path_buffer ) && PATTERN( patterns::resource_system_precache );
	}

} // namespace features::world::material_clone
