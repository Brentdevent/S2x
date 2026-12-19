#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "game/game.hpp"
#include "game/ui_scripting/execution.hpp"
#include "mods.hpp"
#include "scheduler.hpp"
#include "ui_scripting.hpp"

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

		struct binding
		{
			unsigned int object;
			std::uint8_t index;
			std::uint8_t value;
			bool seen;
		};

		std::map<int, binding> bindings;
		std::atomic_bool enabled{};
		std::atomic_bool reset{};
		thread_local bool accepting{};
		bool reported_error{};

		// MP 0x3EB34C resolves a client handle through the same map returned by 0x663E30.
		game::DObj* resolve(const int key, unsigned int& index)
		{
			const auto client = key / handles_per_client;
			if (!game::CL_IsLocalClientInGame(client))
			{
				return nullptr;
			}

			const std::uint16_t* handles{};
			game::DObj* objects{};
			game::mp::Com_GetClientDObjBuffers(&handles, &objects);
			index = handles ? handles[key] : 0;
			if (!objects || !index || index >= *game::mp::client_dobj_count)
			{
				return nullptr;
			}

			auto* object = &objects[index];
			const auto hand = key % handles_per_client - first_hand;
			if (hand >= 0 && game::mp::cg_viewModelInfo[client * 2 + hand].model != object)
			{
				return nullptr;
			}

			return object;
		}

		bool owns(const game::DObj* object, const unsigned int index, const binding& entry)
		{
			if (index != entry.object || object->material_mode != scalar_mode || object->material_index != entry.index)
			{
				return false;
			}

			const auto* params = game::mp::DObjGetMaterialParams(object);
			return params->current == entry.value && params->target == entry.value;
		}

		bool set(const bool view, const float client, const float target, const float value)
		{
			const auto limit = view ? 2 : entity_world;
			if (!accepting || (client != 0 && client != 1) || !(target >= 0 && target < limit) ||
				std::trunc(target) != target || !(value >= 0 && value <= 1))
			{
				return false;
			}

			const int key = static_cast<int>(client) * handles_per_client + static_cast<int>(target) + (view ? first_hand : 0);
			unsigned int index{};
			auto* object = resolve(key, index);
			if (!object)
			{
				return false;
			}

			auto it = bindings.find(key);
			if (object->material_mode && (it == bindings.end() || !owns(object, index, it->second)))
			{
				return false;
			}

			// The engine allocates one of 128 records on first use (MP 0x7C1F80).
			if (!object->material_index)
			{
				const auto& used = game::mp::material_slots[(object->flags & 4) != 0].used;
				if (std::ranges::all_of(used, [](unsigned int word) { return word == UINT_MAX; }))
				{
					return false;
				}
			}

			game::mp::DObjSetMaterialScriptParam(object, value, -1.0f);
			bindings[key] = {index, object->material_index, static_cast<std::uint8_t>(value * 255), true};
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
			if (!enabled || game::virtual_lobby_loaded() || !game::CL_IsLocalClientInGame(game::LOCAL_CLIENT_0))
			{
				bindings.clear();
				return;
			}

			if (reset.exchange(false))
			{
				bindings.clear();
				reported_error = false;
			}

			run_callback();

			// Reset an omitted value only while the object still carries our last write.
			std::erase_if(bindings, [](auto& item)
			{
				auto& entry = item.second;
				if (std::exchange(entry.seen, false))
				{
					return false;
				}

				unsigned int index{};
				auto* object = resolve(item.first, index);
				if (!object || !owns(object, index, entry))
				{
					return true;
				}

				if (entry.value)
				{
					game::mp::DObjSetMaterialScriptParam(object, 0.0f, -1.0f);
					entry.value = 0;
				}
				return false;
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

			ui_scripting::on_start(install_lua_api);
			scheduler::loop(update, scheduler::main);
		}
	};
}

REGISTER_COMPONENT(material_parameters::component)
