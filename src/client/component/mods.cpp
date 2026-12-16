#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"
#include "game/content.hpp"
#include "game/ui_scripting/types.hpp"

#include "branding.hpp"
#include "command.hpp"
#include "download.hpp"
#include "fastfiles.hpp"
#include "filesystem.hpp"
#include "mods.hpp"
#include "scheduler.hpp"
#include "ui_scripting.hpp"

#include "console/console.hpp"

#include <utils/cryptography.hpp>
#include <utils/flags.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace mods
{
	static mod_info read_mod_info(const std::string& name, const std::filesystem::path& path,
		rapidjson::Document& document, std::string& data);

	namespace
	{
		std::string loaded_mod;
		std::filesystem::path loaded_mod_path;
		std::string loaded_metadata_hash;
		std::vector<std::function<void(const rapidjson::Value*)>> mod_callbacks;
		bool changing{};

		std::filesystem::path get_mods_directory()
		{
			static const auto path = utils::nt::library{}.get_folder() / "mods";
			return path;
		}

		bool is_safe_mod_name(const std::string& name)
		{
			return !name.empty() && name.back() != '.' && name.back() != ' ' &&
				name.find_first_of("/\\:") == std::string::npos &&
				name.find('\0') == std::string::npos;
		}

		bool is_supported_mod_folder(const std::filesystem::path& path)
		{
			std::error_code error;
			if (!std::filesystem::is_directory(path, error) || error)
			{
				return false;
			}

			error.clear();
			const auto has_scripts = std::filesystem::is_directory(path / "scripts", error) && !error;
			error.clear();
			const auto has_ui_scripts = std::filesystem::is_directory(path / "ui_scripts", error) && !error;
			error.clear();
			const auto has_zone = std::filesystem::is_directory(path / "zone", error) && !error;

			return has_scripts || has_ui_scripts || has_zone;
		}

		bool can_change_mods()
		{
			return !changing && game::environment::uses_multiplayer_binary()
				&& (game::environment::is_dedicated() ? !game::is_server_running() : game::virtual_lobby_loaded());
		}

		bool supports_current_mode(const mod_info& info)
		{
			if (game::environment::is_zombies())
			{
				return info.supports_zm;
			}

			return game::environment::is_multiplayer() && info.supports_mp;
		}

		void invalidate_mode(mod_info& info)
		{
			info.supports_mp = false;
			info.supports_zm = false;
			info.mode.clear();
		}

		std::string read_string_member(const rapidjson::Value& object, const char* key,
			const std::string& fallback = {})
		{
			const auto found = object.FindMember(key);
			if (found != object.MemberEnd() && found->value.IsString())
			{
				return { found->value.GetString(), found->value.GetStringLength() };
			}

			return fallback;
		}

		bool parse_mode(const rapidjson::Value& document, mod_info& info)
		{
			const auto found = document.FindMember("mode");
			if (found == document.MemberEnd())
			{
				return true;
			}

			if (!found->value.IsString())
			{
				return false;
			}

			const std::string value{ found->value.GetString(), found->value.GetStringLength() };
			bool supports_mp = false;
			bool supports_zm = false;
			std::size_t start = 0;

			while (start <= value.size())
			{
				const auto separator = value.find(',', start);
				const auto length = separator == std::string::npos ? std::string::npos : separator - start;
				auto mode = value.substr(start, length);
				
				while (!mode.empty() && std::isspace(static_cast<unsigned char>(mode.front())))
				{
					mode.erase(mode.begin());
				}
				
				while (!mode.empty() && std::isspace(static_cast<unsigned char>(mode.back())))
				{
					mode.pop_back();
				}
				
				std::ranges::transform(mode, mode.begin(), [](const unsigned char character)
				{
					return static_cast<char>(std::tolower(character));
				});

				if (mode == "mp")
				{
					supports_mp = true;
				}
				else if (mode == "zm")
				{
					supports_zm = true;
				}
				else
				{
					return false;
				}

				if (separator == std::string::npos)
				{
					break;
				}
				
				start = separator + 1;
			}

			if (!supports_mp && !supports_zm)
			{
				return false;
			}

			info.supports_mp = supports_mp;
			info.supports_zm = supports_zm;
			info.mode = supports_mp && supports_zm ? "mp, zm" : supports_mp ? "mp" : "zm";
			
			return true;
		}

		void mount_mod(const std::string& name, const std::filesystem::path& path)
		{
			if (!loaded_mod_path.empty())
			{
				filesystem::unregister_path(loaded_mod_path);
				loaded_mod_path.clear();
			}

			loaded_mod = name;
			if (!name.empty())
			{
				loaded_mod_path = path;
				filesystem::register_path(loaded_mod_path);
			}

			rapidjson::Document document;
			std::string data;
			const auto info = read_mod_info(name, path, document, data);
			loaded_metadata_hash = info.valid ? utils::string::to_lower(utils::cryptography::sha256::compute(data, true)) : "";

			for (const auto& callback : mod_callbacks)
			{
				callback(info.valid ? &document : nullptr);
			}

			if (!game::environment::is_dedicated())
			{
				branding::set_mod_name(info.name);
			}
		}

		std::filesystem::path find_installed_mod(const std::string& name)
		{
			const auto path = get_mod_path(name);
			if (path.empty() || !is_supported_mod_folder(path))
			{
				console::warn("[Mods] Expected mods/%s in the game directory with scripts, ui_scripts or zone.\n", name.data());
				return {};
			}

			if (!supports_current_mode(get_mod_info(name, path)))
			{
				const auto mode = game::environment::is_zombies() ? "zm" : "mp";
				console::warn("[Mods] '%s' is not configured for %s mode in meta.json.\n", name.data(), mode);
				return {};
			}

			return path;
		}

		void initialize_mods()
		{
			(void)filesystem::get_search_paths();

			const auto fs_game = utils::flags::get_set_value(L"fs_game");
			if (!fs_game || fs_game->empty())
			{
				return;
			}

			const std::filesystem::path requested = *fs_game;
			const auto name = utils::io::path_to_utf8(requested.filename());
			if (_wcsicmp(requested.parent_path().c_str(), L"mods") != 0 || !is_safe_mod_name(name))
			{
				console::warn("[Mods] Invalid fs_game '%s'. Use +set fs_game mods/<name>.\n",
					utils::io::path_to_utf8(requested).data());
				return;
			}

			if (const auto path = find_installed_mod(name); !path.empty())
			{
				// The initial UI-zone load also loads the selected mod's fastfile.
				mount_mod(name, path);
			}
		}

		bool directory_has_entries(const std::filesystem::path& path)
		{
			std::error_code error;
			if (!std::filesystem::is_directory(path, error))
			{
				if (error && error != std::errc::no_such_file_or_directory)
				{
					console::warn("[Mods] Could not inspect '%s': %s\n", path.string().data(), error.message().data());
				}
				return false;
			}

			std::filesystem::directory_iterator it(path, error);
			if (error)
			{
				if (error != std::errc::no_such_file_or_directory)
				{
					console::warn("[Mods] Could not inspect '%s': %s\n", path.string().data(), error.message().data());
				}
				return false;
			}

			return it != std::filesystem::directory_iterator{};
		}
	}

	std::filesystem::path get_mod_path(const std::string& name)
	{
		if (!is_safe_mod_name(name))
		{
			return {};
		}

		try
		{
			return get_mods_directory() / utils::io::path_from_utf8(name);
		}
		catch (const std::system_error&)
		{
			return {};
		}
	}

	std::string get_loaded_mod()
	{
		return loaded_mod;
	}

	bool is_loaded(const std::string& name)
	{
		if (loaded_mod == name)
		{
			return true;
		}

		const auto current = get_mod_path(loaded_mod);
		const auto requested = get_mod_path(name);
		return !current.empty() && !requested.empty()
			&& CompareStringOrdinal(current.c_str(), -1, requested.c_str(), -1, TRUE) == CSTR_EQUAL;
	}

	std::filesystem::path get_loaded_mod_path()
	{
		return loaded_mod_path;
	}

	std::string get_loaded_metadata_hash()
	{
		return loaded_metadata_hash;
	}

	void on_mod_changed(const std::function<void(const rapidjson::Value*)>& callback)
	{
		mod_callbacks.push_back(callback);
	}

	bool is_changing()
	{
		return changing;
	}

	bool activate(const std::string& name, const std::filesystem::path& path,
		const std::function<void()>& on_loaded)
	{
		if (!can_change_mods())
		{
			return false;
		}

		if (name == loaded_mod && path == loaded_mod_path)
		{
			on_loaded();
			return true;
		}

		mount_mod(name, path);
		changing = true;
		fastfiles::reload_mod_zone([on_loaded]
		{
			if (!game::environment::is_dedicated())
			{
				game::LUI_CoD_Restart(true);
			}

			changing = false;
			scheduler::once(on_loaded, scheduler::main);
		});

		return true;
	}

	std::vector<std::string> get_mod_list()
	{
		std::vector<std::string> result;
		const auto root = get_mods_directory();
		std::error_code error;
		if (!std::filesystem::is_directory(root, error) || error)
		{
			return result;
		}

		for (std::filesystem::directory_iterator it(root, error), end; !error && it != end; it.increment(error))
		{
			std::error_code entry_error;
			if (!it->is_directory(entry_error) || entry_error)
			{
				continue;
			}

			const auto name = utils::io::path_to_utf8(it->path().filename());
			if (is_safe_mod_name(name) && is_supported_mod_folder(it->path()) &&
				supports_current_mode(get_mod_info(name, it->path())))
			{
				result.push_back(name);
			}
		}

		std::ranges::sort(result);
		return result;
	}

	mod_info get_mod_info(const std::string& name)
	{
		return get_mod_info(name, is_loaded(name) ? loaded_mod_path : get_mod_path(name));
	}

	mod_info get_mod_info(const std::string& name, const std::filesystem::path& path)
	{
		rapidjson::Document document;
		std::string data;
		return read_mod_info(name, path, document, data);
	}

	static mod_info read_mod_info(const std::string& name, const std::filesystem::path& path,
		rapidjson::Document& document, std::string& data)
	{
		mod_info info{};
		info.name = name;
		info.description = "No description provided.";

		if (!is_safe_mod_name(name) || !is_supported_mod_folder(path))
		{
			return info;
		}

		if (!utils::io::read_file(path / "meta.json", &data, content::max_manifest_size))
		{
			return info;
		}

		document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(data.data(), data.size());
		if (document.HasParseError() || !document.IsObject() || !parse_mode(document, info))
		{
			invalidate_mode(info);
			return info;
		}

		info.valid = true;
		info.name = content::display_title(read_string_member(document, "name"), name);
		info.description = read_string_member(document, "description", info.description);
		info.author = read_string_member(document, "author");
		info.version = read_string_member(document, "version");

		return info;
	}

	void load(const std::string& name)
	{
		if (!can_change_mods())
		{
			console::warn("[Mods] Mods can only be changed from the Multiplayer or Zombies lobby, before a match starts.\n");
			return;
		}

		const auto path = find_installed_mod(name);
		if (path.empty())
		{
			return;
		}

		if (loaded_mod == name && loaded_mod_path == path)
		{
			return;
		}

		download::clear_selection();
		activate(name, path, [] {});
	}

	void unload()
	{
		if (!can_change_mods())
		{
			console::warn("[Mods] Mods can only be changed from the Multiplayer or Zombies lobby, before a match starts.\n");
			return;
		}

		if (loaded_mod.empty())
		{
			return;
		}

		download::clear_selection();
		activate("", {}, [] {});
	}

	void install_lua_api()
	{
		const auto lua = ui_scripting::get_globals();
		auto mods_table = ui_scripting::table{};
		lua["mods"] = mods_table;

		mods_table["getloaded"] = []()
		{
			return mods::get_loaded_mod();
		};

		mods_table["getloosefiles"] = []()
		{
			const auto s2x_directory = std::filesystem::path{ utils::nt::library{}.get_folder() } / "s2x";
			ui_scripting::table loose_files{};
			loose_files["scripts"] = directory_has_entries(s2x_directory / "scripts");
			loose_files["ui_scripts"] = directory_has_entries(s2x_directory / "ui_scripts");
			return loose_files;
		};

		mods_table["getlist"] = []()
		{
			return mods::get_mod_list();
		};

		mods_table["getinfo"] = [](const std::string& name)
		{
			const auto metadata = mods::get_mod_info(name);
			ui_scripting::table info{};
			info["isvalid"] = metadata.valid;
			info["name"] = metadata.name;
			info["description"] = metadata.description;
			info["author"] = metadata.author;
			info["version"] = metadata.version;
			info["mode"] = metadata.mode;
			return info;
		};

		mods_table["load"] = [](const std::string& name)
		{
			scheduler::once([name]()
			{
				mods::load(name);
			}, scheduler::main);
		};

		mods_table["unload"] = []()
		{
			scheduler::once([]()
			{
				mods::unload();
			}, scheduler::main);
		};
	}

	class component final : public generic_component
	{
	public:
		void post_load() override
		{
			if (game::environment::uses_multiplayer_binary() && !game::environment::is_dedicated())
			{
				ui_scripting::on_start(install_lua_api);
			}
		}

		void post_unpack() override
		{
			if (!game::environment::uses_multiplayer_binary())
			{
				return;
			}

			initialize_mods();

			command::add("loadmod", [](const command::params& params)
			{
				if (params.size() == 2)
				{
					load(params[1]);
				}
			});
			command::add("unloadmod", unload);
		}
	};
}

REGISTER_COMPONENT(mods::component)
