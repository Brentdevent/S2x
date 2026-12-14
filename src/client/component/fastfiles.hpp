#pragma once

#include "game/game.hpp"
#include <filesystem>
#include <string_view>

namespace fastfiles
{
	struct zone_info
	{
		unsigned short index;
		std::string name;
		int flags;
	};

	bool is_multiplayer_client();

	void load_zones_with_optional_mod(game::XZoneInfo* zones, unsigned int count, game::DBSyncMode sync_mode);
	bool exists(const std::string& zone);
	bool map_exists(const std::string& map);
	void set_loading_map(std::string_view map);
	void set_session_usermap(const std::string& map, const std::filesystem::path& map_root,
		const std::filesystem::path& mod_root);
	std::filesystem::path get_session_usermap_arena();
	std::vector<std::filesystem::path> get_usermap_directories(const std::string& map);
	std::vector<std::filesystem::path> get_usermap_directories(const std::string& map,
		const std::vector<std::filesystem::path>& roots);
	bool is_zone_loaded(const std::string& zone);
	bool try_load_zone(const std::string& zone, int alloc_flags);

	bool is_mod_zone(const zone_info& info);
	std::string get_zone_name(unsigned int index);
	std::vector<zone_info> get_loaded_zones();
	bool is_stock_lua_file(const game::LuaFile& file);
	void forget_custom_zones(const std::vector<std::string>& names);

	void enum_asset_entries(game::XAssetType type, const std::function<void(game::XAssetEntry*)>& callback,
		bool include_override);
	void get_asset_counts(int (&counts)[game::ASSET_TYPE_COUNT]);
	void reallocate_weapon_pool();
	int get_pool_size(game::XAssetType type);

	void reload_mod_zone(const std::function<void()>& on_loaded);
}
