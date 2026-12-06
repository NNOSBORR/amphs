#pragma once

#include <utilities/tls.hpp>
#include <utilities/init_handshake.hpp>
#include <utilities/security/thread_hide.hpp>

// Lightweight diagnostics used before the rest of the project is initialized.
// The logger deliberately uses Win32 file I/O so it remains usable from SEH
// handlers and does not depend on the state of iostreams.
namespace diag {

	enum class level
	{
		debug,
		info,
		warning,
		error,
		fatal
	};

	inline wchar_t g_log_path[ MAX_PATH ]{};
	inline wchar_t g_previous_log_path[ MAX_PATH ]{};
	inline wchar_t g_dump_path[ MAX_PATH ]{};
	inline wchar_t g_previous_dump_path[ MAX_PATH ]{};
	inline HANDLE g_log_file{};
	inline HMODULE g_module{};
	inline std::uintptr_t g_module_end{};
	// tls_var em vez de thread_local: TLS estatico nao funciona em DLL
	// manual-mapped (ver utilities/tls.hpp). Estas sao lidas ja no
	// DLL_PROCESS_ATTACH, entao seriam o primeiro crash.
	inline utilities::tls_var< std::uint32_t > g_exception_scope_depth{};
	inline utilities::tls_var< std::uint32_t > g_probe_scope_depth{};
	inline utilities::tls_var< const char* > g_exception_phase{};

	// g_exception_phase nasce nulo (zero-init) em vez do antigo "none".
	inline const char* exception_phase( )
	{
		const auto* phase = g_exception_phase.get( );
		return phase ? phase : "none";
	}

#if defined( DEV ) || defined( AMPHS_ENABLE_MINIDUMP )
	// DbgHelp declares this structure under 4-byte packing, including on x64.
#pragma pack( push, 4 )
	struct minidump_exception_information
	{
		DWORD thread_id;
		EXCEPTION_POINTERS* exception_pointers;
		BOOL client_pointers;
	};
#pragma pack( pop )
	static_assert( sizeof( minidump_exception_information ) == 16 );

	using minidump_write_fn = BOOL( WINAPI* )(
		HANDLE,
		DWORD,
		HANDLE,
		unsigned long,
		minidump_exception_information*,
		void*,
		void* );

	inline minidump_write_fn g_minidump_write{};
	inline volatile LONG g_crash_claimed{};
	inline utilities::tls_var< bool > g_writing_minidump{};

	struct crash_report_request
	{
		EXCEPTION_RECORD record{};
		CONTEXT context{};
		EXCEPTION_POINTERS pointers{};
		char stage[ 128 ]{};
		DWORD fault_thread_id{};
	};

	inline crash_report_request g_crash_request{};

	// MINIDUMP_TYPE flags from dbghelp.h. Keeping the ABI-compatible values
	// local avoids adding a static dbghelp dependency to the injected DLL.
	inline constexpr unsigned long minidump_with_unloaded_modules = 0x20;
	inline constexpr unsigned long minidump_with_indirectly_referenced_memory = 0x40;
	inline constexpr unsigned long minidump_with_thread_info = 0x1000;

	// Callback de memoria do MiniDumpWriteDump com o layout de
	// minidumpapiset.h (pshpack4), so os campos usados. Valores do enum
	// MINIDUMP_CALLBACK_TYPE conferidos no SDK 10.0.26100.
	inline constexpr ULONG minidump_include_module_callback = 4;
	inline constexpr ULONG minidump_memory_callback = 5;
	inline constexpr ULONG minidump_read_failure_callback = 14;

#pragma pack( push, 4 )
	struct minidump_callback_input
	{
		ULONG process_id;
		HANDLE process_handle;
		ULONG callback_type;
	};

	union minidump_callback_output
	{
		struct
		{
			ULONG64 base;
			ULONG size;
		} memory;
		HRESULT status;
	};
#pragma pack( pop )
	static_assert( offsetof( minidump_callback_input, callback_type ) == 12 );

	using minidump_callback_fn = BOOL( CALLBACK* )(
		void*,
		minidump_callback_input*,
		minidump_callback_output* );

	struct minidump_callback_information
	{
		minidump_callback_fn routine;
		void* param;
	};

	// Heap que o forense de falta do jogo (entry.cpp) quer no dump: os objetos
	// apontados pelos registradores. Sem isso nao da pra ver a entidade podre
	// (o minidump do Steam nao traz heap nenhum).
	struct memory_range
	{
		std::uintptr_t base;
		ULONG size;
	};

	inline constexpr LONG k_max_extra_ranges = 48;
	inline memory_range g_extra_ranges[ k_max_extra_ranges ]{};
	inline volatile LONG g_extra_range_count{};
	inline LONG g_extra_range_cursor{};

	inline void add_extra_range( std::uintptr_t base, std::size_t size )
	{
		if ( !base || !size )
		{
			return;
		}

		const LONG slot = InterlockedIncrement( &g_extra_range_count ) - 1;
		if ( slot >= k_max_extra_ranges )
		{
			InterlockedDecrement( &g_extra_range_count );
			return;
		}

		g_extra_ranges[ slot ] = { base, static_cast<ULONG>( size ) };
	}

	// Mesmo contrato do callback de exemplo da Microsoft: modulos e threads
	// entram (TRUE), o resto fica no padrao (FALSE) — RemoveMemoryCallback
	// com TRUE viraria loop infinito.
	inline BOOL CALLBACK minidump_extra_memory(
		void*,
		minidump_callback_input* input,
		minidump_callback_output* output )
	{
		if ( !input || !output )
		{
			return FALSE;
		}

		if ( input->callback_type <= minidump_include_module_callback )
		{
			return TRUE;
		}

		if ( input->callback_type == minidump_read_failure_callback )
		{
			// faixa que sumiu entre a coleta e o dump: ignora e segue
			output->status = S_OK;
			return TRUE;
		}

		if ( input->callback_type != minidump_memory_callback )
		{
			return FALSE;
		}

		const LONG count = std::min<LONG>( static_cast<LONG>( g_extra_range_count ), k_max_extra_ranges );
		if ( g_extra_range_cursor >= count )
		{
			return FALSE;
		}

		const auto& range = g_extra_ranges[ g_extra_range_cursor++ ];
		output->memory.base = range.base;
		output->memory.size = range.size;
		return TRUE;
	}
#endif

	inline constexpr DWORD diagnostic_snapshot_code = 0xE0560001;

	inline const char* level_name( level value )
	{
		switch ( value )
		{
		case level::debug:
			return "DEBUG";
		case level::info:
			return "INFO ";
		case level::warning:
			return "WARN ";
		case level::error:
			return "ERROR";
		case level::fatal:
			return "FATAL";
		}

		return "?????";
	}

	inline void append_path( wchar_t* path, std::size_t capacity, const wchar_t* file_name )
	{
		std::size_t length{};
		while ( length < capacity && path[ length ] )
		{
			++length;
		}

		for ( std::size_t i{}; length + i + 1 < capacity; ++i )
		{
			path[ length + i ] = file_name[ i ];
			if ( !file_name[ i ] )
			{
				return;
			}
		}

		path[ capacity - 1 ] = L'\0';
	}

	inline void make_artifact_path(
		wchar_t* destination,
		std::size_t capacity,
		const wchar_t* directory,
		const wchar_t* file_name )
	{
		std::size_t i{};
		for ( ; i + 1 < capacity && directory[ i ]; ++i )
		{
			destination[ i ] = directory[ i ];
		}
		destination[ i ] = L'\0';
		append_path( destination, capacity, file_name );
	}

	inline void write( level severity, const char* message )
	{
		if ( !message )
		{
			return;
		}

		std::size_t message_length{};
		while ( message[ message_length ] )
		{
			++message_length;
		}
		while ( message_length &&
			( message[ message_length - 1 ] == '\r' ||
				message[ message_length - 1 ] == '\n' ) )
		{
			--message_length;
		}

		SYSTEMTIME time{};
		GetLocalTime( &time );

		char line[ 4096 ]{};
		const int length = _snprintf_s(
			line,
			sizeof( line ),
			_TRUNCATE,
			"[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] [P%lu:T%lu] %.*s\r\n",
			time.wYear,
			time.wMonth,
			time.wDay,
			time.wHour,
			time.wMinute,
			time.wSecond,
			time.wMilliseconds,
			level_name( severity ),
			GetCurrentProcessId( ),
			GetCurrentThreadId( ),
			static_cast<int>( message_length ),
			message );

		DWORD bytes{};
		while ( bytes + 1 < sizeof( line ) && line[ bytes ] )
		{
			++bytes;
		}

		if ( g_log_file )
		{
			DWORD written{};
			WriteFile( g_log_file, line, bytes, &written, nullptr );
			if ( severity == level::error || severity == level::fatal )
			{
				FlushFileBuffers( g_log_file );
			}
		}

		OutputDebugStringA( line );
	}

	template <typename... args_t>
	inline void writef( level severity, const char* format, args_t... args )
	{
		char message[ 2048 ]{};
		_snprintf_s(
			message,
			sizeof( message ),
			_TRUNCATE,
			format,
			args... );
		write( severity, message );
	}

	inline void set_module( HMODULE module_handle )
	{
		g_module = module_handle;

		// Calculado antes de qualquer early-return: is_module_address( ) depende
		// disso para atribuir as faltas ao nosso modulo, e num DLL
		// manual-mapped a resolucao de caminho abaixo falha.
		const auto* dos_header =
			reinterpret_cast<const IMAGE_DOS_HEADER*>( module_handle );
		if ( dos_header->e_magic == IMAGE_DOS_SIGNATURE )
		{
			const auto* nt_headers =
				reinterpret_cast<const IMAGE_NT_HEADERS*>(
					reinterpret_cast<std::uintptr_t>( module_handle ) +
					dos_header->e_lfanew );
			if ( nt_headers->Signature == IMAGE_NT_SIGNATURE )
			{
				g_module_end =
					reinterpret_cast<std::uintptr_t>( module_handle ) +
					nt_headers->OptionalHeader.SizeOfImage;
			}
		}

		wchar_t directory[ MAX_PATH ]{};
		const DWORD path_length = static_cast<DWORD>(
			manual_resolver::module_file_name( module_handle, directory, MAX_PATH ) );
		if ( path_length && path_length < MAX_PATH )
		{
			for ( DWORD i = path_length; i > 0; --i )
			{
				if ( directory[ i - 1 ] == L'\\' || directory[ i - 1 ] == L'/' )
				{
					directory[ i ] = L'\0';
					break;
				}
			}
		}
		else
		{
			// DLL manual-mapped: o modulo nao esta no PEB, entao
			// GetModuleFileNameW falha e nao existiria log nenhum — que e
			// justamente o caso em que mais se precisa dele. Cai pro %TEMP%.
			const DWORD temp_length = GetTempPathW( MAX_PATH, directory );
			if ( !temp_length || temp_length >= MAX_PATH )
			{
				return;
			}
		}

		make_artifact_path(
			g_log_path,
			MAX_PATH,
			directory,
			L"amphs_init.log" );
		make_artifact_path(
			g_previous_log_path,
			MAX_PATH,
			directory,
			L"amphs_init.previous.log" );

		MoveFileExW(
			g_log_path,
			g_previous_log_path,
			MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH );

		g_log_file = CreateFileW(
			g_log_path,
			FILE_APPEND_DATA,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr,
			CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL,
			nullptr );
		if ( g_log_file == INVALID_HANDLE_VALUE )
		{
			g_log_file = nullptr;
		}

#if defined( DEV ) || defined( AMPHS_ENABLE_MINIDUMP )
		make_artifact_path(
			g_dump_path,
			MAX_PATH,
			directory,
			L"amphs_crash.dmp" );
		make_artifact_path(
			g_previous_dump_path,
			MAX_PATH,
			directory,
			L"amphs_crash.previous.dmp" );
		MoveFileExW(
			g_dump_path,
			g_previous_dump_path,
			MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH );
#endif

		writef(
			level::info,
			"diagnostics initialized; module=0x%p size=0x%llX",
			module_handle,
			g_module_end
				? static_cast<unsigned long long>(
					g_module_end -
					reinterpret_cast<std::uintptr_t>( module_handle ) )
				: 0ull );
	}

	inline void initialize_crash_dumps( )
	{
#if defined( DEV ) || defined( AMPHS_ENABLE_MINIDUMP )
		// Resolve outside the loader lock; LoadLibrary is unsafe from DLL attach.
		if ( const auto dbghelp = LoadLibraryW( L"dbghelp.dll" ) )
		{
			g_minidump_write = reinterpret_cast<minidump_write_fn>(
				GetProcAddress( dbghelp, "MiniDumpWriteDump" ) );
		}

		writef(
			g_minidump_write ? level::info : level::warning,
			"crash dumps %s; path=%ls",
			g_minidump_write ? "enabled" : "unavailable",
			g_dump_path );
#endif
	}

	inline bool is_module_address( const void* address )
	{
		const auto value = reinterpret_cast<std::uintptr_t>( address );
		return g_module && value >= reinterpret_cast<std::uintptr_t>( g_module ) &&
			value < g_module_end;
	}

	class exception_scope
	{
	public:
		explicit exception_scope( const char* phase = "feature pipeline" )
			: m_previous_phase( g_exception_phase.get( ) )
		{
			++g_exception_scope_depth.get( );
			g_exception_phase.get( ) = phase;
		}

		~exception_scope( )
		{
			g_exception_phase.get( ) = m_previous_phase;
			--g_exception_scope_depth.get( );
		}

		exception_scope( const exception_scope& ) = delete;
		exception_scope& operator=( const exception_scope& ) = delete;

	private:
		const char* m_previous_phase;
	};

	// Suppresses expected first-chance exceptions from an explicit SEH probe.
	// Construct this in a caller of the function containing __try; MSVC does not
	// permit unwindable C++ locals in the same function as SEH.
	class probe_scope
	{
	public:
		probe_scope( )
		{
			++g_probe_scope_depth.get( );
		}

		~probe_scope( )
		{
			--g_probe_scope_depth.get( );
		}

		probe_scope( const probe_scope& ) = delete;
		probe_scope& operator=( const probe_scope& ) = delete;
	};

	inline bool probe_active( )
	{
		return g_probe_scope_depth.get( ) != 0;
	}

	inline void set_exception_phase( const char* phase )
	{
		g_exception_phase.get( ) = phase;
	}

	// Fora do #if: o forense de falta do jogo (entry.cpp) roda em toda build.
	// Os EXCEPTION_* vem do phnt como NTSTATUS (LONG negativo): case sem cast
	// so compilava no DEV, que liga -Wno-c++11-narrowing no CMake.
	inline const char* exception_name( DWORD code )
	{
		switch ( code )
		{
		case static_cast<DWORD>( EXCEPTION_ACCESS_VIOLATION ):
			return "ACCESS_VIOLATION";
		case static_cast<DWORD>( EXCEPTION_IN_PAGE_ERROR ):
			return "IN_PAGE_ERROR";
		case static_cast<DWORD>( EXCEPTION_ILLEGAL_INSTRUCTION ):
			return "ILLEGAL_INSTRUCTION";
		case static_cast<DWORD>( EXCEPTION_STACK_OVERFLOW ):
			return "STACK_OVERFLOW";
		case static_cast<DWORD>( EXCEPTION_INT_DIVIDE_BY_ZERO ):
			return "INT_DIVIDE_BY_ZERO";
		case static_cast<DWORD>( EXCEPTION_PRIV_INSTRUCTION ):
			return "PRIV_INSTRUCTION";
		case 0xC0000409:
			return "STACK_BUFFER_OVERRUN";
		case diagnostic_snapshot_code:
			return "DIAGNOSTIC_SNAPSHOT";
		default:
			return "UNKNOWN";
		}
	}

	inline bool is_serious_exception( DWORD code )
	{
		switch ( code )
		{
		case static_cast<DWORD>( EXCEPTION_ACCESS_VIOLATION ):
		case static_cast<DWORD>( EXCEPTION_IN_PAGE_ERROR ):
		case static_cast<DWORD>( EXCEPTION_ILLEGAL_INSTRUCTION ):
		case static_cast<DWORD>( EXCEPTION_STACK_OVERFLOW ):
		case static_cast<DWORD>( EXCEPTION_INT_DIVIDE_BY_ZERO ):
		case static_cast<DWORD>( EXCEPTION_PRIV_INSTRUCTION ):
		case 0xC0000409:
			return true;
		default:
			return false;
		}
	}

	inline void format_module_address(
		char* destination,
		std::size_t capacity,
		const void* address )
	{
		HMODULE owner = address ? manual_resolver::find_module_containing( address ) : nullptr;
		if ( owner )
		{
			char path[ MAX_PATH ]{};
			manual_resolver::module_file_name_ascii( owner, path, MAX_PATH );
			const char* name = path;
			for ( const char* current = path; *current; ++current )
			{
				if ( *current == '\\' || *current == '/' )
				{
					name = current + 1;
				}
			}

			_snprintf_s(
				destination,
				capacity,
				_TRUNCATE,
				"%s+0x%llX",
				name,
				static_cast<unsigned long long>(
					reinterpret_cast<std::uintptr_t>( address ) -
					reinterpret_cast<std::uintptr_t>( owner ) ) );
			return;
		}

		_snprintf_s(
			destination,
			capacity,
			_TRUNCATE,
			"0x%p",
			address );
	}

#if defined( DEV ) || defined( AMPHS_ENABLE_MINIDUMP )
	inline bool write_minidump(
		EXCEPTION_POINTERS* info,
		DWORD fault_thread_id )
	{
		if ( !g_minidump_write || !g_dump_path[ 0 ] )
		{
			write( level::error, "minidump unavailable: dbghelp export not resolved" );
			return false;
		}

		const HANDLE file = CreateFileW(
			g_dump_path,
			GENERIC_WRITE,
			FILE_SHARE_READ,
			nullptr,
			CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
			nullptr );
		if ( file == INVALID_HANDLE_VALUE )
		{
			writef(
				level::error,
				"failed to create minidump; win32_error=%lu",
				GetLastError( ) );
			return false;
		}

		minidump_exception_information exception{};
		exception.thread_id = fault_thread_id;
		exception.exception_pointers = info;
		exception.client_pointers = FALSE;

		constexpr unsigned long rich_dump_type =
			minidump_with_indirectly_referenced_memory |
			minidump_with_thread_info |
			minidump_with_unloaded_modules;
		constexpr unsigned long safe_dump_type =
			minidump_with_thread_info |
			minidump_with_unloaded_modules;

		minidump_callback_information extra_memory{ minidump_extra_memory, nullptr };
		const LONG extra_ranges = std::min<LONG>( static_cast<LONG>( g_extra_range_count ), k_max_extra_ranges );

		auto write_attempt = [&]( unsigned long dump_type, bool with_extra, DWORD& error )
		{
			BOOL result{};
			g_extra_range_cursor = 0;
			g_writing_minidump.get( ) = true;
			__try
			{
				result = g_minidump_write(
					GetCurrentProcess( ),
					GetCurrentProcessId( ),
					file,
					dump_type,
					&exception,
					nullptr,
					with_extra ? &extra_memory : nullptr );
				if ( !result )
				{
					error = GetLastError( );
				}
			}
			__except ( EXCEPTION_EXECUTE_HANDLER )
			{
				error = GetExceptionCode( );
			}
			g_writing_minidump.get( ) = false;
			return result != FALSE;
		};

		DWORD error{};
		bool result = write_attempt( rich_dump_type, extra_ranges > 0, error );
		if ( result && extra_ranges > 0 )
		{
			writef( level::fatal, "minidump inclui %ld faixas de heap do forense", extra_ranges );
		}

		if ( !result && extra_ranges > 0 )
		{
			writef(
				level::warning,
				"rich minidump com heap extra failed; error=0x%08lX, retrying sem as faixas",
				error );

			LARGE_INTEGER beginning{};
			SetFilePointerEx( file, beginning, nullptr, FILE_BEGIN );
			SetEndOfFile( file );
			error = 0;
			result = write_attempt( rich_dump_type, false, error );
		}

		if ( !result )
		{
			writef(
				level::warning,
				"rich minidump failed; error=0x%08lX, retrying safe minidump",
				error );

			LARGE_INTEGER beginning{};
			SetFilePointerEx( file, beginning, nullptr, FILE_BEGIN );
			SetEndOfFile( file );
			error = 0;
			result = write_attempt( safe_dump_type, false, error );
		}

		if ( !result )
		{
			writef(
				level::warning,
				"safe minidump failed; error=0x%08lX, retrying minimal minidump",
				error );

			LARGE_INTEGER beginning{};
			SetFilePointerEx( file, beginning, nullptr, FILE_BEGIN );
			SetEndOfFile( file );
			error = 0;
			result = write_attempt( 0, false, error );
		}

		FlushFileBuffers( file );
		CloseHandle( file );

		if ( !result )
		{
			writef(
				level::error,
				"MiniDumpWriteDump failed; error=0x%08lX",
				error );
			DeleteFileW( g_dump_path );
			return false;
		}

		char path[ MAX_PATH ]{};
		WideCharToMultiByte(
			CP_UTF8,
			0,
			g_dump_path,
			-1,
			path,
			MAX_PATH,
			nullptr,
			nullptr );
		writef( level::fatal, "minidump written: %s", path );
		return true;
	}

	inline void record_crash_impl(
		EXCEPTION_POINTERS* info,
		const char* stage,
		DWORD fault_thread_id )
	{
		const auto* record = info->ExceptionRecord;
		char location[ MAX_PATH + 32 ]{};
		format_module_address(
			location,
			sizeof( location ),
			record->ExceptionAddress );

		if ( ( record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
				record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR ) &&
			record->NumberParameters > 1 )
		{
			const auto operation = record->ExceptionInformation[ 0 ];
			const char* operation_name =
				operation == 1 ? "write" : operation == 8 ? "execute" : "read";
			writef(
				level::fatal,
				"crash captured; stage=\"%s\" exception=%s (0x%08lX) "
				"fault_thread=%lu location=%s access=%s:0x%p",
				stage ? stage : "unknown",
				exception_name( record->ExceptionCode ),
				record->ExceptionCode,
				fault_thread_id,
				location,
				operation_name,
				reinterpret_cast<void*>( record->ExceptionInformation[ 1 ] ) );
		}
		else
		{
			writef(
				level::fatal,
				"crash captured; stage=\"%s\" exception=%s (0x%08lX) "
				"fault_thread=%lu location=%s",
				stage ? stage : "unknown",
				exception_name( record->ExceptionCode ),
				record->ExceptionCode,
				fault_thread_id,
				location );
		}

#if defined( _M_X64 )
		if ( info->ContextRecord )
		{
			const auto* context = info->ContextRecord;
			writef(
				level::fatal,
				"registers; rip=0x%p rsp=0x%p rbp=0x%p "
				"rax=0x%p rbx=0x%p rcx=0x%p rdx=0x%p "
				"rsi=0x%p rdi=0x%p",
				reinterpret_cast<void*>( context->Rip ),
				reinterpret_cast<void*>( context->Rsp ),
				reinterpret_cast<void*>( context->Rbp ),
				reinterpret_cast<void*>( context->Rax ),
				reinterpret_cast<void*>( context->Rbx ),
				reinterpret_cast<void*>( context->Rcx ),
				reinterpret_cast<void*>( context->Rdx ),
				reinterpret_cast<void*>( context->Rsi ),
				reinterpret_cast<void*>( context->Rdi ) );
		}
#endif

		write_minidump( info, fault_thread_id );
	}

	inline DWORD WINAPI crash_report_thread( void* )
	{
		// lpStartAddress fica dentro do DLL manual-mapped (crash_report_thread
		// vive em diag.hpp); mesmo tratamento das outras threads do amphs pra
		// nao expor return address no stack walk do VAC.
		security::hide_current_thread_from_debugger( );

		record_crash_impl(
			&g_crash_request.pointers,
			g_crash_request.stage,
			g_crash_request.fault_thread_id );
		return 0;
	}

	inline void record_crash( EXCEPTION_POINTERS* info, const char* stage )
	{
		if ( !info || !info->ExceptionRecord ||
			InterlockedCompareExchange( &g_crash_claimed, 1, 0 ) != 0 )
		{
			return;
		}

		const DWORD fault_thread_id = GetCurrentThreadId( );
		g_crash_request.record = *info->ExceptionRecord;
		g_crash_request.record.ExceptionRecord = nullptr;
		if ( info->ContextRecord )
		{
			g_crash_request.context = *info->ContextRecord;
		}
		g_crash_request.pointers = {
			&g_crash_request.record,
			info->ContextRecord ? &g_crash_request.context : nullptr
		};
		_snprintf_s(
			g_crash_request.stage,
			sizeof( g_crash_request.stage ),
			_TRUNCATE,
			"%s",
			stage ? stage : "unknown" );
		g_crash_request.fault_thread_id = fault_thread_id;

		// DbgHelp is not safe to invoke from a faulting thread. Use a clean
		// stack for every crash, not only stack-overflow exceptions.
		if ( const auto thread = CreateThread(
				nullptr,
				0,
				crash_report_thread,
				nullptr,
				0,
				nullptr ) )
		{
			const auto wait_result = WaitForSingleObject( thread, 30000 );
			CloseHandle( thread );
			if ( wait_result == WAIT_OBJECT_0 )
			{
				return;
			}

			writef(
				level::error,
				"minidump worker did not complete; wait_result=0x%08lX",
				wait_result );
			return;
		}

		writef(
			level::error,
			"failed to create minidump worker; win32_error=%lu",
			GetLastError( ) );
		record_crash_impl(
			&g_crash_request.pointers,
			g_crash_request.stage,
			fault_thread_id );
	}

	inline void capture_snapshot( const char* stage )
	{
		CONTEXT context{};
		context.ContextFlags = CONTEXT_FULL;
		RtlCaptureContext( &context );

		EXCEPTION_RECORD record{};
		record.ExceptionCode = diagnostic_snapshot_code;
#if defined( _M_X64 )
		record.ExceptionAddress = reinterpret_cast<void*>( context.Rip );
#else
		record.ExceptionAddress = nullptr;
#endif

		EXCEPTION_POINTERS info{ &record, &context };
		record_crash( &info, stage );
	}
#else
	inline void record_crash( EXCEPTION_POINTERS*, const char* )
	{
	}

	inline void capture_snapshot( const char* )
	{
	}
#endif

	inline void step( const char* message )
	{
		write( level::debug, message );
		init_handshake::set_stage( message );
	}

	inline void shutdown( )
	{
		if ( !g_log_file )
		{
			return;
		}

		write( level::info, "diagnostics shutting down" );
		FlushFileBuffers( g_log_file );
		CloseHandle( g_log_file );
		g_log_file = nullptr;
	}

} // namespace diag
