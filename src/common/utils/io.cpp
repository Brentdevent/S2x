#include "io.hpp"
#include "nt.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <system_error>

namespace utils::io
{
	// Extended Windows paths require an absolute path and native separators, including for UNC shares.
	std::filesystem::path extended_path(const std::filesystem::path& path)
	{
		const auto absolute = (path.is_absolute() ? path : std::filesystem::absolute(path)).lexically_normal();
		const auto& name = absolute.native();
		if (name.starts_with(LR"(\\?\)"))
		{
			return absolute;
		}

		if (name.starts_with(LR"(\\)"))
		{
			return LR"(\\?\UNC\)" + name.substr(2);
		}

		return LR"(\\?\)" + name;
	}

	std::string path_to_utf8(const std::filesystem::path& path)
	{
		const auto text = path.generic_u8string();
		return {text.begin(), text.end()};
	}

	std::filesystem::path path_from_utf8(const std::string& path)
	{
		return std::filesystem::path(std::u8string(path.begin(), path.end())).lexically_normal();
	}

	bool remove_file(const std::filesystem::path& file)
	{
		if (DeleteFileW(file.wstring().data()) != FALSE)
		{
			return true;
		}

		return GetLastError() == ERROR_FILE_NOT_FOUND;
	}

	bool move_file(const std::filesystem::path& src, const std::filesystem::path& target)
	{
		return MoveFileW(src.wstring().data(), target.wstring().data()) == TRUE;
	}

	bool file_exists(const std::string& file)
	{
		return std::ifstream(file).good();
	}

	bool write_file(const std::string& file, const std::string& data, const bool append)
	{
		const auto pos = file.find_last_of("/\\");
		if (pos != std::string::npos)
		{
			create_directory(file.substr(0, pos));
		}

		std::ofstream stream(
			file, std::ios::binary | std::ofstream::out | (append ? std::ofstream::app : 0));

		if (stream.is_open())
		{
			stream.write(data.data(), static_cast<std::streamsize>(data.size()));
			stream.close();
			return true;
		}

		return false;
	}

	std::string read_file(const std::filesystem::path& file)
	{
		std::string data;
		read_file(file, &data);
		return data;
	}

	bool read_file(const std::filesystem::path& file, std::string* data, const std::size_t max_size)
	{
		if (!data)
		{
			return false;
		}

		data->clear();
		std::ifstream stream(file, std::ios::binary | std::ios::ate);
		const std::streamsize size = stream.tellg();
		if (size < 0 || static_cast<std::uintmax_t>(size) > std::min(max_size, data->max_size()) || !stream.seekg(0))
		{
			return false;
		}

		data->resize(static_cast<std::size_t>(size));
		if (!stream.read(data->data(), size) || stream.peek() != std::ifstream::traits_type::eof() || stream.bad())
		{
			data->clear();
			return false;
		}

		return true;
	}

	std::size_t file_size(const std::string& file)
	{
		if (file_exists(file))
		{
			std::ifstream stream(file, std::ios::binary);

			if (stream.good())
			{
				stream.seekg(0, std::ios::end);
				return static_cast<std::size_t>(stream.tellg());
			}
		}

		return 0;
	}

	bool create_directory(const std::filesystem::path& directory)
	{
		return std::filesystem::create_directories(directory);
	}

	bool directory_exists(const std::filesystem::path& directory)
	{
		return std::filesystem::is_directory(directory);
	}

	bool directory_is_empty(const std::filesystem::path& directory)
	{
		return std::filesystem::is_empty(directory);
	}

	void copy_folder(const std::filesystem::path& src, const std::filesystem::path& target)
	{
		std::filesystem::copy(src, target,
		                      std::filesystem::copy_options::overwrite_existing |
		                      std::filesystem::copy_options::recursive);
	}


	bool file_exists(const std::wstring& file)
	{
		return std::ifstream(file).good();
	}

	bool write_file(const std::wstring& file, const std::string& data, const bool append)
	{
		const auto pos = file.find_last_of(L"/\\");
		if (pos != std::string::npos)
		{
			create_directory(file.substr(0, pos));
		}

		std::ofstream stream(
			file, std::ios::binary | std::ofstream::out | (append ? std::ofstream::app : 0));

		if (stream.is_open())
		{
			stream.write(data.data(), static_cast<std::streamsize>(data.size()));
			stream.close();
			return true;
		}

		return false;
	}

	std::size_t file_size(const std::wstring& file)
	{
		if (file_exists(file))
		{
			std::ifstream stream(file, std::ios::binary);

			if (stream.good())
			{
				stream.seekg(0, std::ios::end);
				return static_cast<std::size_t>(stream.tellg());
			}
		}

		return 0;
	}

	std::vector<std::filesystem::path> list_files(const std::filesystem::path& directory, const bool recursive)
	{
		std::error_code code{};
		std::vector<std::filesystem::path> files;

		if (recursive)
		{
			for (auto& file : std::filesystem::recursive_directory_iterator(directory, code))
			{
				files.push_back(file.path());
			}
		}
		else
		{
			for (auto& file : std::filesystem::directory_iterator(directory, code))
			{
				files.push_back(file.path());
			}
		}

		return files;
	}
}
