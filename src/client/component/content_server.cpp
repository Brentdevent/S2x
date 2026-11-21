#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "content_server.hpp"

#include "console/console.hpp"
#include "dedicated_party.hpp"
#include "fastfiles.hpp"
#include "headquarters.hpp"
#include "mods.hpp"
#include "party.hpp"
#include "scheduler.hpp"

#include "game/content.hpp"
#include "game/content_manifest.hpp"

#include <utils/thread.hpp>

#include <condition_variable>
#include <httplib.h>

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

		struct catalog
		{
			std::map<std::string, content::manifest> packages;
			std::map<std::string, hosted_file> files;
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
				result.push_back({ "mod", mod, root });
			}

			const auto zone = fastfiles::get_custom_zone_path(map);
			if (!zone.empty() && (root.empty() || !zone.lexically_relative(root).generic_string().starts_with("zone/")))
			{
				result.push_back({ "map", map, zone.parent_path() });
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

			if (!stopping && next != active)
			{
				active = std::move(next);
				++generation;
				published.reset();
				bind_error.clear();
				last_error.clear();
				changed.notify_one();
			}
		}

		void stream_content(httplib::Response& response, const std::uint64_t revision, const size_t size,
			const char* type, httplib::ContentProvider write)
		{
			response.set_content_provider(size, type,
				[revision, write = std::move(write)](const size_t offset, const size_t length, httplib::DataSink& sink)
				{
					const auto count = uploads.reserve(length);
					return revision == generation && write(offset, count, sink);
				});
		}

		void serve(const httplib::Request& request, httplib::Response& response)
		{
			std::unique_lock lock(mutex);
			const auto snapshot = published;
			const auto revision = generation.load();
			lock.unlock();

			if (!snapshot)
			{
				response.status = 404;
				return;
			}

			const auto hash = request.matches[1].str();
			if (request.matches[2].matched)
			{
				for (const auto& [kind, manifest] : snapshot->packages)
				{
					if (manifest.hash != hash)
					{
						continue;
					}

					const std::shared_ptr<const std::string> json(snapshot, &manifest.json);
					stream_content(response, revision, json->size(), "application/json",
						[json](const size_t offset, const size_t length, httplib::DataSink& sink)
						{
							return sink.write(json->data() + offset, length);
						});
					return;
				}

				response.status = 404;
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

				stream_content(response, revision, stamp.size, "application/octet-stream",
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
				server.new_task_queue = [] { return new httplib::ThreadPool(4, 4, 8); };
				server.set_socket_options([](const SOCKET socket)
				{
					httplib::set_socket_opt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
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

		content::manifest prepare_package(const content::package_source& source, const std::string& mode,
			const content::file_index& previous, content::file_index& files, const utils::download::progress_callback& current)
		{
			if (source.kind != "mod")
			{
				return content::make_manifest(source, source.name, { mode }, previous, files, current);
			}

			const auto meta = source.root / "meta.json";
			utils::download::check_path(meta);
			if (!std::filesystem::is_regular_file(meta))
			{
				return content::make_manifest(source, source.name, { "mp", "zm" }, previous, files, current);
			}

			content::file_stamp stamp;
			const auto file = content::open_original(meta, stamp);
			if (stamp.size > content::max_manifest_size)
			{
				throw std::runtime_error("Mod metadata is too large.");
			}

			const auto mod = mods::get_mod_info(source.name, source.root);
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

			return content::make_manifest(source, mod.name, modes, previous, files, current);
		}

		std::shared_ptr<catalog> build_catalog(const selection& next, content::file_index& previous,
			const utils::download::progress_callback& current)
		{
			auto result = std::make_shared<catalog>();
			content::file_index files;

			for (const auto& source : next.packages)
			{
				result->packages.emplace(source.kind, prepare_package(source, next.mode, previous, files, current));
			}

			for (const auto& [path, version] : files)
			{
				result->files.try_emplace(version.hash, path, version.stamp);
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

				if (next.packages.empty())
				{
					http.stop();
					previous.clear();
				}
				else
				{
					try
					{
						origin_error = http.bind(next.bind);
						result = build_catalog(next, previous, current);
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

	void append_info(utils::info_string& info, const std::string& map_name)
	{
		const auto required = get_packages(map_name);
		info.set("content_version", required.empty() ? "1" : "2");
		if (required.empty())
		{
			return;
		}

		std::lock_guard lock(mutex);
		if (external_url && !external_url->empty())
		{
			info.set("sv_wwwBaseUrl", *external_url);
		}

		const auto can_serve = external_url && (!external_url->empty() || bind_error.empty());
		const auto unavailable = !can_serve || !last_error.empty();
		std::uint64_t size{};

		for (const auto& source : required)
		{
			const auto key = "content_" + source.kind;
			info.set(key, source.name);

			const auto selected = std::ranges::find(active.packages, source) != active.packages.end();
			if (!content::valid_name(source.name) || (selected && unavailable))
			{
				info.set("content_error", "1");
			}
			else if (selected && published)
			{
				const auto& manifest = published->packages.at(source.kind);
				info.set(key + "_hash", manifest.hash);
				size += manifest.size;
			}
			else
			{
				info.set("content_pending", "1");
			}
		}

		if (info.get("content_pending").empty() && info.get("content_error").empty())
		{
			info.set("content_size", std::to_string(size));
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
