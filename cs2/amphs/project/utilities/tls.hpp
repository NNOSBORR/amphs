#pragma once

// TLS seguro para DLL manual-mapped.
//
// `thread_local` gera TLS ESTATICO no PE (Thread Storage Directory). Ele so
// funciona se o loader do Windows alocar os slots via LdrpHandleTlsData, o que
// exige o modulo registrado no PEB. Num DLL manual-mapped isso nunca acontece:
// `_tls_index` fica 0 e o primeiro acesso a uma variavel thread_local acaba
// lendo o slot do proprio EXE -> access violation. Rodar os TLS callbacks e
// chamar RtlAddFunctionTable (o que a maioria dos manual mappers faz) nao
// resolve — a alocacao do bloco estatico e uma etapa separada.
//
// tls_var usa TlsAlloc/TlsGetValue, que alocam em runtime e funcionam em
// qualquer DLL, mapeada pelo loader ou nao. O indice sai sob demanda e o
// objeto de cada thread nasce no primeiro acesso.
//
// A inicializacao e constante (nao ha construtor), entao nao depende da ordem
// de inicializacao dinamica nem de magic statics — importante porque diag:: e
// usado ja no DLL_PROCESS_ATTACH, antes de qualquer coisa estar pronta.

namespace utilities {

	inline constexpr DWORD tls_no_index = 0xFFFFFFFF;

	template < typename T >
	class tls_var
	{
	public:
		// const: o slot e um detalhe de implementacao, entao ler a variavel a
		// partir de um metodo const continua valendo (combat.hpp faz isso).
		T& get( ) const
		{
			const auto slot = this->slot( );
			if ( slot == tls_no_index )
			{
				return this->fallback( );
			}

			auto* value = static_cast< T* >( TlsGetValue( slot ) );
			if ( !value )
			{
				value = static_cast< T* >(
					HeapAlloc( GetProcessHeap( ), HEAP_ZERO_MEMORY, sizeof( T ) ) );
				if ( !value )
				{
					return this->fallback( );
				}

				new ( value ) T{};
				TlsSetValue( slot, value );
			}

			return *value;
		}

		operator T& ( ) const { return this->get( ); }
		T& operator=( const T& value ) const { return this->get( ) = value; }
		T* operator->( ) const { return &this->get( ); }

	private:
		// Caminho degenerado (TlsAlloc/HeapAlloc esgotados). Armazenamento
		// bruto zero-inicializado: sem construtor dinamico, sem magic static.
		T& fallback( ) const
		{
			return *reinterpret_cast< T* >( s_fallback_storage );
		}

		DWORD slot( ) const
		{
			auto current = this->m_index.load( std::memory_order_acquire );
			if ( current != tls_no_index )
			{
				return current;
			}

			const auto fresh = TlsAlloc( );
			if ( fresh == TLS_OUT_OF_INDEXES )
			{
				return tls_no_index;
			}

			auto expected = tls_no_index;
			if ( this->m_index.compare_exchange_strong(
					expected, fresh, std::memory_order_acq_rel ) )
			{
				return fresh;
			}

			// Outra thread ganhou a corrida.
			TlsFree( fresh );
			return expected;
		}

		mutable std::atomic< DWORD > m_index{ tls_no_index };

		alignas( T ) inline static std::byte s_fallback_storage[ sizeof( T ) ]{};
	};

} // namespace utilities
