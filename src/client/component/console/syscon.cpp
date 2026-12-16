#include <std_include.hpp>
#include "syscon.hpp"
#include "loader/component_loader.hpp"

#include "resource.hpp"
#include "console.hpp"
#include "scrollbars.hpp"

#include "game/game.hpp"

#include "component/scheduler.hpp"

#include <utils/nt.hpp>
#include <utils/thread.hpp>

#include <fcntl.h>
#include <io.h>

namespace
{
	bool is_dark_mode_windows()
	{
		HKEY reg_key;
		if (RegOpenKeyExA(HKEY_CURRENT_USER, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_QUERY_VALUE,
			&reg_key) ==
			ERROR_SUCCESS)
		{
			DWORD light_theme_value = 0x1;
			DWORD length = sizeof(light_theme_value);
			RegQueryValueExA(reg_key, "AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&light_theme_value), &length);
			RegCloseKey(reg_key);
			return light_theme_value == 0x0;
		}

		return false;
	}

	static bool darkmode = is_dark_mode_windows();
}

namespace syscon
{
#define CONSOLE_BACKGROUND_COLOR darkmode ? RGB(50, 50, 50) : RGB(255, 255, 255)
#define CONSOLE_TEXT_COLOR darkmode ? RGB(232, 230, 227) : RGB(0, 0, 0)

	// todo:
	// - history
	// - resize

	struct WinConData
	{
		HWND hWnd;
		HWND hwndBuffer;
		HWND codLogo;
		HFONT hfBufferFont;
		HWND hwndInputLine;
		char consoleText[512];
		int windowWidth;
		int windowHeight;
		WNDPROC	SysInputLineWndProc;
		char cleanBuffer[65536];
		_RTL_CRITICAL_SECTION critSect;
	} s_wcd;

	HBRUSH bg_brush;

	HICON icon;
	HANDLE logo;

	namespace
	{
		struct console_output
		{
			std::queue<std::string> messages;
			std::size_t bytes{};
			bool dropped{};
			bool accepting{true};
			std::optional<std::string> title;
			HANDLE wake_event{};
		};

		constexpr std::size_t maximum_queued_output = 1024 * 1024;
		constexpr std::size_t maximum_queued_messages = 4096;
		constexpr std::size_t maximum_message_length = (sizeof(s_wcd.cleanBuffer) - 1) / 2;
		std::mutex output_mutex;
		console_output pending_output;

		// The syscon window is created before the protected game binary has finished unpacking.
		// Keep every call into the game behind the post_unpack lifecycle boundary.
		std::mutex game_call_mutex;

		bool game_ready = false;
		bool quit_requested = false;
		bool quit_scheduled = false;
		bool shutdown_started = false;

		void schedule_quit_if_ready_locked()
		{
			if (!game_ready || !quit_requested || quit_scheduled || shutdown_started)
			{
				return;
			}

			quit_scheduled = true;
			scheduler::once([]
			{
				std::lock_guard lock{game_call_mutex};

				if (!shutdown_started)
				{
					game::Cbuf_AddCall(game::Com_Quit_f);
				}
			}, scheduler::pipeline::main);
		}

		void request_game_quit()
		{
			std::lock_guard lock{game_call_mutex};

			quit_requested = true;
			schedule_quit_if_ready_locked();
		}

		void mark_game_ready()
		{
			std::lock_guard lock{game_call_mutex};

			game_ready = true;
			schedule_quit_if_ready_locked();
		}

		bool add_console_text_if_ready(const char* text)
		{
			std::lock_guard lock{game_call_mutex};

			if (!game_ready || shutdown_started)
			{
				return false;
			}

			game::Cbuf_AddText(0, text);
			return true;
		}

		void mark_shutdown_started()
		{
			std::lock_guard lock{game_call_mutex};
			shutdown_started = true;
		}
	}

	LRESULT ConWndProc(const HWND hwnd, const UINT umsg, const WPARAM wparam, const LPARAM lparam)
	{
		switch (umsg)
		{
		case WM_ACTIVATE:
			if (LOWORD(wparam) != WA_INACTIVE)
			{
				SetFocus(s_wcd.hwndInputLine);
			}
			break;
		case WM_CLOSE:
			request_game_quit();
			DestroyWindow(hwnd);
			return 0;
		case WM_CTLCOLOREDIT:
		case WM_CTLCOLORSTATIC:
			SetBkColor(reinterpret_cast<HDC>(wparam), CONSOLE_BACKGROUND_COLOR);
			SetTextColor(reinterpret_cast<HDC>(wparam), CONSOLE_TEXT_COLOR);
			return reinterpret_cast<LONG_PTR>(bg_brush);
		}

		return DefWindowProcA(hwnd, umsg, wparam, lparam);
	}

	unsigned int Conbuf_CleanText(const char* source, char* target, const std::size_t size)
	{
		if (!target || size == 0)
		{
			return 0;
		}

		if (!source)
		{
			target[0] = '\0';
			return 0;
		}

		std::size_t input = 0;
		std::size_t output = 0;

		while (source[input] != '\0')
		{
			// Q_IsColorString
			if (source[input] == '^' &&
				source[input + 1] != '\0' &&
				source[input + 1] != '^' &&
				source[input + 1] >= '0' &&
				source[input + 1] <= '@')
			{
				input += 2;
				continue;
			}

			if (source[input] == '\r' || source[input] == '\n')
			{
				// Reserve two bytes for CRLF and one for the terminator.
				if (output + 2 >= size)
				{
					break;
				}

				const auto first = source[input++];

				// Consume either CRLF or LFCR as one newline.
				if ((first == '\r' && source[input] == '\n') ||
					(first == '\n' && source[input] == '\r'))
				{
					++input;
				}

				target[output++] = '\r';
				target[output++] = '\n';
				continue;
			}

			// Reserve one byte for the terminator.
			if (output + 1 >= size)
			{
				break;
			}

			target[output++] = source[input++];
		}

		target[output] = '\0';
		return static_cast<unsigned int>(output);
	}

	void Conbuf_AppendText(const char* pmsg)
	{
		static unsigned int s_total_chars = 0;

		if (!s_wcd.hwndBuffer || !pmsg)
		{
			return;
		}

		const auto length = std::strlen(pmsg);
		constexpr auto buffer_size = sizeof(s_wcd.cleanBuffer);

		// Worst case: every input character expands to CRLF.
		constexpr auto max_input_length = (buffer_size - 1) / 2;

		const char* msg = pmsg;
		if (length > max_input_length)
		{
			msg = pmsg + (length - max_input_length);
		}

		const auto buffer_length =
			Conbuf_CleanText(msg, s_wcd.cleanBuffer, buffer_size);

		s_total_chars += buffer_length;

		if (s_total_chars <= buffer_size)
		{
			SendMessageA(s_wcd.hwndBuffer, EM_SETSEL, 0xFFFF, 0xFFFF);
		}
		else
		{
			SendMessageA(s_wcd.hwndBuffer, EM_SETSEL, 0, -1);
			s_total_chars = buffer_length;
		}

		SendMessageA(s_wcd.hwndBuffer, EM_LINESCROLL, 0, 0xFFFF);
		SendMessageA(s_wcd.hwndBuffer, EM_SCROLLCARET, 0, 0);
		SendMessageA(
			s_wcd.hwndBuffer,
			EM_REPLACESEL,
			FALSE,
			reinterpret_cast<LPARAM>(s_wcd.cleanBuffer)
		);
	}

	void Sys_Print(const char* msg)
	{
		if (!msg || !*msg)
		{
			return;
		}

		// Own the text before returning to the caller. Never wait for the window
		// thread here: even a minimized console can stop pumping messages.
		const auto length = std::strlen(msg);
		std::string text{msg + (length > maximum_message_length ? length - maximum_message_length : 0)};
		std::lock_guard lock{output_mutex};
		if (!pending_output.accepting)
		{
			return;
		}

		// Keep recent output if the window is busy, without blocking producers
		// or allowing a log flood to grow the display queue indefinitely.
		while (!pending_output.messages.empty() && (pending_output.bytes + text.size() > maximum_queued_output ||
			pending_output.messages.size() >= maximum_queued_messages))
		{
			pending_output.bytes -= pending_output.messages.front().size();
			pending_output.messages.pop();
			pending_output.dropped = true;
		}

		pending_output.messages.push(std::move(text));
		pending_output.bytes += pending_output.messages.back().size();

		if (pending_output.wake_event && pending_output.messages.size() == 1)
		{
			SetEvent(pending_output.wake_event);
		}
	}

	void drain_console_output()
	{
		std::queue<std::string> messages;
		std::optional<std::string> title;
		bool dropped{};
		{
			std::lock_guard lock{output_mutex};
			messages.swap(pending_output.messages);
			pending_output.bytes = 0;
			dropped = std::exchange(pending_output.dropped, false);
			title = std::exchange(pending_output.title, {});
		}

		// Only the window owner accesses the edit control and its text buffer.
		// Release the queue lock before any Windows call or text formatting.
		if (title && s_wcd.hWnd)
		{
			SetWindowTextA(s_wcd.hWnd, title->c_str());
		}

		if (dropped)
		{
			Conbuf_AppendText("[console display backlog truncated]\n");
		}

		while (!messages.empty())
		{
			Conbuf_AppendText(messages.front().c_str());
			messages.pop();
		}
	}

	LRESULT InputLineWndProc(const HWND hwnd, const UINT umsg, const WPARAM wparam, const LPARAM lparam)
	{
		char dest[sizeof(s_wcd.consoleText) + 8];

		switch (umsg)
		{
		case WM_KILLFOCUS:
			if (reinterpret_cast<HWND>(wparam) == s_wcd.hWnd)
			{
				SetFocus(hwnd);
				return 0;
			}
			break;
		case WM_CHAR:
			const auto key = wparam;

			// enter the line
			if (key == VK_RETURN)
			{
				memset(dest, 0, sizeof(dest));
				memset(s_wcd.consoleText, 0, sizeof(s_wcd.consoleText));

				const auto length = GetWindowTextA(s_wcd.hwndInputLine, s_wcd.consoleText, sizeof(s_wcd.consoleText));
				if (length && add_console_text_if_ready(s_wcd.consoleText))
				{
					sprintf_s(dest, sizeof(dest), "]%s\n", s_wcd.consoleText);
					SetWindowTextA(s_wcd.hwndInputLine, "");

					Sys_Print(dest);
				}

				return 0;
			}
			break;
		}

		return CallWindowProcA(s_wcd.SysInputLineWndProc, hwnd, umsg, wparam, lparam);
	}

	void Sys_CreateConsole(const HINSTANCE hinstance)
	{
		RECT rect;
		WNDCLASSA wndclass;
		HDC hdc;
		int nheight;
		int swidth, sheight;
		DWORD DEDSTYLE = WS_POPUPWINDOW | WS_CAPTION | WS_MINIMIZEBOX;

		const char* class_name = "S2x WinConsole";
		const char* window_name = "S2x Console";

		memset(&rect, 0, sizeof(rect));
		memset(&wndclass, 0, sizeof(wndclass));
		memset(&hdc, 0, sizeof(hdc));

		memset(&s_wcd, 0, sizeof(s_wcd));

		wndclass.style = 0;
		wndclass.cbClsExtra = 0;
		wndclass.cbWndExtra = 0;
		wndclass.lpfnWndProc = ConWndProc;
		wndclass.hInstance = hinstance;
		wndclass.hIcon = icon;
		wndclass.hbrBackground = bg_brush;
		wndclass.hCursor = LoadCursorA(0, IDC_ARROW);
		wndclass.lpszMenuName = nullptr;
		wndclass.lpszClassName = class_name;

		if (!RegisterClassA(&wndclass))
		{
			return;
		}

		rect.top = 0;
		rect.left = 0;
		rect.right = 620;
		rect.bottom = 450;
		AdjustWindowRect(&rect, DEDSTYLE, 0);

		hdc = GetDC(GetDesktopWindow());
		swidth = GetDeviceCaps(hdc, HORZRES);
		sheight = GetDeviceCaps(hdc, VERTRES);
		ReleaseDC(GetDesktopWindow(), hdc);

		s_wcd.windowHeight = rect.bottom - rect.top + 1;
		s_wcd.windowWidth = rect.right - rect.left + 1;

		// create main window
		s_wcd.hWnd = CreateWindowExA(
			0,
			class_name,
			window_name,
			DEDSTYLE,
			(swidth - 600) / 2,
			(sheight - 450) / 2,
			rect.right - rect.left + 1,
			rect.bottom - rect.top + 1,
			0,
			0,
			hinstance,
			nullptr);

		if (!s_wcd.hWnd)
		{
			return;
		}

		// create fonts
		hdc = GetDC(s_wcd.hWnd);
		nheight = -MulDiv(8, GetDeviceCaps(hdc, LOGPIXELSY), 72);
		s_wcd.hfBufferFont = CreateFontA(
			nheight,
			0,
			0,
			0,
			FW_LIGHT,
			0,
			0,
			0,
			DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS,
			CLIP_DEFAULT_PRECIS,
			DEFAULT_QUALITY,
			FF_MODERN | FIXED_PITCH,
			"Courier New");
		ReleaseDC(s_wcd.hWnd, hdc);

		// create logo
		if (logo)
		{
			s_wcd.codLogo = CreateWindowExA(
				0,
				"Static",
				0,
				WS_CHILDWINDOW | WS_VISIBLE | 0xE,
				5,
				5,
				0,
				0,
				s_wcd.hWnd,
				reinterpret_cast<HMENU>(1),
				hinstance,
				nullptr);
			SendMessageA(s_wcd.codLogo, 0x172u, 0, reinterpret_cast<LPARAM>(logo));
		}

		// create the input line
		s_wcd.hwndInputLine = CreateWindowExA(
			0,
			"edit",
			0,
			WS_CHILD | WS_VISIBLE | WS_BORDER | ES_LEFT | ES_AUTOHSCROLL,
			6,
			426,
			608,
			20,
			s_wcd.hWnd,
			reinterpret_cast<HMENU>(0x65),
			hinstance,
			0);

		// create the scrollbuffer
		s_wcd.hwndBuffer = CreateWindowExA(
			0,
			"edit",
			0,
			WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | WS_BORDER |
			ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
			6,
			70,
			608,
			348,
			s_wcd.hWnd,
			reinterpret_cast<HMENU>(0x64),
			hinstance,
			0);

		SendMessageA(s_wcd.hwndBuffer, WM_SETFONT, reinterpret_cast<WPARAM>(s_wcd.hfBufferFont), 0);
		SendMessageA(s_wcd.hwndBuffer, EM_LIMITTEXT, sizeof(s_wcd.cleanBuffer), 0);
		s_wcd.SysInputLineWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(s_wcd.hwndInputLine, -4,
			reinterpret_cast<LONG_PTR>(InputLineWndProc)));
		SendMessageA(s_wcd.hwndInputLine, WM_SETFONT, reinterpret_cast<WPARAM>(s_wcd.hfBufferFont), 0);
		SetFocus(s_wcd.hwndInputLine);
		SetWindowTextA(s_wcd.hwndBuffer, s_wcd.cleanBuffer);
		console_scrollbars::attach(s_wcd.hwndBuffer, darkmode);
		InitializeCriticalSection(&s_wcd.critSect);
	}

	void Sys_ShowConsole()
	{
		if (!s_wcd.hWnd)
		{
			Sys_CreateConsole(GetModuleHandleA(nullptr));
		}

		if (s_wcd.hWnd)
		{
			ShowWindow(s_wcd.hWnd, TRUE);
			SendMessageA(s_wcd.hwndBuffer, EM_LINESCROLL, 0, 0xFFFF);
		}
	}

	void Sys_DestroyConsole()
	{
		if (s_wcd.hWnd)
		{
			ShowWindow(s_wcd.hWnd, SW_HIDE);
			CloseWindow(s_wcd.hWnd);
			DestroyWindow(s_wcd.hWnd);
			s_wcd.hWnd = nullptr;
			DeleteCriticalSection(&s_wcd.critSect);
		}
	}

	class component final : public generic_component
	{
	public:
		component()
		{
			syscon::bg_brush = CreateSolidBrush(CONSOLE_BACKGROUND_COLOR);

			const utils::nt::library self;
			syscon::icon = LoadIconA(self.get_handle(), MAKEINTRESOURCEA(ID_ICON));
			syscon::logo = LoadImageA(self.get_handle(), MAKEINTRESOURCEA(IMAGE_LOGO), 0, 0, 0, LR_COPYFROMRESOURCE);

			(void)_pipe(this->handles_, 1024, _O_TEXT);
			(void)_dup2(this->handles_[1], 1);
			(void)_dup2(this->handles_[1], 2);

			// The pipe reader drains independently of the window thread. Do not
			// make the window flush CRT streams while their writers can be waiting.
			setvbuf(stdout, nullptr, _IONBF, 0);
			setvbuf(stderr, nullptr, _IONBF, 0);
		}

		~component()
		{
			if (syscon::bg_brush) DeleteObject(syscon::bg_brush);

			if (syscon::icon) DestroyIcon(syscon::icon);
			if (syscon::logo) DeleteObject(syscon::logo);
		}

		void post_load() override
		{
			this->terminate_runner_.store(false);
			this->console_runner_ = utils::thread::create_named_thread("Console IO", [this]()
			{
				this->runner();
			});

			this->initialize();
		}

		void post_unpack() override
		{
			scheduler::once(mark_game_ready, scheduler::pipeline::main);
		}

		void pre_destroy() override
		{
			mark_shutdown_started();
			this->destroy();
		}

	private:
		std::atomic_bool terminate_runner_{ false };
		const utils::nt::handle<> wake_event_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};

		std::thread console_runner_;
		std::thread console_thread_;

		int handles_[2]{};

		void initialize()
		{
			{
				std::lock_guard lock{output_mutex};
				pending_output.wake_event = this->wake_event_;
			}

			this->console_thread_ = utils::thread::create_named_thread("Console", [this]()
			{
				syscon::Sys_ShowConsole();

				if (!game::environment::is_dedicated())
				{
					// Hide that shit
					ShowWindow(syscon::s_wcd.hWnd, SW_MINIMIZE);
				}

				const HANDLE wake_event = this->wake_event_;
				MSG msg;
				while (!this->terminate_runner_.load())
				{
					if (PeekMessageA(&msg, nullptr, NULL, NULL, PM_REMOVE))
					{
						TranslateMessage(&msg);
						DispatchMessage(&msg);
					}
					else
					{
						drain_console_output();

						// Auto-reset preserves a producer's wake between draining and waiting.
						if (!wake_event || MsgWaitForMultipleObjectsEx(1, &wake_event, INFINITE,
							QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED)
						{
							std::this_thread::sleep_for(1ms);
						}
					}
				}

				syscon::Sys_DestroyConsole();
			});
		}

		void destroy()
		{
			{
				std::lock_guard lock{output_mutex};
				pending_output.accepting = false;
				pending_output.wake_event = nullptr;
				pending_output.messages = {};
				pending_output.bytes = 0;
				pending_output.title.reset();
			}

			this->terminate_runner_.store(true);
			if (this->wake_event_)
			{
				SetEvent(this->wake_event_);
			}

			// Wake the blocking _read()
			if (this->handles_[1])
			{
				_write(this->handles_[1], "\n", 1);
				_commit(this->handles_[1]);
			}

			if (this->console_runner_.joinable())
			{
				this->console_runner_.join();
			}

			if (this->console_thread_.joinable())
			{
				this->console_thread_.join();
			}

			_close(this->handles_[0]);
			_close(this->handles_[1]);
		}

		void runner()
		{
			char buffer[1024];

			while (!this->terminate_runner_.load() && this->handles_[0])
			{
				const auto len = _read(this->handles_[0], buffer, sizeof(buffer));
				if (len > 0)
				{
					console::dispatch_message(console::print_type_info, std::string(buffer, len));
				}
				else
				{
					std::this_thread::sleep_for(1ms);
				}
			}

			std::this_thread::yield();
		}

		component_priority priority() const override
		{
			return component_priority::console;
		}
	};

	void set_title(const std::string& title)
	{
		std::lock_guard lock{output_mutex};
		if (pending_output.accepting)
		{
			pending_output.title = title;
			if (pending_output.wake_event)
			{
				SetEvent(pending_output.wake_event);
			}
		}
	}
}

namespace syscon
{
	void init()
	{
		// register component
		static component_loader::installer<syscon::component> __component{};
	}
}
