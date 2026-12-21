#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "game/game.hpp"
#include "game/ui_scripting/execution.hpp"
#include "mods.hpp"
#include "scheduler.hpp"
#include "ui_scripting.hpp"

#include <bit>
#include <limits>
#include <rapidjson/document.h>
#include <utils/finally.hpp>
#include <utils/hook.hpp>

namespace material_parameters
{
	namespace
	{
		constexpr int entity_world = 2046;
		constexpr int first_hand = 2048;
		constexpr int handles_per_client = 0x841;
		constexpr int scalar_mode = 1;
		constexpr int reserved_material_slots = 32;

		struct binding
		{
			unsigned int object;
			std::uint8_t index;
			std::uint8_t value;
			bool client_pool;
			bool seen;
		};

		utils::hook::detour archive_dobjs_hook;
		std::map<int, binding> bindings;
		std::atomic_bool enabled{};
		std::atomic_bool reset{};
		thread_local bool accepting{};
		bool reported_error{};

		// MP 0x3EB34C resolves a client handle through the same map returned by 0x663E30.
		game::DObj* resolve(const int key, unsigned int& index)
		{
			const std::uint16_t* handles{};
			game::DObj* objects{};
			game::mp::Com_GetClientDObjBuffers(&handles, &objects);
			index = handles ? handles[key] : 0;
			if (!objects || !index || index >= *game::mp::client_dobj_count)
			{
				return nullptr;
			}

			return &objects[index];
		}

		bool owns(const game::DObj* object, const unsigned int index, const binding& entry)
		{
			if (index != entry.object || object->material_mode != scalar_mode || object->material_index != entry.index ||
				((object->flags & 4) != 0) != entry.client_pool)
			{
				return false;
			}

			const auto* params = game::mp::DObjGetMaterialParams(object);
			// An immediate write starts at FLT_MIN (MP 0x7C01D9) and expires at zero (0x7C4B11).
			return (params->duration == 0.0f || params->duration == std::numeric_limits<float>::min()) &&
				params->current == entry.value && params->target == entry.value;
		}

		void release(const int key, const binding& entry)
		{
			unsigned int index{};
			auto* object = resolve(key, index);
			if (object && owns(object, index, entry))
			{
				game::mp::DObjFreeMaterialParams(object);
				object->material_mode = 0;
			}
		}

		void release_bindings()
		{
			for (const auto& [key, entry] : bindings)
			{
				release(key, entry);
			}

			bindings.clear();
		}

		void archive_dobjs_stub()
		{
			// MP 0x664547 restores the same objects into potentially different material slots.
			// Drop our parameters before archival and let the next UI frame submit them again.
			if (game::mp::Sys_IsMainThread())
			{
				release_bindings();
			}

			archive_dobjs_hook.invoke<void>();
		}

		bool set(const bool view, const float client, const float target, const float value)
		{
			const auto limit = view ? 2 : entity_world;
			if (!accepting || (client != 0 && client != 1) || !(target >= 0 && target < limit) ||
				std::trunc(target) != target || !(value >= 0 && value <= 1))
			{
				return false;
			}

			const int local_client = static_cast<int>(client);
			const int id = static_cast<int>(target);
			if (!game::CL_IsLocalClientInGame(local_client))
			{
				return false;
			}

			const int key = local_client * handles_per_client + id + (view ? first_hand : 0);
			unsigned int index{};
			auto* object = resolve(key, index);
			if (!object || (view && game::mp::cg_viewModelInfo[local_client * 2 + id].model != object))
			{
				return false;
			}

			const bool client_pool = (object->flags & 4) != 0;
			if (object->material_index || object->material_mode)
			{
				const auto it = bindings.find(key);
				if (it == bindings.end() || !owns(object, index, it->second))
				{
					return false;
				}
			}
			else
			{
				// The native allocator assumes a free slot. Leave room for stock effects in each pool.
				int available = 0;
				for (const auto word : game::mp::material_slots[client_pool].used)
				{
					available += std::popcount(~word);
				}

				if (available <= reserved_material_slots)
				{
					return false;
				}
			}

			game::mp::DObjSetMaterialScriptParam(object, value, -1.0f);
			bindings[key] = {index, object->material_index, static_cast<std::uint8_t>(value * 255), client_pool, true};
			return true;
		}

		void install_lua_api()
		{
			const auto api = ui_scripting::get_globals().get("mods").as<ui_scripting::table>();
			api["setentitymaterialparam"] = [](float client, float entity, float value)
			{
				return set(false, client, entity, value);
			};
			api["setviewmodelmaterialparam"] = [](float client, float hand, float value)
			{
				return set(true, client, hand, value);
			};
		}

		void run_callback()
		{
			game::LUI_EnterCriticalSection();
			const auto leave = utils::finally(game::LUI_LeaveCriticalSection);
			if (!*game::hks::lui_lua_state)
			{
				reported_error = false;
				return;
			}

			try
			{
				const auto api = ui_scripting::get_globals().get("mods").as<ui_scripting::table>();
				const auto callback = api.get("onmaterialframe");
				if (callback.is<ui_scripting::function>())
				{
					accepting = true;
					const auto finish = utils::finally([] { accepting = false; });
					callback.as<ui_scripting::function>()();
					reported_error = false;
				}
			}
			catch (const std::exception& e)
			{
				if (!reported_error)
				{
					reported_error = true;
					console::error("[Mods] Material parameters: %s\n", e.what());
				}
			}
		}

		void update()
		{
			if (!enabled && bindings.empty())
			{
				return;
			}

			if (game::virtual_lobby_loaded() || !game::CL_IsLocalClientInGame(game::LOCAL_CLIENT_0))
			{
				bindings.clear();
				return;
			}

			if (reset.exchange(false))
			{
				release_bindings();
				reported_error = false;
			}

			if (!enabled)
			{
				return;
			}

			run_callback();

			std::erase_if(bindings, [](auto& item)
			{
				if (std::exchange(item.second.seen, false))
				{
					return false;
				}

				release(item.first, item.second);
				return true;
			});
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_load() override
		{
			if (!game::environment::is_dedicated())
			{
				mods::on_mod_changed([](const rapidjson::Value* metadata)
				{
					enabled = metadata && metadata->IsObject() && metadata->HasMember("materialParameters") &&
						(*metadata)["materialParameters"].IsTrue();
					reset = true;
				});
			}
		}

		void post_unpack() override
		{
			if (game::environment::is_dedicated())
			{
				return;
			}

			auto* site = reinterpret_cast<std::uint8_t*>(0x5FB29_g);
			if (*site != 0xE8 || utils::hook::follow_branch(site) != reinterpret_cast<void*>(game::mp::DObjSetMaterialScriptParam.get()))
			{
				console::warn("[Mods] Unexpected material parameter call. Material parameters disabled.\n");
				return;
			}

			archive_dobjs_hook.create(game::mp::Com_ArchiveDObjs, archive_dobjs_stub);
			ui_scripting::on_start(install_lua_api);
			scheduler::loop(update, scheduler::main);
		}
	};
}

REGISTER_COMPONENT(material_parameters::component)
