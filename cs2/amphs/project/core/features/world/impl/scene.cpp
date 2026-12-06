#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include <cctype>
#include <cstring>
#include <map>
#include "../world.hpp"
#include "../sky_camera.hpp"
#include "../sky_lightning.hpp"
#include "../time_of_day.hpp"
#include "../exposure.hpp"

namespace features::world {

	namespace {
		constexpr std::array skybox_names {
			"Map default", "Vertigo", "Mirage", "Dust 2", "Nuke", "Anubis",
			"Overpass", "Train", "Aztec", "Italy", "Office", "Cloudy",
			"Rain Night", "Daylight", "Jungle", "Sunset"
		};

		constexpr std::array skybox_paths {
			"",
			"materials/skybox/sky_de_vertigo_exr_c70a3937.vtex",
			"materials/skybox/sky_de_mirage_exr_71e5f2a1.vtex",
			"materials/skybox/sky_de_dust2_exr_908a35ba.vtex",
			"materials/skybox/sky_de_nuke_exr_f04e84b2.vtex",
			"materials/skybox/sky_de_annubis_exr_2c5e0b53.vtex",
			"materials/skybox/sky_de_overpass_01_exr_f8534391.vtex",
			"materials/skybox/sky_de_train03_exr_4fdb8a38.vtex",
			"materials/skybox/sky_hr_aztec_02_exr_f84f8de9.vtex",
			"materials/skybox/cs_italy_s2_skybox_sunset_2_exr_e56cedf6.vtex",
			"materials/skybox/sky_cs_office_45_0_exr_d0152542.vtex",
			"materials/skybox/sky_csgo_cloudy01_cube_pfm_f9a0b177.vtex",
			"materials/skybox/sky_rain_night_01_exr_8d775aee.vtex",
			"materials/skybox/sky_cs15_daylight01_hdr_cube_pfm_a4b050d1.vtex",
			"materials/skybox/jungle_cube_pfm_bc16d813.vtex",
			"materials/skybox/tests/src/lightingtest_sky_sunset_light_exr_f7b19a45.vtex"
		};
		static_assert (skybox_names.size () == skybox_paths.size ());

		// Mais ceus que vem no pak01 de todo mundo (os scene presets caem neles
		// quando o usuario nao tem ceu custom). Ficam DEPOIS dos custom na lista:
		// o indice salvo dos ceus custom nao muda.
		constexpr std::array extra_skybox_names {
			"Overcast", "Rush Cloudy", "Inferno", "Convoy"
		};

		constexpr std::array extra_skybox_paths {
			"materials/skybox/sky_overcast_01_exr_da4019b1.vtex",
			"materials/skybox/rush_cloudy_01a_exr_ae2e17c0.vtex",
			"materials/skybox/test/s2_de_inferno_sky01_exr_94895b8b.vtex",
			"materials/skybox/convoy_sky_001_exr_cd9c7418.vtex"
		};
		static_assert (extra_skybox_names.size () == extra_skybox_paths.size ());

		namespace shader_hash {
			// Source 2's case-insensitive Murmur2 shader parameter hashes.
			constexpr std::uint32_t wind_direction{ 0x2A416C12 };
			constexpr std::uint32_t wind_strength_frequency{ 0xEB0D997E };
			constexpr std::uint32_t rain_exposure_to_sky{ 0x374C1B3C };
			constexpr std::uint32_t rain_timer{ 0x2DBEE393 };
			constexpr std::uint32_t rain_wetness{ 0x0F592812 };
			constexpr std::uint32_t gradient_fog{ 0x4B01FF63 };
			constexpr std::uint32_t gradient_fog_2{ 0x0AA49C2A };
			constexpr std::uint32_t gradient_fog_3{ 0xFBF6448D };
			constexpr std::uint32_t enable_gradient_fog{ 0x6E0FAD7E };
		}

		[[nodiscard]] bool safe_material_name_impl (std::uintptr_t material, char* out, std::size_t out_size) noexcept {
			if (!material || !out || !out_size) {
				return false;
			}

			__try {
				const auto name = memory::call_vfunc<const char*> (material, 0);
				if (!name) {
					return false;
				}

				// guard ASCII do vixy antigo: ponteiro nao-string aqui ja crashou
				// strstr. So o PREFIXO precisa ser estrito (o vixy antigo checava 8
				// bytes) — exigir ASCII no nome inteiro descartava materiais reais
				// com um byte alto no meio, que entao nunca pintavam.
				constexpr std::size_t k_strict_prefix = 16;
				std::size_t i = 0;
				for (; i + 1 < out_size; ++i) {
					const char c = name [i];
					if (!c) {
						break;
					}
					if (i < k_strict_prefix &&
						(static_cast<unsigned char> (c) < 0x20 || static_cast<unsigned char> (c) >= 0x7F)) {
						return false;
					}
					out [i] = c;
				}
				out [i] = 0;
				return i > 0;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		[[nodiscard]] bool safe_material_name (std::uintptr_t material, char* out, std::size_t out_size) noexcept {
			diag::probe_scope probe;
			return safe_material_name_impl (material, out, out_size);
		}

		constexpr std::array cloud_materials
		{
			"materials/effects/clouds_001.vmat"_hash,
			"materials/de_vertigo/vertigo_clouds_001.vmat"_hash,
			"materials/models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_clouds_003.vmat"_hash,
			"materials/models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_clouds_002.vmat"_hash,
			"materials/models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_clouds_001.vmat"_hash
		};

		constexpr std::array sun_materials
		{
			"materials/sun/overlay.vmat"_hash,
			"materials/effects/glows/sun_glow_001.vmat"_hash,
			"materials/effects/glows/sun_001.vmat"_hash,
			"materials/effects/glows/sun_disc_glow_001.vmat"_hash,
			"materials/effects/glows/sun_disc_glow_002.vmat"_hash,
			"materials/effects/glows/sun_disc_glow_003.vmat"_hash,
			"materials/effects/glows/sun_disc_glow_004.vmat"_hash,
			"materials/de_train/hr_train_s2/effects/sun_disc_glow_01_clouded.vmat"_hash
		};

		// Skip-list do World Chams do vixy antigo: nao pinta o que a chams de
		// player/item ja trata, nem sticker/sangue/ceu (o ceu tem toggle
		// proprio). Devolve o token que casou (pro debug log) ou nullptr.
		//
		// "sky" solto era substring de skylight/skyscraper/skybridge/whisky/
		// husky e condenava esses props a nunca pintar (veredito cacheado o
		// mapa inteiro). Agora so as grafias de ceu de verdade. Vidro saiu
		// daqui: virou categoria "glass" (tint por default, replace opcional).
		[[nodiscard]] const char* world_chams_skip_reason (const char* name) noexcept {
			constexpr std::array skip_tokens {
				"sprays", "stickers", "patches", "blood", "weapons",
				"characters/models", "bombsite_", "compmat_", "_ignorez",
				"skybox", "skydome", "/sky_", "/sky/", "_sky_", "3dsky"
			};

			for (const auto* token : skip_tokens) {
				if (std::strstr (name, token)) {
					return token;
				}
			}

			return nullptr;
		}

		// Flags F_* lidas da tabela de parametros do material (mesma tabela e
		// mesmo layout que emit_clone_kv usa: nome em +0x28, valor float em
		// +0x00). Uma vez por material, no classify — nunca no hot path.
		struct material_flags
		{
			bool alpha_test{};
			bool translucent{};
			bool blend_mode{};
			bool additive{};
			bool vertex_paint{};
			bool two_layer{};
			bool decal{};
		};

		[[nodiscard]] material_flags read_material_flags (std::uintptr_t material) {
			material_flags flags{};
			int count{};
			std::uintptr_t table{};
			if (!systems::materials::read_kv_table (material, count, table)) {
				return flags;
			}

			for (auto i = 0; i < count; ++i) {
				const auto entry = table + static_cast<std::uintptr_t> (i) * 0x40;
				char name [96] {};
				if (!systems::materials::read_kv_name (entry, name, sizeof (name))) {
					continue;
				}

				// Flags sao F_*; as duas texturas de camada denunciam blend de
				// duas camadas mesmo sem flag.
				if (std::strncmp (name, "g_tLayer2", 9) == 0 || std::strcmp (name, "g_tBlendMask") == 0) {
					flags.two_layer = true;
					continue;
				}
				if (name [0] != 'F' || name [1] != '_') {
					continue;
				}

				const auto raw = memory::safe_read<float> (entry);
				const auto on = raw && std::isfinite (*raw) && static_cast<int> (*raw) != 0;
				if (!on) {
					continue;
				}

				if (std::strcmp (name, "F_ALPHA_TEST") == 0) flags.alpha_test = true;
				else if (std::strcmp (name, "F_TRANSLUCENT") == 0) flags.translucent = true;
				else if (std::strcmp (name, "F_BLEND_MODE") == 0) flags.blend_mode = true;
				else if (std::strcmp (name, "F_ADDITIVE_BLEND") == 0) flags.additive = true;
				else if (std::strcmp (name, "F_PAINT_VERTEX_COLORS") == 0) flags.vertex_paint = true;
				else if (std::strcmp (name, "F_DECAL") == 0 || std::strcmp (name, "F_OVERLAY") == 0) flags.decal = true;
			}

			return flags;
		}

		[[nodiscard]] const char* first_token (const char* name, std::span<const char* const> tokens) noexcept {
			for (const auto* token : tokens) {
				if (std::strstr (name, token)) {
					return token;
				}
			}
			return nullptr;
		}

		// Categoria do material pintavel. `why` recebe uma descricao curta
		// (flag ou token) pro debug log. Prioridade: decal > glass > foliage >
		// blend > prop/world — o que quebra mais feio ganha.
		[[nodiscard]] scene::material_category classify_category (
			const char* name, const material_flags& flags, const char*& why) noexcept {
			constexpr std::array decal_tokens { "decal", "overlay", "graffiti", "stencil", "/stains" };
			constexpr std::array glass_tokens { "glass", "water", "window", "liquid", "mirror", "/ice_" };
			constexpr std::array foliage_tokens {
				"foliage", "leaves", "leaf", "tree", "grass", "plant", "vegetation", "ivy", "bush",
				"fern", "palm", "branch", "hedge", "vine", "flower", "shrub", "chainlink",
				"chain_link", "wire", "cable", "netting", "/net_", "grate", "lattice"
			};

			if (flags.decal) { why = "F_DECAL"; return scene::material_category::decal; }
			if (const auto* token = first_token (name, decal_tokens)) { why = token; return scene::material_category::decal; }

			if (flags.translucent || flags.blend_mode || flags.additive) {
				why = flags.translucent ? "F_TRANSLUCENT" : flags.blend_mode ? "F_BLEND_MODE" : "F_ADDITIVE_BLEND";
				return scene::material_category::glass;
			}
			if (const auto* token = first_token (name, glass_tokens)) { why = token; return scene::material_category::glass; }

			if (flags.alpha_test) { why = "F_ALPHA_TEST"; return scene::material_category::foliage; }
			if (const auto* token = first_token (name, foliage_tokens)) { why = token; return scene::material_category::foliage; }

			if (flags.two_layer || flags.vertex_paint) {
				why = flags.two_layer ? "g_tLayer2/g_tBlendMask" : "F_PAINT_VERTEX_COLORS";
				return scene::material_category::blend;
			}
			if (std::strstr (name, "_blend")) { why = "_blend"; return scene::material_category::blend; }

			if (std::strstr (name, "/models/")) { why = "/models/"; return scene::material_category::prop; }
			why = "world";
			return scene::material_category::world;
		}

		// Prop "solto"/penetravel pelo nome do material (ja em minusculas, '/').
		// Estrutura ganha de objeto: "wood_wall" fica opaco. Sem token de objeto
		// = opaco (default conservador: so o que e' claramente caixa/barril/etc).
		[[nodiscard]] bool is_penetrable_prop_name (const char* name) noexcept {
			constexpr std::array structural {
				"wall", "building", "floor", "roof", "tower", "arch", "column", "pillar", "stair", "ground",
				"street", "road", "terrain", "rock", "stone", "cliff", "concrete", "brick", "plaster", "ceiling",
				"trim", "beam", "foundation", "facade", "house", "balcon", "sidewalk", "curb", "tile", "dome",
				"minaret", "mosque", "temple", "bridge", "tunnel", "ledge", "stucco", "stairs", "ramp", "platform",
				"garage", "shop", "store", "market", "apartment", "gate", "window", "glass", "skybox", "ground"
			};
			constexpr std::array loose {
				"crate", "box", "barrel", "pallet", "cardboard", "plywood", "door", "vending", "sign", "fence",
				"tarp", "sack", "bag", "chair", "table", "shelf", "bench", "car", "van", "truck", "bus",
				"dumpster", "trash", "garbage", "container", "tire", "barricade", "scaffold", "ladder", "plank",
				"lumber", "drum", "canister", "cabinet", "locker", "basket", "cart", "bucket", "sheet", "panel",
				"tank", "pipe", "generator", "aircon", "ac_unit", "radiator", "boiler", "stall", "awning",
				"umbrella", "cover", "cloth", "wood", "metal_thin", "sheetmetal", "corrugated", "shutter", "vent",
				"booth", "kiosk", "machine", "fridge", "freezer", "oven", "stove", "washer", "sofa", "couch",
				"mattress", "bed", "desk", "counter", "rack", "bin", "pot", "jug", "jar", "bottle", "crates"
			};
			for (const auto* token : structural) {
				if (std::strstr (name, token)) return false;
			}
			for (const auto* token : loose) {
				if (std::strstr (name, token)) return true;
			}
			return false;
		}

		[[nodiscard]] const char* category_name (scene::material_category category) noexcept {
			switch (category) {
			case scene::material_category::world: return "world";
			case scene::material_category::prop: return "prop";
			case scene::material_category::foliage: return "foliage";
			case scene::material_category::glass: return "glass";
			case scene::material_category::decal: return "decal";
			case scene::material_category::blend: return "blend";
			}
			return "?";
		}

		// HSV <-> RGB pro hue cycle. h em graus [0,360), s/v em [0,1].
		struct hsv_color { float h{}, s{}, v{}; };

		[[nodiscard]] hsv_color rgb_to_hsv (const xdraw::color& color) noexcept {
			const auto r = color.r / 255.0f, g = color.g / 255.0f, b = color.b / 255.0f;
			const auto max = std::max ({r, g, b});
			const auto min = std::min ({r, g, b});
			const auto delta = max - min;
			hsv_color out {0.0f, max > 0.0f ? delta / max : 0.0f, max};
			if (delta <= 0.0f) {
				return out;
			}
			if (max == r) out.h = 60.0f * std::fmod ((g - b) / delta, 6.0f);
			else if (max == g) out.h = 60.0f * ((b - r) / delta + 2.0f);
			else out.h = 60.0f * ((r - g) / delta + 4.0f);
			if (out.h < 0.0f) out.h += 360.0f;
			return out;
		}

		[[nodiscard]] xdraw::color hsv_to_rgb (float h, float s, float v, std::uint8_t a) noexcept {
			h = std::fmod (h, 360.0f);
			if (h < 0.0f) h += 360.0f;
			const auto c = v * s;
			const auto x = c * (1.0f - std::fabs (std::fmod (h / 60.0f, 2.0f) - 1.0f));
			const auto m = v - c;
			float r{}, g{}, b{};
			switch (static_cast<int> (h / 60.0f) % 6) {
			case 0: r = c; g = x; break;
			case 1: r = x; g = c; break;
			case 2: g = c; b = x; break;
			case 3: g = x; b = c; break;
			case 4: r = x; b = c; break;
			default: r = c; b = x; break;
			}
			const auto to_byte = [] (float value) {
				return static_cast<std::uint8_t> (std::clamp (value * 255.0f + 0.5f, 0.0f, 255.0f));
			};
			return {to_byte (r + m), to_byte (g + m), to_byte (b + m), a};
		}

		[[nodiscard]] double hue_cycle_seconds () noexcept {
			return std::chrono::duration<double> (
				std::chrono::steady_clock::now ().time_since_epoch ()).count ();
		}

		[[nodiscard]] std::filesystem::path find_skybox_directory () {
			std::array<wchar_t, 32768> module_path {};
			const auto length = static_cast<DWORD>( manual_resolver::module_file_name (
				manual_resolver::get_exe_module (), module_path.data (), module_path.size ()));
			if (!length || length >= module_path.size ()) {
				return {};
			}

			std::filesystem::path root {module_path.data (), module_path.data () + length};
			std::error_code error;
			for (auto depth = 0; depth < 6 && root.has_parent_path (); ++depth) {
				root = root.parent_path ();
				const auto candidate = root / L"game" / L"csgo" / L"materials" / L"skybox";
				if (std::filesystem::is_directory (candidate, error)) {
					return candidate;
				}
				error.clear ();
			}

			return {};
		}

		[[nodiscard]] std::string prettify_skybox_name (std::string name) {
			constexpr std::array prefixes {
				"sky_de_", "sky_hr_", "sky_cs15_", "sky_cs_", "sky_csgo_", "sky_", "cs_"
			};
			for (const auto* prefix : prefixes) {
				const auto length = std::strlen (prefix);
				if (name.size () > length && name.compare (0, length, prefix) == 0) {
					name.erase (0, length);
					break;
				}
			}

			auto capitalize = true;
			for (auto& character : name) {
				if (character == '_') {
					character = ' ';
					capitalize = true;
					continue;
				}

				const auto value = static_cast<unsigned char> (character);
				character = static_cast<char> (capitalize ? std::toupper (value) : std::tolower (value));
				capitalize = false;
			}

			return name;
		}

		// CSceneLightObject light frame, as reverse engineered for the amphs sun
		// direction feature: position (direction scaled out to the sun), the
		// normalized direction towards the sun, and the frame's up axis.
		constexpr std::size_t k_sun_position_offset {0x178};
		constexpr std::size_t k_sun_direction_offset {0x184};
		constexpr std::size_t k_sun_up_offset {0x190};
		constexpr float k_sun_distance {2000000.0f};
		constexpr float k_sun_height_min {5.0f};
		constexpr float k_sun_height_max {89.0f};

		[[nodiscard]] std::optional<std::array<float, 9>> read_sun_frame (std::uintptr_t object) {
			return memory::safe_read<std::array<float, 9>> (object + k_sun_position_offset);
		}

		// The offsets above were validated on an older scenesystem build, so the
		// layout is re-checked against the values already in the object before the
		// first write: direction and up must be a perpendicular pair of unit
		// vectors, and position must run along direction. If a game update shifts
		// the struct these invariants stop holding and the feature simply does
		// nothing instead of corrupting the light.
		// Nightmode (porte neverwin, RE 2026-10-28): tudo MULTIPLICA a cor que o
		// motor ja calculou (records agregados, cor da primitiva, tint do ceu),
		// em vez de trocar por cor chapada — o mapa mantem a variacao propria.
		// Ceu/nuvens/sol sem "custom skies": valores fixos do neverwin.
		constexpr std::array<float, 3> k_night_sky {0.5373f, 0.5412f, 0.5686f};
		constexpr std::array<float, 3> k_night_clouds {0.4706f, 0.4824f, 0.5059f};

		[[nodiscard]] bool nightmode_on () {
			return settings::g_world.m_scene.nightmode.value;
		}

		[[nodiscard]] std::array<float, 3> nightmode_mul () {
			const auto c = settings::g_world.m_scene.nightmode_color.value.to_float ();
			return {c [0], c [1], c [2]};
		}

		[[nodiscard]] std::array<float, 3> rgb_mul (xdraw::color c) {
			const auto f = c.to_float ();
			return {f [0], f [1], f [2]};
		}

		[[nodiscard]] bool is_sun_light_frame (const std::array<float, 9>& frame) {
			if (!std::ranges::all_of (frame, [] (const float value) { return std::isfinite (value); })) {
				return false;
			}

			const math::vector3 position {frame [0], frame [1], frame [2]};
			const math::vector3 direction {frame [3], frame [4], frame [5]};
			const math::vector3 up {frame [6], frame [7], frame [8]};

			constexpr auto tolerance {0.03f};
			if (std::fabs (direction.length () - 1.0f) > tolerance
				|| std::fabs (up.length () - 1.0f) > tolerance) {
				return false;
			}

			if (std::fabs (direction.x * up.x + direction.y * up.y + direction.z * up.z) > tolerance) {
				return false;
			}

			const auto distance = position.length ();
			if (!std::isfinite (distance) || distance < 1000.0f) {
				return false;
			}

			const math::vector3 position_dir {
				position.x / distance, position.y / distance, position.z / distance};
			const auto alignment = position_dir.x * direction.x
				+ position_dir.y * direction.y + position_dir.z * direction.z;

			return std::fabs (alignment - 1.0f) <= tolerance;
		}

		// Frame de flipbook: "<set>_f<NN>" com sufixo opcional do compilador
		// ("anim_storm_f07_jpg_3bc1dd78" -> set "anim_storm", frame 7).
		struct anim_frame_name
		{
			std::string set_name;
			int frame_number{};
		};

		[[nodiscard]] std::optional<anim_frame_name> parse_anim_frame (std::string_view base) {
			// Varre as ocorrencias de "_f" da direita para a esquerda e aceita a
			// PRIMEIRA que valida por inteiro.
			//
			// Antes olhava so o rfind e desistia se ele nao validasse. O
			// resourcecompiler produz "<set>_f042_png_<hash>", e quando o hash
			// comeca com 'f' o "_f" do sufixo ganha do rfind: o parser le "3" de
			// "_f3a2b1c9", encontra 'a' logo depois e rejeita o arquivo inteiro.
			// Como o hash e hexadecimal, isso acerta ~1 em cada 16 quadros — na
			// pasta instalada eram 63 de 1000 sumindo da animacao sem aviso
			// nenhum, em TODOS os sets. O sintoma era animacao picotada, que
			// parecia problema de fps ou de stride.
			for (auto marker = base.rfind ("_f");
				 marker != std::string_view::npos && marker != 0;
				 marker = base.rfind ("_f", marker - 1)) {

				auto cursor = marker + 2;
				auto number = 0;
				auto digits = 0;
				for (; cursor < base.size () && std::isdigit (static_cast<unsigned char> (base [cursor])); ++cursor) {
					number = number * 10 + (base [cursor] - '0');
					++digits;
				}

				// Depois dos digitos so pode vir o fim ou o sufixo
				// "_<ext>_<hash>" do compilador.
				if (digits && digits <= 4 &&
					(cursor == base.size () || base [cursor] == '_')) {
					return anim_frame_name {std::string {base.substr (0, marker)}, number};
				}
			}

			return std::nullopt;
		}

		[[nodiscard]] std::string prettify_anim_set_name (std::string name) {
			if (name.starts_with ("anim_")) {
				name.erase (0, 5);
			}
			auto capitalize = true;
			for (auto& character : name) {
				if (character == '_') {
					character = ' ';
					capitalize = true;
					continue;
				}
				const auto value = static_cast<unsigned char> (character);
				character = static_cast<char> (capitalize ? std::toupper (value) : std::tolower (value));
				capitalize = false;
			}
			return name;
		}

		// Cache direto-mapeado por thread na frente do mapa compartilhado de
		// vereditos. Os DrawArray rodam em varias worker threads do render e
		// ANTES batiam todas no mesmo shared_mutex uma vez por primitiva — com o
		// ceu custom ligado o loop passa a rodar todo frame, e essa contencao
		// virava queda de fps. Invalidado por geracao no level shutdown.
		//
		// tls_var, NAO thread_local: TLS estatico do PE nao e alocado em DLL
		// manual-mapped (ver utilities/tls.hpp) — o primeiro acesso le o slot do
		// EXE e da AV. Foi exatamente isso que crashou ao ligar o ceu animado.
		// O veredito e guardado como uint8_t porque material_verdict e privado.
		struct verdict_slot
		{
			std::uintptr_t material{};
			std::uint32_t generation{};
			std::uint8_t verdict{};
		};

		constexpr std::size_t k_verdict_slots {256};

		// Zero-init: material 0 nunca e classificado (o chamador filtra) e a
		// geracao comeca em 1, entao um slot virgem jamais casa.
		utilities::tls_var<std::array<verdict_slot, k_verdict_slots>> g_verdict_cache{};

		[[nodiscard]] bool is_safe_sky_texture_path (std::string_view path) {
			if (path.empty () || path.size () > 512 || !path.ends_with (".vtex")) {
				return false;
			}

			return std::ranges::none_of (path, [] (const unsigned char character) {
				return character < 0x20 || character == '"' || character == '\'';
			});
		}

	} // namespace

	void scene::discover_skyboxes () {
		this->m_skyboxes.clear ();
		this->m_skyboxes.reserve (skybox_paths.size () + 16);
		for (auto index = std::size_t {}; index < skybox_paths.size (); ++index) {
			this->m_skyboxes.push_back ({skybox_names [index], skybox_paths [index]});
		}

		// Ceus extras do pak01 sempre no FIM (depois dos custom), sem duplicar.
		const auto append_extras = [this] () {
			for (auto index = std::size_t {}; index < extra_skybox_paths.size (); ++index) {
				const std::string_view path {extra_skybox_paths [index]};
				if (std::ranges::none_of (this->m_skyboxes, [path] (const skybox_entry& entry) {
						return entry.resource_path == path;
					})) {
					this->m_skyboxes.push_back ({extra_skybox_names [index], std::string {path}});
				}
			}
		};

		const auto directory = find_skybox_directory ();
		if (directory.empty ()) {
			append_extras ();
			return;
		}

		std::vector<skybox_entry> custom_skyboxes;
		std::error_code error;
		for (const auto& file : std::filesystem::directory_iterator (
			directory, std::filesystem::directory_options::skip_permission_denied, error)) {
			if (error) {
				break;
			}
			if (!file.is_regular_file (error)) {
				continue;
			}

			const auto filename = file.path ().filename ().string ();
			if (filename.size () < 8 || !filename.ends_with (".vtex_c")) {
				continue;
			}

			const auto base = filename.substr (0, filename.size () - 7);
			auto lower = base;
			std::ranges::transform (lower, lower.begin (), [] (const unsigned char character) {
				return static_cast<char> (std::tolower (character));
			});
			if (lower.contains ("_fog") || lower.contains ("_lighting") || lower.contains ("_v1")) {
				continue;
			}

			auto resource_path = std::string {"materials/skybox/"} + base + ".vtex";
			const auto duplicate = [&resource_path] (const skybox_entry& entry) {
				return entry.resource_path == resource_path;
			};
			if (std::ranges::any_of (this->m_skyboxes, duplicate) ||
				std::ranges::any_of (custom_skyboxes, duplicate)) {
				continue;
			}

			custom_skyboxes.push_back ({prettify_skybox_name (base), std::move (resource_path)});
		}

		std::ranges::sort (custom_skyboxes, {}, &skybox_entry::display_name);
		this->m_skyboxes.insert (
			this->m_skyboxes.end (),
			std::make_move_iterator (custom_skyboxes.begin ()),
			std::make_move_iterator (custom_skyboxes.end ()));
		append_extras ();

		this->discover_anim_skyboxes (directory / L"anim");
	}

	void scene::discover_anim_skyboxes (const std::filesystem::path& directory) {
		this->m_anim_skyboxes.clear ();

		std::error_code error;
		if (!std::filesystem::is_directory (directory, error)) {
			return;
		}

		struct frame_file
		{
			int number{};
			std::string resource_path;
		};
		std::map<std::string, std::vector<frame_file>> sets;

		for (const auto& file : std::filesystem::directory_iterator (
			directory, std::filesystem::directory_options::skip_permission_denied, error)) {
			if (error) {
				break;
			}
			if (!file.is_regular_file (error)) {
				continue;
			}

			const auto filename = file.path ().filename ().string ();
			if (filename.size () < 8 || !filename.ends_with (".vtex_c")) {
				continue;
			}

			const auto base = filename.substr (0, filename.size () - 7);
			const auto parsed = parse_anim_frame (base);
			if (!parsed) {
				continue;
			}

			sets [parsed->set_name].push_back (
				{parsed->frame_number, std::string {"materials/skybox/anim/"} + base + ".vtex"});
		}

		for (auto& [set_name, frames] : sets) {
			if (frames.size () < 2) {
				continue;
			}

			std::ranges::sort (frames, {}, &frame_file::number);

			anim_skybox_entry entry;
			entry.display_name = prettify_anim_set_name (set_name);
			entry.camera_follow = sky_camera::follows_camera (set_name);
			entry.frame_paths.reserve (frames.size ());
			for (auto& frame : frames) {
				entry.frame_paths.push_back (std::move (frame.resource_path));
			}
			this->m_anim_skyboxes.push_back (std::move (entry));
		}
		// Append the new built-in set so old profiles' numeric sky indices stay valid.
		std::stable_partition(this->m_anim_skyboxes.begin(), this->m_anim_skyboxes.end(),
			[](const anim_skybox_entry& entry) { return entry.display_name != "Aurora Borealis"; });
	}

	void scene::reset_skybox_state () {
		this->m_animated_sky_material.store (0, std::memory_order_release);
		this->m_camera_follow_material.store (0, std::memory_order_release);
		this->m_custom_sky_material.store (0, std::memory_order_release);
		this->m_loaded_skybox_index = -1;
	}

	// Pre-requisitos do get_skybox_material. Checados ANTES de mexer no cursor
	// de preload: sem isto, um tick que roda cedo demais (patterns/resource
	// system ainda nao resolvidos) gravaria 0 em frame_materials e avancaria o
	// cursor, cacheando a falha pra sempre — o set nunca mais carregaria.
	bool scene::skybox_loader_ready () {
		return addresses::globals::resource_system
			&& PATTERN (patterns::init_particle_path_buffer)
			&& PATTERN (patterns::resource_system_precache);
	}

	int scene::anim_stride () {
		// Memory is no longer a user control. Ignore legacy profile stride so
		// an invisible old value cannot keep skipping animation frames.
		return 1;
	}

	bool scene::advance_anim_preload (int set_index) {
		if (!skybox_loader_ready ()) {
			return false;
		}

		auto& set = this->m_anim_skyboxes [set_index];
		const auto stride = anim_stride ();

		// Trocar o stride muda QUAIS quadros existem em memoria, entao o preload
		// recomeca — senao a reproducao pediria um slot nunca carregado.
		if (this->m_anim_preload_set_index != set_index ||
			this->m_anim_preload_stride != stride ||
			set.frame_materials.size () != set.frame_paths.size ()) {
			this->m_anim_preload_set_index = set_index;
			this->m_anim_preload_stride = stride;
			this->m_anim_preload_next_frame = 0;
			this->m_anim_preload_loaded = 0;
			this->m_anim_preload_start = std::chrono::steady_clock::now ();
			this->m_anim_preload_work_ms = 0.0;
			this->m_anim_preload_peak_ms = 0.0;
			this->m_anim_preload_slow_calls = 0;
			this->m_anim_preload_failed = 0;
			set.frame_materials.assign (set.frame_paths.size (), std::uintptr_t {});
		}

		if (this->m_anim_preload_next_frame >= set.frame_paths.size ()) {
			return true;
		}

		// Orcamento por tick com relogio DE VERDADE. Antes era GetTickCount64,
		// cuja resolucao e ~15.6 ms: o contador nao se movia dentro do loop,
		// entao o "teto de 4 ms" so parava quando o tick saltava — na pratica
		// ~15 ms por chamada. Como o preload ainda era chamado duas vezes por
		// tick, dava ~31 ms, quase o dobro do frame a 60 fps. Era a travada de
		// 3-4 s ao ligar o ceu.
		constexpr auto k_preload_budget = std::chrono::milliseconds {2};
		const auto deadline = std::chrono::steady_clock::now () + k_preload_budget;

		auto loaded = 0;
		do {
			const auto index = this->m_anim_preload_next_frame;
			const auto load_start = std::chrono::steady_clock::now ();
			set.frame_materials [index] =
				this->get_skybox_material (set.frame_paths [index].c_str ());
			const auto load_ms = std::chrono::duration<double, std::milli> (
				std::chrono::steady_clock::now () - load_start).count ();
			this->m_anim_preload_work_ms += load_ms;
			this->m_anim_preload_peak_ms = std::max (this->m_anim_preload_peak_ms, load_ms);
			if (!set.frame_materials [index]) {
				++this->m_anim_preload_failed;
			}
			// The deadline cannot interrupt a synchronous engine resource load.
			// Bound diagnostic output even if every texture exceeds the budget.
			if (load_ms > 2.0 && ++this->m_anim_preload_slow_calls <= 3) {
				logging::console::print (
					xs ("[perf] skybox '{}' frame {} synchronous_load_ms={:.2f} budget_ms=2"),
					set.display_name, index, load_ms);
			}
			++loaded;
			// Avanca DE STRIDE EM STRIDE: os frames pulados nunca sao criados,
			// que e de onde vem a economia de VRAM.
			this->m_anim_preload_next_frame += static_cast<std::size_t> (stride);
		} while (this->m_anim_preload_next_frame < set.frame_paths.size () &&
			std::chrono::steady_clock::now () < deadline);

		this->m_anim_preload_loaded += loaded;

		const auto complete = this->m_anim_preload_next_frame >= set.frame_paths.size ();
		if (complete && this->m_anim_preload_loaded > 0) {
			// Uma linha por set carregado: sem isto o unico jeito de saber o
			// custo real do preload era sentir o stutter.
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds> (
				std::chrono::steady_clock::now () - this->m_anim_preload_start).count ();
			logging::console::print (
				xs ("[skybox] set '{}' pronto: {} frames (stride {}) wall_ms={} load_total_ms={:.2f} load_peak_ms={:.2f} over_budget={} failed={}"),
				set.display_name, this->m_anim_preload_loaded, stride, elapsed,
				this->m_anim_preload_work_ms, this->m_anim_preload_peak_ms,
				this->m_anim_preload_slow_calls, this->m_anim_preload_failed);
			this->m_anim_preload_loaded = 0;
		}

		return complete;
	}

	// Consulta PURA: nao carrega nada. O avanco do preload acontece so no
	// warm_skybox_cache, que roda todo tick sem gate — chamar advance nos dois
	// lugares dobrava o orcamento por tick.
	bool scene::anim_preload_complete (int set_index) const {
		if (this->m_anim_preload_set_index != set_index ||
			this->m_anim_preload_stride != anim_stride ()) {
			return false;
		}

		const auto& set = this->m_anim_skyboxes [set_index];
		return set.frame_materials.size () == set.frame_paths.size ()
			&& this->m_anim_preload_next_frame >= set.frame_paths.size ();
	}

	// Carrega a textura do ceu selecionado SEM aplica-la. Existe pra tirar o
	// custo do caminho critico: um cubemap 2048 BC6H dos ceus custom pesa ~32 MB
	// e o precache dele e sincrono — rodando so no primeiro frame vivo, o freeze
	// caia exatamente no spawn.
	//
	// Chamado do frame stage SEM gate de local, igual ao precache dos custom
	// player models: assim o load acontece ainda no menu principal, logo depois
	// de injetar, e entrar no mapa nao paga nada. Mesma arquitetura, mesma razao.
	void scene::warm_skybox_cache () {
		// Engine ainda subindo logo apos a injecao: precachear aqui e pedir
		// crash. Mesmo guard de 2s do on_precache_tick dos player models.
		const auto now = GetTickCount64 ();
		if (!this->m_warm_first_tick) {
			this->m_warm_first_tick = now;
			return;
		}
		if (now - this->m_warm_first_tick < 2000 || !skybox_loader_ready ()) {
			return;
		}

		const auto& config = settings::g_world.m_scene.skybox;

		if (config.animated_skybox.value && !this->m_anim_skyboxes.empty ()) {
			(void) this->advance_anim_preload (std::clamp (
				config.selected_anim_skybox.value, 0,
				static_cast<int> (this->m_anim_skyboxes.size ()) - 1));
			return;
		}

		if (!config.custom_skybox.value || this->m_skyboxes.empty ()) {
			return;
		}

		const auto idx = std::clamp (
			config.selected_skybox.value, 0, static_cast<int> (this->m_skyboxes.size ()) - 1);
		(void) this->get_skybox_material (this->m_skyboxes [idx].resource_path.c_str ());
	}

	void scene::on_frame_stage_notify () {
		// Antes do gate de vivo: morto/espectando o ciclo segue andando.
		time_of_day::update ();
		this->props_tick ();
		// Trava de exposicao: segue a camera (view pawn), entao vale espectando.
		exposure::on_frame_stage ();

		const auto local = systems::g_local.get ();

		if (!local.pawn || !local.is_alive) {
			// O aquecimento roda no call site sem gate (frame stage), entao aqui
			// so precisa soltar o ceu aplicado.
			this->reset_skybox_state ();
			return;
		}

		const auto& config = settings::g_world.m_scene.skybox;

		// Flipbook animado tem prioridade sobre o skybox estatico: o frame
		// corrente vira o material custom e o hook de draw troca como sempre.
		// Cada frame e carregado uma vez (cache em m_skybox_materials); o
		// primeiro loop paga o preload de forma amortizada, depois e so troca
		// de ponteiro.
		if (config.animated_skybox.value && !this->m_anim_skyboxes.empty ()) {
			const auto set_index = std::clamp (
				config.selected_anim_skybox.value, 0,
				static_cast<int> (this->m_anim_skyboxes.size ()) - 1);
			auto& set = this->m_anim_skyboxes [set_index];

			// Consulta, nao avanca: quem carrega e o warm_skybox_cache.
			const auto complete = this->anim_preload_complete (set_index);

			// O preload pode nem ter COMECADO: se o resource system / patterns
			// ainda nao resolveram, advance_anim_preload sai antes de dimensionar
			// frame_materials e o vetor fica vazio. Indexar aqui era o crash ao
			// clicar em "animated skybox" (.front() em vector vazio). Sem
			// material, o ceu do mapa segue — que era o comportamento antigo
			// quando o loader nao estava pronto.
			if (set.frame_materials.empty ()) {
				this->m_animated_sky_material.store (0, std::memory_order_release);
				this->m_camera_follow_material.store (0, std::memory_order_release);
				this->m_custom_sky_material.store (0, std::memory_order_release);
				this->m_loaded_skybox_index = -1;
				return;
			}

			// Enquanto o set nao esta inteiro em memoria, CONGELA no primeiro
			// frame ja carregado. Antes disso a animacao ja rodava pelo relogio
			// e pedia frames fora do preload, cada um virando um precache
			// sincrono no meio do frame — era esse o lag ao ligar em partida.
			if (!complete) {
				this->m_animated_sky_material.store (set.frame_materials.front (), std::memory_order_release);
				this->m_camera_follow_material.store (
					set.camera_follow ? set.frame_materials.front () : 0, std::memory_order_release);
				this->m_custom_sky_material.store (
					set.frame_materials.front (), std::memory_order_release);
				this->m_loaded_skybox_index = -1;
				return;
			}

			// Usa o stride com que o preload REALMENTE rodou, nao o do config: o
			// menu roda noutra thread e mover o slider entre as duas leituras
			// pediria um slot que nunca foi carregado.
			const auto stride = std::max (this->m_anim_preload_stride, 1);
			// Quantos frames existem de fato em memoria com este stride.
			const auto slots = (set.frame_paths.size () + stride - 1) / stride;

			// O fps e dividido pelo stride: cada quadro carregado fica em tela
			// `stride` vezes mais tempo, entao a duracao do ciclo e a velocidade
			// aparente do movimento ficam iguais — perde-se so a suavidade.
			const auto fps = std::clamp (config.anim_skybox_fps.value, 1.0f, 60.0f)
				/ static_cast<float> (stride);
			const auto tick = static_cast<std::size_t> (
				static_cast<double> (GetTickCount64 ()) * fps / 1000.0);

			std::size_t slot{};
			if (config.anim_skybox_pingpong.value && slots > 1) {
				// 0,1,..,N-1,N-2,..,1 — os extremos NAO repetem, senao o
				// movimento trava um quadro a cada ponta.
				const auto period = slots * 2 - 2;
				const auto phase = tick % period;
				slot = phase < slots ? phase : period - phase;
			} else {
				slot = slots ? tick % slots : 0;
			}

			// Steady state: indice de array. Sem hash, sem std::string temporaria
			// por frame, sem chamada de load. Bound explicito: qualquer
			// descompasso entre preload e reproducao vira "sem ceu custom" em
			// vez de leitura fora do vetor.
			const auto frame = slot * static_cast<std::size_t> (stride);
			this->m_animated_sky_material.store (
				frame < set.frame_materials.size () ? set.frame_materials [frame] : 0,
				std::memory_order_release);
			this->m_camera_follow_material.store (
				set.camera_follow && frame < set.frame_materials.size () ? set.frame_materials [frame] : 0,
				std::memory_order_release);
			this->m_custom_sky_material.store (
				frame < set.frame_materials.size () ? set.frame_materials [frame] : 0,
				std::memory_order_release);
			this->m_loaded_skybox_index = -1;
			return;
		}

		// Sair do modo animado: reseta o cursor de preload pra pegar do zero na
		// proxima vez que ligar.
		this->m_anim_preload_set_index = -1;
		this->m_anim_preload_next_frame = 0;
		this->m_animated_sky_material.store (0, std::memory_order_release);
		this->m_camera_follow_material.store (0, std::memory_order_release);

		if (!config.custom_skybox || this->m_skyboxes.empty ()) {
			this->reset_skybox_state ();
			return;
		}

		const auto idx = std::clamp (config.selected_skybox.value, 0, static_cast<int>(this->m_skyboxes.size ()) - 1);
		if (idx != this->m_loaded_skybox_index) {
			this->load_skybox_material (this->m_skyboxes [idx].resource_path.c_str ());
			// So marca como carregado se deu certo — antes, uma falha transiente
			// (loader ainda nao pronto) fixava o indice e o ceu nunca mais era
			// tentado ate trocar de selecao.
			if (this->m_custom_sky_material.load (std::memory_order_acquire)) {
				this->m_loaded_skybox_index = idx;
			}
		}
	}

	scene::sky_camera_state scene::on_sky_camera_pre (std::uintptr_t mesh_array, int mesh_count, std::uintptr_t draw_target) {
		const auto& config = settings::g_world.m_scene.skybox;
		const auto material = this->m_custom_sky_material.load (std::memory_order_acquire);
		if (!mesh_array || mesh_count <= 0 || mesh_count > 4096 || !material
			|| !config.animated_skybox.value
			|| this->m_animated_sky_material.load (std::memory_order_acquire) != material
			|| !systems::g_local.get ().pawn) return {};
		const auto follows_camera = this->m_camera_follow_material.load (std::memory_order_acquire) == material;
		const auto scale = config.anim_skybox_scale.value;
		const auto rotation_x = config.anim_skybox_rotation_x.value;
		const auto rotation_y = config.anim_skybox_rotation_y.value;
		const auto rotation_z = config.anim_skybox_rotation_z.value;
		if (!follows_camera && scale == 1.0f && rotation_x == 0.0f && rotation_y == 0.0f && rotation_z == 0.0f) return {};

		// Validated against scenesystem.dll 2026-09-22. Fail closed if a game
		// update changes the descriptor layout: the frame load must use +0x30.
		// The hook owns the address resolved BEFORE installation. PATTERN at
		// this call site would scan for the now-overwritten entry bytes and
		// permanently cache zero on the first render (observed in the live log).
		const auto instruction = draw_target ? memory::safe_read<std::array<std::uint8_t, 4>> (draw_target + sky_camera::descriptor_frame_load) : std::nullopt;
		if (!instruction || *instruction != std::array<std::uint8_t, 4>{0x48,0x8D,0x4F,0x30}) return {};
		const auto descriptor = memory::safe_read<std::uintptr_t> (
			mesh_array + static_cast<std::size_t> (mesh_count) * 0x70 - 0x58);
		if (!descriptor || !*descriptor) return {};
		const auto original = memory::safe_read<sky_camera::frame> (*descriptor + 0x30);
		if (!original) return {};
		auto base = *original;
		if (follows_camera) {
			// Only camera-follow sets need a current projection snapshot.
			if (!systems::g_view.has_camera () || !addresses::globals::view_matrix) return {};
			const auto matrix = memory::safe_read<math::matrix4x4> (addresses::globals::view_matrix);
			if (!matrix) return {};
			sky_camera::view_matrix view {};
			for (int row=0;row<4;++row) for (int col=0;col<4;++col) view[row*4+col]=(*matrix)[row][col];
			const auto camera = sky_camera::make_frame (view, base);
			if (!camera) return {};
			base = *camera;
		}
		const auto replacement = sky_camera::adjust_frame (base, scale, rotation_x, rotation_y, rotation_z);
		if (!replacement || !memory::safe_write (*descriptor + 0x30, *replacement)) return {};
		return {*descriptor, *original};
	}

	void scene::on_sky_camera_post (const sky_camera_state& state) {
		if (state.descriptor) (void) memory::safe_write (state.descriptor + 0x30, state.original);
	}

	void scene::on_draw_skybox_array_pre (std::uintptr_t mesh_array, int mesh_count) {
		this->m_active_material_binding = 0;
		this->m_active_original_material = 0;
		this->m_active_skybox_descriptor = 0;
		this->m_active_sky_tinted = false;

		if (!mesh_array || mesh_count <= 0 || mesh_count > 4096 || !systems::g_local.get ().pawn) {
			return;
		}

		const auto& config = settings::g_world.m_scene.skybox;
		// (sky chams NAO passa por aqui: trocar este binding por um cham csgo_*
		// nao desenha nada — o mesh do ceu so serve pro sky.vfx. Ver sky_dome.)
		const auto sky_material = this->m_custom_sky_material.load (std::memory_order_acquire);
		const auto replace_material =
			(config.custom_skybox.value || config.animated_skybox.value) && sky_material;
		const auto& weather = settings::g_world.m_weather;
		const auto flash = sky_lightning::current(weather.lightning.value,
			sky_lightning::frequency_for_interval(weather.lightning_interval.value), weather.lightning_intensity.value);
		const auto tod_on = time_of_day::active ();
		const auto night_sky = nightmode_on () && !config.custom_color.value;
		if (!replace_material && !config.custom_color.value && flash <= 0.0f && !tod_on && !night_sky) {
			return;
		}

		// Current scenesystem sky records use a 0x70-byte stride; the final
		// record stores its descriptor pointer at -0x58.
		const auto skybox_object = memory::safe_read<std::uintptr_t> (
			mesh_array + (static_cast<std::size_t>(mesh_count) * 0x70) - 0x58);
		if (!skybox_object || !*skybox_object) {
			return;
		}
		this->m_active_skybox_descriptor = *skybox_object;

		if (replace_material) {
			const auto material_binding = memory::safe_read<std::uintptr_t> (*skybox_object + 0xD0);
			const auto original_material = material_binding && *material_binding
				? memory::safe_read<std::uintptr_t> (*material_binding)
				: std::nullopt;
			if (original_material && *original_material &&
				memory::safe_write<std::uintptr_t> (*material_binding, sky_material)) {
				this->m_active_material_binding = *material_binding;
				this->m_active_original_material = *original_material;
			}
		}

		// O descriptor+0xE8 multiplica a textura do ceu pelo tint do mapa. Com um
		// ceu custom/animado por baixo, esse tint (verde de train, laranja de
		// italy...) lavava a arte — era por isso que o animado so ficava bom com
		// "skybox color" ligado no branco. Sem o toggle, neutraliza pra (1,1,1),
		// que e exatamente o que ligar o toggle no default fazia.
		if (config.custom_color.value || replace_material || flash > 0.0f || tod_on || night_sky) {
			const auto original_color = memory::safe_read<std::array<float, 3>> (*skybox_object + 0xE8);
			if (!original_color) return;
			std::array<float, 3> replacement = replace_material ? std::array<float, 3>{1.0f, 1.0f, 1.0f} : *original_color;
			// Sky color MULTIPLICA o tint do mapa (neverwin): o gradiente/cor
			// propria do ceu continua por baixo, so puxado pro tom escolhido.
			if (config.custom_color.value) {
				replacement = time_of_day::tint (replacement, rgb_mul (config.skybox_color.value));
			} else if (night_sky) {
				replacement = time_of_day::tint (replacement, k_night_sky);
			}
			if (this->m_active_material_binding && config.animated_skybox.value
				&& this->m_animated_sky_material.load (std::memory_order_acquire) == sky_material) {
				const auto primary = config.anim_skybox_primary_color.value.to_float ();
				const auto intensity = std::isfinite(config.anim_skybox_intensity.value)
					? std::clamp(config.anim_skybox_intensity.value, 0.0f, 5.0f) : 1.0f;
				for (std::size_t i = 0; i < replacement.size (); ++i) replacement [i] *= primary [i] * intensity;
			}

			// Time of day: multiplica o tint final (mapa, skybox color ou
			// ceu custom/animado) — restaurado no post como os outros.
			if (tod_on) {
				replacement = time_of_day::tint (replacement, time_of_day::current ().sky);
			}

			replacement = sky_lightning::tint(replacement, flash);
			if (memory::safe_write (*skybox_object + 0xE8, replacement)) {
				this->m_active_original_sky_color = *original_color;
				this->m_active_sky_tinted = true;
			}
		}
	}

	void scene::on_draw_skybox_array_post () {
		if (this->m_active_material_binding && this->m_active_original_material) {
			(void) memory::safe_write<std::uintptr_t> (
				this->m_active_material_binding, this->m_active_original_material);
		}

		if (this->m_active_sky_tinted && this->m_active_skybox_descriptor) {
			(void) memory::safe_write (
				this->m_active_skybox_descriptor + 0xE8, this->m_active_original_sky_color);
		}

		this->m_active_material_binding = 0;
		this->m_active_original_material = 0;
		this->m_active_skybox_descriptor = 0;
		this->m_active_sky_tinted = false;
	}

	void scene::on_light_scene_object_pre (std::uintptr_t object) const {
		if (!object) {
			return;
		}

		const auto lighting_on = settings::g_world.m_scene.lighting.value;
		if (lighting_on) {
			const auto color = settings::g_world.m_scene.lighting_color.value.to_float ();

			memory::write<float> (object + 0xe4, color [0] * settings::g_world.m_scene.lighting_intensity);
			memory::write<float> (object + 0xe8, color [1] * settings::g_world.m_scene.lighting_intensity);
			memory::write<float> (object + 0xec, color [2] * settings::g_world.m_scene.lighting_intensity);
		}

		// Time of day: so o(s) light_environment (frame de sol validado). Luzes
		// pontuais/spot do mapa ficam intactas — a noite elas "acendem" por
		// contraste. Base = cor do "lighting" se ligado, senao a original.
		// Nightmode sem time of day: sol multiplicado por zero (modulation com
		// preto, igual ao neverwin), pelo mesmo cache/restore do time of day.
		const auto night_sun = nightmode_on () && !time_of_day::active ();
		if (time_of_day::active () || night_sun) {
			const auto frame = read_sun_frame (object);
			if (frame && is_sun_light_frame (*frame)) {
				auto tod = time_of_day::current ();
				if (night_sun) {
					tod = time_of_day::state {};
					tod.sun_light = {0.0f, 0.0f, 0.0f};
				}
				if (lighting_on) {
					const auto color = settings::g_world.m_scene.lighting_color.value.to_float ();
					const float intensity = settings::g_world.m_scene.lighting_intensity;
					const std::array<float, 3> user {color [0] * intensity, color [1] * intensity, color [2] * intensity};
					time_of_day::apply_sun_color (object, &user, tod);
				} else {
					time_of_day::apply_sun_color (object, nullptr, tod);
				}
			}
		} else if (time_of_day::has_sun_color_slots ()) {
			time_of_day::release_sun_color (object);
		}
	}

	void scene::on_light_scene_object_post (std::uintptr_t object) {
		const auto orb_light = settings::g_world.m_scene.skybox.live_orb_drives_light ();
		if (!settings::g_world.m_scene.sun_direction.value && !time_of_day::active () && !orb_light) {
			this->restore_sun_light (object);
		} else if (object) {
			this->patch_sun_light (object);
		}

		// Direcao final do sol (live sky "match map light" poe o astro aqui).
		if (object) {
			if (const auto frame = read_sun_frame (object); frame && is_sun_light_frame (*frame)) {
				for (int i = 0; i < 3; ++i) {
					this->m_sun_dir [i].store ((*frame) [3 + i], std::memory_order_relaxed);
				}
				this->m_sun_dir_ms.store (std::chrono::duration_cast<std::chrono::milliseconds> (
					std::chrono::steady_clock::now ().time_since_epoch ()).count (), std::memory_order_release);
			}
		}
	}

	bool scene::sun_world_dir (float out [3]) const {
		const auto stamp = this->m_sun_dir_ms.load (std::memory_order_acquire);
		const auto now = std::chrono::duration_cast<std::chrono::milliseconds> (
			std::chrono::steady_clock::now ().time_since_epoch ()).count ();
		if (!stamp || now - stamp > 2000) {
			return false;
		}
		for (int i = 0; i < 3; ++i) {
			out [i] = this->m_sun_dir [i].load (std::memory_order_relaxed);
		}
		return std::isfinite (out [0]) && std::isfinite (out [1]) && std::isfinite (out [2]);
	}

	// Rewrites the sun's light frame inside the scene light object. Patched after
	// the engine's own pass so the values are what the light binner picks up on the
	// next frame — the same place the game re-reads every frame.
	void scene::patch_sun_light (std::uintptr_t object) {
		const auto current = read_sun_frame (object);
		if (!current || !is_sun_light_frame (*current)) {
			return;
		}

		const std::scoped_lock lock (this->m_sun_mutex);

		auto slot = std::size_t {};
		auto found = false;
		for (; slot < this->m_sun_light_count; ++slot) {
			if (this->m_sun_lights [slot].object == object) {
				found = true;
				break;
			}
		}

		if (!found) {
			// Only register objects whose frame still matches the untouched layout,
			// so a stale offset can never be "restored" from garbage.
			if (this->m_sun_light_count >= k_max_sun_lights || !is_sun_light_frame (*current)) {
				return;
			}

			slot = this->m_sun_light_count++;
			this->m_sun_lights [slot].object = object;
			this->m_sun_lights [slot].original = *current;
		}
		else if (*current != this->m_sun_lights [slot].patched) {
			// The engine refreshed this live light; forget the earlier baseline.
			this->m_sun_lights [slot].original = *current;
		}

		// Angulo base: o do "sun direction" se ligado; senao (so o time of day
		// ativo) o do proprio mapa, tirado do frame original — a inversa da
		// formula do direction abaixo.
		auto height_deg = settings::g_world.m_scene.sun_height.value;
		auto yaw_deg = settings::g_world.m_scene.sun_yaw.value;
		if (!settings::g_world.m_scene.sun_direction.value) {
			const auto& base = this->m_sun_lights [slot].original;
			height_deg = math::helpers::rad_to_deg (std::asin (std::clamp (base [5], -1.0f, 1.0f)));
			yaw_deg = math::helpers::rad_to_deg (std::atan2 (-base [4], -base [3]));
		}
		// Live sky: astro custom com "move shadows" manda na luz (time of day nao mexe).
		const auto& sky_cfg = settings::g_world.m_scene.skybox;
		if (sky_cfg.live_orb_drives_light ()) {
			height_deg = sky_cfg.live_orb_height.value;
			yaw_deg = sky_cfg.live_orb_direction.value - 180.0f;   // yaw da luz aponta pro mundo
		} else if (time_of_day::active ()) {
			const auto tod = time_of_day::current ();
			const auto base_height = std::clamp (height_deg, k_sun_height_min, k_sun_height_max);
			height_deg = base_height + (tod.sun_pitch - base_height) * tod.weight;
			yaw_deg += tod.sun_yaw_offset;
		}

		const auto pitch = math::helpers::deg_to_rad (
			std::clamp (height_deg, k_sun_height_min, k_sun_height_max));
		const auto yaw = math::helpers::deg_to_rad (yaw_deg);

		const auto cos_pitch = std::cos (pitch);
		const auto sin_pitch = std::sin (pitch);
		const auto cos_yaw = std::cos (yaw);
		const auto sin_yaw = std::sin (yaw);

		// direction points from the world towards the sun; up spans the light frame.
		const math::vector3 direction {-cos_pitch * cos_yaw, -cos_pitch * sin_yaw, sin_pitch};
		const math::vector3 up {sin_pitch * cos_yaw, sin_pitch * sin_yaw, cos_pitch};

		const auto& original = this->m_sun_lights [slot].original;
		auto distance = math::vector3 {original [0], original [1], original [2]}.length ();
		if (!std::isfinite (distance) || distance < 1000.0f) {
			distance = k_sun_distance;
		}

		const math::vector3 position {
			direction.x * distance, direction.y * distance, direction.z * distance};

		(void) memory::safe_write<math::vector3> (object + k_sun_position_offset, position);
		(void) memory::safe_write<math::vector3> (object + k_sun_direction_offset, direction);
		(void) memory::safe_write<math::vector3> (object + k_sun_up_offset, up);
		this->m_sun_lights [slot].patched = {
			position.x, position.y, position.z, direction.x, direction.y, direction.z,
			up.x, up.y, up.z};
	}

	void scene::restore_sun_light (std::uintptr_t object) {
		if (!object) {
			return;
		}
		const std::scoped_lock lock (this->m_sun_mutex);

		for (auto index = std::size_t {}; index < this->m_sun_light_count; ++index) {
			const auto& entry = this->m_sun_lights [index];
			if (entry.object != object) {
				continue;
			}

			// Only the object delivered by the current light callback is live.
			// A readable cached address can belong to a mesh after map teardown.
			const auto current = read_sun_frame (object);
			if (current && *current == entry.patched && is_sun_light_frame (*current)) {
				(void) memory::safe_write (object + k_sun_position_offset, entry.original);
			}
			this->m_sun_lights [index] = this->m_sun_lights [--this->m_sun_light_count];
			this->m_sun_lights [this->m_sun_light_count] = {};
			return;
		}
	}

	void scene::on_level_shutdown () {
		{
			const std::scoped_lock lock (this->m_sun_mutex);
			// Ownership belongs to the engine: discard, never restore stale objects.
			this->m_sun_lights = {};
			this->m_sun_light_count = 0;
		}
		time_of_day::on_level_shutdown ();
		exposure::on_level_shutdown ();
		{
			// aggregates morrem com o mapa: so esquece (nada de escrever neles)
			const std::scoped_lock lock (this->m_frag_mutex);
			this->m_frag_verdicts.clear ();
			this->m_frag_logged.store (false);
		}
		{
			// Materiais do mapa morrem no teardown; ponteiro reciclado com veredito
			// velho pintaria/pularia errado no mapa seguinte.
			const std::unique_lock lock (this->m_material_verdict_mutex);
			this->m_material_verdicts.clear ();
		}

		// Invalida os caches thread-local do classify_material de uma vez.
		this->m_verdict_generation.fetch_add (1, std::memory_order_release);

		// Os materiais de ceu sao criados pelo MESMO systems::materials::load dos
		// clones de chams, e o Source 2 destroi esses materiais junto com o mapa
		// (por isso o clear_clones() no level_shutdown). O cache de ceu nao era
		// limpo: no mapa seguinte um ponteiro reciclado saia daqui e era escrito
		// direto no material binding do skybox -> crash na troca de mapa com ceu
		// custom/animado ligado.
		this->m_skybox_materials.clear ();
		for (auto& set : this->m_anim_skyboxes) {
			std::ranges::fill (set.frame_materials, std::uintptr_t {});
		}
		this->m_anim_preload_set_index = -1;
		this->m_anim_preload_next_frame = 0;
		this->reset_skybox_state ();
	}

	std::optional<scene::material_info> scene::classify_material (std::uintptr_t material) const {
		// Veredito + categoria empacotados num byte pro cache thread-local:
		// bits 0-2 = verdict, bits 3-5 = category.
		// bit 6 = penetravel (transparent props)
		const auto pack_material_info = [] (material_verdict verdict, material_category category, bool penetrable) noexcept {
			return static_cast<std::uint8_t> (
				(static_cast<std::uint8_t> (verdict) & 0x7) | ((static_cast<std::uint8_t> (category) & 0x7) << 3) | (penetrable ? 0x40 : 0));
		};

		const auto generation = this->m_verdict_generation.load (std::memory_order_acquire);
		auto& slot = g_verdict_cache.get () [(material >> 4) & (k_verdict_slots - 1)];
		if (slot.material == material && slot.generation == generation) {
			return material_info {
				static_cast<material_verdict> (slot.verdict & 0x7),
				static_cast<material_category> ((slot.verdict >> 3) & 0x7),
				(slot.verdict & 0x40) != 0};
		}

		{
			const std::shared_lock lock (this->m_material_verdict_mutex);
			if (const auto it = this->m_material_verdicts.find (material);
				it != this->m_material_verdicts.end ()) {
				slot = {material, generation, pack_material_info (it->second.verdict, it->second.category, it->second.penetrable)};
				return it->second;
			}
		}

		// So no build dev (checkbox escondida no ship): config antiga salva com o
		// log ligado nao pode deixar o console logando escondido.
#ifdef DEV
		const auto debug = settings::g_world.m_scene.world_chams_debug.value;
#else
		constexpr bool debug = false;
#endif

		// Debug log com throttle: no maximo 48 linhas a cada 500 ms, somando
		// todas as worker threads. Sem isto o rescan de um mapa inteiro
		// despejaria centenas de linhas num frame so.
		const auto debug_line = [this, debug] (auto&&... args) {
			if (!debug) {
				return;
			}
			const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds> (
				std::chrono::steady_clock::now ().time_since_epoch ()).count ();
			auto window = this->m_debug_window_ms.load (std::memory_order_relaxed);
			if (now_ms - window >= 500) {
				if (this->m_debug_window_ms.compare_exchange_strong (window, now_ms, std::memory_order_relaxed)) {
					this->m_debug_window_lines.store (0, std::memory_order_relaxed);
				}
			}
			if (this->m_debug_window_lines.fetch_add (1, std::memory_order_relaxed) >= 48) {
				return;
			}
			logging::console::print (std::forward<decltype (args)> (args)...);
		};

		char name_buf [256] {};
		if (!safe_material_name (material, name_buf, sizeof (name_buf))) {
			// Falha transiente (material sendo mexido por outra thread): NAO
			// cacheia — cachear um veredito aqui tornaria permanente o que era
			// so um frame ruim. Proximo frame tenta de novo.
			//
			// Caso permanente (material sem nome / nome com byte alto no
			// prefixo): tambem nunca pinta. O log e a unica forma de saber que
			// esses existem; o throttle segura o volume por-frame.
			debug_line (xs ("[wchams] {:x} -> NOT painted: name unreadable (null/non-ascii prefix), retried every frame"), material);
			return std::nullopt;
		}

		// Engine names can use compiled suffixes, backslashes or uppercase. Match
		// exact canonical resource paths, never broad substrings such as "sun".
		for (auto* c = name_buf; *c; ++c) {
			if (*c == '\\') *c = '/';
			else if (*c >= 'A' && *c <= 'Z') *c = static_cast<char>(*c + ('a' - 'A'));
		}
		const std::string_view name{name_buf};
		if (name.ends_with(".vmat_c")) name_buf[name.size() - 2] = 0;
		const auto material_hash = fnv1a::runtime_hash (name_buf);

		material_info info{};
		const char* why = "";
		if (std::ranges::contains (cloud_materials, material_hash)) {
			info.verdict = material_verdict::cloud;
			why = "cloud list";
		} else if (std::ranges::contains (sun_materials, material_hash)) {
			info.verdict = material_verdict::sun;
			why = "sun list";
		} else if (const auto* token = world_chams_skip_reason (name_buf)) {
			info.verdict = material_verdict::skip;
			why = token;
		} else {
			// Flags do material: so aqui, uma vez por material. read_kv_table
			// valida o count (teto 4096) e read_kv_name valida o ponteiro de
			// nome antes de qualquer strcmp.
			const auto flags = read_material_flags (material);
			info.category = classify_category (name_buf, flags, why);
			info.penetrable = info.category == material_category::prop && is_penetrable_prop_name (name_buf);
		}

		{
			const std::unique_lock lock (this->m_material_verdict_mutex);
			// Backstop contra churn de ponteiros num mapa longo; na pratica um
			// mapa tem centenas de materiais, nunca chega perto disto.
			if (this->m_material_verdicts.size () >= 32768) {
				this->m_material_verdicts.clear ();
			}
			this->m_material_verdicts.emplace (material, info);
		}

		slot = {material, generation, pack_material_info (info.verdict, info.category, info.penetrable)};

		// Formato: "[wchams] <nome> -> <destino> (<motivo>)". So o que NAO
		// recebe o replace incondicional: skip/sun/cloud e as categorias que
		// dependem de checkbox. world/prop sao o caso feliz e ficam fora pra
		// nao afogar o console.
		if (debug) {
			switch (info.verdict) {
			case material_verdict::skip:
				debug_line (xs ("[wchams] {} -> NOT painted: skip-list token '{}'"), static_cast<const char*> (name_buf), why);
				break;
			case material_verdict::sun:
			case material_verdict::cloud:
				debug_line (xs ("[wchams] {} -> NOT painted: {} (skybox color owns it)"), static_cast<const char*> (name_buf), why);
				break;
			case material_verdict::paint:
				if (info.category != material_category::world && info.category != material_category::prop) {
					debug_line (xs ("[wchams] {} -> category '{}' ({}): replace only if the category checkbox is on, else tint"),
						static_cast<const char*> (name_buf), category_name (info.category), why);
				}
				break;
			}
		}

		return info;
	}

	void scene::request_material_rescan () {
		{
			const std::unique_lock lock (this->m_material_verdict_mutex);
			this->m_material_verdicts.clear ();
		}
		this->m_verdict_generation.fetch_add (1, std::memory_order_release);
		this->m_debug_window_lines.store (0, std::memory_order_relaxed);
		logging::console::print (xs ("[wchams] rescan: material verdicts dropped, next frames reclassify (debug log={})"),
			settings::g_world.m_scene.world_chams_debug.value ? "on" : "off");
	}

	xdraw::color scene::world_chams_color_now (std::uintptr_t seed) const {
		const auto& cfg = settings::g_world.m_scene;
		const auto base = cfg.world_chams_color.value;
		if (!cfg.world_chams_hue_cycle.value) {
			return base;
		}

		// Gira so o H; S e V vem da cor configurada (cinza/preto ficam cinza/
		// preto — hue cycle de uma cor sem saturacao nao faz nada, de
		// proposito). Tempo em double pra nao perder resolucao com o uptime.
		const auto speed = std::isfinite (cfg.world_chams_hue_speed.value)
			? std::clamp (cfg.world_chams_hue_speed.value, -720.0f, 720.0f) : 0.0f;
		const auto spread = std::isfinite (cfg.world_chams_hue_spread.value)
			? std::clamp (cfg.world_chams_hue_spread.value, 0.0f, 1.0f) : 0.0f;

		auto hsv = rgb_to_hsv (base);
		hsv.h += static_cast<float> (std::fmod (hue_cycle_seconds () * speed, 360.0));
		if (spread > 0.0f && seed) {
			// Hash barato do ponteiro do material: cada material cai num
			// ponto estavel do espectro, deslocado junto com o ciclo.
			const auto hashed = static_cast<std::uint32_t> ((seed >> 4) * 2654435761u);
			hsv.h += spread * 360.0f * (static_cast<float> (hashed >> 8) / 16777216.0f);
		}
		return hsv_to_rgb (hsv.h, hsv.s, hsv.v, base.a);
	}

	void scene::on_draw_scene_object_array (std::uintptr_t object_array) const {
		// Modo "overlay only": cor/material do mapa ficam como o resto da cena.
		const auto world_chams_on = settings::g_world.m_scene.world_chams.value
			&& settings::g_world.m_scene.world_chams_mode.value != settings::world::scene::chams_mode::none;
		// Time of day tinge o mundo, mas nunca o world chams (cor deliberada).
		const auto tod_on = !world_chams_on && time_of_day::active ();
		// Transparent props: mundo e props estaticos sao aggregates e a cor/alpha
		// deles vem DESTES records (nao do +0x50 da primitiva). O alpha vai em
		// todos; so quem recebeu o clone translucido (categoria prop, no
		// on_draw_scene_object) blenda — material opaco ignora o alpha.
		const auto props_on = settings::g_world.m_scene.prop_transparency.value;
		const auto night_on = !world_chams_on && nightmode_on ();
		if (!object_array || (!settings::g_world.m_scene.world_setting.value && !world_chams_on && !tod_on && !props_on && !night_on)) {
			return;
		}
		const auto night = nightmode_mul ();

		const auto object_data = memory::safe_read<std::uintptr_t> (object_array + 0x8);
		if (!object_data || !*object_data) {
			return;
		}

		const auto light_data_queue = memory::safe_read<std::uintptr_t> (addresses::globals::light_data_queue);
		if (!light_data_queue || !*light_data_queue) {
			return;
		}

		const auto light_data_base = memory::safe_read<std::uintptr_t> (*light_data_queue + 0x18);
		if (!light_data_base || !*light_data_base) {
			return;
		}

		const auto count = memory::safe_read<int> (*object_data + 0x4);
		// +0x30 is now the uint16 index-list pointer. The native allocator
		// publishes the 32-byte light-record range index at +0x38.
		const auto index = memory::safe_read<int> (*object_data + 0x38);
		if (!count || !index || *count <= 0 || *count > (1 << 20) ||
			*index < 0 || *index > (1 << 22)) {
			return;
		}

		// Validate the entire range against the native queue's committed end.
		const auto committed_end = memory::safe_read<std::uintptr_t> (*light_data_queue + 0x8);
		const auto end_offset = (static_cast<std::size_t> (*index) + *count) * 0x20;
		if (!committed_end || *committed_end < *light_data_base
			|| end_offset > *committed_end - *light_data_base) {
			return;
		}

		// World Chams tem precedencia: paredes/chao agregados nao tem material
		// trocavel, entao viram COR SOLIDA (alpha 255) — arquitetura do vixy antigo.
		// Esse caminho e geometria de mundo por definicao, entao segue a
		// checkbox "brushes" (e o modo): fora do replace vira tint (alpha do
		// engine preservado), igual ao world color.
		const auto& scene_cfg = settings::g_world.m_scene;
		const auto solid = world_chams_on
			&& scene_cfg.world_chams_mode.value == settings::world::scene::chams_mode::replace
			&& scene_cfg.world_chams_cat_world.value;
		// Hue cycle: uma cor por chamada (o batch inteiro compartilha), sem
		// spread — os records nao tem identidade de material.
		auto configured = world_chams_on
			? this->world_chams_color_now (0)
			: scene_cfg.world_color.value;
		// Time of day sem world color: base absoluta branca (o tint neutro dos
		// agregados), nunca a cor corrente — se o record sobreviver entre
		// frames, multiplicar o corrente escureceria um pouco mais a cada frame.
		if (tod_on) {
			const auto base = scene_cfg.world_setting.value
				? scene_cfg.world_color.value
				: xdraw::color {255, 255, 255, 255};
			configured = xdraw::color {time_of_day::tint_rgba (base, time_of_day::current ().world)};
		}
		const bool tint_rgb = world_chams_on || scene_cfg.world_setting.value || tod_on;
		const auto prop_alpha = static_cast<std::uint8_t> (std::clamp (
			std::isfinite (scene_cfg.prop_alpha.value) ? scene_cfg.prop_alpha.value * 2.55f : 115.0f, 0.0f, 255.0f));

		for (auto i = 0; i < *count; ++i) {
			const auto color_addr = *light_data_base +
				((static_cast<std::size_t> (*index) + i) << 5);
			const auto current = memory::safe_read<xdraw::color> (color_addr);
			if (!current) {
				continue;
			}

			xdraw::color out = tint_rgb
				? xdraw::color {configured.r, configured.g, configured.b, current->a}
				: *current;
			if (solid) out.a = 255;
			if (night_on) out = xdraw::color {time_of_day::tint_rgba (out.val, night)};
			if (props_on) out.a = prop_alpha;
			(void) memory::safe_write<xdraw::color> (color_addr, out);
		}
	}

	bool scene::is_aggregate_prim (std::uintptr_t mesh) const {
		const auto vt = this->m_aggregate_vtable.load (std::memory_order_relaxed);
		if (!vt) return false;
		const auto object = memory::safe_read<std::uintptr_t> (mesh + 0x18);
		if (!object || !*object) return false;
		const auto ovt = memory::safe_read<std::uintptr_t> (*object);
		return ovt && *ovt == vt;
	}

	void scene::props_count_layer (std::uintptr_t mesh, std::uintptr_t layer) const {
		const auto vt = this->m_aggregate_vtable.load (std::memory_order_relaxed);
		if (!vt) return;
		const auto object = memory::safe_read<std::uintptr_t> (mesh + 0x18);
		if (!object || !*object) return;
		const auto ovt = memory::safe_read<std::uintptr_t> (*object);
		if (!ovt || *ovt != vt) return;
		char lname[64] {};
		const bool fade = layer && memory::safe_string (reinterpret_cast<const char*> (layer + 0x4B8), lname, sizeof (lname))
			&& std::strstr (lname, "Fade") != nullptr;
		(fade ? this->m_prop_draws_fade : this->m_prop_draws_other).fetch_add (1, std::memory_order_relaxed);
	}

	void scene::on_aggregate_generate (std::uintptr_t object, std::uintptr_t ctx) const {
		if (!settings::g_world.m_scene.prop_transparency.value) return;
		const auto vt = this->m_aggregate_vtable.load (std::memory_order_relaxed);
		if (!vt || !object || !ctx) return;
		const auto ovt = memory::safe_read<std::uintptr_t> (object);
		if (!ovt || *ovt != vt) return;
		// grupo de draw desta chamada (ctx+0x30): +4 n, +0x28 entradas 16 B, +0x30 u16 idx[]
		const auto group = memory::safe_read<std::uintptr_t> (ctx + 0x30);
		if (!group || !*group) return;
		const auto n = memory::safe_read<std::uint32_t> (*group + 4);
		const auto entries = memory::safe_read<std::uintptr_t> (*group + 0x28);
		const auto idx = memory::safe_read<std::uintptr_t> (*group + 0x30);
		if (!n || !*n || *n > 65535 || !entries || !*entries || !idx || !*idx) return;
		const auto frag_count = memory::safe_read<std::uint32_t> (object + 0x194);
		const auto frags = memory::safe_read<std::uintptr_t> (object + 0x168);
		if (!frag_count || !*frag_count || *frag_count > 65535 || !frags || !*frags) return;
		// descritores de draw do modelo (288 B): agg+0x110 -> (+0x1C count, +0x20 base)
		const auto model = memory::safe_read<std::uintptr_t> (object + 0x110);
		if (!model || !*model) return;
		const auto desc_count = memory::safe_read<std::uint32_t> (*model + 0x1C);
		const auto descs = memory::safe_read<std::uintptr_t> (*model + 0x20);
		if (!desc_count || !(*desc_count & 0x7FFFFFFFu) || !descs || !*descs) return;

		unsigned flagged = 0;
		{
			const std::scoped_lock lock (this->m_frag_mutex);
			auto& verdicts = this->m_frag_verdicts[object];
			if (verdicts.size () != *frag_count) verdicts.assign (*frag_count, -1);
			for (std::uint32_t k = 0; k < *n; ++k) {
				const auto fi = memory::safe_read<std::uint16_t> (*idx + 2 * k);
				if (!fi || *fi >= *frag_count) continue;
				auto& v = verdicts[*fi];
				if (v < 0) {
					v = 0;
					const auto draw_idx = memory::safe_read<std::uint16_t> (*frags + 80 * static_cast<std::uintptr_t> (*fi) + 0x18);
					if (draw_idx && *draw_idx < (*desc_count & 0x7FFFFFFFu)) {
						const auto binding = memory::safe_read<std::uintptr_t> (*descs + 288 * static_cast<std::uintptr_t> (*draw_idx) + 280);
						const auto material = binding && *binding ? memory::safe_read<std::uintptr_t> (*binding) : std::nullopt;
						if (material && *material) {
							const auto info = this->classify_material (*material);
							v = info && info->verdict == material_verdict::paint && info->category == material_category::prop && info->penetrable ? 1 : 0;
						}
					}
				}
				if (v != 1) continue;
				const auto e = *entries + 16 * static_cast<std::uintptr_t> (*fi) + 12;
				const auto b = memory::safe_read<std::uint8_t> (e);
				if (!b || (*b & 1)) continue;
				if (memory::safe_write<std::uint8_t> (e, static_cast<std::uint8_t> (*b | 1))) ++flagged;
				if (!this->m_frag_logged.exchange (true)) {
					const auto e0 = memory::safe_read<std::uint32_t> (e - 12).value_or (0);
					const auto e1 = memory::safe_read<std::uint32_t> (e - 8).value_or (0);
					const auto e2 = memory::safe_read<std::uint32_t> (e - 4).value_or (0);
					diag::writef (diag::level::info, "[props] first prop fragment flagged in generate: idx %u/%u group_n %u entry=%08x %08x %08x byte=%02x",
						*fi, *frag_count, *n, e0, e1, e2, *b);
				}
			}
		}
		if (flagged) this->m_frag_flagged.fetch_add (flagged, std::memory_order_relaxed);
	}

	void scene::props_tick () {
		const auto props_on = settings::g_world.m_scene.prop_transparency.value;
		if (props_on && !this->m_props_vtable_tried) {
			this->m_props_vtable_tried = true;
			const auto base = memory::get_module_base ("scenesystem.dll");
			const auto vt = base ? memory::find_vtable_by_rtti (base, "CAggregateSceneObject") : 0;
			this->m_aggregate_vtable.store (vt, std::memory_order_release);
			diag::writef (vt ? diag::level::info : diag::level::warning, "[props] CAggregateSceneObject vtable %s (scenesystem+0x%llx)",
				vt ? "ok" : "NOT FOUND", static_cast<unsigned long long> (vt ? vt - base : 0));
		}
		if (!props_on) {
			// o motor recomputa o byte por frame: desligar basta parar de marcar
			this->m_frag_logged.store (false);
			return;
		}
		const auto now = std::chrono::steady_clock::now ();
		if (now >= this->m_props_next_log) {
			if (this->m_props_next_log.time_since_epoch ().count ()) {
				std::size_t aggregates;
				{
					const std::scoped_lock lock (this->m_frag_mutex);
					aggregates = this->m_frag_verdicts.size ();
				}
				diag::writef (diag::level::info, "[props] 10s: flagged %u (aggregates %zu), prop draws fade %u other %u",
					this->m_frag_flagged.exchange (0), aggregates, this->m_prop_draws_fade.exchange (0), this->m_prop_draws_other.exchange (0));
			}
			this->m_props_next_log = now + std::chrono::seconds (10);
		}
	}

	void scene::on_draw_scene_object (std::uintptr_t batch, int batch_count, std::uintptr_t layer) const {
		if (!batch || batch_count <= 0 || batch_count > (1 << 20)) {
			return;
		}

		const auto& config = settings::g_world.m_scene.skybox;
		const auto& scene_cfg = settings::g_world.m_scene;

		// Keep both material references consistent across the scene descriptor
		// draw paths. The hook restores borrowed primitive fields after drawing.
		const auto chams_on = scene_cfg.world_chams.value
			&& scene_cfg.world_chams_mode.value != settings::world::scene::chams_mode::none;
		const auto chams_material = chams_on
			? systems::materials::find (settings::esp::to_visible_cham (scene_cfg.world_chams_material.value))
			: 0;
		// Modo tint: material do mapa fica, so a cor da primitiva (COLOR0)
		// muda — e o mesmo mecanismo do world color. Modo replace: troca o
		// material so nas categorias marcadas; as outras caem no tint, que
		// preserva alpha-test/blend/decal do original.
		const auto replace_mode = chams_on && chams_material
			&& scene_cfg.world_chams_mode.value == settings::world::scene::chams_mode::replace;
		const auto category_replaces = [&scene_cfg] (material_category category) {
			switch (category) {
			case material_category::world: return scene_cfg.world_chams_cat_world.value;
			case material_category::prop: return scene_cfg.world_chams_cat_props.value;
			case material_category::foliage: return scene_cfg.world_chams_cat_foliage.value;
			case material_category::glass: return scene_cfg.world_chams_cat_glass.value;
			case material_category::decal: return scene_cfg.world_chams_cat_decals.value;
			case material_category::blend: return scene_cfg.world_chams_cat_blend.value;
			}
			return false;
		};
		// Hue cycle sem spread: uma cor por batch (barato, e o batch inteiro
		// e o mesmo instante). Com spread, por material dentro do loop.
		const auto hue_spread = chams_on && scene_cfg.world_chams_hue_cycle.value
			&& scene_cfg.world_chams_hue_spread.value > 0.0f;
		const auto batch_color = chams_on ? this->world_chams_color_now (0) : xdraw::color{};

		// Sempre que o ceu custom/animado esta ativo, precisamos apagar clouds/sun
		// do mapa mesmo se o user nao ligou "skybox color" — senao eles aparecem
		// por cima do skybox trocado (foi o bug do print de 2026-08-30). Fazemos
		// isso escrevendo alpha 0 nas clouds/sun quando skybox custom/animado
		// esta ligado mas custom_color esta off.
		// Shader sky (sky_shader.cpp) troca o ceu no draw do motor, mas nuvens e sol
		// do mapa sao primitivas separadas desenhadas por cima: apaga igual.
		// Live sky (popup custom skies): nuvem/sol do mapa somem, o tint de cor
		// vai pras camadas proprias (sky_shader fill_live).
		const auto live_on = config.live_on ();
		const auto sky_override_on = config.custom_skybox.value || config.animated_skybox.value || config.shader_sky.value
			|| live_on;
		// Time of day: multiplica a cor da primitiva (restaurada pelo
		// primitive_scope do hook, que tambem liga com o time of day ativo).
		const auto tod_on = time_of_day::active ();
		// Transparencia dos props (objetos penetraveis): clone translucido do
		// material original + alpha na cor da primitiva. So categoria prop.
		const auto props_on = scene_cfg.prop_transparency.value;
		const auto prop_alpha = static_cast<std::uint8_t> (std::clamp (
			std::isfinite (scene_cfg.prop_alpha.value) ? scene_cfg.prop_alpha.value * 2.55f : 115.0f, 0.0f, 255.0f));
		const auto prop_alpha_q = static_cast<std::uint8_t> (std::lround (prop_alpha / 255.0f * 15.0f));
		const auto night_on = nightmode_on ();
		const auto night = nightmode_mul ();
		if (!config.custom_color.value && !scene_cfg.world_setting.value && !chams_on && !sky_override_on && !tod_on && !props_on && !night_on) {
			return;
		}
		const auto tod = tod_on ? time_of_day::current () : time_of_day::state {};
		const auto disc_alpha = std::clamp (tod.sun_disc, 0.0f, 1.0f);
		const std::array<float, 3> sun_tint {
			tod.sky [0] * tod.sun_disc, tod.sky [1] * tod.sun_disc, tod.sky [2] * tod.sun_disc};

		for (auto i = 0; i < batch_count; ++i) {
			// Current scenesystem.dll mesh primitives are 0x70 bytes.
			const auto mesh = batch + (static_cast<std::size_t> (i) * 0x70);
			const auto material = memory::safe_read<std::uintptr_t> (mesh + 0x20);

			if (!material || !*material) {
				continue;
			}

			const auto info = this->classify_material (*material);
			if (!info) {
				continue;
			}

			switch (info->verdict) {
			case material_verdict::cloud:
				if (config.custom_color.value && !live_on) {
					// Multiplica a cor da nuvem do mapa (alpha/fade nativos ficam).
					if (const auto original = memory::safe_read<std::uint32_t> (mesh + 0x50)) {
						const auto cloud = time_of_day::tint_rgba (*original, rgb_mul (config.cloud_color.value));
						(void) memory::safe_write<std::uint32_t> (
							mesh + 0x50, tod_on ? time_of_day::tint_rgba (cloud, tod.sky) : cloud);
					}
				} else if (sky_override_on) {
					(void) memory::safe_write<std::uint32_t> (mesh + 0x50, 0u);
				} else if (night_on) {
					if (const auto original = memory::safe_read<std::uint32_t> (mesh + 0x50)) {
						const auto cloud = time_of_day::tint_rgba (*original, k_night_clouds);
						(void) memory::safe_write<std::uint32_t> (
							mesh + 0x50, tod_on ? time_of_day::tint_rgba (cloud, tod.sky) : cloud);
					}
				} else if (tod_on) {
					if (const auto original = memory::safe_read<std::uint32_t> (mesh + 0x50)) {
						(void) memory::safe_write<std::uint32_t> (mesh + 0x50, time_of_day::tint_rgba (*original, tod.sky));
					}
				}
				break;

			case material_verdict::sun:
				if (config.custom_color.value && !live_on) {
					// Sun color controls RGB. Old profiles defaulted its alpha to zero,
					// making every RGB edit invisible. Keep the engine's own sun opacity
					// (including native fades) instead of taking alpha from that setting.
					if (const auto original = memory::safe_read<xdraw::color>(mesh + 0x50)) {
						const xdraw::color sun {time_of_day::tint_rgba (original->val, rgb_mul (config.sun_color.value))};
						if (tod_on) {
							(void) memory::safe_write<std::uint32_t> (
								mesh + 0x50, time_of_day::tint_rgba (sun.val, sun_tint, disc_alpha));
						} else {
							(void) memory::safe_write<xdraw::color>(mesh + 0x50, sun);
						}
					}
				} else if (sky_override_on) {
					(void) memory::safe_write<std::uint32_t> (mesh + 0x50, 0u);
				} else if (night_on) {
					// Nightmode: sprite do sol preto (aditivo = some), alpha intacto.
					if (const auto original = memory::safe_read<std::uint32_t> (mesh + 0x50)) {
						(void) memory::safe_write<std::uint32_t> (mesh + 0x50, time_of_day::tint_rgba (*original, {0.0f, 0.0f, 0.0f}));
					}
				} else if (tod_on) {
					// Noite: sprite do sol some (rgb e alpha -> 0); dia: segue o ceu.
					if (const auto original = memory::safe_read<std::uint32_t> (mesh + 0x50)) {
						(void) memory::safe_write<std::uint32_t> (
							mesh + 0x50, time_of_day::tint_rgba (*original, sun_tint, disc_alpha));
					}
				}
				break;

			case material_verdict::paint:
				if (props_on && info->category == material_category::prop && info->penetrable && this->is_aggregate_prim (mesh)) {
					this->props_count_layer (mesh, layer);
					// Clone translucido com g_flOpacityScale (chave estavel: materiais
					// do mapa vivem ate o level shutdown, onde clear_clones limpa).
					// Falhou a compilar -> prop fica como estava (cai nos ramos abaixo).
					// modo 0 = material original (so a cor/alpha da primitiva); 1/2 = clones
					const auto mode = std::clamp (scene_cfg.prop_material_mode.value, 0, 2);
					const auto clone = mode == 0 ? std::uintptr_t {1}
						: mode == 1 ? systems::materials::get_or_create_clone (*material, systems::materials::clone_type::translucent)
						: systems::materials::get_or_create_translucent_scaled (*material, prop_alpha_q);
					if (clone) {
						if (mode != 0) {
							(void) memory::safe_write<std::uintptr_t> (mesh + 0x20, clone);
							(void) memory::safe_write<std::uintptr_t> (mesh + 0x28, clone);
						}
						auto tint = chams_on
							? (hue_spread ? this->world_chams_color_now (*material) : batch_color)
							: (scene_cfg.world_setting.value ? scene_cfg.world_color.value
								: memory::safe_read<xdraw::color> (mesh + 0x50).value_or (xdraw::color {255, 255, 255, 255}));
						if (night_on && !chams_on) {
							tint = xdraw::color {time_of_day::tint_rgba (tint.val, night)};
						}
						if (tod_on && !chams_on) {
							tint = xdraw::color {time_of_day::tint_rgba (tint.val, tod.world)};
						}
						tint.a = prop_alpha;
						(void) memory::safe_write<xdraw::color> (mesh + 0x50, tint);
						break;
					}
				}
				if (chams_on) {
					if (replace_mode && category_replaces (info->category)) {
						(void) memory::safe_write<std::uintptr_t> (mesh + 0x20, chams_material);
						(void) memory::safe_write<std::uintptr_t> (mesh + 0x28, chams_material);
					}
					// Tint (ou cor do cham trocado): nunca cria material por
					// frame — e so a cor da primitiva que o hook restaura depois.
					(void) memory::safe_write<std::uint32_t> (
						mesh + 0x50, hue_spread ? this->world_chams_color_now (*material) : batch_color);
					break;
				}
				[[fallthrough]];

			case material_verdict::skip:
				// Skip so vale pro material swap do chams; o world tint (so cor)
				// segue valendo pra tudo, como antes.
				// Time of day so tinge o que e mundo/prop (paint); skip (armas,
				// personagens, sangue, ceu) fica como estava.
				{
					const auto paint = info->verdict == material_verdict::paint;
					if (scene_cfg.world_setting.value || (paint && (tod_on || night_on))) {
						std::uint32_t color = scene_cfg.world_setting.value
							? static_cast<std::uint32_t> (scene_cfg.world_color.value)
							: memory::safe_read<std::uint32_t> (mesh + 0x50).value_or (0xFFFFFFFFu);
						if (paint && night_on) color = time_of_day::tint_rgba (color, night);
						if (paint && tod_on) color = time_of_day::tint_rgba (color, tod.world);
						(void) memory::safe_write<std::uint32_t> (mesh + 0x50, color);
					}
				}
				break;
			}
		}
	}

	int scene::build_world_overlay (std::uintptr_t batch, int batch_count, std::vector<std::byte>& out) const {
		out.clear ();
		const auto& scene_cfg = settings::g_world.m_scene;
		if (!scene_cfg.world_chams.value || !scene_cfg.world_chams_overlay.value
			|| !batch || batch_count <= 0 || batch_count > (1 << 20)) {
			return 0;
		}
		const auto color = scene_cfg.world_chams_overlay_color.value;
		if (!color.a) {
			return 0;
		}
		const auto overlay_material = systems::materials::find_colored (
			settings::esp::to_visible_cham (scene_cfg.world_chams_overlay_material.value), color, 0, 4);
		if (!overlay_material) {
			return 0;
		}

		constexpr std::size_t k_stride = 0x70;
		int count = 0;
		for (auto i = 0; i < batch_count; ++i) {
			const auto mesh = batch + (static_cast<std::size_t> (i) * k_stride);
			const auto material = memory::safe_read<std::uintptr_t> (mesh + 0x20);
			if (!material || !*material) {
				continue;
			}
			// Mesmo filtro do material swap: so mundo/props (paint) das
			// categorias marcadas; armas, players, ceu, sol e nuvem nunca.
			const auto info = this->classify_material (*material);
			if (!info || info->verdict != material_verdict::paint) {
				continue;
			}
			bool wanted = false;
			switch (info->category) {
			case material_category::world: wanted = scene_cfg.world_chams_cat_world.value; break;
			case material_category::prop: wanted = scene_cfg.world_chams_cat_props.value; break;
			case material_category::foliage: wanted = scene_cfg.world_chams_cat_foliage.value; break;
			case material_category::glass: wanted = scene_cfg.world_chams_cat_glass.value; break;
			case material_category::decal: wanted = scene_cfg.world_chams_cat_decals.value; break;
			case material_category::blend: wanted = scene_cfg.world_chams_cat_blend.value; break;
			}
			if (!wanted) {
				continue;
			}

			const auto offset = out.size ();
			out.resize (offset + k_stride);
			auto* entry = out.data () + offset;
			if (!memory::detail::safe_copy_from (entry, mesh, k_stride)) {
				out.resize (offset);
				continue;
			}
			std::memcpy (entry + 0x20, &overlay_material, sizeof (overlay_material));
			std::memcpy (entry + 0x28, &overlay_material, sizeof (overlay_material));
			std::memcpy (entry + 0x50, &color.val, sizeof (color.val));
			++count;
		}
		return count;
	}

	bool scene::on_setup_fog (__m128i* output, int* mode) const {
		if (!output || !mode) {
			return false;
		}

		// Remove fog takes precedence over the custom fog below: same setter, but
		// the gradient fog is switched off instead of configured.
		if (settings::g_misc.m_removals.fog.value) {
			if (const auto disable = PATTERN (patterns::set_shader_param_i)) {
				memory::call<std::uintptr_t> (disable, output + 17, shader_hash::enable_gradient_fog, 0);
				*mode = 0;
				return true;
			}

			return false;
		}

		const auto& fog = settings::g_world.m_weather;
		// Time of day: com o fog do usuario ligado, so puxa a cor pro tom da
		// hora; desligado, liga um fog proprio (azul escuro a noite, nevoa no
		// amanhecer) enquanto a quantidade pesada passa do limiar.
		const auto tod_on = time_of_day::active ();
		const auto tod = tod_on ? time_of_day::current () : time_of_day::state {};
		const auto tod_fog = tod_on && tod.fog > 0.02f;
		if (!fog.fog_enabled.value && !tod_fog) {
			return false;
		}

		const auto set_param_f = PATTERN (patterns::set_shader_param);
		const auto set_param_i = PATTERN (patterns::set_shader_param_i);
		if (!set_param_f || !set_param_i) {
			return false;
		}

		auto falloff = 4.5f; // = anisotropy 0.5 na formula do fog do usuario
		auto draw_distance = 6000.0f;
		auto density = 0.45f * tod.fog;
		std::array<float, 3> rgb = tod.fog_color;
		if (fog.fog_enabled.value) {
			falloff = 0.5f + fog.fog_anisotropy.value * 8.0f;
			draw_distance = fog.fog_draw_distance.value;
			density = fog.fog_density.value;
			const auto& color = fog.fog_color.value;
			rgb = {
				static_cast<float> (color.r) / 255.0f,
				static_cast<float> (color.g) / 255.0f,
				static_cast<float> (color.b) / 255.0f};
			if (tod_on) {
				for (std::size_t i = 0; i < rgb.size (); ++i) {
					rgb [i] += (tod.fog_color [i] - rgb [i]) * tod.fog;
				}
			}
		}

		const __m128 params = _mm_set_ps (0.0f, 0.0f, draw_distance, 0.0f);
		const __m128 params_2 = _mm_set_ps (0.0f, 0.0f, falloff, density);
		const __m128 params_3 = _mm_set_ps (0.0f, rgb [2], rgb [1], rgb [0]);

		memory::call<std::uintptr_t> (set_param_f, output, shader_hash::gradient_fog, &params);
		memory::call<std::uintptr_t> (set_param_f, output, shader_hash::gradient_fog_2, &params_2);
		memory::call<std::uintptr_t> (set_param_f, output, shader_hash::gradient_fog_3, &params_3);
		memory::call<std::uintptr_t> (set_param_i, output + 17, shader_hash::enable_gradient_fog, 1);
		*mode = 0;
		return true;
	}

	void scene::on_set_shader_param (__m128i*& value, std::uint32_t hash) const {
		static __m128 dof_val;
		static __m128 wind_direction_val;
		static __m128 wind_strength_frequency_val;
		static __m128 bloom_scale_val;
		static __m128 bloom_threshold_val;
		static __m128 bloom_width_val;
		static __m128 bloom_strength_val;
		static __m128 bloom_skybox_val;
		static __m128 gamma_val;
		static __m128 wetness_sky_val;
		static __m128 wetness_density_val;
		static __m128 wetness_timer_val;

		if (settings::g_world.m_scene.dof.value && hash == 0x2ACAB07C) {
			dof_val = _mm_set_ps (
				settings::g_world.m_scene.dof_far_blurry,
				settings::g_world.m_scene.dof_far_crisp,
				settings::g_world.m_scene.dof_near_crisp,
				settings::g_world.m_scene.dof_near_blurry);
			value = reinterpret_cast<__m128i*> (&dof_val);
		}

		const auto& weather = settings::g_world.m_weather;
		if (weather.wind.value && hash == shader_hash::wind_direction) {
			const auto direction = weather.wind_direction.value *
				(std::numbers::pi_v<float> / 180.0f);
			wind_direction_val = _mm_set_ps (
				0.0f, 0.0f, std::sin (direction), std::cos (direction));
			value = reinterpret_cast<__m128i*> (&wind_direction_val);
		} else if (weather.wind.value && hash == shader_hash::wind_strength_frequency) {
			// Foliage shaders pack the low/high sway strength and frequency into one vector.
			wind_strength_frequency_val = _mm_set_ps (
				weather.wind_turbulence.value,
				weather.wind_strength.value,
				weather.wind_turbulence.value,
				weather.wind_strength.value);
			value = reinterpret_cast<__m128i*> (&wind_strength_frequency_val);
		}

		if (settings::g_world.m_scene.bloom.value) {
			const auto t = settings::g_world.m_scene.bloom_value;
			if (hash == 0x565EAF76) {
				bloom_scale_val = _mm_set_ps1 (0.3f + t * 1.2f);
				value = (__m128i*) & bloom_scale_val;
			} else if (hash == 0xBA98A9B0) {
				bloom_threshold_val = _mm_set_ps1 (1.5f - t * 1.2f);
				value = (__m128i*) & bloom_threshold_val;
			} else if (hash == 0x2AE72B37) {
				bloom_width_val = _mm_set_ps1 (0.5f + t * 1.5f);
				value = (__m128i*) & bloom_width_val;
			} else if (hash == 0xB692902E) {
				bloom_strength_val = _mm_set_ps1 (0.2f + t * 0.6f);
				value = (__m128i*) & bloom_strength_val;
			} else if (hash == 0x1313A424) {
				bloom_skybox_val = _mm_set_ps1 (0.1f + t * 0.4f);
				value = (__m128i*) & bloom_skybox_val;
			}
		}

		// Time of day: reforco relativo do bloom (noite = luzes estouram). Le o
		// valor que vai pro engine — o do toggle "bloom" se ligado, senao o do
		// mapa — e escala; nunca mexe nos statics do toggle acima.
		if ((hash == 0x565EAF76 || hash == 0xBA98A9B0 || hash == 0x2AE72B37 || hash == 0xB692902E)
			&& value && time_of_day::active ()) {
			const auto boost = time_of_day::current ().bloom;
			const auto base = boost > 0.001f
				? memory::safe_read<float> (reinterpret_cast<std::uintptr_t> (value))
				: std::nullopt;
			if (base && std::isfinite (*base)) {
				static __m128 tod_bloom_scale_val;
				static __m128 tod_bloom_threshold_val;
				static __m128 tod_bloom_width_val;
				static __m128 tod_bloom_strength_val;
				switch (hash) {
				case 0x565EAF76:
					tod_bloom_scale_val = _mm_set_ps1 (*base * (1.0f + 0.6f * boost));
					value = (__m128i*) & tod_bloom_scale_val;
					break;
				case 0xBA98A9B0:
					tod_bloom_threshold_val = _mm_set_ps1 (*base * (1.0f - 0.35f * boost));
					value = (__m128i*) & tod_bloom_threshold_val;
					break;
				case 0x2AE72B37:
					tod_bloom_width_val = _mm_set_ps1 (*base * (1.0f + 0.3f * boost));
					value = (__m128i*) & tod_bloom_width_val;
					break;
				default:
					tod_bloom_strength_val = _mm_set_ps1 (*base * (1.0f + 0.6f * boost));
					value = (__m128i*) & tod_bloom_strength_val;
					break;
				}
			}
		}

		if (settings::g_world.m_scene.gamma.value && hash == 0x24470A87) {
			gamma_val = _mm_set_ps1 (settings::g_world.m_scene.gamma_value);
			value = (__m128i*) & gamma_val;
		}

		const auto& wetness = settings::g_world.m_weather;
		if (wetness.wetness.value && hash == shader_hash::rain_exposure_to_sky) {
			wetness_sky_val = _mm_set_ps1 (1.0f);
			value = (__m128i*) & wetness_sky_val;
		} else if (wetness.wetness.value && hash == shader_hash::rain_wetness) {
			wetness_density_val = _mm_set_ps1 (wetness.wetness_density.value);
			value = (__m128i*) & wetness_density_val;
		} else if (wetness.wetness.value && hash == shader_hash::rain_timer) {
			const auto seconds = static_cast<float> (GetTickCount64 ()) * 0.001f;
			wetness_timer_val = _mm_set_ps1 (seconds * wetness.wetness_speed.value);
			value = (__m128i*) & wetness_timer_val;
		}
	}

	std::uintptr_t scene::get_skybox_material (const char* path) {
		if (!path || !*path) {
			return 0;
		}

		if (const auto cached = this->m_skybox_materials.find (path);
			cached != this->m_skybox_materials.end ()) {
			return cached->second.material;
		}

		if (!is_safe_sky_texture_path (path)) {
			logging::console::print (xs ("invalid skybox texture path."));
			return 0;
		}

		struct buffer_string {
			std::uint32_t m_unknown1 {};
			std::uint32_t m_unknown2 {0xc00000c8};

			union {
				std::uintptr_t m_str_ptr;
				std::uint8_t data [0xc8];
			};

			std::uintptr_t m_unknown3 {};
			std::uintptr_t m_unknown4 {};
		} buffer;

		const auto init_path_buffer = PATTERN (patterns::init_particle_path_buffer);
		const auto precache_resource = PATTERN (patterns::resource_system_precache);
		if (!init_path_buffer || !precache_resource || !addresses::globals::resource_system) {
			return 0;
		}

		memory::call<void> (init_path_buffer, &buffer, path);
		buffer.m_unknown4 = 'xetv';

		memory::call<void> (precache_resource, addresses::globals::resource_system, &buffer, "");

		memory::call<void> (init_path_buffer, &buffer, path);
		buffer.m_unknown4 = 'xetv';

		const auto binding = memory::call_vfunc<std::uintptr_t> (addresses::globals::resource_system, 79, &buffer, 0ll);
		const auto texture = binding ? memory::safe_read<std::uintptr_t> (binding) : std::nullopt;
		if (!texture || !*texture) {
			logging::console::print (xs ("failed to preload skybox texture."));
			return 0;
		}

		const auto material_source = std::format (R"VMAT(<!-- kv3 encoding:text:version{{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}} format:generic:version{{7412167c-06e9-4698-aff2-e63eb59037e7}} -->
{{
	Shader = "sky.vfx"
	g_flBrightnessExposureBias = 0.0
	g_flRenderOnlyExposureBias = 0.0
	SkyTexture = resource:"{}"
	g_tSkyTexture = resource:"{}"
}}
)VMAT", path, path);
		const auto material_name = std::format (
			"amphs_skybox_{:08x}", fnv1a::runtime_hash (path));
		const auto material = systems::materials::load (material_source.c_str (), material_name.c_str ());
		if (!material) {
			logging::console::print (xs ("failed to create skybox material."));
			return 0;
		}

		this->m_skybox_materials.emplace (path, cached_skybox_material {binding, material});
		return material;
	}

	void scene::load_skybox_material (const char* path) {
		this->m_custom_sky_material.store (
			this->get_skybox_material (path), std::memory_order_release);
	}

} // namespace features::world
