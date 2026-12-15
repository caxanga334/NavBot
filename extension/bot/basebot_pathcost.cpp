#include NAVBOT_PCH_FILE
#include <extension.h>
#include <navmesh/nav_mesh.h>
#include <navmesh/nav_area.h>
#include "basebot_pathcost.h"

CBaseBotPathCost::CBaseBotPathCost(CBaseBot* bot) :
	CBasicPathCost<CBaseBot>(bot)
{
}
