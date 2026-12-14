#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/ui_scripting/types.hpp"

#include "console/console.hpp"
#include "content_query.hpp"
#include "content_server.hpp"
#include "download.hpp"
#include "fastfiles.hpp"
#include "filesystem.hpp"
#include "mods.hpp"
#include "network.hpp"
#include "party.hpp"
#include "party_client.hpp"
#include "scheduler.hpp"
#include "ui_scripting.hpp"

#include "resource.hpp"

#include "game/content.hpp"
#include "game/content_storage.hpp"
#include "game/ui_scripting/execution.hpp"

#include <utils/concurrency.hpp>
#include <utils/download.hpp>
#include <utils/finally.hpp>
#include <utils/info_string.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/progress_ui.hpp>
#include <utils/string.hpp>
#include <utils/thread.hpp>

#include <charconv>
#include <condition_variable>
#include <format>
#include <tuple>

namespace download
{
	namespace
	{
		struct required_package
		{
			std::string kind;
			std::string name;
			std::string hash;
			std::string mirror_paths_hash;
			content::file preview{};
			std::filesystem::path preview_path;
			bool download_preview{};
			content::package manifest;
			std::string manifest_json;
			std::vector<std::filesystem::path> local_roots;
			bool checked_local_manifest{};
			std::size_t cache_index{};
			content_storage::file_hash_cache hashes;
			// Only missing cache entries are planned. An empty source means a network transfer.
			std::unordered_map<std::string, std::filesystem::path> sources;
		};

		struct join_request
		{
			std::uint64_t attempt_id{};
			game::netadr_s host{};
			std::string session_id;
			std::string base_url;
			std::string mode;
			std::string map;
			std::vector<required_package> packages;
			std::vector<std::filesystem::path> mounted_map_directories;
			std::function<void()> reconnect;
			std::optional<std::uint64_t> advertised_size;
			bool external{};
			bool plan_ready{};
			bool needs_download{};
			bool download_accepted{};
			bool map_changed{};
			bool join_only{};
			std::uint64_t total{};
			std::atomic_bool cancelled{};
			std::atomic_uint64_t progress{};
			utils::concurrency::container<std::string> current_file;
		};

		struct offer_check
		{
			std::shared_ptr<join_request> request;
			std::string error;
		};

		struct session_info
		{
			std::string host;
			std::string source;
			std::string map;
			std::string mod;
			bool external{};
		};

		struct native_download_progress
		{
			std::uint64_t attempt_id;
			bool marquee;
			utils::progress_ui dialog{false};
		};

		struct content_selection
		{
			std::string mod;
			std::filesystem::path mod_path;
			std::string mod_hash;
			std::string map;
			std::filesystem::path map_path;
			std::string map_hash;
			preview_source preview;
			std::string session_id;
		};

		// Only the main pipeline publishes session details to Lua.
		std::shared_ptr<join_request> pending;
		offer_check checking_offer;
		std::optional<native_download_progress> native_progress;
		std::shared_ptr<std::atomic_bool> native_error_cancelled;
		bool error_needs_presentation{};
		std::string status;
		std::string details;
		session_info session;
		std::uint64_t ui_generation{};

		std::uint64_t checked_attempt{};
		std::uint64_t activated_attempt{};
		std::string checked_session;
		unsigned rechecks{};
		std::chrono::steady_clock::time_point prepare_deadline;

		content_selection selected;
		std::optional<content_selection> previous_lobby;
		std::optional<content_selection> personal_mod;
		std::uint64_t restore_generation{};

		std::mutex work_mutex;
		std::condition_variable work_ready;
		std::function<void()> work;
		bool stopping{};
		std::thread worker;
		std::vector<content_storage::cache> caches;

		std::filesystem::path package_root(const required_package& package)
		{
			return caches[package.cache_index].root / package.hash / "files";
		}

		bool is_current(const std::shared_ptr<join_request>& request)
		{
			return pending == request && !request->cancelled && party::is_connection_attempt_current(request->attempt_id);
		}

		bool same_offer(const join_request& previous, const join_request& current)
		{
			const auto package_key = [](const required_package& package)
			{
				return std::tie(package.kind, package.name, package.hash, package.mirror_paths_hash,
					package.preview.hash, package.preview.size);
			};

			return previous.base_url == current.base_url && previous.external == current.external
				&& previous.advertised_size == current.advertised_size
				&& std::ranges::equal(previous.packages, current.packages, {}, package_key, package_key);
		}

		bool has_manual_requirements(const utils::info_string& info)
		{
			const auto mod = info.get("content_mod");
			const auto map = info.get("content_map");
			const auto manual = (!mod.empty() && !content::valid_name(mod)) || (!map.empty() && !content::valid_name(map));

			return manual && info.get("content_mod_hash").empty() && info.get("content_map_hash").empty();
		}

		bool matches_manual_content(const utils::info_string& info, const std::string& map_name)
		{
			const auto map = info.get("content_map");
			return mods::is_loaded(info.get("content_mod")) && !mods::is_changing()
				&& (map.empty() || (!map_name.empty() && content::map_id_for_mode(map, info.get("mode")) == map_name
					&& !content::is_stock_map_zone(map_name) && fastfiles::map_exists(map_name)));
		}

		void set_status(const std::string& new_status, const std::string& text)
		{
			if (native_error_cancelled)
			{
				*native_error_cancelled = true;
				native_error_cancelled.reset();
			}

			status = new_status;
			details = text;
			error_needs_presentation = status == "error";
		}

		void show_content_prompt(const join_request& request)
		{
			set_status("confirm", request.map_changed ? "The server changed maps." : "");
		}

		void cancel_pending_request()
		{
			if (pending)
			{
				pending->cancelled = true;
				pending.reset();
			}

			checking_offer = {};
			native_progress.reset();
		}

		void cancel_join()
		{
			party_client::decline_party_follow();
			party::cancel_pending_connection();
			restore_selection();
		}

		bool check_native_cancellation()
		{
			if (native_progress && party::is_connection_attempt_current(native_progress->attempt_id)
				&& native_progress->dialog.is_cancelled())
			{
				cancel_join();
				return true;
			}

			return false;
		}

		bool reject(const std::string& error)
		{
			cancel_pending_request();
			set_status("error", error);
			restore_selection();
			return true;
		}

		void recheck_offer(std::string error = {})
		{
			// Keep the player's offer until the fresh join query returns.
			const auto request = std::exchange(pending, {});
			checking_offer = {request, std::move(error)};
			set_status("preparing", "Checking the server's current map...");
			request->reconnect();
		}

		void fail(const std::shared_ptr<join_request>& request, const std::string& error, const bool check_offer = false)
		{
			scheduler::once([request, error, check_offer]
			{
				if (!is_current(request) || check_native_cancellation())
				{
					return;
				}

				if (check_offer && request->download_accepted)
				{
					recheck_offer(error);
					return;
				}

				console::error("[Download] %s\n", error.data());
				reject(error);
			}, scheduler::main);
		}

		void queue_work(std::function<void()> task)
		{
			std::lock_guard lock(work_mutex);
			work = std::move(task);
			work_ready.notify_one();
		}

		template <typename T>
		void queue_work(const std::shared_ptr<join_request>& request, T task)
		{
			queue_work([request, task]
			{
				try
				{
					task(request);
				}
				catch (const utils::download::unavailable& error)
				{
					// Built-in hosting stops listening when the next map needs no downloads.
					const auto check_offer = !request->external || error.reason == utils::download::unavailable::cause::content;
					fail(request, error.what(), check_offer);
				}
				catch (const std::exception& error)
				{
					fail(request, error.what());
				}
			});
		}

		std::optional<content::manifest> find_local_manifest(const join_request& request, const required_package& package,
			const utils::download::progress_callback& progress)
		{
			const auto match = [&](const std::vector<std::filesystem::path>& directories) -> std::optional<content::manifest>
			{
				try
				{
					content::file_index files;
					auto manifest = content_server::make_manifest({ package.kind, package.name, directories },
						request.mode, {}, files, progress);
					if (manifest.hash == package.hash)
					{
						return manifest;
					}
				}
				catch (const std::runtime_error&)
				{
					// A partial or unsupported manual install can still be downloaded.
					if (request.cancelled)
					{
						throw;
					}
				}

				return std::nullopt;
			};

			if (package.kind == "map")
			{
				const auto cached = package_root(package) / "usermaps" / package.name;
				std::error_code error;
				if (std::filesystem::is_directory(cached, error))
				{
					if (auto manifest = match({cached}))
					{
						return manifest;
					}
				}

				return match(package.local_roots);
			}

			for (const auto& root : package.local_roots)
			{
				std::error_code error;
				if (std::filesystem::is_directory(root, error))
				{
					if (auto manifest = match({ root }))
					{
						return manifest;
					}
				}
			}

			return std::nullopt;
		}

		void log_download(const std::string& message)
		{
			console::info("[Download] %s\n", message.data());
		}

		std::optional<content::package> load_manifest(const join_request& request, required_package& package,
			const utils::download::progress_callback& progress)
		{
			const auto folder = caches.front().root / package.hash;
			const auto path = folder / "manifest.json";
			auto& data = package.manifest_json;
			if (!content_storage::read_manifest(path, package.hash, data))
			{
				if (!content_storage::read_manifest(folder / "approved", package.hash, data) && !package.checked_local_manifest)
				{
					package.checked_local_manifest = true;
					if (const auto local = find_local_manifest(request, package, progress))
					{
						data = local->json;
					}
				}

				if (!data.empty())
				{
					utils::download::write_file(path, data);
				}
				else if (request.base_url.empty())
				{
					throw std::runtime_error("The required manifest is missing locally and downloads are unavailable on this host.");
				}
				else if (!request.download_accepted)
				{
					return std::nullopt;
				}
				else if (request.external)
				{
					// The game server supplies the manifest for files hosted on an external site.
					data = content_query::fetch(request.host, package.hash, request.cancelled);
					utils::download::write_file(path, data);
				}
				else
				{
					utils::download::fetch(request.base_url + "/" + package.hash + ".json", path,
						content::max_manifest_size, package.hash, false, request.host.addr, progress, {}, log_download);
					if (!content_storage::read_manifest(path, package.hash, data))
					{
						throw std::runtime_error("Could not verify the downloaded manifest.");
					}
				}
			}

			return content::parse_manifest(data, package.kind, package.name, request.mode);
		}

		void set_selection(content_selection next)
		{
			// Keep map assets, including previews, scoped to this session without adding a loose UI search path.
			fastfiles::set_session_usermap(next.map, next.map_path, next.mod_path);
			selected = std::move(next);
		}

		bool mount_content(const content_selection& next, const std::function<void()>& on_loaded)
		{
			const auto previous = selected;
			set_selection(next);
			if (!mods::activate(next.mod, next.mod_path, on_loaded))
			{
				set_selection(previous);
				return false;
			}

			return true;
		}

		void remember_personal_mod()
		{
			if (!personal_mod)
			{
				personal_mod = {mods::get_loaded_mod(), mods::get_loaded_mod_path()};
			}
		}

		void remember_lobby(const std::string& next_session)
		{
			if (selected.session_id != next_session && party::has_session(selected.session_id))
			{
				previous_lobby = selected;
			}
		}

		void schedule_restore(const std::shared_ptr<join_request>& join)
		{
			const auto generation = ++restore_generation;
			const auto attempt = join ? join->attempt_id : party::get_connection_attempt_id();
			const auto deadline = std::chrono::steady_clock::now() + 90s;

			scheduler::schedule([join, generation, attempt, deadline]
			{
				if (generation != restore_generation || (join && pending != join) || !party::is_connection_attempt_current(attempt))
				{
					return scheduler::cond_end;
				}

				if (!game::virtual_lobby_loaded() || mods::is_changing())
				{
					if (join && std::chrono::steady_clock::now() >= deadline)
					{
						reject("Timed out restoring your mod before joining. Please try again.");
						return scheduler::cond_end;
					}

					return scheduler::cond_continue;
				}

				const auto resume = [join]
				{
					if (join && is_current(join))
					{
						selected.session_id = join->session_id;
						pending.reset();
						set_status("", "");
						restore_selection();
						join->reconnect();
					}
				};

				if (join)
				{
					remember_lobby(join->session_id);
				}
				else
				{
					if (party::has_pending_connection())
					{
						return scheduler::cond_continue;
					}

					if (party::has_session(selected.session_id))
					{
						previous_lobby.reset();
						return personal_mod ? scheduler::cond_continue : scheduler::cond_end;
					}

					// A failed handoff can leave the player in the original lobby.
					if (previous_lobby && party::has_session(previous_lobby->session_id))
					{
						remember_personal_mod();
						if (mount_content(*previous_lobby, [] {}))
						{
							previous_lobby.reset();
						}

						return scheduler::cond_continue;
					}

					previous_lobby.reset();
				}

				auto personal = std::exchange(personal_mod, std::nullopt);
				if (!personal)
				{
					resume();
				}
				else if (!mount_content(*personal, resume))
				{
					personal_mod = std::move(personal);
					if (!join)
					{
						return scheduler::cond_continue;
					}

					reject("Could not restore your mod before joining. Please try again.");
				}

				return scheduler::cond_end;
			}, scheduler::main, 100ms);
		}

		bool restore_before_manual_join(const std::uint64_t attempt, const std::string& session_id,
			const std::function<void()>& reconnect)
		{
			if (!personal_mod && !mods::is_changing())
			{
				return false;
			}

			auto join = std::make_shared<join_request>();
			join->attempt_id = attempt;
			join->session_id = session_id;
			join->reconnect = reconnect;
			cancel_pending_request();
			pending = join;
			++ui_generation;
			set_status("loading", "Restoring your mod before joining...");
			schedule_restore(join);
			return true;
		}

		void activate(const std::shared_ptr<join_request>& request)
		{
			if (!is_current(request) || check_native_cancellation())
			{
				return;
			}

			native_progress.reset();

			if (!game::virtual_lobby_loaded() || mods::is_changing())
			{
				fail(request, "Return to the Multiplayer or Zombies menu before loading this content.");
				return;
			}

			content_selection next;
			next.session_id = request->session_id;
			next.map = request->map;
			for (const auto& package : request->packages)
			{
				if (package.kind == "mod")
				{
					next.mod = package.name;
					next.mod_hash = package.hash;
					next.mod_path = package_root(package);
				}
				else
				{
					next.map_hash = package.hash;
					next.map_path = package_root(package);
					next.preview = {package.preview_path, package.preview.hash};
				}
			}

			remember_lobby(next.session_id);
			remember_personal_mod();
			++restore_generation;

			set_status("loading", "Loading content...");
			if (!mount_content(next, [request]
			{
				if (!is_current(request))
				{
					return;
				}

				activated_attempt = request->attempt_id;
				set_status("joining", "Joining server...");
				pending.reset();
				restore_selection();
				request->reconnect();
			}))
			{
				fail(request, "Could not load the required mod. Return to the main menu and try again.");
			}
		}

		std::string read_approval(const std::filesystem::path& folder)
		{
			const auto path = utils::download::check_path(folder / "approved");
			std::string data;
			utils::io::read_file(path, &data, content::max_manifest_size);
			return data;
		}

		std::uint64_t replaceable_size(const std::filesystem::path& path)
		{
			std::error_code error;
			if (std::filesystem::hard_link_count(path, error) != 1)
			{
				return 0;
			}

			// Sparse and compressed files may release less space than their logical size.
			DWORD high{};
			const auto low = GetCompressedFileSizeW(path.c_str(), &high);
			if (low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR)
			{
				return 0;
			}

			return (static_cast<std::uint64_t>(high) << 32) | low;
		}

		void check_disk_space(const std::uint64_t bytes)
		{
			if (!bytes)
			{
				return;
			}

			constexpr std::uint64_t bytes_per_mib = 1024 * 1024;
			const auto required = bytes + 64 * bytes_per_mib;
			const auto available = std::filesystem::space(caches.front().root).available;
			if (available < required)
			{
				throw std::runtime_error(std::format("Not enough disk space to install this content. {} MiB required, {} MiB free.",
					(required + bytes_per_mib - 1) / bytes_per_mib, available / bytes_per_mib));
			}
		}

		void install_files(const std::shared_ptr<join_request>& request)
		{
			const auto check_cancel = [request](std::uint64_t) { return !request->cancelled; };
			std::vector<content_storage::package_key> keys;

			for (const auto& package : request->packages)
			{
				keys.emplace_back(&caches[package.cache_index], package.hash);
			}

			// Keep other installers out until all verified files are ready for the game to open.
			const auto locks = content_storage::lock_packages(keys, request->cancelled);
			if (locks.empty())
			{
				return;
			}

			std::unordered_map<std::filesystem::path, utils::nt::handle<>> installed;
			std::uint64_t completed{};

			for (auto& package : request->packages)
			{
				if (package.cache_index != 0)
				{
					continue;
				}

				const auto& storage = caches.front();

				// Keep the approved file list before writing any payload, including partial transfers.
				if (read_approval(storage.root / package.hash) != package.manifest_json)
				{
					utils::download::write_file(storage.root / package.hash / "approved", package.manifest_json);
				}

				content::mirror_paths paths;
				auto paths_hash = package.mirror_paths_hash;
				const auto root = package_root(package);

				const auto fetch = [&](const content::file& file, const std::filesystem::path& path,
					const std::filesystem::path& partial, const std::optional<std::chrono::steady_clock::time_point> deadline = {})
				{
					request->current_file.access([&](std::string& name)
					{
						name = std::filesystem::path(file.path).filename().string();
					});

					auto remote_path = file.hash;
					if (request->external)
					{
						if (!paths_hash.empty())
						{
							paths = content::parse_mirror_paths(content_query::fetch(request->host, paths_hash, request->cancelled));
							paths_hash.clear();
						}

						remote_path = content::mirror_file_path(paths, package.kind, package.name, file.path);
						remote_path = utils::string::replace(std::move(remote_path), " ", "%20");
					}

					return utils::download::fetch(request->base_url + "/" + remote_path, path, file.size,
						file.hash, true, request->host.addr, [request, completed, deadline](const std::uint64_t progress)
						{
							request->progress = completed + progress;
							return !request->cancelled && (!deadline || std::chrono::steady_clock::now() < *deadline);
						}, partial, log_download);
				};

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

					const auto path = file.path_in(root);
					// Another client may have installed this file while the prompt was open.
					if (package.hashes.matches(path, file, check_cancel))
					{
						if (source->second.empty())
						{
							completed += file.size;
							request->progress = completed;
						}

						continue;
					}

					const auto partial = utils::download::check_path(file.partial_path(root.parent_path()));
					if (!source->second.empty())
					{
						if (std::filesystem::is_regular_file(partial))
						{
							std::filesystem::remove(partial);
						}

						check_disk_space(file.size);
						if (auto handle = utils::download::copy_file(source->second, path, file.size, file.hash, check_cancel))
						{
							installed.emplace(path, std::move(handle));
						}

						continue;
					}

					if (!request->download_accepted)
					{
						throw std::runtime_error("Content must be approved before downloading.");
					}

					check_disk_space(file.size - std::min(file.size, replaceable_size(partial)));
					auto handle = fetch(file, path, partial);
					if (handle)
					{
						installed.emplace(path, std::move(handle));
					}

					completed += file.size;
				}

				if (package.download_preview && request->download_accepted && !request->cancelled)
				{
					try
					{
						const auto path = root.parent_path() / "preview.dds";
						check_disk_space(package.preview.size);
						fetch(package.preview, path, {}, std::chrono::steady_clock::now() + 10s);
						package.preview_path = path;
					}
					catch (const std::runtime_error& error)
					{
						if (request->cancelled)
						{
							return;
						}

						console::warn("[Download] Skipping optional preview: %s\n", error.what());
					}
				}
			}

			scheduler::once([request]
			{
				if (is_current(request))
				{
					set_status("verifying", "Verifying files...");
				}
			}, scheduler::main);

			for (auto& package : request->packages)
			{
				const auto root = package_root(package);
				for (const auto& file : package.manifest.files)
				{
					if (request->cancelled)
					{
						return;
					}

					const auto path = file.path_in(root);
					if (const auto fresh = installed.find(path); fresh != installed.end())
					{
						utils::download::check_open_path(fresh->second, utils::download::check_path(path));
					}
					else if (!package.hashes.matches(path, file, check_cancel))
					{
						throw std::runtime_error("Locally installed content changed. Please try joining again.");
					}
				}

				content::check_cached_directory(root, package.manifest.files);
				if (package.cache_index == 0)
				{
					package.hashes.save(root.parent_path());
				}
			}

			installed.clear();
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

		bool reuse_installed_package(const join_request& request, required_package& package,
			const utils::download::progress_callback& progress)
		{
			// If the preferred folder changed, mount an approved, complete installation in place.
			// Any missing files are installed in the current writable cache.
			for (std::size_t i = 0; i < caches.size(); ++i)
			{
				const auto& store = caches[i];
				const auto folder = store.root / package.hash;
				try
				{
					const auto lock = content_storage::lock_package(store, package.hash, request.cancelled);
					if (!lock)
					{
						return false;
					}

					const auto approval = read_approval(folder);
					if (approval.empty())
					{
						continue;
					}

					std::string data;
					const auto path = folder / "manifest.json";
					const auto verified = content_storage::read_manifest(path, package.hash, data);
					if ((!verified && !content_storage::read_manifest(folder / "approved", package.hash, data))
						|| (approval != data && approval != package.hash))
					{
						continue;
					}

					auto manifest = content::parse_manifest(data, package.kind, package.name, request.mode);
					const auto root = folder / "files";
					package.hashes = content_storage::file_hash_cache::load(folder);
					if (!std::ranges::all_of(manifest.files, [&](const content::file& file)
					{
						return package.hashes.matches(file.path_in(root), file, progress);
					}))
					{
						continue;
					}

					content::check_cached_directory(root, manifest.files);
					if (i == 0 && !verified)
					{
						utils::download::write_file(path, data);
					}

					package.manifest = std::move(manifest);
					package.manifest_json = std::move(data);
					package.cache_index = i;
					return true;
				}
				catch (const std::runtime_error&)
				{
					if (request.cancelled)
					{
						throw;
					}
				}
			}

			return false;
		}

		std::filesystem::path find_verified_preview(const required_package& package,
			const utils::download::progress_callback& progress)
		{
			const auto& preview = package.preview;
			try
			{
				const auto cached = package_root(package).parent_path() / "preview.dds";
				if (utils::download::matches(cached, preview.size, preview.hash, progress))
				{
					return cached;
				}

				const auto local = content::find_map_preview(package.name, package.local_roots);
				if (!local.empty() && utils::download::matches(local, preview.size, preview.hash, progress))
				{
					return local;
				}
			}
			catch (const std::runtime_error&)
			{
				// Artwork is optional even if the cached file is inaccessible.
			}

			return {};
		}

		void check_files(const std::shared_ptr<join_request>& request)
		{
			const auto check_cancel = [request](std::uint64_t) { return !request->cancelled; };
			std::unordered_map<std::string, std::filesystem::path> sources;
			std::uint64_t missing{};
			std::uint64_t written{};
			std::uint64_t released{};
			std::uint64_t peak_space{};
			bool approved = true;
			bool needs_download{};

			for (auto& package : request->packages)
			{
				package.sources.clear();
				package.cache_index = 0;
				if (caches.size() > 1 && reuse_installed_package(*request, package, check_cancel))
				{
					for (const auto& file : package.manifest.files)
					{
						sources.try_emplace(file.hash, file.path_in(package_root(package)));
					}

					continue;
				}

				const auto lock = content_storage::lock_package(caches.front(), package.hash, request->cancelled);
				if (!lock)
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
								show_content_prompt(*request);
							}
						}, scheduler::main);
						return;
					}

					package.manifest = std::move(*manifest);
					if (package.kind == "map")
					{
						// Previously mounted files can still supply individual verified hashes.
						package.local_roots.insert(package.local_roots.end(), request->mounted_map_directories.begin(),
							request->mounted_map_directories.end());
					}
				}

				const auto root = package_root(package);
				const auto approval = read_approval(caches.front().root / package.hash);
				approved = (approval == package.manifest_json || approval == package.hash) && approved;
				package.hashes = content_storage::file_hash_cache::load(root.parent_path());

				std::unordered_set<std::string> partials;
				for (const auto& file : package.manifest.files)
				{
					const auto destination = file.path_in(root);
					if (package.hashes.matches(destination, file, check_cancel))
					{
						sources.try_emplace(file.hash, destination);
						continue;
					}

					// The temporary file is complete before replacing the old cache entry.
					written += file.size;
					if (partials.insert(file.hash).second)
					{
						const auto partial = utils::download::check_path(file.partial_path(root.parent_path()));
						released += std::min(file.size, replaceable_size(partial));
					}

					if (written > released)
					{
						peak_space = std::max(peak_space, written - released);
					}

					released += replaceable_size(destination);
					package.sources.try_emplace(file.path);
					if (sources.contains(file.hash))
					{
						continue;
					}

					for (const auto& directory : package.local_roots)
					{
						try
						{
							const auto path = package.kind == "mod" ? file.path_in(directory)
								: content::map_file_path(directory, std::filesystem::path(file.path).filename().string());
							if (utils::download::matches(path, file.size, file.hash, check_cancel))
							{
								sources.emplace(file.hash, path);
								break;
							}
						}
						catch (const std::runtime_error&)
						{
							// Skip inaccessible local copies and keep looking for a source.
							if (request->cancelled)
							{
								return;
							}
						}
					}
				}

				content::check_cached_directory(root, package.manifest.files);
			}

			// Install in this order so later names for the same content can copy the first verified file.
			for (auto& package : request->packages)
			{
				for (const auto& file : package.manifest.files)
				{
					const auto source = package.sources.find(file.path);
					if (source == package.sources.end())
					{
						continue;
					}

					const auto [known, first] = sources.try_emplace(file.hash, file.path_in(package_root(package)));
					if (first)
					{
						needs_download = true;
						missing += file.size;
					}
					else
					{
						source->second = known->second;
					}
				}
			}

			if (needs_download && request->base_url.empty())
			{
				throw std::runtime_error("Required files are missing locally and downloads are unavailable on this host.");
			}

			check_disk_space(peak_space);

			// Include artwork only within the budget for an existing download.
			// Missing artwork alone must never trigger a download prompt.
			for (auto& package : request->packages)
			{
				if (package.preview.hash.empty())
				{
					continue;
				}

				package.preview_path = find_verified_preview(package, check_cancel);
				const auto downloading = needs_download || request->download_accepted;
				if (downloading && package.cache_index == 0 && package.preview_path.empty()
					&& missing + package.preview.size <= request->advertised_size.value_or(0))
				{
					package.download_preview = true;
					missing += package.preview.size;
					needs_download = true;
				}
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

				if (request->download_accepted && missing > request->advertised_size.value_or(0))
				{
					request->download_accepted = false;
					++ui_generation;
					set_status("confirm", request->advertised_size
						? "The download is larger than the server first reported." : "");
					return;
				}

				const auto installed = approved && !needs_download;
				if (request->download_accepted || (installed && !request->map_changed))
				{
					begin_install(request);
					return;
				}

				request->join_only = installed;
				show_content_prompt(*request);
			}, scheduler::main);
		}

		void find_local_roots(join_request& request)
		{
			auto roots = filesystem::get_search_paths();
			std::vector<std::filesystem::path> mounted;
			const auto loaded_mod = mods::get_loaded_mod_path();
			if (std::erase(roots, loaded_mod))
			{
				mounted.push_back(loaded_mod);
			}

			if (!selected.map_path.empty())
			{
				mounted.push_back(selected.map_path);
			}

			// The required mod precedes the shared roots when the session starts.
			for (auto& package : request.packages)
			{
				if (package.kind == "mod")
				{
					package.local_roots = { package_root(package), mods::get_mod_path(package.name) };
					if (mods::is_loaded(package.name) && !loaded_mod.empty()
						&& std::ranges::find(package.local_roots, loaded_mod) == package.local_roots.end())
					{
						package.local_roots.push_back(loaded_mod);
					}

					roots.insert(roots.begin(), package.local_roots.begin(), package.local_roots.end());
				}
				else
				{
					package.local_roots = fastfiles::get_usermap_directories(package.name, roots);
					if (!mounted.empty())
					{
						request.mounted_map_directories = fastfiles::get_usermap_directories(package.name, mounted);
					}
				}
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
				if (is_current(request) && !check_native_cancellation())
				{
					pending.reset();
					request->reconnect();
				}
			}, scheduler::main, 2s);
		}

		bool can_confirm_in_game()
		{
			return !ui_scripting::has_custom_ui_scripts() && !mods::is_changing();
		}

		void accept_content(const std::shared_ptr<join_request>& request)
		{
			request->download_accepted = request->needs_download;
			if (!request->plan_ready && !request->packages.empty())
			{
				set_status("checking", "Checking required content...");
				queue_work(request, check_files);
				return;
			}

			begin_install(request);
		}

		void accept_request(const double generation, const bool native_dialog)
		{
			if (!pending || !is_current(pending) || generation != static_cast<double>(ui_generation)
				|| status != (native_dialog ? "native_confirm" : "confirm")
				|| (!native_dialog && !can_confirm_in_game()))
			{
				return;
			}

			// The server can rotate while the player is deciding whether to unload their mod.
			recheck_offer();
		}

		struct native_dialog
		{
			const std::wstring& text;
			const wchar_t* action;
			const std::atomic_bool& cancelled;
		};

		INT_PTR CALLBACK native_dialog_proc(HWND window, UINT message, WPARAM button, LPARAM parameter)
		{
			if (message == WM_INITDIALOG)
			{
				const auto* dialog = reinterpret_cast<const native_dialog*>(parameter);
				SetWindowLongPtrW(window, DWLP_USER, parameter);
				SetDlgItemTextW(window, DOWNLOAD_DETAILS, dialog->text.c_str());

				if (dialog->action)
				{
					SetDlgItemTextW(window, IDOK, dialog->action);
				}
				else
				{
					SetWindowTextW(window, L"S2x - Content unavailable");
					ShowWindow(GetDlgItem(window, IDOK), SW_HIDE);
					SetDlgItemTextW(window, IDCANCEL, L"Close");
				}

				SetFocus(GetDlgItem(window, IDCANCEL));
				if (!SetTimer(window, 1, 100, nullptr))
				{
					EndDialog(window, IDCANCEL);
				}

				return FALSE;
			}

			const auto* dialog = reinterpret_cast<const native_dialog*>(GetWindowLongPtrW(window, DWLP_USER));
			if (message == WM_CLOSE || (message == WM_TIMER && dialog && dialog->cancelled))
			{
				EndDialog(window, IDCANCEL);
				return TRUE;
			}

			if (message == WM_COMMAND && (LOWORD(button) == IDOK || LOWORD(button) == IDCANCEL))
			{
				EndDialog(window, LOWORD(button));
				return TRUE;
			}

			return FALSE;
		}

		INT_PTR show_native_dialog(const native_dialog& dialog)
		{
			if (dialog.cancelled)
			{
				return IDCANCEL;
			}

			return DialogBoxParamW(utils::nt::library::get_by_address(native_dialog_proc),
				MAKEINTRESOURCEW(DOWNLOAD_CONSENT), nullptr, native_dialog_proc, reinterpret_cast<LPARAM>(&dialog));
		}

		void show_native_confirmation(const std::shared_ptr<join_request>& request)
		{
			const auto generation = ui_generation;
			const wchar_t* action = L"Load && Join";
			std::string text = "This session requires";
			if (request->packages.empty())
			{
				action = L"Unload && Join";
				text = "Unload the current mod to join?";
			}
			else if (request->join_only)
			{
				action = L"Join";
				text = "Join " + request->map + "?";
			}
			else if (request->map_changed)
			{
				text = "Required content for " + request->map;
			}

			for (const auto& package : request->packages)
			{
				text += "\n" + package.kind + ": " + package.name;
			}

			text += "\nServer: " + std::string{network::net_adr_to_string(request->host)};
			if (request->needs_download)
			{
				action = L"Download && Join";
				if (session.external && !request->base_url.empty())
				{
					const auto end = request->base_url.find('/', request->base_url.find("://") + 3);
					text += "\nSource: " + request->base_url.substr(0, end);
				}

				const auto size = request->plan_ready ? std::optional{request->total} : request->advertised_size;
				if (size)
				{
					text += request->plan_ready ? "\nDownload: " : "\nDownload: up to ";
					text += *size < 1024 * 1024 ? std::format("{} B", *size)
						: std::format("{:.1f} MiB", static_cast<double>(*size) / (1024 * 1024));
				}
				else
				{
					text += "\nYou'll see the size before downloading the content.";
				}
			}

			if (!request->packages.empty() && !details.empty())
			{
				text += "\n" + details;
			}

			// The download worker owns the dialog so the game keeps pumping the lobby.
			set_status("native_confirm", "");
			queue_work(request, [generation, action, text = std::move(text)](const std::shared_ptr<join_request>& current)
			{
				const auto result = show_native_dialog({utils::string::convert(text), action, current->cancelled});
				if (result == -1)
				{
					throw std::runtime_error("Could not open the download confirmation.");
				}

				scheduler::once([current, generation, result]
				{
					if (!is_current(current) || ui_generation != generation)
					{
						return;
					}

					if (result == IDOK)
					{
						accept_request(static_cast<double>(generation), true);
					}
					else
					{
						cancel_join();
					}
				}, scheduler::main);
			});
		}

		void update_native_menu(const bool menu_visible)
		{
			// An error already shown in-game should not reappear when another popup covers it.
			if (std::exchange(error_needs_presentation, false) && !menu_visible)
			{
				const auto text = utils::string::convert(details);
				set_status("", "");
				native_error_cancelled = std::make_shared<std::atomic_bool>(false);
				queue_work([text, cancelled = native_error_cancelled]
				{
					if (show_native_dialog({text, nullptr, *cancelled}) == -1)
					{
						console::error("[Download] Could not display the download error: %ls\n", text.c_str());
					}
				});
			}

			// The join remains cancellable while a new host query is in flight and pending is empty.
			const auto preparing = status == "preparing" && party::is_connection_attempt_current(checked_attempt);
			const auto needs_fallback = !menu_visible && (preparing || (pending && is_current(pending)));
			const auto needs_progress = preparing || status == "checking" || status == "installing"
				|| status == "downloading" || status == "verifying";

			// Honor Cancel before closing the dialog or switching its progress mode.
			if (check_native_cancellation())
			{
				return;
			}

			if (!needs_fallback || !needs_progress)
			{
				native_progress.reset();

				if (needs_fallback && status == "confirm")
				{
					show_native_confirmation(pending);
				}

				return;
			}

			try
			{
				const auto attempt_id = preparing ? checked_attempt : pending->attempt_id;
				const auto total = pending ? pending->total : 0;
				const auto marquee = total == 0;

				if (!native_progress || native_progress->attempt_id != attempt_id || native_progress->marquee != marquee)
				{
					auto& progress = native_progress.emplace(attempt_id, marquee).dialog;
					progress.set_title("S2x - Session content");

					if (!progress.show(marquee, GetActiveWindow()))
					{
						throw std::runtime_error("Could not open the download progress dialog.");
					}
				}

				auto& progress = native_progress->dialog;
				const auto file = status == "downloading" ? pending->current_file.copy() : std::string{};
				progress.set_line(1, file.empty() ? details : "Downloading " + file);

				if (total)
				{
					progress.set_progress(pending->progress.load(), total);
				}
			}
			catch (const std::exception& error)
			{
				console::error("[Download] %s\n", error.what());
				cancel_join();
				set_status("error", error.what());
			}
		}

		bool update_menu()
		{
			if (!*game::hks::lui_lua_state || (status == "confirm" && !can_confirm_in_game()))
			{
				return false;
			}

			game::LUI_EnterCriticalSection();
			const auto unlock = utils::finally([] { game::LUI_LeaveCriticalSection(); });
			try
			{
				const auto update = ui_scripting::get_globals().get("S2xContentUpdate");
				if (!update.is<ui_scripting::function>())
				{
					return false;
				}

				ui_scripting::table state;
				state["state"] = status == "native_confirm" ? "" : status;
				if (!status.empty() && status != "native_confirm")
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
					state["joinOnly"] = pending && pending->join_only;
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

				const auto result = update.as<ui_scripting::function>()(state);
				return !result.empty() && result[0].is<bool>() && result[0].as<bool>();
			}
			catch (const std::exception& error)
			{
				console::warn("[Download] Could not update the download menu: %s\n", error.what());
				return false;
			}
		}

		void install_lua_api()
		{
			const auto lua = ui_scripting::get_globals();
			ui_scripting::table api;
			lua["downloads"] = api;

			if (!ui_scripting::has_custom_ui_scripts())
			{
				api["accept"] = [](const double generation)
				{
					// A later require can load custom menu code after this callback was installed.
					if (!ui_scripting::has_custom_ui_scripts())
					{
						scheduler::once([generation] { accept_request(generation, false); }, scheduler::main);
					}
				};
			}

			api["cancel"] = [](const double generation)
			{
				scheduler::once([generation]
				{
					if (generation == static_cast<double>(ui_generation))
					{
						cancel_join();
					}
				}, scheduler::main);
			};
		}
	}

	std::optional<preview_source> get_session_preview(const std::string& map)
	{
		if (selected.map != map || selected.map_path.empty())
		{
			return std::nullopt;
		}

		return selected.preview;
	}

	bool prepare_join(const utils::info_string& info, const std::uint64_t attempt_id,
		const game::netadr_s& host, const std::function<void()>& reconnect)
	{
		if (game::environment::is_dedicated())
		{
			return false;
		}

		if (check_native_cancellation())
		{
			return true;
		}

		if (status == "rotation")
		{
			set_status("", "");
		}

		if (info.get("content_version") != content::protocol_version)
		{
			return reject("Incompatible content protocol. Make sure both you and the host are running the latest version of S2x.");
		}

		const auto mode = info.get("mode");
		const auto map_name = content::map_id_for_mode(info.get("mapname"), mode);
		const auto map = content::map_id_for_mode(info.get("content_map"), mode);
		const auto mod = info.get("content_mod");
		const auto stock_map = content::is_stock_map_zone(map_name);
		if (stock_map)
		{
			if (map == map_name)
			{
				return reject("This server requires a replacement for a stock map. Custom maps must use a unique name.");
			}

			if (!fastfiles::map_exists(map_name))
			{
				return reject("The server is running the stock map " + map_name + ". Install that map before joining.");
			}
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
			checking_offer = {};
			if (activated_attempt == attempt_id)
			{
				return reject("The host's content requirements changed. Please join again.");
			}

			if (!has_manual_requirements(info))
			{
				return reject("The host could not prepare its content. Ask the host to check the S2x console.");
			}

			if (restore_before_manual_join(attempt_id, info.get("session_id"), reconnect))
			{
				return true;
			}

			if (matches_manual_content(info, map_name))
			{
				set_status("", "");
				return false;
			}

			return reject("Install and load the required content manually before joining this host.");
		}

		auto request = std::make_shared<join_request>();

		for (const std::string kind : { "mod", "map" })
		{
			const auto key = "content_" + kind;
			const auto& name = kind == "map" ? map : mod;
			const auto hash = info.get(key + "_hash");
			const auto paths_hash = info.get(key + "_paths");
			if (info.get(key).empty() && hash.empty())
			{
				continue;
			}

			if (!content::valid_name(name) || (!hash.empty() && !content::valid_hash(hash))
				|| (!paths_hash.empty() && !content::valid_hash(paths_hash))
				|| (kind == "map" && name != map_name))
			{
				return reject("The host supplied invalid content requirements.");
			}

			auto& package = request->packages.emplace_back(kind, name, hash, paths_hash);
			if (kind == "map")
			{
				package.preview = content::parse_map_preview(name, info.get("content_map_preview"));
			}
		}

		request->attempt_id = attempt_id;
		request->session_id = checked_session;
		request->host = host;
		request->mode = mode;
		request->map = map_name;

		const std::string address = network::net_adr_to_string(host);
		const auto external = info.get("sv_wwwBaseUrl");
		request->external = !external.empty();

		if (!request->packages.empty() && info.get("content_download") != "0")
		{
			request->base_url = utils::download::resolve_base_url(external, address);
			if (request->base_url.empty())
			{
				return reject("The host supplied an invalid content download URL.");
			}
		}

		const auto custom_map = !map_name.empty() && !stock_map && !request->packages.empty();
		session = { info.get("hostname"), request->base_url, custom_map ? map_name : "", mod, request->external };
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

		request->reconnect = reconnect;

		if (info.get("content_pending") == "1")
		{
			if (request->packages.empty())
			{
				return reject("The host supplied empty content requirements.");
			}

			wait_for_host(request);
			return true;
		}

		if (status == "preparing")
		{
			prepare_deadline = {};
			set_status("", "");
		}

		// Once preparation finishes, every advertised package needs a manifest hash.
		for (const auto& package : request->packages)
		{
			if (package.hash.empty())
			{
				return reject("The host supplied invalid content requirements.");
			}
		}

		const auto previous = std::exchange(checking_offer, {});
		if (previous.request && previous.request->attempt_id == attempt_id)
		{
			request->map_changed = custom_map && previous.request->map != map_name;
			if (same_offer(*previous.request, *request))
			{
				if (!previous.error.empty())
				{
					console::error("[Download] %s\n", previous.error.data());
					return reject(previous.error);
				}

				if (!request->map_changed)
				{
					pending = previous.request;
					pending->map = map_name;
					pending->reconnect = reconnect;
					accept_content(pending);
					return true;
				}
			}
		}

		if (!request->map_changed && activated_attempt == attempt_id && use_active_content(info))
		{
			set_status("", "");
			return false;
		}

		if (request->packages.empty() && mods::get_loaded_mod().empty() && selected.map_path.empty())
		{
			return false;
		}

		if (++rechecks > 3)
		{
			return reject("The host kept changing its required content. Please try joining again.");
		}

		if (!request->packages.empty() && caches.empty())
		{
			try
			{
				// The engine can read mounted files even after the download worker finishes.
				caches = content_storage::open();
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
			if (mods::get_loaded_mod().empty())
			{
				activate(request);
			}
			else
			{
				set_status("confirm", "This session uses no mod. Unload the current mod and join?");
			}
		}
		else
		{
			find_local_roots(*request);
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
		restore_selection();
	}

	bool active()
	{
		return pending != nullptr;
	}

	bool use_active_content(const utils::info_string& info)
	{
		if (info.get("content_version") != content::protocol_version
			|| !info.get("content_pending").empty() || mods::is_changing())
		{
			return false;
		}

		const auto mode = info.get("mode");
		const auto map_name = content::map_id_for_mode(info.get("mapname"), mode);
		if (!info.get("content_error").empty())
		{
			return selected.mod_hash.empty() && selected.map_hash.empty()
				&& has_manual_requirements(info) && matches_manual_content(info, map_name);
		}

		const auto map = content::map_id_for_mode(info.get("content_map"), mode);
		const auto mod = info.get("content_mod");
		for (const std::string kind : { "mod", "map" })
		{
			const auto key = "content_" + kind;
			const auto& name = kind == "map" ? map : mod;
			const auto hash = info.get(key + "_hash");
			if ((!info.get(key).empty() || !hash.empty()) && (!content::valid_name(name) || !content::valid_hash(hash)))
			{
				return false;
			}
		}

		const auto stock_map = content::is_stock_map_zone(map_name);
		if ((!map.empty() && (map != map_name || stock_map)) || !mods::is_loaded(mod)
			|| info.get("content_mod_hash") != selected.mod_hash)
		{
			return false;
		}

		if (info.get("content_map_hash") != selected.map_hash)
		{
			// The same lobby can release its standalone usermap before launching a stock map.
			if (!stock_map || selected.session_id.empty() || selected.session_id != info.get("session_id")
				|| !game::virtual_lobby_loaded() || !fastfiles::map_exists(map_name))
			{
				return false;
			}

			auto next = selected;
			next.map = map_name;
			next.map_hash.clear();
			next.map_path.clear();
			next.preview = {};
			set_selection(std::move(next));
			return true;
		}

		// A rotation can select another map supplied entirely by the already verified mod.
		selected.map = map_name;
		fastfiles::set_session_usermap(selected.map, selected.map_path, selected.mod_path);
		return true;
	}

	void begin_map_rotation(const std::string& host, const std::string& map)
	{
		session = { host, {}, map, {}, false };
		set_status("rotation", "The server changed maps. Checking required content...");
	}

	void connection_failed(const std::string& reason)
	{
		if (check_native_cancellation())
		{
			return;
		}

		if (!reason.empty())
		{
			reject(reason);
			return;
		}

		if (checking_offer.request)
		{
			const auto previous = std::exchange(checking_offer, {});
			reject(previous.error.empty() ? "Could not confirm the server's current map. Please try joining again."
				: previous.error);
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
		else if (status == "joining" || (personal_mod && status.empty() && !party::has_session(selected.session_id)))
		{
			set_status("error", "Content is ready, but the session could not be joined. Please try joining again.");
		}

		restore_selection();
	}

	void leave_session()
	{
		previous_lobby.reset();
		selected.session_id.clear();
		restore_selection();
	}

	void clear_selection()
	{
		party::cancel_pending_connection();
		++restore_generation;
		previous_lobby.reset();
		personal_mod.reset();
		set_selection({});
	}

	void restore_selection()
	{
		if ((personal_mod || previous_lobby) && !pending)
		{
			schedule_restore(nullptr);
		}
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
			scheduler::loop(check_native_cancellation, scheduler::main);
			scheduler::loop([] { update_native_menu(update_menu()); }, scheduler::main, 200ms);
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
