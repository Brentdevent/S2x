#pragma once

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

// min and max is required by gdi, therefore NOMINMAX won't work
#ifdef max
#undef max
#endif

#ifdef min
#undef min
#endif

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace utils::nt
{
	class library final
	{
	public:
		static library load(const char* name);
		static library load(const std::string& name);
		static library load(const std::filesystem::path& path);
		static library get_by_address(const void* address);

		library();
		explicit library(const std::string& name);
		explicit library(HMODULE handle);

		library(const library& a) : module_(a.module_)
		{
		}

		bool operator!=(const library& obj) const { return !(*this == obj); };
		bool operator==(const library& obj) const;

		operator bool() const;
		operator HMODULE() const;

		void unprotect() const;
		[[nodiscard]] void* get_entry_point() const;
		[[nodiscard]] size_t get_relative_entry_point() const;

		[[nodiscard]] bool is_valid() const;
		[[nodiscard]] std::string get_name() const;
		[[nodiscard]] std::filesystem::path get_path() const;
		[[nodiscard]] std::filesystem::path get_folder() const;
		[[nodiscard]] std::uint8_t* get_ptr() const;
		void free();

		[[nodiscard]] HMODULE get_handle() const;

		template <typename T>
		[[nodiscard]] T get_proc(const char* process) const
		{
			if (!this->is_valid()) T{};
			return reinterpret_cast<T>(GetProcAddress(this->module_, process));
		}

		template <typename T>
		[[nodiscard]] T get_proc(const std::string& process) const
		{
			return get_proc<T>(process.data());
		}

		template <typename T>
		[[nodiscard]] std::function<T> get(const std::string& process) const
		{
			if (!this->is_valid()) return std::function<T>();
			return static_cast<T*>(this->get_proc<void*>(process));
		}

		template <typename T, typename... Args>
		T invoke(const std::string& process, Args ... args) const
		{
			auto method = this->get<T(__cdecl)(Args ...)>(process);
			if (method) return method(args...);
			return T();
		}

		template <typename T, typename... Args>
		T invoke_pascal(const std::string& process, Args ... args) const
		{
			auto method = this->get<T(__stdcall)(Args ...)>(process);
			if (method) return method(args...);
			return T();
		}

		template <typename T, typename... Args>
		T invoke_this(const std::string& process, void* this_ptr, Args ... args) const
		{
			auto method = this->get<T(__thiscall)(void*, Args ...)>(this_ptr, process);
			if (method) return method(args...);
			return T();
		}

		[[nodiscard]] std::vector<PIMAGE_SECTION_HEADER> get_section_headers() const;
		[[nodiscard]] const IMAGE_SECTION_HEADER* get_section_header(const void* address) const;

		[[nodiscard]] PIMAGE_NT_HEADERS get_nt_headers() const;
		[[nodiscard]] PIMAGE_DOS_HEADER get_dos_header() const;
		[[nodiscard]] PIMAGE_OPTIONAL_HEADER get_optional_header() const;
		[[nodiscard]] PIMAGE_TLS_CALLBACK* get_tls_callbacks() const;

		[[nodiscard]] void** get_iat_entry(const std::string& module_name, std::string proc_name) const;
		[[nodiscard]] void** get_iat_entry(const std::string& module_name, const char* proc_name) const;

		std::string get_nearest_export_name_by_address(const void* address, ptrdiff_t* offset = nullptr) const;
	private:
		HMODULE module_;
	};

	template <HANDLE InvalidHandle = nullptr>
	class handle
	{
	public:
		handle() = default;

		handle(const HANDLE h)
			: handle_(h)
		{
		}

		~handle()
		{
			this->reset();
		}

		handle(const handle&) = delete;
		handle& operator=(const handle&) = delete;

		handle(handle&& obj) noexcept
			: handle_(std::exchange(obj.handle_, InvalidHandle))
		{
		}

		handle& operator=(handle&& obj) noexcept
		{
			if (this != &obj)
			{
				this->reset(std::exchange(obj.handle_, InvalidHandle));
			}

			return *this;
		}

		handle& operator=(const HANDLE h) noexcept
		{
			this->reset(h);
			return *this;
		}

		void reset(const HANDLE h = InvalidHandle) noexcept
		{
			const auto previous = std::exchange(this->handle_, h);
			if (previous != InvalidHandle && previous != h)
			{
				CloseHandle(previous);
			}
		}

		operator bool() const
		{
			return this->handle_ != InvalidHandle;
		}

		operator HANDLE() const
		{
			return this->handle_;
		}

	private:
		HANDLE handle_{InvalidHandle};
	};

	enum class rename_mode
	{
		no_replace,
		replace,
		replace_read_only,
	};

	bool rename_file(HANDLE handle, const std::filesystem::path& destination, rename_mode mode);

	class registry_key
	{
	public:
		registry_key() = default;

		registry_key(HKEY key)
			: key_(key)
		{
		}

		registry_key(const registry_key&) = delete;
		registry_key& operator=(const registry_key&) = delete;

		registry_key(registry_key&& obj) noexcept
			: registry_key()
		{
			this->operator=(std::move(obj));
		}

		registry_key& operator=(registry_key&& obj) noexcept
		{
			if (this != obj.GetRef())
			{
				this->~registry_key();
				this->key_ = obj.key_;
				obj.key_ = nullptr;
			}

			return *this;
		}

		~registry_key()
		{
			if (this->key_)
			{
				RegCloseKey(this->key_);
			}
		}

		operator HKEY() const
		{
			return this->key_;
		}

		operator bool() const
		{
			return this->key_ != nullptr;
		}

		HKEY* operator&()
		{
			return &this->key_;
		}

		registry_key* GetRef()
		{
			return this;
		}

		const registry_key* GetRef() const
		{
			return this;
		}

	private:
		HKEY key_{};
	};

	registry_key open_or_create_registry_key(const HKEY base, const std::string& input);

	bool is_wine();
	bool is_shutdown_in_progress();

	__declspec(noreturn) void raise_hard_exception();
	std::string load_resource(int id);

	bool relaunch_self(const std::string& extra_args = {});
	__declspec(noreturn) void terminate(uint32_t code = 0);
	__declspec(noreturn) void terminate_with_error(const char* message, bool show_dialog = true);

	std::string get_user_name();
}
