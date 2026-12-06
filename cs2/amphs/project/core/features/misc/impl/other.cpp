#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/diag.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/rendering/rendering.hpp>
#include <core/player_vote.hpp>
#include <protection/game_addresses.hpp>
#include <core/features/movement/recorder_map.hpp>
namespace features::misc {
	namespace {

		// Aceita qualquer nick legivel em UTF-8 (cirilico, CJK, emoji) e rejeita
		// lixo binario. Serve de arbitro pra decidir se o campo cru realmente
		// tinha uma string inline ou se a leitura pegou bytes de ponteiro.
		[[nodiscard]] bool is_printable_utf8( std::string_view text )
		{
			if ( text.empty( ) )
			{
				return false;
			}

			for ( std::size_t i = 0; i < text.size( ); )
			{
				const auto lead = static_cast< unsigned char >( text[ i ] );

				// controle C0 e DEL nunca aparecem em nick valido; ponteiro lido
				// como string quase sempre cai aqui.
				if ( lead < 0x20 || lead == 0x7F )
				{
					return false;
				}

				auto extra = 0;
				if ( lead < 0x80 )       extra = 0;
				else if ( lead < 0xC2 )  return false;   // continuation solta / overlong
				else if ( lead < 0xE0 )  extra = 1;
				else if ( lead < 0xF0 )  extra = 2;
				else if ( lead < 0xF5 )  extra = 3;
				else                     return false;

				if ( i + extra >= text.size( ) )
				{
					return false;
				}

				for ( auto k = 1; k <= extra; ++k )
				{
					if ( ( static_cast< unsigned char >( text[ i + k ] ) & 0xC0 ) != 0x80 )
					{
						return false;
					}
				}

				i += static_cast< std::size_t >( extra ) + 1;
			}

			return true;
		}

		// m_sSanitizedPlayerName passa pelo filtro da Valve: nick inteiro em
		// japones/emoji volta VAZIO dali, e o list_match_players descartava o
		// jogador inteiro por causa disso ("no players in match" com a lobby
		// cheia). m_iszPlayerName e o nick cru, inline no controller.
		[[nodiscard]] std::string controller_name( std::uintptr_t controller )
		{
			if ( !controller )
			{
				return {};
			}

			if ( const auto raw_offset = SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) )
			{
				auto raw = memory::read_string( controller + raw_offset, 127 );
				if ( is_printable_utf8( raw ) )
				{
					return raw;
				}
			}

			const auto name_ptr = memory::safe_read<std::uintptr_t>(
				controller + SCHEMA( "CCSPlayerController", "m_sSanitizedPlayerName"_hash ) ).value_or( 0 );

			auto sanitized = memory::read_string( name_ptr, 127 );
			return is_printable_utf8( sanitized ) ? sanitized : std::string{};
		}

		void submit_name_change( const std::string& display_name )
		{
			if ( display_name.empty( ) )
			{
				return;
			}

			other::s_display_name = display_name;
			other::s_name_change_pending = true;
			memory::call<void>( PATTERN( patterns::engine_client_cmd ), addresses::globals::source2engine_to_client, 0, xs( "setinfo name x" ), 0x7ffef001 );
			other::s_name_change_pending = false;
		}

	} // namespace

	void other::on_round_start( )
	{
		if ( !settings::g_misc.m_autobuy.enabled )
		{
			return;
		}
		this->m_autobuy_deadline = std::chrono::steady_clock::now( ) + std::chrono::seconds( 20 );
		this->m_autobuy_pending = true;
	}

	void other::tick_autobuy( )
	{
		if ( !this->m_autobuy_pending )
		{
			return;
		}
		if ( !settings::g_misc.m_autobuy.enabled || std::chrono::steady_clock::now( ) > this->m_autobuy_deadline )
		{
			this->m_autobuy_pending = false;
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.pawn || !local.is_alive )
		{
			return;
		}
		if ( const auto off = SCHEMA( "C_CSPlayerPawn", "m_bInBuyZone"_hash ) )
		{
			if ( !memory::safe_read<bool>( local.pawn + off ).value_or( false ) )
			{
				return;
			}
		}

		this->m_autobuy_pending = false;
		this->do_autobuy( );
	}

	void other::on_level_shutdown( )
	{
		// Reset do timeout do CCSGO_HudDeathNotice pro default 1.5s, mesmo se
		// preserve_killfeed=true — no level shutdown as entries velhas TEM que
		// expirar rapido, senao o Panorama killfeed HUD continua iterando entries
		// com IGameEvent* recycled (dangling) e a leitura de vtable do CS2 bate
		// num AV (client.dll+0x988xxx). Bug de lifetime do proprio CS2.
		const auto hud_element = memory::call<std::uintptr_t>(
			PATTERN (patterns::find_hud_element), xs ("CCSGO_HudDeathNotice"));
		if (hud_element)
		{
			memory::write<float> (hud_element + 0x58, 1.5f);
		}

		m_last_spawntime = 0.0f;
		this->release_anti_afk( );
	}

	void other::on_frame_stage_notify( )
	{
		this->tick_autobuy( );
		this->do_player_alpha_changing( );
		this->do_reveal_radar( );
		this->do_ragdoll_gravity( );
		this->do_spectator( );
	}

	namespace
	{
		// mesmo caminho do chat::exec (ClientCmd do engine)
		void afk_client_cmd( const char* command )
		{
			if ( const auto fn = PATTERN( patterns::engine_client_cmd ) )
			{
				memory::call<void>( fn, addresses::globals::source2engine_to_client, 0, command, 0x7ffef001 );
			}
		}
	}

	// Solta o +forward/+back pendente. Tambem chamado no level shutdown: sair do
	// mapa no meio de um pulso deixaria o boneco andando sozinho no proximo.
	void other::release_anti_afk( )
	{
		if ( this->m_afk_release_at )
		{
			// "-forward" sem keycode zera o botao inteiro: se o jogador segurou W/S
			// (bind padrao) durante o pulso, deixa o release real dele soltar.
			const auto held = GetAsyncKeyState( this->m_afk_back ? 'S' : 'W' ) & 0x8000;
			if ( !held )
			{
				afk_client_cmd( this->m_afk_back ? "-back" : "-forward" );
			}
			this->m_afk_release_at = 0;
			this->m_afk_back = !this->m_afk_back;
		}
	}

	// Auto sv_cheats: sempre ligado (sem opcao no menu). Em listen server
	// (partida local/bots) manda sv_cheats 1 ao entrar no mapa e repete a cada
	// 2 s ate o convar pegar (o primeiro comando pode chegar antes do servidor
	// aceitar). Servidor oficial/comunitario: nada.
	// Mapa: s_map_name (level_initialization) pode ficar vazio — 10-19 em de_nuke
	// ficou, e a funcao nunca rodava. Sem ele, le o nome direto do engine (mesmo
	// fallback do night lights / grenade helper), 1x por segundo.
	void other::do_auto_sv_cheats( )
	{
		static std::string done_map{};
		static std::string engine_map{};
		static ULONGLONG next_probe{};
		static ULONGLONG next_try{};
		static int tries{};
		const auto now = GetTickCount64( );
		if ( rendering::g_widgets.s_map_name.empty( ) && now >= next_probe )
		{
			next_probe = now + 1000;
			char buf[ 129 ]{};
			if ( features::movement::recorder::native::read_current_map( addresses::globals::source2engine_to_client, buf, sizeof( buf ) ) && buf[ 0 ] )
				engine_map = buf;
			else
				engine_map.clear( );
		}
		const auto& map = rendering::g_widgets.s_map_name.empty( ) ? engine_map : rendering::g_widgets.s_map_name;
		if ( map.empty( ) )
		{
			done_map.clear( );
			tries = 0;
			next_try = 0;
			return;
		}
		if ( done_map == map )
			return;
		// Em jogo de verdade (pawn vivo ou nao, mas conectado ao mapa).
		const auto local = systems::g_local.get( );
		if ( !local.controller )
			return;
		// Listen server = o CGameEntitySystem do server.dll existe neste processo
		// (servidor oficial/comunitario: o global fica nulo).
		const auto base = memory::get_module_base( xs( "server.dll" ) );
		static std::uintptr_t es_global{};
		if ( base && !es_global )
			es_global = memory::resolve_pattern( patterns::server_entity_system.data.data );
		if ( !base || !es_global || !memory::safe_read<std::uintptr_t>( es_global ).value_or( 0 ) )
		{
			diag::writef( diag::level::info, "[auto sv_cheats] on %s: nao e listen server (server.dll=%d pattern=%d)", map.c_str( ), base != 0, es_global != 0 );
			done_map = map;
			return;
		}
		if ( const auto cv = CONVAR( "sv_cheats" ); cv && cv->get<bool>( ) )
		{
			if ( tries ) diag::writef( diag::level::info, "[auto sv_cheats] on %s: ativo", map.c_str( ) );
			done_map = map;
			tries = 0;
			return;
		}
		if ( now < next_try )
			return;
		if ( tries >= 10 )
		{
			done_map = map;
			tries = 0;
			diag::writef( diag::level::warning, "[auto sv_cheats] on %s: convar nao pegou apos 10 tentativas", map.c_str( ) );
			return;
		}
		++tries;
		next_try = now + 2000;
		afk_client_cmd( "sv_cheats 1" );
		diag::writef( diag::level::info, "[auto sv_cheats] listen server on %s: sv_cheats 1 (#%d)", map.c_str( ), tries );
	}

	// Anti AFK. O kick por idle olha input de movimento do servidor, entao o
	// pulso vai pelo proprio console (+forward / +back alternando): entra no
	// pipeline normal de usercmd/subtick do engine, sem tocar no create_move.
	// So dispara quando o PC esta sem input real ha `interval` segundos, e o
	// passo seguinte volta pra direcao oposta — o boneco fica no lugar.
	void other::do_anti_afk( )
	{
		const auto& m = settings::g_misc;
		const auto now = GetTickCount64( );

		const auto local = systems::g_local.get( );
		if ( !m.anti_afk.value || !local.is_alive || !local.pawn )
		{
			this->release_anti_afk( );
			return;
		}

		if ( this->m_afk_release_at )
		{
			if ( now >= this->m_afk_release_at )
			{
				this->release_anti_afk( );
			}
			return;
		}

		LASTINPUTINFO info{ sizeof( LASTINPUTINFO ) };
		if ( !GetLastInputInfo( &info ) )
		{
			return;
		}

		// GetTickCount (32 bits) da volta em ~49 dias; a diferenca em uint32 continua certa.
		// Input no Windows com o CS2 em segundo plano (alt-tab) nao chega no jogo:
		// conta como parado.
		DWORD fg_pid{};
		GetWindowThreadProcessId( GetForegroundWindow( ), &fg_pid );
		const auto idle_ms = fg_pid == GetCurrentProcessId( )
			? static_cast< std::uint32_t >( GetTickCount( ) - info.dwTime )
			: static_cast< std::uint32_t >( std::min<std::uint64_t>( now, 0xffffffffull ) );
		const auto interval_s = std::isfinite( m.anti_afk_interval.value ) ? m.anti_afk_interval.value : 30.0f;
		const auto interval_ms = static_cast< std::uint64_t >( std::clamp( interval_s, 5.0f, 120.0f ) * 1000.0f );
		if ( idle_ms < interval_ms )
		{
			return;
		}

		// 1o pulso assim que completa o intervalo parado; depois, um por intervalo.
		// Pulso anterior ao ultimo input real nao conta (o jogador mexeu depois dele).
		const auto last_input = now - std::min<std::uint64_t>( idle_ms, now );
		if ( this->m_afk_last_pulse > last_input && now - this->m_afk_last_pulse < interval_ms )
		{
			return;
		}

		afk_client_cmd( this->m_afk_back ? "+back" : "+forward" );
		this->m_afk_last_pulse = now;
		this->m_afk_release_at = now + 120;
	}

	// Auto accept. Deteccao: reserva global (resolvida do 'cmp qword [rip+disp], 0'
	// no corpo do callback nativo SetLocalPlayerReady) com state +0xA8 == 1 =
	// partida encontrada aguardando accept.
	//
	// O aceite vai pelo proprio popup (popup_accept_match.ts): o evento
	// 'MatchAssistedAccept' chama PopupAcceptMatch.OnAcceptMatchPressed, que toca
	// o som + LobbyAPI.SetLocalPlayerReady('accept') e o popup anima os slots. O
	// callback nativo chamado com (nullptr, "") aceitava sem animacao e as vezes
	// nem pegava. Re-tenta a cada 1s enquanto a reserva seguir pendente; o JS so
	// dispara se o AcceptMatchBtn ainda estiver visivel (idempotente).
	void other::do_auto_accept( )
	{
		const auto reset = [ this ]( )
			{
				this->m_accept_was_waiting = false;
				this->m_accept_done = false;
				this->m_accept_attempts = 0;
				this->m_accept_last_try = 0;
			};

		const auto want_accept = settings::g_misc.auto_accept.value;

		// Sem early-return com tudo desligado: o relabel ACCEPT -> AMPHS do popup
		// e sempre ligado e precisa da deteccao da reserva abaixo.
		const auto fn = PATTERN( patterns::set_local_player_ready );
		if ( !fn )
		{
			return;
		}

		if ( !this->m_accept_resolved )
		{
			this->m_accept_resolved = true;

			const auto code = memory::safe_read<std::array<std::uint8_t, 0x68>>( fn );
			if ( code )
			{
				for ( auto i = 0u; i + 8 < code->size( ); ++i )
				{
					if ( ( *code )[ i ] == 0x48 && ( *code )[ i + 1 ] == 0x83 && ( *code )[ i + 2 ] == 0x3D && ( *code )[ i + 7 ] == 0x00 )
					{
						const auto disp = *reinterpret_cast< const std::int32_t* >( code->data( ) + i + 3 );
						this->m_accept_reserva = fn + i + 8 + disp;
						break;
					}
				}
			}

			logging::console::print( xs( "[auto accept] reserva global {}" ), this->m_accept_reserva ? xs( "ok" ) : xs( "nao encontrada (sig stale)" ) );
		}

		if ( !this->m_accept_reserva )
		{
			return;
		}

		const auto reserva = memory::safe_read<std::uintptr_t>( this->m_accept_reserva ).value_or( 0 );
		const auto state = reserva ? memory::safe_read<int>( reserva + 0xA8 ).value_or( 0 ) : 0;
		const auto waiting = reserva && state == 1;

		if ( !waiting )
		{
			reset( );
			this->m_cancel_btn_last_try = 0;
			this->m_cancel_probe_count = 0;
			return;
		}

		// Sempre: relabel do AcceptMatchBtn; o botao cancel so se ligado (decide dentro).
		this->do_accept_cancel_button( );

		if ( !want_accept )
		{
			reset( );
			return;
		}

		const auto now = GetTickCount64( );
		if ( !this->m_accept_was_waiting )
		{
			reset( );
			this->m_accept_was_waiting = true;
			this->m_accept_found_tick = now;
		}

		if ( this->m_accept_done )
		{
			return;
		}

		const auto delay_ms = static_cast< std::uint64_t >( std::max( settings::g_misc.accept_delay.value, 0.0f ) * 1000.0f );
		if ( now - this->m_accept_found_tick < delay_ms )
		{
			return;
		}

		if ( this->m_accept_last_try && now - this->m_accept_last_try < 1000 )
		{
			return;
		}
		this->m_accept_last_try = now;

		// 0 = accept, 1 = accept + leave (o antigo "decline" virou o botao cancel match)
		const auto leave = std::clamp( settings::g_misc.accept_mode.value, 0, 1 ) == 1;

		// Nas 2 primeiras tentativas so aceita pelo botao do popup (com animacao);
		// se o popup nao foi achado ate la, cai no SetLocalPlayerReady('accept')
		// direto. "accept + leave" fecha a sessao logo depois do aceite.
		const auto script = std::format(
			"(function(){{"
			"var r=$.GetContextPanel();while(r.GetParent())r=r.GetParent();"
			"var b=r.FindChildTraverse('AcceptMatchBtn');var ok=false;"
			// popup global: raiz cacheada pela sonda do do_accept_cancel_button
			"var G=(function(){{return this;}})();var pr=G.__amphsPopRoot;"
			"if((!b||!b.IsValid())&&pr&&pr.IsValid&&pr.IsValid())b=pr.FindChildTraverse('AcceptMatchBtn');"
			"if(b&&b.IsValid()){{if(!b.BHasClass('hidden'))$.DispatchEvent('MatchAssistedAccept');ok=true;}}"
			"else if({}>=2){{LobbyAPI.SetLocalPlayerReady('accept');ok=true;}}"
			"if(ok&&{})$.Schedule(0.3,function(){{LobbyAPI.CloseSession();$.DispatchEvent('CloseAcceptPopup');}});"
			"}})();",
			this->m_accept_attempts, leave ? "true" : "false" );

		if ( !features::preview::run_panorama_script( script.c_str( ) ) )
		{
			return;
		}

		++this->m_accept_attempts;

		// accept + leave: o 3o disparo ja passou pelo fallback, sessao fechada.
		// accept: o JS e idempotente; para de insistir depois de ~6 tentativas.
		if ( ( leave && this->m_accept_attempts >= 3 ) || this->m_accept_attempts >= 6 )
		{
			this->m_accept_done = true;
		}
	}

	// Botao "cancel match" injetado no popup de partida: X redondo no canto
	// superior direito da caixa (pai do AcceptMatchBtn, que nao tem flow-children,
	// entao alinha por horizontal/vertical-align), icone icons/ui/cancel.svg do
	// jogo + tooltip "Cancel match". Clicar fecha a sessao (sai do lobby) e
	// derruba o popup. O id AmphsCancelMatchBtn deixa a injecao
	// idempotente; re-tenta a cada 500ms porque o popup pode surgir alguns
	// frames depois da reserva entrar em state 1.
	//
	// Mesmo snippet faz o relabel SEMPRE ligado (sem opcao no menu): troca o texto
	// dos Label dentro do AcceptMatchBtn por "AMPHS". So mexe no texto — o botao e
	// o onactivate do jogo seguem iguais (continua aceitando). Pula o countdown
	// (AcceptMatchCountdown / texto "0:20") caso esteja aninhado; idempotente
	// (so escreve se o texto nao for AMPHS); sem Label achado, nao faz nada.
	void other::do_accept_cancel_button( )
	{
		const auto now = GetTickCount64( );
		if ( this->m_cancel_btn_last_try && now - this->m_cancel_btn_last_try < 500 )
		{
			return;
		}
		const auto want_cancel = settings::g_misc.accept_cancel_button.value;
		if ( !this->m_cancel_btn_last_try )
		{
			logging::console::print( xs( "[accept popup] partida detectada (state 1), relabel {}" ), want_cancel ? xs( "+ botao cancel" ) : xs( "(sem cancel)" ) );
		}
		this->m_cancel_btn_last_try = now;

		// Diagnostico: cada estado vai pro amphs_init.log como "[panorama] cancel: ..."
		// pela ponte do PreviewStickerInModelPanel (so loga quando muda).
		// CX = botao cancel ligado. Desligado, o log (que cria o painel ponte) so
		// roda pra erro do relabel — o relabel sozinho nao deve deixar rastro.
		std::string script = want_cancel ? "var CX=true;" : "var CX=false;";
		// Popup de accept e GLOBAL (ShowGlobalCustomLayoutPopupParameters no evento
		// ServerReserved): nao fica na arvore do CSGOMainMenu. A sonda abre um popup
		// global de teste escondido so pra subir ate a raiz dos popups globais e
		// fecha na hora; a raiz fica cacheada no global do JS. Max 3 sondas/partida.
		const auto probe = this->m_cancel_probe_count < 3;
		if ( probe )
		{
			++this->m_cancel_probe_count;
		}
		script += probe ? "var PROBE=true;" : "var PROBE=false;";
		script += R"JS((function(){
var ctx=$.GetContextPanel();
var L=function(m,f){try{if(!CX&&!f)return;if(typeof InventoryAPI==='undefined')return;
var br=ctx.FindChildTraverse('amphs_vote_bridge')||$.CreatePanel('MapItemPreviewPanel',ctx,'amphs_vote_bridge',{visible:false});
if(br)InventoryAPI.PreviewStickerInModelPanel('amphs_log:cancel: '+m,-424242,br);}catch(e){}};
try{
var G=(function(){return this;})();
var r=ctx;while(r.GetParent())r=r.GetParent();
var b=r.FindChildTraverse('AcceptMatchBtn');
if(!b||!b.IsValid()){
var pr=G.__amphsPopRoot;
if(!(pr&&pr.IsValid&&pr.IsValid())&&PROBE){
var t=UiToolkitAPI.ShowGlobalCustomLayoutPopupParameters('','file://{resources}/layout/popups/popup_custom_layout_test.xml','');
if(t){t.visible=false;pr=t;while(pr.GetParent())pr=pr.GetParent();
try{$.DispatchEvent('UIPopupButtonClicked',t,'');}catch(e){}
try{if(t.IsValid())t.DeleteAsync(0.0);}catch(e){}
G.__amphsPopRoot=pr;L('sonda raiz global='+pr.id+'/'+pr.paneltype,true);}}
if(pr&&pr.IsValid&&pr.IsValid())b=pr.FindChildTraverse('AcceptMatchBtn');
if(!b||!b.IsValid()){
var ids=[];for(var i=0;i<r.GetChildCount()&&i<16;i++){var k=r.GetChild(i);ids.push(k.id+'/'+k.paneltype);}
L('AcceptMatchBtn nao achado ctx='+ctx.id+' root='+r.id+' filhos=['+ids.join(',')+'] global='+(pr?pr.id:'-'),true);return;}}
if(b.GetAttributeString('amphs_relabel','')!=='1'&&!b.BHasClass('hidden'))try{var n=0;var W=function(q,d){if(d>6)return;for(var i=0;i<q.GetChildCount();i++){var k=q.GetChild(i);
if(!k||!k.IsValid()||k.id==='AcceptMatchCountdown')continue;
if(k.paneltype==='Label'){var t=k.text||'';if(t&&t!=='AMPHS'&&!/^\d+:\d+$/.test(t)){k.text='AMPHS';n++;}}
W(k,d+1);}};W(b,0);if(n){b.SetAttributeString('amphs_relabel','1');L('relabel '+n);}}catch(e){L('relabel erro '+e,true);}
if(!)JS";
		script += want_cancel ? "true" : "false";
		script += R"JS()return;
var p=b.GetParent();
var c=p.FindChild('AmphsCancelMatchBtn');
if(!c){
c=$.CreatePanel('Button',p,'AmphsCancelMatchBtn');
var s=c.style;s.horizontalAlign='right';s.verticalAlign='top';s.margin='14px 14px 0px 0px';
s.width='34px';s.height='34px';s.borderRadius='50%';s.backgroundColor='#ffffffe6';
s.transitionProperty='background-color, transform';s.transitionDuration='0.12s';
var im=$.CreatePanel('Image',c,'');im.SetImage('file://{images}/icons/ui/cancel.svg');
im.style.width='22px';im.style.height='22px';im.style.horizontalAlign='center';im.style.verticalAlign='center';im.style.washColor='#1a1a1a';
c.SetPanelEvent('onmouseover',function(){s.backgroundColor='#ffffff';s.transform='scale3d(1.1,1.1,1)';
try{UiToolkitAPI.ShowTextTooltipOnPanel(c,'Cancel match');}catch(e){}});
c.SetPanelEvent('onmouseout',function(){s.backgroundColor='#ffffffe6';s.transform='none';
try{UiToolkitAPI.HideTextTooltip();}catch(e){}});
c.SetPanelEvent('onactivate',function(){c.SetAttributeString('amphs_clicked','1');
try{UiToolkitAPI.HideTextTooltip();}catch(e){}
$.DispatchEvent('CSGOPlaySoundEffect','UIPanorama.generic_button_press','MOUSE');
try{LobbyAPI.CloseSession();}catch(e){c.SetAttributeString('amphs_err',''+e);}
$.DispatchEvent('CloseAcceptPopup');});
var w=0;
L('criado pai='+p.id+'/'+p.paneltype+' flow='+p.style.flowChildren+' w='+w);return;}
if(c.GetAttributeString('amphs_clicked','')==='1'){L('clicado err='+c.GetAttributeString('amphs_err','-'));return;}
L('ativo visivel='+c.visible+' size='+c.actuallayoutwidth+'x'+c.actuallayoutheight+' pos='+c.actualxoffset+','+c.actualyoffset+' btnpos='+b.actualxoffset+','+b.actualyoffset);
}catch(e){L('erro '+e);}
})();)JS";

		const auto ran = features::preview::run_panorama_script_bridged( script.c_str( ) );

		if ( !ran && !this->m_cancel_btn_run_failed )
		{
			logging::console::print( xs( "[cancel match] run_panorama_script falhou (panorama nao pronto?)" ) );
		}
		this->m_cancel_btn_run_failed = !ran;
	}

	// Espectar inimigos quando morto: chama as funcoes REAIS do observer pela
	// vtable de m_pObserverServices (write cru de netvar so muda o alvo logico,
	// a camera nao segue). idx 35 = SetObserverTarget, 38 = SetObserverMode,
	// 39 = FindNextObserverTarget. O team-check do IsValidObserverTarget so
	// existe com mp_forcecamera==1 -> zera (salvando o original p/ restaurar).
	void other::do_spectator( )
	{
		const auto local = systems::g_local.get( );

		std::uintptr_t obs_pawn{};
		std::uintptr_t obs_svc{};

		if ( local.controller && !local.is_alive )
		{
			const auto handle = memory::safe_read<std::uint32_t>( local.controller + SCHEMA( "CCSPlayerController", "m_hObserverPawn"_hash ) ).value_or( 0 );
			if ( handle && handle != 0xffffffff )
			{
				obs_pawn = systems::g_entities.lookup( handle );
			}
		}

		if ( obs_pawn )
		{
			obs_svc = memory::safe_read<std::uintptr_t>( obs_pawn + SCHEMA( "C_BasePlayerPawn", "m_pObserverServices"_hash ) ).value_or( 0 );
			if ( ( obs_svc >> 48 ) != 0 )
			{
				obs_svc = 0;
			}
		}

		using set_target_fn = char( __fastcall* )( void*, void* );
		using set_mode_fn = char( __fastcall* )( void*, int );
		using find_next_fn = void* ( __fastcall* )( void*, int );

		const auto vfn = [ & ]( int idx ) -> void*
			{
				const auto vt = memory::safe_read<std::uintptr_t>( obs_svc ).value_or( 0 );
				if ( vt < 0x10000 )
				{
					return nullptr;
				}
				return reinterpret_cast< void* >( memory::safe_read<std::uintptr_t>( vt + static_cast< std::uintptr_t >( idx ) * 8 ).value_or( 0 ) );
			};

		const auto set_target = obs_svc ? reinterpret_cast< set_target_fn >( vfn( 35 ) ) : nullptr;
		const auto set_mode = obs_svc ? reinterpret_cast< set_mode_fn >( vfn( 38 ) ) : nullptr;
		const auto find_next = obs_svc ? reinterpret_cast< find_next_fn >( vfn( 39 ) ) : nullptr;

		const auto want = settings::g_misc.spec_enemies.value && obs_svc && set_target && set_mode;

		if ( !want )
		{
			// cancelamento: restaura mp_forcecamera e devolve a camera pra um alvo valido
			if ( this->m_spec_active )
			{
				if ( this->m_saved_forcecam >= 0 )
				{
					if ( const auto cvar = CONVAR( "mp_forcecamera" ) )
					{
						cvar->m_value.i32 = this->m_saved_forcecam;
					}
					this->m_saved_forcecam = -1;
				}

				if ( obs_svc && set_target && find_next )
				{
					if ( const auto valid = find_next( reinterpret_cast< void* >( obs_svc ), 0 ) )
					{
						set_target( reinterpret_cast< void* >( obs_svc ), valid );
					}
				}
			}

			this->m_spec_active = false;
			return;
		}

		if ( const auto cvar = CONVAR( "mp_forcecamera" ) )
		{
			if ( this->m_saved_forcecam < 0 )
			{
				this->m_saved_forcecam = cvar->m_value.i32;
			}
			if ( cvar->m_value.i32 != 0 )
			{
				cvar->m_value.i32 = 0;
			}
		}

		// pawns vivos de TODO mundo (inimigos incluidos)
		std::array<std::uintptr_t, 64> pawns{};
		auto count = 0;

		for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( count >= static_cast< int >( pawns.size( ) ) )
			{
				break;
			}

			const auto controller = player.ptr;
			if ( !controller || controller == local.controller )
			{
				continue;
			}

			if ( !memory::safe_read<bool>( controller + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false ) )
			{
				continue;
			}

			const auto pawn_handle = memory::safe_read<std::uint32_t>( controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );
			if ( !pawn_handle || pawn_handle == 0xffffffff )
			{
				continue;
			}

			const auto pawn = systems::g_entities.lookup( pawn_handle );
			if ( !pawn || pawn == obs_pawn )
			{
				continue;
			}

			if ( memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 ) <= 0 )
			{
				continue;
			}

			pawns[ count++ ] = pawn;
		}

		if ( count == 0 )
		{
			this->m_spec_active = true;
			return;
		}

		// mouse1 = proximo / mouse2 = anterior (borda de subida; parado com menu aberto)
		if ( !rendering::g_menu.is_open( ) )
		{
			const auto lmb = ( GetAsyncKeyState( VK_LBUTTON ) & 0x8000 ) != 0;
			const auto rmb = ( GetAsyncKeyState( VK_RBUTTON ) & 0x8000 ) != 0;

			if ( lmb && !this->m_spec_prev_lmb )
			{
				this->m_spec_idx++;
			}
			if ( rmb && !this->m_spec_prev_rmb )
			{
				this->m_spec_idx--;
			}

			this->m_spec_prev_lmb = lmb;
			this->m_spec_prev_rmb = rmb;
		}

		this->m_spec_idx = ( ( this->m_spec_idx % count ) + count ) % count;

		// garante CHASE(5) — SetObserverTarget recusa em IN_EYE(4)
		const auto cur_mode = memory::safe_read<std::uint8_t>( obs_svc + SCHEMA( "CPlayer_ObserverServices", "m_iObserverMode"_hash ) ).value_or( 0 );
		if ( cur_mode != 5 )
		{
			set_mode( reinterpret_cast< void* >( obs_svc ), 5 );
		}

		// so re-seta quando o alvo do engine difere do desejado: SetObserverTarget
		// reinicializa os camera services a cada chamada e por frame da flick visivel
		const auto cur_handle = memory::safe_read<std::uint32_t>( obs_svc + SCHEMA( "CPlayer_ObserverServices", "m_hObserverTarget"_hash ) ).value_or( 0 );
		const auto cur_target = ( cur_handle && cur_handle != 0xffffffff ) ? systems::g_entities.lookup( cur_handle ) : 0;

		if ( cur_target != pawns[ this->m_spec_idx ] )
		{
			set_target( reinterpret_cast< void* >( obs_svc ), reinterpret_cast< void* >( pawns[ this->m_spec_idx ] ) );
		}

		this->m_spec_active = true;
	}

	void other::do_reveal_radar( ) const
	{
		// Toggle OFF sem clear pass deixava m_bSpotted=true gravado no pawn ->
		// inimigos continuavam no radar. Depois de desligar, roda ~1s escrevendo 0
		// pra reverter, dai o jogo reassume o spotting real.
		static bool s_was_on = false;
		static std::uint64_t s_clear_until = 0;
		const bool on = settings::g_misc.reveal_radar.value;
		const auto now = GetTickCount64();
		if ( s_was_on && !on ) s_clear_until = now + 1000ull;
		s_was_on = on;
		const bool clearing = ( !on && now < s_clear_until );
		if ( !on && !clearing ) return;

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			return;
		}

		// So m_bSpotted nao acende o blip nas builds recentes; o radar nativo do
		// CS2 checa m_bSpottedByMask (uint32[2], bits = slots dos observadores).
		// Setar ambos os DWORDs em 0xFFFFFFFF cobre todos os slots.
		const auto spotted_state_offset = SCHEMA( "C_CSPlayerPawn", "m_entitySpottedState"_hash );
		const auto spotted_offset       = SCHEMA( "EntitySpottedState_t", "m_bSpotted"_hash );
		const auto spotted_mask_offset  = SCHEMA( "EntitySpottedState_t", "m_bSpottedByMask"_hash );
		if ( !spotted_state_offset ) return;

		for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			const auto controller = player.ptr;
			// No clear pass inclui morto: pawn morto durante o segundo de limpeza
			// voltava do respawn com m_bSpotted=true preso (servidor so reenvia se mudar).
			if ( !controller || ( on && !memory::read<bool>( controller + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) ) )
			{
				continue;
			}

			const auto pawn_handle = memory::read<std::uint32_t>( controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
			const auto pawn = systems::g_entities.lookup( pawn_handle );
			if ( !pawn || pawn == local.view_pawn( ) )
			{
				continue;
			}

			const auto team = memory::read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
			if ( !local.is_this_other_team( team ) )
			{
				continue;
			}

			const auto ss = pawn + spotted_state_offset;
			if ( on )
			{
				memory::write<bool>( ss + spotted_offset, true );
				if ( spotted_mask_offset )
				{
					memory::write<std::uint32_t>( ss + spotted_mask_offset + 0, 0xFFFFFFFFu );
					memory::write<std::uint32_t>( ss + spotted_mask_offset + 4, 0xFFFFFFFFu );
				}
			}
			else
			{
				memory::write<bool>( ss + spotted_offset, false );
				if ( spotted_mask_offset )
				{
					memory::write<std::uint32_t>( ss + spotted_mask_offset + 0, 0u );
					memory::write<std::uint32_t>( ss + spotted_mask_offset + 4, 0u );
				}
			}
		}
	}

	void other::do_autobuy( ) const
	{
		if ( !settings::g_misc.m_autobuy.enabled )
		{
			return;
		}

		std::string cmd {};

		switch ( settings::g_misc.m_autobuy.primary_weapon )
		{
		case 1: cmd += xs( "buy ak47; buy m4a1; buy m4a1_silencer; " ); break;
		case 2: cmd += xs( "buy sg556; buy aug; " ); break;
		case 3: cmd += xs( "buy ssg08; " ); break;
		case 4: cmd += xs( "buy awp; " ); break;
		case 5: cmd += xs( "buy g3sg1; buy scar20; " ); break;
		}

		if ( settings::g_misc.m_autobuy.armor )
		{
			cmd += xs( "buy vesthelm; buy vest; " );
		}

		if ( settings::g_misc.m_autobuy.taser )
		{
			cmd += xs( "buy taser; " );
		}

		if ( settings::g_misc.m_autobuy.defuser )
		{
			cmd += xs( "buy defuser; " );
		}

		switch ( settings::g_misc.m_autobuy.secondary_weapon )
		{
		case 1: cmd += xs( "buy elite; " ); break;
		case 2: cmd += xs( "buy fiveseven; buy tec9; " ); break;
		case 3: cmd += xs( "buy deagle; " ); break;
		case 4: cmd += xs( "buy revolver; " ); break;
		}

		for ( auto i = 0; i < 5; ++i )
		{
			if ( !settings::g_misc.m_autobuy.grenades[ i ] )
			{
				continue;
			}

			switch ( i )
			{
			case 0: cmd += xs( "buy molotov; buy incgrenade; " ); break;
			case 1: cmd += xs( "buy hegrenade; " ); break;
			case 2: cmd += xs( "buy smokegrenade; " ); break;
			case 3: cmd += xs( "buy flashbang; " ); break;
			case 4: cmd += xs( "buy decoy; " ); break;
			}
		}

		if ( !cmd.empty( ) )
		{
			memory::call<void>(PATTERN (patterns::engine_client_cmd), addresses::globals::source2engine_to_client, 0, cmd.c_str( ), 0x7ffef001 );
		}
	}

	void other::do_player_alpha_changing( )
	{
		const auto local = systems::g_local.get( );

		if ( !local.pawn || !local.is_alive )
		{
			if ( this->m_is_alpha_changed && local.pawn )
			{
				memory::call<void>( PATTERN (patterns::game_event_get_string), local.pawn, 255 );
			}

			this->m_is_alpha_changed = false;
			return;
		}

		if ( !settings::g_esp.m_local_alpha.enabled.value )
		{
			if ( this->m_is_alpha_changed )
			{
				this->m_is_alpha_changed = false;
				memory::call<void>( PATTERN (patterns::game_event_get_string), local.pawn, 255 );
			}

			return;
		}

		const auto is_scoped = memory::read<bool>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsScoped"_hash ) );
		const auto should_apply = !settings::g_esp.m_local_alpha.only_scoped.value || is_scoped;

		if ( should_apply )
		{
			this->m_is_alpha_changed = true;
			const auto alpha = static_cast< std::uint8_t >( settings::g_esp.m_local_alpha.opacity.value * 255.0f );
			memory::call<void>( PATTERN (patterns::game_event_get_string), local.pawn, alpha );
		}
		else
		{
			if ( this->m_is_alpha_changed )
			{
				this->m_is_alpha_changed = false;
				memory::call<void>( PATTERN (patterns::game_event_get_string), local.pawn, 255 );
			}
		}
	}

	// Lista os nicks da partida (aliados e inimigos) pro name changer poder copiar
	// um deles. Roda no thread de render junto com o menu, entao so le memoria.
	std::vector<other::match_player> other::list_match_players( )
	{
		std::vector<match_player> players{};

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			return players;
		}

		const auto view_controller = local.view_controller( );

		for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			// o proprio nick nao serve de nada na lista
			if ( !player.ptr || player.ptr == local.controller || player.ptr == view_controller )
			{
				continue;
			}

			// Antes: nick ilegivel = `continue`, e o jogador sumia da lista sem deixar
			// rastro. Agora entra com placeholder: melhor uma linha inutil do que a
			// lista mentir que a partida esta vazia.
			auto name = controller_name( player.ptr );
			if ( name.empty( ) )
			{
				name = std::format( "player #{}", player.index );
			}

			// time vem do pawn quando ele existe (padrao do resto do cheat); com o
			// jogador morto/desconectando o pawn some e o controller ainda tem o time.
			auto team{ 0 };
			const auto pawn_handle = memory::safe_read<std::uint32_t>(
				player.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );

			if ( pawn_handle && pawn_handle != 0xffffffff )
			{
				if ( const auto pawn = systems::g_entities.lookup( pawn_handle ) )
				{
					team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
				}
			}

			if ( !team )
			{
				team = memory::safe_read<int>( player.ptr + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			}

			players.push_back( { std::move( name ), local.is_this_other_team( team ) } );

			if ( players.size( ) >= 64 )
			{
				break;
			}
		}

		// Ordem fixa (inimigos primeiro, depois alfabetica): o combo do menu guarda
		// so o indice, entao a lista nao pode dancar de frame pra frame.
		std::ranges::sort( players, [ ]( const match_player& a, const match_player& b )
			{
				if ( a.is_enemy != b.is_enemy )
				{
					return a.is_enemy;
				}

				return a.name < b.name;
			} );

		return players;
	}

	void other::update_vote_name( )
	{
        const auto& cfg=settings::g_misc.m_name_changer;
        const bool edited=this->m_name_settings_seen &&
            (this->m_seen_name_enabled!=cfg.override_name.value ||
             this->m_seen_clantag_enabled!=cfg.clantag.value || this->m_seen_manual_name!=cfg.name.value);
        this->m_name_settings_seen=true;
        this->m_seen_name_enabled=cfg.override_name.value;
        this->m_seen_clantag_enabled=cfg.clantag.value;
        this->m_seen_manual_name=cfg.name.value;
        if(edited) {
            const auto original=player_vote::release_to_manual();
            if(this->m_original_name.empty())this->m_original_name=original;
            this->m_last_sent_name.clear();
        }
        this->m_vote_name_hold=false;
        const auto name_controller=memory::safe_read<std::uintptr_t>(addresses::globals::local_player_controller).value_or(0);
        if(player_vote::has_temporary_name()) {
            const auto temporary=player_vote::update_name(controller_name(name_controller),std::chrono::steady_clock::now(),name_controller!=0);
            this->m_vote_name_hold=temporary.hold;
            if(!temporary.submit.empty())submit_name_change(temporary.submit);
            this->m_last_sent_name.clear();
        }
        const auto diagnostic=player_vote::diagnostic();
        if(diagnostic!=this->m_vote_diagnostic) {
            logging::console::print("[name change] {} controller={}",diagnostic,name_controller!=0);
            this->m_vote_diagnostic=diagnostic;
        }
        // Also run while dead/spectating, outside the combat pawn/camera gate.
        if(!this->m_vote_name_hold)this->do_name_changing();
	}

	void other::do_name_changing( )
	{
		if ( this->m_vote_name_hold ) return;
		const auto name_controller = memory::safe_read<std::uintptr_t>(addresses::globals::local_player_controller).value_or(0);
		const auto& cfg = settings::g_misc.m_name_changer;
		const auto enabled = cfg.clantag.value || cfg.override_name.value;

		if ( !enabled )
		{
			if ( name_controller && !this->m_original_name.empty( ) )
			{
				submit_name_change( this->m_original_name );
			}

			this->m_name_changer_active = false;
			this->m_name_changer_controller = 0;
			this->m_original_name.clear( );
			this->m_last_sent_name.clear( );
			other::s_display_name.clear( );
			return;
		}

		if ( !name_controller )
		{
			return;
		}

		if ( !this->m_name_changer_active )
		{
			if(this->m_original_name.empty())this->m_original_name = controller_name( name_controller );
			if ( this->m_original_name.empty( ) )
			{
				this->m_original_name = xs( "Player" );
			}

			this->m_name_changer_active = true;
			this->m_name_changer_controller = name_controller;
			this->m_last_sent_name.clear( );
		}
		else if ( this->m_name_changer_controller != name_controller )
		{
			// Keep the captured real name across map loads, where the controller may be recreated.
			this->m_name_changer_controller = name_controller;
			this->m_last_sent_name.clear( );
		}

		const auto& configured_name = cfg.name.value;
		const auto& base_name = cfg.override_name.value && !configured_name.empty( )
			? configured_name
			: this->m_original_name;

		std::string display_name = base_name;
		if ( cfg.clantag.value )
		{
			constexpr std::string_view tag{ "amphs.club" };
			constexpr auto ticks_per_step{ 16 }; // 0.25 seconds at CS2's 64-tick interval.
			constexpr auto phase_count{ static_cast<int>( tag.size( ) * 2 ) };

			const auto global_vars = memory::safe_read<std::uintptr_t>( addresses::globals::global_vars ).value_or( 0 );
			const auto current_tick = global_vars
				? memory::safe_read<int>( global_vars + 0x44 ).value_or( 0 )
				: 0;
			auto phase = current_tick / ticks_per_step % phase_count;
			if ( phase < 0 )
			{
				phase += phase_count;
			}

			const auto reveal_index = phase <= static_cast<int>( tag.size( ) )
				? phase
				: phase_count - phase;
			const auto visible_tag = tag.substr( 0, static_cast<std::size_t>( reveal_index ) );
			if ( !visible_tag.empty( ) )
			{
				display_name.reserve( base_name.size( ) + visible_tag.size( ) + 3 );
				display_name = "[";
				display_name += visible_tag;
				display_name += "] ";
				display_name += base_name;
			}
		}
		if ( display_name == this->m_last_sent_name )
		{
			return;
		}

		submit_name_change( display_name );
		this->m_last_sent_name = std::move( display_name );
	}

	void other::do_kill_feed_preservation( )
	{
		const auto local = systems::g_local.get ();

		if (!local.pawn || !local.is_alive) {
			return;
		}

		const auto hud_element = memory::call<std::uintptr_t>(PATTERN (patterns::find_hud_element), xs( "CCSGO_HudDeathNotice" ) );
		if ( !hud_element )
		{
			return;
		}

		memory::write<float> (hud_element + 0x58, settings::g_misc.preserve_killfeed ? 1000.0f : 1.5f);

		float spawntime = memory::read<float> (local.pawn + SCHEMA ("C_CSPlayerPawnBase", "m_flLastSpawnTimeIndex"_hash));
		if ( m_last_spawntime != spawntime )
		{
			const auto clear_death_notices = PATTERN (patterns::hud_death_notice_clear);
			if ( clear_death_notices )
			{
				memory::call<void>( clear_death_notices, hud_element - 0x20 );
			}

			m_last_spawntime = spawntime;
		}
	}

	void other::restore_viewmodel_cvars( )
	{
		if ( !this->m_vm_applied || !addresses::globals::cvar )
		{
			return;
		}

		static constexpr std::array<std::uint32_t, 4> names{
			"viewmodel_offset_x"_hash, "viewmodel_offset_y"_hash, "viewmodel_offset_z"_hash, "viewmodel_fov"_hash };
		for ( std::size_t i = 0; i < names.size( ); ++i )
		{
			if ( const auto cvar = addresses::globals::cvar->find( names[ i ] ) )
			{
				cvar->m_value.fl = this->m_vm_original[ i ];
			}
		}
		this->m_vm_applied = false;
	}

	void other::do_viewmodel_adjust( )
	{
		const auto& cfg = settings::g_misc.m_viewmodel_adjust;
		if ( !addresses::globals::cvar )
		{
			return;
		}

		static constexpr std::array<std::uint32_t, 4> names{
			"viewmodel_offset_x"_hash, "viewmodel_offset_y"_hash, "viewmodel_offset_z"_hash, "viewmodel_fov"_hash };

		if ( !cfg.enabled.value )
		{
			this->restore_viewmodel_cvars( );
			return;
		}

		if ( !this->m_vm_applied )
		{
			// fora da faixa do jogo = layout errado; guarda o default do CS2
			static constexpr std::array<float, 4> defaults{ 1.0f, 1.0f, -1.0f, 60.0f };
			for ( std::size_t i = 0; i < names.size( ); ++i )
			{
				const auto cvar = addresses::globals::cvar->find( names[ i ] );
				const auto value = cvar ? cvar->m_value.fl : defaults[ i ];
				this->m_vm_original[ i ] = std::isfinite( value ) && value > -200.0f && value < 200.0f ? value : defaults[ i ];
			}
			this->m_vm_applied = true;
		}

		// Sempre reescreve: quando o player altera o field-of-view o engine reseta
		// viewmodel_fov pro default e os offsets somem ("FOV da WP para de
		// funcionar quando eu mexo no FOV changer"). 4 stores por frame.
		const std::array<float, 4> values{ cfg.offset_x.value, cfg.offset_y.value, cfg.offset_z.value, cfg.fov.value };
		for ( std::size_t i = 0; i < names.size( ); ++i )
		{
			const auto cvar = addresses::globals::cvar->find( names[ i ] );
			if ( cvar && cvar->m_value.fl != values[ i ] )
			{
				cvar->m_value.fl = values[ i ];
			}
		}
	}

	void other::apply_viewmodel_modifiers( std::uintptr_t arms, float* origin, float* angles )
	{
		const auto& cfg = settings::g_misc.m_viewmodel_adjust;
		const auto local = systems::g_local.get( );
		if ( !cfg.modifiers.value || !arms || !origin || !angles || !local.is_alive || !local.pawn )
		{
			this->m_vm_bob_arms = 0;
			return;
		}

		// Estado do C_CS2HudModelArms que o calc acabou de usar (client 10-28, mesmos
		// offsets que a neverwin): 0x1350 ciclo, 0x1360 amplitude do bob, 0x1364 lag
		// (bob + velocity sway, suavizado), 0x1388 rotation sway, 0x1398 in air,
		// 0x139C lower weapon, 0x13A0 ladder.
		struct arms_state
		{
			float cycle, vel[ 3 ], bob;
			float lag[ 3 ];
			float pad0[ 6 ];
			float rot[ 3 ];
			float pad1;
			float in_air, lower, ladder;
		};
		static_assert( offsetof( arms_state, rot ) == 0x1388 - 0x1350 );
		static_assert( offsetof( arms_state, in_air ) == 0x1398 - 0x1350 );
		const auto state = memory::safe_read<arms_state>( arms + 0x1350 );
		if ( !state )
		{
			return;
		}
		const auto& s = *state;
		for ( const auto v : { s.cycle, s.bob, s.lag[ 0 ], s.lag[ 1 ], s.lag[ 2 ], s.rot[ 0 ], s.rot[ 1 ], s.in_air, s.lower, s.ladder } )
		{
			if ( !std::isfinite( v ) || std::fabsf( v ) > 1.0e4f )
			{
				return;
			}
		}

		// fracao a tirar: 100% = 0 (jogo), 0% = tudo, 200% = soma de novo
		const auto removed = [ ]( int pct, int max ) { return ( 100.0f - static_cast< float >( std::clamp( pct, 0, max ) ) ) * 0.01f; };
		const auto r_bob = removed( cfg.bobbing.value, 200 );
		const auto r_rot = removed( cfg.rotation_sway.value, 200 );
		const auto r_vel = removed( cfg.velocity_sway.value, 200 );
		const auto r_air = removed( cfg.in_air_offset.value, 100 );
		const auto r_low = removed( cfg.lower_weapon.value, 200 );
		const auto r_lad = removed( cfg.ladder_bob.value, 200 );

		const auto pawn = local.pawn;
		const auto on_ground = ( memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) ).value_or( 0 ) & 1u ) != 0;
		const auto scoped = memory::safe_read<bool>( pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsScoped"_hash ) ).value_or( false );

		// Parcela de bob do lag, suavizada como o engine (alvo * min(dt/0.03, ...)):
		// x = 0.1*b*sin*chao, y = 0.15*b*sin*chao, z = 0.12*b*sin*cos. O resto do lag
		// (-2|vel.x|, 0.4*vel.y, -0.5*b) e o velocity sway.
		const auto now = std::chrono::steady_clock::now( );
		auto dt = std::chrono::duration<float>( now - this->m_vm_bob_time ).count( );
		this->m_vm_bob_time = now;
		const auto amp = s.bob * ( scoped ? 0.8f : 1.0f );
		const auto sin_cycle = std::sinf( s.cycle );
		const auto cos_cycle = std::cosf( s.cycle );
		const auto ground = on_ground ? 1.0f : 0.0f;
		const std::array<float, 3> bob_target{
			amp * sin_cycle * 0.1f * ground,
			amp * sin_cycle * 0.15f * ground,
			amp * sin_cycle * cos_cycle * 0.12f };
		if ( this->m_vm_bob_arms != arms || !( dt > 0.0f ) || dt > 0.25f )
		{
			this->m_vm_bob = bob_target;
			this->m_vm_bob_arms = arms;
		}
		else
		{
			auto blend = dt / 0.03f;
			if ( blend > 1.0f )
			{
				blend = 0.8f;
			}
			for ( std::size_t i = 0; i < 3; ++i )
			{
				this->m_vm_bob[ i ] += ( bob_target[ i ] - this->m_vm_bob[ i ] ) * blend;
			}
		}

		math::vector3 view{ angles[ 0 ], angles[ 1 ], angles[ 2 ] };
		math::vector3 forward_vec{}, right_vec{}, up_vec{};
		math::helpers::angle_vectors_left( view, &forward_vec, &right_vec, &up_vec );
		const std::array<float, 3> forward{ forward_vec.x, forward_vec.y, forward_vec.z };
		const std::array<float, 3> right{ right_vec.x, right_vec.y, right_vec.z };
		const std::array<float, 3> up{ up_vec.x, up_vec.y, up_vec.z };

		// bob + velocity sway: o engine somou origin += f*L.x + r*L.y + u*L.z e
		// pitch -= 0.4*L.z, yaw -= 0.3*L.y, roll += 0.5*L.z
		std::array<float, 3> lag_removed{};
		for ( std::size_t i = 0; i < 3; ++i )
		{
			lag_removed[ i ] = this->m_vm_bob[ i ] * r_bob + ( s.lag[ i ] - this->m_vm_bob[ i ] ) * r_vel;
		}
		for ( std::size_t i = 0; i < 3; ++i )
		{
			origin[ i ] -= forward[ i ] * lag_removed[ 0 ] + right[ i ] * lag_removed[ 1 ] + up[ i ] * lag_removed[ 2 ];
		}
		auto pitch = angles[ 0 ] + lag_removed[ 2 ] * 0.4f;
		auto yaw = angles[ 1 ] + lag_removed[ 1 ] * 0.3f;
		auto roll = angles[ 2 ] - lag_removed[ 2 ] * 0.5f;

		// rotation sway: origin += forward(view - 0.075*rot) - forward(view)
		if ( r_rot != 0.0f )
		{
			math::vector3 swayed{};
			math::helpers::angle_vectors_left( { view.x - s.rot[ 0 ] * 0.075f, view.y - s.rot[ 1 ] * 0.075f, 0.0f }, &swayed, nullptr, nullptr );
			origin[ 0 ] -= ( swayed.x - forward[ 0 ] ) * r_rot;
			origin[ 1 ] -= ( swayed.y - forward[ 1 ] ) * r_rot;
			origin[ 2 ] -= ( swayed.z - forward[ 2 ] ) * r_rot;
		}

		// in air: z -= 0.4*a, pitch -= 0.2*a
		origin[ 2 ] += s.in_air * 0.4f * r_air;
		pitch += s.in_air * 0.2f * r_air;

		// ladder: z += sin(origin.z*0.08) * ladder * 0.25 (origin do pawn)
		if ( r_lad != 0.0f && s.ladder != 0.0f )
		{
			const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			const auto abs_origin = node ? memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ) : std::nullopt;
			if ( abs_origin && std::isfinite( abs_origin->z ) )
			{
				origin[ 2 ] -= std::sinf( abs_origin->z * 0.08f ) * s.ladder * 0.25f * r_lad;
			}
		}

		// lower weapon: f = (1 - cos(pi*x)) / 2; z += 2f, pitch += 10f
		if ( s.lower > 0.0f )
		{
			const auto f = ( 1.0f - std::cosf( s.lower * std::numbers::pi_v<float> ) ) * 0.5f * r_low;
			origin[ 2 ] -= f * 2.0f;
			pitch -= f * 10.0f;
		}

		if ( std::isfinite( pitch ) && std::isfinite( yaw ) && std::isfinite( roll ) )
		{
			angles[ 0 ] = std::clamp( pitch, -89.999f, 89.999f );
			angles[ 1 ] = yaw;
			angles[ 2 ] = roll;
		}
	}

	void other::do_ragdoll_gravity( )
	{
		const auto& cfg = settings::g_misc.m_ragdoll_gravity;

		const auto cvar = addresses::globals::cvar
			? addresses::globals::cvar->find( "ragdoll_gravity_scale"_hash )
			: nullptr;

		if ( !cvar )
		{
			return;
		}

		if ( !cfg.enabled.value )
		{
			if ( this->m_ragdoll_gravity_applied )
			{
				cvar->m_value.fl = this->m_ragdoll_gravity_original;
				this->m_ragdoll_gravity_applied = false;
			}

			return;
		}

		if ( !this->m_ragdoll_gravity_applied )
		{
			// valor fora de faixa significa layout errado: guarda o default do
			// jogo em vez de devolver lixo no desligar
			const auto original = cvar->m_value.fl;
			this->m_ragdoll_gravity_original = ( original > -100.0f && original < 100.0f ) ? original : 1.0f;
			this->m_ragdoll_gravity_applied = true;
		}

		// reescreve todo frame porque troca de mapa reseta o convar
		cvar->m_value.fl = cfg.scale.value;
	}

} // namespace features::misc
