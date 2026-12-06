#pragma once

#include <external/xdraw/xdraw.hpp>
#include <external/xdraw/xui/xui.hpp>

// Aparencia editavel do menu (popup da conta): paleta, cor dos controles,
// opacidade do vidro e raio dos cards. Os tokens (xdraw.hpp) continuam sendo a
// fonte das cores; aqui ficam as paletas prontas, tudo que deriva deles (tema
// claro incluso) e a persistencia em %APPDATA%\amphs.club\menu_theme.txt.
namespace rendering::theme {

	inline constexpr int k_palettes = 5;  // 0..4 = paletas escuras (Island)
	inline constexpr int k_light = 5;     // tema claro
	inline constexpr float k_rounding_min = 6.0f;
	inline constexpr float k_rounding_max = 28.0f;
	inline constexpr float k_rounding_default = 22.0f;
	inline constexpr float k_opacity_min = 0.35f;
	// aba "Style" do popup (2026-11-11)
	inline constexpr int k_blur_max = 4;          // niveis do xdraw::set_blur_strength
	inline constexpr float k_border_max = 3.0f;   // x filete padrao do vidro
	inline constexpr float k_shadow_max = 2.0f;   // x sombra padrao dos cards
	inline constexpr float k_backdrop_max = 0.8f; // preto por cima do jogo com o menu aberto
	inline constexpr float k_anim_min = 0.5f;     // velocidade das animacoes do menu
	inline constexpr float k_anim_max = 2.0f;

	struct state
	{
		int preset{};        // paleta em uso (0..5)
		int dark_palette{};  // ultima paleta escura: o botao "Dark Theme" volta pra ela
		// enchimento de tudo que esta "ligado": switch, barra do slider, chip
		xdraw::color control{ 110, 102, 232, 255 };
		float rounding{ k_rounding_default };
		int blur{ k_blur_max }; // 0 = vidro sem desfoque
		float border{ 1.0f };
		float shadow{ 1.0f };
		float backdrop{};       // 0 = jogo sem escurecer
		float anim{ 1.0f };
	};

	[[nodiscard]] state& get( );
	// fundo claro (texto escuro por cima)? decide as tintas dos controles
	[[nodiscard]] bool is_light( );
	// cor da bolinha da paleta no popup
	[[nodiscard]] xdraw::color palette_swatch( int preset );

	// Troca a paleta inteira (accent, controles, texto, vidro). Mantem a
	// opacidade e o raio escolhidos pelo usuario.
	void apply_palette( int preset );
	// Depois de mexer no texto / no fundo pelo color picker.
	void derive_from_text( );
	void derive_from_background( );
	// Campos do xui::style que dependem do tema. Roda todo frame, depois do
	// sync_theme_style do menu; tambem grava as mudancas pendentes.
	void apply_style( xui::style& style );

	[[nodiscard]] float opacity( );
	void set_opacity( float value );
	void set_rounding( float value );
	void set_blur( int levels );
	void set_border( float value );
	void set_shadow( float value );
	void set_backdrop( float value );
	void set_anim( float value );
	// volta tudo ao padrao (paleta 0, opacidade, raio e a aba Style)
	void reset( );

	// Aplica o arquivo salvo, se existir, e devolve a paleta em uso.
	int load( );
	void mark_dirty( );

} // namespace rendering::theme
