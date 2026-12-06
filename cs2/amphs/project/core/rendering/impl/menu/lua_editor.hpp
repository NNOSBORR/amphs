#pragma once

// Editor de codigo do Lua (janela flutuante do menu). Widget proprio: o xui so
// tem campo de uma linha. Texto em linhas UTF-8, cursor em bytes, fonte
// monoespacada (Consolas do Windows; cai pra Inter se nao existir).

#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>

namespace rendering::lua_editor {

	struct text_pos
	{
		int line{};
		int col{};   // byte na linha

		friend bool operator==( const text_pos&, const text_pos& ) = default;
		friend bool operator<( const text_pos& a, const text_pos& b ) { return a.line != b.line ? a.line < b.line : a.col < b.col; }
	};

	class code_editor
	{
	public:
		void set_text( std::string_view text );
		[[nodiscard]] std::string text( ) const;
		void insert_at_caret( std::string_view text );

		// desenha + trata input dentro de `r`. Devolve true se o texto mudou.
		bool draw( xdraw::draw_list& dl, const xui::rect& r, bool read_only );

		[[nodiscard]] bool focused( ) const { return this->m_focused; }
		void set_focused( bool f ) { this->m_focused = f; }
		void set_error( int line, std::string message );
		void clear_error( ) { this->m_error_line = 0; this->m_error_msg.clear( ); }
		[[nodiscard]] text_pos caret( ) const { return this->m_caret; }
		[[nodiscard]] int line_count( ) const { return static_cast< int >( this->m_lines.size( ) ); }
		void goto_line( int line );

	private:
		struct snapshot
		{
			std::vector<std::string> lines{};
			text_pos caret{};
			text_pos anchor{};
		};

		enum class tok : std::uint8_t { text, keyword, constant, string, comment, number, function, builtin, op };

		void push_undo( bool coalesce );
		void undo( );
		void redo( );

		[[nodiscard]] bool has_selection( ) const { return !( this->m_caret == this->m_anchor ); }
		[[nodiscard]] std::pair<text_pos, text_pos> selection( ) const;
		[[nodiscard]] std::string selected_text( ) const;
		void delete_selection( );
		void insert_raw( std::string_view text );
		void clamp_pos( text_pos& p ) const;
		[[nodiscard]] text_pos move_left( text_pos p, bool word ) const;
		[[nodiscard]] text_pos move_right( text_pos p, bool word ) const;
		[[nodiscard]] float col_to_x( int line, int col ) const;
		[[nodiscard]] int x_to_col( int line, float x ) const;
		void ensure_caret_visible( const xui::rect& text_area );
		void rebuild_states( );
		void tokenize_line( int line, std::vector<std::pair<int, tok>>& out ) const;
		void handle_keys( const xui::rect& text_area, bool read_only, bool& changed );
		void type_char( std::string utf8 );
		void update_completion( );
		void accept_completion( );
		void indent_selection( bool outdent );
		void toggle_comment( );

		std::vector<std::string> m_lines{ std::string{} };
		// estado no inicio de cada linha: 0 = normal, >0 = dentro de [==[ (nivel+1),
		// <0 = dentro de comentario longo -(nivel+1)
		std::vector<int> m_line_state{};
		bool m_states_dirty{ true };

		text_pos m_caret{};
		text_pos m_anchor{};
		float m_preferred_x{ -1.0f };
		float m_scroll_x{};
		float m_scroll_y{};
		float m_blink{};
		bool m_focused{};
		bool m_dragging{};
		bool m_scrollbar_drag{};
		float m_scrollbar_grab{};

		std::vector<snapshot> m_undo{};
		std::vector<snapshot> m_redo{};
		double m_last_edit_time{};

		std::unordered_map<int, float> m_key_held{};

		int m_dedent_line{ -1 };
		int m_error_line{};
		std::string m_error_msg{};

		// autocompletar
		std::vector<std::string> m_completions{};
		int m_completion_sel{};
		int m_completion_prefix_len{};
		bool m_completion_open{};

		float m_char_w{ 7.0f };
		float m_line_h{ 16.0f };
		bool m_mono{ true };
		float m_gutter_w{ 40.0f };
		xui::rect m_last_area{};
	};

	// fonte monoespacada compartilhada (carregada na primeira chamada)
	[[nodiscard]] xdraw::font* code_font( );

	// realce de sintaxe estatico (visualizacao de script publico, api reference)
	void draw_highlighted_line( xdraw::draw_list& dl, float x, float y, std::string_view line, std::uint8_t alpha = 255 );

} // namespace rendering::lua_editor
