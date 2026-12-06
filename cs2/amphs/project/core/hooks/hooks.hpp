#pragma once

#include <utilities/hooking/hooking.hpp>

namespace hooks {

	class cheat
	{
	public:
		cheat( ) = delete;

		static bool initialize( );
		static void shutdown( );
		// recalculo nativo do m_flFOVSensitivityAdjust (pelo trampolim do hook)
		static void refresh_fov_sensitivity( std::uintptr_t pawn );
		// fullbright por atributo da view instalado (senao removals cai nas cvars)
		static bool fullbright_ready( );
		// grava a cor do fullbright (hash 0x8310AEF1) num mapa de atributos da view
		static void write_fullbright( std::uintptr_t attrs );

	private:
		static void install_scene_desc_hooks( );

	public:

		static HRESULT __fastcall present( IDXGISwapChain* thisptr, UINT sync_interval, UINT flags );
		static HRESULT __fastcall resize_buffers( IDXGISwapChain* thisptr, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swap_chain_flags );
		static LRESULT __stdcall wnd_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam );
		static void __stdcall om_set_render_targets( ID3D11DeviceContext* ctx, UINT num_views, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv );
		// Profundidade da cena (postfx_depth): OMSetRenderTargetsAndUnorderedAccessViews
		// (vtable 34) tambem liga DSV; ClearDepthStencilView (53) da a convencao do Z.
		static void __stdcall om_set_render_targets_and_uavs( ID3D11DeviceContext* ctx, UINT num_rtvs, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv, UINT uav_start, UINT num_uavs, ID3D11UnorderedAccessView* const* uavs, const UINT* uav_counts );
		static void __stdcall clear_depth_stencil_view( ID3D11DeviceContext* ctx, ID3D11DepthStencilView* dsv, UINT flags, FLOAT depth, UINT8 stencil );
		// postfx_depth: faixa Min/MaxDepth do viewport do 3D (linearizacao da profundidade).
		static void __stdcall rs_set_viewports( ID3D11DeviceContext* ctx, UINT count, const D3D11_VIEWPORT* viewports );
		static void __stdcall ps_set_shader_resources( ID3D11DeviceContext* ctx, UINT start, UINT count, ID3D11ShaderResourceView* const* views );
		// postfx_depth (copia pre-HUD): draws e copias/resolves no immediate context.
		// Instalados so quando a captura de profundidade liga (custo zero sem uso).
		static void __stdcall draw_indexed( ID3D11DeviceContext* ctx, UINT index_count, UINT start_index, INT base_vertex );
		static void __stdcall draw( ID3D11DeviceContext* ctx, UINT vertex_count, UINT start_vertex );
		static void __stdcall draw_indexed_instanced( ID3D11DeviceContext* ctx, UINT index_count, UINT instance_count, UINT start_index, INT base_vertex, UINT start_instance );
		static void __stdcall draw_instanced( ID3D11DeviceContext* ctx, UINT vertex_count, UINT instance_count, UINT start_vertex, UINT start_instance );
		static void __stdcall copy_subresource_region( ID3D11DeviceContext* ctx, ID3D11Resource* dst, UINT dst_sub, UINT x, UINT y, UINT z, ID3D11Resource* src, UINT src_sub, const D3D11_BOX* box );
		static void __stdcall copy_resource( ID3D11DeviceContext* ctx, ID3D11Resource* dst, ID3D11Resource* src );
		static void __stdcall resolve_subresource( ID3D11DeviceContext* ctx, ID3D11Resource* dst, UINT dst_sub, ID3D11Resource* src, UINT src_sub, DXGI_FORMAT format );
		// postfx_depth object snow: estado de blend/depth do motor (gatilho opaco -> translucido).
		static void __stdcall om_set_blend_state( ID3D11DeviceContext* ctx, ID3D11BlendState* state, const FLOAT factor[ 4 ], UINT sample_mask );
		static void __stdcall om_set_depth_stencil_state( ID3D11DeviceContext* ctx, ID3D11DepthStencilState* state, UINT stencil_ref );
		static void __fastcall cmd_interpreter( std::uintptr_t render_thread, std::uintptr_t item, std::uint8_t flag );
		static void __fastcall frame_stage_notify( std::uintptr_t thisptr, int stage );
		static void __fastcall create_move( std::uintptr_t thisptr, int slot, bool active );
		static void __fastcall handle_view_angles( std::uintptr_t thisptr, int a2 );
		static void __fastcall add_entity( std::uintptr_t thisptr, std::uintptr_t entity, std::uint32_t handle );
		static void __fastcall remove_entity( std::uintptr_t thisptr, std::uintptr_t entity, std::uint32_t handle );
		static void __fastcall render_view( std::uintptr_t thisptr );
		static std::uintptr_t __fastcall view_ambient_copy( std::uintptr_t attrs, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4 );
		static std::uintptr_t __fastcall pipeline_csgo_hook( std::uintptr_t thisptr, std::uintptr_t view, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5, std::uintptr_t a6 );
		static std::uintptr_t __fastcall pipeline_csgo_3dsky_hook( std::uintptr_t thisptr, std::uintptr_t view, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5, std::uintptr_t a6 );
		static void __fastcall draw_skybox_array( std::uintptr_t thisptr, std::uintptr_t a2, std::uintptr_t mesh_array, int mesh_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 );
		static std::uintptr_t __fastcall light_scene_object( std::uintptr_t thisptr, std::uintptr_t object, std::uintptr_t a3 );
		static void __fastcall draw_scene_object_array( std::uintptr_t thisptr, std::uintptr_t a2, std::uintptr_t object_array );
		static std::uintptr_t __fastcall draw_scene_object( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 );
		// World Chams 2026-08-08: DrawArray das DEMAIS SceneObjectDescs (licao do
		// vixy antigo — cada desc tem draw proprio; hookar so um pinta o mundo
		// parcial). Instalados dinamicamente por RTTI em install_scene_desc_hooks.
		static std::uintptr_t __fastcall draw_scene_object_desc_0( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 );
		static std::uintptr_t __fastcall draw_scene_object_desc_1( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 );
		static std::uintptr_t __fastcall draw_scene_object_desc_2( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 );
		static std::uintptr_t __fastcall draw_scene_object_desc_3( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 );
		// CAggregateSceneObjectDesc slot 4 (gera as primitivas do aggregate por
		// layer; scenesystem sub_180041F30 build 10-07). Transparent props marca
		// os fragmentos de prop ANTES do culling da layer (world/scene.cpp).
		static char __fastcall aggregate_generate( std::uintptr_t a1, std::uintptr_t object, std::uintptr_t ctx, std::uintptr_t a4 );
		static bool __fastcall is_glowing( std::uintptr_t glow_property );
		static void __fastcall get_glow_color( std::uintptr_t glow_property, float* color );
		// Porte amphs 2026-08-05: game-thread hooks + patch runtime pra fazer o glow
		// aparecer grosso/visivel de longe igual amphs (o hook is_glowing/get_glow_color
		// sozinho da "linha fina que some de perto"). Ver player.glow.cpp/install_extras().
		static void __fastcall glow_pawn_think( std::uintptr_t comp );
		static bool __fastcall glow_near_draw( std::uintptr_t pawn );
		static void __fastcall generate_primitives( std::uintptr_t thisptr, std::uintptr_t scene_object, std::uintptr_t scene_view, std::uintptr_t primitive_buffer );
		static std::uintptr_t __fastcall parse_report_hit( std::uintptr_t thisptr, std::uint8_t deleting );
		static std::uintptr_t __fastcall setup_fog( __m128i* output, int* mode );
		static std::uintptr_t __fastcall set_shader_param( __m128i* map, std::uint32_t hash, __m128i* value );
		static std::uintptr_t __fastcall set_postprocess_vec( __m128i* map, std::uint32_t hash, __m128i* value );
		static void __fastcall override_view( std::uintptr_t thisptr, std::uintptr_t view_setup );
		static void __fastcall update_fov_sensitivity( std::uintptr_t thisptr );
		// Viewmodel FOV/offset bypass + hand rotation (amphs FOV changer)
		static void __fastcall viewmodel_get_offset( void* pawn, float* out_offsets, float* out_fov );
		static void __fastcall viewmodel_update_setup_view( void* self, float* origin, float* angles, bool arg );
		static char __fastcall viewmodel_calc( void* arms, float* origin, float* angles );
		static void __fastcall render_scope( std::uintptr_t a1, std::uintptr_t a2 );
		static bool __fastcall render_crosshair( std::uintptr_t a1 );
		static float __fastcall prepare_scene_material( std::uintptr_t material, void* a2, float a3 );
		// Custom paintkit colors: este hook recebe o CUtlVector de loose vars como
		// argumento, entao da pra injetar os g_vColor0..3 sem midhook.
		static std::uintptr_t __fastcall composite_material_from_vars( void* out, const char* name, void* vec );
		// Registra a ENTIDADE do build corrente (= RegenWeaponSkins2). Sem isto nao
		// da pra saber de qual item e o material, e a faca fica de fora.
		static void __fastcall build_composite_material( std::uintptr_t entity, bool workshop_preview );
		static void __fastcall post_network_data_received( std::uintptr_t thisptr );
		static bool __fastcall draw_overhead( std::uintptr_t pawn, std::uint32_t player_slot );
		static std::uintptr_t __fastcall draw_legs( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5 );
		static bool __fastcall get_transforms_for_hitbox_list( std::uintptr_t a1, std::uintptr_t a2, int* a3 );
		static void __fastcall sort_primitives( std::uintptr_t thisptr, std::uintptr_t a2, std::uintptr_t a3, std::uint32_t a4 );
		static float __fastcall get_inaccuracy( std::uintptr_t thisptr, float* a2, float* a3 );
		static std::uintptr_t __fastcall level_initialization( std::uintptr_t a1, const char* new_map );
		static std::uintptr_t __fastcall level_shutdown( std::uintptr_t a1 );
		static void __fastcall read_frame_input( std::uintptr_t a1, std::uint32_t a2 );
		static void __fastcall process_input_event( std::uintptr_t thisptr, int slot, float frametime );
		static void __fastcall render_smoke( std::uintptr_t a1, std::uintptr_t a2, int a3, int a4, std::uintptr_t a5, std::uintptr_t a6 );
		static std::uintptr_t __fastcall render_smoke_map( std::uintptr_t thisptr, std::size_t size, std::uintptr_t* out_ptr );
		static void __fastcall render_smoke_unmap( std::uintptr_t thisptr, std::uintptr_t ctx, std::size_t size );
		static void __fastcall draw_flash_effect( std::uintptr_t a1, int a2, std::uintptr_t* a3, std::uintptr_t a4, __m128* a5 );
		// removals > flash alpha: write de m_flFlashMaxAlpha na thread do jogo (stage 7).
		static void apply_flash_max_alpha( );
		// Pawn landing effects (sound by fall velocity). Muted in the engine
		// simulations and on the pixel surf catch (the lip counts as a landing).
		static void __fastcall land_effects( std::uintptr_t pawn, float fall_velocity );
		static char __fastcall set_info( std::uintptr_t rcx, std::uintptr_t a2 );
		// Force Crosshair: hook em CCSGO_HudReticle::Apply. Substitui o modo 1 (hide)
		// por 2 (native) quando a config esta ligada. Ver cheat.cpp.
		static void* __fastcall hud_reticle_apply( std::uintptr_t a1, int* a2 );
		// scenesystem CRenderBatchList::Begin (THREAD DE JOB): gatilho do motor do
		// object snow (scene_layers). Devolve o retorno original intacto.
		static std::uintptr_t __fastcall scene_batch_begin( std::uintptr_t batch, std::uintptr_t view, std::uintptr_t layer, std::uint32_t flags, const char* suffix );
		// Frost nativo: teste de "ceu aberto" da geada (features/world/frost.hpp).
		// "keep indoors" responde true sem tracar; senao, original intacto.
		static bool __fastcall frost_sky_test( std::uintptr_t entity, const float* origin );

	private:
		inline static hooking::jmp m_present{};
		inline static hooking::jmp m_resize_buffers{};
		inline static hooking::jmp m_wnd_proc{};
		inline static hooking::jmp m_om_set_render_targets{};
		inline static hooking::jmp m_om_set_render_targets_and_uavs{};
		inline static hooking::jmp m_clear_depth_stencil_view{};
		inline static hooking::jmp m_rs_set_viewports{};
		inline static hooking::jmp m_ps_set_shader_resources{};
		inline static hooking::jmp m_draw_indexed{};
		inline static hooking::jmp m_draw{};
		inline static hooking::jmp m_draw_indexed_instanced{};
		inline static hooking::jmp m_draw_instanced{};
		inline static hooking::jmp m_copy_subresource_region{};
		inline static hooking::jmp m_copy_resource{};
		inline static hooking::jmp m_resolve_subresource{};
		inline static hooking::jmp m_om_set_blend_state{};
		inline static hooking::jmp m_om_set_depth_stencil_state{};
		inline static hooking::jmp m_cmd_interpreter{};
		inline static hooking::jmp m_frame_stage_notify{};
		inline static hooking::jmp m_create_move{};
		inline static hooking::jmp m_handle_view_angles{};
		inline static hooking::jmp m_add_entity{};
		inline static hooking::jmp m_remove_entity{};
		inline static hooking::jmp m_render_view{};
		inline static hooking::jmp m_draw_skybox_array{};
		inline static hooking::jmp m_light_scene_object{};
		inline static hooking::jmp m_draw_scene_object_array{};
		inline static hooking::jmp m_draw_scene_object{};
		inline static std::array<hooking::jmp, 4> m_draw_scene_object_descs{};
		inline static hooking::jmp m_aggregate_generate{};
		inline static hooking::jmp m_is_glowing{};
		inline static hooking::jmp m_get_glow_color{};
		inline static hooking::jmp m_glow_pawn_think{};
		inline static hooking::jmp m_glow_near_draw{};
		inline static hooking::jmp m_generate_primitives{};
		inline static hooking::jmp m_parse_report_hit{};
		inline static hooking::jmp m_setup_fog{};
		inline static hooking::jmp m_set_shader_param{};
		inline static hooking::jmp m_set_postprocess_vec{};
		inline static hooking::jmp m_override_view{};
		inline static hooking::jmp m_update_fov_sensitivity{};
		inline static hooking::jmp m_viewmodel_get_offset{};
		inline static hooking::jmp m_viewmodel_update_setup_view{};
		inline static hooking::jmp m_viewmodel_calc{};
		inline static hooking::jmp m_render_scope{};
		inline static hooking::jmp m_render_crosshair{};
		inline static hooking::jmp m_prepare_scene_material{};
		inline static hooking::jmp m_composite_material_from_vars{};
		inline static hooking::jmp m_build_composite_material{};
		inline static hooking::jmp m_post_network_data_received{};
		inline static hooking::jmp m_draw_overhead{};
		inline static hooking::jmp m_draw_legs{};
		inline static hooking::jmp m_get_transforms_for_hitbox_list{};
		inline static hooking::jmp m_sort_primitives{};
		inline static hooking::jmp m_get_inaccuracy{};
		inline static hooking::jmp m_level_initialization{};
		inline static hooking::jmp m_level_shutdown{};
		inline static hooking::jmp m_read_frame_input{};
		inline static hooking::jmp m_process_input_event{};
		inline static hooking::jmp m_render_smoke{};
		inline static hooking::jmp m_render_smoke_map{};
		inline static hooking::jmp m_render_smoke_unmap{};
		inline static hooking::jmp m_draw_flash_effect{};
		inline static hooking::jmp m_land_effects{};
		inline static hooking::jmp m_set_info{};
		inline static hooking::jmp m_hud_reticle_apply{};
		inline static hooking::jmp m_scene_batch_begin{};
		inline static hooking::jmp m_view_ambient_copy{};
		inline static hooking::jmp m_frost_sky_test{};
		inline static hooking::jmp m_pipeline_csgo{};
		inline static hooking::jmp m_pipeline_csgo_3dsky{};
	};

	class utility
	{
	public:
		utility( ) = delete;

		static bool initialize( );
		static void shutdown( );

		static std::uintptr_t __fastcall service_read( std::uintptr_t a1 );
		static std::intptr_t __fastcall log_internal( std::uintptr_t a1, std::uint32_t channel, std::int32_t severity, std::uintptr_t metadata, const char* message, std::intptr_t* args );

	private:
		inline static hooking::jmp m_service_read{};
		inline static hooking::jmp m_log_internal{};
	};

} // namespace hooks
