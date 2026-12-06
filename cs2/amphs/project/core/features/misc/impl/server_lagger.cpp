#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <protection/game_addresses.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>

namespace features::misc {

	void server_lagger::varint_encode( std::uint32_t v, std::vector<std::uint8_t>& out )
	{
		do
		{
			std::uint8_t b = v & 0x7F;
			v >>= 7;
			if ( v ) b |= 0x80;
			out.push_back( b );
		} while ( v );
	}

	server_lagger::voice_pkt server_lagger::build_payload( const lagger_profile& p, std::uint64_t xuid, std::uint32_t tick )
	{
		const auto asz = 2 + 2 + 3 + p.pkt_off;
		std::array<std::uint8_t, 10> hdr = {
			0x0A, static_cast<std::uint8_t>( ( asz & 0x7F ) | 0x80 ), static_cast<std::uint8_t>( asz >> 7 ),
			0x08, 0x02, 0x12, 0x00, 0x42,
			static_cast<std::uint8_t>( ( p.pkt_off & 0x7F ) | 0x80 ), static_cast<std::uint8_t>( p.pkt_off >> 7 ),
		};

		voice_pkt vd{};
		std::memcpy( vd.buf.data( ), hdr.data( ), hdr.size( ) );
		auto pos = hdr.size( ) + p.pkt_off;

		vd.buf[ pos++ ] = 0x11;
		for ( int i = 0; i < 8; i++ )
			vd.buf[ pos++ ] = static_cast<std::uint8_t>( xuid >> ( i * 8 ) );

		vd.buf[ pos++ ] = 0x18;
		do
		{
			std::uint8_t e = tick & 0x7F;
			tick >>= 7;
			if ( tick ) e |= 0x80;
			vd.buf[ pos++ ] = e;
		} while ( tick );

		vd.len = pos;
		return vd;
	}

	void server_lagger::destroy_msg( void* m )
	{
		if ( !m ) return;
		const auto vt = *reinterpret_cast<void***>( m );
		reinterpret_cast<void( __thiscall* )( void*, std::uint32_t )>( vt[ 0 ] )( m, 1 );
	}

	void* server_lagger::craft_voice( void* nm, const voice_pkt& vd )
	{
		const auto find_rec = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( nm ), 30 );
		if ( !find_rec ) return nullptr;
		const auto rec = reinterpret_cast<void*( __thiscall* )( void*, int )>( find_rec )( nm, 22 );
		if ( !rec ) return nullptr;

		const auto get_info = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( nm ), 12 );
		if ( !get_info ) return nullptr;
		auto* info = reinterpret_cast<std::uint8_t*( __thiscall* )( void*, void* )>( get_info )( nm, rec );
		if ( !info ) return nullptr;
		auto* binding = *reinterpret_cast<void**>( info + 8 );
		if ( !binding ) return nullptr;

		const auto alloc = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( binding ), 6 );
		if ( !alloc ) return nullptr;
		auto* msg = reinterpret_cast<void*( __thiscall* )( void* )>( alloc )( binding );
		if ( !msg ) return nullptr;

		std::vector<std::uint8_t> wire;
		wire.reserve( vd.len + 6 );
		varint_encode( static_cast<std::uint32_t>( vd.len ), wire );
		wire.insert( wire.end( ), vd.buf.begin( ), vd.buf.begin( ) + vd.len );
		const auto logical = wire.size( );
		wire.resize( logical + 4 );

		bf_read rd{};
		rd.data = wire.data( );
		rd.data_bytes = static_cast<std::int32_t>( logical );
		rd.data_bits = static_cast<std::int32_t>( logical * 8 );
		rd.name = "v";
		rd.init = true;
		rd.dword_safe = true;

		const auto parse = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( nm ), 4 );
		if ( !parse )
		{
			destroy_msg( msg );
			return nullptr;
		}
		const auto ok = reinterpret_cast<bool( __thiscall* )( void*, bf_read*, void* )>( parse )( nm, &rd, msg );
		if ( !ok || rd.overflow )
		{
			destroy_msg( msg );
			return nullptr;
		}
		return msg;
	}

	void server_lagger::flood( void* ch, void* nm, const voice_pkt& vd, const lagger_profile& p, std::uint32_t cnt )
	{
		auto* proto = craft_voice( nm, vd );
		if ( !proto ) return;

		const auto send = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( ch ), 39 );
		const auto transmit = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( ch ), 41 );
		if ( !send || !transmit )
		{
			destroy_msg( proto );
			return;
		}

		const auto send_fn = reinterpret_cast<bool( __thiscall* )( void*, void*, std::int8_t )>( send );
		const auto transmit_fn = reinterpret_cast<std::int32_t( __thiscall* )( void*, const char*, void* )>( transmit );

		bool ok = true;
		for ( std::uint32_t d = 0; d < cnt && ok; d++ )
		{
			std::uint32_t batch = 0;
			for ( ; batch < p.msgs; batch++ )
			{
				const auto vt = *reinterpret_cast<void***>( proto );
				auto* msg = reinterpret_cast<void*( __thiscall* )( void* )>( vt[ 4 ] )( proto );
				if ( !msg ) { ok = false; break; }
				const auto accepted = send_fn( ch, msg, static_cast<std::int8_t>( -1 ) );
				destroy_msg( msg );
				if ( !accepted ) { ok = false; break; }
			}
			if ( batch ) transmit_fn( ch, "Server Lagger", nullptr );
		}
		destroy_msg( proto );
	}

	void server_lagger::on_frame_stage_notify( )
	{
		const auto& cfg = settings::g_misc.m_server_lagger;
		if ( !cfg.enabled.value )
		{
			this->m_prev_cl = nullptr;
			this->m_prev_tick = -1;
			return;
		}

		const auto ngc_ptr = PATTERN( patterns::network_game_client );
		const auto nm_ptr = PATTERN( patterns::net_messages );
		if ( !ngc_ptr || !nm_ptr ) return;

		auto* cl = *reinterpret_cast<void**>( ngc_ptr );
		if ( !cl || reinterpret_cast<std::uintptr_t>( cl ) < 0x10000 )
		{
			this->m_prev_cl = nullptr;
			return;
		}

		const auto get_tick = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( cl ), 5 );
		if ( !get_tick ) return;
		const auto tick = reinterpret_cast<int( __fastcall* )( void* )>( get_tick )( cl );
		if ( this->m_prev_cl == cl && this->m_prev_tick == tick ) return;
		this->m_prev_cl = cl;
		this->m_prev_tick = tick;

		const auto get_ch = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( cl ), 41 );
		if ( !get_ch ) return;
		auto* ch = reinterpret_cast<void*( __fastcall* )( void*, int )>( get_ch )( cl, 0 );
		if ( !ch || reinterpret_cast<std::uintptr_t>( ch ) < 0x10000 ) return;

		const auto is_conn = memory::get_vfunc( reinterpret_cast<std::uintptr_t>( ch ), 47 );
		if ( !is_conn || !reinterpret_cast<bool( __fastcall* )( void* )>( is_conn )( ch ) ) return;

		const auto mode = std::clamp( cfg.mode.value, 0, 1 );
		const auto& p = k_profiles[ mode ];
		const auto n = static_cast<std::uint32_t>( std::clamp( cfg.amount.value, 1, p.max_dgrams ) );

		auto* nm = *reinterpret_cast<void**>( nm_ptr );
		if ( !nm ) return;

		auto vd = build_payload( p, this->m_rng( ), static_cast<std::uint32_t>( tick ) );
		flood( ch, nm, vd, p, n );
	}

} // namespace features::misc
