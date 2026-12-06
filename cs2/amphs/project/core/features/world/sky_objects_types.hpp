#pragma once
#include <array>
#include <cstdint>

// Sky objects (world > scene): camadas de ceu feitas de particulas do CS2.
// Header puro (sem engine) porque o settings.hpp precisa do numero de camadas
// e dos defaults, e o menu precisa dos nomes/presets.
//
// Contrato com os .vpcf (particles/embedded/sky_*_v1.vpcf):
//   CP0 = posicao. Domo (stars/meteors/aurora/clouds): olho + (0,0,height).
//         Objeto (moon/galaxy): olho + direcao(azimute, elevacao) * distancia.
//         O runtime manda o CP0 no stage 7 e de novo no stage 12 (matriz do
//         frame que vai pra tela).
//   CP1 = cor RGB 0..255 (float).
//   CP2 = (densidade 0..2, multiplicador de velocidade, 0).
//   CP3 = (raio do domo / distancia do objeto em unidades, 0, 0). Automatico:
//         85% do far plane da view (atras de toda geometria do mapa); o slider
//         "distance" so vale sem far finito. Fica fixo enquanto a camada vive.
//   CP4 = (escala de tamanho, alpha 0..1, 0).
// Regras pros .vpcf de camada nova (custaram o "objeto nadando" de 10-06):
//   * particula ANCORADA no CP0 (objeto): C_OP_SetVec XYZ e PREV_XYZ = CP0
//     (PVEC_TYPE_CP_VALUE) todo passo, nao C_OP_PositionLock.
//   * C_OP_PositionLock (particulas espalhadas em volta do CP0): SEMPRE com
//     m_flStartTime_min/max = 100 e m_flEndTime_min/max = 101. O default (1/1)
//     solta o lock na idade NORMALIZADA 1 — particula sem inicializador de
//     lifetime (lifespan padrao 1 s, sem Decay) fica parada no mundo depois de 1 s.
//   * renderer com depth test (nunca m_bDisableZBuffering = true).
namespace world_sky {

    // dome  = casca em volta da camera; "height" = deslocamento vertical (u)
    // object = um objeto num ponto do ceu; "height" = elevacao (graus)
    enum class kind : std::uint8_t { dome, object };

    struct descriptor
    {
        const char* key;    // sufixo da chave de config ("sky objects <key>")
        const char* name;   // label do menu
        const char* path;   // particula embutida
        kind type;
        float azimuth;      // so objeto: direcao fixa no mundo (graus)
        // defaults (sobrevivem ao apply_blank_profile: sao col/val)
        std::uint8_t r, g, b, a;
        float density, speed, height, size;
    };

    inline constexpr std::array layers{
        descriptor{ "stars", "stars", "particles/embedded/sky_stars_v1.vpcf", kind::dome, 0.0f,
            230, 235, 255, 255, 1.0f, 1.0f, 0.0f, 1.0f },
        descriptor{ "meteors", "shooting stars", "particles/embedded/sky_meteors_v1.vpcf", kind::dome, 0.0f,
            200, 225, 255, 255, 0.6f, 1.0f, 1500.0f, 1.0f },
        descriptor{ "aurora", "aurora", "particles/embedded/sky_aurora_v1.vpcf", kind::dome, 0.0f,
            255, 255, 255, 220, 1.0f, 0.6f, 2000.0f, 1.0f },
        descriptor{ "moon", "moon", "particles/embedded/sky_moon_v1.vpcf", kind::object, 135.0f,
            235, 240, 255, 255, 1.0f, 0.3f, 35.0f, 1.0f },
        descriptor{ "clouds", "clouds", "particles/embedded/sky_clouds_v1.vpcf", kind::dome, 0.0f,
            200, 205, 220, 180, 0.8f, 0.5f, 1200.0f, 1.0f },
        descriptor{ "galaxy", "galaxy", "particles/embedded/sky_galaxy_v1.vpcf", kind::object, 300.0f,
            255, 255, 255, 230, 1.0f, 0.4f, 55.0f, 1.0f },
        // cosmic (tools/skyfx_cosmic). Cor multiplica texturas quase brancas:
        // black hole roxo/azul = "portal". density: black hole = forca da lente
        // (refracao) + detritos; planet = brilho do anel; eclipse = corona/raios.
        descriptor{ "blackhole", "black hole", "particles/embedded/sky_blackhole_v1.vpcf", kind::object, 225.0f,
            255, 175, 105, 255, 1.0f, 1.0f, 24.0f, 1.0f },
        // azimutes longe da lua (135), galaxia (300) e do arco do rainbow (60 +- 42)
        descriptor{ "planet", "ringed planet", "particles/embedded/sky_planet_v1.vpcf", kind::object, 175.0f,
            255, 248, 238, 255, 1.0f, 1.0f, 40.0f, 1.0f },
        descriptor{ "eclipse", "eclipse", "particles/embedded/sky_eclipse_v1.vpcf", kind::object, 345.0f,
            255, 244, 228, 255, 1.0f, 1.0f, 30.0f, 1.0f },
        // light (tools/skyfx_light). birds: cor = a silhueta (escura = morcegos),
        // density = tamanho dos bandos (1 bando a cada 8 s). rainbow: o cone do
        // arco e' assado no vpcf em volta de azimute 60 / elevacao 8 (mudar aqui
        // = mudar RAINBOW_AZIMUTH/ELEVATION no generate.py e recompilar); cor
        // multiplica o espectro, density > 0.6 acende o arco secundario.
        // light shafts: feixes aditivos inclinados, cor = cor da luz.
        descriptor{ "birds", "birds", "particles/embedded/sky_birds_v1.vpcf", kind::dome, 0.0f,
            34, 34, 42, 255, 1.0f, 1.0f, 0.0f, 1.0f },
        descriptor{ "rainbow", "rainbow", "particles/embedded/sky_rainbow_v1.vpcf", kind::object, 60.0f,
            255, 255, 255, 190, 1.0f, 0.5f, 8.0f, 1.0f },
        descriptor{ "lightshafts", "light shafts", "particles/embedded/sky_lightshafts_v1.vpcf", kind::dome, 0.0f,
            255, 236, 196, 150, 1.0f, 0.6f, 0.0f, 1.0f },
        // extra (tools/skyfx_extra). Branco = visual desenhado (cor multiplica).
        // nebula: gas aditivo + poeira escura, cross-fade lento; density = estrelas
        //   embutidas. comet: cabeca + cauda (poeira curva + ion), density = brilho
        //   da cauda. planets: 3 planetas numa linha assada TANGENTE ao azimute 290
        //   (mudar aqui = PLANETS_AZIMUTH no generate.py). constellations: 7 figuras
        //   fixas no domo, density = brilho das linhas. satellites: trilhas retas
        //   assadas + aviao ocasional (density = frequencia). storm: cumulonimbus no
        //   horizonte (elevacao 7 poe a base no horizonte), density = taxa de
        //   relampagos dentro da nuvem. sun: disco + halo + raios lentos.
        // Azimutes longe dos existentes (moon 135, galaxy 300, black hole 225,
        // planet 175, eclipse 345, rainbow 60 +- 42).
        descriptor{ "nebula", "nebula", "particles/embedded/sky_nebula_v1.vpcf", kind::object, 265.0f,
            255, 255, 255, 230, 1.0f, 1.0f, 42.0f, 1.0f },
        descriptor{ "comet", "comet", "particles/embedded/sky_comet_v1.vpcf", kind::object, 110.0f,
            255, 255, 255, 255, 1.0f, 1.0f, 28.0f, 1.0f },
        descriptor{ "planets", "planets", "particles/embedded/sky_planets_v1.vpcf", kind::object, 290.0f,
            255, 255, 255, 255, 1.0f, 1.0f, 16.0f, 1.0f },
        descriptor{ "constellations", "constellations", "particles/embedded/sky_constellations_v1.vpcf", kind::dome, 0.0f,
            255, 255, 255, 255, 1.0f, 1.0f, 0.0f, 1.0f },
        descriptor{ "satellites", "satellites", "particles/embedded/sky_satellites_v1.vpcf", kind::dome, 0.0f,
            255, 255, 255, 255, 1.0f, 1.0f, 0.0f, 1.0f },
        descriptor{ "storm", "distant storm", "particles/embedded/sky_storm_v1.vpcf", kind::object, 160.0f,
            255, 255, 255, 255, 1.0f, 1.0f, 7.0f, 1.0f },
        descriptor{ "sun", "sun", "particles/embedded/sky_sun_v1.vpcf", kind::object, 245.0f,
            255, 255, 255, 255, 1.0f, 1.0f, 30.0f, 1.0f },
    };
    inline constexpr std::size_t k_layer_count{ layers.size( ) };

    // Faixas dos sliders (o runtime clampa nas mesmas).
    inline constexpr float k_density_min{ 0.0f }, k_density_max{ 2.0f };
    inline constexpr float k_speed_min{ 0.1f }, k_speed_max{ 3.0f };
    inline constexpr float k_size_min{ 0.25f }, k_size_max{ 3.0f };
    inline constexpr float k_dome_height_min{ -2000.0f }, k_dome_height_max{ 6000.0f };
    inline constexpr float k_object_elev_min{ 5.0f }, k_object_elev_max{ 85.0f };
    inline constexpr float k_distance_min{ 2000.0f }, k_distance_max{ 20000.0f };
    inline constexpr float k_distance_default{ 8000.0f };

    // Presets: 0 = custom (nao escreve nada). Os outros escrevem TODAS as
    // camadas (ligada/desligada + valores) quando o combo muda.
    struct preset_layer
    {
        bool enabled;
        std::uint8_t r, g, b, a;
        float density, speed, height, size;
    };
    struct preset
    {
        const char* name;
        std::array<preset_layer, k_layer_count> values;
    };

    //                         on     r    g    b    a   dens  spd   height  size
    inline constexpr std::array presets{
        preset{ "custom", {} },
        preset{ "starry night", { {
            { true,  235, 240, 255, 255, 1.40f, 0.8f,    0.0f, 1.00f },   // stars
            { true,  205, 225, 255, 255, 0.50f, 1.0f, 1500.0f, 1.00f },   // shooting stars
            { false,  90, 255, 170, 200, 1.00f, 0.6f, 2000.0f, 1.00f },   // aurora
            { true,  240, 242, 255, 255, 1.00f, 0.2f,   35.0f, 1.00f },   // moon
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },   // clouds
            { false, 190, 150, 255, 220, 1.00f, 0.4f,   55.0f, 1.00f },   // galaxy
        } } },
        preset{ "aurora", { {
            { true,  220, 240, 255, 255, 0.90f, 0.6f,    0.0f, 0.90f },
            { false, 200, 225, 255, 255, 0.40f, 1.0f, 1500.0f, 1.00f },
            { true,   80, 255, 160, 210, 1.30f, 0.5f, 2200.0f, 1.20f },
            { false, 235, 240, 255, 255, 1.00f, 0.3f,   35.0f, 1.00f },
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },
            { false, 190, 150, 255, 220, 1.00f, 0.4f,   55.0f, 1.00f },
        } } },
        preset{ "galaxy", { {
            { true,  210, 200, 255, 255, 1.60f, 0.6f,    0.0f, 0.90f },
            { true,  255, 200, 240, 255, 0.40f, 1.2f, 1800.0f, 1.00f },
            { false,  90, 255, 170, 200, 1.00f, 0.6f, 2000.0f, 1.00f },
            { false, 235, 240, 255, 255, 1.00f, 0.3f,   35.0f, 1.00f },
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },
            { true,  190, 140, 255, 230, 1.20f, 0.5f,   50.0f, 1.40f },
        } } },
        preset{ "meteor shower", { {
            { true,  230, 235, 255, 255, 1.10f, 1.0f,    0.0f, 1.00f },
            { true,  255, 215, 170, 255, 1.80f, 1.6f, 1600.0f, 1.20f },
            { false,  90, 255, 170, 200, 1.00f, 0.6f, 2000.0f, 1.00f },
            { false, 235, 240, 255, 255, 1.00f, 0.3f,   35.0f, 1.00f },
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },
            { false, 190, 150, 255, 220, 1.00f, 0.4f,   55.0f, 1.00f },
        } } },
        preset{ "cloudy moon", { {
            { true,  220, 225, 245, 255, 0.60f, 0.8f,    0.0f, 0.90f },
            { false, 200, 225, 255, 255, 0.40f, 1.0f, 1500.0f, 1.00f },
            { false,  90, 255, 170, 200, 1.00f, 0.6f, 2000.0f, 1.00f },
            { true,  255, 245, 225, 255, 1.00f, 0.2f,   28.0f, 1.30f },
            { true,  170, 175, 195, 170, 1.20f, 0.4f, 1300.0f, 1.20f },
            { false, 190, 150, 255, 220, 1.00f, 0.4f,   55.0f, 1.00f },
        } } },
        preset{ "dreamscape", { {
            { true,  255, 210, 245, 255, 1.30f, 1.0f,    0.0f, 1.10f },
            { true,  170, 230, 255, 255, 0.70f, 1.2f, 1500.0f, 1.00f },
            { true,  200, 120, 255, 200, 1.00f, 0.8f, 2200.0f, 1.10f },
            { true,  255, 225, 250, 255, 1.00f, 0.3f,   40.0f, 1.20f },
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },
            { true,  255, 150, 210, 220, 1.10f, 0.5f,   60.0f, 1.30f },
        } } },
        preset{ "cosmic", { {
            { true,  215, 225, 255, 255, 1.20f, 0.7f,    0.0f, 0.90f },   // stars
            { false, 200, 225, 255, 255, 0.60f, 1.0f, 1500.0f, 1.00f },   // shooting stars
            { false,  90, 255, 170, 200, 1.00f, 0.6f, 2000.0f, 1.00f },   // aurora
            { false, 235, 240, 255, 255, 1.00f, 0.3f,   35.0f, 1.00f },   // moon
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },   // clouds
            { false, 190, 150, 255, 220, 1.00f, 0.4f,   55.0f, 1.00f },   // galaxy
            { true,  255, 175, 105, 255, 1.00f, 1.0f,   24.0f, 1.10f },   // black hole
            { true,  255, 245, 232, 255, 1.00f, 1.0f,   38.0f, 1.00f },   // ringed planet
            { false, 255, 244, 228, 255, 1.00f, 1.0f,   30.0f, 1.00f },   // eclipse
        } } },
        preset{ "eclipse", { {
            { true,  200, 210, 240, 200, 0.70f, 0.6f,    0.0f, 0.80f },
            { false, 200, 225, 255, 255, 0.60f, 1.0f, 1500.0f, 1.00f },
            { false,  90, 255, 170, 200, 1.00f, 0.6f, 2000.0f, 1.00f },
            { false, 235, 240, 255, 255, 1.00f, 0.3f,   35.0f, 1.00f },
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },
            { false, 190, 150, 255, 220, 1.00f, 0.4f,   55.0f, 1.00f },
            { false, 255, 175, 105, 255, 1.00f, 1.0f,   24.0f, 1.00f },
            { false, 255, 248, 238, 255, 1.00f, 1.0f,   40.0f, 1.00f },
            { true,  255, 244, 228, 255, 1.20f, 0.8f,   32.0f, 1.20f },
        } } },
        preset{ "portal", { {
            { true,  220, 200, 255, 255, 1.30f, 0.8f,    0.0f, 0.90f },
            { false, 200, 225, 255, 255, 0.60f, 1.0f, 1500.0f, 1.00f },
            { false,  90, 255, 170, 200, 1.00f, 0.6f, 2000.0f, 1.00f },
            { false, 235, 240, 255, 255, 1.00f, 0.3f,   35.0f, 1.00f },
            { false, 200, 205, 220, 180, 0.80f, 0.5f, 1200.0f, 1.00f },
            { false, 190, 150, 255, 220, 1.00f, 0.4f,   55.0f, 1.00f },
            { true,  150, 110, 255, 255, 1.40f, 1.8f,   30.0f, 1.30f },   // black hole tingido = portal
            { false, 255, 248, 238, 255, 1.00f, 1.0f,   40.0f, 1.00f },
            { false, 255, 244, 228, 255, 1.00f, 1.0f,   30.0f, 1.00f },
        } } },
        // light (tools/skyfx_light). {} = desligada com os defaults do descritor
        // (preset_value), so as camadas usadas tem valores.
        preset{ "sunny day", { {
            {}, {}, {}, {},
            { true,  245, 247, 255, 175, 0.90f, 0.5f, 1300.0f, 1.10f },   // clouds
            {}, {}, {}, {},
            { true,   34,  34,  42, 255, 1.00f, 1.0f,    0.0f, 1.00f },   // birds
            {},                                                            // rainbow
            { true,  255, 238, 200, 140, 1.00f, 0.6f,    0.0f, 1.00f },   // light shafts
        } } },
        preset{ "after the rain", { {
            {}, {}, {}, {},
            { true,  175, 182, 200, 170, 1.10f, 0.4f, 1300.0f, 1.20f },   // clouds
            {}, {}, {}, {},
            { true,   40,  42,  50, 255, 0.60f, 0.9f,    0.0f, 0.90f },   // birds
            { true,  255, 255, 255, 210, 1.20f, 0.5f,    8.0f, 1.10f },   // rainbow (+ secundario)
            { true,  255, 244, 215, 120, 0.80f, 0.5f,    0.0f, 1.10f },   // light shafts
        } } },
        preset{ "spooky night", { {
            { true,  220, 225, 245, 255, 0.90f, 0.8f,    0.0f, 0.90f },   // stars
            {}, {},
            { true,  255, 236, 205, 255, 1.00f, 0.2f,   22.0f, 1.40f },   // moon
            { true,  120, 120, 140, 150, 0.90f, 0.5f, 1300.0f, 1.10f },   // clouds
            {}, {}, {}, {},
            { true,   14,  10,  20, 255, 1.60f, 1.4f,    0.0f, 0.80f },   // birds escuros = morcegos
        } } },
        // extra (tools/skyfx_extra): camadas 12.. = nebula, comet, planets,
        // constellations, satellites, storm, sun.
        preset{ "deep space", { {
            { true,  215, 225, 255, 255, 1.30f, 0.7f,    0.0f, 0.90f },   // stars
            {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
            { true,  255, 255, 255, 230, 1.00f, 1.0f,   42.0f, 1.10f },   // nebula
            { true,  255, 255, 255, 255, 1.00f, 1.0f,   26.0f, 1.00f },   // comet
            { true,  255, 255, 255, 255, 1.00f, 1.0f,   16.0f, 1.00f },   // planets
        } } },
        preset{ "night city sky", { {
            { true,  220, 228, 255, 255, 0.80f, 0.8f,    0.0f, 0.85f },   // stars
            {}, {},
            { true,  240, 242, 255, 255, 1.00f, 0.2f,   38.0f, 0.90f },   // moon
            {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
            { true,  255, 255, 255, 255, 1.00f, 1.0f,    0.0f, 1.00f },   // constellations
            { true,  255, 255, 255, 255, 1.20f, 1.0f,    0.0f, 1.00f },   // satellites (+ aviao)
        } } },
        preset{ "stormy dusk", { {
            {}, {}, {}, {},
            { true,  150, 150, 172, 190, 1.10f, 0.5f, 1300.0f, 1.15f },   // clouds
            {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
            { true,  255, 255, 255, 255, 1.00f, 1.0f,    7.0f, 1.10f },   // distant storm
        } } },
    };
    inline constexpr std::size_t k_preset_count{ presets.size( ) };

    // Entrada omitida no fim de um preset (zero-inicializada: size == 0) =
    // camada desligada mantendo os defaults do descritor. Assim camadas novas
    // no fim da tabela nao obrigam a editar os presets antigos (sem isso o
    // preset gravava cor/alpha/density 0 e a camada religada ficava invisivel).
    [[nodiscard]] constexpr preset_layer preset_value( const preset& p, std::size_t i )
    {
        const auto& v = p.values[ i ];
        if ( v.size > 0.0f ) return v;
        const auto& d = layers[ i ];
        return preset_layer{ false, d.r, d.g, d.b, d.a, d.density, d.speed, d.height, d.size };
    }

    inline constexpr auto layer_names = [ ] {
        std::array<const char*, k_layer_count> out{};
        for ( std::size_t i = 0; i < k_layer_count; ++i ) out[ i ] = layers[ i ].name;
        return out;
    }( );
    inline constexpr auto preset_names = [ ] {
        std::array<const char*, k_preset_count> out{};
        for ( std::size_t i = 0; i < k_preset_count; ++i ) out[ i ] = presets[ i ].name;
        return out;
    }( );

    // Abas do popup do menu. Camada nova cuja chave nao esta na tabela abaixo
    // cai em "more" (a aba so aparece se tiver camada) — nada some do menu.
    enum class group : std::uint8_t { night, cosmic, day, more };
    inline constexpr std::size_t k_group_count{ 4 };
    inline constexpr std::array<const char*, k_group_count> group_names{ "night", "cosmic", "day", "more" };

    [[nodiscard]] constexpr bool same_key( const char* a, const char* b )
    {
        if ( !a || !b ) return false;
        while ( *a && *a == *b ) { ++a; ++b; }
        return *a == *b;
    }

    [[nodiscard]] constexpr group layer_group( std::size_t i )
    {
        struct entry { const char* key; group g; };
        constexpr entry table[ ]{
            { "stars", group::night }, { "meteors", group::night }, { "aurora", group::night },
            { "moon", group::night }, { "galaxy", group::night },
            { "blackhole", group::cosmic }, { "planet", group::cosmic }, { "eclipse", group::cosmic },
            { "clouds", group::day }, { "birds", group::day }, { "rainbow", group::day },
            { "lightshafts", group::day },
            { "constellations", group::night }, { "satellites", group::night },
            { "nebula", group::cosmic }, { "comet", group::cosmic }, { "planets", group::cosmic },
            { "storm", group::day }, { "sun", group::day },
        };
        if ( i >= k_layer_count ) return group::more;
        for ( const auto& e : table )
            if ( same_key( e.key, layers[ i ].key ) ) return e.g;
        return group::more;
    }

} // namespace world_sky
