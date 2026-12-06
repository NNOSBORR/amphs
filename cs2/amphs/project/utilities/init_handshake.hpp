#pragma once

// Init handshake — o payload publica seu estado de inicialização num
// file-mapping nomeado (Local\WinSockMon_<PID>), e o injector pollea esse
// (nome inocuo pra VAC nao enumerar \BaseNamedObjects\Local\Amphs_* como
// mapping depois do manual map até ver status = OK ou FAIL. Sem isso o
// injector reportava SUCCESS assim que o entry point retornava — mas o
// entry só cria a thread de init, então a DLL podia estar meio inicializada
// (skin changer não subiu, hooks não instalados) e o usuário via "Injected"
// mesmo assim. Agora "Injected" só aparece quando a init_thread termina OK.

#include <cstdint>
#include <cstring>

namespace init_handshake {

	// Layout FIXO — injector.cpp tem a mesma struct copiada. Não mudar sem
	// bater a versão e sincronizar os dois lados.
	struct state
	{
		std::uint32_t magic;          // 0x53495856 ('VXIS') — sanity check
		std::uint32_t version;        // 1
		std::uint32_t status;         // 0=initializing, 1=ready, 2=failed
		std::uint32_t stage_index;    // monotônico — cresce a cada diag::step
		char          stage_name[ 80 ];
		char          fail_message[ 192 ];
	};

	static constexpr std::uint32_t k_magic     = 0x53495856; // 'VXIS'
	static constexpr std::uint32_t k_version   = 1;
	static constexpr std::uint32_t k_status_running = 0;
	static constexpr std::uint32_t k_status_ok      = 1;
	static constexpr std::uint32_t k_status_fail    = 2;

	inline state* g_shared{};
	inline HANDLE g_mapping{};

	inline void initialize( )
	{
		if ( g_shared )
		{
			return;
		}

		wchar_t name[ 64 ]{};
		_snwprintf_s(
			name,
			_TRUNCATE,
			L"Local\\WinSockMon_%lu",
			GetCurrentProcessId( ) );

		g_mapping = CreateFileMappingW(
			INVALID_HANDLE_VALUE,
			nullptr,
			PAGE_READWRITE,
			0,
			sizeof( state ),
			name );

		if ( !g_mapping )
		{
			return;
		}

		g_shared = static_cast<state*>( MapViewOfFile(
			g_mapping,
			FILE_MAP_ALL_ACCESS,
			0, 0,
			sizeof( state ) ) );

		if ( !g_shared )
		{
			CloseHandle( g_mapping );
			g_mapping = nullptr;
			return;
		}

		std::memset( g_shared, 0, sizeof( state ) );
		g_shared->magic   = k_magic;
		g_shared->version = k_version;
		g_shared->status  = k_status_running;
	}

	inline void set_stage( const char* stage_name )
	{
		if ( !g_shared || !stage_name )
		{
			return;
		}

		// Ordem importa: escrever nome PRIMEIRO, incrementar índice DEPOIS.
		// O injector lê índice primeiro e depois o nome — se ele pegar um
		// índice novo ele vê o nome novo, nunca um nome antigo com índice novo.
		std::memset( g_shared->stage_name, 0, sizeof( g_shared->stage_name ) );
		strncpy_s(
			g_shared->stage_name,
			sizeof( g_shared->stage_name ),
			stage_name,
			_TRUNCATE );

		g_shared->stage_index++;
	}

	inline void set_fail( const char* message )
	{
		if ( !g_shared )
		{
			return;
		}

		if ( message )
		{
			std::memset( g_shared->fail_message, 0, sizeof( g_shared->fail_message ) );
			strncpy_s(
				g_shared->fail_message,
				sizeof( g_shared->fail_message ),
				message,
				_TRUNCATE );
		}

		InterlockedExchange(reinterpret_cast<volatile LONG*>(&g_shared->status), k_status_fail);
	}

	inline void set_ok( )
	{
		if ( !g_shared )
		{
			return;
		}

		InterlockedExchange(reinterpret_cast<volatile LONG*>(&g_shared->status), k_status_ok);
	}


} // namespace init_handshake
