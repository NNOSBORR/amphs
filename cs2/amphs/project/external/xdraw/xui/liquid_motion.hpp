#pragma once

#include <algorithm>
#include <cmath>

// Movimento "liquido" do menu (2026-11-10): mola amortecida com solucao
// analitica (exata e estavel com qualquer dt; estado em double) e o relogio da
// cascata de cards na troca de pagina. Nao depende de xui/xdraw: o menu (quem
// dispara) e o xui (begin_child, quem anima o card) incluem este arquivo.
// Nada aqui atrasa input: as molas so mexem no que e DESENHADO.
namespace liquid {

	struct spring
	{
		double x{};
		double v{};

		void snap( double to ) noexcept
		{
			x = to;
			v = 0.0;
		}

		// omega = rigidez (rad/s); zeta = amortecimento (1 = critico; < 1 passa
		// um pouco do alvo e assenta). Tempo de assentar ~ 4 / (zeta * omega).
		void step( double target, double dt, double omega, double zeta ) noexcept
		{
			if ( !( dt > 0.0 ) || !( omega > 0.0 ) )
			{
				return;
			}

			const auto y0 = x - target;
			const auto v0 = v;

			if ( zeta < 0.999 )
			{
				const auto sigma = zeta * omega;
				const auto wd = omega * std::sqrt( 1.0 - zeta * zeta );
				const auto e = std::exp( -sigma * dt );
				const auto c = std::cos( wd * dt );
				const auto s = std::sin( wd * dt );
				const auto b = ( v0 + sigma * y0 ) / wd;

				x = target + e * ( y0 * c + b * s );
				v = e * ( ( b * wd - sigma * y0 ) * c - ( y0 * wd + sigma * b ) * s );
			}
			else
			{
				const auto e = std::exp( -omega * dt );
				const auto b = v0 + omega * y0;

				x = target + ( y0 + b * dt ) * e;
				v = ( b - omega * ( y0 + b * dt ) ) * e;
			}

			if ( !std::isfinite( x ) || !std::isfinite( v ) )
			{
				this->snap( target );
			}
		}
	};

	// Resposta ao degrau 0 -> 1 de uma mola parada, t segundos depois: sem
	// estado, pra animacao que so depende do tempo decorrido (card, popup).
	[[nodiscard]] inline double step_response( double t, double omega, double zeta ) noexcept
	{
		if ( !( t > 0.0 ) )
		{
			return 0.0;
		}

		spring s{};
		s.step( 1.0, t, omega, zeta );
		return s.x;
	}

	// Duas bordas de uma pilula que desliza: a borda que vai NA FRENTE do
	// movimento anda mais rapido que a de tras, entao a pilula estica na direcao
	// do movimento e depois assenta no tamanho (squash & stretch).
	struct stretch_pill
	{
		spring left{};
		spring right{};
		bool ready{};

		void snap( double l, double r ) noexcept
		{
			left.snap( l );
			right.snap( r );
			ready = true;
		}

		void step( double l, double r, double dt ) noexcept
		{
			if ( !ready )
			{
				this->snap( l, r );
				return;
			}

			constexpr auto k_lead{ 31.0 };  // assenta em ~170 ms
			constexpr auto k_trail{ 17.5 }; // assenta em ~270 ms
			const auto left_leads = l < left.x;
			const auto right_leads = r > right.x;
			left.step( l, dt, left_leads ? k_lead : k_trail, left_leads ? 0.76 : 0.86 );
			right.step( r, dt, right_leads ? k_lead : k_trail, right_leads ? 0.76 : 0.86 );
		}

		// quanto a pilula esta esticada alem da largura de repouso (0 = parada)
		[[nodiscard]] double stretch( double rest_w ) const noexcept
		{
			return rest_w > 1.0 ? std::max( 0.0, ( right.x - left.x ) / rest_w - 1.0 ) : 0.0;
		}
	};

	// Resposta ao clique: o alvo encolhe ~3% enquanto o botao esta apertado e o
	// clique da um empurrao (pra aparecer mesmo num clique instantaneo). x = desvio
	// da escala (0 = repouso); usar scale( ).
	struct press_spring
	{
		spring s{};

		void step( bool held, bool clicked, double dt ) noexcept
		{
			if ( clicked )
			{
				s.v -= 1.6;
			}

			s.step( held ? -0.03 : 0.0, dt, 40.0, 0.55 );
			s.x = std::clamp( s.x, -0.045, 0.02 );
		}

		[[nodiscard]] float scale( ) const noexcept
		{
			return 1.0f + static_cast< float >( s.x );
		}

		[[nodiscard]] bool idle( ) const noexcept
		{
			return std::fabs( s.x ) < 0.0005 && std::fabs( s.v ) < 0.005;
		}
	};

	// Troca de pagina / abertura do menu: os cards flutuantes entram em cascata
	// curta. O menu chama begin_frame( dt ) uma vez por frame e restart( ) na
	// troca; cada card de vidro do begin_child pega o proximo indice.
	struct cascade_state
	{
		double t{ 1.0e3 }; // segundos desde a troca (satura: fora da janela = inativo)
		int next{};

		void restart( ) noexcept
		{
			t = 0.0;
		}

		void begin_frame( double dt ) noexcept
		{
			t = std::min( t + std::max( dt, 0.0 ), 1.0e3 );
			next = 0;
		}

		[[nodiscard]] bool active( ) const noexcept
		{
			return t < 0.9;
		}
	};

	inline cascade_state g_cascade{};

	constexpr auto k_cascade_gap{ 0.026 }; // segundos entre um card e o proximo
	constexpr auto k_cascade_max{ 7 };     // do 8o card em diante entram juntos

} // namespace liquid
