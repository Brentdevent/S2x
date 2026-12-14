#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "game/game.hpp"
#include "game/ui_scripting/types.hpp"
#include "mods.hpp"
#include "ui_scripting.hpp"
#include "weapon/storage.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <utils/hook.hpp>

namespace sustained_fire
{
	using asset_names = std::set<std::string, std::less<>>;

	struct viewmodel_animations
	{
		std::array<std::string, 2> idle;
		std::map<unsigned int, std::string> tracks;
	};

	struct profile
	{
		std::map<std::string, std::array<std::optional<std::string>, 3>, std::less<>> surface_effects;
		asset_names empty_reload;
		asset_names aimed_release;
		std::map<std::string, std::shared_ptr<const viewmodel_animations>, std::less<>> viewmodels;
	};

	namespace
	{
		constexpr unsigned int rechamber = 6;
		constexpr unsigned int rechamber_alt = 7;
		constexpr unsigned int reload_start_alt = 8;
		constexpr unsigned int reload_start = 24;
		constexpr unsigned int reload_end = 25;
		constexpr unsigned int hybrid_on = 48;
		constexpr unsigned int hybrid_off = 49;
		constexpr unsigned int ads_rechamber = 63;
		constexpr unsigned int multiple_reload = 90;
		constexpr unsigned int fast_multiple_reload = 98;
		constexpr unsigned int last_multiple_reload = 105;

		constexpr std::array surfaces = {"floor", "ceiling", "wall"};
		profile active;
		std::shared_mutex mutex;
		std::atomic_uint viewmodel_profile{};
		std::atomic_bool animations_enabled{};
		bool sampling_available{};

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

		constexpr unsigned int ads_fire = 7;
		constexpr unsigned int ads_lastshot = 8;
		constexpr unsigned int aimed_rechamber_action = 9;
		constexpr unsigned int toggle_bit = 0x80;
		constexpr unsigned int no_animation = ~0u;

		constexpr std::array idle_names = {"idle", "emptyIdle"};

		unsigned int animation_slot(const std::string_view name)
		{
			static const std::map<std::string, unsigned int, std::less<>> slots = []
			{
				std::map<std::string, unsigned int, std::less<>> result =
				{
					{"RECHAMBER_ALT", rechamber_alt},
					{"RELOAD_START_ALT", reload_start_alt},
					{"HYBRID_SIGHT_ON", hybrid_on},
					{"HYBRID_SIGHT_OFF", hybrid_off},
					{"ADS_RECHAMBER", ads_rechamber}
				};

				// Leave the first clip in each reload sequence to the game.
				for (unsigned int i = 1; i <= last_multiple_reload - fast_multiple_reload; ++i)
				{
					const auto suffix = std::to_string(i + 1);
					result.emplace("RELOAD_MULTIPLE_" + suffix, multiple_reload + i);
					result.emplace("RELOAD_MULTIPLE_FAST_" + suffix, fast_multiple_reload + i);
				}

				return result;
			}();

			const auto it = slots.find(name);
			return it == slots.end() ? 0 : it->second;
		}

		bool read_viewmodel(const rapidjson::Value& object, viewmodel_animations& result, const bool aimed_release)
		{
			if (!object.IsObject())
			{
				return false;
			}

			const auto reservations = object.FindMember("reservations");
			const bool nested = reservations != object.MemberEnd();
			const auto& tracks = nested ? reservations->value : object;
			if (!tracks.IsObject())
			{
				return false;
			}

			asset_names clips;
			for (auto it = tracks.MemberBegin(); it != tracks.MemberEnd(); ++it)
			{
				const std::string_view name(it->name.GetString(), it->name.GetStringLength());
				if (!nested && (name == "idle" || name == "emptyIdle"))
				{
					continue;
				}

				const auto slot = animation_slot(name);
				if (!slot || (aimed_release && slot == ads_rechamber) || !is_asset_name(it->value))
				{
					return false;
				}

				const auto* clip = it->value.GetString();
				if (!clips.emplace(clip).second || !result.tracks.emplace(slot, clip).second)
				{
					return false;
				}
			}

			std::size_t count = nested ? 1 : clips.size();
			for (std::size_t i = 0; i < idle_names.size(); ++i)
			{
				const auto it = object.FindMember(idle_names[i]);
				if (it == object.MemberEnd())
				{
					continue;
				}

				if (!is_asset_name(it->value) || clips.contains(it->value.GetString()))
				{
					return false;
				}

				result.idle[i] = it->value.GetString();
				++count;
			}

			return !clips.empty() && count == object.MemberCount();
		}

		bool read_viewmodels(const rapidjson::Value& section, profile& result)
		{
			if (!section.IsObject())
			{
				return false;
			}

			for (auto it = section.MemberBegin(); it != section.MemberEnd(); ++it)
			{
				if (!is_asset_name(it->name))
				{
					return false;
				}

				const auto* name = it->name.GetString();
				auto config = std::make_shared<viewmodel_animations>();
				if (!read_viewmodel(it->value, *config, result.aimed_release.contains(name)) ||
					!result.viewmodels.emplace(name, std::move(config)).second)
				{
					return false;
				}
			}

			return true;
		}

		struct playback
		{
			unsigned int slot{};
			const game::XAnimParts* clip{};
			double position{};
			float rate{};
			bool controlled{};
		};

		struct playback_controls
		{
			std::shared_ptr<const viewmodel_animations> config;
			std::map<std::string, playback> tracks;
		};

		std::array<std::array<playback_controls, 2>, 2> controls{};

		using animation_clips = std::array<const game::XAnimParts*, last_multiple_reload + 1>;
		using animation_times = std::array<float, last_multiple_reload + 1>;

		struct animation_state
		{
			game::DObj* model{};
			void* tree{};
			unsigned short weapon_id{};
			char player{};
			int last_time{};
			animation_clips applied{};
		};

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
			bool updated{};
			release_animation release{};
			animation_state animation{};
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

		const game::XAnimParts* get_clip(const game::mp::playerState_s* ps, const int hand, const unsigned int slot)
		{
			if (!game::mp::BG_HasWeaponAnim(ps, slot, hand, false))
			{
				return nullptr;
			}

			return game::mp::BG_GetWeaponAnim(ps, hand, alternate_mode(ps), slot, false);
		}

		bool playback_action(const unsigned int action)
		{
			return action <= 3 || action == ads_fire || action == ads_lastshot;
		}

		bool matches_clip(const game::XAnimParts* clip, const std::string& name)
		{
			return clip && clip->name && clip->numframes && !name.empty() && name == clip->name;
		}

		animation_clips resolve_tracks(const game::mp::playerState_s* ps, const int hand,
			const viewmodel_animations& config)
		{
			animation_clips clips{};
			for (const auto& [slot, name] : config.tracks)
			{
				const auto* clip = get_clip(ps, hand, slot);
				if (matches_clip(clip, name))
				{
					clips[slot] = clip;
				}
			}

			if ((clips[rechamber_alt] || clips[ads_rechamber]) && get_clip(ps, hand, rechamber))
			{
				clips[rechamber_alt] = clips[ads_rechamber] = nullptr;
			}

			if ((clips[hybrid_on] && !clips[hybrid_off] && get_clip(ps, hand, hybrid_off)) ||
				(clips[hybrid_off] && !clips[hybrid_on] && get_clip(ps, hand, hybrid_on)))
			{
				clips[hybrid_on] = clips[hybrid_off] = nullptr;
			}

			const bool multiple = config.tracks.lower_bound(multiple_reload) != config.tracks.end();
			if ((multiple || clips[reload_start_alt]) &&
				(get_clip(ps, hand, reload_start) || get_clip(ps, hand, reload_end)))
			{
				clips[reload_start_alt] = nullptr;
				std::fill(clips.begin() + multiple_reload, clips.end(), nullptr);
			}
			else if (multiple)
			{
				for (auto slot = multiple_reload; slot <= last_multiple_reload; ++slot)
				{
					if (!clips[slot] && get_clip(ps, hand, slot))
					{
						std::fill(clips.begin() + multiple_reload, clips.end(), nullptr);
						break;
					}
				}
			}

			return clips;
		}

		std::shared_ptr<const viewmodel_animations> get_animations(const unsigned short weapon_id, const bool alternate)
		{
			const auto* name = weapon::registered_weapon_name(weapon_id);
			if (!name || !*name)
			{
				return {};
			}

			std::shared_lock lock(mutex);
			const auto it = alternate ? active.viewmodels.find(std::string(name) + ":alt") : active.viewmodels.find(name);
			return it == active.viewmodels.end() ? nullptr : it->second;
		}

		void sample_tracks(playback_controls& input, animation_clips& clips, const std::int64_t elapsed,
			animation_times& times)
		{
			for (auto& [name, track] : input.tracks)
			{
				const auto* clip = clips[track.slot];
				if (track.clip != clip)
				{
					track = {track.slot, clip};
				}

				if (!track.controlled)
				{
					clips[track.slot] = nullptr;
					continue;
				}

				if (track.rate && elapsed > 0)
				{
					track.position += static_cast<double>(elapsed) * track.rate / 1000.0;
					track.position -= std::floor(track.position);
				}

				times[track.slot] = static_cast<float>(track.position);
			}
		}

		void update_animations(hand_state& state, const int local_client, const game::mp::cg_t* cg, const int hand,
			const game::mp::viewModelInfo_t& viewmodel, const unsigned short weapon_id, const bool reset)
		{
			auto& animation = state.animation;
			auto* model = viewmodel.model;
			const auto* ps = &cg->predictedPlayerState;
			const bool playing = model && weapon_id && ps->health != 0 && (ps->flags & 0xC000) == 0x8000;
			auto config = playing ? get_animations(weapon_id, state.alternate) : nullptr;
			if (!config && !animation.model)
			{
				return;
			}

			auto* tree = model ? game::mp::DObjGetTree(model) : nullptr;
			if (!tree)
			{
				config.reset();
			}

			const auto elapsed = static_cast<std::int64_t>(cg->time) - animation.last_time;
			const bool same_model = model && model == animation.model && tree && tree == animation.tree &&
				weapon_id == animation.weapon_id;
			const bool restart = reset || !same_model || ps->clientNum != animation.player || elapsed < 0;
			const auto action = ps->weaponState[hand].weapAnim & ~toggle_bit;
			const auto current = viewmodel.weapAnim & ~toggle_bit;
			const bool idle = action <= 1 && (current <= 1 || viewmodel.weapAnim == no_animation);
			const bool available = idle || (playback_action(action) && playback_action(current));

			auto clips = config ? resolve_tracks(ps, hand, *config) : animation_clips{};
			animation_times times{};
			{
				std::unique_lock lock(mutex);
				auto& input = controls[local_client][hand];
				if (state.profile != viewmodel_profile)
				{
					config.reset();
					clips = {};
				}

				if (restart || config != input.config)
				{
					input = {config};
					if (config)
					{
						for (const auto& [slot, name] : config->tracks)
						{
							input.tracks.emplace(name, playback{slot});
						}
					}
				}

				sample_tracks(input, clips, elapsed, times);
			}

			if (!same_model)
			{
				animation.applied = {};
			}

			if (current == aimed_rechamber_action || state.release.model)
			{
				animation.applied[ads_rechamber] = nullptr;
				clips[ads_rechamber] = nullptr;
			}

			animation.model = config || (same_model && !available) ? model : nullptr;
			animation.tree = tree;
			animation.weapon_id = weapon_id;
			animation.player = ps->clientNum;
			animation.last_time = cg->time;

			if (!available)
			{
				return;
			}

			if (config && idle && !state.release.model && !config->idle[action].empty())
			{
				const auto* clip = get_clip(ps, hand, action + 1);
				if (matches_clip(clip, config->idle[action]))
				{
					game::mp::XAnimSetGoalWeight(model, action + 1, 1.0f, 0.08f, 1.0f, {}, 0, 0);
				}
			}

			for (unsigned int slot = 0; slot < clips.size(); ++slot)
			{
				auto& applied = animation.applied[slot];
				if (clips[slot])
				{
					game::mp::XAnimSetGoalWeight(model, slot, 1.0f, 0.0f, 0.0f, {}, 0, 0);
					game::mp::XAnimSetTime(tree, slot, times[slot]);
					applied = clips[slot];
				}
				else if (applied && std::exchange(applied, nullptr) == get_clip(ps, hand, slot))
				{
					game::mp::XAnimSetGoalWeight(model, slot, 0.0f, 0.0f, 0.0f, {}, 0, 0);
				}
			}
		}

		void update_viewmodel_hand(const int local_client, game::mp::cg_t* cg, const int hand)
		{
			if (static_cast<unsigned int>(local_client) >= 2 || static_cast<unsigned int>(hand) >= 2)
			{
				game::mp::CG_UpdateViewmodelHand(local_client, cg, hand);
				return;
			}

			auto& state = hands[local_client][hand];
			const auto profile = viewmodel_profile.load();
			if (!profile && !state.release.model && !state.animation.model)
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
				duration = 0.0;
			}

			auto* model = viewmodel.model;
			if (release.model)
			{
				const bool same_weapon = model == release.model && weapon_id == release.weapon_id;
				const auto elapsed = static_cast<std::int64_t>(cg->time) - release.start_time;
				if (!same_profile || !same_weapon || !same_mode || !idle || elapsed < 0 || elapsed >= release.duration)
				{
					if (same_weapon)
					{
						set_release_weight(model, 0.0f, 0);
					}

					release = {};
				}
			}

			if (model && duration > 0.0 && !release.model)
			{
				set_release_weight(model, 1.0f, 1);
				release = {model, weapon_id, cg->time, duration};
			}

			if (sampling_available && (animations_enabled || state.animation.model))
			{
				state.updated = true;
				update_animations(state, local_client, cg, hand, viewmodel, weapon_id, !same_profile || !same_mode);
			}
		}

		void update_viewmodels(const int local_client)
		{
			game::mp::CG_UpdateViewmodels(local_client);

			if (static_cast<unsigned int>(local_client) >= 2)
			{
				return;
			}

			for (int hand = 0; hand < 2; ++hand)
			{
				auto& state = hands[local_client][hand];
				if (std::exchange(state.updated, false) || !state.profile || !state.animation.model)
				{
					continue;
				}

				std::unique_lock lock(mutex);
				controls[local_client][hand] = {};
				state.profile = 0;
			}
		}

		enum class playback_command
		{
			time,
			rate,
			clear
		};

		void reset_playback()
		{
			std::unique_lock lock(mutex);
			controls = {};
		}

		bool set_playback(const float local_client, const std::string& clip, const playback_command command,
			const float value = 0.0f)
		{
			if (!sampling_available || (local_client != 0 && local_client != 1) || clip.empty() || !std::isfinite(value) ||
				(command == playback_command::time && (value < 0 || value > 1)) ||
				(command == playback_command::rate && std::abs(value) > 64))
			{
				return false;
			}

			bool matched = false;
			std::unique_lock lock(mutex);
			for (auto& hand : controls[static_cast<int>(local_client)])
			{
				const auto it = hand.tracks.find(clip);
				if (it == hand.tracks.end() || !it->second.clip)
				{
					continue;
				}

				auto& track = it->second;
				if (command != playback_command::rate)
				{
					track.position = value;
				}

				track.rate = command == playback_command::rate ? value : 0;
				track.controlled = command != playback_command::clear;
				matched = true;
			}

			return matched;
		}

		void install_lua_api()
		{
			reset_playback();

			const auto mods_table = ui_scripting::get_globals().get("mods").as<ui_scripting::table>();
			mods_table["setviewmodeltime"] = [](const float client, const std::string& clip, const float time)
			{
				return set_playback(client, clip, playback_command::time, time);
			};

			mods_table["setviewmodelrate"] = [](const float client, const std::string& clip, const float rate)
			{
				return set_playback(client, clip, playback_command::rate, rate);
			};

			mods_table["clearviewmodelanim"] = [](const float client, const std::string& clip)
			{
				return set_playback(client, clip, playback_command::clear);
			};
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

		profile result;
		const auto it = metadata.FindMember("sustainedFire");
		if (it != metadata.MemberEnd())
		{
			const auto& section = it->value;
			if (!section.IsObject() || !read_surfaces(section, result) ||
				!read_names(section, "emptyReload", result.empty_reload) ||
				!read_names(section, "aimedRelease", result.aimed_release))
			{
				console::warn("[Mods] Invalid sustainedFire settings in meta.json.\n");
				result = {};
			}
		}

		const auto animations = metadata.FindMember("viewmodelAnimations");
		if (animations != metadata.MemberEnd() && !read_viewmodels(animations->value, result))
		{
			console::warn("[Mods] Invalid viewmodelAnimations settings in meta.json.\n");
			result.viewmodels.clear();
		}

		return result;
	}

	void set_profile(profile value)
	{
		static unsigned int generation{};
		std::unique_lock lock(mutex);
		active = std::move(value);
		controls = {};

		animations_enabled = !active.viewmodels.empty();
		viewmodel_profile = active.aimed_release.empty() && active.viewmodels.empty() ? 0 : ++generation;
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

			if (client)
			{
				ui_scripting::on_start(install_lua_api);
			}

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
				sampling_available = weapon::check_call(0xFC73F, game::mp::DObjGetTree.get()) &&
					weapon::check_call(0xFC74D, game::mp::XAnimSetTime.get()) &&
					weapon::check_call(0x49DE9, game::mp::CG_UpdateViewmodels.get()) &&
					weapon::check_call(0x699F1, game::mp::CG_UpdateViewmodels.get());
				if (sampling_available)
				{
					utils::hook::call(0x49DE9_g, update_viewmodels);
					utils::hook::call(0x699F1_g, update_viewmodels);
				}

				utils::hook::call(0x5D532_g, update_viewmodel_hand);
			}
		}
	};
}

REGISTER_COMPONENT(sustained_fire::component)
