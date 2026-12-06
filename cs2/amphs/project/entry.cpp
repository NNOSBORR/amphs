#include <pch/pch.hpp>

#include <cstdio>

#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/security/security.hpp>
#include <utilities/security/thread_hide.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/threadpool/threadpool.hpp>
#include <utilities/steam/steam.hpp>
#include <utilities/session/session.hpp>
#include <utilities/heartbeat/heartbeat.hpp>

#include <core/hooks/hooks.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/player_model.hpp>
#include <core/rendering/rendering.hpp>

#include <utilities/diag.hpp>
#include <utilities/init_handshake.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>

namespace {

	std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_previous_exception_filter{};
	PVOID g_vectored_exception_handler{};

	LONG WINAPI diag_unhandled_exception_filter( EXCEPTION_POINTERS* info );

#if defined( DEV )
	hooking::jmp g_minidump_hook{};
	hooking::jmp g_terminate_process_hook{};

	BOOL WINAPI diag_minidump_write_detour(
		HANDLE process,
		DWORD process_id,
		HANDLE file,
		unsigned long dump_type,
		diag::minidump_exception_information* exception,
		void* user_stream,
		void* callback )
	{
		const auto original =
			g_minidump_hook.original<diag::minidump_write_fn>( );
		if ( !diag::g_writing_minidump.get( ) &&
			exception &&
			!exception->client_pointers &&
			exception->exception_pointers )
		{
			diag::record_crash(
				exception->exception_pointers,
				xs( "game fatal handler (Source 2 caught the exception)" ) );
		}

		return original
			? original(
				process,
				process_id,
				file,
				dump_type,
				exception,
				user_stream,
				callback )
			: FALSE;
	}

	bool install_game_crash_capture( )
	{
		if ( !diag::g_minidump_write )
		{
			return false;
		}

		if ( !hooking::manager::create( {
				{
					&g_minidump_hook,
					reinterpret_cast<void*>( diag_minidump_write_detour ),
					"dbghelp!MiniDumpWriteDump",
					reinterpret_cast<std::uintptr_t>( diag::g_minidump_write )
				}
			} ) )
		{
			diag::write(
				diag::level::warning,
				xs( "failed to hook the Source 2 minidump path; "
					"only self/unhandled crashes will be captured" ) );
			return false;
		}

		diag::write(
			diag::level::info,
			xs( "Source 2 fatal minidump path hooked" ) );
		return true;
	}

	BOOL WINAPI diag_terminate_process_detour(
		HANDLE process,
		UINT exit_code )
	{
		const auto original =
			g_terminate_process_hook.original<decltype( &TerminateProcess )>( );

		if ( GetProcessId( process ) == GetCurrentProcessId( ) )
		{
			char stage[ 96 ]{};
			_snprintf_s(
				stage,
				sizeof( stage ),
				_TRUNCATE,
				"TerminateProcess requested for CS2; exit_code=0x%08X",
				exit_code );
			diag::capture_snapshot( stage );
		}

		return original ? original( process, exit_code ) : FALSE;
	}

	bool install_termination_capture( )
	{
		const auto kernel32 = manual_resolver::get_module( L"kernel32.dll" );
		const auto terminate_process = kernel32
			? manual_resolver::get_proc( kernel32, "TerminateProcess" )
			: nullptr;
		if ( !terminate_process ||
			!hooking::manager::create( {
				{
					&g_terminate_process_hook,
					reinterpret_cast<void*>( diag_terminate_process_detour ),
					"kernel32!TerminateProcess",
					reinterpret_cast<std::uintptr_t>( terminate_process )
				}
			} ) )
		{
			diag::write(
				diag::level::warning,
				xs( "failed to hook forced process termination" ) );
			return false;
		}

		diag::write(
			diag::level::info,
			xs( "forced process termination capture hooked" ) );
		return true;
	}
#endif

	// 2026-08-12 — VEH shield direcionado ao AV recorrente no killfeed do CS2
	// (mov rdx,[rcx]; call [rdx+0x50] com rcx = IGameEvent* dangling do Panorama
	// killfeed HUD). Quando o AV bate NESSE endereco exato, pulamos as duas
	// instrucoes (6 bytes) e devolvemos ptr para string vazia em RAX — como se
	// o GetString houvesse retornado "". O caller e o codigo do killfeed HUD
	// do CS2, que suporta receber "" nesse retorno sem crashar. Tudo o mais
	// passa direto. Foi observado 5 crashes seguidos identicos aqui apos o
	// hook de killfeed ja estar desligado — bug de lifetime do proprio CS2.
	//
	// 2026-08-21 — o site NAO e' mais RVA fixa (era 0x988751; o update de 19/08
	// deslocou pra 0x988AF1 e o shield parou de acionar). Agora resolvemos por
	// sig na hora de armar: a sequencia abaixo e' unica no client.dll e o site
	// protegido comeca 6 bytes depois do inicio do match (dai o "+6").
	//   49 8B 4E 08   mov rcx, [r14+8]
	//   8B E8         mov ebp, eax
	//   48 8B 11      mov rdx, [rcx]      <- site (rcx dangling/null)
	//   FF 52 50      call [rdx+0x50]
	// Pattern string is decrypted at use-site via xs() to keep it out of .rdata
	// (static detection surface — see also protection/patterns.cpp which has 170+
	// of these; those are in a dedicated _addr section via templated holders and
	// cannot be swapped to xs() without redesigning the ADDRESS_IMPL macro).
	inline const char k_kf_shield_empty_string[] = "";
	inline std::atomic<bool> g_kf_shield_logged{ false };
	inline std::atomic<std::uintptr_t> g_kf_shield_target{ 0 };

	LONG CALLBACK killfeed_crash_shield( EXCEPTION_POINTERS* info )
	{
		if ( !info || !info->ExceptionRecord || !info->ContextRecord )
		{
			return EXCEPTION_CONTINUE_SEARCH;
		}
		if ( info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION )
		{
			return EXCEPTION_CONTINUE_SEARCH;
		}

		const auto crash_target = g_kf_shield_target.load( std::memory_order_acquire );
		const auto crash_addr = reinterpret_cast<std::uintptr_t>( info->ExceptionRecord->ExceptionAddress );
		if ( !crash_target || crash_addr != crash_target )
		{
			return EXCEPTION_CONTINUE_SEARCH;
		}

		auto* ctx = info->ContextRecord;
		ctx->Rax = reinterpret_cast<std::uintptr_t>( k_kf_shield_empty_string );
		ctx->Rip += 6ull;

		if ( !g_kf_shield_logged.exchange( true, std::memory_order_acq_rel ) )
		{
			diag::write(
				diag::level::warning,
				xs( "killfeed_crash_shield: caught AV at the killfeed GetString site, "
					"skipped mov+call, RAX set to empty string. Further shields "
					"of this exact site will be silent." ) );
		}

		return EXCEPTION_CONTINUE_EXECUTION;
	}

	// ─── forense de falta no codigo do JOGO ─────────────────────────────────
	// 2026-10-30: o CS2 fechou num job do client (client+0xAB1BD0) lendo
	// C_BaseAnimGraph+0x11A8 = 0x3F350481 (um float, nao ponteiro) e o amphs nao
	// deixou uma linha: o handler do Steam toma o unhandled e mata o processo por
	// fora (os hooks de MiniDumpWriteDump/TerminateProcess do DEV nem rodam), e o
	// dump dele nao tem heap. Aqui, na PRIMEIRA chance e em toda build:
	// registradores, os objetos que eles apontam (classe pelo RTTI do jogo) e a
	// pilha candidata — o bastante pra saber qual entidade estava podre. No
	// DEV/minidump essas faixas tambem entram no dump (diag::add_extra_range).
	// Uma vez por endereco (8 no maximo) e numa thread propria: pode ser stack
	// overflow ou um job com pouca pilha. Falta que o jogo trata sozinho tambem
	// cai aqui — por isso o "first chance" no cabecalho.
	struct game_fault_request
	{
		EXCEPTION_RECORD record{};
		CONTEXT context{};
		std::uintptr_t stack_base{};
		std::uintptr_t stack_limit{};
		DWORD thread_id{};
		bool amphs_on_stack{};
	};

	game_fault_request g_game_fault{};
	volatile LONG g_game_fault_busy{};
	volatile LONG64 g_game_fault_sites[ 8 ]{};

	enum class value_kind
	{
		none,
		image,
		object,
		heap,
		unmapped
	};

	bool claim_fault_site( std::uintptr_t site )
	{
		for ( auto& slot : g_game_fault_sites )
		{
			const auto previous = InterlockedCompareExchange64( &slot, static_cast<LONG64>( site ), 0 );
			if ( previous == 0 )
			{
				return true;
			}

			if ( previous == static_cast<LONG64>( site ) )
			{
				return false;
			}
		}

		return false;
	}

	// AV/IN_PAGE/stack overflow/divisao. PRIV/ILLEGAL ficam de fora: sonda de
	// CPU/VM (Themida, libs de feature detect) usa e trata isso de proposito.
	bool is_game_fault_code( DWORD code )
	{
		return code == static_cast<DWORD>( EXCEPTION_ACCESS_VIOLATION ) ||
			code == static_cast<DWORD>( EXCEPTION_IN_PAGE_ERROR ) ||
			code == static_cast<DWORD>( EXCEPTION_STACK_OVERFLOW ) ||
			code == static_cast<DWORD>( EXCEPTION_INT_DIVIDE_BY_ZERO );
	}

	bool plausible_pointer( std::uintptr_t value )
	{
		return value >= 0x10000 && value <= 0x7FFFFFFEFFFFull;
	}

	// "client.dll+0x1234"; o amphs e manual-mapped (fora do PEB) e sai como amphs+0x...
	bool describe_image_address( std::uintptr_t value, char* out, std::size_t size )
	{
		if ( diag::is_module_address( reinterpret_cast<const void*>( value ) ) )
		{
			_snprintf_s( out, size, _TRUNCATE, "amphs+0x%llX",
				static_cast<unsigned long long>( value - reinterpret_cast<std::uintptr_t>( diag::g_module ) ) );
			return true;
		}

		if ( !manual_resolver::find_module_containing( reinterpret_cast<const void*>( value ) ) )
		{
			return false;
		}

		diag::format_module_address( out, size, reinterpret_cast<const void*>( value ) );
		return true;
	}

	// vtable -> classe pelo RTTI do MSVC: vtable[-1] = Complete Object Locator
	// (assinatura 1 no x64), +0x0C = RVA do TypeDescriptor, nome em +0x10.
	bool rtti_class_name( std::uintptr_t vtable, char* out, std::size_t size )
	{
		const auto module = manual_resolver::find_module_containing( reinterpret_cast<const void*>( vtable ) );
		if ( !module )
		{
			return false;
		}

		const auto locator = memory::safe_read<std::uintptr_t>( vtable - sizeof( std::uintptr_t ) );
		if ( !locator || manual_resolver::find_module_containing( reinterpret_cast<const void*>( *locator ) ) != module )
		{
			return false;
		}

		const auto signature = memory::safe_read<std::uint32_t>( *locator );
		const auto type_rva = memory::safe_read<std::int32_t>( *locator + 0x0C );
		if ( !signature || *signature != 1 || !type_rva || *type_rva <= 0 )
		{
			return false;
		}

		char name[ 128 ]{};
		const auto* type_name = reinterpret_cast<const char*>( reinterpret_cast<std::uintptr_t>( module ) + *type_rva + 0x10 );
		if ( !memory::safe_string( type_name, name, sizeof( name ) ) ||
			name[ 0 ] != '.' || name[ 1 ] != '?' || name[ 2 ] != 'A' || !name[ 3 ] )
		{
			return false;
		}

		// ".?AVC_CSPlayerPawn@@" -> "C_CSPlayerPawn"
		const char* begin = name + 4;
		int length{};
		while ( begin[ length ] && !( begin[ length ] == '@' && begin[ length + 1 ] == '@' ) )
		{
			++length;
		}

		_snprintf_s( out, size, _TRUNCATE, "%.*s", length, begin );
		return true;
	}

	value_kind describe_value( std::uintptr_t value, char* out, std::size_t size )
	{
		out[ 0 ] = '\0';
		if ( !plausible_pointer( value ) )
		{
			return value_kind::none;
		}

		if ( describe_image_address( value, out, size ) )
		{
			return value_kind::image;
		}

		const auto first = memory::safe_read<std::uintptr_t>( value );
		if ( !first )
		{
			_snprintf_s( out, size, _TRUNCATE, "unmapped" );
			return value_kind::unmapped;
		}

		char name[ 96 ]{};
		if ( rtti_class_name( *first, name, sizeof( name ) ) )
		{
			_snprintf_s( out, size, _TRUNCATE, "obj %s", name );
			return value_kind::object;
		}

		_snprintf_s( out, size, _TRUNCATE, "heap" );
		return value_kind::heap;
	}

	// Byte de call antes do endereco: E8 rel32, FF /2 com 2..7 bytes de operando.
	bool looks_like_return( std::uintptr_t value )
	{
		const auto byte_at = [ value ]( std::uintptr_t back )
		{
			const auto read = memory::safe_read<std::uint8_t>( value - back );
			return read ? *read : 0u;
		};

		return byte_at( 5 ) == 0xE8 || byte_at( 2 ) == 0xFF || byte_at( 3 ) == 0xFF ||
			byte_at( 4 ) == 0xFF || byte_at( 6 ) == 0xFF || byte_at( 7 ) == 0xFF;
	}

	// [address - before, address + after) cortado na regiao commitada.
	void add_dump_range( std::uintptr_t address, std::size_t before, std::size_t after )
	{
#if defined( DEV ) || defined( AMPHS_ENABLE_MINIDUMP )
		MEMORY_BASIC_INFORMATION region{};
		if ( !VirtualQuery( reinterpret_cast<const void*>( address ), &region, sizeof( region ) ) ||
			region.State != MEM_COMMIT || ( region.Protect & ( PAGE_GUARD | PAGE_NOACCESS ) ) )
		{
			return;
		}

		const auto region_begin = reinterpret_cast<std::uintptr_t>( region.BaseAddress );
		const auto region_end = region_begin + region.RegionSize;
		const auto begin = std::max( region_begin, address > before ? address - before : 0 );
		const auto end = std::min( region_end, address + after );
		if ( end > begin )
		{
			diag::add_extra_range( begin, end - begin );
		}
#else
		( void ) address;
		( void ) before;
		( void ) after;
#endif
	}

	// 12 qwords do objeto + o que cada um aponta (imagem ou classe RTTI).
	void dump_object_block( const char* label, std::uintptr_t address )
	{
		constexpr int k_words = 12;
		std::uint64_t words[ k_words ]{};
		int count{};
		for ( ; count < k_words; ++count )
		{
			const auto word = memory::safe_read<std::uint64_t>( address + count * 8ull );
			if ( !word )
			{
				break;
			}

			words[ count ] = *word;
		}

		for ( int row = 0; row < count; row += 4 )
		{
			char line[ 160 ]{};
			int used = _snprintf_s( line, sizeof( line ), _TRUNCATE, "    [%s+0x%02X]", label, row * 8 );
			for ( int i = row; i < count && i < row + 4 && used > 0; ++i )
			{
				const int added = _snprintf_s( line + used, sizeof( line ) - used, _TRUNCATE, " %016llX",
					static_cast<unsigned long long>( words[ i ] ) );
				used = added > 0 ? used + added : -1;
			}
			diag::write( diag::level::error, line );
		}

		for ( int i = 0; i < count; ++i )
		{
			char note[ 160 ]{};
			const auto kind = describe_value( words[ i ], note, sizeof( note ) );
			if ( kind != value_kind::image && kind != value_kind::object )
			{
				continue;
			}

			diag::writef( diag::level::error, xs( "    [%s+0x%02X] -> 0x%llX %s" ), label, i * 8,
				static_cast<unsigned long long>( words[ i ] ), note );
			if ( kind == value_kind::object )
			{
				add_dump_range( words[ i ], 0, 0x2000 );
			}
		}
	}

	DWORD WINAPI game_fault_report_thread( void* )
	{
		security::hide_current_thread_from_debugger( );

		auto& request = g_game_fault;
		const auto& record = request.record;
		const auto& context = request.context;

		// Pilha primeiro: o cabecalho diz se tem frame nosso.
		char frames[ 24 ][ 96 ]{};
		int frame_count{};
		const auto stack_end = std::min<std::uintptr_t>( request.stack_base, context.Rsp + 0x1800 );
		for ( auto slot = context.Rsp; slot + 8 <= stack_end && frame_count < 24; slot += 8 )
		{
			const auto value = memory::safe_read<std::uintptr_t>( slot );
			if ( !value || !plausible_pointer( *value ) )
			{
				continue;
			}

			char where[ 96 ]{};
			if ( !describe_image_address( *value, where, sizeof( where ) ) || !looks_like_return( *value ) )
			{
				continue;
			}

			if ( diag::is_module_address( reinterpret_cast<const void*>( *value ) ) )
			{
				request.amphs_on_stack = true;
			}

			_snprintf_s( frames[ frame_count++ ], sizeof( frames[ 0 ] ), _TRUNCATE, "%s", where );
		}

		char location[ MAX_PATH + 32 ]{};
		diag::format_module_address( location, sizeof( location ), record.ExceptionAddress );

		if ( ( record.ExceptionCode == static_cast<DWORD>( EXCEPTION_ACCESS_VIOLATION ) ||
				record.ExceptionCode == static_cast<DWORD>( EXCEPTION_IN_PAGE_ERROR ) ) &&
			record.NumberParameters > 1 )
		{
			const auto operation = record.ExceptionInformation[ 0 ];
			diag::writef( diag::level::fatal,
				xs( "GAME FAULT %s (0x%08lX) at %s, %s 0x%llX, thread %lu, amphs_on_stack=%s (first chance)" ),
				diag::exception_name( record.ExceptionCode ), record.ExceptionCode, location,
				operation == 1 ? "write" : operation == 8 ? "execute" : "read",
				static_cast<unsigned long long>( record.ExceptionInformation[ 1 ] ),
				request.thread_id, request.amphs_on_stack ? "yes" : "no" );
		}
		else
		{
			diag::writef( diag::level::fatal,
				xs( "GAME FAULT %s (0x%08lX) at %s, thread %lu, amphs_on_stack=%s (first chance)" ),
				diag::exception_name( record.ExceptionCode ), record.ExceptionCode, location,
				request.thread_id, request.amphs_on_stack ? "yes" : "no" );
		}

		struct named_register
		{
			const char* name;
			std::uint64_t value;
		};

		const named_register registers[]{
			{ "rax", context.Rax }, { "rbx", context.Rbx }, { "rcx", context.Rcx }, { "rdx", context.Rdx },
			{ "rsi", context.Rsi }, { "rdi", context.Rdi }, { "rbp", context.Rbp }, { "rsp", context.Rsp },
			{ "r8", context.R8 }, { "r9", context.R9 }, { "r10", context.R10 }, { "r11", context.R11 },
			{ "r12", context.R12 }, { "r13", context.R13 }, { "r14", context.R14 }, { "r15", context.R15 },
		};

		value_kind kinds[ std::size( registers ) ]{};
		for ( std::size_t i = 0; i < std::size( registers ); ++i )
		{
			char note[ 160 ]{};
			kinds[ i ] = describe_value( registers[ i ].value, note, sizeof( note ) );
			if ( kinds[ i ] == value_kind::heap &&
				registers[ i ].value >= request.stack_limit && registers[ i ].value < request.stack_base )
			{
				_snprintf_s( note, sizeof( note ), _TRUNCATE, "stack" );
			}
			diag::writef( diag::level::error, xs( "  %-3s=0x%016llX %s" ), registers[ i ].name,
				static_cast<unsigned long long>( registers[ i ].value ), note );
		}

		// Objetos apontados pelos registradores (pilha da thread fica de fora:
		// o minidump ja leva).
		for ( std::size_t i = 0; i < std::size( registers ); ++i )
		{
			const auto value = registers[ i ].value;
			if ( kinds[ i ] != value_kind::heap && kinds[ i ] != value_kind::object )
			{
				continue;
			}

			if ( value >= request.stack_limit && value < request.stack_base )
			{
				continue;
			}

			bool repeated{};
			for ( std::size_t j = 0; j < i; ++j )
			{
				repeated |= registers[ j ].value == value;
			}

			if ( repeated )
			{
				continue;
			}

			dump_object_block( registers[ i ].name, value );
			add_dump_range( value, 0x100, 0x2000 );
		}

		for ( int i = 0; i < frame_count; i += 4 )
		{
			diag::writef( diag::level::error, xs( "  ret? %s %s %s %s" ), frames[ i ],
				i + 1 < frame_count ? frames[ i + 1 ] : "", i + 2 < frame_count ? frames[ i + 2 ] : "",
				i + 3 < frame_count ? frames[ i + 3 ] : "" );
		}

		return 0;
	}

	// true = relatorio escrito; amphs_on_stack sai junto (decide o dump no DEV).
	bool report_game_fault( EXCEPTION_POINTERS* info, bool& amphs_on_stack )
	{
		amphs_on_stack = false;
		const auto* record = info->ExceptionRecord;
		if ( !info->ContextRecord || !is_game_fault_code( record->ExceptionCode ) )
		{
			return false;
		}

		// Codigo fora de qualquer imagem do PEB (VM/trampolim/JIT) nao e do
		// jogo; rip lixo (execute) entra mesmo assim — e o caso de vtable podre.
		const bool execute_fault = record->ExceptionCode == static_cast<DWORD>( EXCEPTION_ACCESS_VIOLATION ) &&
			record->NumberParameters > 1 && record->ExceptionInformation[ 0 ] == 8;
		if ( !execute_fault && !manual_resolver::find_module_containing( record->ExceptionAddress ) )
		{
			return false;
		}

		if ( !claim_fault_site( reinterpret_cast<std::uintptr_t>( record->ExceptionAddress ) ) ||
			InterlockedCompareExchange( &g_game_fault_busy, 1, 0 ) != 0 )
		{
			return false;
		}

		g_game_fault.record = *record;
		g_game_fault.record.ExceptionRecord = nullptr;
		g_game_fault.context = *info->ContextRecord;
		const auto* tib = reinterpret_cast<const NT_TIB*>( NtCurrentTeb( ) );
		g_game_fault.stack_base = reinterpret_cast<std::uintptr_t>( tib->StackBase );
		g_game_fault.stack_limit = reinterpret_cast<std::uintptr_t>( tib->StackLimit );
		g_game_fault.thread_id = GetCurrentThreadId( );
		g_game_fault.amphs_on_stack = false;

		bool finished{};
		if ( const auto thread = CreateThread( nullptr, 0, game_fault_report_thread, nullptr, 0, nullptr ) )
		{
			finished = WaitForSingleObject( thread, 5000 ) == WAIT_OBJECT_0;
			CloseHandle( thread );
		}

		amphs_on_stack = g_game_fault.amphs_on_stack;
		// Se a thread travou (lock do loader/heap preso na thread que faltou),
		// o request continua em uso: fica ocupado e nao reporta mais nada.
		if ( finished )
		{
			InterlockedExchange( &g_game_fault_busy, 0 );
		}

		return finished;
	}

	LONG CALLBACK diag_vectored_exception_filter( EXCEPTION_POINTERS* info )
	{
		if ( !info || !info->ExceptionRecord ||
			!diag::is_serious_exception( info->ExceptionRecord->ExceptionCode ) )
		{
			return EXCEPTION_CONTINUE_SEARCH;
		}

		const bool foreign_fault = !diag::is_module_address( info->ExceptionRecord->ExceptionAddress );

#if !defined( DEV ) && !defined( AMPHS_ENABLE_MINIDUMP )
		// Ship: so falta do jogo passa daqui. Filtro barato antes do TLS (o
		// tls_var aloca na primeira leitura de cada thread).
		if ( !foreign_fault || !is_game_fault_code( info->ExceptionRecord->ExceptionCode ) )
		{
			return EXCEPTION_CONTINUE_SEARCH;
		}
#endif

		if ( diag::probe_active( ) )
		{
			return EXCEPTION_CONTINUE_SEARCH;
		}

		// Falta no codigo do jogo fora de qualquer escopo nosso: forense em toda
		// build (ver report_game_fault).
		bool amphs_on_stack{};
		const bool game_fault_reported =
			foreign_fault &&
			diag::g_exception_scope_depth.get( ) == 0 &&
			report_game_fault( info, amphs_on_stack );

#if !defined( DEV ) && !defined( AMPHS_ENABLE_MINIDUMP )
		( void ) game_fault_reported;
		return EXCEPTION_CONTINUE_SEARCH;
#else
		// The host or Steam may replace the single process-wide last-chance
		// filter after injection. Re-arm it at first chance and preserve the
		// displaced handler so the host still receives the crash after us.
		const auto displaced_filter =
			SetUnhandledExceptionFilter( diag_unhandled_exception_filter );
		if ( displaced_filter != diag_unhandled_exception_filter )
		{
			g_previous_exception_filter.store(
				displaced_filter,
				std::memory_order_release );
		}

		if ( diag::is_module_address( info->ExceptionRecord->ExceptionAddress ) )
		{
			diag::record_crash(
				info,
				diag::g_exception_scope_depth.get( )
					? diag::exception_phase( )
					: "first-chance fault in vixy DLL" );
			return EXCEPTION_CONTINUE_SEARCH;
		}

		if ( diag::g_exception_scope_depth.get( ) == 0 )
		{
			// Dump com o heap que o forense marcou. Com frame nosso na pilha a
			// falta veio de chamada nossa (quase sempre sob __try) e nao gasta o
			// dump unico do processo.
			if ( game_fault_reported && !amphs_on_stack )
			{
				diag::record_crash( info, xs( "game fault outside amphs (first chance)" ) );
			}

			return EXCEPTION_CONTINUE_SEARCH;
		}

		const auto code = info->ExceptionRecord->ExceptionCode;
		const auto instruction =
			reinterpret_cast<std::uintptr_t>( info->ExceptionRecord->ExceptionAddress );
		const auto accessed =
			info->ExceptionRecord->NumberParameters > 1
				? info->ExceptionRecord->ExceptionInformation[ 1 ]
				: 0;

		HMODULE fault_module = instruction ? manual_resolver::find_module_containing( reinterpret_cast<const void*>( instruction ) ) : nullptr;
		char module_path[ MAX_PATH ]{ "unknown" };
		std::uintptr_t module_base{};
		if ( fault_module )
		{
			module_base = reinterpret_cast<std::uintptr_t>( fault_module );
			manual_resolver::module_file_name_ascii( fault_module, module_path, MAX_PATH );
		}

		const auto* module_name = strrchr( module_path, '\\' );
		module_name = module_name ? module_name + 1 : module_path;

		char buf[ 384 ]{};
		_snprintf_s(
			buf, sizeof( buf ), _TRUNCATE,
			"FEATURE EXCEPTION [%s] 0x%08lX at %s+0x%llX (0x%p), accessed 0x%p",
			diag::exception_phase( ),
			code,
			module_name,
			module_base
				? static_cast<unsigned long long>( instruction - module_base )
				: 0ull,
			info->ExceptionRecord->ExceptionAddress,
			reinterpret_cast<void*>( accessed ) );
		diag::step( buf );

		return EXCEPTION_CONTINUE_SEARCH;
#endif
	}

	LONG WINAPI diag_unhandled_exception_filter( EXCEPTION_POINTERS* info )
	{
		if ( !info || !info->ExceptionRecord )
		{
			return EXCEPTION_CONTINUE_SEARCH;
		}

		const auto instruction =
			reinterpret_cast<std::uintptr_t>( info->ExceptionRecord->ExceptionAddress );
		const auto accessed =
			info->ExceptionRecord->NumberParameters > 1
				? info->ExceptionRecord->ExceptionInformation[ 1 ]
				: 0;

		HMODULE fault_module = instruction ? manual_resolver::find_module_containing( reinterpret_cast<const void*>( instruction ) ) : nullptr;
		char module_path[ MAX_PATH ]{ "unknown" };
		std::uintptr_t module_base{};
		if ( fault_module )
		{
			module_base = reinterpret_cast<std::uintptr_t>( fault_module );
			manual_resolver::module_file_name_ascii( fault_module, module_path, MAX_PATH );
		}

		const auto* module_name = strrchr( module_path, '\\' );
		module_name = module_name ? module_name + 1 : module_path;

		char buf[ 384 ]{};
		_snprintf_s(
			buf, sizeof( buf ), _TRUNCATE,
			"UNHANDLED EXCEPTION 0x%08lX at %s+0x%llX (0x%p), accessed 0x%p",
			info->ExceptionRecord->ExceptionCode,
			module_name,
			module_base
				? static_cast<unsigned long long>( instruction - module_base )
				: 0ull,
			info->ExceptionRecord->ExceptionAddress,
			reinterpret_cast<void*>( accessed ) );
		diag::write( diag::level::fatal, buf );
		diag::record_crash( info, xs( "unhandled exception" ) );

		const auto previous_filter =
			g_previous_exception_filter.load( std::memory_order_acquire );
		if ( previous_filter &&
			previous_filter != diag_unhandled_exception_filter )
		{
			return previous_filter( info );
		}

		return EXCEPTION_CONTINUE_SEARCH;
	}

#if defined( DEV )
	#define INIT_FAIL( msg ) \
		do { \
			auto _amphs_init_x = xorstr( msg ); \
			const char* const _amphs_init_msg = _amphs_init_x.crypt_get( ); \
			diag::write( diag::level::error, _amphs_init_msg ); \
			init_handshake::set_fail( _amphs_init_msg ); \
			return 0; \
		} while ( 0 )

	#define INIT_WARN( msg ) diag::write( diag::level::warning, xs( msg ) )
#else
	#define INIT_FAIL( msg ) \
		do { \
			auto _amphs_init_x = xorstr( msg ); \
			const char* const _amphs_init_msg = _amphs_init_x.crypt_get( ); \
			diag::write( diag::level::error, _amphs_init_msg ); \
			init_handshake::set_fail( _amphs_init_msg ); \
			MessageBoxA( nullptr, _amphs_init_msg, xs( "..." ), MB_ICONERROR ); \
			return 0; \
		} while ( 0 )

	#define INIT_WARN( msg ) INIT_FAIL( msg )
#endif

	DWORD WINAPI init_thread_impl( LPVOID param )
	{
		const auto module_handle = static_cast<HMODULE>( param );

		// Cria o file-mapping ANTES do primeiro diag::step pra que o injector,
		// pollando após o retorno do entry point, consiga abrir e acompanhar
		// desde o começo. Falha silenciosa aqui só perde o feedback — a init
		// prossegue normal e o skin changer sobe do mesmo jeito.
		init_handshake::initialize( );

		diag::step( xs( "stage: thread start" ) );
		diag::initialize_crash_dumps( );

		g_previous_exception_filter.store(
			SetUnhandledExceptionFilter( diag_unhandled_exception_filter ),
			std::memory_order_release );
		g_vectored_exception_handler =
			AddVectoredExceptionHandler( 1, diag_vectored_exception_filter );
		if ( !g_vectored_exception_handler )
		{
			diag::writef(
				diag::level::error,
				"failed to install vectored exception handler; win32_error=%lu",
				GetLastError( ) );
		}
		else
		{
			diag::write( diag::level::info, xs( "crash handlers installed" ) );
		}

		// Instala DEPOIS do diag filter com priority=1 → chamado ANTES dele
		// (Win32 chain rule: mais recente com priority=1 roda primeiro).
		// Faz o shortcut da instrucao crashante ANTES do diag registrar dump.
		// O alvo vem de SIG SCAN (sobrevive a updates do CS2); se a sig sumir
		// num update futuro, o shield fica DESARMADO e o crash cai no fluxo
		// normal de dump — nunca pula bytes no lugar errado.
		const auto kf_shield_site = memory::resolve_pattern( xs( "client.dll:49 8B 4E 08 8B E8 48 8B 11 FF 52 50 +6" ) );
		if ( !kf_shield_site )
		{
			diag::write(
				diag::level::error,
				xs( "killfeed crash shield DISARMED: sig not found in client.dll "
					"(CS2 update mudou o codigo? re-verificar a sequencia)" ) );
		}
		else
		{
			g_kf_shield_target.store( kf_shield_site, std::memory_order_release );

			if ( !AddVectoredExceptionHandler( 1, killfeed_crash_shield ) )
			{
				diag::writef(
					diag::level::error,
					"failed to install killfeed crash shield; win32_error=%lu",
					GetLastError( ) );
			}
			else
			{
				const auto client_base = memory::get_module_base( "client.dll" );
				diag::writef(
					diag::level::info,
					"killfeed crash shield armed (sig resolved: client.dll+0x%llX)",
					static_cast<unsigned long long>( client_base ? kf_shield_site - client_base : kf_shield_site ) );
			}
		}

		diag::step( xs( "stage: coinit" ) );
		const auto coinit_result =
			CoInitializeEx( nullptr, COINIT_MULTITHREADED );
		if ( FAILED( coinit_result ) )
		{
			diag::writef(
				diag::level::warning,
				"CoInitializeEx failed; hresult=0x%08lX",
				coinit_result );
		}

		diag::step( xs( "stage: config" ) );
		config::initialize( );
		settings::finalize_binds( );
		// Safe mode volta LIGADO a cada injecao, doa o que o config salvo
		// disser. Desligar e uma decisao consciente por sessao, nunca um
		// estado herdado sem o usuario perceber. Os pontos de load de config
		// (menu.config.cpp) reforcam a mesma regra.
		settings::g_misc.safe_mode.value = true;
		settings::g_misc.safe_mode.armed = true;

		diag::step( xs( "stage: regions" ) );
		security::regions::add_module( module_handle );

		diag::step( xs( "stage: logging" ) );
		{
			if ( !logging::console::initialize( ) )
			{
#if defined( DEV )
				INIT_WARN( "failed to initialize console logging." );
#else
				INIT_FAIL( "failed to initialize console logging." );
#endif
			}

			if ( !logging::popup::initialize( ) )
			{
#if defined( DEV )
				INIT_WARN( "failed to initialize popup logging." );
#else
				INIT_FAIL( "failed to initialize popup logging." );
#endif
			}
		}

		diag::step( xs( "stage: integrity" ) );
		{
			if ( !security::integrity::initialize( ) )
			{
				INIT_FAIL( "failed to initialize integrity checks." );
			}

#if defined( DEV )
			install_game_crash_capture( );
			install_termination_capture( );
#endif

			if ( !threadpool::initialize( ) )
			{
				INIT_FAIL( "failed to initialize thread pool." );
			}

			if ( !steam::http::initialize( ) )
			{
				INIT_FAIL( "failed to initialize steam http." );
			}

			if ( !steam::friends::initialize( ) )
			{
				INIT_FAIL( "failed to initialize steam friends." );
			}

			if ( !steam::user::initialize( ) )
			{
				INIT_FAIL( "failed to initialize steam user." );
			}

			if ( !steam::utils::initialize( ) )
			{
				INIT_FAIL( "failed to initialize steam utils." );
			}

			// Login session from Amphs/amphs injector (vixy.pro) — shared mem + file
			diag::step( xs( "stage: session" ) );
			session::start( );
		}

		diag::step( xs( "stage: addresses" ) );
		{
			if ( !addresses::modules::initialize( ) )
			{
				INIT_FAIL( "failed to initialize module addresses." );
			}

			if ( !addresses::globals::initialize( ) )
			{
				INIT_FAIL( "failed to initialize global addresses." );
			}

			if ( !addresses::functions::initialize( ) )
			{
				INIT_FAIL( "failed to initialize function addresses." );
			}
		}

		diag::step( xs( "stage: systems" ) );
		{
			if ( !systems::materials::initialize( ) )
			{
				INIT_FAIL( "failed to initialize materials system." );
			}

			if ( !systems::events::initialize( ) )
			{
				INIT_FAIL( "failed to initialize event system." );
			}

			if ( !systems::g_icons.initialize( ) )
			{
				INIT_FAIL( "failed to initialize vpk parse system." );
			}

			if ( !systems::g_model_preview.initialize( ) )
			{
				INIT_FAIL( "failed to initialize model preview system." );
			}
		}

		diag::step( xs( "stage: econ" ) );
		{
			if ( !features::changer::g_econ_item_system.initialize( ) )
			{
				INIT_FAIL( "failed to initialize econ item system." );
			}
		}

		diag::step( xs( "stage: hooks" ) );
		{
			if ( !hooks::utility::initialize( ) )
			{
				INIT_FAIL( "failed to initialize utility hooks." );
			}

			if ( !hooks::cheat::initialize( ) )
			{
				INIT_FAIL( "failed to initialize cheat hooks." );
			}
		}

		diag::step( xs( "stage: cvars" ) );
		{
			if ( !addresses::globals::cvar->unlock_all( ) )
			{
				INIT_FAIL( "failed to unlock hidden cvars." );
			}
		}

		diag::step( xs( "stage: skyboxes" ) );
		features::world::g_scene.discover_skyboxes( );

		diag::step( xs( "stage: model preload" ) );
		{
			// Thread propria (puro filesystem, zero engine): scan() deixa a aba
			// do menu pronta, e o warm-read vmdl→vmat→vtex dos modelos salvos no
			// config poe tudo no cache do Windows — o precache do engine que roda
			// em seguida (on_precache_tick, no menu principal) le RAM, e a
			// selecao in-game nao trava mais a tela.
			std::vector<std::string> model_paths{};
			const auto add_model = [ & ]( bool enabled, const std::string& path )
			{
				if ( enabled && !path.empty( ) )
				{
					model_paths.push_back( path );
				}
			};

			add_model( settings::g_changer.player_model.enabled.value, settings::g_changer.player_model.path.value );
			add_model( settings::g_esp.m_player.m_team_model.enabled.value, settings::g_esp.m_player.m_team_model.path.value );
			add_model( settings::g_esp.m_player.m_enemy_model.enabled.value, settings::g_esp.m_player.m_enemy_model.path.value );

			// custom weapon models: mesmo validate + warm de disco
			for ( const auto& [def, path] : settings::g_changer.weapon_models.snapshot( ) )
			{
				add_model( true, path );
			}

			features::changer::player_model::preload_async( std::move( model_paths ) );
		}

		diag::step( xs( "stage: done" ) );
		init_handshake::set_ok( );
		// sinal de vida pro site (sessao de uso em Admin > Security) — so com init OK
		heartbeat::start( );
		return 1;
	}

	DWORD diag_exception_filter( EXCEPTION_POINTERS* info )
	{
		char buf[ 128 ]{};
		_snprintf_s( buf, sizeof( buf ), _TRUNCATE, "EXCEPTION 0x%08lX at 0x%p", info->ExceptionRecord->ExceptionCode, info->ExceptionRecord->ExceptionAddress );
		diag::write( diag::level::fatal, buf );
		diag::record_crash( info, xs( "initialization thread" ) );
		init_handshake::set_fail( buf );
		return EXCEPTION_EXECUTE_HANDLER;
	}

	DWORD WINAPI init_thread( LPVOID param )
	{
		// VAC Live walks every TID with GetThreadContext + StackWalk64 and
		// flags return addresses that fall outside loaded modules. Hide this
		// thread (lpStartAddress = &init_thread, which lives inside the
		// manual-mapped DLL and is already a dead giveaway) before anything
		// else touches CS2 memory. ThreadHideFromDebugger makes the kernel
		// skip the TID in toolhelp snapshots.
		security::hide_current_thread_from_debugger( );

		__try
		{
			return init_thread_impl( param );
		}
		__except ( diag_exception_filter( GetExceptionInformation( ) ) )
		{
			return 0;
		}
	}

} // namespace

extern "C" int __stdcall entry( HMODULE module_handle, DWORD reason, LPVOID reserved )
{
	if ( reason == DLL_PROCESS_ATTACH )
	{
		_CRT_INIT( module_handle, reason, reserved );
		DisableThreadLibraryCalls( module_handle );

		diag::set_module( module_handle );
		diag::step( xs( "stage: dll attach" ) );
		// Antes saia "development diagnostics" em toda build, inclusive ship —
		// enganava quem lia o log de um crash (o ship nao tem dump nenhum).
#if defined( DEV )
		diag::step( xs( "build: development diagnostics" ) );
#elif defined( AMPHS_ENABLE_MINIDUMP )
		diag::step( xs( "build: ship + minidump" ) );
#else
		diag::step( xs( "build: ship" ) );
#endif

		diag::step( xs( "stage: crt done, spawning thread" ) );

		const auto thread = CreateThread( nullptr, 0, init_thread, module_handle, 0, nullptr );
		if ( !thread )
		{
			diag::writef(
				diag::level::error,
				"failed to create initialization thread; win32_error=%lu",
				GetLastError( ) );
			return 0;
		}

		CloseHandle( thread );
		return 1;
	}
	else if ( reason == DLL_PROCESS_DETACH )
	{
#if defined( DEV )
		if ( g_vectored_exception_handler )
		{
			RemoveVectoredExceptionHandler( g_vectored_exception_handler );
			g_vectored_exception_handler = nullptr;
		}

		const auto previous_filter =
			g_previous_exception_filter.exchange(
				nullptr,
				std::memory_order_acq_rel );
		const auto current_filter =
			SetUnhandledExceptionFilter( previous_filter );
		if ( current_filter != diag_unhandled_exception_filter )
		{
			SetUnhandledExceptionFilter( current_filter );
		}

		g_terminate_process_hook.reset( );
		g_minidump_hook.reset( );

		features::esp::player::g_chams.bt( ).shutdown( );
		features::esp::player::g_chams.os( ).shutdown( );

		features::world::g_weather.release( );
		features::world::g_sky_objects.release( );
		rendering::g_menu.shutdown( );

		systems::events::shutdown( );
		hooks::utility::shutdown( );
		hooks::cheat::shutdown( );
		CoUninitialize( );
#endif

		diag::shutdown( );

#if defined( DEV )
		_CRT_INIT( module_handle, reason, reserved );
#endif
	}

	return 1;
}
