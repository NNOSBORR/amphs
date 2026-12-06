#pragma once

// Presets de material locais ("custom material suite").
//
// Cada preset e um arquivo %APPDATA%\amphs.club\materials\<nome>.kv3 com o
// corpo KV3 de um material (o mesmo formato dos materiais embutidos em
// systems/impl/materials.cpp). O NOME do arquivo e a identidade do preset; o
// slot (0..63) que vai pra config fica fixo por nome em slots.txt, entao
// adicionar/remover/reordenar presets nao troca o material de uma config salva.
//
// Este modulo e so dados + disco (compila tambem no AmphsPreview). Quem cria o
// material de verdade e systems::materials, na thread do jogo, quando a
// revisao do slot muda (save/apply/refresh) — nunca por frame.

#include <core/settings.hpp>

namespace systems::material_presets {

	inline constexpr std::size_t k_slots = settings::esp::k_custom_cham_slots;
	inline constexpr std::size_t k_max_params = 128;

	// Shaders que os materiais embutidos ja usam em chams. Qualquer outro e
	// recusado no load (material invalido cai no flat).
	inline constexpr const char* k_shaders[ ]{
		"csgo_unlitgeneric.vfx", "csgo_complex.vfx", "csgo_character.vfx", "csgo_effects.vfx",
		"generic.vfx", "solidcolor.vfx", "tools_wireframe.vfx",
		// holo/foil/glitter de verdade (espectro por angulo de visao). A Valve usa
		// em modelo 3D (csgo_gold_coin_holo). Sem F_DISABLE_Z_BUFFERING: o gemeo
		// atras da parede sai em csgo_complex com o mesmo espectro (emit).
		"csgo_weapon_sticker.vfx"
	};
	inline constexpr const char* k_sticker_shader = "csgo_weapon_sticker.vfx";
	inline constexpr int k_shader_count = static_cast< int >( std::size( k_shaders ) );

	enum class param_kind : std::uint8_t
	{
		flag,     // F_*        (int)
		boolean,  // g_b*       (0/1)
		integer,  // g_n*       (int)
		number,   // g_fl*/g_f* (float)
		vector,   // [a, b, c, d]
		texture   // resource:"materials/....vtex"
	};

	struct param
	{
		std::string name{};
		param_kind kind{ param_kind::number };
		float v[ 4 ]{};
		int comps{ 1 };
		std::string text{};
		// so pro editor: faixa do slider (fixada no load pra nao "andar" enquanto
		// arrasta) e intensidade HDR das cores (cor 0..1 * intensidade)
		float range{ 1.0f };
		float intensity{ 1.0f };
	};

	// Animacao do preset (chaves amphs_* no arquivo; NUNCA vao pro engine).
	// Tudo e aplicado na hora de emitir o KV3 do engine:
	//  - speed: multiplica todo *ScrollSpeed / *PanSpeed e a taxa do flipbook
	//    nativo (g_flAnimationTimePerFrame) e da sequencia;
	//  - direction: gira (graus) todos os vetores de scroll/pan;
	//  - scale: multiplica g_vTexCoordScale / g_vMask*Scale / g_vDetailTexCoordScale;
	//  - fps: flipbook (sheet nativo F_TEXTURE_ANIMATION ou sequencia), 0 = do arquivo;
	//  - sequence: pasta (relativa a game/csgo) com quadros .vtex_c; o material
	//    cicla um par visivel/ignorez por quadro (mesmo esquema do prism vortex).
	struct animation
	{
		float speed{ 1.0f };
		float direction{ 0.0f };
		float scale{ 1.0f };
		float fps{ 0.0f };
		std::string sequence{};
		std::string sequence_param{ "g_tColor" };

		bool operator==( const animation& ) const = default;
	};

	struct preset
	{
		std::string name{};
		std::string shader{};
		animation anim{};
		std::vector<param> params{};
		int slot{ -1 };
		std::string error{};      // vazio = valido
		int skipped_lines{};
	};

	struct combo_entry
	{
		std::string label{};
		settings::esp::cham_ids id{};
		bool animated{};
	};

	// %APPDATA%\amphs.club\materials (criada se faltar)
	[[nodiscard]] std::wstring directory( );

	// Primeiro scan do disco (idempotente). Thread de init ou do menu.
	void ensure_loaded( );
	// Re-le a pasta. Preset com conteudo novo ganha revisao nova (recria).
	void refresh( );

	// Presets na ordem alfabetica, para os combos de material.
	[[nodiscard]] std::vector<combo_entry> combo_entries( );
	[[nodiscard]] std::vector<preset> snapshot( );
	[[nodiscard]] bool get( std::string_view name, preset& out );

	// Editor: aplica em memoria (recria o material) sem gravar.
	bool apply( const preset& p, std::string& message );
	// Editor: grava o arquivo e aplica. Preset do pack NUNCA e sobrescrito:
	// vira "<nome> copy" (saved_as recebe o nome final) e o original volta.
	bool save( const preset& p, std::string& message, std::string* saved_as = nullptr );
	// Cria <name>.kv3 a partir de um corpo KV3 (nullptr = template flat).
	bool create( std::string_view name, const char* kv_text, std::string& message, std::string* final_name = nullptr );
	// Reescreve os presets do pack animado que estiverem faltando (nunca
	// sobrescreve). Devolve quantos voltaram.
	// overwrite = regrava TODOS os presets do pack com a versao original
	// embutida na DLL (desfaz edicoes salvas por cima deles).
	int restore_pack( bool overwrite = false );
	// true se o nome e de um preset do pack animado embutido
	[[nodiscard]] bool is_pack( std::string_view name );
	// Regrava so este preset do pack com o original embutido.
	bool reset_to_default( std::string_view name, std::string& message );
	// Re-le so o arquivo deste preset (descarta o que nao foi salvo).
	bool reload( std::string_view name, preset& out, std::string& message );
	// Apaga <name>.kv3 e libera o slot (config que apontava pra ele cai no flat).
	bool remove( std::string_view name, std::string& message );
	// Troca o shader com uma base que funciona nele (template por shader) e
	// leva junto o que e portavel: cor, textura principal, UV/scroll, opacidade,
	// backfaces. Parametro do shader antigo que o novo nao le e descartado.
	void convert_shader( preset& p, std::string_view shader );
	// Categoria do editor/listas: "animated" (scroll/pan/sheet/sequencia) ou custom.
	[[nodiscard]] std::string display_name( const preset& p );

	// Parse/emit. Parse nunca lanca; linha que nao entende vira skipped_lines.
	bool parse( std::string_view text, preset& out );
	// KV3 do ENGINE: animacao aplicada, sem chaves amphs_*. `texture_override`
	// troca o parametro da sequencia (quadro N) quando nao vazio.
	[[nodiscard]] std::string emit( const preset& p, bool occluded, std::string_view texture_override = {} );
	// Texto do ARQUIVO: parametros crus + chaves amphs_* (round-trip do editor).
	[[nodiscard]] std::string serialize( const preset& p );
	// Copia do preset valido no slot (engine). false = slot vazio/invalido.
	bool get_slot( std::size_t slot, preset& out );
	// true se o preset usa algum parametro de animacao (scroll/pan/sheet/sequencia)
	[[nodiscard]] bool is_animated( const preset& p );
	[[nodiscard]] param make_param( std::string_view name );
	void prepare_editor_fields( param& p );

	// Lado do engine (thread do jogo / render): revisao 0 = slot vazio.
	[[nodiscard]] std::uint32_t revision( std::size_t slot );
	bool build( std::size_t slot, std::string& visible_kv, std::string& occluded_kv, std::vector<std::string>& textures, std::string& name );

	// Corpo KV3 de um material embutido (export). Definido em materials.cpp;
	// o preview devolve nullptr.
	[[nodiscard]] const char* builtin_kv( settings::esp::cham_ids id );

} // namespace systems::material_presets
