#pragma once

#include <string>
#include <vector>

namespace arena
{
	struct custom_map
	{
		std::string name;
		std::string longname;
		std::string description;
		std::string image;
		std::string gametypes;
		bool available{};
	};

	// Include disabled names so a native feeder row cannot bypass mode or file checks.
	std::vector<custom_map> get_custom_maps();

	// Roll back temporary native selection on failure, including nested validation.
	// Scopes are only used from the main thread.
	class map_registration_scope final
	{
	public:
		map_registration_scope();
		~map_registration_scope();

		map_registration_scope(const map_registration_scope&) = delete;
		map_registration_scope& operator=(const map_registration_scope&) = delete;

		void keep();

	private:
		std::string previous_;
		bool keep_ = false;
	};

	// Refresh the native table on the next native arena update. Call from the main thread.
	void mark_dirty();
	bool can_register_map(const std::string& name);
	bool register_map(const std::string& map_name);
}
