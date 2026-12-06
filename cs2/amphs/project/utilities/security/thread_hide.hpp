#pragma once

#include <utilities/manual_resolver/manual_resolver.hpp>

// Hide the current thread from Toolhelp32 / NtQueryInformationThread probes
// used by VAC-style stack walkers to enumerate every live thread of the game
// process. Call at the top of every thread entry point whose lpStartAddress
// lives inside this manual-mapped DLL (init thread, audio thread, crash
// worker). ThreadHideFromDebugger makes the kernel skip the thread when the
// toolhelp snapshot iterator walks ETHREAD lists, so a scanner that
// GetThreadContext + StackWalk64 every TID it saw never gets a chance to
// unwind our stack.
//
// Resolved lazily via GetProcAddress("ntdll.dll") instead of linking against
// NtSetInformationThread so the DLL stays import-table-clean (phnt also marks
// the import as syscall-only in some SDKs).

namespace security {

	inline void hide_current_thread_from_debugger( )
	{
		using fn_t = NTSTATUS( NTAPI* )( HANDLE, int, PVOID, ULONG );
		static const auto fn = []( ) -> fn_t {
			const auto ntdll = manual_resolver::get_module( "ntdll.dll" );
			return ntdll
				? reinterpret_cast<fn_t>(
					manual_resolver::get_proc( ntdll, "NtSetInformationThread" ) )
				: nullptr;
		}( );

		if ( !fn )
		{
			return;
		}

		// 0x11 == ThreadHideFromDebugger (phnt enum THREADINFOCLASS)
		fn( GetCurrentThread( ), 0x11, nullptr, 0 );
	}

} // namespace security
