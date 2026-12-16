#include "download.hpp"
#include "finally.hpp"
#include "io.hpp"

#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include <curl/curl.h>
#include <tomcrypt.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <exception>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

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
		using namespace std::chrono_literals;

		constexpr int max_retries = 2;
		constexpr auto cancel_interval = 50ms;
		constexpr auto verification_error = "Content failed verification. Please join again for the current version.";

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

		bool rename_file(const HANDLE handle, const std::filesystem::path& destination, const bool read_only)
		{
			const auto bytes = destination.native().size() * sizeof(wchar_t);
			std::vector<unsigned char> buffer(sizeof(FILE_RENAME_INFO) + bytes);
			auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
			// FILE_RENAME_IGNORE_READONLY_ATTRIBUTE is documented in the WDK, but omitted from WinBase.h.
			constexpr DWORD ignore_read_only = 0x40;
			info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | (read_only ? ignore_read_only : 0);
			info->FileNameLength = static_cast<DWORD>(bytes);
			std::memcpy(info->FileName, destination.c_str(), bytes);
			return SetFileInformationByHandle(handle, read_only ? FileRenameInfoEx : FileRenameInfo,
				info, static_cast<DWORD>(buffer.size())) != FALSE;
		}

		struct cache_file
		{
			const std::filesystem::path path;
			std::filesystem::path temporary;
			nt::handle<> handle;
			std::uint64_t offset{};
			bool keep_partial{};

			explicit cache_file(const std::filesystem::path& destination, const std::filesystem::path& partial = {},
				const std::uint64_t max_offset = 0)
				: path(check_path(destination)), temporary(check_path(partial.empty()
					? std::filesystem::path(path.native() + L".part") : partial))
			{
				std::filesystem::create_directories(path.parent_path());
				if (std::filesystem::is_regular_file(temporary))
				{
					if (max_offset && open_partial(max_offset))
					{
						return;
					}

					std::filesystem::remove(temporary);
				}

				handle = open(CREATE_NEW);
				if (!handle)
				{
					throw std::runtime_error("Could not write to the content cache. Check free space and folder permissions.");
				}
			}

			~cache_file()
			{
				if (!temporary.empty() && !keep_partial)
				{
					FILE_DISPOSITION_INFO discard{TRUE};
					SetFileInformationByHandle(handle, FileDispositionInfo, &discard, sizeof(discard));
				}
			}

			nt::handle<> open(const DWORD disposition) const
			{
				const auto file = CreateFileW(temporary.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ,
					nullptr, disposition, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
				return file == INVALID_HANDLE_VALUE ? nullptr : file;
			}

			bool open_partial(const std::uint64_t max_size)
			{
				auto partial = open(OPEN_EXISTING);
				BY_HANDLE_FILE_INFORMATION info{};
				if (!partial || !GetFileInformationByHandle(partial, &info) || info.nNumberOfLinks != 1
					|| (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
				{
					return false;
				}

				const auto size = static_cast<std::uint64_t>(info.nFileSizeHigh) << 32 | info.nFileSizeLow;
				if (!size || size > max_size)
				{
					return false;
				}

				offset = size;
				handle = std::move(partial);
				keep_partial = true;
				return true;
			}

			bool write(const char* data, const size_t bytes) const
			{
				DWORD written{};
				return bytes <= MAXDWORD && WriteFile(handle, data, static_cast<DWORD>(bytes), &written, nullptr)
					&& written == bytes;
			}

			void commit()
			{
				if (!FlushFileBuffers(handle))
				{
					throw std::runtime_error("Could not finish writing to the content cache.");
				}

				check_path(path);

				// Older local copies can inherit the source file's read-only attribute.
				const auto attributes = GetFileAttributesW(path.c_str());
				const auto read_only = attributes != INVALID_FILE_ATTRIBUTES
					&& (attributes & FILE_ATTRIBUTE_READONLY)
					&& !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
				if (read_only && rename_file(handle, path, true))
				{
					temporary.clear();
					return;
				}

				// Older filesystems may require clearing the attribute. Never change another hard link.
				if (read_only && (std::filesystem::hard_link_count(path) != 1
					|| !SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY)))
				{
					throw std::runtime_error("Could not replace a read-only file in the content cache.");
				}

				if (!rename_file(handle, path, false))
				{
					if (read_only)
					{
						SetFileAttributesW(path.c_str(), attributes);
					}

					throw std::runtime_error("Could not install the file in the content cache.");
				}

				temporary.clear();
			}

			nt::handle<> pin_exfat_file()
			{
				wchar_t filesystem[32]{};
				if (GetVolumeInformationByHandleW(handle, nullptr, 0, nullptr, nullptr, nullptr, filesystem, ARRAYSIZE(filesystem))
					&& std::wstring_view(filesystem) == L"exFAT")
				{
					return std::move(handle);
				}

				return {};
			}
		};

		struct transfer
		{
			const progress_callback& progress;
			std::uint64_t limit;
			cache_file file;
			hash_state hash{};
			std::uint64_t received{};

			transfer(const std::filesystem::path& destination, const std::uint64_t size, const progress_callback& callback,
				const std::filesystem::path& partial = {}, const bool resume = false)
				: progress(callback), limit(size), file(destination, partial, resume ? size : 0), received(file.offset)
			{
				sha256_init(&hash);
				if (file.offset)
				{
					// Hash the saved prefix through the same handle used to append the response.
					std::array<char, 64 * 1024> buffer;
					for (auto left = file.offset; left;)
					{
						check_cancelled();
						const auto bytes = static_cast<DWORD>(std::min<std::uint64_t>(left, buffer.size()));
						DWORD read{};
						if (!ReadFile(file.handle, buffer.data(), bytes, &read, nullptr) || read != bytes || !hash_bytes(buffer.data(), bytes))
						{
							file.keep_partial = false;
							throw std::runtime_error("Could not read the partial download.");
						}

						left -= bytes;
					}
				}
			}

			bool hash_bytes(const char* data, const size_t bytes)
			{
				return sha256_process(&hash, reinterpret_cast<const unsigned char*>(data),
					static_cast<unsigned long>(bytes)) == CRYPT_OK;
			}

			bool write(const char* data, const size_t bytes)
			{
				if (bytes > limit - received)
				{
					return false;
				}

				if (!file.write(data, bytes) || !hash_bytes(data, bytes))
				{
					return false;
				}

				received += bytes;
				return true;
			}

			bool cancelled() const
			{
				return progress && !progress(received);
			}

			void check_cancelled() const
			{
				if (cancelled())
				{
					throw std::runtime_error("Download cancelled.");
				}
			}

			bool finish(const std::string& expected_hash, const bool exact_size)
			{
				check_cancelled();
				if ((exact_size && received != limit) || finish_hash(hash) != expected_hash)
				{
					file.keep_partial = false;
					return false;
				}

				file.commit();
				return true;
			}
		};

		size_t write_callback(char* data, const size_t size, const size_t count, void* user)
		{
			auto& state = *static_cast<transfer*>(user);
			if (size && count > std::numeric_limits<size_t>::max() / size)
			{
				return 0;
			}

			const auto bytes = size * count;
			return state.write(data, bytes) ? bytes : 0;
		}

		int progress_callback_stub(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
		{
			const auto& state = *static_cast<transfer*>(user);
			try
			{
				return state.cancelled() ? 1 : 0;
			}
			catch (...)
			{
				return 1;
			}
		}

		void check_multi(const CURLMcode result)
		{
			if (result != CURLM_OK)
			{
				throw std::runtime_error(curl_multi_strerror(result));
			}
		}

		CURLcode perform_transfer(CURL* curl, const transfer& state)
		{
			auto* multi = curl_multi_init();
			if (!multi)
			{
				throw std::runtime_error("Could not start the download.");
			}

			const auto cleanup = finally([&] { curl_multi_cleanup(multi); });
			check_multi(curl_multi_add_handle(multi, curl));
			const auto remove = finally([&] { curl_multi_remove_handle(multi, curl); });

			// Check Cancel even when the peer is connected but sends no data.
			for (;;)
			{
				if (state.cancelled())
				{
					return CURLE_ABORTED_BY_CALLBACK;
				}

				int running{};
				check_multi(curl_multi_perform(multi, &running));
				if (!running)
				{
					int remaining{};
					const auto* message = curl_multi_info_read(multi, &remaining);
					if (message && message->msg == CURLMSG_DONE)
					{
						return message->data.result;
					}

					throw std::runtime_error("Could not get the download result.");
				}

				check_multi(curl_multi_poll(multi, nullptr, 0, static_cast<int>(cancel_interval.count()), nullptr));
			}
		}

		bool can_retry(const CURLcode result, const long status)
		{
			if (status >= 400)
			{
				return result == CURLE_HTTP_RETURNED_ERROR && (status == 408 || status == 429 || status == 500
					|| status == 502 || status == 503 || status == 504);
			}

			switch (result)
			{
			case CURLE_COULDNT_RESOLVE_HOST:
			case CURLE_COULDNT_CONNECT:
			case CURLE_OPERATION_TIMEDOUT:
			case CURLE_GOT_NOTHING:
			case CURLE_SEND_ERROR:
			case CURLE_RECV_ERROR:
			case CURLE_PARTIAL_FILE:
			case CURLE_HTTP2:
			case CURLE_HTTP2_STREAM:
				return true;
			default:
				return false;
			}
		}

		std::string response_error(const CURLcode result, const long status)
		{
			if (result == CURLE_COULDNT_RESOLVE_HOST || result == CURLE_COULDNT_CONNECT || result == CURLE_OPERATION_TIMEDOUT)
			{
				return std::format("Could not reach the content server ({}).", curl_easy_strerror(result));
			}

			if (result == CURLE_OK || result == CURLE_HTTP_RETURNED_ERROR)
			{
				return std::format("The content server returned HTTP {}.", status);
			}

			return std::format("Download failed: {}.", curl_easy_strerror(result));
		}

		struct retry_info
		{
			std::string reason;
			std::chrono::seconds delay{};
		};

		std::optional<retry_info> receive_file(CURL* curl, transfer& state, const bool resumable,
			const int retries)
		{
			const auto offset = state.file.offset;
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &state);
			curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &state);
			curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(offset));

			auto result = perform_transfer(curl, state);
			long status{};
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
			const auto expected_status = offset ? 206L : 200L;
			if (resumable && state.received != offset)
			{
				state.file.keep_partial = status == expected_status && result != CURLE_WRITE_ERROR;
			}

			state.check_cancelled();
			if (offset && (status == 200 || status == 416 || (status == 206 && result == CURLE_RANGE_ERROR)))
			{
				state.file.keep_partial = false;
				return retry_info{"The server did not honor the requested byte range."};
			}

			if (result == CURLE_OK && status == expected_status)
			{
				curl_off_t length{};
				if (!resumable || state.received == state.limit
					|| curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length) != CURLE_OK || length >= 0)
				{
					return std::nullopt;
				}

				// Without Content-Length, curl also reports success when the connection closes early.
				result = CURLE_PARTIAL_FILE;
			}

			if (status == 404)
			{
				throw unavailable("Required content is missing from the download server. Ask the host to check its files.");
			}

			if (status == 409)
			{
				throw unavailable("The host's content changed during the download. Please join again.");
			}

			auto reason = response_error(result, status);
			if (!can_retry(result, status))
			{
				throw std::runtime_error(reason);
			}

			if (retries == max_retries && result != CURLE_HTTP_RETURNED_ERROR)
			{
				throw unavailable(reason, unavailable::cause::connection);
			}

			curl_off_t retry_after{};
			if (status == 429 || status == 503)
			{
				curl_easy_getinfo(curl, CURLINFO_RETRY_AFTER, &retry_after);
			}

			const auto delay = std::max(std::chrono::seconds(retries + 1), std::chrono::seconds(retry_after));
			return retry_info{std::move(reason), delay};
		}

		void wait_for_retry(const transfer& state, const std::chrono::seconds delay)
		{
			const auto until = std::chrono::steady_clock::now() + delay;
			while (std::chrono::steady_clock::now() < until)
			{
				state.check_cancelled();
				std::this_thread::sleep_for(cancel_interval);
			}

			state.check_cancelled();
		}

		curl_socket_t open_socket(void* user, curlsocktype, curl_sockaddr* address)
		{
			const auto allowed_private_ip = *static_cast<const std::uint32_t*>(user);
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
				if (private_ip && (!allowed_private_ip || ip != allowed_private_ip))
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
			if (url.empty() || url.size() > 2048 || url.find_first_of("\\?#") != std::string::npos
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

		if (url.size() > max_base_url_size || !valid_url(url))
		{
			return {};
		}

		while (url.ends_with('/'))
		{
			url.pop_back();
		}

		return url;
	}

	std::filesystem::path check_path(const std::filesystem::path& path)
	{
		const auto absolute = io::extended_path(path);
		auto current = absolute;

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

		return absolute;
	}

	std::filesystem::path check_open_path(const HANDLE handle, const std::filesystem::path& path)
	{
		std::wstring name(GetFinalPathNameByHandleW(handle, nullptr, 0, 0), L'\0');
		const auto length = GetFinalPathNameByHandleW(handle, name.data(), static_cast<DWORD>(name.size()), 0);
		if (!length || length >= name.size())
		{
			throw std::runtime_error("Could not resolve the original content path.");
		}

		name.resize(length);
		if (_wcsicmp(name.c_str(), path.c_str()) != 0)
		{
			throw std::runtime_error("The original content path contains a link or junction.");
		}

		return name;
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
		const auto original = check_path(path);
		std::FILE* file{};
		if (_wfopen_s(&file, original.c_str(), L"rb") != 0)
		{
			return {};
		}

		const auto close = finally([&] { std::fclose(file); });
		return file_hash(file, progress);
	}

	bool matches(const std::filesystem::path& file, const std::uint64_t size, const std::string& hash,
		const progress_callback& progress)
	{
		const auto path = check_path(file);
		std::error_code error;
		return std::filesystem::is_regular_file(path, error) && !error
			&& std::filesystem::file_size(path, error) == size && !error && file_hash(path, progress) == hash;
	}

	void write_file(const std::filesystem::path& destination, const std::string& data)
	{
		cache_file file(destination);
		if (!file.write(data.data(), data.size()))
		{
			throw std::runtime_error("Could not write to the content cache.");
		}

		file.commit();
	}

	nt::handle<> copy_file(const std::filesystem::path& source, const std::filesystem::path& destination,
		const std::uint64_t size, const std::string& hash, const progress_callback& progress)
	{
		const auto input = CreateFileW(check_path(source).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		if (input == INVALID_HANDLE_VALUE)
		{
			throw std::runtime_error("Could not open the locally installed content.");
		}

		const nt::handle<> original{input};
		transfer state(destination, size, progress);
		std::array<char, 64 * 1024> buffer;
		DWORD read{};
		do
		{
			state.check_cancelled();
			if (!ReadFile(original, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)
				|| !state.write(buffer.data(), read))
			{
				throw std::runtime_error("Could not copy the locally installed content.");
			}
		} while (read);

		if (!state.finish(hash, true))
		{
			throw std::runtime_error(verification_error);
		}

		return state.file.pin_exfat_file();
	}

	nt::handle<> fetch(const std::string& url, const std::filesystem::path& destination, const std::uint64_t size,
		const std::string& hash, const bool exact_size, const std::uint32_t allowed_private_ip,
		const progress_callback& progress, const std::filesystem::path& partial, const log_callback& log)
	{
		if (!valid_url(url))
		{
			throw std::runtime_error("The host has an invalid download address.");
		}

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
		curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback_stub);
		curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(curl, CURLOPT_OPENSOCKETFUNCTION, open_socket);
		curl_easy_setopt(curl, CURLOPT_OPENSOCKETDATA, &allowed_private_ip);

		const auto filename = io::path_to_utf8(destination.filename());
		const auto report = [&](const std::string& message)
		{
			if (log)
			{
				log(filename + ": " + message);
			}
		};

		const auto partial_path = exact_size ? partial : std::filesystem::path{};
		auto next_report = std::chrono::steady_clock::now() + 5s;
		std::uint64_t last_reported{};
		const progress_callback update_progress = [&](const std::uint64_t received)
		{
			if (progress && !progress(received))
			{
				return false;
			}

			if (log && exact_size && received != last_reported && std::chrono::steady_clock::now() >= next_report)
			{
				report(std::format("{} / {} bytes.", received, size));
				next_report = std::chrono::steady_clock::now() + 5s;
				last_reported = received;
			}

			return true;
		};

		bool resume = !partial_path.empty();
		auto wait_budget = std::chrono::seconds(10min);
		try
		{
			for (int retries = 0;; ++retries)
			{
				transfer state(destination, size, update_progress, partial_path, resume);
				const auto offset = state.file.offset;
				state.check_cancelled();

				std::optional<retry_info> retry;
				if (!offset || offset < size)
				{
					if (offset)
					{
						report(std::format("Resuming at byte {} of {}.", offset, size));
					}
					else
					{
						report(exact_size ? std::format("Downloading {} bytes.", size) : "Downloading manifest.");
					}

					retry = receive_file(curl, state, !partial_path.empty(), retries);
				}

				if (!retry)
				{
					if (state.finish(hash, exact_size))
					{
						report(std::format("Verified and installed {} bytes.", state.received));
						return exact_size ? state.file.pin_exfat_file() : nt::handle<>{};
					}

					if (!offset)
					{
						throw std::runtime_error(verification_error);
					}

					retry = retry_info{"The saved data failed verification."};
				}

				if (retries == max_retries)
				{
					throw std::runtime_error(retry->reason);
				}

				if (retry->delay > wait_budget)
				{
					throw std::runtime_error("The content server is still busy. Please try joining again.");
				}

				resume = state.file.keep_partial;
				report(std::format("{} Retry {}/{} in {}s from byte {}.", retry->reason, retries + 1,
					max_retries, retry->delay.count(), resume ? state.received : 0));
				wait_for_retry(state, retry->delay);
				wait_budget -= retry->delay;
			}
		}
		catch (const unavailable& error)
		{
			throw unavailable(filename + ": " + error.what(), error.reason);
		}
		catch (const std::exception& error)
		{
			throw std::runtime_error(filename + ": " + error.what());
		}
	}
}
