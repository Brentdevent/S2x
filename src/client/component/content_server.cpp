#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "content_server.hpp"

#include "console/console.hpp"
#include "content_query.hpp"
#include "dedicated_party.hpp"
#include "fastfiles.hpp"
#include "headquarters.hpp"
#include "mods.hpp"
#include "network.hpp"
#include "party.hpp"
#include "scheduler.hpp"

#include "game/content.hpp"

#include <utils/cryptography.hpp>
#include <utils/download.hpp>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <utils/thread.hpp>

#include <httplib.h>
#include <semaphore>

namespace content_server
{
	namespace
	{
		constexpr size_t chunk_size = 64 * 1024;

		game::dvar_t* sv_max_download_rate{};
		game::dvar_t* sv_www_base_url{};

		class upload_limiter
		{
		public:
			void set_rate(const int kib_per_second)
			{
				std::lock_guard lock(mutex_);
				const auto rate = static_cast<size_t>(kib_per_second) * 1024;
				if (rate != bytes_per_second_)
				{
					bytes_per_second_ = rate;
					next_upload_ = {};
					changed_.notify_all();
				}
			}

			size_t reserve(const size_t length)
			{
				using clock = std::chrono::steady_clock;
				std::unique_lock lock(mutex_);

				while (bytes_per_second_)
				{
					// Reserve from one timeline shared by all HTTP workers. Allow 50 ms of burst.
					const auto rate = bytes_per_second_;
					const auto count = std::min({ length, chunk_size, rate / (1s / burst_interval) });

					const std::chrono::duration<double> duration{ static_cast<double>(count) / static_cast<double>(rate) };
					const auto now = clock::now();
					const auto ready = std::max(next_upload_, now - burst_interval) + std::chrono::ceil<clock::duration>(duration);
					next_upload_ = ready;

					if (ready <= now || !changed_.wait_until(lock, ready, [&] { return bytes_per_second_ != rate; }))
					{
						return count;
					}
				}

				return std::min(length, chunk_size);
			}

		private:
			static constexpr auto burst_interval = 50ms;

			std::mutex mutex_;
			std::condition_variable changed_;
			size_t bytes_per_second_{};
			std::chrono::steady_clock::time_point next_upload_{};
		};

		constexpr auto max_downloads = headquarters::session_capacity;
		std::counting_semaphore<max_downloads> download_slots{max_downloads};
		upload_limiter uploads;

		struct endpoint
		{
			std::string address;
			int port{};

			bool operator==(const endpoint&) const = default;
		};

		struct selection
		{
			endpoint bind;
			std::string mode;
			std::vector<content::package_source> packages;

			bool operator==(const selection&) const = default;
		};

		struct hosted_file
		{
			std::filesystem::path path;
			content::file_stamp stamp;
		};

		struct hosted_package
		{
			content::manifest manifest;
			content::file preview{};
			std::string mirror_paths;
			std::string mirror_paths_hash;
		};

		struct catalog
		{
			std::vector<content::package_source> sources;
			std::map<std::string, hosted_package> packages;
			std::map<std::string, hosted_file> files;
			std::uint64_t download_size{};
		};

		std::mutex mutex;
		std::condition_variable changed;
		selection active;
		std::atomic_uint64_t generation{};
		std::shared_ptr<const catalog> published;

		// An empty string selects built-in hosting. An invalid setting leaves the optional unset.
		std::optional<std::string> external_url{ "" };
		std::string bind_error;
		std::string last_error;

		bool stopping{};
		std::thread worker;

		std::vector<content::package_source> get_packages(const std::string& map)
		{
			std::vector<content::package_source> result;
			const auto mod = mods::get_loaded_mod();
			const auto root = mods::get_loaded_mod_path();
			if (!mod.empty())
			{
				const auto id = utils::string::to_lower(mod);
				result.push_back({ "mod", content::valid_name(id) ? id : mod, { root }, mods::get_loaded_metadata_hash() });
			}

			const auto map_id = content::map_id_for_mode(map, game::environment::get_online_mode_info().token);
			auto directories = fastfiles::get_usermap_directories(map_id);
			if (!directories.empty())
			{
				result.push_back({ "map", map_id, std::move(directories) });
			}

			return result;
		}

		selection get_selection()
		{
			const auto socket = *game::ip_socket;
			sockaddr_in address{};
			int length = sizeof(address);
			char ip[INET_ADDRSTRLEN]{};
			if (!socket || socket == INVALID_SOCKET || getsockname(socket, reinterpret_cast<sockaddr*>(&address), &length) != 0
				|| address.sin_family != AF_INET || !address.sin_port
				|| !inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip)))
			{
				return {};
			}

			party::session::connect_info info{};
			std::string map;
			if (headquarters::get_connect_info(info) || dedicated_party::get_connect_info(info)
				|| party::get_invite_connect_info(info))
			{
				map = info.map_name;
				if (info.type == party::session::kind::social && game::is_server_running())
				{
					map = party::loaded_map_name();
				}
			}
			else if (game::is_server_running())
			{
				map = party::loaded_map_name();
			}
			else
			{
				return {};
			}

			auto packages = get_packages(map);
			if (packages.empty())
			{
				return {};
			}

			return { { ip, ntohs(address.sin_port) }, game::environment::is_zombies() ? "zm" : "mp", std::move(packages) };
		}

		// The caller holds the catalog lock.
		bool is_published(const content::package_source& source)
		{
			if (!published)
			{
				return false;
			}

			// A map manifest can include files from the active mod.
			return source.kind == "map" ? published->sources == active.packages
				: std::ranges::find(published->sources, source) != published->sources.end();
		}

		void refresh_selection()
		{
			if (sv_max_download_rate)
			{
				uploads.set_rate(sv_max_download_rate->current.integer);
			}

			auto next = get_selection();
			std::lock_guard lock(mutex);

			static std::string configured_url;
			const auto* url = sv_www_base_url && sv_www_base_url->current.string ? sv_www_base_url->current.string : "";
			if (configured_url != url)
			{
				configured_url = url;
				external_url = utils::download::resolve_base_url(configured_url);
				if (!configured_url.empty() && external_url->empty())
				{
					external_url.reset();
					console::warn("[Download] sv_wwwBaseURL must be an HTTP or HTTPS base URL of at most 512 bytes, "
						"without credentials, a query or a fragment.\n");
				}
			}

			if (!external_url || !external_url->empty())
			{
				next.bind = {};
			}

			if (!stopping && next != active)
			{
				if (next.bind != active.bind || next.mode != active.mode)
				{
					published.reset();
				}

				active = std::move(next);
				if (published && std::ranges::none_of(active.packages, is_published))
				{
					published.reset();
				}

				++generation;
				bind_error.clear();
				last_error.clear();
				changed.notify_one();
			}
		}

		// Call under the catalog lock. Only unchanged packages remain available during a rotation.
		const hosted_package* published_package(const content::package_source& source)
		{
			if (is_published(source))
			{
				const auto entry = published->packages.find(source.kind);
				if (entry != published->packages.end())
				{
					return &entry->second;
				}
			}

			return nullptr;
		}

		const content::manifest* find_package(const std::string& hash, const bool json)
		{
			for (const auto& source : active.packages)
			{
				const auto* package = published_package(source);
				if (!package)
				{
					continue;
				}

				if (json ? package->manifest.hash == hash
					: package->manifest.file_hashes.contains(hash) || package->preview.hash == hash)
				{
					return &package->manifest;
				}
			}

			return nullptr;
		}

		void stream_content(httplib::Response& response, std::uint64_t revision, const std::string& hash, const bool json,
			const size_t size, httplib::ContentProvider write)
		{
			if (!download_slots.try_acquire())
			{
				response.status = 503;
				response.set_header("Retry-After", "2");
				return;
			}

			auto release = utils::finally([] { download_slots.release(); });
			response.set_content_provider(size, json ? "application/json" : "application/octet-stream",
				[revision, hash, json, write = std::move(write)]
				(const size_t offset, const size_t length, httplib::DataSink& sink) mutable
				{
					const auto count = uploads.reserve(length);
					if (revision != generation)
					{
						std::lock_guard lock(mutex);
						if (!find_package(hash, json))
						{
							return false;
						}

						revision = generation.load();
					}

					return write(offset, count, sink);
				}, [](bool) { download_slots.release(); });
			release.cancel();
		}

		void serve(const httplib::Request& request, httplib::Response& response)
		{
			const auto hash = request.matches[1].str();
			const auto json = request.matches[2].matched;
			std::unique_lock lock(mutex);
			const auto snapshot = published;
			const auto revision = generation.load();
			const auto* package = find_package(hash, json);
			lock.unlock();

			if (!package)
			{
				response.status = 404;
				return;
			}

			if (json)
			{
				const std::shared_ptr<const std::string> data(snapshot, &package->json);
				stream_content(response, revision, hash, true, data->size(),
					[data](const size_t offset, const size_t length, httplib::DataSink& sink)
					{
						return sink.write(data->data() + offset, length);
					});
				return;
			}

			const auto found = snapshot->files.find(hash);
			if (found == snapshot->files.end())
			{
				response.status = 404;
				return;
			}

			try
			{
				content::file_stamp stamp;
				const auto file = content::open_original(found->second.path, stamp);
				if (stamp != found->second.stamp)
				{
					response.status = 409;
					return;
				}

				stream_content(response, revision, hash, false, stamp.size,
					[file](const size_t offset, const size_t length, httplib::DataSink& sink)
					{
						std::array<char, chunk_size> buffer;
						return _fseeki64(file.get(), offset, SEEK_SET) == 0
							&& std::fread(buffer.data(), 1, length, file.get()) == length && sink.write(buffer.data(), length);
					});
			}
			catch (const std::exception&)
			{
				response.status = 409;
			}
		}

		struct listener
		{
			httplib::Server server;
			std::thread thread;
			endpoint bound;

			listener()
			{
				// Keep one worker available to answer new requests while a full lobby is downloading.
				server.new_task_queue = [] { return new httplib::ThreadPool(4, max_downloads + 1, max_downloads); };
				server.set_socket_options([](const SOCKET socket)
				{
					httplib::set_socket_opt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);

					// Keep more data in flight between blocking writes on higher-latency connections.
					constexpr int min_send_buffer_size = 1024 * 1024;
					int send_buffer_size{};
					int option_length = sizeof(send_buffer_size);
					if (game::environment::is_dedicated()
						&& getsockopt(socket, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<char*>(&send_buffer_size), &option_length) == 0
						&& send_buffer_size < min_send_buffer_size)
					{
						httplib::set_socket_opt(socket, SOL_SOCKET, SO_SNDBUF, min_send_buffer_size);
					}
				});
				server.set_keep_alive_max_count(1);
				server.set_read_timeout(5s);
				server.set_write_timeout(10s);
				server.set_payload_max_length(0);

				server.set_post_routing_handler([](const httplib::Request&, httplib::Response& response)
				{
					response.set_header("Cache-Control", response.status == 200 || response.status == 206
						? "public, max-age=31536000, immutable" : "no-store");
				});

				server.Get(R"(/s2x/content/([a-f0-9]{64})(\.json)?)", serve);
			}

			void stop()
			{
				server.stop();
				if (thread.joinable())
				{
					thread.join();
				}

				bound = {};
			}

			~listener()
			{
				stop();
			}

			std::string bind(const endpoint& target)
			{
				if (bound == target && server.is_running())
				{
					return {};
				}

				stop();
				if (!server.bind_to_port(target.address, target.port))
				{
					return "Could not listen on TCP port " + std::to_string(target.port)
						+ ". Check whether another program is using it.";
				}

				thread = utils::thread::create_named_thread("Content HTTP", [this] { server.listen_after_bind(); });
				server.wait_until_ready();
				if (!server.is_running())
				{
					return "Could not start the content HTTP listener.";
				}

				bound = target;
				return {};
			}
		};

		std::shared_ptr<catalog> build_catalog(const selection& next, content::file_index& previous,
			const utils::download::progress_callback& current)
		{
			auto result = std::make_shared<catalog>();
			result->sources = next.packages;
			content::file_index files;

			for (const auto& source : next.packages)
			{
				const auto file_count = files.size();
				content::mirror_paths paths;
				auto manifest = make_manifest(source, next.mode, previous, files, current, next.bind.port ? nullptr : &paths);

				// The active mod already supplies a map if it owns every resolved file.
				if (files.size() != file_count)
				{
					auto& package = result->packages[source.kind];
					package.manifest = std::move(manifest);

					// Offer artwork alongside the map, outside its mandatory files and launch revision.
					if (source.kind == "map")
					{
						package.preview = content::prepare_map_preview(source, previous, files, next.bind.port ? nullptr : &paths);
					}

					if (!paths.empty())
					{
						package.mirror_paths = content::encode_mirror_paths(paths);
						package.mirror_paths_hash = utils::string::to_lower(utils::cryptography::sha256::compute(package.mirror_paths, true));
					}
				}

				// Keep the mod's original when a usermap supplies the same bytes.
				for (const auto& [path, version] : files)
				{
					if (result->files.try_emplace(version.hash, path, version.stamp).second)
					{
						result->download_size += version.stamp.size;
					}
				}
			}

			previous = std::move(files);
			return result;
		}

		void run()
		{
			listener http;
			content::file_index previous;

			std::unique_lock lock(mutex);
			while (!stopping)
			{
				const auto next = active;
				const auto revision = generation.load();
				const auto current = [revision](std::uint64_t) { return generation == revision; };
				lock.unlock();

				std::shared_ptr<catalog> result;
				std::string error;
				std::string origin_error;

				if (!next.bind.port)
				{
					http.stop();
				}

				if (next.packages.empty())
				{
					previous.clear();
				}
				else
				{
					try
					{
						result = build_catalog(next, previous, current);
						if (next.bind.port)
						{
							origin_error = http.bind(next.bind);
						}
					}
					catch (const std::exception& exception)
					{
						error = exception.what();
					}
				}

				lock.lock();
				if (generation != revision)
				{
					continue;
				}

				if (!error.empty() && error != last_error)
				{
					console::warn("[Download] %s\n", error.data());
				}

				if (!origin_error.empty() && origin_error != bind_error)
				{
					console::warn("[Download] Built-in hosting unavailable. %s\n", origin_error.data());
				}

				bind_error = std::move(origin_error);
				published = std::move(result);
				last_error = std::move(error);

				const auto wake = [revision] { return stopping || generation != revision; };
				if (next.packages.empty())
				{
					changed.wait(lock, wake);
				}
				else
				{
					changed.wait_for(lock, 5s, wake);
				}
			}
		}
	}

	std::string get_launch_revision(const utils::info_string& info)
	{
		// Transport availability does not change which files a match requires.
		std::string requirements;
		for (const auto* key : {"content_mod", "content_mod_hash", "content_map", "content_map_hash",
			"content_error", "content_pending"})
		{
			requirements += info.get(key);
			requirements.push_back('\0');
		}

		return utils::string::to_lower(utils::cryptography::sha256::compute(requirements, true));
	}

	content::manifest make_manifest(const content::package_source& source, const std::string& mode,
		const content::file_index& previous, content::file_index& files, const utils::download::progress_callback& current,
		content::mirror_paths* paths)
	{
		if (source.kind != "mod" || source.directories.empty())
		{
			return content::make_manifest(source, source.name, { mode }, previous, files, current, paths);
		}

		const auto meta = utils::download::check_path(source.directories.front() / "meta.json");
		if (!std::filesystem::is_regular_file(meta))
		{
			return content::make_manifest(source, source.name, { "mp", "zm" }, previous, files, current, paths);
		}

		content::file_stamp stamp;
		const auto file = content::open_original(meta, stamp);
		if (stamp.size > content::max_manifest_size)
		{
			throw std::runtime_error("Mod metadata is too large.");
		}

		const auto mod = mods::get_mod_info(source.name, meta.parent_path());
		if (!mod.valid || !(mode == "mp" ? mod.supports_mp : mod.supports_zm))
		{
			throw std::runtime_error("Invalid mod metadata for this game mode.");
		}

		std::vector<std::string> modes;
		if (mod.supports_mp)
		{
			modes.emplace_back("mp");
		}

		if (mod.supports_zm)
		{
			modes.emplace_back("zm");
		}

		return content::make_manifest(source, mod.name, modes, previous, files, current, paths);
	}

	bool is_hosting_downloads()
	{
		std::lock_guard lock(mutex);
		return !stopping && published && bind_error.empty() && external_url && external_url->empty();
	}

	void append_info(utils::info_string& info, const std::string& map_name)
	{
		const auto required = get_packages(map_name);
		info.set("content_version", content::protocol_version);
		if (required.empty())
		{
			return;
		}

		std::lock_guard lock(mutex);
		std::uint64_t size{};

		for (const auto& source : required)
		{
			const auto key = "content_" + source.kind;
			const auto selected = std::ranges::find(active.packages, source) != active.packages.end();
			const auto ready = selected && is_published(source);
			if (ready && !published->packages.contains(source.kind))
			{
				continue;
			}

			info.set(key, source.name);
			if (!content::valid_name(source.name) || (selected && !last_error.empty()))
			{
				info.set("content_error", "1");
			}
			else if (ready)
			{
				const auto& package = published->packages.at(source.kind);
				info.set(key + "_hash", package.manifest.hash);
				if (!package.mirror_paths_hash.empty())
				{
					info.set(key + "_paths", package.mirror_paths_hash);
				}

				if (!package.preview.hash.empty())
				{
					info.set("content_map_preview", package.preview.hash + ":" + std::to_string(package.preview.size));
					size += package.preview.size;
				}

				size += package.manifest.download_size;
			}
			else
			{
				info.set("content_pending", "1");
			}
		}

		if (info.get("content_map").empty() && info.get("content_mod").empty())
		{
			return;
		}

		if (external_url && !external_url->empty())
		{
			info.set("sv_wwwBaseUrl", *external_url);
		}

		if (!external_url || (external_url->empty() && !bind_error.empty()))
		{
			info.set("content_download", "0");
		}

		if (info.get("content_pending").empty() && info.get("content_error").empty())
		{
			// A split map may share files with the mod that supplies its base zone.
			info.set("content_size", std::to_string(published && required == published->sources ? published->download_size : size));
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

			if (game::environment::is_dedicated())
			{
				content_query::serve([](const std::string& hash) -> std::shared_ptr<const std::string>
				{
					std::lock_guard lock(mutex);
					if (external_url && !external_url->empty())
					{
						for (const auto& source : active.packages)
						{
							const auto* package = published_package(source);
							if (package && hash == package->manifest.hash)
							{
								return { published, &package->manifest.json };
							}

							if (package && hash == package->mirror_paths_hash)
							{
								return { published, &package->mirror_paths };
							}
						}
					}

					return {};
				});

				network::on("s2x_getContentUrl", [](const game::netadr_s& from, const std::string_view& challenge)
				{
					if (challenge.size() != 16 || !std::ranges::all_of(challenge, [](const unsigned char c)
					{
						return std::isxdigit(c) != 0;
					}))
					{
						return;
					}

					std::string url;
					{
						std::lock_guard lock(mutex);
						url = external_url.value_or("");
						utils::info_string paths;
						for (const auto& source : active.packages)
						{
							const auto* package = published_package(source);
							if (package && !package->mirror_paths_hash.empty())
							{
								paths.set(package->manifest.hash, package->mirror_paths_hash);
							}
						}

						url += paths.build();
					}

					network::send(from, "s2x_contentUrl", std::string{challenge} + " " + url);
				});

				scheduler::once([]
				{
					sv_max_download_rate = game::Dvar_RegisterInt("sv_maxDownloadRate", 0, 0,
						std::numeric_limits<int>::max(), game::DVAR_FLAG_NONE);
					sv_www_base_url = game::Dvar_RegisterString("sv_wwwBaseURL", "", game::DVAR_FLAG_NONE);
				}, scheduler::main);
			}

			worker = utils::thread::create_named_thread("Content Manifests", run);
			scheduler::loop(refresh_selection, scheduler::main, 1s);
		}

		void pre_destroy() override
		{
			{
				std::lock_guard lock(mutex);
				stopping = true;
				++generation;
				published.reset();
			}

			changed.notify_one();
			if (worker.joinable())
			{
				worker.join();
			}
		}
	};
}

REGISTER_COMPONENT(content_server::component)
