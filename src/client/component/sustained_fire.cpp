#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "game/game.hpp"
#include "mods.hpp"
#include "weapon/storage.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <shared_mutex>
#include <span>
#include <string>
#include <utils/hook.hpp>

namespace sustained_fire
{
	using asset_names = std::set<std::string, std::less<>>;

	struct profile
	{
		std::map<std::string, std::array<std::optional<std::string>, 3>, std::less<>> surface_effects;
		asset_names empty_reload;
		asset_names aimed_release;
	};

	namespace
	{
		constexpr std::array surfaces = {"floor", "ceiling", "wall"};
		profile active;
		std::shared_mutex mutex;
		std::atomic_uint release_profile{};

		bool is_asset_name(const rapidjson::Value& value)
		{
			return value.IsString() && value.GetStringLength() &&
				std::strlen(value.GetString()) == value.GetStringLength();
		}

		bool read_names(const rapidjson::Value& section, const char* key, asset_names& names)
		{
			const auto it = section.FindMember(key);
			if (it == section.MemberEnd())
			{
				return true;
			}

			if (!it->value.IsArray())
			{
				return false;
			}

			for (const auto& item : it->value.GetArray())
			{
				if (!is_asset_name(item))
				{
					return false;
				}

				names.emplace(item.GetString(), item.GetStringLength());
			}

			return true;
		}

		bool read_surfaces(const rapidjson::Value& section, profile& result)
		{
			const auto it = section.FindMember("surfaceEffects");
			if (it == section.MemberEnd())
			{
				return true;
			}

			if (!it->value.IsObject())
			{
				return false;
			}

			for (auto member = it->value.MemberBegin(); member != it->value.MemberEnd(); ++member)
			{
				const auto& beam = *member;
				if (!is_asset_name(beam.name))
				{
					return false;
				}

				const auto [entry, inserted] = result.surface_effects.try_emplace(beam.name.GetString());
				if (!inserted)
				{
					return false;
				}

				auto& effects = entry->second;
				if (beam.value.IsFalse())
				{
					effects.fill(std::string{});
					continue;
				}

				if (!beam.value.IsObject())
				{
					return false;
				}

				for (std::size_t i = 0; i < surfaces.size(); ++i)
				{
					const auto effect = beam.value.FindMember(surfaces[i]);
					if (effect == beam.value.MemberEnd())
					{
						continue;
					}

					if (effect->value.IsFalse())
					{
						effects[i] = std::string{};
					}
					else if (is_asset_name(effect->value))
					{
						effects[i] = effect->value.GetString();
					}
					else
					{
						return false;
					}
				}
			}

			return true;
		}

		bool has_animation(const asset_names& names, const char* name, const bool alternate)
		{
			std::shared_lock lock(mutex);
			if (names.empty() || !name || !*name)
			{
				return false;
			}

			return alternate ? names.contains(std::string(name) + ":alt") : names.contains(name);
		}

		const game::FxEffectDef* surface_effect(const char* beam_name, const unsigned int surface,
			const game::FxEffectDef* stock_effect)
		{
			if (!beam_name || surface >= surfaces.size())
			{
				return stock_effect;
			}

			std::string name;
			{
				std::shared_lock lock(mutex);
				const auto beam = active.surface_effects.find(beam_name);
				if (beam == active.surface_effects.end() || !beam->second[surface])
				{
					return stock_effect;
				}

				name = *beam->second[surface];
			}

			if (name.empty())
			{
				return nullptr;
			}

			const auto effect = game::DB_FindXAssetHeader(game::ASSET_TYPE_FX, name.c_str(), false);
			if (!effect.data || game::DB_IsXAssetDefault(game::ASSET_TYPE_FX, name.c_str()))
			{
				return stock_effect;
			}

			return static_cast<const game::FxEffectDef*>(effect.data);
		}

		constexpr unsigned int ads_rechamber = 63;
		constexpr unsigned int ads_fire = 7;
		constexpr unsigned int ads_lastshot = 8;
		constexpr unsigned int aimed_rechamber_action = 9;
		constexpr unsigned int toggle_bit = 0x80;

		struct release_animation
		{
			game::DObj* model{};
			unsigned short weapon_id{};
			int start_time{};
			double duration{};
		};

		struct hand_state
		{
			unsigned int profile{};
			bool alternate{};
			release_animation release{};
		};

		hand_state hands[2][2]{};

		bool alternate_mode(const game::mp::playerState_s* ps)
		{
			return (ps->weapFlags & 0x4000) != 0;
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
			if (!has_animation(active.empty_reload, name, alternate) || alternate_mode(ps) != alternate)
			{
				return type;
			}

			const auto anim = game::mp::BG_GetReloadAnim(ps, weapon, alternate, hand, 1, false);
			return game::mp::BG_HasWeaponAnim(ps, anim, hand, false) ? bullet : type;
		}

		double release_duration(const game::mp::playerState_s* ps, const unsigned short weapon_id,
			const int hand, const bool alternate)
		{
			const auto* name = weapon::registered_weapon_name(weapon_id);
			if (!has_animation(active.aimed_release, name, alternate) ||
				!game::mp::BG_HasWeaponAnim(ps, ads_rechamber, hand, false))
			{
				return 0.0;
			}

			const auto* clip = game::mp::BG_GetWeaponAnim(ps, hand, alternate, ads_rechamber, false);
			if (!clip || !std::isfinite(clip->framerate) || clip->framerate <= 0.0f)
			{
				return 0.0;
			}

			return 1000.0 * clip->numframes / clip->framerate;
		}

		void set_release_weight(game::DObj* model, const float weight, const int restart)
		{
			game::mp::XAnimSetGoalWeight(model, ads_rechamber, weight, 0.02f, 1.0f, {}, 0, restart);
		}

		void update_viewmodel_hand(const int local_client, game::mp::cg_t* cg, const int hand)
		{
			if (static_cast<unsigned int>(local_client) >= 2 || static_cast<unsigned int>(hand) >= 2)
			{
				game::mp::CG_UpdateViewmodelHand(local_client, cg, hand);
				return;
			}

			auto& state = hands[local_client][hand];
			const auto profile = release_profile.load();
			if (!profile && !state.release.model)
			{
				game::mp::CG_UpdateViewmodelHand(local_client, cg, hand);
				return;
			}

			const auto& viewmodel = game::mp::cg_viewModelInfo[2 * local_client + hand];
			const auto* ps = &cg->predictedPlayerState;
			const auto* weapon = game::mp::BG_GetViewmodelWeapon(ps);
			const unsigned short weapon_id = weapon ? weapon->weaponIdx : 0;
			const auto previous = viewmodel.weapAnim & ~toggle_bit;
			const bool idle = (ps->weaponState[hand].weapAnim & ~toggle_bit) <= 1;
			const bool alternate = alternate_mode(ps);
			const bool same_profile = std::exchange(state.profile, profile) == profile;
			const bool same_mode = std::exchange(state.alternate, alternate) == alternate;

			double duration = 0.0;
			if (profile && idle && same_mode && (previous == ads_fire || previous == ads_lastshot) &&
				weapon_id && weapon_id == cg->previousWeapon.weaponIdx)
			{
				duration = release_duration(ps, weapon_id, hand, alternate);
			}

			game::mp::CG_UpdateViewmodelHand(local_client, cg, hand);

			auto& release = state.release;
			if ((viewmodel.weapAnim & ~toggle_bit) == aimed_rechamber_action)
			{
				release = {};
				return;
			}

			auto* model = viewmodel.model;
			if (release.model)
			{
				const bool same_weapon = model == release.model && weapon_id == release.weapon_id;
				const auto elapsed = static_cast<std::int64_t>(cg->time) - release.start_time;
				if (same_profile && same_weapon && same_mode && idle && elapsed >= 0 && elapsed < release.duration)
				{
					return;
				}

				if (same_weapon)
				{
					set_release_weight(model, 0.0f, 0);
				}

				release = {};
			}

			if (model && duration > 0.0)
			{
				set_release_weight(model, 1.0f, 1);
				release = {model, weapon_id, cg->time, duration};
			}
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

	profile read_profile(const rapidjson::Value& metadata)
	{
		if (!metadata.IsObject())
		{
			return {};
		}

		const auto it = metadata.FindMember("sustainedFire");
		if (it == metadata.MemberEnd())
		{
			return {};
		}

		profile result;
		const auto& section = it->value;
		if (!section.IsObject() || !read_surfaces(section, result) ||
			!read_names(section, "emptyReload", result.empty_reload) ||
			!read_names(section, "aimedRelease", result.aimed_release))
		{
			console::warn("[Mods] Invalid sustainedFire settings in meta.json.\n");
			return {};
		}

		return result;
	}

	void set_profile(profile value)
	{
		static unsigned int generation{};
		std::unique_lock lock(mutex);
		active = std::move(value);
		release_profile = active.aimed_release.empty() ? 0 : ++generation;
	}

	class component final : public multiplayer_component
	{
	public:
		void post_load() override
		{
			mods::on_mod_changed([](const rapidjson::Value* metadata)
			{
				set_profile(metadata ? read_profile(*metadata) : profile{});
			});
		}

		void post_unpack() override
		{
			constexpr std::uint8_t select[] = {0x4D, 0x85, 0xF6, 0x0F, 0x84, 0xB7, 0, 0, 0, 0x4C, 0x8D, 0xBB, 0xD0, 0, 0, 0};
			constexpr std::uint8_t contact[] = {0x48, 0x8B, 0x53, 0x20, 0x48, 0x83, 0xBA, 0, 2, 0, 0, 0};

			const auto client = !game::environment::is_dedicated();
			const auto surface = client && check_layout(0x158265, select) && check_layout(0x158325, contact);
			const auto clips = weapon::check_call(0x3BFE18, game::mp::BG_HasWeaponAnim.get());
			const auto reload = clips &&
				weapon::check_call(0x3AECDB, game::mp::BG_GetWeaponType.get()) &&
				weapon::check_call(0x3BF458, game::mp::BG_GetReloadAnim.get());
			const auto viewmodel = client && clips &&
				weapon::check_call(0x5D532, game::mp::CG_UpdateViewmodelHand.get()) &&
				weapon::check_call(0xE3D4A, game::mp::XAnimSetGoalWeight.get()) &&
				weapon::check_call(0x1039E4, game::mp::BG_GetViewmodelWeapon.get()) &&
				weapon::check_call(0x3AEF1E, game::mp::BG_GetWeaponAnim.get());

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

			if (viewmodel)
			{
				utils::hook::call(0x5D532_g, update_viewmodel_hand);
			}
		}
	};
}

REGISTER_COMPONENT(sustained_fire::component)
