#pragma once

#include <utilities/diag.hpp>

namespace memory {

	namespace detail {

		// Copia crua protegida por SEH. Definidas em memory.cpp, que compila com
		// /EHa: com /EHsc o clang-cl so cobre CHAMADAS dentro do __try — load e
		// store inline (o caso de um template inlinado no chamador) ficam fora
		// da tabela de escopo, e a falta de pagina sobe direto pro filtro de
		// fora. Foi o crash da init 2026-10-08 (read_string em ponteiro lixo) e
		// provavelmente o "SEH nao garantido" de 2026-10-07 no surface_weather.
		// Por isso o __try NAO pode morar em template/inline do header: cada
		// .cpp instancia com as flags dele.
		[[nodiscard]] bool safe_copy_from(
			void* out,
			std::uintptr_t address,
			std::size_t size ) noexcept;

		[[nodiscard]] bool safe_copy_to(
			std::uintptr_t address,
			const void* in,
			std::size_t size ) noexcept;

		template <typename T>
		[[nodiscard]] inline std::optional<T> safe_read_impl( std::uintptr_t address )
		{
			static_assert( std::is_trivially_copyable_v<T> );
			T value{};
			if ( !safe_copy_from( &value, address, sizeof( T ) ) )
			{
				return std::nullopt;
			}

			return value;
		}

		template <typename T>
		[[nodiscard]] inline bool safe_write_impl(
			std::uintptr_t address,
			const T& value )
		{
			static_assert( std::is_trivially_copyable_v<T> );
			return safe_copy_to( address, &value, sizeof( T ) );
		}

		// Definido em memory.cpp: MSVC/clang-cl nao aceitam local C++ com unwind
		// na mesma funcao do __try, entao o probe_scope fica no wrapper.
		[[nodiscard]] bool safe_string_impl(
			const char* pointer,
			char* out,
			std::size_t out_size ) noexcept;

	} // namespace detail

	// Copia uma string C vinda da memoria do engine para um buffer local.
	// Devolve false se o ponteiro nao for uma string legivel — o prefixo precisa
	// ser ASCII imprimivel, que e o que separa uma string de verdade de um
	// ponteiro qualquer que so por acaso esta mapeado.
	//
	// Existe porque strcmp/strstr direto em ponteiro do engine ja crashou antes
	// (mesma licao do safe_material_name em world/impl/scene.cpp). SEH em x64 e
	// table-based: custo zero enquanto nao falta pagina.
	[[nodiscard]] inline bool safe_string(
		const char* pointer,
		char* out,
		std::size_t out_size ) noexcept
	{
		diag::probe_scope probe;
		return detail::safe_string_impl( pointer, out, out_size );
	}

	[[nodiscard]] std::uintptr_t get_module_base( std::string_view module_name );
	[[nodiscard]] std::uintptr_t get_module_export( std::string_view export_name );
	[[nodiscard]] std::uintptr_t get_module_interface( std::string_view interface_name );
	[[nodiscard]] std::uintptr_t get_module_export_with_base (std::uintptr_t module_base, std::string_view export_name);
	[[nodiscard]] std::uintptr_t resolve_pattern( std::string_view pattern );

	[[nodiscard]] std::uintptr_t get_module_export( std::uintptr_t module_base, std::uint16_t ordinal );
	[[nodiscard]] std::uintptr_t get_module_size( std::uintptr_t module_base );
	
	[[nodiscard]] std::uintptr_t find_vtable_by_rtti( std::uintptr_t module_base, std::string_view class_name );
	[[nodiscard]] std::uintptr_t find_instance_by_rtti( std::uintptr_t module_base, std::string_view class_name );
	[[nodiscard]] std::uintptr_t find_global_instance_by_vtable( std::uintptr_t module_base, std::uintptr_t vtable_address );

	template <typename T>
	[[nodiscard]] inline T read( std::uintptr_t address )
	{
		return *reinterpret_cast< T* >( address );
	}

	template <typename T>
	[[nodiscard]] inline std::optional<T> safe_read( std::uintptr_t address )
	{
		diag::probe_scope probe;
		return detail::safe_read_impl<T>( address );
	}

	template <typename T>
	inline void write( std::uintptr_t address, const T& value )
	{
		*reinterpret_cast< T* >( address ) = value;
	}

	template <typename T>
	[[nodiscard]] inline bool safe_write( std::uintptr_t address, const T& value )
	{
		diag::probe_scope probe;
		return detail::safe_write_impl( address, value );
	}

	template <typename T, typename... args_t>
	inline T call( std::uintptr_t address, args_t... args )
	{
		if ( !address )
		{
			if constexpr ( std::is_void_v<T> )
				return;
			else
				return T{};
		}

		return reinterpret_cast< T( __fastcall* )( args_t... ) >( address )( args... );
	}

	template <typename T, typename... args_t>
	inline T call_vfunc( std::uintptr_t instance, std::size_t index, args_t... args )
	{
		const auto fail = []() -> T
		{
			if constexpr ( std::is_void_v<T> )
				return;
			else
				return T{};
		};

		if ( !instance )
			return fail();

		const auto vtable = safe_read<std::uintptr_t>( instance );
		if ( !vtable || !*vtable )
			return fail();

		const auto func = safe_read<std::uintptr_t>(
			*vtable + index * sizeof( std::uintptr_t ) );
		if ( !func || !*func )
			return fail();

		return reinterpret_cast< T( __fastcall* )( std::uintptr_t, args_t... ) >(
			*func )( instance, args... );
	}

	[[nodiscard]] std::uintptr_t get_vfunc( std::uintptr_t instance, std::size_t index );
	[[nodiscard]] std::string read_string( std::uintptr_t address, std::size_t max_length = 256 );

} // namespace memory
