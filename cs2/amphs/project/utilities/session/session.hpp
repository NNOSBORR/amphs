#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <atomic>

// Session bridge: lê o mesmo SharedUserData que o Amphs/amphs injector grava
// (named shmem Local\D3D11ContextShare + fallback %TEMP%\dxgi_runtime_session.dat).
// Protocolo idêntico ao amphs — login em vixy.pro no loader, DLL só consome.

namespace session {

	struct user_info
	{
		std::string username{};
		std::string plan{};
		std::string plan_expiry{};
		std::string cargo{};
		std::string avatar_url{};
		std::string password{};   // repassado pelo loader p/ cloud API
		std::string hwid{};
		std::string api_token{};  // JWT v2
		bool is_admin{};
		bool is_staff{};
		bool logged_in{};
	};

	// Spawna retry async (20x500ms) — cobre race loader/DLL. Idempotente.
	void start( );

	// Re-check síncrono (1 tentativa).
	bool try_read( );

	[[nodiscard]] bool is_ready( );
	[[nodiscard]] user_info get( );

	// Avatar baixado em background; consumir no thread de render (D3D).
	[[nodiscard]] bool avatar_pending( );
	bool take_avatar_bytes( std::vector<std::uint8_t>& out );

	// Credenciais cloud (token/senha/hwid) — vazios se não logado.
	[[nodiscard]] std::string api_token( );
	[[nodiscard]] std::string password( );
	[[nodiscard]] std::string hwid( );

} // namespace session
