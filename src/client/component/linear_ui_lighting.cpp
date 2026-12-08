#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/game.hpp"

#include <utils/hook.hpp>

namespace linear_ui_lighting
{
	namespace
	{
		utils::hook::detour build_tone_map_constants_hook;

		void build_tone_map_constants_stub(game::GfxViewInfo* view)
		{
			build_tone_map_constants_hook.invoke<void>(view);

			if (view->tone_map_mode == game::GfxToneMapMode::linear)
			{
				// Linear mode skips luminance measurement. UI3D multiplies this value by 16;
				// cancel that scale so the paper map and cursor retain their input colours.
				view->tone_map_constants.exposure.scene_luminance = 1.0f / 16.0f;
			}
		}
	}

	class component final : public generic_component
	{
	public:
		void post_unpack() override
		{
			if (!game::environment::uses_multiplayer_binary() || game::environment::is_dedicated())
			{
				return;
			}

			build_tone_map_constants_hook.create(0xF0E00_g, build_tone_map_constants_stub);
		}
	};
}

REGISTER_COMPONENT(linear_ui_lighting::component)
