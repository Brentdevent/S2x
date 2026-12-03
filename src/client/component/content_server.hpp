#pragma once

#include "game/content_manifest.hpp"

#include <string>
#include <utils/info_string.hpp>

namespace content_server
{
	content::manifest make_manifest(const content::package_source& source, const std::string& mode,
		const content::file_index& previous, content::file_index& files, const utils::download::progress_callback& current,
		content::mirror_paths* paths = nullptr);

	bool is_hosting_downloads();
	std::string get_launch_revision(const utils::info_string& info);
	void append_info(utils::info_string& info, const std::string& map_name);
}
