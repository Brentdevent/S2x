#pragma once

#include <cstring>
#include <string_view>

#include <utils/flags.hpp>

namespace console
{
	void set_title(const std::string& title);

	std::string clean_text(std::string_view value);

	template <std::size_t Size>
	std::string clean_text(const char (&value)[Size])
	{
		return clean_text(std::string_view{value, strnlen(value, Size)});
	}

	enum print_type
	{
		print_type_error = 1,
		print_type_debug = 2,
		print_type_warning = 3,
		print_type_important = 4,
		print_type_redudant = 5,
		print_type_demonware = 6, // only when a flags is enabled
		print_type_info = 7
	};

	void dispatch_message(int type, const std::string& message);

	void print(int type, const char* fmt, ...);

	template <typename... Args>
	void error(const char* fmt, Args&&... args)
	{
		print(print_type_error, fmt, std::forward<Args>(args)...);
	}

	template <typename... Args>
	void debug(const char* fmt, Args&&... args)
	{
#ifdef DEBUG
		print(print_type_debug, fmt, std::forward<Args>(args)...);
#endif
	}

	template <typename... Args>
	void warn(const char* fmt, Args&&... args)
	{
		print(print_type_warning, fmt, std::forward<Args>(args)...);
	}

	template <typename... Args>
	void info(const char* fmt, Args&&... args)
	{
		print(print_type_info, fmt, std::forward<Args>(args)...);
	}

	template <typename... Args>
	void important(const char* fmt, Args&&... args)
	{
		print(print_type_important, fmt, std::forward<Args>(args)...);
	}

	template <typename... Args>
	void redudant(const char* fmt, Args&&... args)
	{
		print(print_type_redudant, fmt, std::forward<Args>(args)...);
	}

	template <typename... Args>
	void demonware(const char* fmt, Args&&... args)
	{
		print(print_type_demonware, fmt, std::forward<Args>(args)...);
	}

	void init();
}