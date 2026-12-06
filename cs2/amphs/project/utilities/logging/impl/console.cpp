#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include "../logging.hpp"

namespace logging::console {

	bool initialize () {
		// note: this used to resolve tier0's LoggingSystem_Log by hardcoded
		// ordinal, which is stale on current cs2 builds and crashed the game
		// whenever anything was printed. Game-console output now goes through
		// tier0!Msg resolved by export NAME (stable across updates); the
		// structured diagnostics file still gets everything.
		return true;
	}

	void print_raw (const char* text) {
		if ( !text ) {
			return;
		}

		const bool was_emitting = emitting;
		emitting = true;
		diag::write( diag::level::info, text );

		// tier0!Msg prints into the in-game console. Resolved lazily via plain
		// zero-init statics (no dynamic initializer — the build runs with
		// /Zc:threadSafeInit-, magic statics are unsafe off the render thread).
		// GetProcAddress direto para nao reentrar no logging de memory::*.
		using msg_fn = void( __cdecl* )( const char*, ... );
		static msg_fn s_msg = nullptr;
		static bool s_msg_tried = false;

		if ( !s_msg_tried ) {
			const auto tier0 = manual_resolver::get_module( "tier0.dll" );
			if ( tier0 ) {
				s_msg = reinterpret_cast<msg_fn>( manual_resolver::get_proc( tier0, "Msg" ) );
				s_msg_tried = true;
			}
		}

		if ( s_msg ) {
			s_msg( "%s\n", text );
		}

		emitting = was_emitting;
	}

} // namespace logging::console
