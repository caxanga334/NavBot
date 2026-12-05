#include NAVBOT_PCH_FILE
#include "bmslib.h"

std::string bmslib::GetWeaponClassnameFromItem(const std::string& classname)
{
	std::size_t it = classname.find("item_");

	if (it == std::string::npos)
	{
		return {};
	}

	constexpr std::size_t item_length = 5U; // length of item_
	std::string weaponname = classname.substr(it + 5U);
	return weaponname;
}
