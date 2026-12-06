#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/steam/steam.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/features/misc/economy.hpp>

namespace features::esp::other {

	namespace detail {

		struct avatar_cache
		{
			struct entry
			{
				Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture{};
				bool attempted{};
			};

			std::unordered_map<std::uintptr_t, entry> m_entries{};

			[[nodiscard]] ID3D11ShaderResourceView* get( std::uintptr_t steam_id )
			{
				auto it = this->m_entries.find( steam_id );
				if ( it != this->m_entries.end( ) )
				{
					return it->second.texture.Get( );
				}

				auto& e = this->m_entries[ steam_id ];
				e.attempted = true;

				const auto image_handle = steam::friends::get_medium_friend_avatar( steam_id );
				if ( image_handle <= 0 )
				{
					return nullptr;
				}

				std::uint32_t w{}, h{};
				if ( !steam::utils::get_image_size( image_handle, &w, &h ) || !w || !h )
				{
					return nullptr;
				}

				std::vector<std::uint8_t> rgba( w * h * 4 );
				if ( !steam::utils::get_image_rgba( image_handle, rgba.data( ), static_cast< int >( rgba.size( ) ) ) )
				{
					return nullptr;
				}

				e.texture = xdraw::create_srv_from_rgba( rgba.data( ), static_cast< int >( w ), static_cast< int >( h ) );
				return e.texture.Get( );
			}

			void clear( )
			{
				this->m_entries.clear( );
			}
		};


	} // namespace detail

	void overlay::on_render( xdraw::draw_list& draw_list )
	{
		this->add_spectators( draw_list );
		this->add_bomb( draw_list );
		this->add_team_damage( draw_list );
		this->add_votes( draw_list );
		// painel de economia (misc > hud): aqui porque este overlay ja roda na DLL
		// (so em partida) e no AmphsPreview
		features::misc::economy::on_render( draw_list );
	}

	void overlay::add_bomb( xdraw::draw_list& draw_list )
	{
		if ( !settings::g_esp.m_other.bomb_timer.value )
		{
			return;
		}

		// Coleta e desenho separados: sem C4 plantada nao ha dado nenhum, mas com o
		// menu aberto vale desenhar um exemplo — e a unica forma de posicionar e
		// ajustar as cores fora de um round.
		struct bomb_view
		{
			int site{};
			bool being_defused{};
			bool is_exploding{};
			float time_remaining{};
			float timer_length{ 40.0f };
			int damage{};
			int health{ 100 };
		};

		const auto gather = [ ]( bomb_view& v ) -> bool
			{
				const auto local = systems::g_local.get( );
				if ( !local.is_valid( ) || !systems::g_entities.exists( local.view_controller( ) ) )
				{
					return false;
				}

				const auto planted_c4 = memory::read<std::uintptr_t>( addresses::globals::planted_c4 );
				const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );

				if ( !planted_c4 || !global_vars )
				{
					return false;
				}

				const auto current_time = memory::read<float>( global_vars + 0x30 );
				const auto blow_time = memory::read<float>( planted_c4 + SCHEMA( "C_PlantedC4", "m_flC4Blow"_hash ) );
				const auto has_exploded = memory::read<bool>( planted_c4 + SCHEMA( "C_PlantedC4", "m_bHasExploded"_hash ) );
				const auto bomb_defused = memory::read<bool>( planted_c4 + SCHEMA( "C_PlantedC4", "m_bBombDefused"_hash ) );

				if ( bomb_defused )
				{
					return false;
				}

				v.time_remaining = blow_time - current_time;
				v.is_exploding = has_exploded || v.time_remaining <= 0.0f;

				if ( v.is_exploding && v.time_remaining < -2.0f )
				{
					return false;
				}

				v.site = memory::read<int>( planted_c4 + SCHEMA( "C_PlantedC4", "m_nBombSite"_hash ) );
				v.being_defused = memory::read<bool>( planted_c4 + SCHEMA( "C_PlantedC4", "m_bBeingDefused"_hash ) );
				v.timer_length = memory::read<float>( planted_c4 + SCHEMA( "C_PlantedC4", "m_flTimerLength"_hash ) );

				const auto view_pawn = local.view_pawn( );
				v.health = view_pawn ? memory::read<int>( view_pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ) : 0;

				if ( view_pawn )
				{
					const auto c4_scene_node = memory::read<std::uintptr_t>( planted_c4 + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
					const auto pawn_scene_node = memory::read<std::uintptr_t>( view_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );

					if ( c4_scene_node && pawn_scene_node )
					{
						const auto c4_origin = memory::read<math::vector3>( c4_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
						const auto pawn_origin = memory::read<math::vector3>( pawn_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );

						const auto distance = ( c4_origin - pawn_origin ).length( );

						constexpr auto default_damage{ 650.0f };
						constexpr auto default_radius{ 2275.0f };

						const auto sigma = default_radius / 3.0f;
						auto damage = default_damage * std::exp( -( distance * distance ) / ( 2.0f * sigma * sigma ) );

						const auto armor = memory::read<int>( view_pawn + SCHEMA( "C_CSPlayerPawn", "m_ArmorValue"_hash ) );

						if ( armor > 0 )
						{
							constexpr auto armor_ratio = 0.5f;
							constexpr auto armor_bonus = 0.5f;

							auto armor_absorbed = damage * armor_ratio;
							auto armor_cost = ( damage - armor_absorbed ) * armor_bonus;

							if ( armor_cost > static_cast< float >( armor ) )
							{
								armor_cost = static_cast< float >( armor ) * ( 1.0f / armor_bonus );
								armor_absorbed = damage - armor_cost;
							}

							damage = armor_absorbed;
						}

						v.damage = static_cast< int >( std::floor( damage ) );
					}
				}

				return true;
			};

		bomb_view view{};

		if ( !gather( view ) )
		{
			if ( !rendering::g_menu.is_open( ) )
			{
				return;
			}

			// valores de exemplo, so para dar o que posicionar e colorir
			view.site = 0;
			view.time_remaining = 24.7f;
			view.timer_length = 40.0f;
			view.damage = 68;
			view.health = 100;
		}

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto& s = xui::ctx( ).style;

		// card no formato do amphs: caixa com icone grande a esquerda, duas linhas de
		// texto e barra de progresso no rodape — em vez da fileira de pills
		constexpr auto w{ 196.0f };
		constexpr auto h{ 52.0f };
		constexpr auto top_offset{ 175.0f };
		constexpr auto r{ 8.0f }; // mesmo raio dos outros widgets (visual minimalista)
		constexpr auto pad{ 7.0f };
		constexpr auto icon_draw{ 24.0f };
		constexpr auto bar_h{ 6.0f };
		constexpr auto line_gap{ 4.0f };
		constexpr auto text_nudge{ 0.5f };

		auto& bomb_cfg = settings::g_esp.m_other;
		const auto col_base = bomb_cfg.bomb_color.value;
		const auto col_danger = bomb_cfg.bomb_danger_color.value;
		const auto col_safe = bomb_cfg.bomb_safe_color.value;

		const auto mix = [ ]( xdraw::color a, xdraw::color b, float t ) -> xdraw::color
			{
				t = std::clamp( t, 0.0f, 1.0f );
				return
				{
					static_cast< std::uint8_t >( a.r + ( b.r - a.r ) * t ),
					static_cast< std::uint8_t >( a.g + ( b.g - a.g ) * t ),
					static_cast< std::uint8_t >( a.b + ( b.b - a.b ) * t ),
					static_cast< std::uint8_t >( a.a + ( b.a - a.a ) * t )
				};
			};

		const auto dim = [ ]( xdraw::color c ) -> xdraw::color { return { c.r, c.g, c.b, 120 }; };

		const auto frac = std::clamp( view.timer_length > 0.0f ? view.time_remaining / view.timer_length : 0.0f, 0.0f, 1.0f );

		// acima de metade do timer fica na cor base; abaixo caminha ate a de perigo
		const auto timer_color = view.is_exploding ? col_danger : mix( col_danger, col_base, frac / 0.5f );

		const auto site_label = view.site == 0 ? "A plant" : "B plant";
		const auto will_kill = view.health <= view.damage;
		const auto health_col = will_kill ? col_danger : col_safe;

		char health_buf[ 16 ]{};
		std::snprintf( health_buf, sizeof( health_buf ), "%+d", -view.damage );

		char timer_buf[ 16 ]{};
		const char* timer_unit{};

		if ( view.is_exploding )
		{
			strncpy_s( timer_buf, sizeof( timer_buf ), "0.0s", _TRUNCATE );
			timer_unit = " exploding";
		}
		else
		{
			std::snprintf( timer_buf, sizeof( timer_buf ), "%.1fs", view.time_remaining );
			timer_unit = view.being_defused ? " defusing" : " explosion";
		}

		static auto c4_icon_w = 0, c4_icon_h = 0;
		// icone real do C4 do CS2 (equipment/c4.svg, o mesmo asset que o amphs usa).
		static const auto c4_icon = xdraw::load_svg( R"(<svg width="32" height="32" viewBox="0 0 32 32" fill="none" xmlns="http://www.w3.org/2000/svg"> <path fill-rule="evenodd" clip-rule="evenodd" d="M9.9674 2.84589L9.90823 3.35962H8.92615L8.40552 2.22942C8.39802 2.22146 8.38976 2.21245 8.38069 2.20254C8.24658 2.0562 7.93456 1.71569 7.26961 1.71569C6.61174 1.71569 6.36173 1.87683 6.05572 2.07406L6.0272 2.09242C5.70773 2.29791 5.54728 2.63895 5.53024 3.01713C5.50308 3.6195 5.57974 4.26193 5.61731 4.57685L5.62726 4.66106H4.39434C4.27601 5.16337 4.03227 6.33923 4.00387 7.0242C3.97547 7.70917 4.11036 9.11335 4.18136 9.72983H4.39434V15.4836H6.41768V18.0179L5.81422 18.6002C5.77583 18.6588 5.69696 18.7413 5.60342 18.8392C5.35101 19.1032 4.99184 19.479 5.03328 19.7988C5.07942 20.155 5.24772 20.6799 5.36965 21.0602C5.43534 21.2651 5.48757 21.4281 5.5 21.5C5.51273 21.5737 5.68178 21.774 5.88151 22.0106C6.06744 22.2308 6.27995 22.4826 6.41768 22.693V25.9978L6.1692 29.5939C6.08637 30.0734 5.97041 31.0872 6.1692 31.3063C6.36798 31.5255 7.08029 31.5803 7.4116 31.5803C9.00898 31.7744 12.2392 32.1215 12.3812 31.9571C12.5232 31.7927 12.7717 31.4548 12.8782 31.3063C12.9255 31.3977 13.0628 31.5803 13.2332 31.5803H19.1967L19.5517 31.0666C19.6463 31.3634 19.9918 31.9571 20.6166 31.9571H25.3377C25.6454 31.9571 26.2535 31.7447 26.2251 30.8954C26.1986 30.1001 26.2114 26.9006 26.2228 25.1094C26.5924 24.9501 27.4177 24.265 27.6095 24.0799C27.8225 23.8744 28 23.2941 28 22.984C28 22.5752 27.8504 22.1954 27.7435 21.9239L27.716 21.8538C27.7014 21.816 27.6832 21.7654 27.6615 21.7047L27.6615 21.7047C27.5471 21.3852 27.3337 20.7887 27.0061 20.3468C26.8672 20.1594 26.6633 19.9542 26.4736 19.7792V14.7643V14.5931V11.0313V10.2436L26.7221 3.90759C26.6511 3.74777 26.3103 3.41441 25.5152 3.35962C25.4706 3.35654 25.4205 3.35374 25.3657 3.35119C25.3156 3.29639 25.2258 3.22641 25.1191 3.15236L24.6988 1.98967C24.6041 1.78418 24.287 1.2499 24.2018 1.1677C24.1911 1.15739 24.1772 1.14362 24.1606 1.12716L24.1605 1.12708C24.0114 0.979574 23.6444 0.616291 23.4209 0.585475C23.2316 0.559382 22.8529 0.551226 22.6399 0.585475C22.4269 0.619723 22.1075 1.03071 22.0365 1.1677C22.0284 1.18328 22.0181 1.20274 22.0062 1.22504L22.0062 1.22507C21.9348 1.35969 21.8083 1.59817 21.788 1.71569L21.749 1.96928C21.6552 1.94554 21.5832 1.92885 21.5395 1.92118C21.4746 1.9098 21.3665 1.89273 21.2279 1.8722C20.9315 1.54677 20.5769 1.19646 20.0841 0.790971C19.7305 0.499979 19.4097 0.448486 18.9482 0.448486C18.4867 0.448486 18.2738 0.551232 18.0253 0.893716C17.8853 1.08665 17.7955 1.27939 17.728 1.47044C16.9429 1.27828 15.8704 0.873887 15.1956 0.619443C15.0544 0.566209 14.9306 0.519538 14.8305 0.482748C14.0851 0.20876 13.2686 -0.0309765 12.6297 0.00327189C11.9907 0.0375203 11.3466 0.361733 11.0323 0.551244C10.7483 0.722489 10.4407 1.27046 10.3224 1.5787L10.1449 2.16092L10.0384 2.60615L9.9674 2.84589ZM26.4356 20.9074L26.2453 24.3955C26.3713 24.4049 26.5023 24.3989 26.5801 24.3539L26.6064 24.3388C26.8022 24.2266 27.2612 23.9637 27.4675 23.3949C27.6841 22.798 27.5771 22.4351 27.4991 22.1704L27.499 22.1703C27.4875 22.1313 27.4767 22.0944 27.4675 22.0592C27.4159 21.8599 26.9351 21.2715 26.7576 21.1003C26.6938 21.0388 26.5704 20.9703 26.4356 20.9074ZM6.41768 21.8013V19.7859C6.20022 19.9641 5.75909 20.3325 5.67223 20.7236C5.61387 20.9863 5.94643 21.3177 6.19974 21.5701C6.28916 21.6592 6.36869 21.7384 6.41768 21.8013ZM23.9888 1.71567C24.0971 1.88982 24.2788 2.3385 24.4313 2.73748C23.9068 2.58075 23.0422 2.32607 22.3861 2.14188C22.3884 1.98063 22.4042 1.83436 22.4624 1.64718C22.493 1.54877 22.6399 1.27045 22.7109 1.1677C22.7819 1.06496 23.1724 1.03072 23.3144 1.06497C23.428 1.09236 23.7758 1.37319 23.9888 1.71567ZM22.5334 3.11987V3.3376C23.1856 3.33051 23.8888 3.32669 24.4721 3.33152C24.3363 3.24632 24.1448 3.14106 23.9533 3.08563C23.836 3.05168 23.7275 3.01996 23.6248 2.98994C23.1924 2.86356 22.8623 2.76705 22.406 2.65874L22.5334 3.11987ZM17.5721 2.01008C16.2558 1.751 14.5465 1.03073 14.5465 1.03073C14.0732 0.870898 13.0983 0.551244 12.7007 0.551244C12.2037 0.551244 11.1306 0.962228 10.8903 1.71569C10.6631 2.42806 10.701 2.69748 10.7483 2.74314L10.6773 3.08563L10.6515 3.35962H12.8782C13.23 3.35962 13.4039 3.85746 13.4503 3.99021C13.4575 4.01088 13.4617 4.0227 13.4629 4.02241C13.4645 4.02201 13.461 4.00006 13.4527 3.9488L13.4527 3.94873L13.4461 3.90759C13.3893 3.55141 13.7064 3.39386 13.8721 3.35962H17.1911L17.2798 2.84588L17.4218 2.46914C17.4856 2.31884 17.5303 2.16553 17.5721 2.01008ZM17.9543 3.35962V3.22261L18.1318 2.46914C18.1318 2.46914 18.1662 2.31945 18.2225 2.10612C18.5315 2.13924 18.8213 2.1554 19.1165 2.17186C19.5444 2.19571 19.9837 2.2202 20.5101 2.29792C20.6156 2.3135 20.7137 2.32829 20.8067 2.34273L21.7786 3.34745C21.5153 3.35145 21.2765 3.35567 21.078 3.35962C20.7704 3.47378 20.1338 3.77745 20.0486 4.07884C20.0045 4.23494 19.9543 4.1382 19.8677 3.97135C19.7452 3.73552 19.5501 3.35962 19.1967 3.35962H17.9543ZM20.2197 1.73598C19.5593 1.65428 18.8259 1.5787 18.4157 1.5787C18.4019 1.5787 18.3877 1.57844 18.3731 1.57793C18.3981 1.49758 18.4242 1.41707 18.4512 1.33895C18.5219 1.13435 18.7352 0.996461 19.0192 0.996461C19.2618 0.996461 19.6345 1.21337 19.8356 1.33895L20.2197 1.73598ZM8.12154 2.98288L8.28888 3.35962H7.23412C7.06846 3.35962 6.73716 3.46921 6.73716 3.90759V4.66106H6.15697C6.12253 4.46184 6.0272 3.86474 6.0272 3.35962C6.0272 3.11555 6.1337 2.74314 6.1337 2.74314C6.24019 2.54907 6.57386 2.16092 7.05662 2.16092C7.53939 2.16092 7.82573 2.38924 7.90856 2.50341L8.12154 2.98288ZM11.2454 6.35981C11.2454 6.08366 11.4692 5.85981 11.7454 5.85981H23.2404C23.5165 5.85981 23.7404 6.08366 23.7404 6.35981V9.12713C23.7404 9.40328 23.5165 9.62713 23.2404 9.62713H11.7454C11.4692 9.62713 11.2454 9.40328 11.2454 9.12713V6.35981ZM12.1713 15.9288C11.8952 15.9288 11.6713 16.1527 11.6713 16.4288V25.6348C11.6713 25.911 11.8952 26.1348 12.1713 26.1348H20.2586C20.5348 26.1348 20.7586 25.911 20.7586 25.6348V16.4288C20.7586 16.1527 20.5348 15.9288 20.2586 15.9288H12.1713ZM13.0912 17.0933H14.511V18.3947H13.0912V17.0933ZM16.9249 17.0933H15.505V18.3947H16.9249V17.0933ZM18.0608 17.0933H19.4807V18.3947H18.0608V17.0933ZM14.511 19.3536H13.0912V20.6551H14.511V19.3536ZM15.505 19.3536H16.9249V20.6551H15.505V19.3536ZM19.4807 19.3536H18.0608V20.6551H19.4807V19.3536ZM13.0912 21.5455H14.511V22.847H13.0912V21.5455ZM16.9249 21.5455H15.505V22.847H16.9249V21.5455ZM18.0608 21.5455H19.4807V22.847H18.0608V21.5455ZM14.511 23.8059H13.0912V25.1074H14.511V23.8059ZM15.505 23.8059H16.9249V25.1074H15.505V23.8059ZM19.4807 23.8059H18.0608V25.1074H19.4807V23.8059Z" fill="white"/> </svg>)", icon_draw / 32.0f, &c4_icon_w, &c4_icon_h );

		auto x{ 0.0f };
		auto y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_bomb_timer" ), w, h,
			( static_cast< float >( screen_w ) - w ) * 0.5f, top_offset,
			bomb_cfg.bomb_pos_x.value, bomb_cfg.bomb_pos_y.value, x, y );

		auto bomb_glass = s.window_bg;
		bomb_glass.a = static_cast< std::uint8_t >( bomb_glass.a * 0.7f );

		draw_list.rect_filled_blurred( x, y, w, h, xdraw::corner_radius{ r } );
		draw_list.rect_filled( x, y, w, h, bomb_glass, xdraw::corner_radius{ r } );
		rendering::amphs_box_bg( draw_list, xui::fnv1a( "hud_bomb_timer_bg" ), x, y, w, h, 1.0f );
		draw_list.rect( x, y, w, h, xdraw::color{ 255, 255, 255, 22 }, xdraw::corner_radius{ r } );

		if ( grabbable )
		{
			draw_list.rect( x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, s.accent, xdraw::corner_radius{ r + 2.0f } );
		}

		const auto bar_y = y + h - pad - bar_h;
		const auto body_h = bar_y - y;

		if ( c4_icon )
		{
			draw_list.image( std::floor( x + pad ), std::floor( y + ( body_h - icon_draw ) * 0.5f ),
				icon_draw, icon_draw, c4_icon.Get( ), timer_color );
		}

		const auto tx = x + pad + icon_draw + pad;

		const auto [site_tw, site_th] = xdraw::measure_text( site_label );
		const auto [timer_vw, timer_vh] = xdraw::measure_text( timer_buf );
		const auto [timer_uw, timer_uh] = xdraw::measure_text( timer_unit );
		const auto [health_vw, health_vh] = xdraw::measure_text( health_buf );
		const auto [health_uw, health_uh] = xdraw::measure_text( " health" );

		const auto block_h = site_th + line_gap + health_vh;
		const auto line1_y = y + ( body_h - block_h ) * 0.5f + text_nudge;
		const auto line2_y = line1_y + site_th + line_gap;

		auto lx = tx;
		draw_list.text( lx, line1_y, site_label, col_base );
		lx += site_tw + 8.0f;
		draw_list.text( lx, line1_y, timer_buf, timer_color );
		lx += timer_vw;
		draw_list.text( lx, line1_y, timer_unit, dim( timer_color ) );

		draw_list.text( tx, line2_y, health_buf, health_col );
		draw_list.text( tx + health_vw, line2_y, " health", dim( health_col ) );

		// barra de progresso do timer, cantos quase retos para casar com a caixa
		draw_list.rect_filled( x + pad, bar_y, w - pad * 2.0f, bar_h, s.child_bg, xdraw::corner_radius{ 2.0f } );
		draw_list.rect_filled( x + pad, bar_y, ( w - pad * 2.0f ) * frac, bar_h, timer_color, xdraw::corner_radius{ 2.0f } );
	}
	void overlay::add_spectators( xdraw::draw_list& draw_list )
	{
		// no AmphsPreview a lista fica sempre visivel pra dar o que olhar/ajustar
#ifndef AMPHS_PREVIEW
		if ( !settings::g_esp.m_other.spectator_list.value )
		{
			return;
		}
#endif

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto& s = xui::ctx( ).style;

		constexpr auto margin{ 10.0f };
		constexpr auto row_spacing{ 3.0f };
		constexpr auto row_h{ 24.0f };
		constexpr auto header_h{ 24.0f };
		constexpr auto r{ 8.0f };
		constexpr auto inner_r{ 6.0f };
		constexpr auto inner_pad{ 2.0f };
		constexpr auto text_pad_x{ 8.0f };
		constexpr auto text_nudge{ 0.5f };
		constexpr auto avatar_pill_size{ 20.0f };

		struct spectator_entry
		{
			char name[ 128 ];
			std::uintptr_t steam_id;
		};

		spectator_entry entries[ 32 ]{};

		// Coleta separada do desenho: fora de partida nao ha lista nenhuma, mas com
		// o menu aberto o cabecalho precisa aparecer assim mesmo — e ele que serve
		// de aba para arrastar e escolher onde a lista vai nascer.
		const auto gather = [ & ]( ) -> int
			{
				const auto local = systems::g_local.get( );
				if ( !local.is_valid( ) || !systems::g_entities.exists( local.view_controller( ) ) )
				{
					return 0;
				}

				const auto game_rules = memory::read<std::uintptr_t>( addresses::globals::game_rules );
				if ( !game_rules || memory::read<int>( game_rules + SCHEMA( "C_CSGameRules", "m_gamePhase"_hash ) ) >= 4 )
				{
					return 0;
				}

				const auto local_controller = local.controller;
				const auto view_controller = local.view_controller( );
				const auto view_pawn = local.view_pawn( );
				if ( !view_pawn )
				{
					return 0;
				}

				auto count{ 0 };

				for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
				{
					if ( player.ptr == view_controller || player.ptr == local_controller || count >= 32 )
					{
						continue;
					}

					if ( memory::read<bool>( player.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
					{
						continue;
					}

					const auto obs_pawn_handle = memory::read<std::uint32_t>( player.ptr + SCHEMA( "CCSPlayerController", "m_hObserverPawn"_hash ) );
					if ( !obs_pawn_handle || obs_pawn_handle == 0xffffffff )
					{
						continue;
					}

					const auto obs_pawn = systems::g_entities.lookup( obs_pawn_handle );
					if ( !obs_pawn )
					{
						continue;
					}

					const auto observer_services = memory::safe_read<std::uintptr_t>( obs_pawn + SCHEMA( "C_BasePlayerPawn", "m_pObserverServices"_hash ) ).value_or( 0 );
					if ( !observer_services || ( observer_services >> 48 ) != 0 )
					{
						continue;
					}

					const auto observer_target_handle = memory::safe_read<std::uint32_t>( observer_services + SCHEMA( "CPlayer_ObserverServices", "m_hObserverTarget"_hash ) ).value_or( 0 );
					if ( !observer_target_handle )
					{
						continue;
					}

					const auto observer_target = systems::g_entities.lookup( observer_target_handle );
					if ( observer_target != view_pawn )
					{
						continue;
					}

					const auto name_ptr = memory::read<std::uintptr_t>( player.ptr + SCHEMA( "CCSPlayerController", "m_sSanitizedPlayerName"_hash ) );
					if ( !name_ptr )
					{
						continue;
					}

					auto name = memory::read_string( name_ptr, 127 );
					std::ranges::transform( name, name.begin( ), [ ]( unsigned char c ) { return std::tolower( c ); } );

					auto& e = entries[ count++ ];
					strncpy_s( e.name, name.c_str( ), sizeof( e.name ) - 1 );

					e.name[ sizeof( e.name ) - 1 ] = '\0';
					e.steam_id = memory::read<std::uintptr_t>( player.ptr + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) );
				}

				return count;
			};

		auto count = gather( );

#ifdef AMPHS_PREVIEW
		// entradas demo so no AmphsPreview: da corpo a caixinha sem jogo rodando
		if ( count == 0 )
		{
			strncpy_s( entries[ 0 ].name, "csgoroll", sizeof( entries[ 0 ].name ) - 1 );
			strncpy_s( entries[ 1 ].name, "recoil master", sizeof( entries[ 1 ].name ) - 1 );
			strncpy_s( entries[ 2 ].name, "yeezee", sizeof( entries[ 2 ].name ) - 1 );
			count = 3;
		}
#endif

		if ( count <= 0 && !rendering::g_menu.is_open( ) )
		{
			return;
		}

		static detail::avatar_cache avatars{};

		const auto [header_tw, header_th] = xdraw::measure_text( "spectators" );
		const auto inner_h = row_h - inner_pad * 2.0f;
		const auto header_inner_h = header_h - inner_pad * 2.0f;

		// Sem o olhinho: o header e so a pill do nome. Antes reservava
		// `inner_pad + icon_size` a mais para o icone.
		const auto header_w = inner_pad + header_tw + text_pad_x * 2.0f + inner_pad;
		const auto block_h = header_h + row_spacing + static_cast< float >( count ) * ( row_h + row_spacing );

		auto x{ 0.0f };
		auto ry{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_spectators" ), header_w, header_h,
			static_cast< float >( screen_w ) - header_w - margin,
			( static_cast< float >( screen_h ) * 0.5f ) - ( block_h * 0.5f ),
			settings::g_esp.m_other.spec_pos_x.value, settings::g_esp.m_other.spec_pos_y.value, x, ry );

		// as linhas continuam alinhadas pela direita, agora pela borda do bloco e
		// nao pela borda da tela — senao o arrasto so moveria o cabecalho
		const auto right_edge = x + header_w;

		auto glass = s.window_bg;
		glass.a = static_cast< std::uint8_t >( glass.a * 0.7f );

		// caixa unica atras do bloco inteiro (header + linhas), com o fundo amphs
		// preenchendo o painel — as linhas viram so pills por cima do vidro
		auto container_target_w = header_w;
		for ( auto i = 0; i < count; ++i )
		{
			const auto [nw, nh] = xdraw::measure_text( entries[ i ].name );
			const auto entry_has_avatar = avatars.get( entries[ i ].steam_id ) != nullptr;
			const auto entry_row_w = inner_pad + ( nw + text_pad_x * 2.0f ) + ( entry_has_avatar ? inner_pad + avatar_pill_size : 0.0f ) + inner_pad;
			container_target_w = std::max( container_target_w, entry_row_w );
		}
		const auto container_target_h = ( count > 0 ) ? ( block_h - row_spacing ) : header_h;

		static float container_w_s{ 0.0f };
		static float container_h_s{ 0.0f };
		if ( container_w_s <= 0.0f )
		{
			container_w_s = container_target_w;
			container_h_s = container_target_h;
		}
		const auto container_k = std::min( 10.0f * xdraw::delta_time( ), 1.0f );
		container_w_s += ( container_target_w - container_w_s ) * container_k;
		container_h_s += ( container_target_h - container_h_s ) * container_k;

		const auto container_x = right_edge - container_w_s;
		draw_list.rect_filled_blurred( container_x, ry, container_w_s, container_h_s, xdraw::corner_radius{ r } );
		draw_list.rect_filled( container_x, ry, container_w_s, container_h_s, glass, xdraw::corner_radius{ r } );
		rendering::amphs_box_bg( draw_list, xui::fnv1a( "hud_spectators_bg" ), container_x, ry, container_w_s, container_h_s, 1.0f );
		// filete fino igual a borda do menu (visual minimalista 2026-10-05)
		draw_list.rect( container_x, ry, container_w_s, container_h_s, xdraw::color{ 255, 255, 255, 22 }, xdraw::corner_radius{ r } );
		rendering::hud_occupy( xui::fnv1a( "hud_spectators" ), container_x, ry, container_w_s, container_h_s );

		if ( grabbable )
		{
			draw_list.rect( x - 2.0f, ry - 2.0f, header_w + 4.0f, header_h + 4.0f, s.accent, xdraw::corner_radius{ r + 2.0f } );
		}

		const auto htx = x + inner_pad;
		const auto htw = header_tw + text_pad_x * 2.0f;
		draw_list.rect_filled( htx, ry + inner_pad, htw, header_inner_h, s.child_bg, xdraw::corner_radius{ inner_r } );
		draw_list.text( htx + text_pad_x, ry + ( header_h - header_th ) * 0.5f + text_nudge, "spectators", s.accent );


		ry += header_h + row_spacing;

		for ( auto i = 0; i < count; ++i )
		{
			const auto& e = entries[ i ];
			const auto [nw, nh] = xdraw::measure_text( e.name );
			const auto avatar_tex = avatars.get( e.steam_id );
			const auto has_avatar = avatar_tex != nullptr;

			const auto name_pill_w = nw + text_pad_x * 2.0f;
			const auto row_w = inner_pad + name_pill_w + ( has_avatar ? inner_pad + avatar_pill_size : 0.0f ) + inner_pad;
			const auto rx = right_edge - row_w;

			auto cx = rx + inner_pad;

			draw_list.rect_filled( cx, ry + inner_pad, name_pill_w, inner_h, s.child_bg, xdraw::corner_radius{ inner_r } );
			draw_list.text( cx + text_pad_x, ry + ( row_h - nh ) * 0.5f + text_nudge, e.name, s.accent );
			cx += name_pill_w;

			if ( has_avatar )
			{
				cx += inner_pad;
				const auto avatar_draw = inner_h;
				const auto ay = ry + inner_pad;
				draw_list.image( cx, ay, avatar_draw, avatar_draw, avatar_tex, xdraw::corner_radius{ inner_r }, xdraw::color{ 255, 255, 255, 255 } );
			}

			ry += row_h + row_spacing;
		}
	}

	void overlay::add_team_damage( xdraw::draw_list& draw_list )
	{
		auto& cfg = settings::g_esp.m_other;
#ifndef AMPHS_PREVIEW
		if ( !cfg.team_damage.value )
		{
			return;
		}
#endif

		using tracker = features::misc::team_damage;

		auto data = features::misc::g_team_damage.get( );
		std::string local_name{};
		auto now{ 0.0f };
		auto in_game{ false };

		{
			const auto local = systems::g_local.get( );
			if ( local.controller && local.is_team_mode && systems::g_entities.exists( local.controller ) )
			{
				in_game = true;
				local_name = memory::read_string( local.controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ), 127 );
				if ( const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars ) )
				{
					now = memory::read<float>( global_vars + 0x30 );
				}
			}
		}

		if ( !in_game )
		{
			if ( !rendering::g_menu.is_open( ) )
			{
				return;
			}

			// exemplo so pra posicionar com o menu aberto (e no AmphsPreview)
			data = {};
			data.victims = { { "yeezee", 28, 0 } };
			data.total = 28;
		}

		if ( local_name.empty( ) )
		{
			local_name = "you";
		}

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto& s = xui::ctx( ).style;

		constexpr auto pad{ 8.0f };
		constexpr auto r{ 8.0f }; // mesmo raio dos outros widgets (visual minimalista)
		constexpr auto header_h{ 22.0f };
		constexpr auto row_h{ 17.0f };
		constexpr auto col_gap{ 16.0f };
		constexpr auto bar_h{ 3.0f };
		constexpr auto min_w{ 150.0f };
		constexpr auto max_victims{ 6 };
		constexpr auto text_nudge{ 0.5f };

		const auto col_warn = xdraw::color{ 255, 200, 90, 255 };
		const auto col_danger = xdraw::color{ 255, 100, 100, 255 };

		// branco -> amarelo passada a metade do kick -> vermelho acima do aviso do servidor
		const auto level_color = [ & ]( int total ) -> xdraw::color
			{
				if ( total > data.warn_limit ) return col_danger;
				if ( total * 2 > data.kick_limit ) return col_warn;
				return s.text;
			};

		char total_buf[ 16 ]{};
		std::snprintf( total_buf, sizeof( total_buf ), "%d", data.total );
		char tk_buf[ 16 ]{};
		std::snprintf( tk_buf, sizeof( tk_buf ), "%d/%d", data.kills, tracker::k_tk_limit );

		// aliados atingidos, do mais machucado pro menos
		std::sort( data.victims.begin( ), data.victims.end( ), [ ]( const auto& a, const auto& b ) { return a.damage > b.damage; } );
		const auto victim_count = std::min( static_cast< int >( data.victims.size( ) ), max_victims );

		// larguras das 3 colunas: player | dmg | tk
		auto name_w = std::max( xdraw::measure_text( "player" ).first, xdraw::measure_text( local_name ).first );
		auto dmg_w = std::max( xdraw::measure_text( "dmg" ).first, xdraw::measure_text( total_buf ).first );
		const auto tk_w = std::max( xdraw::measure_text( "tk" ).first, xdraw::measure_text( tk_buf ).first );
		for ( auto i = 0; i < victim_count; ++i )
		{
			const auto& v = data.victims[ i ];
			name_w = std::max( name_w, xdraw::measure_text( "- " + v.name ).first );
			dmg_w = std::max( dmg_w, xdraw::measure_text( std::to_string( v.damage ) ).first );
		}
		name_w = std::min( name_w, 150.0f );

		const auto w = std::max( min_w, pad + name_w + col_gap + dmg_w + col_gap + tk_w + pad );
		const auto h = header_h + 1.0f + row_h * static_cast< float >( 2 + victim_count ) + pad * 0.5f + bar_h + pad;

		auto x{ 0.0f };
		auto y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_team_damage" ), w, h,
			static_cast< float >( screen_w ) - w - 10.0f, static_cast< float >( screen_h ) * 0.30f,
			cfg.td_pos_x.value, cfg.td_pos_y.value, x, y );

		auto glass = s.window_bg;
		glass.a = static_cast< std::uint8_t >( glass.a * 0.7f );

		draw_list.rect_filled_blurred( x, y, w, h, xdraw::corner_radius{ r } );
		draw_list.rect_filled( x, y, w, h, glass, xdraw::corner_radius{ r } );
		rendering::amphs_box_bg( draw_list, xui::fnv1a( "hud_team_damage_bg" ), x, y, w, h, 1.0f );
		draw_list.rect( x, y, w, h, xdraw::color{ 255, 255, 255, 22 }, xdraw::corner_radius{ r } );

		if ( grabbable )
		{
			draw_list.rect( x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, s.accent, xdraw::corner_radius{ r + 2.0f } );
		}

		// cabecalho centralizado com a linha de destaque embaixo
		{
			const auto [tw, th] = xdraw::measure_text( "team damage" );
			draw_list.text( x + ( w - tw ) * 0.5f, y + ( header_h - th ) * 0.5f + text_nudge, "team damage", s.text );
			auto line = s.accent;
			line.a = 200;
			draw_list.rect_filled( x + pad, y + header_h - 1.0f, w - pad * 2.0f, 1.0f, line );
		}

		const auto col_name_x = x + pad;
		const auto col_dmg_r = x + pad + name_w + col_gap + dmg_w;
		const auto col_tk_r = x + w - pad;
		const auto text_h = xdraw::measure_text( "A" ).second;

		auto ry = y + header_h + 1.0f;

		const auto row = [ & ]( std::string_view name, std::string_view dmg, std::string_view tk, xdraw::color name_c, xdraw::color dmg_c, xdraw::color tk_c )
			{
				const auto ty = ry + ( row_h - text_h ) * 0.5f + text_nudge;
				draw_list.text( col_name_x, ty, name, name_c );
				draw_list.text( col_dmg_r - xdraw::measure_text( dmg ).first, ty, dmg, dmg_c );
				draw_list.text( col_tk_r - xdraw::measure_text( tk ).first, ty, tk, tk_c );
				ry += row_h;
			};

		auto label = s.text_dim;
		label.a = static_cast< std::uint8_t >( label.a * 0.7f );
		row( "player", "dmg", "tk", label, label, label );

		// linha do local: total da partida (o que o servidor mede) e TKs
		const auto tk_col = data.kills >= tracker::k_tk_limit - 1 ? col_danger : s.accent;
		row( local_name, total_buf, tk_buf, s.text, level_color( data.total ), tk_col );

		for ( auto i = 0; i < victim_count; ++i )
		{
			const auto& v = data.victims[ i ];
			row( "- " + v.name, std::to_string( v.damage ), std::to_string( v.kills ), s.text_dim, s.text_dim, s.text_dim );
		}

		// barra: total / limite do kick, com marcador no aviso do servidor
		{
			const auto bx = x + pad;
			const auto bw = w - pad * 2.0f;
			const auto by = ry + pad * 0.5f;
			const auto frac = std::clamp( data.kick_limit > 0 ? static_cast< float >( data.total ) / static_cast< float >( data.kick_limit ) : 0.0f, 0.0f, 1.0f );
			draw_list.rect_filled( bx, by, bw, bar_h, s.child_bg, xdraw::corner_radius{ 1.5f } );
			if ( frac > 0.0f )
			{
				draw_list.rect_filled( bx, by, bw * frac, bar_h, level_color( data.total ), xdraw::corner_radius{ 1.5f } );
			}
			if ( data.kick_limit > 0 )
			{
				const auto warn_x = bx + bw * ( static_cast< float >( data.warn_limit ) / static_cast< float >( data.kick_limit ) );
				draw_list.rect_filled( std::floor( warn_x ), by - 1.0f, 1.0f, bar_h + 2.0f, xdraw::color{ 255, 255, 255, 90 } );
			}
		}

		rendering::hud_occupy( xui::fnv1a( "hud_team_damage" ), x, y, w, h );

		// ── aviso no meio da tela ──────────────────────────────────────────────
		if ( !cfg.team_damage_warning.value || !in_game )
		{
			return;
		}

		const auto in_spawn_window = data.round_start > 0.0f && now >= data.round_start && now - data.round_start < data.spawn_window;
		const auto spawn_alert = in_spawn_window && data.round_damage > 0;
		const auto danger = data.total > data.warn_limit;
		const auto recent_hit = data.last_hit_time > 0.0f && now >= data.last_hit_time && now - data.last_hit_time < 4.0f;

		if ( !spawn_alert && !danger && !recent_hit )
		{
			return;
		}

		char line1[ 96 ]{};
		char line2[ 128 ]{};
		auto accent = level_color( data.total );

		if ( spawn_alert )
		{
			accent = col_danger;
			std::snprintf( line1, sizeof( line1 ), "round start team damage %d/%d", data.round_damage, data.spawn_threshold );
			std::snprintf( line2, sizeof( line2 ), "more than %d in the first %.0fs = kick", data.spawn_threshold, data.spawn_window );
		}
		else
		{
			const auto left = std::max( data.kick_limit - data.total, 0 );
			std::snprintf( line1, sizeof( line1 ), "team damage %d/%d", data.total, data.kick_limit );
			if ( danger )
			{
				std::snprintf( line2, sizeof( line2 ), "STOP: %d left before kick", left );
			}
			else if ( recent_hit && data.last_hit_damage > 0 )
			{
				std::snprintf( line2, sizeof( line2 ), "+%d  -  %d left before kick", data.last_hit_damage, left );
			}
			else
			{
				std::snprintf( line2, sizeof( line2 ), "%d left before kick", left );
			}
		}

		// pisca enquanto estiver no vermelho
		auto alpha{ 1.0f };
		if ( danger || spawn_alert )
		{
			const auto t = std::chrono::duration<float>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
			alpha = 0.65f + 0.35f * std::sin( t * 6.0f );
		}

		const auto [l1w, l1h] = xdraw::measure_text( line1 );
		const auto [l2w, l2h] = xdraw::measure_text( line2 );
		const auto bw = std::max( l1w, l2w ) + 28.0f;
		const auto bh = l1h + l2h + 18.0f;
		const auto bx = std::floor( ( static_cast< float >( screen_w ) - bw ) * 0.5f );
		const auto by = std::floor( static_cast< float >( screen_h ) * 0.22f );

		const auto fade = [ & ]( xdraw::color c ) -> xdraw::color { c.a = static_cast< std::uint8_t >( c.a * alpha ); return c; };

		draw_list.rect_filled_blurred( bx, by, bw, bh, xdraw::corner_radius{ r } );
		draw_list.rect_filled( bx, by, bw, bh, glass, xdraw::corner_radius{ r } );
		draw_list.rect( bx, by, bw, bh, fade( accent ), xdraw::corner_radius{ r } );
		draw_list.text( bx + ( bw - l1w ) * 0.5f, by + 7.0f, line1, fade( accent ) );
		draw_list.text( bx + ( bw - l2w ) * 0.5f, by + 11.0f + l1h, line2, s.text );
	}

	void overlay::add_votes( xdraw::draw_list& draw_list )
	{
		using votes = features::misc::votes;

		[[maybe_unused]] const auto menu_open = rendering::g_menu.is_open( );

#ifdef AMPHS_PREVIEW
		// AmphsPreview nao linka o tracker (chat.cpp); so o exemplo
		votes::snapshot data{};
#else
		if ( !settings::g_misc.reveal_votes.value )
		{
			return;
		}

		auto data = features::misc::g_votes.poll( );
#endif

		auto demo{ false };
		if ( data.alpha <= 0.0f )
		{
#ifndef AMPHS_PREVIEW
			if ( !menu_open )
			{
				return;
			}
#endif
			// exemplo com o menu aberto: e a unica forma de arrastar o painel
			demo = true;
			data = {};
			data.alpha = 1.0f;
			const auto row = [ & ]( const char* name, int option, bool local ) {
				votes::voter v{};
				v.name = name;
				v.option = option;
				v.local = local;
				data.voters.push_back( v );
			};
			row( "yeezee", 0, false );
			row( "csgoroll", 0, false );
			row( "recoil master", 0, false );
			row( "lucian", 1, true );
#ifndef AMPHS_PREVIEW
			// a linha "you" do exemplo mostra o seu nick e a sua foto de verdade
			if ( const auto local = systems::g_local.get( ); local.is_valid( ) && local.controller )
			{
				auto& you = data.voters.back( );
				char buffer[ 128 ]{};
				if ( memory::safe_string( reinterpret_cast< const char* >( local.controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) ), buffer, sizeof( buffer ) ) && buffer[ 0 ] )
				{
					you.name = buffer;
				}
				you.steam_id = memory::safe_read<std::uint64_t>( local.controller + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) ).value_or( 0 );
			}
#endif
			data.yes = 3;
			data.no = 1;
			data.potential = 5;
		}

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto& s = xui::ctx( ).style;

		constexpr auto pad{ 8.0f };
		constexpr auto r{ 8.0f };
		constexpr auto header_h{ 26.0f };
		constexpr auto row_h{ 21.0f };
		constexpr auto avatar_size{ 15.0f };
		constexpr auto icon_size{ 13.0f };
		constexpr auto pill_pad_x{ 6.0f };
		constexpr auto pill_h{ 15.0f };
		constexpr auto bar_h{ 2.0f };
		constexpr auto min_w{ 190.0f };
		constexpr auto max_name_w{ 128.0f };
		constexpr auto max_rows{ 10 };
		constexpr auto text_nudge{ 0.5f };

		// verde/vermelho so carregam o significado (sim/nao); o resto e o branco
		// do menu, e o roxo marca voce
		const auto col_yes = xdraw::color{ 132, 235, 183, 255 };
		const auto col_no = xdraw::color{ 255, 100, 100, 255 };
		const auto col_you = xdraw::color{ 176, 132, 255, 255 };

		const auto alpha = std::clamp( data.alpha, 0.0f, 1.0f );
		const auto fade = [ & ]( xdraw::color c, float k = 1.0f ) -> xdraw::color {
			c.a = static_cast< std::uint8_t >( static_cast< float >( c.a ) * alpha * k );
			return c;
		};

		// lucide eye, tintado no draw
		static int eye_w = 0, eye_h = 0;
		static const auto ic_eye = xdraw::load_svg(
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2.75 12C4.75 7.75 8 5.5 12 5.5C16 5.5 19.25 7.75 21.25 12C19.25 16.25 16 18.5 12 18.5C8 18.5 4.75 16.25 2.75 12Z" stroke="white" stroke-width="1.9" stroke-linejoin="round"/><circle cx="12" cy="12" r="3" stroke="white" stroke-width="1.9"/></svg>)",
			1.0f, &eye_w, &eye_h );

		// sim primeiro, depois nao; dentro de cada um, ordem de chegada
		std::stable_sort( data.voters.begin( ), data.voters.end( ), [ ]( const votes::voter& a, const votes::voter& b ) {
			const auto ka = a.option == 0 ? 0 : ( a.option == 1 ? 1 : 2 );
			const auto kb = b.option == 0 ? 0 : ( b.option == 1 ? 1 : 2 );
			return ka < kb;
		} );
		const auto row_count = std::min( static_cast< int >( data.voters.size( ) ), max_rows );

		// corta o nick em fronteira de UTF-8 e poe "..." quando nao cabe
		const auto fit_name = [ & ]( const std::string& name, float max_w ) -> std::string {
			if ( xdraw::measure_text( name ).first <= max_w )
			{
				return name;
			}
			auto cut = name.size( );
			while ( cut > 0 )
			{
				do { --cut; } while ( cut > 0 && ( static_cast< unsigned char >( name[ cut ] ) & 0xC0 ) == 0x80 );
				auto candidate = name.substr( 0, cut ) + "...";
				if ( xdraw::measure_text( candidate ).first <= max_w )
				{
					return candidate;
				}
			}
			return "...";
		};

		const auto pill_label = [ ]( int option ) -> std::string {
			return option == 0 ? "yes" : option == 1 ? "no" : std::format( "#{}", option + 1 );
		};

		// placar do cabecalho: "3 yes  1 no"
		const auto yes_num = std::to_string( data.yes );
		const auto no_num = std::to_string( data.no );
		const auto [yes_num_w, text_h] = xdraw::measure_text( yes_num );
		const auto yes_lbl_w = xdraw::measure_text( " yes  " ).first;
		const auto no_num_w = xdraw::measure_text( no_num ).first;
		const auto no_lbl_w = xdraw::measure_text( " no" ).first;
		const auto score_w = yes_num_w + yes_lbl_w + no_num_w + no_lbl_w;
		// painel de exemplo (menu aberto, sem votacao) leva a etiqueta: cliente
		// achou que os nicks ficticios eram o reveal quebrado
		const auto* const title = demo ? "votes example" : "votes";
		const auto title_w = xdraw::measure_text( title ).first;

		const auto pending = data.potential > 0 ? std::max( data.potential - data.yes - data.no, 0 ) : 0;
		std::string pending_text{};
		if ( pending > 0 )
		{
			pending_text = std::format( "waiting on {}", pending );
		}

		// largura: cabecalho ou a linha mais larga
		const auto you_w = xdraw::measure_text( " you" ).first;
		const auto pill_w = xdraw::measure_text( "yes" ).first + pill_pad_x * 2.0f;
		auto content_w = icon_size + 6.0f + title_w + 18.0f + score_w;
		std::vector<std::string> names( row_count );
		for ( auto i = 0; i < row_count; ++i )
		{
			const auto& v = data.voters[ i ];
			names[ i ] = fit_name( v.name, max_name_w );
			const auto row_w = avatar_size + 7.0f + xdraw::measure_text( names[ i ] ).first + ( v.local ? you_w : 0.0f ) + 14.0f
				+ std::max( pill_w, xdraw::measure_text( pill_label( v.option ) ).first + pill_pad_x * 2.0f );
			content_w = std::max( content_w, row_w );
		}

		const auto target_w = std::max( min_w, content_w + pad * 2.0f );
		const auto target_h = header_h + bar_h + 5.0f + static_cast< float >( row_count ) * row_h
			+ ( pending_text.empty( ) ? 0.0f : row_h - 3.0f ) + pad * 0.5f;

		// cresce suave quando chega voto novo, igual a lista de spectators
		static auto w_s{ 0.0f };
		static auto h_s{ 0.0f };
		if ( w_s <= 0.0f || alpha < 0.05f )
		{
			w_s = target_w;
			h_s = target_h;
		}
		const auto k = std::min( 12.0f * xdraw::delta_time( ), 1.0f );
		w_s += ( target_w - w_s ) * k;
		h_s += ( target_h - h_s ) * k;
		const auto w = std::floor( w_s );
		const auto h = std::floor( h_s );

		auto x{ 0.0f };
		auto y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_votes" ), w, header_h,
			10.0f, std::floor( static_cast< float >( screen_h ) * 0.36f ),
			settings::g_misc.votes_pos_x.value, settings::g_misc.votes_pos_y.value, x, y );

		auto glass = s.window_bg;
		glass.a = static_cast< std::uint8_t >( glass.a * 0.7f );

		draw_list.rect_filled_blurred( x, y, w, h, xdraw::corner_radius{ r }, fade( xdraw::color{ 255, 255, 255, 255 } ) );
		draw_list.rect_filled( x, y, w, h, fade( glass ), xdraw::corner_radius{ r } );
		rendering::amphs_box_bg( draw_list, xui::fnv1a( "hud_votes_bg" ), x, y, w, h, alpha );
		draw_list.rect( x, y, w, h, fade( xdraw::color{ 255, 255, 255, 22 } ), xdraw::corner_radius{ r } );
		rendering::hud_occupy( xui::fnv1a( "hud_votes" ), x, y, w, h );

		if ( grabbable )
		{
			draw_list.rect( x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, s.accent, xdraw::corner_radius{ r + 2.0f } );
		}

		draw_list.push_clip( x, y, w, h );

		// ── cabecalho: olho + "votes" ............ "3 yes  1 no"
		const auto ty = y + ( header_h - text_h ) * 0.5f + text_nudge;
		auto hx = x + pad;
		if ( ic_eye )
		{
			draw_list.image( hx, y + ( header_h - icon_size ) * 0.5f, icon_size, icon_size, ic_eye.Get( ), fade( s.accent ) );
			hx += icon_size + 6.0f;
		}
		draw_list.text( hx, ty, "votes", fade( s.text ) );
		if ( demo )
		{
			draw_list.text( hx + xdraw::measure_text( "votes " ).first, ty, "example", fade( s.text_dim ) );
		}

		auto sx = x + w - pad - score_w;
		draw_list.text( sx, ty, yes_num, fade( col_yes ) );
		sx += yes_num_w;
		draw_list.text( sx, ty, " yes  ", fade( s.text_dim ) );
		sx += yes_lbl_w;
		draw_list.text( sx, ty, no_num, fade( col_no ) );
		sx += no_num_w;
		draw_list.text( sx, ty, " no", fade( s.text_dim ) );

		// ── placar em barra: verde ate a fracao do sim, vermelho no resto
		{
			const auto bx = x + pad;
			const auto bw = w - pad * 2.0f;
			const auto by = y + header_h - 1.0f;
			const auto total = data.yes + data.no;
			draw_list.rect_filled( bx, by, bw, bar_h, fade( s.child_bg ), xdraw::corner_radius{ 1.0f } );
			if ( total > 0 )
			{
				const auto yes_w = std::floor( bw * static_cast< float >( data.yes ) / static_cast< float >( total ) );
				if ( yes_w > 0.0f )
				{
					draw_list.rect_filled( bx, by, yes_w, bar_h, fade( col_yes, 0.85f ), xdraw::corner_radius{ 1.0f } );
				}
				if ( bw - yes_w > 0.0f )
				{
					draw_list.rect_filled( bx + yes_w, by, bw - yes_w, bar_h, fade( col_no, 0.85f ), xdraw::corner_radius{ 1.0f } );
				}
			}
		}

		// ── linhas: avatar, nick (+ "you"), pilula do voto
		static steam::avatar_cache avatars{};
		const auto now = std::chrono::steady_clock::now( );
		auto ry = y + header_h + bar_h + 5.0f;

		for ( auto i = 0; i < row_count; ++i )
		{
			const auto& v = data.voters[ i ];

			// voto novo entra deslizando da esquerda
			auto enter = 1.0f;
			if ( !demo && v.when != std::chrono::steady_clock::time_point{} )
			{
				enter = std::clamp( std::chrono::duration<float>( now - v.when ).count( ) / 0.22f, 0.0f, 1.0f );
			}
			const auto ease = 1.0f - ( 1.0f - enter ) * ( 1.0f - enter );
			const auto ox = ( 1.0f - ease ) * -10.0f;
			const auto row_fade = [ & ]( xdraw::color c ) { return fade( c, ease ); };

			auto cx = x + pad + ox;
			const auto mid = ry + row_h * 0.5f;

			// avatar da Steam; sem foto (bot, ainda carregando) vira a inicial
			const auto tex = v.steam_id ? avatars.get( v.steam_id ) : nullptr;
			if ( tex )
			{
				draw_list.image( cx, mid - avatar_size * 0.5f, avatar_size, avatar_size, tex, xdraw::corner_radius{ 4.0f }, row_fade( xdraw::color{ 255, 255, 255, 255 } ) );
			}
			else
			{
				draw_list.rect_filled( cx, mid - avatar_size * 0.5f, avatar_size, avatar_size, row_fade( s.child_bg ), xdraw::corner_radius{ 4.0f } );
				const auto initial = v.name.empty( ) ? std::string{ "?" } : std::string( 1, static_cast< char >( std::tolower( static_cast< unsigned char >( v.name[ 0 ] ) ) ) );
				const auto [iw, ih] = xdraw::measure_text( initial );
				draw_list.text( cx + ( avatar_size - iw ) * 0.5f, mid - ih * 0.5f + text_nudge, initial, row_fade( s.text_dim ) );
			}
			cx += avatar_size + 7.0f;

			const auto name_y = mid - text_h * 0.5f + text_nudge;
			draw_list.text( cx, name_y, names[ i ], row_fade( v.local ? s.text : s.text_dim ) );
			cx += xdraw::measure_text( names[ i ] ).first;
			if ( v.local )
			{
				draw_list.text( cx, name_y, " you", row_fade( col_you ) );
			}

			// pilula: fundo tingido + texto na cor do voto
			const auto label = pill_label( v.option );
			const auto vote_col = v.option == 0 ? col_yes : v.option == 1 ? col_no : s.text_dim;
			const auto lw = xdraw::measure_text( label ).first;
			const auto pw = std::max( pill_w, lw + pill_pad_x * 2.0f );
			const auto px = x + w - pad - pw + ox;
			auto tint = vote_col;
			tint.a = 38;
			draw_list.rect_filled( px, mid - pill_h * 0.5f, pw, pill_h, row_fade( tint ), xdraw::corner_radius{ pill_h * 0.5f } );
			draw_list.text( px + ( pw - lw ) * 0.5f, mid - text_h * 0.5f + text_nudge, label, row_fade( vote_col ) );

			ry += row_h;
		}

		if ( !pending_text.empty( ) )
		{
			auto dim = s.text_dim;
			dim.a = static_cast< std::uint8_t >( dim.a * 0.7f );
			draw_list.text( x + pad, ry + ( row_h - 3.0f - text_h ) * 0.5f + text_nudge, pending_text, fade( dim ) );
		}

		draw_list.pop_clip( );
	}

} // namespace features::esp::other
