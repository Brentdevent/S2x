#include "download.hpp"
#include "finally.hpp"

#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include <curl/curl.h>
#include <tomcrypt.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <stdexcept>

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

namespace utils::download
{
	namespace
	{
		std::string finish_hash(hash_state& state)
		{
			std::array<unsigned char, 32> digest{};
			if (sha256_done(&state, digest.data()) != CRYPT_OK)
			{
				throw std::runtime_error("Could not verify downloaded content.");
			}

			constexpr char hex[] = "0123456789abcdef";
			std::string result;
			result.reserve(digest.size() * 2);

			for (const auto byte : digest)
			{
				result += hex[byte >> 4];
				result += hex[byte & 15];
			}

			return result;
		}

		struct transfer
		{
			const progress_callback& progress;
			std::uint64_t limit;
			std::uint32_t allowed_private_ip;
			std::ofstream stream;
			hash_state hash{};
			std::uint64_t received{};
		};

		size_t write_callback(char* data, const size_t size, const size_t count, void* user)
		{
			auto& state = *static_cast<transfer*>(user);
			if (size && count > std::numeric_limits<size_t>::max() / size)
			{
				return 0;
			}

			const auto bytes = size * count;
			if (bytes > state.limit - state.received)
			{
				return 0;
			}

			state.stream.write(data, static_cast<std::streamsize>(bytes));
			if (!state.stream || sha256_process(&state.hash, reinterpret_cast<unsigned char*>(data),
				static_cast<unsigned long>(bytes)) != CRYPT_OK)
			{
				return 0;
			}

			state.received += bytes;
			return bytes;
		}

		int progress_callback_stub(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
		{
			const auto& state = *static_cast<transfer*>(user);
			try
			{
				return state.progress && !state.progress(state.received) ? 1 : 0;
			}
			catch (...)
			{
				return 1;
			}
		}

		curl_socket_t open_socket(void* user, curlsocktype, curl_sockaddr* address)
		{
			const auto& state = *static_cast<transfer*>(user);
			if (address->family == AF_INET)
			{
				const auto ip = reinterpret_cast<sockaddr_in*>(&address->addr)->sin_addr.s_addr;
				const auto value = ntohl(ip);
				const auto a = value >> 24;
				const auto b = (value >> 16) & 255;
				const auto private_ip = a == 0 || a == 10 || a == 127 || a >= 224
					|| (a == 169 && b == 254) || (a == 172 && b >= 16 && b <= 31)
					|| (a == 192 && b == 168) || (a == 100 && b >= 64 && b <= 127)
					|| (a == 198 && (b == 18 || b == 19));
				if (private_ip && (!state.allowed_private_ip || ip != state.allowed_private_ip))
				{
					return CURL_SOCKET_BAD;
				}
			}
			else if (address->family == AF_INET6)
			{
				const auto& ip = reinterpret_cast<sockaddr_in6*>(&address->addr)->sin6_addr;
				if ((ip.u.Byte[0] & 0xE0) != 0x20)
				{
					return CURL_SOCKET_BAD;
				}
			}
			else
			{
				return CURL_SOCKET_BAD;
			}

			return socket(address->family, address->socktype, address->protocol);
		}

		bool valid_url(const std::string& url)
		{
			if (url.empty() || url.size() > 1024 || url.find_first_of("\\?#") != std::string::npos
				|| std::ranges::any_of(url, [](const unsigned char c) { return c <= ' ' || c == 0x7F; }))
			{
				return false;
			}

			auto* parsed = curl_url();
			if (!parsed)
			{
				return false;
			}

			const auto cleanup = finally([&] { curl_url_cleanup(parsed); });
			if (curl_url_set(parsed, CURLUPART_URL, url.data(), CURLU_DISALLOW_USER) != CURLUE_OK)
			{
				return false;
			}

			const auto part = [&](const CURLUPart key)
			{
				char* text{};
				curl_url_get(parsed, key, &text, 0);
				const std::string result = text ? text : "";
				curl_free(text);
				return result;
			};

			const auto scheme = part(CURLUPART_SCHEME);
			return (scheme == "http" || scheme == "https") && !part(CURLUPART_HOST).empty();
		}
	}

	std::string resolve_base_url(std::string url, const std::string& game_address)
	{
		if (url.empty() && !game_address.empty())
		{
			url = "http://" + game_address + "/s2x/content";
		}

		if (url.size() > 512 || !valid_url(url))
		{
			return {};
		}

		while (url.ends_with('/'))
		{
			url.pop_back();
		}

		return url;
	}

	void check_path(const std::filesystem::path& path)
	{
		auto current = std::filesystem::absolute(path).lexically_normal();
		while (!current.empty())
		{
			const auto attributes = GetFileAttributesW(current.c_str());
			if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
			{
				throw std::runtime_error("The content path contains a link or junction.");
			}

			const auto parent = current.parent_path();
			if (parent == current)
			{
				break;
			}

			current = parent;
		}
	}

	std::string file_hash(std::FILE* file, const progress_callback& progress)
	{
		hash_state state{};
		sha256_init(&state);
		std::array<char, 64 * 1024> buffer{};
		std::uint64_t read{};
		while (!std::feof(file))
		{
			if (progress && !progress(read))
			{
				throw std::runtime_error("Download cancelled.");
			}

			const auto count = std::fread(buffer.data(), 1, buffer.size(), file);
			if (std::ferror(file))
			{
				return {};
			}

			sha256_process(&state, reinterpret_cast<unsigned char*>(buffer.data()), static_cast<unsigned long>(count));
			read += count;
		}

		return finish_hash(state);
	}

	std::string file_hash(const std::filesystem::path& path, const progress_callback& progress)
	{
		check_path(path);
		std::FILE* file{};
		if (_wfopen_s(&file, path.c_str(), L"rb") != 0)
		{
			return {};
		}

		const auto close = finally([&] { std::fclose(file); });
		return file_hash(file, progress);
	}

	bool matches(const std::filesystem::path& path, const std::uint64_t size, const std::string& hash,
		const progress_callback& progress)
	{
		check_path(path);
		std::error_code error;
		return std::filesystem::is_regular_file(path, error) && !error
			&& std::filesystem::file_size(path, error) == size && !error && file_hash(path, progress) == hash;
	}

	void fetch(const std::string& url, const std::filesystem::path& path, const std::uint64_t size,
		const std::string& hash, const bool exact_size, const std::uint32_t allowed_private_ip,
		const progress_callback& progress)
	{
		if (!valid_url(url))
		{
			throw std::runtime_error("The host has an invalid download address.");
		}

		check_path(path);
		std::filesystem::create_directories(path.parent_path());

		auto temporary = path;
		temporary += ".part";
		check_path(temporary);
		const auto cleanup = finally([&]
		{
			std::error_code error;
			std::filesystem::remove(temporary, error);
		});

		transfer state{ progress, size, allowed_private_ip };
		state.stream.open(temporary, std::ios::binary | std::ios::trunc);
		if (!state.stream)
		{
			throw std::runtime_error("Could not write downloaded content. Check free space and folder permissions.");
		}

		sha256_init(&state.hash);
		auto* curl = curl_easy_init();
		if (!curl)
		{
			throw std::runtime_error("Could not start the download.");
		}

		const auto close_curl = finally([&] { curl_easy_cleanup(curl); });

		curl_easy_setopt(curl, CURLOPT_URL, url.data());
		curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
		curl_easy_setopt(curl, CURLOPT_PROXY, "");
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
		curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
		curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
		curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "s2x-content/1");

		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &state);
		curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback_stub);
		curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &state);
		curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(curl, CURLOPT_OPENSOCKETFUNCTION, open_socket);
		curl_easy_setopt(curl, CURLOPT_OPENSOCKETDATA, &state);

		const auto result = curl_easy_perform(curl);
		long status{};
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);

		state.stream.flush();
		const auto written = state.stream.good();
		state.stream.close();

		if (progress && !progress(state.received))
		{
			throw std::runtime_error("Download cancelled.");
		}

		if (result != CURLE_OK || status != 200)
		{
			if (result == CURLE_COULDNT_RESOLVE_HOST || result == CURLE_COULDNT_CONNECT || result == CURLE_OPERATION_TIMEDOUT)
			{
				throw std::runtime_error("Could not reach the content server. Check the download address and try joining again.");
			}

			if (status == 404)
			{
				throw std::runtime_error("Required content is missing from the download server. Ask the host to check its files.");
			}

			if (status == 409)
			{
				throw std::runtime_error("The host's content changed during the download. Please join again.");
			}

			throw std::runtime_error("Download failed (HTTP " + std::to_string(status) + "): " + curl_easy_strerror(result));
		}

		if (!written || (exact_size && state.received != size) || finish_hash(state.hash) != hash)
		{
			throw std::runtime_error("Downloaded content failed verification. Please join again for the current version.");
		}

		check_path(path);
		if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			throw std::runtime_error("Could not install downloaded content.");
		}
	}
}
