#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "command.hpp"
#include "console/console.hpp"

#include "game/game.hpp"
#include "game/content.hpp"
#include "game/ui_scripting/execution.hpp"
#include "game/ui_scripting/debug.hpp"

#include "fastfiles.hpp"
#include "filesystem.hpp"
#include "headquarters.hpp"
#include "party.hpp"
#include "party_client.hpp"
#include "ui_scripting.hpp"

#include <utils/hook.hpp>
#include <utils/io.hpp>
#include <utils/finally.hpp>
#include <utils/string.hpp>

namespace ui_scripting
{
	namespace
	{
		std::unordered_map<game::hks::cclosure*, std::function<arguments(const function_arguments& args)>> converted_functions;
		std::vector<std::function<void()>> start_callbacks;

		utils::hook::detour hks_start_hook;
		utils::hook::detour hks_shutdown_hook;
		utils::hook::detour hks_package_require_hook;

		struct script
		{
			std::string name;
			std::string root;
		};

		struct globals_s
		{
			std::string in_require_script;
			std::vector<script> loaded_scripts;
			bool load_raw_script{};
			std::string raw_script_name{};
			std::vector<std::string> script_stack{};
		};

		std::unordered_map<game::hks::lua_State*, globals_s> state_globals{};
		thread_local game::hks::lua_State* active_lua_state{};
		std::atomic_bool custom_ui_scripts{};

		enum class library_filter
		{
			remove,
			keep_only,
		};

		void filter_lua_library(const size_t address, const library_filter filter,
			const std::initializer_list<std::string_view> names)
		{
			const auto entries = reinterpret_cast<const game::hks::luaL_Reg*>(address);
			const auto keep_listed = filter == library_filter::keep_only;
			std::vector<game::hks::luaL_Reg> allowed_entries;

			for (auto entry = entries; entry->name; ++entry)
			{
				const auto is_listed = std::ranges::find(names, entry->name) != names.end();

				if (is_listed == keep_listed)
				{
					allowed_entries.push_back(*entry);
				}
			}

			// HKS stops registering functions at the first entry with a null name.
			allowed_entries.push_back({});
			utils::hook::copy(address, allowed_entries.data(), allowed_entries.size() * sizeof(*entries));
		}

		void restrict_lua_libraries()
		{
			// Every menu VM starts from these registration tables, including after lui_restart.
			const auto library_openers = game::select(0xB53C90, 0x8684A0);
			const auto base_functions = game::select(0xB53EB0, 0x8686C0);
			const auto string_functions = game::select(0xB53740, 0x867F50);
			const auto debug_functions = game::select(0xB540E0, 0x8688F0);
			const auto os_functions = game::select(0xB54570, 0x868D80);
			const auto package_functions = game::select(0xB54690, 0x868EA0);
			const auto package_loaders = game::select(0xB546C0, 0x868ED0);
			const auto profile_functions = game::select(0xB54710, 0x868F20);

			filter_lua_library(library_openers, library_filter::remove, { "io", "havokscript" });
			filter_lua_library(base_functions, library_filter::remove,
				{ "dofile", "load", "loadfile", "loadstring", "getfenv", "setfenv", "newproxy" });
			filter_lua_library(string_functions, library_filter::remove, { "dump" });

			filter_lua_library(debug_functions, library_filter::keep_only, { "traceback" });
			filter_lua_library(os_functions, library_filter::keep_only,
				{ "clock", "clockpersecond", "rawclock", "time", "date", "difftime" });

			// WWII installs its own game-asset loader alongside preload.
			filter_lua_library(package_functions, library_filter::keep_only, { "seeall" });
			filter_lua_library(package_loaders, library_filter::keep_only, { "preload" });

			filter_lua_library(profile_functions, library_filter::remove, { "graphheap", "memorystats" });
		}

		std::string normalize_script_path(std::string path)
		{
			if (!path.empty() && path[0] == '@')
			{
				path.erase(path.begin());
			}

			std::ranges::replace(path, '\\', '/');
			return path;
		}

		globals_s& get_globals(game::hks::lua_State* state)
		{
			return state_globals[state];
		}

		bool is_loaded_script(const globals_s& globals, const std::string& name)
		{
			const auto normalized_name = normalize_script_path(name);
			return std::ranges::any_of(globals.loaded_scripts, [&normalized_name](const auto& loaded_script)
			{
				return loaded_script.name == normalized_name;
			});
		}

		std::string select_require_script(const globals_s& globals, const std::string& hks_script)
		{
			if (is_loaded_script(globals, hks_script))
			{
				return hks_script;
			}

			if (!globals.script_stack.empty())
			{
				return globals.script_stack.back();
			}

			return hks_script;
		}

		bool is_script_in_directory(const std::filesystem::path& file, const std::filesystem::path& directory)
		{
			const auto belongs_to_directory = [](const std::filesystem::path& relative)
			{
				return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
			};

			if (!belongs_to_directory(file.lexically_relative(directory)))
			{
				return false;
			}

			// Check the resolved path as well, since a junction can lead outside the script directory.
			std::error_code error;
			const auto resolved_relative = std::filesystem::relative(file, directory, error);

			return !error && belongs_to_directory(resolved_relative);
		}

		bool is_utf8_script_name(const std::string& name)
		{
			// Loose paths use UTF-8. Packed asset names can use the author's Windows code page.
			return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.c_str(), -1, nullptr, 0) > 0;
		}

		std::string get_root_script(globals_s& globals, const std::string& name)
		{
			const auto normalized_name = normalize_script_path(name);

			for (const auto& loaded_script : globals.loaded_scripts)
			{
				if (loaded_script.name == normalized_name)
				{
					return loaded_script.root;
				}
			}

			if (normalized_name.find("ui_scripts/") == std::string::npos || !is_utf8_script_name(normalized_name))
			{
				return {};
			}

			const auto file = utils::io::path_from_utf8(normalized_name);
			const auto contains_script = [&file](const auto& root)
			{
				return is_script_in_directory(file, root / "ui_scripts");
			};

			if (std::ranges::any_of(filesystem::get_search_paths(), contains_script)
				&& utils::io::file_exists(file.wstring()))
			{
				globals.loaded_scripts.push_back({ normalized_name, normalized_name });

				return normalized_name;
			}

			return {};
		}

		std::string find_local_script(const std::string& folder, const std::string& name)
		{
			if (name.empty() || name.front() == '/'
				|| name.find("..") != std::string::npos || name.find(':') != std::string::npos
				|| !is_utf8_script_name(name))
			{
				return {};
			}

			const auto directory = utils::io::path_from_utf8(folder);
			std::vector<std::string> candidates{};

			const auto add_candidate = [&](std::string path)
			{
				path = normalize_script_path(std::move(path));
				if (!path.ends_with(".lua"))
				{
					path += ".lua";
				}

				if (std::ranges::find(candidates, path) == candidates.end())
				{
					candidates.push_back(std::move(path));
				}
			};

			add_candidate(folder + "/" + name);

			auto module_name = name;
			const auto has_lua_extension = module_name.ends_with(".lua");
			if (has_lua_extension)
			{
				module_name.resize(module_name.size() - 4);
			}

			std::ranges::replace(module_name, '.', '/');
			if (has_lua_extension)
			{
				module_name += ".lua";
			}

			add_candidate(folder + "/" + module_name);

			if (const auto slash = module_name.find('/'); slash != std::string::npos)
			{
				add_candidate(folder + "/" + module_name.substr(slash + 1));
			}

			if (const auto slash = module_name.find_last_of('/'); slash != std::string::npos)
			{
				add_candidate(folder + "/" + module_name.substr(slash + 1));
			}

			for (const auto& candidate : candidates)
			{
				const auto file = utils::io::path_from_utf8(candidate);
				std::error_code error;

				if (is_script_in_directory(file, directory) && std::filesystem::is_regular_file(file, error))
				{
					return candidate;
				}
			}

			return {};
		}

		table get_globals()
		{
			const auto state = *game::hks::lui_lua_state;
			return state->globals.v.table;
		}

		void print_error(const std::string& error)
		{
			console::error("************** LUI script execution error **************\n");
			console::error("%s\n", error.data());
			console::error("********************************************************\n");
		}

		void print_loading_script(const std::string& name)
		{
			console::info("Loading LUI script '%s'\n", name.data());
		}

		std::string get_current_script(game::hks::lua_State* state)
		{
			game::hks::lua_Debug info{};
			game::hks::hksi_lua_getstack(state, 1, &info);
			game::hks::hksi_lua_getinfo(state, "nSl", &info);
			return info.short_src;
		}

		bool is_base_ui_script(const std::filesystem::path& file)
		{
			const auto in_ui_scripts = [](const std::filesystem::path& relative)
			{
				return !relative.empty() && _wcsicmp(relative.begin()->c_str(), L"ui_scripts") == 0;
			};

			for (const auto& root : filesystem::get_base_search_paths())
			{
				if (in_ui_scripts(file.lexically_relative(root)))
				{
					// A loose require can reach a mod through a directory link.
					std::error_code error;
					const auto relative = std::filesystem::relative(file, root, error);
					return !error && in_ui_scripts(relative);
				}
			}

			return false;
		}

		int load_buffer(game::hks::lua_State* state, const std::string& name, const std::string& data)
		{
			const auto sharing_mode = state->m_global->m_bytecodeSharingMode;
			state->m_global->m_bytecodeSharingMode = game::hks::HKS_BYTECODE_SHARING_ON;
			const auto _0 = utils::finally([&]()
			{
				state->m_global->m_bytecodeSharingMode = sharing_mode;
			});

			game::hks::HksCompilerSettings compiler_settings{};
			const auto result = debug::load_buffer(state, &compiler_settings, name, data);
			if (result == 0 && !custom_ui_scripts && game::environment::uses_multiplayer_binary()
				&& !is_base_ui_script(utils::io::path_from_utf8(name)))
			{
				custom_ui_scripts = true;
			}

			return result;
		}

		std::string get_load_error(game::hks::lua_State* state, const std::ptrdiff_t top, const int result)
		{
			if (state->m_apistack.top - state->m_apistack.bottom > top)
			{
				const auto& error = state->m_apistack.top[-1];

				if (error.t == game::hks::TSTRING && error.v.str)
				{
					return error.v.str->m_data;
				}
			}

			return utils::string::va("Lua returned %d with no string error message", result);
		}

		void load_script(const std::string& name, const std::string& data)
		{
			const auto state = *game::hks::lui_lua_state;
			auto& globals = get_globals(state);

			const auto normalized_name = normalize_script_path(name);

			const auto previous_active_state = active_lua_state;
			auto previous_require_script = globals.in_require_script;
			const auto previous_depth = globals.script_stack.size();
			const auto top = state->m_apistack.top - state->m_apistack.bottom;

			const auto restore_state = utils::finally([&]()
			{
				state->m_apistack.top = state->m_apistack.bottom + top;
				globals.script_stack.resize(previous_depth);
				globals.in_require_script.swap(previous_require_script);
				active_lua_state = previous_active_state;
			});

			active_lua_state = state;
			globals.in_require_script = normalized_name;
			globals.loaded_scripts.push_back({ normalized_name, normalized_name });
			globals.script_stack.push_back(normalized_name);

			const auto load_result = load_buffer(state, normalized_name, data);

			if (load_result != 0)
			{
				print_error(get_load_error(state, top, load_result));

				return;
			}

			if (state->m_apistack.top - state->m_apistack.bottom <= top ||
				(state->m_apistack.top[-1].t != game::hks::TIFUNCTION &&
					state->m_apistack.top[-1].t != game::hks::TCFUNCTION))
			{
				print_error(utils::string::va("Failed to load '%s': compiled chunk is not a function", normalized_name.data()));

				return;
			}

			const auto result = game::hks::hksi_lua_pcall(state, 0, 0, 0);

			if (result != 0)
			{
				print_error(get_load_error(state, top, result));
			}
		}

		void load_scripts(const std::filesystem::path& script_dir)
		{
			if (!utils::io::directory_exists(script_dir))
			{
				return;
			}

			const auto scripts = utils::io::list_files(script_dir);

			for (const auto& script : scripts)
			{
				const auto init_script = script / "__init__.lua";
				std::string data{};

				if (std::filesystem::is_directory(script)
					&& is_script_in_directory(init_script, script_dir)
					&& utils::io::read_file(init_script, &data, content::max_script_size))
				{
					print_loading_script(utils::io::path_to_utf8(script));
					load_script(utils::io::path_to_utf8(init_script), data);
				}
			}
		}

		void setup_functions()
		{
			const auto lua = get_globals();

			using game = table;
			auto game_type = game();
			lua["game"] = game_type;

			game_type["issingleplayer"] = [](const game&)
			{
				return ::game::environment::is_singleplayer();
			};

			game_type["ismultiplayer"] = [](const game&)
			{
				return ::game::environment::is_multiplayer();
			};
		}

		void run_start_callbacks()
		{
			for (const auto& callback : start_callbacks)
			{
				try
				{
					callback();
				}
				catch (const std::exception& e)
				{
					console::error("Failed to run LUI start callback: %s\n", e.what());
				}
			}
		}

		void enable_globals()
		{
			const auto lua = get_globals();
			const auto metatable = lua["getmetatable"](lua)[0];

			if (metatable.is<table>())
			{
				metatable.as<table>().set("__newindex", game::hks::HksObject{ game::hks::TNIL, {} });
			}
			else
			{
				lua["setmetatable"](lua, table{});
			}
		}

		void start()
		{
			get_globals(*game::hks::lui_lua_state) = {};
			const auto lua = get_globals();

			enable_globals();
			setup_functions();

			lua["print"] = function(reinterpret_cast<game::hks::lua_function>(game::hks::base_print.get()));
			lua["table"]["unpack"] = lua["unpack"];
			lua["luiglobals"] = lua;

			for (const auto& path : filesystem::get_search_paths_rev())
			{
				load_scripts(path / "ui_scripts");

				if (!game::environment::uses_multiplayer_binary())
				{
					load_scripts(path / "ui_scripts" / "sp");
				}
				else
				{
					load_scripts(path / "ui_scripts" / "mp");
				}
			}

			run_start_callbacks();
		}

		void try_start()
		{
			try
			{
				start();
			}
			catch (const std::exception& e)
			{
				console::error("Failed to load LUI scripts: %s\n", e.what());
			}
		}

		bool in_remote_headquarters()
		{
			if (!game::environment::is_multiplayer() || !game::virtual_lobby_loaded())
			{
				return false;
			}

			auto* party_data = game::Lobby_GetPartyData(headquarters::party_type);
			return party_client::has_headquarters_session(party_data)
				&& party::loaded_map_name() == headquarters::map_name
				&& party::loaded_gametype() == headquarters::gametype;
		}

		void hks_start_stub(const bool frontend, const bool cg)
		{
			const auto _0 = utils::finally(&try_start);

			// A full map restart clears the frontend flag. HQ needs requires.FrontEndMP
			// to register its HUD, vendor indicators and Supply Drops widget.
			hks_start_hook.invoke<void>(frontend || in_remote_headquarters(), cg);
		}

		void hks_shutdown_stub()
		{
			active_lua_state = nullptr;
			converted_functions.clear();
			state_globals.clear();
			debug::clear();

			hks_shutdown_hook.invoke<void>();
			custom_ui_scripts = false;
		}

		int hks_package_require_stub(game::hks::lua_State* state)
		{
			int result{};

			try
			{
				auto& globals = get_globals(state);

				const auto hks_script = normalize_script_path(get_current_script(state));
				const auto script = select_require_script(globals, hks_script);
				const auto root = get_root_script(globals, script);

				const auto previous_active_state = active_lua_state;
				auto previous_require_script = globals.in_require_script;
				auto previous_raw_script_name = globals.raw_script_name;
				const auto previous_load_raw_script = globals.load_raw_script;

				const auto restore_state = utils::finally([&]()
				{
					globals.in_require_script.swap(previous_require_script);
					globals.raw_script_name.swap(previous_raw_script_name);
					globals.load_raw_script = previous_load_raw_script;
					active_lua_state = previous_active_state;
				});

				active_lua_state = state;
				globals.in_require_script = root;
				globals.load_raw_script = false;
				globals.raw_script_name.clear();

				const auto nargs = static_cast<int>(state->m_apistack.top - state->m_apistack.base);
				reserve_stack(state, 1);
				game::hks::hksi_lua_pushcclosure(state,
					reinterpret_cast<game::hks::lua_function>(hks_package_require_hook.get_original()),
					0, "require", 0, 0);

				const auto closure = state->m_apistack.top[-1];

				std::memmove(state->m_apistack.base + 1, state->m_apistack.base,
					static_cast<size_t>(nargs) * sizeof(game::hks::HksObject));
				state->m_apistack.base[0] = closure;

				// Catch Lua's nonlocal jump before restoring the require context.
				result = game::hks::hksi_lua_pcall(state, nargs, 1, 0);
			}
			catch (const std::exception& e)
			{
				reserve_stack(state, 1);
				game::hks::hksi_lua_pushlstring(state, e.what(), static_cast<int>(std::strlen(e.what())));
				result = game::hks::HKS_ERRRUN;
			}

			if (result != 0)
			{
				game::hks::hksi_lua_error(state);
			}

			return 1;
		}

		game::XAssetHeader db_find_x_asset_header_stub(game::XAssetType type, const char* name, int allow_create_default)
		{
			game::XAssetHeader header{ .luaFile = nullptr };

			if (!active_lua_state || !name)
			{
				return game::DB_FindXAssetHeader(type, name, allow_create_default);
			}

			if (type != game::ASSET_TYPE_LUAFILE)
			{
				return game::DB_FindXAssetHeader(type, name, allow_create_default);
			}

			auto& globals = get_globals(active_lua_state);

			const auto require_script = normalize_script_path(globals.in_require_script);

			if (require_script.empty() || !is_loaded_script(globals, require_script))
			{
				return game::DB_FindXAssetHeader(type, name, allow_create_default);
			}

			const auto folder_end = require_script.find_last_of('/');
			if (folder_end == std::string::npos)
			{
				return game::DB_FindXAssetHeader(type, name, allow_create_default);
			}

			const auto folder = require_script.substr(0, folder_end);
			const auto name_ = normalize_script_path(name);
			const auto target_script = find_local_script(folder, name_);

			if (!target_script.empty())
			{
				globals.load_raw_script = true;
				globals.raw_script_name = target_script;
				header.luaFile = reinterpret_cast<game::LuaFile*>(1);
				return header;
			}

			return game::DB_FindXAssetHeader(type, name, allow_create_default);
		}

		int load_packaged_script(game::hks::lua_State* state, void* compiler_options,
			void* reader, void* reader_data, const char* chunk_name)
		{
			// Both native file loaders pass the resolved LuaFile to the HKS reader.
			if (!custom_ui_scripts && game::environment::uses_multiplayer_binary()
				&& !fastfiles::is_stock_lua_file(*static_cast<const game::LuaFile*>(reader_data)))
			{
				custom_ui_scripts = true;
			}

			return game::hks::load(state, compiler_options, reader, reader_data, chunk_name);
		}

		int hks_load_stub(game::hks::lua_State* state, void* compiler_options,
			void* reader, void* reader_data, const char* chunk_name)
		{
			try
			{
				auto& globals = get_globals(state);
				const auto previous_active_state = active_lua_state;

				const auto restore_state = utils::finally([&]()
				{
					active_lua_state = previous_active_state;
				});

				active_lua_state = state;

				if (globals.load_raw_script)
				{
					globals.load_raw_script = false;

					const auto script_name = std::exchange(globals.raw_script_name, {});
					const auto require_root = globals.in_require_script;
					std::string data;
					if (!utils::io::read_file(utils::io::path_from_utf8(script_name), &data, content::max_script_size))
					{
						throw std::runtime_error("Could not read UI script: " + script_name);
					}

					const auto result = load_buffer(state, script_name, data);

					if (result == 0)
					{
						globals.loaded_scripts.push_back({ script_name, require_root });

						return result;
					}
				}
				else
				{
					return load_packaged_script(state, compiler_options, reader, reader_data, chunk_name);
				}
			}
			catch (const std::exception& e)
			{
				reserve_stack(state, 1);
				game::hks::hksi_lua_pushlstring(state, e.what(), static_cast<int>(std::strlen(e.what())));
			}

			// Preserve the compiler error instead of the loader's generic "unable to load module".
			game::hks::hksi_lua_error(state);
			return game::hks::HKS_ERRFILE;
		}

		int main_handler(game::hks::lua_State* state)
		{
			const auto value = state->m_apistack.base[-1];
			if (value.t != game::hks::TCFUNCTION)
			{
				return 0;
			}

			const auto closure = value.v.cClosure;
			if (!converted_functions.contains(closure))
			{
				return 0;
			}

			const auto& function = converted_functions[closure];

			try
			{
				const auto args = get_return_values(state);
				const auto results = function(args);

				for (const auto& result : results)
				{
					push_value(state, result.get_raw());
				}

				return static_cast<int>(results.size());
			}
			catch (const std::exception& e)
			{
				reserve_stack(state, 1);
				game::hks::hksi_lua_pushlstring(state, e.what(), static_cast<int>(std::strlen(e.what())));
			}

			game::hks::hksi_lua_error(state);
			return 0;
		}

		int hks_base_printf_stub(const char* fmt, ...)
		{
			char buffer[4096]{};

			va_list args;
			va_start(args, fmt);
			const auto len = vsnprintf_s(buffer, sizeof(buffer), _TRUNCATE, fmt, args);
			va_end(args);

			if (len > 0)
			{
				console::info("[LUI] %s\n", buffer);
			}

			return len;
		}
	}

	table get_globals()
	{
		const auto state = *game::hks::lui_lua_state;
		return state->globals.v.table;
	}

	bool has_custom_ui_scripts()
	{
		return custom_ui_scripts;
	}

	game::hks::cclosure* convert_function(const std::function<arguments(const function_arguments&)>& f)
	{
		reserve_stack(*game::hks::lui_lua_state, 1);
		const auto closure = game::hks::cclosure_Create(main_handler);
		converted_functions[closure] = f;

		return closure;
	}

	void on_start(const std::function<void()>& callback)
	{
		start_callbacks.push_back(callback);
	}

	class component final : public generic_component
	{
	public:

		void post_unpack() override
		{
			restrict_lua_libraries();

			if (game::environment::is_dedicated())
			{
				return;
			}

			debug::initialize();

			utils::hook::call(game::select(0x309B7B, 0x17E16B), db_find_x_asset_header_stub);
			utils::hook::call(game::select(0x309CBC, 0x17E2AC), db_find_x_asset_header_stub);
			utils::hook::call(game::select(0x309CFF, 0x17E2EF), hks_load_stub);

			if (game::environment::uses_multiplayer_binary())
			{
				utils::hook::call(0x309DD9_g, load_packaged_script);
			}

			utils::hook::call(game::select(0x2BA4B7, 0x12E877), hks_base_printf_stub);

			utils::hook::detour::create_batch({
				{hks_package_require_hook, game::hks::package_require, hks_package_require_stub},
				{hks_start_hook, game::LUI_CoD_Init, hks_start_stub},
				{hks_shutdown_hook, game::LUI_CoD_Shutdown, hks_shutdown_stub}
			});

			command::add("lui_restart", []()
			{
				game::LUI_CoD_Restart(true);
			});
		}
	};
}

REGISTER_COMPONENT(ui_scripting::component)
