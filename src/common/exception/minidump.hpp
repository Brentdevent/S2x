#pragma once

#include "../utils/nt.hpp"

#include <string>

namespace exception
{
	std::string create_minidump(LPEXCEPTION_POINTERS exceptioninfo);
}
