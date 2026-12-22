#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "game/game.hpp"
#include "weapon/animation_config.hpp"
#include "weapon/storage.hpp"

#include <utils/hook.hpp>

namespace sustained_fire
{
	namespace
	{
		namespace config = weapon::animation_config;

		const game::FxEffectDef* surface_effect(const char* beam_name, const unsigned int surface,
			const game::FxEffectDef* stock_effect)
		{
			const auto name = config::get_surface_effect(beam_name, surface);
			if (!name)
			{
				return stock_effect;
			}

			if (name->empty())
			{
				return nullptr;
			}

			const auto effect = game::DB_FindXAssetHeader(game::ASSET_TYPE_FX, name->c_str(), false);
			if (!effect.data || game::DB_IsXAssetDefault(game::ASSET_TYPE_FX, name->c_str()))
			{
				return stock_effect;
			}

			return static_cast<const game::FxEffectDef*>(effect.data);
		}

		int empty_reload_type(const game::Weapon* weapon, const bool alternate, const game::mp::playerState_s* ps,
			const int hand)
		{
			constexpr int bullet = 1;
			const auto type = game::mp::BG_GetWeaponType(weapon, alternate);
			if (type == bullet || !weapon->weaponIdx)
			{
				return type;
			}

			const auto* name = weapon::registered_weapon_name(weapon->weaponIdx);
			if (!config::has_empty_reload(name, alternate) || weapon::alternate_mode(ps) != alternate)
			{
				return type;
			}

			const auto anim = game::mp::BG_GetReloadAnim(ps, weapon, alternate, hand, 1, false);
			return game::mp::BG_HasWeaponAnim(ps, anim, hand, false) ? bullet : type;
		}

		bool check_layout(const std::uint32_t site, const std::span<const std::uint8_t> expected)
		{
			const auto* code = reinterpret_cast<const void*>(game::relocate(site));
			if (std::memcmp(code, expected.data(), expected.size()) == 0)
			{
				return true;
			}

			console::warn("Unexpected beam surface effect layout at 0x%X.\n", site);
			return false;
		}

		void select_surface_effect(utils::hook::assembler& a)
		{
			const auto skip_residue = a.new_label();
			a.mov(rcx, qword_ptr(rbx, 0x20));
			a.mov(rcx, qword_ptr(rcx));
			a.mov(edx, ebp);
			a.mov(r8, r14);

			// The stock spacing threshold in xmm3 is still live at this site.
			a.sub(rsp, 16);
			a.movdqu(ptr(rsp), xmm3);
			a.call_aligned(sustained_fire::surface_effect);
			a.movdqu(xmm3, ptr(rsp));
			a.add(rsp, 16);

			a.mov(r14, rax);
			a.test(r14, r14);
			a.jz(skip_residue);
			a.jmp(0x15826E_g);

			a.bind(skip_residue);
			a.jmp(0x158325_g);
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			constexpr std::uint8_t select[] = {0x4D, 0x85, 0xF6, 0x0F, 0x84, 0xB7, 0, 0, 0, 0x4C, 0x8D, 0xBB, 0xD0, 0, 0, 0};
			constexpr std::uint8_t contact[] = {0x48, 0x8B, 0x53, 0x20, 0x48, 0x83, 0xBA, 0, 2, 0, 0, 0};

			const auto client = !game::environment::is_dedicated();
			const auto surface = client && check_layout(0x158265, select) && check_layout(0x158325, contact);
			const auto reload = weapon::check_animation_clips() &&
				weapon::check_call(0x3AECDB, game::mp::BG_GetWeaponType.get()) &&
				weapon::check_call(0x3BF458, game::mp::BG_GetReloadAnim.get());

			if (surface)
			{
				utils::hook::jump(0x158265_g, utils::hook::assemble(select_surface_effect));
			}

			if (reload)
			{
				utils::hook::call(0x3AECDB_g, utils::hook::assemble([](utils::hook::assembler& a)
				{
					a.mov(r8, rsi);
					a.mov(r9d, r15d);
					a.jmp(reinterpret_cast<void*>(empty_reload_type));
				}));
			}
		}
	};
}

REGISTER_COMPONENT(sustained_fire::component)
