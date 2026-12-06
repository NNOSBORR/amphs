#pragma once

#include <cmath>
#include <core/systems/systems.hpp>
#include <utilities/memory/memory.hpp>

namespace features::movement {

	// Feet-only steering (pixel surf / texture bug / edgebug): o comando leva o
	// heading do movimento no base.viewangles, mas a camera renderizada fica no
	// angulo REAL do usuario (o que o mouse aponta), entao a tela nao gira junto
	// com os pes. E o split do desta (camera_view_angles x cmd_view_angles /
	// set_silent_view_angles).
	//
	// 2026-11-13: a camera vem da view AO VIVO do input (a mesma fonte do
	// "remove recoil", removals::on_override_view), lida a cada frame. Ate aqui
	// o keep gravava no CViewSetup a view capturada no INICIO do tick e ainda
	// chamava set_view_angles() com ela em todo frame: a 300 fps o mouse so
	// valia no ultimo frame antes de cada create_move (~1 de cada 5) e a camera
	// andava em degraus de 64 Hz enquanto o solver dirigia - o tranco de camera
	// ao entrar no pixel surf. O input nao precisa ser regravado: o hook
	// handle_view_angles ja devolve a view do usuario depois que o engine tenta
	// aplicar o angulo do comando.
	class view_keep
	{
	public:
		// Inicio do create_move: grava a view real do tick (reserva se a view ao
		// vivo vier invalida).
		void begin( const math::vector3& user_view ) noexcept
		{
			this->m_view = user_view;
			this->m_valid = true;
			this->m_armed = false;
		}

		// A feature dirigiu o comando neste tick e pediu o keep.
		void arm( ) noexcept
		{
			if ( this->m_valid )
				this->m_armed = true;
		}

		// cheat::override_view, ultimo escritor depois de FOV/3a pessoa/etc.
		void on_override_view( std::uintptr_t view_setup ) const
		{
			if ( !view_setup || !this->m_armed || !this->m_valid )
				return;

			auto view = systems::g_input.get_view_angles( );
			if ( !std::isfinite( view.x ) || !std::isfinite( view.y ) || !std::isfinite( view.z ) )
				view = this->m_view;
			memory::write<math::vector3>( view_setup + 0x4b8, view );
		}

	private:
		math::vector3 m_view{};
		bool m_valid{};
		bool m_armed{};
	};

	inline view_keep g_view_keep{};

} // namespace features::movement
