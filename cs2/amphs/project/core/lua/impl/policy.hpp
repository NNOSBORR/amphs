#pragma once

// Regras de seguranca da API Lua, puras (sem jogo, sem xdraw, sem Lua): testaveis
// no harness offline tests/lua_security. Toda decisao "o script pode fazer X?"
// que envolva texto vindo do script passa por aqui.
//
// Modelo de ameaca: script publico (revisado por staff, mas pode escapar) ou
// script recebido por share code (NAO revisado) rodando no PC de um usuario.
// Ele nao pode: tirar o usuario do jogo/servidor, gravar/ler arquivo fora da
// propria pasta, mexer em bind/alias/exec/cfg (persistencia), vazar dado do
// usuario pra fora (nao existe rede na API), travar o jogo, nem escalar pra
// codigo nativo.

#include <cstdint>
#include <string>
#include <string_view>

namespace lua::policy {

	// engine.exec(cmd): true = pode mandar pro console. `why` explica a recusa.
	[[nodiscard]] bool check_console_command( std::string_view cmd, std::string& why );

	// cvar.get / cvar.set
	[[nodiscard]] bool check_cvar_read( std::string_view name, std::string& why );
	[[nodiscard]] bool check_cvar_write( std::string_view name, std::string_view value, std::string& why );

	// Nome de arquivo pedido pelo script (imagem, fonte...). So nome simples,
	// sem pasta, sem "..", sem ADS (':'), sem nome reservado do Windows, com
	// uma das extensoes de `allowed_exts` (ex.: ".png;.jpg"). Comparacao sem caixa.
	[[nodiscard]] bool check_asset_name( std::string_view name, std::string_view allowed_exts, std::string& why );

	// db.*: chave curta e imprimivel; teto por valor e total por script.
	inline constexpr std::size_t k_db_max_key = 64;
	inline constexpr std::size_t k_db_max_total_bytes = 1024 * 1024;   // arquivo json do script
	[[nodiscard]] bool check_db_key( std::string_view key, std::string& why );

	// Token bucket simples (por script, por recurso). `now` em segundos.
	struct rate_limiter
	{
		double capacity{ 8.0 };
		double refill_per_sec{ 4.0 };
		double tokens{ 8.0 };
		double last{ -1.0 };

		[[nodiscard]] bool take( double now, double cost = 1.0 );
	};

} // namespace lua::policy
