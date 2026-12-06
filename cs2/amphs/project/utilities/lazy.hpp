#pragma once

#include <atomic>
#include <cstdint>
#include <utility>

#if defined( _MSC_VER ) || defined( __clang__ )
#include <immintrin.h>
#endif

// Guarded one-shot initialization for values cached in function-local statics.
//
// The DLL is built with /Zc:threadSafeInit- (magic statics hold 8 bytes of static
// TLS, which a manual-mapped module cannot use — see tls.hpp). Without that guard
// `static const auto v = f();` compiles to "if (!flag) { v = f(); flag = 1; }" with
// no synchronization: two threads can run f() at once, and one can observe flag set
// before the value store is visible and read uninitialized memory.
//
// That is harmless for a cache reached from one thread, but SCHEMA/PATTERN lookups
// can run on threadpool workers, so they need a real guard.
// A lazy<T> declared as a static is constant-initialized (no dynamic initializer,
// so no magic static of its own) and serializes the first call by itself.

namespace utilities {

	template<typename T>
	class lazy
	{
	public:
		template<typename init_fn>
		T get( init_fn&& initializer )
		{
			// Acquire pairs with the release store below: seeing `ready` guarantees
			// the value write is visible to this thread.
			if ( m_state.load( std::memory_order_acquire ) == k_ready )
			{
				return m_value;
			}

			auto expected = k_idle;
			if ( m_state.compare_exchange_strong( expected, k_running, std::memory_order_acq_rel, std::memory_order_acquire ) )
			{
				m_value = std::forward<init_fn>( initializer )( );
				m_state.store( k_ready, std::memory_order_release );
				return m_value;
			}

			while ( m_state.load( std::memory_order_acquire ) != k_ready )
			{
#if defined( _MSC_VER ) || defined( __clang__ )
				_mm_pause( );
#endif
			}

			return m_value;
		}

	private:
		static constexpr std::uint32_t k_idle{ 0 };
		static constexpr std::uint32_t k_running{ 1 };
		static constexpr std::uint32_t k_ready{ 2 };

		std::atomic<std::uint32_t> m_state{ k_idle };
		T m_value{};
	};

	namespace detail {

		// Fails to compile if lazy<T> ever stops being constant-initialized, which
		// would put a magic static back in front of the guard it exists to provide.
		inline constinit lazy<std::uintptr_t> lazy_constinit_probe{};

	} // namespace detail

} // namespace utilities
