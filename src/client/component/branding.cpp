#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/game.hpp"
#include "version.hpp"

#include "branding.hpp"
#include "scheduler.hpp"

#include <utils/hook.hpp>

namespace branding
{
	namespace
	{
		std::string mod_label;

		void draw_branding()
		{
			constexpr auto x = 5;
			constexpr auto base_font_size = 16;
			const auto show_mod = !mod_label.empty() && (game::UI_InFrontend() || game::virtual_lobby_loaded());
			const auto* placement = show_mod ? game::ScrPlace_GetViewPlacement(game::LOCAL_CLIENT_0) : nullptr;
			// Keep both lines above the lobby tabs in shorter windows.
			const auto font_size = placement
				? std::clamp(static_cast<int>(base_font_size * placement->realViewportSize[1] / 720.0f), 8, base_font_size)
				: base_font_size;
			const auto y = font_size * 1.25f;
			float color[4] = {0.666f, 0.666f, 0.666f, 0.666f};

			const auto* font = game::R_RegisterFont("fonts/fira_mono_regular.ttf", font_size);
			if (!font) return;

			game::R_AddCmdDrawText("S2x: " VERSION, 0x7fffffff, font, 0, 0, font->pixelHeight, x, y, 1.0f, 1.0f, 0.0f, color, nullptr);

			if (show_mod)
			{
				constexpr float mod_color[4] = {0.72f, 0.63f, 0.44f, 0.9f};
				game::R_AddCmdDrawText(mod_label.c_str(), 64, font, 0, 0, font->pixelHeight,
					x, y + static_cast<float>(font->pixelHeight), 1.0f, 1.0f, 0.0f, mod_color, nullptr);
			}
		}

		int multi_byte_to_wide_char_stub(UINT CodePage, DWORD dwFlags, LPCCH lpMultiByteStr, int cbMultiByte, LPWSTR lpWideCharStr, int cchWideChar)
		{
			return MultiByteToWideChar(CodePage, dwFlags, "S2x - Singleplayer", cbMultiByte, lpWideCharStr, cchWideChar);
		}
	}

	void set_mod_name(const std::string& name)
	{
		scheduler::once([name]
		{
			mod_label = name.empty() ? "" : "Mod: " + name;
		}, scheduler::renderer);
	}

	struct component final : generic_component
	{
		void post_unpack() override
		{
			scheduler::loop(draw_branding, scheduler::renderer);

			// Change window title prefix
			if (game::environment::uses_multiplayer_binary())
			{
				if (game::environment::is_zombies())
				{
					utils::hook::copy_string(0xBA6040_g, "S2x - Zombies");
				}
				else
				{
					utils::hook::copy_string(0xBA6040_g, "S2x - Multiplayer");
				}
			}
			else
			{
				utils::hook::call(0x511738_g, multi_byte_to_wide_char_stub);
				utils::hook::nop(0x511738_g + 5, 1);
			}
		}
	};
}

REGISTER_COMPONENT(branding::component)
