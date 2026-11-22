#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/ui_scripting/types.hpp"

#include "console/console.hpp"
#include "download.hpp"
#include "fastfiles.hpp"
#include "filesystem.hpp"
#include "mods.hpp"
#include "network.hpp"
#include "party.hpp"
#include "scheduler.hpp"
#include "ui_scripting.hpp"

#include "game/content.hpp"
#include "game/content_storage.hpp"
#include "game/ui_scripting/execution.hpp"

#include <utils/concurrency.hpp>
#include <utils/download.hpp>
#include <utils/info_string.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>
#include <utils/thread.hpp>

#include <charconv>
#include <condition_variable>

namespace download
{
	namespace
	{
		struct required_package
		{
			std::string kind;
			std::string name;
			std::string hash;
			content::package manifest;
			std::vector<std::filesystem::path> local_roots;
			// Only missing cache entries are planned. An empty source means a network transfer.
			std::unordered_map<std::string, std::filesystem::path> sources;
		};

		struct join_request
		{
			std::uint64_t attempt_id{};
			std::uint32_t host_ip{};
			std::string base_url;
			std::string mode;
			std::vector<required_package> packages;
			std::function<void()> reconnect;
			std::optional<std::uint64_t> advertised_size;
			bool plan_ready{};
			bool needs_download{};
			bool download_accepted{};
			std::uint64_t total{};
			std::atomic_bool cancelled{};
			std::atomic_uint64_t progress{};
			utils::concurrency::container<std::string> current_file;
		};

		struct session_info
		{
			std::string host;
			std::string source;
			std::string map;
			std::string mod;
			bool external{};
		};

		// Only the main pipeline publishes session details to Lua.
		std::shared_ptr<join_request> pending;
		std::string status;
		std::string details;
		session_info session;
		std::uint64_t ui_generation{};

		std::uint64_t checked_attempt{};
		std::uint64_t activated_attempt{};
		std::string checked_session;
		unsigned rechecks{};
		std::chrono::steady_clock::time_point prepare_deadline;

		std::string selected_mod_hash;
		std::string selected_map_hash;
		std::filesystem::path selected_map_path;
		std::optional<std::pair<std::string, std::filesystem::path>> previous_mod;
		std::uint64_t restore_generation{};

		std::mutex work_mutex;
		std::condition_variable work_ready;
		std::function<void()> work;
		bool stopping{};
		std::thread worker;
		content_storage::cache cache;

		std::filesystem::path package_root(const required_package& package)
		{
			return cache.root / package.hash / "files";
		}

		bool is_current(const std::shared_ptr<join_request>& request)
		{
			return pending == request && !request->cancelled && party::is_connection_attempt_current(request->attempt_id);
		}

		void set_status(const std::string& new_status, const std::string& text)
		{
			status = new_status;
			details = text;
		}

		void cancel_pending_request()
		{
			if (pending)
			{
				pending->cancelled = true;
				pending.reset();
			}
		}

		bool reject(const std::string& error)
		{
			cancel_pending_request();
			set_status("error", error);
			restore_selection();
			return true;
		}

		void fail(const std::shared_ptr<join_request>& request, const std::string& error)
		{
			scheduler::once([request, error]
			{
				if (!is_current(request))
				{
					return;
				}

				console::error("[Download] %s\n", error.data());
				reject(error);
			}, scheduler::main);
		}

		void queue_work(const std::shared_ptr<join_request>& request, void (*task)(const std::shared_ptr<join_request>&))
		{
			std::lock_guard lock(work_mutex);
			work = [request, task]
			{
				try
				{
					task(request);
				}
				catch (const std::exception& error)
				{
					fail(request, error.what());
				}
			};

			work_ready.notify_one();
		}

		std::optional<content::package> load_manifest(const join_request& request, const required_package& package,
			const utils::download::progress_callback& progress)
		{
			const auto path = cache.root / package.hash / "manifest.json";
			std::error_code error;
			if (std::filesystem::file_size(path, error) > content::max_manifest_size || error
				|| utils::download::file_hash(path, progress) != package.hash)
			{
				if (request.base_url.empty())
				{
					throw std::runtime_error("The host has no valid content download address.");
				}

				if (!request.download_accepted)
				{
					return std::nullopt;
				}

				utils::download::fetch(request.base_url + "/" + package.hash + ".json", path,
					content::max_manifest_size, package.hash, false, request.host_ip, progress);
			}

			utils::download::check_path(path);
			const auto size = std::filesystem::file_size(path, error);
			if (error || size > content::max_manifest_size)
			{
				throw std::runtime_error("The content manifest is missing or too large.");
			}

			std::string data;
			if (!utils::io::read_file(path.wstring(), &data) || data.size() > content::max_manifest_size)
			{
				throw std::runtime_error("Could not read the content manifest.");
			}

			return content::parse_manifest(data, package.kind, package.name, request.mode);
		}

		void reset_selection()
		{
			previous_mod.reset();
			selected_mod_hash.clear();
			selected_map_hash.clear();

			if (!selected_map_path.empty())
			{
				filesystem::unregister_path(selected_map_path);
				selected_map_path.clear();
			}
		}

		void activate(const std::shared_ptr<join_request>& request)
		{
			if (!is_current(request))
			{
				return;
			}

			if (!game::virtual_lobby_loaded() || mods::is_changing())
			{
				fail(request, "Return to the Multiplayer or Zombies menu before loading this content.");
				return;
			}

			std::string mod_name;
			std::string mod_hash;
			std::string map_hash;
			std::filesystem::path mod_path;
			std::filesystem::path map_path;

			for (const auto& package : request->packages)
			{
				if (package.kind == "mod")
				{
					mod_name = package.name;
					mod_hash = package.hash;
					mod_path = package_root(package);
				}
				else
				{
					map_hash = package.hash;
					map_path = package_root(package);
				}
			}

			if (!previous_mod)
			{
				previous_mod = { mods::get_loaded_mod(), mods::get_loaded_mod_path() };
			}

			++restore_generation;
			if (!selected_map_path.empty())
			{
				filesystem::unregister_path(selected_map_path);
			}

			selected_map_path = map_path;
			if (!map_path.empty())
			{
				filesystem::register_path(map_path);
			}

			selected_mod_hash = mod_hash;
			selected_map_hash = map_hash;

			set_status("loading", "Loading content...");
			if (!mods::activate(mod_name, mod_path, [request]
			{
				if (!is_current(request))
				{
					return;
				}

				activated_attempt = request->attempt_id;
				set_status("joining", "Joining server...");
				pending.reset();
				request->reconnect();
			}))
			{
				fail(request, "Could not load the required mod. Return to the main menu and try again.");
			}
		}

		void install_files(const std::shared_ptr<join_request>& request)
		{
			const auto check_cancel = [request](std::uint64_t) { return !request->cancelled; };
			std::uint64_t completed{};

			for (const auto& package : request->packages)
			{
				if (request->cancelled)
				{
					return;
				}

				const auto root = package_root(package);
				for (const auto& file : package.manifest.files)
				{
					if (request->cancelled)
					{
						return;
					}

					const auto source = package.sources.find(file.path);
					if (source == package.sources.end())
					{
						continue;
					}

					const auto path = root / file.path;
					if (!source->second.empty())
					{
						utils::download::check_path(path);
						utils::download::check_path(source->second);
						std::filesystem::create_directories(path.parent_path());
						std::filesystem::copy_file(source->second, path, std::filesystem::copy_options::overwrite_existing);
						continue;
					}

					if (!request->download_accepted)
					{
						throw std::runtime_error("Content must be approved before downloading.");
					}

					request->current_file.access([&](std::string& name) { name = path.filename().string(); });
					utils::download::fetch(request->base_url + "/" + file.hash, path, file.size,
						file.hash, true, request->host_ip, [request, completed](const std::uint64_t progress)
						{
							request->progress = completed + progress;
							return !request->cancelled;
						});
					completed += file.size;
				}
			}

			scheduler::once([request]
			{
				if (is_current(request))
				{
					set_status("verifying", "Verifying files...");
				}
			}, scheduler::main);

			for (const auto& package : request->packages)
			{
				const auto root = package_root(package);
				for (const auto& file : package.manifest.files)
				{
					if (request->cancelled)
					{
						return;
					}

					// HTTP transfers already verified their size and hash before publishing the file.
					const auto source = package.sources.find(file.path);
					if ((source == package.sources.end() || !source->second.empty())
						&& !utils::download::matches(root / file.path, file.size, file.hash, check_cancel))
					{
						throw std::runtime_error("Locally installed content changed. Please try joining again.");
					}
				}

				content::check_cached_directory(root, package.manifest.files);
				const auto approval = cache.root / package.hash / "approved";
				utils::download::check_path(approval);
				if (!utils::io::write_file(approval.wstring(), package.hash))
				{
					throw std::runtime_error("Could not save content approval.");
				}
			}

			scheduler::once([request] { activate(request); }, scheduler::main);
		}

		void begin_install(const std::shared_ptr<join_request>& request)
		{
			if (!is_current(request))
			{
				return;
			}

			if (request->packages.empty())
			{
				activate(request);
				return;
			}

			if (request->needs_download)
			{
				set_status("downloading", "Starting download...");
			}
			else
			{
				set_status("installing", "Preparing local files...");
			}

			queue_work(request, install_files);
		}

		void check_files(const std::shared_ptr<join_request>& request)
		{
			const auto check_cancel = [request](std::uint64_t) { return !request->cancelled; };
			std::uint64_t missing{};
			std::uint64_t disk_space{};
			bool approved = true;
			bool needs_download{};

			for (auto& package : request->packages)
			{
				if (request->cancelled)
				{
					return;
				}

				if (package.manifest.files.empty())
				{
					auto manifest = load_manifest(*request, package, check_cancel);
					if (!manifest)
					{
						scheduler::once([request]
						{
							if (is_current(request))
							{
								request->needs_download = true;
								set_status("confirm", "");
							}
						}, scheduler::main);
						return;
					}

					package.manifest = std::move(*manifest);
				}
			}

			for (auto& package : request->packages)
			{
				const auto root = package_root(package);
				const auto approval = cache.root / package.hash / "approved";
				utils::download::check_path(approval);

				std::error_code error;
				approved = approved && std::filesystem::file_size(approval, error) == package.hash.size()
					&& !error && utils::io::read_file(approval.wstring()) == package.hash;

				for (const auto& file : package.manifest.files)
				{
					if (utils::download::matches(root / file.path, file.size, file.hash, check_cancel))
					{
						continue;
					}

					disk_space += file.size;
					const auto local = std::ranges::find_if(package.local_roots, [&](const std::filesystem::path& local_root)
					{
						return utils::download::matches(local_root / file.path, file.size, file.hash, check_cancel);
					});

					if (local == package.local_roots.end())
					{
						needs_download = true;
						missing += file.size;
						package.sources.try_emplace(file.path);
					}
					else
					{
						package.sources.emplace(file.path, *local / file.path);
					}
				}

				content::check_cached_directory(root, package.manifest.files);
			}

			if (needs_download && request->base_url.empty())
			{
				throw std::runtime_error("The host has no valid content download address.");
			}

			if (std::filesystem::space(cache.root).available < disk_space + 64 * 1024 * 1024)
			{
				throw std::runtime_error("There is not enough free disk space for the required content.");
			}

			scheduler::once([request, approved, needs_download, missing]
			{
				if (!is_current(request))
				{
					return;
				}

				request->plan_ready = true;
				request->total = missing;
				request->needs_download = needs_download;
				for (const auto& package : request->packages)
				{
					auto& title = package.kind == "mod" ? session.mod : session.map;
					title = package.manifest.title;
				}

				// Ask again only if the transfer would exceed the size the player approved.
				if (request->download_accepted && request->advertised_size && missing > *request->advertised_size)
				{
					request->download_accepted = false;
					++ui_generation;
					set_status("confirm", "The download is larger than the server first reported.");
					return;
				}

				if (request->download_accepted || (approved && !needs_download))
				{
					begin_install(request);
					return;
				}

				set_status("confirm", "");
			}, scheduler::main);
		}

		void find_local_roots(required_package& package)
		{
			if (package.kind == "mod")
			{
				package.local_roots.push_back(mods::get_mod_path(package.name));
				if (mods::get_loaded_mod() == package.name)
				{
					package.local_roots.push_back(mods::get_loaded_mod_path());
				}
			}
			else
			{
				for (const auto& path : filesystem::get_search_paths())
				{
					package.local_roots.emplace_back(path);
				}

				package.local_roots.push_back(utils::nt::library{}.get_folder());
			}
		}

		void wait_for_host(const std::shared_ptr<join_request>& request)
		{
			const auto now = std::chrono::steady_clock::now();
			if (prepare_deadline == std::chrono::steady_clock::time_point{})
			{
				prepare_deadline = now + 10min;
				++ui_generation;
			}

			if (now >= prepare_deadline)
			{
				reject("The host is still preparing its content. Please try joining again.");
				return;
			}

			pending = request;
			set_status("preparing", "The host is preparing its mod or usermap...");

			scheduler::once([request]
			{
				if (is_current(request))
				{
					pending.reset();
					request->reconnect();
				}
			}, scheduler::main, 2s);
		}

		void accept_request(const double generation)
		{
			if (status != "confirm" || generation != static_cast<double>(ui_generation)
				|| !pending || !is_current(pending))
			{
				return;
			}

			pending->download_accepted = pending->needs_download;
			if (!pending->plan_ready && !pending->packages.empty())
			{
				set_status("checking", "Checking required content...");
				queue_work(pending, check_files);
				return;
			}

			begin_install(pending);
		}

		void install_lua_api()
		{
			const auto lua = ui_scripting::get_globals();
			ui_scripting::table api;
			lua["downloads"] = api;

			api["accept"] = [](const double generation)
			{
				scheduler::once([generation] { accept_request(generation); }, scheduler::main);
			};

			api["cancel"] = [](const double generation)
			{
				scheduler::once([generation]
				{
					if (generation == static_cast<double>(ui_generation))
					{
						party::cancel_pending_connection();
						restore_selection();
					}
				}, scheduler::main);
			};
		}
	}

	bool prepare_join(const utils::info_string& info, const std::uint64_t attempt_id,
		const game::netadr_s& host, const std::function<void()>& reconnect)
	{
		if (game::environment::is_dedicated())
		{
			return false;
		}

		if (status == "rotation")
		{
			set_status("", "");
		}

		const auto version = info.get("content_version");
		if (version.empty())
		{
			if (activated_attempt == attempt_id || status == "preparing")
			{
				return reject("The host's content requirements changed. Please join again.");
			}

			return false; // Legacy hosts keep their existing manual-content join behavior.
		}

		if (version != "1" && version != "2")
		{
			return reject("This host requires a newer content download protocol. Update S2x to join.");
		}

		if (checked_attempt == attempt_id && checked_session != info.get("session_id"))
		{
			return reject("The host's session changed while downloading. Please join again.");
		}

		if (checked_attempt != attempt_id)
		{
			checked_attempt = attempt_id;
			checked_session = info.get("session_id");
			prepare_deadline = {};
			rechecks = 0;
		}

		if (!info.get("content_error").empty())
		{
			if (activated_attempt == attempt_id)
			{
				return reject("The host's content requirements changed. Please join again.");
			}

			// Legacy or manually named content can still use the existing manual join path.
			const auto mod = info.get("content_mod");
			const auto map = info.get("content_map");
			const auto manual = version == "1" || (!mod.empty() && !content::valid_name(mod))
				|| (!map.empty() && !content::valid_name(map));
			if (manual && info.get("content_mod_hash").empty() && info.get("content_map_hash").empty()
				&& mods::get_loaded_mod() == mod && !mods::is_changing()
				&& (map.empty() || (content::valid_name(utils::string::to_lower(map))
					&& map == info.get("mapname") && fastfiles::exists(map))))
			{
				set_status("", "");
				return false;
			}

			return reject(version == "2" ? "The host could not prepare its content. Ask the host to check the S2x console."
				: "The host has not published the required content. Install and load it manually, or contact the host.");
		}

		const auto automatic = version == "2";
		const auto map_name = info.get("mapname");
		auto request = std::make_shared<join_request>();

		for (const std::string kind : { "mod", "map" })
		{
			const auto key = "content_" + kind;
			const auto name = info.get(key);
			const auto hash = info.get(key + "_hash");
			if (name.empty() && hash.empty())
			{
				continue;
			}

			if (!content::valid_name(name) || (!hash.empty() && !content::valid_hash(hash))
				|| (kind == "map" && name != map_name))
			{
				return reject("The host supplied invalid content requirements.");
			}

			request->packages.push_back({ kind, name, hash });
		}

		if (automatic && request->packages.empty())
		{
			return reject("The host supplied empty content requirements.");
		}

		request->attempt_id = attempt_id;
		request->host_ip = host.addr;
		request->mode = info.get("mode");

		const std::string address = network::net_adr_to_string(host);
		const auto external = info.get("sv_wwwBaseUrl");
		request->base_url = utils::download::resolve_base_url(external, automatic ? address : "");
		session = { info.get("hostname"), request->base_url, info.get("content_map"),
			info.get("content_mod"), !external.empty() };
		if (session.host.empty())
		{
			session.host = address;
		}

		const auto size_text = info.get("content_size");
		std::uint64_t size{};
		const auto [end, error] = std::from_chars(size_text.data(), size_text.data() + size_text.size(), size);
		if (error == std::errc{} && end == size_text.data() + size_text.size()
			&& size <= content::max_package_size * request->packages.size())
		{
			request->advertised_size = size;
		}

		if (automatic && request->base_url.empty())
		{
			return reject("The host supplied an invalid content download URL.");
		}

		request->reconnect = reconnect;

		if (automatic && info.get("content_pending") == "1")
		{
			wait_for_host(request);
			return true;
		}

		if (status == "preparing")
		{
			set_status("", "");
		}

		// Once preparation finishes, every advertised package needs a manifest hash.
		for (auto& package : request->packages)
		{
			if (package.hash.empty())
			{
				return reject("The host supplied invalid content requirements.");
			}

			find_local_roots(package);
		}

		const auto mod_hash = info.get("content_mod_hash");
		const auto map_hash = info.get("content_map_hash");
		if (activated_attempt == attempt_id && selected_mod_hash == mod_hash && selected_map_hash == map_hash
			&& mods::get_loaded_mod() == info.get("content_mod") && !mods::is_changing())
		{
			set_status("", "");
			return false;
		}

		if (request->packages.empty() && mods::get_loaded_mod().empty() && selected_map_path.empty())
		{
			return false;
		}

		if (++rechecks > 3)
		{
			return reject("The host kept changing its required content. Please try joining again.");
		}

		if (!request->packages.empty() && !cache.lock)
		{
			try
			{
				// The engine can read mounted files even after the download worker finishes.
				cache = content_storage::open();
			}
			catch (const std::exception& error)
			{
				return reject(error.what());
			}
		}

		cancel_pending_request();
		pending = request;
		++ui_generation;

		if (request->packages.empty())
		{
			set_status("confirm", "This session uses no mod. Unload the current mod and join?");
		}
		else
		{
			set_status("checking", "Checking required content...");
			queue_work(request, check_files);
		}

		return true;
	}

	void cancel()
	{
		cancel_pending_request();
		set_status("", "");
		session = {};
		++ui_generation;
		activated_attempt = 0;
	}

	bool active()
	{
		return pending != nullptr;
	}

	bool is_map_package_active(const std::string& hash)
	{
		return !hash.empty() && hash == selected_map_hash;
	}

	void begin_map_rotation(const std::string& host, const std::string& map)
	{
		session = { host, {}, map, {}, false };
		set_status("rotation", "The server changed maps. Checking required content...");
	}

	void connection_failed(const std::string& reason)
	{
		if (!reason.empty())
		{
			reject(reason);
			return;
		}

		if (status == "rotation")
		{
			set_status("error", "Could not confirm the server's next map. Please try joining again.");
		}
		else if (status == "preparing")
		{
			set_status("error", "The host stopped responding while preparing its content. Please try joining again.");
		}
		else if (status == "joining" || (previous_mod && status.empty()))
		{
			set_status("error", "Content is ready, but the session could not be joined. Please try joining again.");
		}

		restore_selection();
	}

	void clear_selection()
	{
		party::cancel_pending_connection();
		++restore_generation;
		reset_selection();
	}

	void restore_selection()
	{
		if (!previous_mod)
		{
			return;
		}

		const auto generation = ++restore_generation;
		const auto attempt_id = party::get_connection_attempt_id();

		scheduler::schedule([generation, attempt_id]
		{
			if (generation != restore_generation || !previous_mod || pending
				|| !party::is_connection_attempt_current(attempt_id))
			{
				return scheduler::cond_end;
			}

			if (!game::virtual_lobby_loaded() || mods::is_changing())
			{
				return scheduler::cond_continue;
			}

			const auto previous = *previous_mod;
			reset_selection();
			mods::activate(previous.first, previous.second, [] {});
			return scheduler::cond_end;
		}, scheduler::main, 100ms);
	}

	class component final : public generic_component
	{
	public:
		void post_unpack() override
		{
			if (!game::environment::uses_multiplayer_binary() || game::environment::is_dedicated())
			{
				return;
			}

			worker = utils::thread::create_named_thread("Content Downloads", []
			{
				std::unique_lock lock(work_mutex);
				while (!stopping)
				{
					work_ready.wait(lock, [] { return stopping || static_cast<bool>(work); });
					if (stopping)
					{
						break;
					}

					auto task = std::exchange(work, {});
					lock.unlock();
					task();
					lock.lock();
				}
			});

			ui_scripting::on_start(install_lua_api);
			scheduler::loop([]
			{
				if (!*game::hks::lui_lua_state)
				{
					return;
				}

				game::LUI_EnterCriticalSection();

				try
				{
					const auto update = ui_scripting::get_globals().get("S2xContentUpdate");
					if (update.is<ui_scripting::function>())
					{
						ui_scripting::table state;
						state["state"] = status;
						if (!status.empty())
						{
							const auto bytes = pending ? pending->total : 0;
							const auto received = pending ? pending->progress.load() : 0;
							state["generation"] = static_cast<double>(ui_generation);
							state["message"] = details;
							state["host"] = session.host;
							state["source"] = session.source;
							state["external"] = session.external;
							state["map"] = session.map;
							state["mod"] = session.mod;
							state["needsDownload"] = pending && pending->needs_download;
							state["progress"] = bytes ? std::min(1.0, static_cast<double>(received) / bytes) : 0.0;
							if (pending && pending->plan_ready)
							{
								state["bytes"] = static_cast<double>(bytes);
							}
							else if (pending && pending->advertised_size)
							{
								state["estimate"] = static_cast<double>(*pending->advertised_size);
							}

							if (status == "downloading" && pending)
							{
								state["received"] = static_cast<double>(received);
								state["file"] = pending->current_file.copy();
							}
						}

						update.as<ui_scripting::function>()(state);
					}
				}
				catch (const std::exception& error)
				{
					console::warn("[Download] Could not update the download menu: %s\n", error.what());
				}

				game::LUI_LeaveCriticalSection();
			}, scheduler::main, 200ms);
		}

		void pre_destroy() override
		{
			cancel();
			{
				std::lock_guard _(work_mutex);
				stopping = true;
				work = {};
			}

			work_ready.notify_one();
			if (worker.joinable())
			{
				worker.join();
			}
		}
	};
}

REGISTER_COMPONENT(download::component)
