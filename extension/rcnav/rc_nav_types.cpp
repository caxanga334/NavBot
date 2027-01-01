#include NAVBOT_PCH_FILE
#include "rc_nav_types.h"

void rcnav::rcSEAgent::CalcRadius()
{
	radius = std::round(hull_width * radius_mult);
}
