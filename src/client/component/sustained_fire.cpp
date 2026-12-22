#include <std_include.hpp>
#include "loader/component_loader.hpp"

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
			if (!game::environment::is_dedicated())
			{
				utils::hook::jump(0x158265_g, utils::hook::assemble(select_surface_effect));
			}

			utils::hook::call(0x3AECDB_g, utils::hook::assemble([](utils::hook::assembler& a)
			{
				a.mov(r8, rsi);
				a.mov(r9d, r15d);
				a.jmp(reinterpret_cast<void*>(empty_reload_type));
			}));
		}
	};
}

REGISTER_COMPONENT(sustained_fire::component)
