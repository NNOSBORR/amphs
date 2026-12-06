#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <protection/game_addresses.hpp>
#include "../hooking.hpp"

namespace hooking {

	// SEH-guarded probe: le 4 bytes do target original (o destino do JMP final
	// do trampolim). Se retornar zero ou disparar AV, o modulo/vtable que
	// hospeda essa funcao sumiu (DLL unload, heap reciclada) e o call<T>() vai
	// crashar em pagina zerada. Nesses casos o caller pula a chamada.
	//
	// Custo x64: table-based unwind = 0 no caminho feliz (so metadata em
	// .pdata/.xdata, nao emite prologo/epilogo extra). No caminho AV o custo
	// e' o do dispatch de SEH, que so paga em cenario de crash.
	bool probe_target_alive( const void* target_next ) noexcept
	{
		if ( !target_next )
		{
			return false;
		}

		__try
		{
			return *reinterpret_cast< const volatile std::uint32_t* >( target_next ) != 0;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return false;
		}
	}

	namespace detail {

		constexpr auto min_hook_size{ 14ull };

		static bool decode( ZydisDecodedInstruction* ix, std::uint8_t* ip )
		{
			ZydisDecoder decoder{};
			ZydisDecoderInit( &decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64 );
			return ZYAN_SUCCESS( ZydisDecoderDecodeInstruction( &decoder, nullptr, ip, 15, ix ) );
		}

		static void write_jmp_rel32( void* at, std::intptr_t offset )
		{
			auto* p = static_cast< std::uint8_t* >( at );
			p[ 0 ] = 0xe9;
			*reinterpret_cast< std::int32_t* >( p + 1 ) = static_cast< std::int32_t >( offset );
		}

		static void write_jmp_abs64( void* at, const void* dest )
		{
			auto* p = static_cast< std::uint8_t* >( at );
			p[ 0 ] = 0xff;
			p[ 1 ] = 0x25;
			p[ 2 ] = 0x00;
			p[ 3 ] = 0x00;
			p[ 4 ] = 0x00;
			p[ 5 ] = 0x00;
			*reinterpret_cast< std::uint64_t* >( p + 6 ) = reinterpret_cast< std::uint64_t >( dest );
		}

		static std::size_t write_jmp_auto( void* at, const void* src_next, const void* dest )
		{
			const auto rel = reinterpret_cast< std::intptr_t >( dest ) - reinterpret_cast< std::intptr_t >( src_next );

			if ( rel >= INT32_MIN && rel <= INT32_MAX )
			{
				write_jmp_rel32( at, rel );
				return 5;
			}

			write_jmp_abs64( at, dest );
			return 14;
		}

		static bool build_trampoline( void* target, void* trampoline, std::size_t* out_original_len, std::size_t* out_trampoline_len )
		{
			auto src = static_cast< std::uint8_t* >( target );
			auto dst = static_cast< std::uint8_t* >( trampoline );

			auto src_offset{ 0ull };
			auto dst_offset{ 0ull };
			auto total_copied{ 0ull };

			ZydisDecodedInstruction ix{};

			while ( total_copied < min_hook_size )
			{
				if ( !decode( &ix, src + src_offset ) )
				{
					return false;
				}

				const auto instr_len = ix.length;
				auto ip = src + src_offset;
				auto tr = dst + dst_offset;

				if ( ix.attributes & ZYDIS_ATTRIB_IS_RELATIVE )
				{
					if ( ix.raw.disp.size == 32 )
					{
						std::memcpy( tr, ip, instr_len );
						auto target_addr = ip + instr_len + static_cast< std::int32_t >( ix.raw.disp.value );
						const auto new_disp = target_addr - ( tr + instr_len );
						*reinterpret_cast< std::int32_t* >( tr + ix.raw.disp.offset ) = static_cast< std::int32_t >( new_disp );
						dst_offset += instr_len;
					}
					else if ( ix.raw.imm[ 0 ].size == 32 )
					{
						std::memcpy( tr, ip, instr_len );
						auto target_addr = ip + instr_len + static_cast< std::int32_t >( ix.raw.imm[ 0 ].value.s );
						const auto new_disp = target_addr - ( tr + instr_len );
						*reinterpret_cast< std::int32_t* >( tr + ix.raw.imm[ 0 ].offset ) = static_cast< std::int32_t >( new_disp );
						dst_offset += instr_len;
					}
					else if ( ix.meta.category == ZYDIS_CATEGORY_COND_BR && ix.meta.branch_type == ZYDIS_BRANCH_TYPE_SHORT )
					{
						auto* target_addr = ip + instr_len + static_cast< std::int8_t >( ix.raw.imm[ 0 ].value.s );
						const auto new_disp = target_addr - ( tr + 6 );
						*tr++ = 0x0f;
						*tr++ = static_cast< std::uint8_t >( 0x80 + ( ix.opcode & 0x0f ) );
						*reinterpret_cast< std::int32_t* >( tr ) = static_cast< std::int32_t >( new_disp );
						dst_offset += 6;
					}
					else if ( ix.meta.category == ZYDIS_CATEGORY_UNCOND_BR && ix.meta.branch_type == ZYDIS_BRANCH_TYPE_SHORT )
					{
						auto* target_addr = ip + instr_len + static_cast< std::int8_t >( ix.raw.imm[ 0 ].value.s );
						const auto new_disp = target_addr - ( tr + 5 );
						*tr++ = 0xe9;
						*reinterpret_cast< std::int32_t* >( tr ) = static_cast< std::int32_t >( new_disp );
						dst_offset += 5;
					}
					else
					{
						return false;
					}
				}
				else
				{
					std::memcpy( tr, ip, instr_len );
					dst_offset += instr_len;
				}

				src_offset += instr_len;
				total_copied += instr_len;

				if ( dst_offset > 48 )
				{
					return false;
				}
			}

			dst_offset += write_jmp_auto( dst + dst_offset, dst + dst_offset + 5, src + src_offset );

			*out_original_len = src_offset;
			*out_trampoline_len = dst_offset;
			return true;
		}

		static LONG nt_protect_virtual_memory( HANDLE process, PVOID* base, PSIZE_T size, ULONG protect, PULONG old_protect )
		{
			return reinterpret_cast<LONG (__stdcall*)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG)>(MODULE_EXPORT ( xs ("ntdll.dll:NtProtectVirtualMemory") ))( process, base, size, protect, old_protect );
		}

		static LONG nt_query_virtual_memory( HANDLE process, PVOID address, int info_class, PVOID buffer, SIZE_T length, PSIZE_T return_length )
		{
			return reinterpret_cast<LONG (__stdcall*)(HANDLE, PVOID, int, PVOID, SIZE_T, PSIZE_T)>(MODULE_EXPORT ( xs ("ntdll.dll:NtQueryVirtualMemory") ))( process, address, info_class, buffer, length, return_length );
		}

	} // namespace detail

	bool jmp::create( void* target, void* hook_function )
	{
		if ( this->is_valid( ) )
		{
			return true;
		}

		if ( !target || !hook_function )
		{
			return false;
		}

		auto resolved = reinterpret_cast< std::uintptr_t >( target );

		for ( auto depth = 0; depth < 8; ++depth )
		{
			MEMORY_BASIC_INFORMATION resolved_mbi{};
			auto resolved_length{ 0ull };
			if ( detail::nt_query_virtual_memory( GetCurrentProcess( ), reinterpret_cast< void* >( resolved ), 0, &resolved_mbi, sizeof( resolved_mbi ), &resolved_length ) < 0
				|| resolved_mbi.State != MEM_COMMIT
				|| !( resolved_mbi.Protect & ( PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY ) ) )
			{
				return false;
			}

			const auto region_end = reinterpret_cast< std::uintptr_t >( resolved_mbi.BaseAddress ) + resolved_mbi.RegionSize;
			if ( resolved > region_end || region_end - resolved < 6 )
			{
				return false;
			}

			const auto byte = *reinterpret_cast< std::uint8_t* >( resolved );

			if ( byte == 0xe9 )
			{
				const auto rel = *reinterpret_cast< std::int32_t* >( resolved + 1 );
				resolved = resolved + 5 + rel;
			}
			else if ( byte == 0xff && *reinterpret_cast< std::uint8_t* >( resolved + 1 ) == 0x25 )
			{
				const auto ptr = resolved + 6 + *reinterpret_cast< std::int32_t* >( resolved + 2 );
				resolved = *reinterpret_cast< std::uintptr_t* >( ptr );
			}
			else
			{
				break;
			}

			if ( depth == 7 )
			{
				return false;
			}
		}

		target = reinterpret_cast< void* >( resolved );

		MEMORY_BASIC_INFORMATION mbi{};
		auto return_length{ 0ull };

		if ( detail::nt_query_virtual_memory( GetCurrentProcess( ), target, 0, &mbi, sizeof( mbi ), &return_length ) < 0 )
		{
			return false;
		}

		if ( mbi.State != MEM_COMMIT )
		{
			return false;
		}

		if ( !( mbi.Protect & ( PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY ) ) )
		{
			return false;
		}

		const auto trampoline = allocator::allocate( 64, target );
		if ( !trampoline )
		{
			return false;
		}

		auto original_len{ 0ull };
		auto trampoline_len{ 0ull };

		if ( !detail::build_trampoline( target, trampoline, &original_len, &trampoline_len ) )
		{
			allocator::free( trampoline );
			return false;
		}

		const auto patch_size = detail::write_jmp_auto( this->m_hook_bytes, static_cast< std::uint8_t* >( target ) + 5, hook_function );
		std::memcpy( this->m_original_bytes, target, original_len );

		this->m_target = target;
		this->m_hook = hook_function;
		this->m_trampoline = trampoline;
		// endereco pra onde o JMP final do trampolim salta — mesmo endereco que
		// build_trampoline usou como `src + src_offset`. Se essa pagina virar
		// zero (modulo unloaded / vtable heap reciclada), o probe pega antes
		// do call<T>() aterrissar em memoria morta.
		this->m_target_next = static_cast< std::uint8_t* >( target ) + original_len;
		this->m_original_length = original_len;
		this->m_patch_size = patch_size;
		this->m_enabled = false;

		return true;
	}

	bool jmp::enable( )
	{
		if ( !this->is_valid( ) )
		{
			return false;
		}

		if ( this->m_enabled )
		{
			return true;
		}

		auto base = this->m_target;
		auto size = this->m_patch_size;
		auto old_protect{ 0ul };

		if ( detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, PAGE_EXECUTE_READWRITE, &old_protect ) < 0 )
		{
			return false;
		}

		std::memcpy( this->m_target, this->m_hook_bytes, this->m_patch_size );

		detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, old_protect, &old_protect );

		this->m_enabled = true;
		return true;
	}

	bool jmp::disable( )
	{
		if ( !this->is_valid( ) )
		{
			return false;
		}

		if ( !this->m_enabled )
		{
			return true;
		}

		auto base = this->m_target;
		auto size = this->m_original_length;
		auto old_protect{ 0ul };

		if ( detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, PAGE_EXECUTE_READWRITE, &old_protect ) < 0 )
		{
			return false;
		}

		std::memcpy( this->m_target, this->m_original_bytes, this->m_original_length );

		detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, old_protect, &old_protect );

		this->m_enabled = false;
		return true;
	}

	// ─── mid ─────────────────────────────────────────────────────────────────
	// O stub empilha tudo (formando o mid_context), chama o handler e devolve os
	// registradores exatamente como estavam; depois pula pro trampolim, que ja
	// contem os bytes roubados relocados + o salto de volta. Reusa
	// build_trampoline/allocator do jmp — a unica parte nova e o prologo/epilogo.
	bool mid::create( void* target, handler_t handler )
	{
		if ( !target || !handler || this->m_target )
		{
			return false;
		}

		MEMORY_BASIC_INFORMATION mbi{};
		auto return_length{ 0ull };

		if ( detail::nt_query_virtual_memory( GetCurrentProcess( ), target, 0, &mbi, sizeof( mbi ), &return_length ) < 0
			|| mbi.State != MEM_COMMIT
			|| !( mbi.Protect & ( PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY ) ) )
		{
			return false;
		}

		const auto trampoline = allocator::allocate( 64, target );
		if ( !trampoline )
		{
			return false;
		}

		auto original_len{ 0ull };
		auto trampoline_len{ 0ull };

		if ( !detail::build_trampoline( target, trampoline, &original_len, &trampoline_len ) )
		{
			allocator::free( trampoline );
			return false;
		}

		const auto stub = static_cast< std::uint8_t* >( allocator::allocate( 256, target ) );
		if ( !stub )
		{
			allocator::free( trampoline );
			return false;
		}

		auto at{ 0ull };
		const auto emit = [ & ]( std::initializer_list<std::uint8_t> bytes )
			{
				for ( const auto byte : bytes )
				{
					stub[ at++ ] = byte;
				}
			};

		// reserva o slot do rsp ORIGINAL e o preenche sem perder rax
		emit( { 0x48, 0x83, 0xEC, 0x08 } );             // sub  rsp, 8
		emit( { 0x50 } );                               // push rax
		emit( { 0x48, 0x8D, 0x44, 0x24, 0x10 } );       // lea  rax, [rsp+16]
		emit( { 0x48, 0x89, 0x44, 0x24, 0x08 } );       // mov  [rsp+8], rax
		emit( { 0x48, 0x8B, 0x04, 0x24 } );             // mov  rax, [rsp]

		emit( { 0x51 } );                               // push rcx
		emit( { 0x52 } );                               // push rdx
		emit( { 0x53 } );                               // push rbx
		emit( { 0x55 } );                               // push rbp
		emit( { 0x56 } );                               // push rsi
		emit( { 0x57 } );                               // push rdi
		emit( { 0x41, 0x50 } );                         // push r8
		emit( { 0x41, 0x51 } );                         // push r9
		emit( { 0x41, 0x52 } );                         // push r10
		emit( { 0x41, 0x53 } );                         // push r11
		emit( { 0x41, 0x54 } );                         // push r12
		emit( { 0x41, 0x55 } );                         // push r13
		emit( { 0x41, 0x56 } );                         // push r14
		emit( { 0x41, 0x57 } );                         // push r15
		emit( { 0x9C } );                               // pushfq

		// rbx guarda o topo do contexto: e callee-saved, entao sobrevive ao handler
		emit( { 0x48, 0x89, 0xE3 } );                   // mov  rbx, rsp
		emit( { 0x48, 0x89, 0xE1 } );                   // mov  rcx, rsp   (arg1 = &ctx)
		emit( { 0x48, 0x83, 0xE4, 0xF0 } );             // and  rsp, -16   (ABI)
		emit( { 0x48, 0x83, 0xEC, 0x20 } );             // sub  rsp, 32    (shadow space)
		emit( { 0x48, 0xB8 } );                         // mov  rax, imm64
		{
			const auto address = reinterpret_cast< std::uint64_t >( handler );
			std::memcpy( stub + at, &address, sizeof( address ) );
			at += sizeof( address );
		}
		emit( { 0xFF, 0xD0 } );                         // call rax
		emit( { 0x48, 0x89, 0xDC } );                   // mov  rsp, rbx

		emit( { 0x9D } );                               // popfq
		emit( { 0x41, 0x5F } );                         // pop r15
		emit( { 0x41, 0x5E } );                         // pop r14
		emit( { 0x41, 0x5D } );                         // pop r13
		emit( { 0x41, 0x5C } );                         // pop r12
		emit( { 0x41, 0x5B } );                         // pop r11
		emit( { 0x41, 0x5A } );                         // pop r10
		emit( { 0x41, 0x59 } );                         // pop r9
		emit( { 0x41, 0x58 } );                         // pop r8
		emit( { 0x5F } );                               // pop rdi
		emit( { 0x5E } );                               // pop rsi
		emit( { 0x5D } );                               // pop rbp
		emit( { 0x5B } );                               // pop rbx
		emit( { 0x5A } );                               // pop rdx
		emit( { 0x59 } );                               // pop rcx
		emit( { 0x58 } );                               // pop rax
		emit( { 0x48, 0x83, 0xC4, 0x08 } );             // add  rsp, 8   (descarta o slot)

		at += detail::write_jmp_auto( stub + at, stub + at + 5, trampoline );

		this->m_patch_size = detail::write_jmp_auto( this->m_hook_bytes, static_cast< std::uint8_t* >( target ) + 5, stub );
		std::memcpy( this->m_original_bytes, target, original_len );

		this->m_target = target;
		this->m_stub = stub;
		this->m_trampoline = trampoline;
		this->m_original_length = original_len;
		this->m_enabled = false;

		return true;
	}

	bool mid::enable( )
	{
		if ( !this->is_valid( ) || this->m_enabled )
		{
			return this->m_enabled;
		}

		auto base = this->m_target;
		auto size = this->m_patch_size;
		auto old_protect{ 0ul };

		if ( detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, PAGE_EXECUTE_READWRITE, &old_protect ) < 0 )
		{
			return false;
		}

		std::memcpy( this->m_target, this->m_hook_bytes, this->m_patch_size );

		detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, old_protect, &old_protect );

		this->m_enabled = true;
		return true;
	}

	void mid::reset( )
	{
		if ( !this->is_valid( ) )
		{
			return;
		}

		if ( this->m_enabled )
		{
			auto base = this->m_target;
			auto size = this->m_original_length;
			auto old_protect{ 0ul };

			if ( detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, PAGE_EXECUTE_READWRITE, &old_protect ) >= 0 )
			{
				std::memcpy( this->m_target, this->m_original_bytes, this->m_original_length );
				detail::nt_protect_virtual_memory( GetCurrentProcess( ), &base, &size, old_protect, &old_protect );
			}

			this->m_enabled = false;
		}

		// LEAK PROPOSITAL de trampolim + stub (mesmo motivo do jmp::reset). O stub
		// e' pra onde o JMP do prologo apontava; outras threads podem ainda estar
		// dentro dele ao chegar aqui. Restauramos o prologo original (acima), entao
		// ninguem novo entra, mas quem ja entrou precisa achar a memoria intacta.
		// 320 bytes por mid-hook (64 tramp + 256 stub) — insignificante.

		this->m_target = nullptr;
		this->m_stub = nullptr;
		this->m_trampoline = nullptr;
		this->m_original_length = 0;
		this->m_patch_size = 0;
	}

	void jmp::reset( )
	{
		if ( !this->is_valid( ) )
		{
			return;
		}

		this->disable( );

		// LEAK PROPOSITAL do trampolim (64 bytes). Motivo: `jmp::call<T>()` faz
		// `((T(*)(...))m_trampoline)(args...)` sem lock, e outras threads podem
		// estar (a) ja executando dentro do trampolim ou (b) com o ponteiro
		// carregado num registrador mas ainda antes do CALL. Se aqui a gente
		// libera essa memoria, o proximo passo dessa outra thread aterrissa em
		// pagina que o allocator pode reciclar/zerar — pego ao vivo com
		// x64dbg + ScyllaHide em 2026-09-11 (ver
		// memory/crash-dangling-minhook-trampoline.md): `call qword ptr ds:[...]`
		// pulando pra pagina zerada, VEH nao pega, processo morre em silencio.
		//
		// disable() ja restaurou os bytes originais do prologo, entao ninguem
		// NOVO entra no trampolim. Manter o trampolim vivo custa 64B por hook
		// (dezenas de hooks -> KB), custo desprezivel comparado ao crash.

		this->m_target = nullptr;
		this->m_hook = nullptr;
		this->m_trampoline = nullptr;
		this->m_target_next = nullptr;
		this->m_original_length = 0;
		this->m_patch_size = 0;
		this->m_enabled = false;

		std::memset( this->m_original_bytes, 0, sizeof( this->m_original_bytes ) );
		std::memset( this->m_hook_bytes, 0, sizeof( this->m_hook_bytes ) );
	}

} // namespace hooking
