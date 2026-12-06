#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

// Target prediction for the blockbot. Pure math over a per-target sample
// history; the only engine touch point is blockbot_lead_time(), defined in
// impl/blockbot_prediction.cpp (the pure half is blockbot_compose_lead_time).
//
// Like the other movement/*.hpp detail headers this one expects math::vector3
// to be defined by the includer (pch in the DLL, a stub in tests/). Only the
// x/y/z fields and brace construction are used, never vector3's out-of-line
// operators, so the offline test links without math.cpp.
//
// Manual-mapped DLL rules hold: no exceptions, no thread_local, no statics.

namespace features::movement::detail {

	struct blockbot_sample
	{
		float time{};
		math::vector3 origin{};
		math::vector3 velocity{};
		bool on_ground{};
	};

	struct blockbot_prediction
	{
		math::vector3 origin{};
		math::vector3 velocity{};
	};

	namespace blockbot_tuning {
		inline constexpr int k_capacity = 48;            // ~0.75 s at 64 Hz: room for 2+ strafe flips
		inline constexpr int k_accel_window = 8;         // samples used by the accel least-squares fit
		inline constexpr float k_teleport_distance = 64.0f;
		inline constexpr float k_max_gap = 0.5f;         // a hole this long in the samples = stale window
		inline constexpr float k_max_accel = 2000.0f;    // u/s^2 horizontal (ground accel+friction ~< 1400)
		inline constexpr float k_min_flip_interval = 0.05f;
		inline constexpr float k_max_flip_interval = 0.6f;
		inline constexpr float k_min_strafe_amplitude = 30.0f; // u/s mean |lateral|
		inline constexpr float k_max_lead = 0.5f;
		inline constexpr float k_gravity = 800.0f;
		inline constexpr float k_max_lead_time = 0.25f;
	}

	[[nodiscard]] inline bool blockbot_finite( float v ) { return std::isfinite( v ); }
	[[nodiscard]] inline bool blockbot_finite( const math::vector3& v )
	{
		return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
	}

	class blockbot_history
	{
	public:
		// Result of the lateral-oscillation analysis, shared by the getters and predict().
		struct strafe_info
		{
			float period{};        // seconds between flips (0 = no pattern)
			float amplitude{};     // mean |lateral velocity| over the window
			float axis_x{}, axis_y{}; // unit oscillation axis (horizontal)
			float mean_vx{}, mean_vy{}; // mean horizontal velocity over the window
			float last_flip{};     // time of the most recent flip
			float sign_after{};    // +1/-1: lateral sign after the most recent flip
		};

		void reset( )
		{
			this->m_head = 0;
			this->m_count = 0;
		}

		void push( const blockbot_sample& s )
		{
			if ( !blockbot_finite( s.time ) || !blockbot_finite( s.origin ) || !blockbot_finite( s.velocity ) )
				return;
			if ( const auto last = this->latest( ) )
			{
				// Clock went far backwards (map change / reconnect): start over.
				if ( s.time < last->time - blockbot_tuning::k_max_gap )
				{
					this->reset( );
					this->append( s );
					return;
				}
				// Same tick seen twice, or a small step backwards: ignore.
				if ( s.time <= last->time )
					return;
				// Same origin at a later time while moving = the snapshot did not
				// update (a genuinely stationary target, v == 0, is kept).
				if ( s.origin.x == last->origin.x && s.origin.y == last->origin.y && s.origin.z == last->origin.z
					&& ( s.velocity.x != 0.0f || s.velocity.y != 0.0f ) )
					return;
				const float dx = s.origin.x - last->origin.x, dy = s.origin.y - last->origin.y, dz = s.origin.z - last->origin.z;
				const bool teleport = dx * dx + dy * dy + dz * dz > blockbot_tuning::k_teleport_distance * blockbot_tuning::k_teleport_distance;
				if ( teleport || s.time - last->time > blockbot_tuning::k_max_gap )
					this->reset( );
			}
			this->append( s );
		}

		[[nodiscard]] int size( ) const { return this->m_count; }

		// i = 0 oldest .. size()-1 newest.
		[[nodiscard]] const blockbot_sample& at( int i ) const
		{
			return this->m_samples[ ( this->m_head + i ) % blockbot_tuning::k_capacity ];
		}

		[[nodiscard]] const blockbot_sample* latest( ) const
		{
			return this->m_count > 0 ? &this->at( this->m_count - 1 ) : nullptr;
		}

		// Least-squares slope of horizontal velocity vs time over the last few samples.
		[[nodiscard]] math::vector3 acceleration( ) const
		{
			const int n = std::min( this->m_count, blockbot_tuning::k_accel_window );
			if ( n < 3 )
				return { 0.0f, 0.0f, 0.0f };
			const int first = this->m_count - n;
			const float t0 = this->at( this->m_count - 1 ).time;
			double st{}, sx{}, sy{}, stt{}, stx{}, sty{};
			for ( int i = first; i < this->m_count; ++i )
			{
				const auto& s = this->at( i );
				const double t = static_cast< double >( s.time - t0 );
				st += t;
				sx += s.velocity.x;
				sy += s.velocity.y;
				stt += t * t;
				stx += t * s.velocity.x;
				sty += t * s.velocity.y;
			}
			const double dn = static_cast< double >( n );
			const double den = dn * stt - st * st;
			if ( !( den > 1e-9 ) )
				return { 0.0f, 0.0f, 0.0f };
			float ax = static_cast< float >( ( dn * stx - st * sx ) / den );
			float ay = static_cast< float >( ( dn * sty - st * sy ) / den );
			if ( !std::isfinite( ax ) || !std::isfinite( ay ) )
				return { 0.0f, 0.0f, 0.0f };
			const float len = std::hypot( ax, ay );
			if ( len > blockbot_tuning::k_max_accel )
			{
				ax *= blockbot_tuning::k_max_accel / len;
				ay *= blockbot_tuning::k_max_accel / len;
			}
			return { ax, ay, 0.0f };
		}

		[[nodiscard]] strafe_info strafe( ) const
		{
			strafe_info out{};
			const int n = this->m_count;
			if ( n < 4 )
				return out;

			double mx{}, my{};
			for ( int i = 0; i < n; ++i )
			{
				mx += this->at( i ).velocity.x;
				my += this->at( i ).velocity.y;
			}
			mx /= n;
			my /= n;
			out.mean_vx = static_cast< float >( mx );
			out.mean_vy = static_cast< float >( my );

			// Oscillation axis: perpendicular to the mean heading when the target
			// is going somewhere; otherwise (ADAD in place) the principal axis of
			// the velocity deviations.
			double ax{}, ay{};
			const double mean_speed = std::sqrt( mx * mx + my * my );
			if ( mean_speed > 40.0 )
			{
				ax = -my / mean_speed;
				ay = mx / mean_speed;
			}
			else
			{
				double cxx{}, cxy{}, cyy{};
				for ( int i = 0; i < n; ++i )
				{
					const double dx = this->at( i ).velocity.x - mx, dy = this->at( i ).velocity.y - my;
					cxx += dx * dx;
					cxy += dx * dy;
					cyy += dy * dy;
				}
				const double angle = 0.5 * std::atan2( 2.0 * cxy, cxx - cyy );
				ax = std::cos( angle );
				ay = std::sin( angle );
			}
			if ( !std::isfinite( ax ) || !std::isfinite( ay ) )
				return out;
			out.axis_x = static_cast< float >( ax );
			out.axis_y = static_cast< float >( ay );

			// Lateral component (relative to the mean velocity) per sample.
			std::array<float, blockbot_tuning::k_capacity> lateral{};
			double abs_sum{};
			for ( int i = 0; i < n; ++i )
			{
				const auto& s = this->at( i );
				lateral[ i ] = static_cast< float >( ( s.velocity.x - mx ) * ax + ( s.velocity.y - my ) * ay );
				abs_sum += std::fabs( lateral[ i ] );
			}
			out.amplitude = static_cast< float >( abs_sum / n );
			if ( out.amplitude < blockbot_tuning::k_min_strafe_amplitude )
				return out;

			// Sign flips with hysteresis; flip time = interpolated zero crossing.
			const float hysteresis = std::max( 10.0f, out.amplitude * 0.3f );
			std::array<float, blockbot_tuning::k_capacity> flips{};
			int flip_count{};
			float state{};
			float crossing{ this->at( 0 ).time };
			for ( int i = 0; i < n; ++i )
			{
				if ( i > 0 )
				{
					const float a = lateral[ i - 1 ], b = lateral[ i ];
					if ( ( a <= 0.0f && b > 0.0f ) || ( a >= 0.0f && b < 0.0f ) )
					{
						const float ta = this->at( i - 1 ).time, tb = this->at( i ).time;
						const float f = a != b ? a / ( a - b ) : 0.5f;
						crossing = ta + ( tb - ta ) * std::clamp( f, 0.0f, 1.0f );
					}
				}
				const float l = lateral[ i ];
				if ( std::fabs( l ) < hysteresis )
					continue;
				const float sign = l > 0.0f ? 1.0f : -1.0f;
				if ( sign == state )
					continue;
				if ( state != 0.0f )
					flips[ flip_count++ ] = crossing;
				state = sign;
			}
			if ( flip_count < 2 )
				return out;

			float min_iv{ 1e9f }, max_iv{}, sum_iv{};
			for ( int i = 1; i < flip_count; ++i )
			{
				const float iv = flips[ i ] - flips[ i - 1 ];
				min_iv = std::min( min_iv, iv );
				max_iv = std::max( max_iv, iv );
				sum_iv += iv;
			}
			const float period = sum_iv / static_cast< float >( flip_count - 1 );
			if ( !std::isfinite( period ) || min_iv < blockbot_tuning::k_min_flip_interval
				|| max_iv > blockbot_tuning::k_max_flip_interval || max_iv > min_iv * 2.5f )
				return out;
			// Pattern must still be live: a strafer who stopped is not flipping.
			const float now = this->at( n - 1 ).time;
			if ( now - flips[ flip_count - 1 ] > period * 1.75f )
				return out;

			// The whole-window mean is biased by a partial cycle. With 3+ flips,
			// re-measure the mean over whole periods (flip k .. flip k+2m) so the
			// lateral sine averages out to zero.
			if ( flip_count >= 3 )
			{
				const int end = flip_count - 1;
				const int start = end - 2 * ( end / 2 );
				double sx{}, sy{}, sw{};
				for ( int i = 1; i < n; ++i )
				{
					// Trapezoid over [t_{i-1}, t_i] clipped to [flips[start], flips[end]].
					const auto& a = this->at( i - 1 );
					const auto& b = this->at( i );
					const float lo = std::max( a.time, flips[ start ] ), hi = std::min( b.time, flips[ end ] );
					if ( !( hi > lo ) || !( b.time > a.time ) )
						continue;
					const float span = b.time - a.time;
					const float f0 = ( lo - a.time ) / span, f1 = ( hi - a.time ) / span;
					const double v0x = a.velocity.x + ( b.velocity.x - a.velocity.x ) * f0, v1x = a.velocity.x + ( b.velocity.x - a.velocity.x ) * f1;
					const double v0y = a.velocity.y + ( b.velocity.y - a.velocity.y ) * f0, v1y = a.velocity.y + ( b.velocity.y - a.velocity.y ) * f1;
					sx += ( v0x + v1x ) * 0.5 * ( hi - lo );
					sy += ( v0y + v1y ) * 0.5 * ( hi - lo );
					sw += hi - lo;
				}
				if ( sw > 1e-4 && std::isfinite( sx ) && std::isfinite( sy ) )
				{
					out.mean_vx = static_cast< float >( sx / sw );
					out.mean_vy = static_cast< float >( sy / sw );
				}
			}

			out.period = period;
			out.last_flip = flips[ flip_count - 1 ];
			out.sign_after = state;
			return out;
		}

		[[nodiscard]] float strafe_period( ) const { return this->strafe( ).period; }
		[[nodiscard]] float strafe_amplitude( ) const { return this->strafe( ).amplitude; }

	private:
		void append( const blockbot_sample& s )
		{
			const int slot = ( this->m_head + this->m_count ) % blockbot_tuning::k_capacity;
			this->m_samples[ slot ] = s;
			if ( this->m_count < blockbot_tuning::k_capacity )
				++this->m_count;
			else
				this->m_head = ( this->m_head + 1 ) % blockbot_tuning::k_capacity;
		}

		std::array<blockbot_sample, blockbot_tuning::k_capacity> m_samples{};
		int m_head{};
		int m_count{};
	};

	namespace blockbot_impl {
		// Tick-stepped horizontal integration with a speed cap that never lets
		// deceleration reverse the direction of travel (friction stops, it does
		// not push back).
		// (rx, ry) is the direction of travel the accel is judged against; it
		// matters when the target has already (nearly) stopped and v alone
		// carries no direction.
		inline void integrate_2d( float& px, float& py, float& vx, float& vy, float ax, float ay, float lead, float cap, float rx, float ry )
		{
			if ( ( ax * rx + ay * ry ) < 0.0f && ( vx * rx + vy * ry ) <= 1.0f )
				ax = ay = 0.0f; // braking and already at rest: friction does not push back
			constexpr float step = 1.0f / 64.0f;
			float remaining = lead;
			for ( int guard = 0; remaining > 1e-6f && guard < 64; ++guard )
			{
				const float dt = std::min( step, remaining );
				remaining -= dt;
				float nvx = vx + ax * dt, nvy = vy + ay * dt;
				if ( ( ax * rx + ay * ry ) < 0.0f && ( nvx * rx + nvy * ry ) <= 0.0f )
				{
					// Came to rest this step.
					nvx = nvy = ax = ay = 0.0f;
				}
				if ( const float speed = std::hypot( nvx, nvy ); speed > cap && speed > 0.0f )
				{
					nvx *= cap / speed;
					nvy *= cap / speed;
				}
				px += ( vx + nvx ) * 0.5f * dt;
				py += ( vy + nvy ) * 0.5f * dt;
				vx = nvx;
				vy = nvy;
			}
		}
	}

	// Predict the target `lead` seconds ahead. Strafers (a live lateral sign-flip
	// pattern) are predicted along their MEAN path: the centreline of the
	// oscillation advanced by the mean velocity, not the current lateral velocity
	// extrapolated. Never returns non-finite values.
	[[nodiscard]] inline blockbot_prediction predict( const blockbot_history& h, float lead, float max_speed )
	{
		const auto last = h.latest( );
		if ( !last )
			return {};
		const blockbot_prediction fallback{ last->origin, last->velocity };

		if ( !std::isfinite( lead ) || lead <= 0.0f )
			return fallback;
		lead = std::min( lead, blockbot_tuning::k_max_lead );
		if ( !std::isfinite( max_speed ) || max_speed <= 1.0f )
			max_speed = 250.0f;

		const float speed_now = std::hypot( last->velocity.x, last->velocity.y );
		// Ground: the engine clamps to max speed (allow a just-landed bhopper's
		// excess to bleed rather than snap). Air: keep what they carry.
		const float cap = std::max( speed_now, max_speed );

		const auto accel = h.acceleration( );
		const auto strafe = h.strafe( );

		float px = last->origin.x, py = last->origin.y;
		float vx = last->velocity.x, vy = last->velocity.y;
		float ax = accel.x, ay = accel.y;

		if ( strafe.period > 0.0f )
		{
			// Model lateral velocity as l(t) = sign * A * sin(w (t - flip)),
			// w = pi / period, A the sine peak for the measured mean |l|.
			// Lateral displacement about the centreline is -sign*(A/w)*cos(w tau);
			// remove it to get the centreline now, then advance with the mean.
			const float w = std::numbers::pi_v<float> / strafe.period;
			const float peak = strafe.amplitude * ( std::numbers::pi_v<float> * 0.5f );
			const float tau = std::max( 0.0f, last->time - strafe.last_flip );
			float offset = -strafe.sign_after * ( peak / w ) * std::cos( w * tau );
			offset = std::clamp( offset, -64.0f, 64.0f );
			px -= strafe.axis_x * offset;
			py -= strafe.axis_y * offset;

			vx = strafe.mean_vx;
			vy = strafe.mean_vy;
			// Only the along-heading part of the accel is real; the rest is the
			// oscillation itself.
			const float mean_speed = std::hypot( vx, vy );
			if ( mean_speed > 1.0f )
			{
				const float along = ( ax * vx + ay * vy ) / mean_speed;
				ax = vx / mean_speed * along;
				ay = vy / mean_speed * along;
			}
			else
			{
				ax = ay = 0.0f;
			}
		}

		// Direction of travel over the accel window (the latest v may be ~0).
		float rx{}, ry{};
		{
			const int n = std::min( h.size( ), blockbot_tuning::k_accel_window );
			for ( int i = h.size( ) - n; i < h.size( ); ++i )
			{
				rx += h.at( i ).velocity.x;
				ry += h.at( i ).velocity.y;
			}
			if ( std::hypot( vx, vy ) > 1.0f )
			{
				rx = vx;
				ry = vy;
			}
		}

		blockbot_impl::integrate_2d( px, py, vx, vy, ax, ay, lead, cap, rx, ry );

		float pz = last->origin.z, vz = last->velocity.z;
		if ( !last->on_ground )
		{
			// Ballistic, but never below the floor we last saw them on.
			pz += vz * lead - 0.5f * blockbot_tuning::k_gravity * lead * lead;
			vz -= blockbot_tuning::k_gravity * lead;
			bool has_floor{};
			float floor{};
			for ( int i = h.size( ) - 1; i >= 0; --i )
			{
				const auto& s = h.at( i );
				if ( s.on_ground )
				{
					floor = s.origin.z;
					has_floor = true;
					break;
				}
			}
			if ( has_floor && pz < floor )
			{
				pz = floor;
				vz = 0.0f;
			}
		}
		else
		{
			vz = 0.0f;
		}

		const blockbot_prediction out{ { px, py, pz }, { vx, vy, vz } };
		if ( !blockbot_finite( out.origin ) || !blockbot_finite( out.velocity ) )
			return fallback;
		return out;
	}

	// Pure half of the lead time: interp + latency + one tick, clamped to
	// [tick, 0.25 s]. Negative / non-finite inputs count as unavailable; if
	// both are unavailable the answer is 2 ticks.
	[[nodiscard]] inline float blockbot_compose_lead_time( float interp, float latency, float tick )
	{
		if ( !std::isfinite( tick ) || tick <= 0.0f )
			tick = 1.0f / 64.0f;
		const bool has_interp = std::isfinite( interp ) && interp >= 0.0f && interp < 1.0f;
		const bool has_latency = std::isfinite( latency ) && latency >= 0.0f && latency < 2.0f;
		if ( !has_interp && !has_latency )
			return 2.0f * tick;
		const float total = ( has_interp ? interp : 0.0f ) + ( has_latency ? latency : 0.0f ) + tick;
		return std::clamp( total, tick, blockbot_tuning::k_max_lead_time );
	}

	// Lead time the blockbot should use: client interpolation (the same
	// get_interp_amount the lag-comp code uses) + net-channel latency + one
	// tick. Defined in impl/blockbot_prediction.cpp (engine calls).
	[[nodiscard]] float blockbot_lead_time( );

} // namespace features::movement::detail
