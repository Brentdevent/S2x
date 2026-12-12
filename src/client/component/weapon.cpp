#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"

#include "console/console.hpp"
#include "command.hpp"
#include "fastfiles.hpp"
#include "scheduler.hpp"

#include "weapon/storage.hpp"

#include <charconv>

#include <utils/hook.hpp>
#include <utils/string.hpp>

namespace weapon
{
	namespace
	{
		utils::hook::detour g_set_weapon_configstrings_hook;
		utils::hook::detour client_connect_hook;

		constexpr unsigned int weapon_configstring_base = 0x13C9;
		constexpr unsigned int weapon_count_configstring = 0x1B1F;
		unsigned int local_weapon_capacity = stock_slots;

		bool parse_unsigned(const std::string_view text, unsigned int& value)
		{
			const auto* limit = text.data() + text.size();
			const auto [end, error] = std::from_chars(text.data(), limit, value);
			return error == std::errc{} && end == limit;
		}

		// Stock weapon IDs are contiguous. Extra names go after all existing configstrings.
		unsigned int weapon_configstring(const unsigned int id)
		{
			if (id < stock_slots)
			{
				return weapon_configstring_base + id;
			}

			return stock_configstrings + id - stock_slots;
		}

		int is_static_weapon_configstring(const unsigned int index)
		{
			return game::mp::ConfigStringUsesNetConstStrings(weapon_configstring(index - weapon_configstring_base));
		}

		void set_weapon_configstring(const unsigned int index, const char* name)
		{
			game::mp::SV_SetConfigstring(weapon_configstring(index - weapon_configstring_base), name);
		}

		int skip_saved_configstring(const unsigned int index)
		{
			if (index < stock_configstrings)
			{
				return game::mp::ConfigStringUsesNetConstStrings(index);
			}

			// By this point the stock portion of the save has supplied its weapon count.
			// Stock saves have no tail. The previous command-based format used count:hash.
			char text[96]{};
			game::mp::SV_GetConfigstring(weapon_count_configstring, text, sizeof(text));
			unsigned int count{};
			return !parse_unsigned(text, count) || count > expanded_slots || index >= weapon_configstring(count);
		}

		std::unordered_set<unsigned short> get_mod_zone_indices()
		{
			std::unordered_set<unsigned short> indices;
			for (const auto& zone : fastfiles::get_loaded_zones())
			{
				if (fastfiles::is_mod_zone(zone))
				{
					indices.insert(zone.index);
				}
			}

			return indices;
		}

		std::vector<std::string> get_mod_weapons()
		{
			std::vector<std::string> weapons;

			const auto mod_zones = get_mod_zone_indices();
			if (mod_zones.empty())
			{
				return weapons;
			}

			fastfiles::enum_asset_entries(game::ASSET_TYPE_WEAPON, [&](game::XAssetEntry* entry)
			{
				if (!mod_zones.contains(entry->zoneIndex))
				{
					return;
				}

				const auto* name = game::DB_GetXAssetName(&entry->asset);
				if (name && *name && *name != ',' && _stricmp(name, "none") != 0)
				{
					weapons.emplace_back(name);
				}
			}, true);

			std::ranges::sort(weapons);
			return weapons;
		}

		const char* registered_weapon_name(const unsigned int id)
		{
			if (id >= local_weapon_capacity || id > *game::mp::bg_lastParsedWeaponIndex)
			{
				return "";
			}

			const auto def = game::mp::bg_weaponCompleteDefs.get()[id];
			if (!def.data)
			{
				return "";
			}

			game::XAsset asset{game::ASSET_TYPE_WEAPON, def};
			const auto* name = game::DB_GetXAssetName(&asset);
			return name && *name != ',' ? name : "";
		}

		const char* client_weapon_name(const unsigned int index)
		{
			return game::mp::CL_GetConfigString(weapon_configstring(index - weapon_configstring_base));
		}

		constexpr char weapon_capacity_key[] = "s2x_weaponConfigSlots";

		void register_weapon_capacity()
		{
			const auto flags = static_cast<game::DvarFlags>(game::DVAR_FLAG_USERINFO | game::DVAR_FLAG_WRITE);
			game::Dvar_RegisterInt(weapon_capacity_key, local_weapon_capacity, local_weapon_capacity,
				local_weapon_capacity, flags);
		}

		bool supports_weapon_count(const game::mp::client_t& client, const unsigned int count)
		{
			if (client.testClient || client.remoteAddress.type == game::NA_BOT || client.remoteAddress.type == game::NA_LOOPBACK)
			{
				return true;
			}

			const auto* value = game::mp::Info_ValueForKey(client.userinfo, weapon_capacity_key);
			unsigned int client_capacity{};
			return value && parse_unsigned(value, client_capacity) && client_capacity >= count;
		}

		const char* client_connect(const char client_num, const int script_pers_id)
		{
			const auto count = game::mp::BG_GetNumWeapons();
			if (count > stock_slots && !supports_weapon_count((*game::mp::svs_clients)[client_num], count))
			{
				return "This mod requires an S2x client with extended weapon slots.";
			}

			return client_connect_hook.invoke<const char*>(client_num, script_pers_id);
		}

		bool append_client_weapons(const int local_client, const unsigned int current_count, const unsigned int count)
		{
			std::unordered_set<std::string> assigned;
			for (auto id = 1u; id < count; ++id)
			{
				const char* name;
				if (id < stock_slots && id < current_count)
				{
					name = registered_weapon_name(id);
				}
				else
				{
					name = game::mp::CL_GetConfigString(weapon_configstring(id));
				}

				if (!name || !*name || *name == ',' || !assigned.emplace(utils::string::to_lower(name)).second)
				{
					return false;
				}

				if (id >= current_count && game::DB_IsXAssetDefault(game::ASSET_TYPE_WEAPON, name))
				{
					return false;
				}

				if (id >= stock_slots && id < current_count && _stricmp(registered_weapon_name(id), name) != 0)
				{
					return false;
				}
			}

			// CG_SetupWeaponConfigString resolves each name and verifies the ID it receives.
			for (auto id = current_count; id < count; ++id)
			{
				game::mp::CG_SetupWeaponConfigString(local_client, id);
			}

			return game::mp::BG_GetNumWeapons() == count;
		}

		bool register_client_weapons(const int local_client)
		{
			const auto* value = game::mp::CL_GetConfigString(weapon_count_configstring);
			if (!value || !*value)
			{
				set_obituary_weapon_count(stock_slots);
				return true;
			}

			unsigned int host_weapon_count{};
			if (!parse_unsigned(value, host_weapon_count))
			{
				return false;
			}

			if (host_weapon_count <= stock_slots)
			{
				set_obituary_weapon_count(stock_slots);
				return true;
			}

			const auto current_count = game::mp::BG_GetNumWeapons();
			if (!current_count || current_count > host_weapon_count || host_weapon_count > local_weapon_capacity)
			{
				return false;
			}

			if (!append_client_weapons(local_client, current_count, host_weapon_count))
			{
				return false;
			}

			if (current_count < host_weapon_count)
			{
				game::mp::CG_RefreshWeaponHud();
			}

			set_obituary_weapon_count(host_weapon_count);
			return true;
		}

		void execute_initial_server_commands(const int local_client, const int sequence)
		{
			game::mp::CG_ExecuteNewServerCommands(local_client, sequence);

			if (game::SV_Loaded())
			{
				return;
			}

			if (game::virtual_lobby_loaded())
			{
				set_obituary_weapon_count(stock_slots);
				return;
			}

			if (!register_client_weapons(local_client))
			{
				game::Com_Error(game::ERR_DROP, "The host and client weapon lists differ. Load the same mod and client build.");
			}
		}

		void configstring_modified(const int local_client)
		{
			const command::params args;
			unsigned int index{};
			if (!parse_unsigned(args.get(1), index) || index < stock_configstrings || index >= configstring_count)
			{
				game::mp::CG_ConfigStringModified(local_client);
				return;
			}

			const auto id = stock_slots + index - stock_configstrings;
			if (id <= game::mp::BG_GetNumWeapons())
			{
				game::mp::CG_SetupWeaponConfigString(local_client, id);
			}
		}

		int unavailable_weapon_definition(const game::XAssetType type, const char* name)
		{
			if (*game::mp::bg_lastParsedWeaponIndex >= local_weapon_capacity - 1)
			{
				console::warn("Weapon limit reached at ID %u for '%s'.\n", local_weapon_capacity - 1, name);
				return 1;
			}

			return game::DB_IsXAssetDefault(type, name);
		}

		void register_mod_weapons()
		{
			const auto stock_count = *game::mp::bg_lastParsedWeaponIndex;
			const auto weapons = get_mod_weapons();

			for (const auto& name : weapons)
			{
				if (*game::mp::bg_lastParsedWeaponIndex >= local_weapon_capacity - 1)
				{
					console::warn("Weapon limit reached at ID %u for '%s'.\n", local_weapon_capacity - 1, name.c_str());
					break;
				}

				if (game::DB_IsXAssetDefault(game::ASSET_TYPE_WEAPON, name.c_str()))
				{
					console::warn("Missing weapon definition '%s'.\n", name.c_str());
					continue;
				}

				game::mp::BG_GetWeaponIndexForName(name.data(), game::mp::G_RegisterWeapon);
			}

			console::info("[Weapon] %zu mod weapons loaded (%u registered, %u added)\n", weapons.size(),
				*game::mp::bg_lastParsedWeaponIndex, *game::mp::bg_lastParsedWeaponIndex - stock_count);
		}

		void g_set_weapon_configstrings_stub()
		{
			if (local_weapon_capacity == stock_slots || !game::virtual_lobby_loaded())
			{
				register_mod_weapons();
			}

			set_obituary_weapon_count(game::mp::BG_GetNumWeapons());
			g_set_weapon_configstrings_hook.invoke<void>();

			// A fast restart can reuse the server table with a shorter weapon list.
			for (auto id = std::max(stock_slots, game::mp::BG_GetNumWeapons()); id < local_weapon_capacity; ++id)
			{
				game::mp::SV_SetConfigstring(weapon_configstring(id), "");
			}
		}

		bool check_weapon_calls(const bool dedicated)
		{
			if (!check_call(0x55C81E, game::mp::ConfigStringUsesNetConstStrings.get()) ||
				!check_call(0x55C830, game::mp::SV_SetConfigstring.get()) ||
				!check_call(0x576AC2, game::mp::ConfigStringUsesNetConstStrings.get()) ||
				!check_call(0x577FA2, game::mp::ConfigStringUsesNetConstStrings.get()) ||
				!check_call(0xF3D09, game::mp::ClientConnect.get()))
			{
				return false;
			}

			return dedicated || (check_call(0x432081, game::mp::CG_ConfigStringModified.get()) &&
				check_call(0x524C8, game::mp::CL_GetConfigString.get()) &&
				check_call(0x43BB94, game::mp::CG_ExecuteNewServerCommands.get()));
		}

		void setup_weapon_slots()
		{
			if (!check_call(0x3B7084, game::DB_IsXAssetDefault.get()))
			{
				return;
			}

			// Keep the native allocation guard even if the expanded layout is unavailable.
			utils::hook::call(0x3B7084_g, unavailable_weapon_definition);
			fastfiles::reallocate_weapon_pool();

			const auto dedicated = game::environment::is_dedicated();
			if (!check_weapon_calls(dedicated) || !expand_storage(dedicated))
			{
				return;
			}

			local_weapon_capacity = expanded_slots;
			utils::hook::call(0x55C81E_g, is_static_weapon_configstring);
			utils::hook::call(0x55C830_g, set_weapon_configstring);
			utils::hook::call(0x576AC2_g, skip_saved_configstring);
			utils::hook::call(0x577FA2_g, skip_saved_configstring);
			client_connect_hook.create(game::mp::ClientConnect, client_connect);

			if (!dedicated)
			{
				utils::hook::call(0x43BB94_g, execute_initial_server_commands);
				utils::hook::call(0x432081_g, configstring_modified);
				utils::hook::call(0x524C8_g, client_weapon_name);
				scheduler::once(register_weapon_capacity, scheduler::main);
			}
		}
	}

	class component final : public generic_component
	{
	public:
		void post_unpack() override
		{
			if (!game::environment::uses_multiplayer_binary())
			{
				return;
			}

			setup_weapon_slots();
			g_set_weapon_configstrings_hook.create(game::mp::G_SetWeaponConfigstrings, g_set_weapon_configstrings_stub);
		}
	};
}

REGISTER_COMPONENT(weapon::component)
