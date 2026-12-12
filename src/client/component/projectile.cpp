#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/game.hpp"

#include "gsc/script_extension.hpp"
#include "scripting.hpp"

#include <utils/finally.hpp>
#include <utils/hook.hpp>

namespace projectile
{
	namespace
	{
		using game::mp::gentity_s;

		constexpr unsigned short entitynum_world = 2046;

		struct trace_t
		{
			float fraction;
			char __pad4[0x40 - 0x4];
		};
		static_assert(sizeof(trace_t) == 0x40);
		static_assert(offsetof(trace_t, fraction) == 0);

		const game::symbol<int> level_time{0xA0E571C};
		const game::symbol<int> previous_time{0xA0E5720};
		const game::symbol<void(const float*, const float*, const trace_t*)> scr_add_trace{0x59EA00};
		const game::symbol<void(unsigned int)> scr_add_array_string_indexed{0x68F880};
		const game::symbol<unsigned short(const trace_t*)> trace_get_entity_hit_id{0x647A50};
		const game::symbol<void(gentity_s*)> g_free_entity{0x5C07D0};
		const game::symbol<game::scr_string_t> death{0xA6002EC};

		std::unordered_map<unsigned short, int> impact_handlers;
		utils::hook::detour missile_impact_hook;

		struct impact_context
		{
			gentity_s* missile;
			int use_count;
			std::uint8_t type;
			bool consumed = false;

			bool valid() const
			{
				return missile->useCount == use_count && missile->eType == type;
			}
		};

		impact_context* current_impact = nullptr;

		void set_projectile_impact_handler()
		{
			if (game::Scr_GetNumParam() != 2)
			{
				gsc::scr_error("setprojectileimpacthandler expects a weapon and a function or undefined");
				return;
			}

			const auto weapon = game::mp::G_GetWeaponForName(game::Scr_GetString(0));
			if (!weapon.weaponIdx)
			{
				gsc::scr_error("unknown projectile weapon");
				return;
			}

			if (game::Scr_GetType(1) == game::VAR_UNDEFINED)
			{
				impact_handlers.erase(weapon.weaponIdx);
				return;
			}

			const auto* code = gsc::get_code_pos(1);
			if (!code)
			{
				return;
			}

			const auto handle = code - *game::mp::scr_programBuffer;
			if (handle < 0 || handle > std::numeric_limits<int>::max())
			{
				gsc::scr_error("invalid projectile impact handler");
				return;
			}

			impact_handlers[weapon.weaponIdx] = static_cast<int>(handle);
		}

		void consume_projectile_impact()
		{
			if (game::Scr_GetNumParam() != 1)
			{
				gsc::scr_error("consumeprojectileimpact expects one projectile");
				return;
			}

			if (!current_impact || !current_impact->valid() || game::mp::Scr_GetEntity(0) != current_impact->missile)
			{
				gsc::scr_error("projectile has no active impact");
				return;
			}

			current_impact->consumed = true;
		}

		void add_impact_trace(const trace_t* trace, const float* position)
		{
			// Both endpoints are the contact point so the trace fraction isn't applied twice.
			scr_add_trace(position, position, trace);

			const auto frame_time = *level_time - *previous_time;
			game::Scr_AddInt(*previous_time + static_cast<int>(frame_time * trace->fraction));

			game::VariableUnion key{};
			key.stringValue = game::SL_GetString("time", 0);
			scr_add_array_string_indexed(key.stringValue);
			game::RemoveRefToValue(game::VAR_STRING, key);
		}

		void execute_handler(impact_context& impact, const int handle, const trace_t* trace, const float* position, const float* velocity)
		{
			const auto previous = std::exchange(current_impact, &impact);
			const auto restore = utils::finally([previous]
			{
				current_impact = previous;
			});

			game::Scr_AddVector(velocity);
			add_impact_trace(trace, position);

			const auto thread = game::mp::Scr_ExecEntThread(impact.missile, handle, 2);
			game::RemoveRefToObject(thread);
		}

		bool handle_impact(gentity_s* missile, const trace_t* trace, const float* position, const float* velocity, const int handle)
		{
			const auto hit_id = trace_get_entity_hit_id(trace);
			const auto* hit = hit_id < entitynum_world ? &game::mp::g_entities[hit_id] : nullptr;
			const auto hit_use_count = hit ? hit->useCount : 0;

			impact_context impact{missile, missile->useCount, missile->eType};
			execute_handler(impact, handle, trace, position, velocity);

			if (!impact.valid())
			{
				return true;
			}

			if (!impact.consumed && (!hit || hit->useCount == hit_use_count))
			{
				return false;
			}

			game::Scr_Notify(missile, *death, 0);
			if (impact.valid())
			{
				g_free_entity(missile);
			}

			return true;
		}

		void missile_impact_stub(gentity_s* missile, trace_t* trace, float* direction, float* position, float* velocity, float* end_velocity)
		{
			const auto it = impact_handlers.find(missile->weapon.weaponIdx);
			if (it != impact_handlers.end() && handle_impact(missile, trace, position, velocity, it->second))
			{
				return;
			}

			missile_impact_hook.invoke<void>(missile, trace, direction, position, velocity, end_velocity);
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			gsc::add_function("setprojectileimpacthandler", set_projectile_impact_handler);
			gsc::add_function("consumeprojectileimpact", consume_projectile_impact);

			missile_impact_hook.create(0x56DAF0_g, missile_impact_stub);

			scripting::on_shutdown([](int)
			{
				impact_handlers.clear();
				current_impact = nullptr;
			});
		}
	};
}

REGISTER_COMPONENT(projectile::component)
