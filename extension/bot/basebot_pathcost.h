#ifndef NAVBOT_BASE_BOT_PATH_COST_H_
#define NAVBOT_BASE_BOT_PATH_COST_H_

#include "basebot.h"
#include "interfaces/path/basepath.h"
#include "bot_pathcosts.h"

class CBaseBotPathCost : public CBasicPathCost<CBaseBot>
{
public:
	CBaseBotPathCost(CBaseBot* bot);
private:

};

#endif // !NAVBOT_BASE_BOT_PATH_COST_H_
