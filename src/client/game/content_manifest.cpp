#include <std_include.hpp>
#include "content.hpp"
#include "content_manifest.hpp"

#include <utils/cryptography.hpp>
#include <utils/io.hpp>
#include <utils/string.hpp>

#include <dxgiformat.h>
#include <io.h>
#include <share.h>

namespace content
{
	namespace
	{
		constexpr std::size_t max_files = 4096;
		constexpr std::uint64_t max_preview_size = 1024 * 1024;
		constexpr std::uint64_t max_cinematic_size = 512ull * 1024 * 1024;

		bool is_name_character(const char c)
		{
			return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
		}

		bool valid_title(const std::string_view title)
		{
			return !title.empty() && title.size() <= 128
				&& std::ranges::none_of(title, [](const unsigned char c) { return c < 32 || c == 127; })
				&& MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, title.data(), static_cast<int>(title.size()), nullptr, 0) > 0;
		}

		bool valid_path(std::string_view path, const std::size_t limit = 180)
		{
			if (path.empty() || path.size() > limit || path.front() == '/' || path.back() == '/')
			{
				return false;
			}

			while (!path.empty())
			{
				const auto separator = path.find('/');
				const auto part = path.substr(0, separator);
				if (part.empty() || part.front() == ' ' || part.back() == ' ' || part.back() == '.'
					|| !std::ranges::all_of(part, [](const char c)
					{
						return is_name_character(c) || c == '.' || c == ' ';
					}))
				{
					return false;
				}

				auto stem = part.substr(0, part.find('.'));

				// Windows also recognizes reserved device names with spaces before the extension.
				while (stem.ends_with(' '))
				{
					stem.remove_suffix(1);
				}

				if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul"
					|| (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt"))
						&& stem[3] >= '1' && stem[3] <= '9'))
				{
					return false;
				}

				if (separator == std::string_view::npos)
				{
					break;
				}

				path.remove_prefix(separator + 1);
			}

			return true;
		}

		bool valid_package(const std::string_view kind, const std::string_view name)
		{
			return valid_name(name) && (kind == "mod" || (kind == "map" && !is_stock_map_zone(name)));
		}

		bool is_mod_asset(const std::string_view path)
		{
			if (path.starts_with("zone/") && (path.ends_with(".ff") || path.ends_with(".pak") || path.ends_with(".arena")))
			{
				const auto filename = path.substr(path.rfind('/') + 1);
				return !is_stock_map_zone(filename.substr(0, filename.rfind('.')));
			}

			// GSC includes are resolved relative to the mounted mod, including outside scripts/.
			return path == "meta.json"
				|| path.ends_with(".gsc") || path.ends_with(".gsh")
				|| (path.starts_with("ui_scripts/") && path.ends_with(".lua"));
		}

		std::uint64_t max_file_size(const std::string_view path)
		{
			if (path.ends_with(".ff") || path.ends_with(".pak"))
			{
				return max_package_size;
			}

			if (path.ends_with(".arena"))
			{
				return max_arena_size;
			}

			if (path.ends_with(".bik"))
			{
				return max_cinematic_size;
			}

			return path == "meta.json" ? max_manifest_size : max_script_size;
		}

		bool allowed_file(const std::string_view kind, const std::string_view name,
			const std::string_view path)
		{
			if (!valid_path(path))
			{
				return false;
			}

			if (kind == "mod")
			{
				return is_mod_asset(path);
			}

			const auto prefix = "usermaps/" + std::string{ name } + "/";
			if (kind != "map" || !path.starts_with(prefix))
			{
				return false;
			}

			const auto file = path.substr(prefix.size());
			if (file.find('/') != std::string_view::npos)
			{
				return false;
			}

			const auto dot = file.rfind('.');
			const auto extension = dot == std::string_view::npos ? "" : file.substr(dot);
			const auto stem = file.substr(0, dot);
			if (extension == ".bik")
			{
				// Unlike fastfiles, movies have no language, cache or companion variants.
				return stem.starts_with(name) && stem.substr(name.size()) == "_load";
			}

			if (extension != ".ff" && extension != ".pak" && extension != ".arena")
			{
				return false;
			}

			return is_map_zone(stem, name);
		}

		// The MP language table supplies the zone folder (0x72D3B0) and fastfile prefix (0x72D2F0).
		constexpr std::pair<const char*, const char*> languages[] =
		{
			{ "english", "eng" }, { "english_safe", "ens" }, { "french", "fra" }, { "german", "deu" },
			{ "italian", "ita" }, { "spanish", "spa" }, { "spanishna", "sna" },
			{ "russian_full", "ruf" }, { "russian_partial", "rup" }, { "polish_full", "pof" },
			{ "polish_partial", "pop" }, { "portuguese", "por" }, { "japanese_full", "jpf" },
			{ "japanese_partial", "jpp" }, { "simplified_chinese", "sch" },
			{ "traditional_chinese", "tch" }, { "arabic", "ara" }, { "czech", "cze" }, { "korean", "kor" }
		};

		bool is_shared_zone(const std::filesystem::path& directory)
		{
			// A usermap keeps localized files beside its base. Shared zone and install folders use language subfolders.
			return _wcsicmp(directory.parent_path().filename().c_str(), L"usermaps") != 0;
		}

		// The loading movies shipped with S2 use KB2g/KB2j. BIKi uses the same
		// 44-byte prefix and frame index. Only KB2j has an extra header word.
		bool valid_cinematic(std::FILE* file, const std::uint64_t size)
		{
			struct bink_header
			{
				char magic[4];
				std::uint32_t size_minus_eight;
				std::uint32_t frames;
				std::uint32_t largest_frame;
				std::uint32_t frame_count;
				std::uint32_t width;
				std::uint32_t height;
				std::uint32_t rate;
				std::uint32_t rate_divisor;
				std::uint32_t flags;
				std::uint32_t tracks;
			};

			static_assert(sizeof(bink_header) == 44);
			static_assert(offsetof(bink_header, tracks) == 40);

			bink_header header{};
			if (size > max_cinematic_size || std::fread(&header, sizeof(header), 1, file) != 1)
			{
				return false;
			}

			const std::string_view magic(header.magic, sizeof(header.magic));
			if ((magic != "BIKi" && magic != "KB2g" && magic != "KB2j") || header.size_minus_eight != size - 8
				|| !header.frames || header.frames > 65536 || header.frames != header.frame_count
				|| !header.width || !header.height || header.width > 4096 || header.height > 2160
				|| !header.rate || !header.rate_divisor || header.tracks > 64 || header.largest_frame > size)
			{
				return false;
			}

			// Each track adds three words. The index contains one offset per
			// frame (low bit marks a keyframe) followed by the end of the file.
			const auto extra = (magic == "KB2j" ? 4u : 0u) + 12u * header.tracks;
			const auto data = sizeof(header) + extra + 4ull * (header.frames + 1);
			if (data >= size || std::fseek(file, static_cast<long>(extra), SEEK_CUR) != 0)
			{
				return false;
			}

			std::vector<std::uint32_t> offsets(header.frames + 1);
			if (std::fread(offsets.data(), sizeof(offsets[0]), offsets.size(), file) != offsets.size()
				|| (offsets.front() & ~1u) != data)
			{
				return false;
			}

			auto previous = offsets.front() & ~1u;
			for (std::size_t i = 1; i < offsets.size(); ++i)
			{
				const auto offset = offsets[i] & ~1u;
				if (offset <= previous || offset - previous > header.largest_frame)
				{
					return false;
				}

				previous = offset;
			}

			return previous == size;
		}

		std::string mod_mirror_path(const std::string& name, std::filesystem::path directory,
			const std::filesystem::path& original)
		{
			if (!directory.has_filename())
			{
				directory = directory.parent_path();
			}

			std::string prefix;
			if (_wcsicmp(directory.parent_path().filename().c_str(), L"mods") == 0)
			{
				directory = directory.parent_path().parent_path();
			}
			else
			{
				// A mounted cache can also be used as a mod source.
				prefix = "mods/" + name + "/";
			}

			// open_original verified the complete path. Keep its spelling below the public root.
			const std::filesystem::path relative{original.native().substr(directory.native().size())};
			return prefix + utils::io::path_to_utf8(relative.relative_path());
		}

		[[noreturn]] void invalid_manifest()
		{
			throw std::runtime_error("Invalid content manifest.");
		}

		rapidjson::Document parse_json(const std::string& data)
		{
			if (data.size() > max_manifest_size)
			{
				invalid_manifest();
			}

			rapidjson::Document document;
			document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(data.data(), data.size());
			if (document.HasParseError())
			{
				invalid_manifest();
			}

			return document;
		}

		std::string string_value(const rapidjson::Value& value)
		{
			if (!value.IsString())
			{
				invalid_manifest();
			}

			return {value.GetString(), value.GetStringLength()};
		}

		std::string string_member(const rapidjson::Value& object, const char* key)
		{
			const auto member = object.FindMember(key);
			if (member == object.MemberEnd())
			{
				invalid_manifest();
			}

			return string_value(member->value);
		}
	}

	bool valid_name(const std::string_view name)
	{
		return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, is_name_character);
	}

	bool valid_map_for_mode(const std::string_view name, const std::string_view mode)
	{
		constexpr std::string_view zombies_prefix = "mp_zombie_";
		if (mode == "zm")
		{
			return name.starts_with(zombies_prefix) && std::ranges::all_of(name, [](const unsigned char c)
			{
				return std::isalnum(c) != 0 || c == '_';
			});
		}

		// Arena registration lowercases map names, including the reserved Zombies prefix.
		const auto prefix = name.substr(0, zombies_prefix.size());
		return mode == "mp" && name.starts_with("mp_")
			&& utils::string::to_lower(std::string{prefix}) != zombies_prefix;
	}

	std::string map_id_for_mode(const std::string_view name, const std::string_view mode)
	{
		// Check the engine's case-sensitive mode prefix before folding the content ID.
		if (!valid_map_for_mode(name, mode))
		{
			return {};
		}

		auto id = utils::string::to_lower(std::string{name});
		if (!valid_name(id))
		{
			return {};
		}

		return id;
	}

	bool valid_hash(const std::string_view hash)
	{
		return hash.size() == 64 && std::ranges::all_of(hash, [](const char c)
		{
			return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
		});
	}

	std::string display_title(const std::string& title, const std::string& fallback)
	{
		return valid_title(title) && title.find_first_not_of(' ') != std::string::npos ? title : fallback;
	}

	std::string encode_mirror_paths(const mirror_paths& paths)
	{
		rapidjson::StringBuffer buffer;
		rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
		writer.StartArray();

		for (const auto& entry : paths)
		{
			writer.String(entry.second);
		}

		writer.EndArray();
		return {buffer.GetString(), buffer.GetSize()};
	}

	mirror_paths parse_mirror_paths(const std::string& data)
	{
		const auto document = parse_json(data);
		if (!document.IsArray() || document.Size() > max_files)
		{
			throw std::runtime_error("Invalid external download paths.");
		}

		mirror_paths paths;
		for (const auto& value : document.GetArray())
		{
			auto original = string_value(value);
			auto path = utils::string::to_lower(original);
			if (!valid_path(path, 256) || !paths.emplace(std::move(path), std::move(original)).second)
			{
				throw std::runtime_error("Invalid external download paths.");
			}
		}

		return paths;
	}

	std::string mirror_file_path(const mirror_paths& paths, const std::string& kind,
		const std::string& name, const std::string& path)
	{
		const auto key = kind == "mod" ? "mods/" + name + "/" + path : path;
		const auto entry = paths.find(key);
		return entry == paths.end() ? key : entry->second;
	}

	package parse_manifest(const std::string& data)
	{
		const auto document = parse_json(data);
		if (!document.IsObject())
		{
			invalid_manifest();
		}

		const auto kind = string_member(document, "kind");
		const auto name = string_member(document, "name");
		if (!valid_package(kind, name)
			|| !document.HasMember("version") || !document["version"].IsInt() || document["version"].GetInt() != 1
			|| !document.HasMember("modes") || !document["modes"].IsArray() || document["modes"].Empty()
			|| !document.HasMember("files") || !document["files"].IsArray()
			|| document["files"].Empty() || document["files"].Size() > max_files)
		{
			invalid_manifest();
		}

		package result{ kind, name, string_member(document, "title") };
		for (const auto& value : document["modes"].GetArray())
		{
			if (!value.IsString())
			{
				invalid_manifest();
			}

			const std::string_view supported{ value.GetString(), value.GetStringLength() };
			if (supported != "mp" && supported != "zm")
			{
				invalid_manifest();
			}

			result.modes.emplace_back(supported);
		}

		if (!valid_title(result.title))
		{
			invalid_manifest();
		}

		std::set<std::string> paths;
		for (const auto& value : document["files"].GetArray())
		{
			if (!value.IsObject() || !value.HasMember("size") || !value["size"].IsUint64())
			{
				invalid_manifest();
			}

			file entry{ string_member(value, "path"), string_member(value, "sha256"), value["size"].GetUint64() };
			if (!allowed_file(kind, name, entry.path) || !valid_hash(entry.hash) || entry.size > max_file_size(entry.path)
				|| entry.size > max_package_size - result.size || !paths.insert(entry.path).second)
			{
				invalid_manifest();
			}

			result.size += entry.size;
			result.files.push_back(std::move(entry));
		}

		for (const auto& path : paths)
		{
			for (auto separator = path.find('/'); separator != std::string::npos; separator = path.find('/', separator + 1))
			{
				if (paths.contains(path.substr(0, separator)))
				{
					invalid_manifest();
				}
			}
		}

		if (kind == "map" && !paths.contains("usermaps/" + name + "/" + name + ".ff"))
		{
			invalid_manifest();
		}

		if (kind == "mod" && paths.size() == 1 && paths.contains("meta.json"))
		{
			invalid_manifest();
		}

		return result;
	}

	package parse_manifest(const std::string& data, const std::string& kind,
		const std::string& name, const std::string& mode)
	{
		auto result = parse_manifest(data);
		if (result.kind != kind || result.name != name)
		{
			invalid_manifest();
		}

		if (std::ranges::find(result.modes, mode) == result.modes.end())
		{
			throw std::runtime_error("This content does not support the current game mode.");
		}

		return result;
	}

	void check_cached_directory(const std::filesystem::path& directory, const std::vector<file>& files)
	{
		const auto root = utils::download::check_path(directory);
		if (!std::filesystem::exists(root))
		{
			return;
		}

		std::unordered_set<std::filesystem::path> expected;
		expected.reserve(files.size());

		for (const auto& file : files)
		{
			expected.emplace(file.path_in(root));
		}

		for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
		{
			const auto& path = entry.path();
			utils::download::check_path(path);
			if (!entry.is_regular_file())
			{
				continue;
			}

			if (path.extension() == ".part" && expected.contains(std::filesystem::path{path}.replace_extension()))
			{
				// A crash may leave an unfinished transfer in the cache.
				std::filesystem::remove(path);
			}
			else if (!expected.contains(path))
			{
				throw std::runtime_error("The downloaded package contains unexpected files. "
					"Remove it from the content cache and retry.");
			}
		}
	}

	std::shared_ptr<std::FILE> open_original(const std::filesystem::path& original, file_stamp& stamp,
		std::filesystem::path* resolved)
	{
		const auto path = utils::download::check_path(original);

		// Holding this handle denies writes and replacement while hashing or sending the original.
		auto* stream = _wfsopen(path.c_str(), L"rb", _SH_DENYWR);
		if (!stream)
		{
			throw std::runtime_error("Could not open content file: " + path.string());
		}

		const auto file = std::shared_ptr<std::FILE>(stream, std::fclose);
		const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file.get())));
		BY_HANDLE_FILE_INFORMATION info{};
		FILE_BASIC_INFO times{};
		if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info)
			|| !GetFileInformationByHandleEx(handle, FileBasicInfo, &times, sizeof(times))
			|| (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
		{
			throw std::runtime_error("Could not identify the original content file.");
		}

		// Check the opened handle too, in case a parent was replaced between checking and opening.
		auto final_path = utils::download::check_open_path(handle, path);
		if (resolved)
		{
			*resolved = std::move(final_path);
		}

		stamp = {
			(static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
			(static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow,
			times.ChangeTime.QuadPart, times.LastWriteTime.QuadPart, info.dwVolumeSerialNumber
		};
		return file;
	}

	std::array<std::string_view, 6> map_zone_names(const std::string_view zone)
	{
		auto localized = zone;
		const auto separator = zone.find('_');
		const auto language = zone.substr(0, separator);
		if (separator != std::string_view::npos && std::ranges::any_of(languages, [&](const auto& entry)
		{
			return language == entry.first || language == entry.second;
		}))
		{
			localized.remove_prefix(separator + 1);
		}

		const auto base = localized.starts_with("cache_") ? localized.substr(6) : localized;
		const auto without_suffix = [](const std::string_view name)
		{
			return name.ends_with("_load") || name.ends_with("_path") ? name.substr(0, name.size() - 5) : name;
		};

		// A map name can contain a native prefix or suffix. Try the literal name first.
		return {zone, without_suffix(zone), localized, without_suffix(localized), base, without_suffix(base)};
	}

	bool is_map_zone(const std::string_view zone, const std::string_view map)
	{
		const auto names = map_zone_names(zone);
		return std::ranges::find(names, map) != names.end();
	}

	bool is_stock_map_zone(const std::string_view zone)
	{
		// Map IDs from the shipped mp/basemaps.arena and mp/zmbasemaps.arena, plus their hub zones.
		// The loader needs these before the UI reads arenas, which a mod may also replace.
		static constexpr std::string_view stock_zones[] =
		{
			"mp_aachen_v2", "mp_airship", "mp_allieshub_combat_01", "mp_battleship_2", "mp_canon_farm",
			"mp_carentan_s2", "mp_carentan_s2_winter", "mp_d_day", "mp_dunkirk", "mp_egypt_02",
			"mp_egypt_02_dogfight", "mp_flak_tower", "mp_forest_01", "mp_france_village", "mp_fuhrerbunker",
			"mp_gibraltar_02", "mp_house", "mp_hub_allies", "mp_hub_allies_slim", "mp_hub_main_1_tr",
			"mp_hub_main_2_tr", "mp_hub_range_1_tr", "mp_hub_range_2_tr", "mp_hub_spawn_1_tr",
			"mp_hub_spawn_2_tr", "mp_hub_spawn_3_tr", "mp_hub_spawn_4_tr", "mp_hub_spawn_5_tr",
			"mp_hub_vlobby_exclude", "mp_hub_zombies_01", "mp_london", "mp_market_garden",
			"mp_monte_cassino_v2", "mp_mountain_dogfight", "mp_paris_s2", "mp_prague", "mp_raid_aachen",
			"mp_raid_bulge", "mp_raid_cobra", "mp_raid_d_day", "mp_raid_dlc2", "mp_raid_dlc3", "mp_raid_dlc4",
			"mp_sandbox_01", "mp_scorestreak_training", "mp_shipment_s2", "mp_stalingrad",
			"mp_tank_graveyard_2", "mp_v2_rocket_02", "mp_vlobby_room", "mp_wolfslair", "mp_wolfslair_free",
			"mp_zombie_berlin", "mp_zombie_descent", "mp_zombie_dig_02", "mp_zombie_dig_02_srv",
			"mp_zombie_dnk", "mp_zombie_dnk_srv", "mp_zombie_house", "mp_zombie_island", "mp_zombie_nest_01",
			"mp_zombie_training", "mp_zombie_windmill", "mp_zombie_windmill_srv"
		};
		static_assert(std::ranges::is_sorted(stock_zones));

		return std::ranges::binary_search(stock_zones, map_zone_names(zone).back());
	}

	bool is_map_metadata_source(const std::filesystem::path& directory, const std::string& map)
	{
		// Match arena discovery for usermaps. Mods can still provide loose
		// metadata in a shared zone folder without supplying the map itself.
		return is_shared_zone(directory) || utils::io::file_exists((directory / (map + ".ff")).wstring());
	}

	std::filesystem::path find_map_preview(const std::string& map, const std::vector<std::filesystem::path>& directories)
	{
		if (!valid_name(map) || is_stock_map_zone(map))
		{
			return {};
		}

		// The package containing the first matching fastfile owns the artwork.
		for (const auto& directory : directories)
		{
			std::error_code error;
			if (std::filesystem::is_regular_file(directory / (map + ".ff"), error))
			{
				const auto path = directory / (map + "_preview.dds");
				return std::filesystem::is_regular_file(path, error) ? path : std::filesystem::path{};
			}
		}

		return {};
	}

	utils::dds::image read_map_preview(std::FILE* file, const std::uint64_t size, std::string* hash)
	{
		if (size > max_preview_size)
		{
			throw std::runtime_error("preview exceeds 1 MiB");
		}

		std::string bytes(static_cast<std::size_t>(size), '\0');
		if (std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size())
		{
			throw std::runtime_error("incomplete DDS read");
		}

		if (hash)
		{
			*hash = utils::string::to_lower(utils::cryptography::sha256::compute(bytes, true));
		}

		// Match the stock UI's sRGB sampling, including DXT1 and older BC1_UNORM exports.
		utils::dds::image image(std::move(bytes));
		if (!image.reinterpret_format(DXGI_FORMAT_BC1_UNORM_SRGB) || !image.find_mip(1024, 1024, 1))
		{
			throw std::runtime_error("expected a 1024x1024 BC1 (DXT1) DDS");
		}

		return image;
	}

	file parse_map_preview(const std::string& map, const std::string_view offer)
	{
		// The host supplies only a SHA-256 and a byte count. Derive the path from the validated map ID.
		const auto separator = offer.find(':');
		const auto hash = offer.substr(0, separator);
		if (separator == std::string_view::npos || !valid_hash(hash) || !valid_name(map) || is_stock_map_zone(map))
		{
			return {};
		}

		const auto length = offer.substr(separator + 1);
		if (length.empty() || length.front() == '0')
		{
			return {};
		}

		std::uint64_t size{};
		const auto end = length.data() + length.size();
		const auto parsed = std::from_chars(length.data(), end, size);
		if (parsed.ec != std::errc{} || parsed.ptr != end || size > max_preview_size)
		{
			return {};
		}

		return {"usermaps/" + map + "/" + map + "_preview.dds", std::string{hash}, size};
	}

	file prepare_map_preview(const package_source& source, const file_index& previous, file_index& files, mirror_paths* paths)
	{
		const auto path = find_map_preview(source.name, source.directories);
		if (path.empty())
		{
			return {};
		}

		try
		{
			file_version version;
			std::filesystem::path original;
			const auto stream = open_original(path, version.stamp, &original);
			const auto old = previous.find(original);
			if (old != previous.end() && old->second.stamp == version.stamp)
			{
				version.hash = old->second.hash;
			}
			else
			{
				read_map_preview(stream.get(), version.stamp.size, &version.hash);
			}

			const auto base = "usermaps/" + source.name + "/" + source.name;
			const auto name = base + "_preview.dds";
			if (paths)
			{
				const auto main = mirror_file_path(*paths, "map", source.name, base + ".ff");
				const auto location = main.substr(0, main.rfind('/') + 1) + utils::io::path_to_utf8(original.filename());
				if (location != name)
				{
					if (paths->size() >= max_files)
					{
						return {};
					}

					paths->emplace(name, location);
				}
			}

			files.emplace(original, version);
			return {name, version.hash, version.stamp.size};
		}
		catch (const std::runtime_error&)
		{
			// A missing, linked or invalid DDS never affects the required manifest.
			return {};
		}
	}

	std::filesystem::path find_map_cinematic(const std::string& map, const std::vector<std::filesystem::path>& directories)
	{
		if (!valid_name(map) || is_stock_map_zone(map))
		{
			return {};
		}

		// A video belongs only to the package supplying the main fastfile.
		// Never pick up an orphan, a lower-priority copy or a shared zone movie.
		for (const auto& directory : directories)
		{
			std::error_code error;
			if (!std::filesystem::is_regular_file(directory / (map + ".ff"), error))
			{
				continue;
			}

			const auto path = directory / (map + "_load.bik");
			if (is_shared_zone(path.parent_path()) || !std::filesystem::is_regular_file(path, error))
			{
				return {};
			}

			try
			{
				file_stamp stamp;
				const auto stream = open_original(path, stamp);
				if (valid_cinematic(stream.get(), stamp.size))
				{
					return path;
				}
			}
			catch (const std::runtime_error&)
			{
				// Inaccessible or linked optional content must not prevent a map load.
			}

			return {};
		}

		return {};
	}

	std::filesystem::path map_file_path(const std::filesystem::path& directory, const std::string& filename)
	{
		if (is_shared_zone(directory) && !filename.ends_with(".arena"))
		{
			const auto prefix = std::string_view{filename}.substr(0, filename.find('_'));
			for (const auto& [folder, language] : languages)
			{
				if (prefix == language)
				{
					return directory / folder / filename;
				}
			}
		}

		return directory / filename;
	}

	manifest make_manifest(const package_source& source, const std::string& title,
		const std::vector<std::string>& modes, const file_index& previous, file_index& files,
		const utils::download::progress_callback& current, mirror_paths* paths)
	{
		if (!valid_package(source.kind, source.name) || modes.empty() || source.directories.empty())
		{
			throw std::runtime_error("Unsupported mod or usermap name or game mode.");
		}

		std::map<std::string, file_version> entries;
		std::uint64_t total{};

		const auto add = [&](const std::filesystem::path& path, const std::string& name) -> const std::filesystem::path&
		{
			if (!current(0))
			{
				throw std::runtime_error("Content preparation cancelled.");
			}

			std::filesystem::path original;
			file_stamp stamp;
			const auto stream = open_original(path, stamp, &original);
			if (stamp.size > max_file_size(name))
			{
				throw std::runtime_error("Content file exceeds the size limit: " + name);
			}

			if (entries.size() >= max_files || stamp.size > max_package_size - total)
			{
				throw std::runtime_error("Content exceeds the package size or file count limit.");
			}

			total += stamp.size;
			auto [entry, inserted] = files.try_emplace(original);
			auto& version = entry->second;
			if (inserted)
			{
				version.stamp = stamp;
				const auto old = previous.find(original);
				version.hash = old != previous.end() && old->second.stamp == stamp
					? old->second.hash : utils::download::file_hash(stream.get(), current);
				if (version.hash.empty())
				{
					throw std::runtime_error("Could not hash the original content file.");
				}
			}
			else if (version.stamp != stamp)
			{
				throw std::runtime_error("Content changed while preparing the manifest: " + name);
			}

			if (!entries.emplace(name, version).second)
			{
				throw std::runtime_error("Duplicate downloadable filename: " + name);
			}

			return entry->first;
		};

		if (source.kind == "map")
		{
			const auto prefix = "usermaps/" + source.name + "/";
			const auto base_file = source.name + ".ff";
			const auto cinematic = find_map_cinematic(source.name, source.directories);
			std::string mirror_directory;
			mirror_paths filenames;

			for (const auto& root : source.directories)
			{
				const auto directory = utils::io::extended_path(root);
				if (!std::filesystem::is_directory(directory))
				{
					continue;
				}

				const auto add_map_file = [&](const std::string& filename)
				{
					const auto name = prefix + filename;
					if (entries.contains(name) || !allowed_file("map", source.name, name))
					{
						return;
					}

					if (filename.ends_with(".arena") && !is_map_metadata_source(directory, source.name))
					{
						return;
					}

					if (filename.ends_with(".bik") && root / filename != cinematic)
					{
						return;
					}

					const auto path = map_file_path(directory, filename);
					if (std::filesystem::is_regular_file(path))
					{
						// open_original checks for links along each selected file's path.
						const auto& original = add(path, name);
						if (paths)
						{
							if (!is_shared_zone(directory) && (mirror_directory.empty() || filename == base_file))
							{
								const auto folder = original.parent_path();
								mirror_directory = utils::io::path_to_utf8(folder.parent_path().filename() / folder.filename()) + "/";
							}

							filenames.emplace(name, utils::io::path_to_utf8(original.filename()));
						}
					}
				};

				for (const auto& entry : std::filesystem::directory_iterator(directory))
				{
					if (!current(0))
					{
						throw std::runtime_error("Content preparation cancelled.");
					}

					add_map_file(utils::string::to_lower(utils::io::path_to_utf8(entry.path().filename())));
				}

				if (is_shared_zone(directory))
				{
					for (const auto& [folder, language] : languages)
					{
						if (std::filesystem::is_directory(directory / folder))
						{
							for (const auto* cache_prefix : {"", "cache_"})
							{
								const auto stem = std::string{language} + "_" + cache_prefix + source.name;
								for (const auto* suffix : {".ff", "_load.ff", "_path.ff", ".pak", "_load.pak", "_path.pak"})
								{
									add_map_file(stem + suffix);
								}
							}
						}
					}
				}
			}

			// All files for a usermap share its public folder, including loose and localized zones.
			const auto& folder = mirror_directory.empty() ? prefix : mirror_directory;
			for (const auto& [name, filename] : filenames)
			{
				auto location = folder + filename;
				if (location != name)
				{
					paths->emplace(name, std::move(location));
				}
			}
		}
		else
		{
			const auto root = utils::download::check_path(source.directories.front());
			for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
			{
				if (!current(0))
				{
					throw std::runtime_error("Content preparation cancelled.");
				}

				utils::download::check_path(entry.path());
				if (!entry.is_regular_file())
				{
					continue;
				}

				const auto name = utils::string::to_lower(utils::io::path_to_utf8(entry.path().lexically_relative(root)));
				if (allowed_file("mod", source.name, name))
				{
					const auto& original = add(entry.path(), name);
					if (paths)
					{
						const auto key = "mods/" + source.name + "/" + name;
						auto location = mod_mirror_path(source.name, root, original);
						if (location != key)
						{
							paths->emplace(key, std::move(location));
						}
					}
				}
				else if (is_mod_asset(name))
				{
					throw std::runtime_error("Unsupported downloadable mod filename: " + name);
				}
			}

			if (source.mounted_metadata_hash)
			{
				const auto meta = entries.find("meta.json");
				const auto& expected = *source.mounted_metadata_hash;
				if (meta == entries.end() ? !expected.empty() : meta->second.hash != expected)
				{
					throw std::runtime_error("Mod metadata changed. Reload the mod before hosting downloads.");
				}
			}
		}

		rapidjson::StringBuffer buffer;
		rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);

		writer.StartObject();
		writer.Key("version");
		writer.Int(1);
		writer.Key("kind");
		writer.String(source.kind);
		writer.Key("name");
		writer.String(source.name);
		writer.Key("title");
		writer.String(display_title(title, source.name));

		writer.Key("modes");
		writer.StartArray();
		for (const auto& mode : modes)
		{
			writer.String(mode);
		}

		writer.EndArray();

		writer.Key("files");
		writer.StartArray();
		std::unordered_set<std::string> hashes;
		std::uint64_t download_size{};
		for (const auto& [name, version] : entries)
		{
			if (hashes.insert(version.hash).second)
			{
				download_size += version.stamp.size;
			}

			writer.StartObject();
			writer.Key("path");
			writer.String(name);
			writer.Key("size");
			writer.Uint64(version.stamp.size);
			writer.Key("sha256");
			writer.String(version.hash);
			writer.EndObject();
		}

		writer.EndArray();
		writer.EndObject();

		std::string json{ buffer.GetString(), buffer.GetSize() };
		parse_manifest(json, source.kind, source.name, modes.front());
		const auto hash = utils::string::to_lower(utils::cryptography::sha256::compute(json, true));
		return { std::move(json), hash, download_size, std::move(hashes) };
	}
}
