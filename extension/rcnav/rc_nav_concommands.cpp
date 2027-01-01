#include NAVBOT_PCH_FILE
#include <util/commandargs_episode1.h>
#include "rc_nav_manager.h"
#include <worldsize.h>

int CRCNavmeshManager::ConCommandAutoComplete_NavMeshNames(const char* partial, char commands[COMMAND_COMPLETION_MAXITEMS][COMMAND_COMPLETION_ITEM_LENGTH])
{
	CRCNavmeshManager* manager = CRCNavmeshManager::Get();

	if (V_strlen(partial) >= COMMAND_COMPLETION_ITEM_LENGTH)
	{
		return 0;
	}

	char cmd[COMMAND_COMPLETION_ITEM_LENGTH + 2];
	V_strncpy(cmd, partial, sizeof(cmd));

	// skip to start of argument
	char* partialArg = V_strrchr(cmd, ' ');
	if (partialArg == nullptr)
	{
		return 0;
	}

	// chop command from partial argument
	*partialArg = '\000';
	++partialArg;

	int partialArgLength = V_strlen(partialArg);

	int count = 0;

	for (auto& [key, navmesh] : manager->m_navmeshes)
	{
		if (count >= COMMAND_COMPLETION_MAXITEMS)
		{
			break;
		}

		if (V_strnicmp(key.c_str(), partialArg, partialArgLength) == 0)
		{
			V_snprintf(commands[count++], COMMAND_COMPLETION_ITEM_LENGTH, "%s \"%s\"", cmd, key.c_str());
		}
	}

	return count;
}

CON_COMMAND_F(sm_recast_generate, "Does a full build of the navigation mesh for the current map.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	CRCNavmeshManager::Get()->BeginGeneration();
}

CON_COMMAND_F(sm_recast_draw_trimesh, "Draws the map trimesh.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	float duration = 1.0f;

	if (args.ArgC() > 1)
	{
		duration = atof(args[1]);
		duration = std::max(duration, NDEBUG_PERSIST_FOR_ONE_TICK);
	}

	CRCNavmeshManager::Get()->DrawTriMesh(duration);
}

CON_COMMAND_F(sm_recast_draw_mesh_once, "Draws the nav mesh one.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	float duration = 1.0f;

	if (args.ArgC() > 1)
	{
		duration = atof(args[1]);
		duration = std::max(duration, NDEBUG_PERSIST_FOR_ONE_TICK);
	}

	CRCNavmeshManager::Get()->DrawNavMeshOnce(duration);
}


CON_COMMAND_F(sm_recast_reset, "Destroys and reset the nav mesh.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	CRCNavmeshManager::Get()->Reset();
}

CON_COMMAND_F_COMPLETION(sm_recast_select_navmesh, "Selects a nav mesh to edit.", FCVAR_CHEAT | FCVAR_GAMEDLL, CRCNavmeshManager::ConCommandAutoComplete_NavMeshNames)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		META_CONPRINT("[SM] Usage: sm_recast_select_navmesh <nav mesh name>\n");
		return;
	}

	std::string arg1(args[1]);
	CRCNavmeshManager::Get()->EditSelectNavMesh(arg1);

	if (arg1.empty())
	{
		return;
	}

	auto selected = CRCNavmeshManager::Get()->GetSelectedNavMesh();

	if (selected == nullptr)
	{
		META_CONPRINTF("Error: no nav mesh named \"%s\"! \n", arg1.c_str());
	}
	else
	{
		META_CONPRINTF("Selected nav mesh: %s \n", arg1.c_str());
	}
}
