#pragma once
#include <cstddef>
#include <cstdint>

// Fallback do composite pro missing_paintkit (RE client 10-17, job do
// CCompositeMaterialManager sub_1814E6B50): o job pega o recurso .vcompmat do
// kit; se ele nao esta carregado (estado != 3) o jogo NAO espera — monta com
// "weapons/paints/legacy/missing_paintkit.vcompmat" e so solta
//   Warning("vCompMat failed to load: %s (falling back to %s)\n")
// A arma fica cinza com composite VIVO (live>0, building=0): nenhum contador
// denuncia. O neverwin escuta essa mensagem e remonta (<=3x, 600 ms).
// Aqui: ILoggingListener do tier0 (LoggingSystem_RegisterLoggingListener,
// vfunc 0 = Log(ctx, msg) conferido no dispatch do tier0), sem hook.
namespace features::changer::vcompmat_watch {

	struct event
	{
		std::uint32_t seq{};
		char path[ 192 ]{};  // vcompmat que falhou, como o jogo escreveu
		char stem[ 96 ]{};   // nome do arquivo sem pasta/extensao, minusculo (= nome do paint kit)
	};

	void install( );
	void shutdown( );
	[[nodiscard]] bool available( );
	// ultimo evento publicado (0 = nenhum)
	[[nodiscard]] std::uint32_t sequence( );
	// copia os eventos com seq > after (ordem crescente); devolve quantos.
	// Mais de 32 entre duas leituras = os antigos se perdem (ring).
	std::size_t read_since( std::uint32_t after, event* out, std::size_t max );
	// stem do evento bate com o paint kit (nome interno do items_game)?
	[[nodiscard]] bool matches_kit( const event& e, const char* kit_name );
}
