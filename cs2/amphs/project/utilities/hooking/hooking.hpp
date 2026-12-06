#pragma once

namespace hooking {

	// Verifica se o TARGET ORIGINAL de um trampolim ainda tem bytes executaveis.
	// Trampolim termina em `JMP target+N`; se o modulo/vtable dessa target sumiu
	// (DLL unload, heap vtable reciclada) o JMP pula pra pagina zerada → crash
	// silencioso "F94D" pego em 2026-09-11 (ver
	// memory/crash-dangling-minhook-trampoline.md). Retorna true se e' seguro
	// chamar o hook.call<T>(), false pra pular a chamada.
	//
	// SEH-protegido (custo zero no caminho feliz em x64 table-based unwind);
	// implementado em jmp.cpp pra que o __try nao contamine o template.
	[[nodiscard]] bool probe_target_alive( const void* target_next ) noexcept;

	class jmp
	{
	public:
		bool create( void* target, void* hook_function );
		bool enable( );
		bool disable( );
		void reset( );

		template <typename T, typename... args_t>
		T call( args_t... args ) const
		{
			if ( !this->m_trampoline || !probe_target_alive( this->m_target_next ) ) [[unlikely]]
			{
				if constexpr (std::is_same_v<T, void>)
					return;
				else
					return T {};
			}

			return reinterpret_cast< T( * )( args_t... ) >( this->m_trampoline )( args... );
		}

		template <typename T>
		T original( ) const
		{
			return reinterpret_cast< T >( this->m_trampoline );
		}

		explicit operator bool( ) const { return this->is_valid( ); }
		bool is_valid( ) const { return this->m_target && this->m_trampoline; }
		bool is_enabled( ) const { return this->m_enabled; }
		void* get_target( ) const { return this->m_target; }
		void* get_trampoline( ) const { return this->m_trampoline; }
		const std::uint8_t* get_original_bytes( ) const { return this->m_original_bytes; }
		std::size_t get_original_length( ) const { return this->m_original_length; }

	private:
		void* m_target{};
		void* m_hook{};
		void* m_trampoline{};
		void* m_target_next{};   // endereco pra onde o JMP no final do trampolim salta (target + prologue_bytes)
		std::uint8_t m_original_bytes[ 32 ]{};
		std::uint8_t m_hook_bytes[ 16 ]{};
		std::size_t m_original_length{};
		std::size_t m_patch_size{};
		bool m_enabled{};
	};

	// ─── midhook ─────────────────────────────────────────────────────────────
	// Hook em um endereco NO MEIO de uma funcao, preservando todos os registradores.
	// Existe porque `jmp` (que troca a ENTRADA da funcao) quebra as funcoes de
	// composite material do CS2: hookar sub_1807C3150 (append) ou sub_1807C5DD0
	// (RegenWeaponSkins2) fez TODAS as skins pararem de renderizar (validado
	// in-game 2026-08-05). O amphs usa safetyhook::create_mid nesses sites pelo
	// mesmo motivo — ancorar no meio nao mexe no prologo.
	//
	// Layout do contexto = ordem em que o stub empilha (rsp e o valor ORIGINAL,
	// de antes do hook, que e o que da acesso as variaveis locais da funcao).
	struct mid_context
	{
		std::uint64_t rflags;
		std::uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
		std::uint64_t rdi, rsi, rbp, rbx, rdx, rcx, rax;
		std::uint64_t rsp;
	};

	class mid
	{
	public:
		using handler_t = void( __fastcall* )( mid_context& );

		bool create( void* target, handler_t handler );
		bool enable( );
		void reset( );

		[[nodiscard]] bool is_valid( ) const { return this->m_target && this->m_stub; }
		[[nodiscard]] bool is_enabled( ) const { return this->m_enabled; }

	private:
		void* m_target{};
		void* m_stub{};
		void* m_trampoline{};
		std::uint8_t m_original_bytes[ 32 ]{};
		std::uint8_t m_hook_bytes[ 16 ]{};
		std::size_t m_original_length{};
		std::size_t m_patch_size{};
		bool m_enabled{};
	};

	namespace allocator {

		void* allocate( std::size_t size, void* near_ );
		void free( void* address );

	} // namespace allocator

	namespace manager {

		struct entry
		{
			jmp* hook;
			void* detour;
			const char* name;
			std::uintptr_t address;
		};

		bool create( const std::initializer_list<entry>& entries );

	} // namespace manager

} // namespace hooking
