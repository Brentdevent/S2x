#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"

#include <utils/hook.hpp>

namespace fullbright
{
	namespace
	{
		enum fullbright_mode : int
		{
			off,
			unlit,
			no_dynamic_lights,
			wireframe,
		};

		enum technique_type : int
		{
			technique_unlit = 8,
			technique_wireframe_solid = 32,
		};

		game::dvar_t* r_fullbright{};

		utils::hook::detour r_clear_scene_view_hook;
		utils::hook::detour r_init_draw_method_hook;
		utils::hook::detour r_update_front_end_dvar_options_hook;

		void r_clear_scene_view_stub(const game::LocalClientNum_t local_client_num)
		{
			r_clear_scene_view_hook.invoke<void>(local_client_num);

			if (r_fullbright->current.integer == no_dynamic_lights)
			{
				// R_ClearSceneView reloads both limits from the dvars for each view.
				*game::mp::scene_spot_light_limit = 0;
				*game::mp::scene_omni_light_limit = 0;
			}
		}

		void r_init_draw_method_stub()
		{
			r_init_draw_method_hook.invoke<void>();

			const auto mode = r_fullbright->current.integer;
			if (mode != unlit && mode != wireframe)
			{
				return;
			}

			const auto technique = mode == unlit ? technique_unlit : technique_wireframe_solid;
			game::gfxDrawMethod->baseTechType = technique;
			game::gfxDrawMethod->emissiveTechType = technique;
			game::gfxDrawMethod->forceTechType = technique;
		}

		void r_update_front_end_dvar_options_stub()
		{
			if (r_fullbright->modified)
			{
				game::Dvar_ClearModified(r_fullbright);
				game::R_SyncRenderThread();

				game::R_InitDrawMethod();
			}

			r_update_front_end_dvar_options_hook.invoke<void>();
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			if (game::environment::is_dedicated())
			{
				return;
			}

			r_fullbright = game::Dvar_RegisterInt("r_fullbright", off, off, wireframe, game::DVAR_FLAG_SAVED);

			utils::hook::detour::create_batch({
				{r_clear_scene_view_hook, game::R_ClearSceneView, r_clear_scene_view_stub},
				{r_init_draw_method_hook, game::R_InitDrawMethod, r_init_draw_method_stub},
				{r_update_front_end_dvar_options_hook, game::R_UpdateFrontEndDvarOptions, r_update_front_end_dvar_options_stub}
			});
		}
	};
}

REGISTER_COMPONENT(fullbright::component)
