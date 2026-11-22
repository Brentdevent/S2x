#include <std_include.hpp>
#include "content.hpp"
#include "content_manifest.hpp"

#include <utils/cryptography.hpp>
#include <utils/string.hpp>

#include <set>
#include <io.h>
#include <share.h>

namespace content
{
	namespace
	{
		constexpr std::size_t max_files = 4096;

		bool is_name_character(const char c)
		{
			return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
		}

		bool valid_path(std::string_view path)
		{
			if (path.empty() || path.size() > 180 || path.front() == '/' || path.back() == '/')
			{
				return false;
			}

			while (!path.empty())
			{
				const auto separator = path.find('/');
				const auto part = path.substr(0, separator);
				if (part.empty() || part == "." || part == ".." || part.back() == '.'
					|| !std::ranges::all_of(part, [](const char c)
					{
						return is_name_character(c) || c == '.';
					}))
				{
					return false;
				}

				const auto stem = part.substr(0, part.find('.'));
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

		bool is_mod_asset(const std::string_view path)
		{
			return path == "meta.json"
				|| (path.starts_with("scripts/") && (path.ends_with(".gsc") || path.ends_with(".gsh")))
				|| (path.starts_with("ui_scripts/") && path.ends_with(".lua"))
				|| (path.starts_with("zone/") && (path.ends_with(".ff") || path.ends_with(".pak")
					|| path.ends_with(".arena")));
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
			auto stem = file.substr(0, dot);
			if (extension != ".ff" && extension != ".pak" && extension != ".arena")
			{
				return false;
			}

			if (stem.ends_with("_load"))
			{
				stem.remove_suffix(5);
			}

			// Localized zones use <language>_<map> next to the map's own zone.
			if (stem == name)
			{
				return true;
			}

			const auto suffix = "_" + std::string{ name };
			return stem.ends_with(suffix) && valid_name(stem.substr(0, stem.size() - suffix.size()));
		}

		[[noreturn]] void invalid_manifest()
		{
			throw std::runtime_error("Invalid content manifest.");
		}

		std::string string_member(const rapidjson::Value& object, const char* key)
		{
			const auto member = object.FindMember(key);
			if (member == object.MemberEnd() || !member->value.IsString())
			{
				invalid_manifest();
			}

			return std::string{ member->value.GetString(), member->value.GetStringLength() };
		}
	}

	bool valid_name(const std::string_view name)
	{
		return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, is_name_character);
	}

	bool valid_hash(const std::string_view hash)
	{
		return hash.size() == 64 && std::ranges::all_of(hash, [](const char c)
		{
			return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
		});
	}

	package parse_manifest(const std::string& data)
	{
		if (data.size() > max_manifest_size)
		{
			invalid_manifest();
		}

		rapidjson::Document document;
		document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(data.data(), data.size());
		if (document.HasParseError() || !document.IsObject())
		{
			invalid_manifest();
		}

		const auto kind = string_member(document, "kind");
		const auto name = string_member(document, "name");
		if (!valid_name(name) || (kind != "mod" && kind != "map")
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

		if (result.title.empty() || result.title.size() > 128
			|| std::ranges::any_of(result.title, [](const unsigned char c) { return c < 32 || c == 127; }))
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
			if (!allowed_file(kind, name, entry.path) || !valid_hash(entry.hash)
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

	void check_cached_directory(const std::filesystem::path& root, const std::vector<file>& files)
	{
		utils::download::check_path(root);
		if (!std::filesystem::exists(root))
		{
			return;
		}

		std::unordered_set<std::filesystem::path> expected;
		expected.reserve(files.size());

		for (const auto& file : files)
		{
			expected.emplace(root / file.path);
		}

		for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
		{
			const auto& path = entry.path();
			utils::download::check_path(path);
			if (!entry.is_regular_file())
			{
				continue;
			}

			if (path.extension() == ".part")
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

	std::shared_ptr<std::FILE> open_original(const std::filesystem::path& path, file_stamp& stamp)
	{
		utils::download::check_path(path);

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
		std::wstring final_path(GetFinalPathNameByHandleW(handle, nullptr, 0, 0), L'\0');
		const auto length = GetFinalPathNameByHandleW(handle, final_path.data(), static_cast<DWORD>(final_path.size()), 0);
		if (!length || length >= final_path.size())
		{
			throw std::runtime_error("Could not resolve the original content path.");
		}

		final_path.resize(length);
		if (final_path.starts_with(LR"(\\?\UNC\)"))
		{
			final_path.replace(0, 8, LR"(\\)");
		}
		else if (final_path.starts_with(LR"(\\?\)"))
		{
			final_path.erase(0, 4);
		}

		if (_wcsicmp(final_path.c_str(), std::filesystem::absolute(path).lexically_normal().c_str()) != 0)
		{
			throw std::runtime_error("The original content path contains a link or junction.");
		}

		stamp = {
			(static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
			(static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow,
			times.ChangeTime.QuadPart, times.LastWriteTime.QuadPart, info.dwVolumeSerialNumber
		};
		return file;
	}

	manifest make_manifest(const package_source& source, const std::string& title,
		const std::vector<std::string>& modes, const file_index& previous, file_index& files,
		const utils::download::progress_callback& current)
	{
		if (!valid_name(source.name) || (source.kind != "mod" && source.kind != "map") || modes.empty())
		{
			throw std::runtime_error("Unsupported mod or usermap name or game mode.");
		}

		utils::download::check_path(source.root);
		std::map<std::string, file_version> entries;
		std::uint64_t total{};

		const auto add = [&](const std::filesystem::path& path, const std::string& name)
		{
			if (!current(0))
			{
				throw std::runtime_error("Content preparation cancelled.");
			}

			file_version version{};
			const auto stream = open_original(path, version.stamp);
			if (entries.size() >= max_files || version.stamp.size > max_package_size - total)
			{
				throw std::runtime_error("Content exceeds the package size or file count limit.");
			}

			total += version.stamp.size;
			const auto old = previous.find(path);
			version.hash = old != previous.end() && old->second.stamp == version.stamp
				? old->second.hash : utils::download::file_hash(stream.get(), current);
			if (version.hash.empty())
			{
				throw std::runtime_error("Could not hash the original content file.");
			}

			entries.emplace(name, version);
			files.emplace(path, std::move(version));
		};

		if (source.kind == "map")
		{
			for (const auto& entry : std::filesystem::directory_iterator(source.root))
			{
				const auto name = "usermaps/" + source.name + "/" + entry.path().filename().string();
				if (allowed_file("map", source.name, name) && entry.is_regular_file())
				{
					add(entry.path(), name);
				}
			}
		}
		else
		{
			const auto meta = source.root / "meta.json";
			if (std::filesystem::is_regular_file(meta))
			{
				add(meta, "meta.json");
			}

			for (const auto* folder : { "scripts", "ui_scripts", "zone" })
			{
				const auto root = source.root / folder;
				utils::download::check_path(root);
				if (!std::filesystem::is_directory(root))
				{
					continue;
				}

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

					const auto name = entry.path().lexically_relative(source.root).generic_string();
					if (allowed_file("mod", source.name, name))
					{
						add(entry.path(), name);
					}
					else if (is_mod_asset(utils::string::to_lower(name)))
					{
						throw std::runtime_error("Unsupported downloadable mod filename: " + name);
					}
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
		writer.String(title);

		writer.Key("modes");
		writer.StartArray();
		for (const auto& mode : modes)
		{
			writer.String(mode);
		}

		writer.EndArray();

		writer.Key("files");
		writer.StartArray();
		for (const auto& [name, version] : entries)
		{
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
		return { std::move(json), hash, total };
	}
}
