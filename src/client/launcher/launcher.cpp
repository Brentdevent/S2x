#include <std_include.hpp>
#include "launcher.hpp"

#include "resources.hpp"
#include "game/player_profile.hpp"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <utils/flags.hpp>
#include <utils/io.hpp>
#include <utils/string.hpp>

#include <shellapi.h>

namespace
{
	std::string format_size(const std::uint64_t bytes)
	{
		constexpr std::array units{"B", "KiB", "MiB", "GiB", "TiB"};
		auto size = static_cast<double>(bytes);
		std::size_t unit{};
		while (size >= 1024 && unit + 1 < units.size())
		{
			size /= 1024;
			++unit;
		}

		return unit ? std::format("{:.1f} {}", size, units[unit]) : std::format("{} B", bytes);
	}

	std::filesystem::path get_launch_options_file()
	{
		return game::get_appdata_path() / "launcher-options.txt";
	}
}

launcher::launcher() :
	launch_options_(load_launch_options()),
	main_window_("S2x Launcher", 880, 420)
{
	this->create_main_menu();

	if (!player_profile::selected_name())
	{
		this->show_menu("profiles");
	}
}

void launcher::create_main_menu()
{
	this->document_ = this->main_window_.load_document("launcher.rml");
	this->main_window_.set_event_handler(
		[this](Rml::Event& event)
		{
			this->process_event(event);
		});
	this->document_->GetElementById("licenses-text")
		->SetInnerRML(Rml::StringUtilities::EncodeRml(std::string(launcher_resources::load("licenses.txt"))));
	this->main_window_.set_update_handler([this](const bool activated) { this->update_downloads(activated); });
	this->update_options();
	this->update_profiles();
}

void launcher::show_menu(const std::string& name)
{
	for (const auto* menu : {"play", "profiles", "options", "about", "licenses"})
	{
		this->document_->GetElementById("menu-"s + menu)->SetClass("active", name == menu);

		if (auto* link = this->document_->GetElementById("nav-"s + menu))
		{
			link->SetClass("active", name == menu || (name == "licenses" && menu == "about"s));
		}
	}

	this->update_downloads(true);
}

void launcher::update_options()
{
	const auto console = this->launch_options_.console;
	const auto* label = "S2x console (default)";

	if (console == console_mode::terminal)
	{
		label = "Enhanced terminal";
	}
	else if (console == console_mode::disabled)
	{
		label = "No console";
	}

	this->document_->GetElementById("console-label")->SetInnerRML(label);

	for (const auto* name : {"syscon", "terminal", "disabled"})
	{
		this->document_->GetElementById("console-"s + name)
			->SetClass("selected", name == std::string(get_console_mode_name(console)));
	}

	this->document_->GetElementById("no-steam")->SetClass("checked", this->launch_options_.no_steam);
	this->document_->GetElementById("no-update")->SetClass("checked", this->launch_options_.no_update);
}

void launcher::show_profile_error(const char* id, const std::string& message)
{
	auto* error = this->document_->GetElementById(id);
	error->SetInnerRML(Rml::StringUtilities::EncodeRml(message));
	error->SetClass("visible", !message.empty());
}

void launcher::update_downloads(const bool refresh)
{
	if ((!refresh && !this->storage_scan_.valid())
		|| !this->document_->GetElementById("menu-options")->IsClassSet("active"))
	{
		return;
	}

	auto* folder = this->document_->GetElementById("downloads-folder");
	auto* usage = this->document_->GetElementById("downloads-usage");
	auto* clear = this->document_->GetElementById("clear-downloads");
	bool can_clear{};
	try
	{
		if (refresh && !this->storage_scan_.valid())
		{
			usage->SetInnerRML("Checking space used...");
			clear->SetClass("disabled", true);
			this->storage_scan_ = std::async(std::launch::async, content_storage::inspect);
		}

		if (this->storage_scan_.wait_for(0ms) != std::future_status::ready)
		{
			return;
		}

		const auto downloads = this->storage_scan_.get();
		auto text = downloads.bytes ? format_size(*downloads.bytes) + " used" : std::string{};
		if (downloads.damaged)
		{
			text += "  |  Damaged downloads found.";
		}

		if (downloads.busy)
		{
			text += (text.empty() ? "" : "  |  ") + "Close the game or other launcher to clear downloads."s;
		}

		std::string paths;
		for (const auto& root : downloads.roots)
		{
			if (!paths.empty())
			{
				paths += "<br/>";
			}

			paths += Rml::StringUtilities::EncodeRml(utils::io::path_to_utf8(root));
		}

		folder->SetInnerRML(paths);
		usage->SetInnerRML(text);
		can_clear = !downloads.busy && (downloads.bytes.value_or(0) > 0 || downloads.damaged);
	}
	catch (const std::exception& error)
	{
		folder->SetInnerRML("");
		usage->SetInnerRML(Rml::StringUtilities::EncodeRml(error.what()));
	}

	clear->SetClass("disabled", !can_clear);
}

void launcher::clear_downloads()
{
	const auto owner = this->main_window_.get_handle();
	try
	{
		content_storage::clear([owner](const std::vector<std::filesystem::path>& folders, const std::uint64_t bytes)
		{
			auto message = std::format(L"Clear {} of downloaded maps and mods?\n", utils::string::convert(format_size(bytes)));
			for (const auto& folder : folders)
			{
				message += L"\n" + folder.generic_wstring();
			}

			message += L"\n\nYou can download them again the next time you join a server.";
			return MessageBoxW(owner, message.c_str(), L"Clear downloaded user content?",
				MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
		});
	}
	catch (const std::exception& error)
	{
		MessageBoxA(owner, error.what(), "S2x - Downloaded User Content", MB_OK | MB_ICONINFORMATION);
	}

	this->update_downloads(true);
}

void launcher::update_profiles()
{
	const auto locked = utils::flags::has_flag("-profile");
	this->document_->GetElementById("profile-button")->SetClass("disabled", locked);
	this->document_->GetElementById("create-profile")->SetClass("disabled", locked);
	static_cast<Rml::ElementFormControlInput*>(this->document_->GetElementById("profile-name"))->SetDisabled(locked);
	this->document_->GetElementById("profile-description")->SetInnerRML(locked
		? "To switch here, remove -profile from your launch options." : "Choose who's playing.");

	const auto& selected = player_profile::selected_name();
	const auto label = selected == "default" ? "Default" : selected.value_or("Choose a profile");
	this->document_->GetElementById("profile-label")
		->SetInnerRML(Rml::StringUtilities::EncodeRml(label));

	try
	{
		std::string options;
		for (const auto& name : player_profile::list())
		{
			options += "<button class=\"dropdown-item"s + (name == selected ? " selected" : "")
				+ "\" action=\"profile:" + Rml::StringUtilities::EncodeRml(name) + "\">"
				+ Rml::StringUtilities::EncodeRml(name == "default" ? "Default" : name) + "</button>";
		}

		this->document_->GetElementById("profile-list")->SetInnerRML(options);
		this->show_profile_error("profile-error",
			selected ? "" : "Couldn't load the saved profile choice. Choose a profile to play.");
	}
	catch (const std::exception&)
	{
		this->show_profile_error("profile-error", "Couldn't load your profiles. Please restart S2x and try again.");
	}
}

void launcher::change_profile(const std::string& name, const bool create)
{
	if (utils::flags::has_flag("-profile"))
	{
		return;
	}

	const auto* error_id = create ? "create-profile-error" : "profile-error";
	this->show_profile_error(error_id, "");

	try
	{
		bool saved;
		if (create)
		{
			saved = player_profile::create(name);
			static_cast<Rml::ElementFormControlInput*>(this->document_->GetElementById("profile-name"))->SetValue("");
		}
		else
		{
			saved = player_profile::select(name);
		}

		this->document_->GetElementById("profile-button")->Focus();
		this->update_profiles();

		if (!saved)
		{
			this->document_->GetElementById("profile-description")
				->SetInnerRML("Selected for this launch. Couldn't save the choice for next time.");
		}
	}
	catch (const std::exception& error)
	{
		this->show_profile_error(error_id, error.what());
	}
}

void launcher::close_dropdowns()
{
	for (const auto* id : {"console-mode", "profile-mode"})
	{
		this->document_->GetElementById(id)->SetClass("open", false);
	}
}

void launcher::process_event(Rml::Event& event)
{
	auto* target = event.GetTargetElement();
	Rml::Element* dropdown = nullptr;
	for (const auto* id : {"console-mode", "profile-mode"})
	{
		auto* candidate = this->document_->GetElementById(id);
		if (candidate->Contains(target))
		{
			dropdown = candidate;
		}
		else if (event == Rml::EventId::Focus)
		{
			candidate->SetClass("open", false);
		}
	}

	if (event == Rml::EventId::Change && target->GetId() == "profile-name")
	{
		this->show_profile_error("create-profile-error", "");
		if (event.GetParameter<bool>("linebreak", false))
		{
			this->change_profile(static_cast<Rml::ElementFormControlInput*>(target)->GetValue(), true);
		}

		return;
	}

	while (target && !target->HasAttribute("action"))
	{
		target = target->GetParentNode();
	}

	if (event == Rml::EventId::Keydown)
	{
		const auto key = event.GetParameter<int>("key_identifier", 0);

		if (key == Rml::Input::KI_ESCAPE)
		{
			if (dropdown && dropdown->IsClassSet("open"))
			{
				dropdown->SetClass("open", false);
				dropdown->QuerySelector(".dropdown-button")->Focus(true);
			}
			else
			{
				this->main_window_.close();
			}

			event.StopPropagation();
		}
		else if (target && dropdown && !target->IsClassSet("disabled")
			&& (key == Rml::Input::KI_UP || key == Rml::Input::KI_DOWN))
		{
			auto* list = dropdown->QuerySelector(".dropdown-list");
			const auto count = list->GetNumChildren();
			if (!count)
			{
				return;
			}

			const auto was_open = dropdown->IsClassSet("open");
			auto index = 0;
			for (auto i = 0; i < count; ++i)
			{
				auto* item = list->GetChild(i);
				if (item == target || (!list->Contains(target) && item->IsClassSet("selected")))
				{
					index = i;
				}
			}

			if (was_open)
			{
				index = (index + (key == Rml::Input::KI_DOWN ? 1 : count - 1)) % count;
			}

			dropdown->SetClass("open", true);
			this->document_->GetContext()->Update();
			list->GetChild(index)->Focus(true);
			list->GetChild(index)->ScrollIntoView(false);
			event.StopPropagation();
		}
		else if (target
			&& (key == Rml::Input::KI_RETURN || key == Rml::Input::KI_NUMPADENTER || key == Rml::Input::KI_SPACE))
		{
			target->Click();
			event.StopPropagation();
		}

		return;
	}

	if (event != Rml::EventId::Click)
	{
		return;
	}

	const auto action = target ? target->GetAttribute<Rml::String>("action", "") : "";
	const auto was_open = dropdown && dropdown->IsClassSet("open");
	this->close_dropdowns();

	if (target && target->IsClassSet("disabled"))
	{
		return;
	}

	if (action == "dropdown" && dropdown)
	{
		dropdown->SetClass("open", !was_open);
	}
	else if (action.starts_with("menu:"))
	{
		this->show_menu(action.substr(5));
	}
	else if (action == "play:singleplayer")
	{
		this->select_mode(game::environment::mode::singleplayer);
	}
	else if (action == "play:multiplayer")
	{
		this->select_mode(game::environment::mode::multiplayer);
	}
	else if (action == "play:zombies")
	{
		this->select_mode(game::environment::mode::zombies);
	}
	else if (action.starts_with("profile:"))
	{
		this->change_profile(action.substr(8), false);
	}
	else if (action == "create-profile")
	{
		const auto* input = static_cast<Rml::ElementFormControlInput*>(this->document_->GetElementById("profile-name"));
		this->change_profile(input->GetValue(), true);
	}
	else if (action == "clear-downloads")
	{
		this->clear_downloads();
	}
	else if (action.starts_with("console:") || action == "toggle-steam" || action == "toggle-update")
	{
		if (action.starts_with("console:"))
		{
			const auto console = parse_console_mode(action.substr(8));

			if (!console)
			{
				return;
			}

			this->launch_options_.console = *console;
			this->document_->GetElementById("console-button")->Focus();
		}
		else if (action == "toggle-steam")
		{
			this->launch_options_.no_steam = !this->launch_options_.no_steam;
		}
		else
		{
			this->launch_options_.no_update = !this->launch_options_.no_update;
		}

		this->update_options();
		this->save_launch_options();
	}
	else if (action == "github" || action == "discord")
	{
		// Only these explicit links can leave the embedded interface.
		const auto* url = action == "github" ? "https://github.com/Brentdevent/S2x" : "https://discord.gg/wdC8Jpc2cC";
		ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
	}
}

std::optional<game::environment::mode> launcher::run() const
{
	this->main_window_.run();

	return this->mode_;
}

void launcher::apply_saved_launch_options()
{
	apply_launch_options(load_launch_options());
}

void launcher::select_mode(const game::environment::mode mode)
{
	if (!player_profile::selected_name())
	{
		this->show_menu("profiles");
		this->document_->GetElementById("profile-button")->Focus();
		return;
	}

	this->mode_ = mode;
	this->main_window_.close();
}

void launcher::save_launch_options() const
{
	utils::io::write_file(get_launch_options_file().wstring(), serialize_launch_options(this->launch_options_));
}

launcher::launch_options launcher::load_launch_options()
{
	launch_options options{};
	std::string stored_options{};

	if (!utils::io::read_file(get_launch_options_file().wstring(), &stored_options))
	{
		return options;
	}

	const auto values = utils::string::split(stored_options, '|');

	if (values.size() != 3)
	{
		return options;
	}

	const auto console = parse_console_mode(values[0]);

	if (!console.has_value() || (values[1] != "0" && values[1] != "1") || (values[2] != "0" && values[2] != "1"))
	{
		return options;
	}

	options.console = *console;
	options.no_steam = values[1] == "1";
	options.no_update = values[2] == "1";

	return options;
}

void launcher::apply_launch_options(const launch_options& options)
{
	const auto has_explicit_console = utils::flags::has_flag("-noconsole") || utils::flags::has_flag("-terminal")
		|| utils::flags::has_flag("-syscon");

	if (!has_explicit_console)
	{
		switch (options.console)
		{
		case console_mode::syscon:
			utils::flags::add_flag("-syscon");
			break;

		case console_mode::terminal:
			utils::flags::add_flag("-terminal");
			break;

		case console_mode::disabled:
			utils::flags::add_flag("-noconsole");
			break;
		}
	}

	if (options.no_steam)
	{
		utils::flags::add_flag("-nosteam");
	}

	if (options.no_update)
	{
		utils::flags::add_flag("-noupdate");
	}
}

std::string launcher::serialize_launch_options(const launch_options& options)
{
	return utils::string::va("%s|%d|%d", get_console_mode_name(options.console), options.no_steam, options.no_update);
}

std::optional<launcher::console_mode> launcher::parse_console_mode(const std::string& value)
{
	if (value == "syscon")
	{
		return console_mode::syscon;
	}

	if (value == "terminal")
	{
		return console_mode::terminal;
	}

	if (value == "disabled")
	{
		return console_mode::disabled;
	}

	return std::nullopt;
}

const char* launcher::get_console_mode_name(const console_mode mode)
{
	switch (mode)
	{
	case console_mode::syscon:
		return "syscon";

	case console_mode::terminal:
		return "terminal";

	case console_mode::disabled:
		return "disabled";
	}

	return "syscon";
}
