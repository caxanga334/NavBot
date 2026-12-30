//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//
// NavMesh.cpp
// Implementation of Navigation Mesh interface
// Author: Michael S. Booth, 2003-2004

#include NAVBOT_PCH_FILE
#include "extension.h"
#include <manager.h>
#include <mods/basemod.h>
#include <util/helpers.h>
#include <util/librandom.h>
#include <sdkports/debugoverlay_shared.h>
#include <sdkports/sdk_traces.h>
#include <entities/baseentity.h>
#include <ports/rcbot2_waypoint.h>

#if SOURCE_ENGINE <= SE_DARKMESSIAH
#include <sdkports/sdk_convarref_ep1.h>
#endif

#include "nav_mesh.h"
#include "nav_trace.h"
#include "nav_area.h"
#include "nav_node.h"
#include "nav_waypoint.h"
#include "nav_volume.h"
#include "nav_elevator.h"
#include "nav_place_loader.h"
#include "nav_prereq.h"
#include "nav_blocker.h"
#include "nav_blocker_door.h"
#include "nav_blocker_func_breakable.h"
#include "nav_blocker_func_brush.h"
#include "nav_pathcost_mod.h"
#include "nav_pathfind.h"
#include <utlbuffer.h>
#include <utlhash.h>
#include <generichash.h>
// #include <fmtstr.h>

#ifdef EXT_VPROF_ENABLED
#include <tier0/vprof.h>
#endif // EXT_VPROF_ENABLED

static inline void DrawLine(const Vector& from, const Vector& to, const float duration, const int red, const int green, const int blue)
{
	debugoverlay->AddLineOverlay(from, to, red, green, blue, true, NDEBUG_PERSIST_FOR_ONE_TICK);
}

/**
 * The singleton for accessing the navigation mesh
 */
extern CNavMesh *TheNavMesh;

ConVar sm_nav_edit( "sm_nav_edit", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Set to one to interactively edit the Navigation Mesh. Set to zero to leave edit mode." );
// ConVar sm_nav_show_approach_points( "sm_nav_show_approach_points", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Show Approach Points in the Navigation Mesh." );
ConVar sm_nav_show_danger( "sm_nav_show_danger", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Show current 'danger' levels." );
#ifdef NAVMESH_REMOVED_FEATURES
ConVar sm_nav_show_player_counts("sm_nav_show_player_counts", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Show current player counts in each area.");
ConVar sm_nav_show_func_nav_avoid("sm_nav_show_func_nav_avoid", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Show areas of designer-placed bot avoidance due to func_nav_avoid entities");
ConVar sm_nav_show_func_nav_prefer("sm_nav_show_func_nav_prefer", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Show areas of designer-placed bot preference due to func_nav_prefer entities");
ConVar sm_nav_show_func_nav_prerequisite("sm_nav_show_func_nav_prerequisite", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Show areas of designer-placed bot preference due to func_nav_prerequisite entities");
ConVar sm_nav_max_vis_delta_list_length("sm_nav_max_vis_delta_list_length", "64", FCVAR_CHEAT);
#endif // NAVMESH_REMOVED_FEATURES
ConVar sm_nav_solid_func_brush("sm_nav_solid_func_brush", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "If enabled, func_brush entities are always considered solid for nav mesh generation/editing.");


// extern ConVar sm_nav_show_potentially_visible;
extern NavAreaVector TheNavAreas;
#ifdef STAGING_ONLY
int g_DebugPathfindCounter = 0;
#endif


bool NavAttributeClearer::operator() ( CNavArea *area )
{
	area->SetAttributes( area->GetAttributes() & (~m_attribute) );

	return true;
}

bool NavAttributeSetter::operator() ( CNavArea *area )
{
	area->SetAttributes( area->GetAttributes() | m_attribute );

	return true;
}

/*
template<typename Functor>
bool ForEachActor(Functor &func) {
	// iterate all non-bot players
	for (int i = 1; i <= gpGlobals->maxClients; ++i) {
		edict_t* ent = gamehelpers->EdictOfIndex(i);
		if (ent == nullptr) {
			continue;
		}
		IPlayerInfo* player = playerinfomanager->GetPlayerInfo(ent);
		if (player == NULL || !player->IsPlayer() || !player->IsConnected())
			continue;
#ifdef NEXT_BOT
		// skip bots - ForEachCombatCharacter will catch them
		INextBot *bot = player->MyNextBotPointer();
		if ( bot )
		{
			continue;
		}
#endif // NEXT_BOT
		if (!func(ent)) {
			return false;
		}
	}

#ifdef NEXT_BOT
	// iterate all NextBots
	return TheNextBots().ForEachCombatCharacter( func );
#else
	return true;
#endif // NEXT_BOT
}

template bool ForEachActor(EditDestroyNotification&);
template bool ForEachActor(ForgetArea&);
*/

//--------------------------------------------------------------------------------------------------------------
CNavMesh::CNavMesh( void )
{
	m_gridCellSize = 300.0f;
	m_editMode = NORMAL;
	m_bQuitWhenFinished = false;
	m_noAutoBreakables = false;
	m_hostThreadModeRestoreValue = 0;
	// m_placeCount = 0;
	// m_placeName = NULL;
	RestartUpdateTimers();
	m_linkorigin = vec3_origin;
	m_placeMap.reserve(512);
	m_waypoints.reserve(128);
	m_volumes.reserve(8);
	m_elevators.reserve(8);
	m_prerequisites.reserve(8);
	m_walkableSeeds.reserve(256);
	m_seedIdx = 0U;
	m_selectedWaypoint = nullptr;
	m_selectedVolume = nullptr;
	m_selectedElevator = nullptr;
	m_selectedPrerequisite = nullptr;
	m_lastLoadResult = NavErrorType::MAX_NAV_ERROR_TYPES;
	m_generationTraceMask = MASK_PLAYERSOLID_BRUSHONLY;
		
	Reset();

	ListenForGameEvent("round_start");

	// Default walkable entities for generation
	AddWalkableEntity("info_player_start");
	AddWalkableEntity("info_player_teamspawn");
	AddWalkableEntity("info_player_deathmatch");

	CNavMesh::SetupGenerationHullSize();
}

//--------------------------------------------------------------------------------------------------------------
CNavMesh::~CNavMesh()
{
	m_entityAvoidanceObstacles.clear();
	m_avoidanceObstacleAreas.clear();
	m_avoidanceObstacles.clear();
}

bool CNavMesh::IsEditing()
{
	return sm_nav_edit.GetBool();
}

void CNavMesh::InitializeGameData(SourceMod::IGameConfig* cfgnavbot)
{
	// Load walkable entities from gamedata

	const char* buffer = cfgnavbot->GetKeyValue("NavGenerationWalkableEnts");

	if (buffer)
	{
		std::string szValue(buffer);
		std::stringstream stream(szValue);
		std::string token;

		while (std::getline(stream, token, ','))
		{
			AddWalkableEntity(token.c_str(), false);
		}
	}

	buffer = cfgnavbot->GetKeyValue("NavGenerationWalkableEntsCenter");

	if (buffer)
	{
		std::string szValue(buffer);
		std::stringstream stream(szValue);
		std::string token;

		while (std::getline(stream, token, ','))
		{
			AddWalkableEntity(token.c_str(), true);
		}
	}

	buffer = cfgnavbot->GetKeyValue("NavGenerationWalkableNamedEnts");

	if (buffer)
	{
		std::string szValue(buffer);
		std::stringstream stream(szValue);
		std::string token;

		while (std::getline(stream, token, ','))
		{
			AddWalkableNamedEntity(token.c_str(), false);
		}
	}

	buffer = cfgnavbot->GetKeyValue("NavGenerationWalkableNamedEntsCenter");

	if (buffer)
	{
		std::string szValue(buffer);
		std::stringstream stream(szValue);
		std::string token;

		while (std::getline(stream, token, ','))
		{
			AddWalkableNamedEntity(token.c_str(), true);
		}
	}

	buffer = cfgnavbot->GetKeyValue("NavGen_StepSize");

	if (buffer) { navgenparams->generation_step_size = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_JumpHeight");

	if (buffer) { navgenparams->jump_height = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_JumpCrouchHeight");

	if (buffer) { navgenparams->jump_crouch_height = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_StepHeight");

	if (buffer) { navgenparams->step_height = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_DeathDropHeight");

	if (buffer) { navgenparams->death_drop = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_ClimbUpHeight");

	if (buffer) { navgenparams->climb_up_height = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_HalfHumanWidth");

	if (buffer) { navgenparams->half_human_width = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_HumanHeight");

	if (buffer)
	{
		float temp = atof(buffer);
		navgenparams->human_height = temp;
		navgenparams->half_human_height = temp * 0.5f;
	}

	buffer = cfgnavbot->GetKeyValue("NavGen_HumanCrouchHeight");

	if (buffer) { navgenparams->human_crouch_height = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_HumanEyeHeight");

	if (buffer) { navgenparams->human_eye_height = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_HumanCrouchEyeHeight");

	if (buffer) { navgenparams->human_crouch_eye_height = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavGen_MaxJumpOverGapLength");

	if (buffer) { navgenparams->max_jump_over_gap = atof(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavMesh_NoBreakableAutoBlockers");

	if (buffer) { m_noAutoBreakables = UtilHelpers::StringToBoolean(buffer); }

	buffer = cfgnavbot->GetKeyValue("NavImport_MaxTeamsConst");

	if (buffer) { CNavMesh::s_NavImportMaxTeams = std::stoi(buffer); }
}

bool CNavMesh::IsEntityWalkable(CBaseEntity* pEntity, unsigned int flags)
{
	if (IsEntityInTheForcedSolidList(pEntity))
	{
		return false; // this specific entity was overriden to be solid
	}

	entities::HBaseEntity be(pEntity);

	if (UtilHelpers::FClassnameIs(pEntity, "worldspawn"))
		return false;

	if (UtilHelpers::FClassnameIs(pEntity, "player"))
		return false;

	// if we hit a door, assume its walkable because it will open when we touch it
	if (UtilHelpers::FClassnameIs(pEntity, "func_door*"))
	{
#ifdef PROBLEMATIC	// cp_dustbowl doors dont open by touch - they use surrounding triggers
		if (!entity->HasSpawnFlags(SF_DOOR_PTOUCH))
		{
			// this door is not opened by touching it, if it is closed, the area is blocked
			CBaseDoor* door = (CBaseDoor*)entity;
			return door->m_toggle_state == TS_AT_TOP;
		}
#endif // _DEBUG

		return (flags & WALK_THRU_FUNC_DOORS) ? true : false;
	}

	if (UtilHelpers::FClassnameIs(pEntity, "prop_door*"))
	{
		return (flags & WALK_THRU_PROP_DOORS) ? true : false;
	}

	// if we hit a clip brush, ignore it if it is not BRUSHSOLID_ALWAYS
	if (UtilHelpers::FClassnameIs(pEntity, "func_brush"))
	{
		entities::HFuncBrush brush(pEntity);

		switch (brush.GetSolidity())
		{
		case entities::HFuncBrush::BrushSolidities_e::BRUSHSOLID_ALWAYS:
			return false;
		case entities::HFuncBrush::BrushSolidities_e::BRUSHSOLID_NEVER:
			return true;
		case entities::HFuncBrush::BrushSolidities_e::BRUSHSOLID_TOGGLE:
		default:
		{
			if (sm_nav_solid_func_brush.GetBool())
			{
				return false; // forced to be always solid
			}

			return (flags & WALK_THRU_TOGGLE_BRUSHES) ? true : false;
		}
		}
	}

	// if we hit a breakable object, assume its walkable because we will shoot it when we touch it
	if (UtilHelpers::FClassnameIs(pEntity, "func_breakable") && be.GetHealth() > 0 && be.GetTakeDamage() == DAMAGE_YES)
		return (flags & WALK_THRU_BREAKABLES) ? true : false;

	if (UtilHelpers::FClassnameIs(pEntity, "func_breakable_surf") && be.GetTakeDamage() == DAMAGE_YES)
		return (flags & WALK_THRU_BREAKABLES) ? true : false;

	if (UtilHelpers::FClassnameIs(pEntity, "func_playerinfected_clip") == true)
		return true;

	

#if SOURCE_ENGINE >= SE_ORANGEBOX
	ConVarRef solidprops("sm_nav_solid_props", false);

	if (solidprops.GetBool() && UtilHelpers::FClassnameIs(pEntity, "prop_*"))
		return false; // Original valve code returns true here but returning true makes things non solid. This might be a bug in the original code.
#else
	extern ConVar sm_nav_solid_props;

	if (sm_nav_solid_props.GetBool() && UtilHelpers::FClassnameIs(pEntity, "prop_*"))
		return false;
#endif // SOURCE_ENGINE >= SE_ORANGEBOX

	return false;
}

bool CNavMesh::IsEntitySolidForTransientAreas(CBaseEntity* pEntity) const
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CNavMesh::IsEntitySolidForTransientAreas", "NavBot");
#endif // EXT_VPROF_ENABLED

	using namespace std::literals::string_view_literals;

	// Classname patterns of entities that should always be solid for transient areas.
	constexpr std::array always_solid_patterns = {
		"func_brush"sv,
		"func_door"sv,
		"func_door_rotating"sv,
		"prop_dynamic*"sv,
		"prop_static"sv,
		"func_wall_toggle"sv,
		"func_movelinear"sv,
		"func_train"sv,
		"func_tracktrain"sv,
		/* These may be created by certain models when used in prop_dynamics. They hold the actual collision for the model. */
		"phys_bone_follower"sv,
	};

	for (auto& pattern : always_solid_patterns)
	{
		if (UtilHelpers::FClassnameIs(pEntity, pattern.data()))
		{
			return true;
		}
	}

	if (UtilHelpers::FClassnameIs(pEntity, "func_breakable"))
	{
		entities::HBaseEntity be(pEntity);

		// Doesn't take damage, blocks
		if (be.GetTakeDamage() == DAMAGE_NO)
		{
			return true;
		}

		// Too much health, blocks
		if (be.GetHealth() > 1000)
		{
			return true;
		}
	}

	if (UtilHelpers::FClassnameIs(pEntity, "func_physbox"))
	{
		int takedamage = DAMAGE_YES;
		entprops->GetEntProp(pEntity, Prop_Data, "m_takedamage", takedamage);

		// physbox entities that can't be damaged blocks areas
		if (takedamage == DAMAGE_EVENTS_ONLY || takedamage == DAMAGE_NO)
		{
			return true;
		}
	}

	return false;
}

void CNavMesh::Precache()
{
}

void CNavMesh::OnMapStart()
{
	// reset mask to default on map load
	m_generationTraceMask = MASK_PLAYERSOLID_BRUSHONLY;
	DoLoad();

	// Sourcemod's OnMapStart is called on a ServerActivate hook
	OnServerActivate(); // this isn't called anywhere else so just call it here
}

void CNavMesh::OnMapEnd()
{
	m_recomputeInternalDataTimer.Invalidate();
}

void CNavMesh::OnReloaded()
{
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Reset the Navigation Mesh to initial values
 */
void CNavMesh::Reset( void )
{
	DestroyNavigationMesh();

	m_generationMode = GENERATE_NONE;
	m_currentNode = nullptr;
	ClearWalkableSeeds();

	m_isAnalyzed = false;
	m_isOutOfDate = false;
	m_isEditing = false;
	m_navPlace = UNDEFINED_PLACE;
	m_markedArea = nullptr;
	m_selectedArea = nullptr;
	m_bQuitWhenFinished = false;
	m_isInDangerousState = false;

	m_editMode = NORMAL;

	m_lastSelectedArea = nullptr;
	m_isPlacePainting = false;

	m_climbableSurface = false;
	m_markedLadder = nullptr;
	m_selectedLadder = nullptr;

	m_updateBlockedAreasTimer.Invalidate();

	ClearWalkableSeeds();
	m_authorinfo.ClearAndShrink();
	RemoveAllEntitiesFromForcedSolidList();
}


//--------------------------------------------------------------------------------------------------------------
CNavArea *CNavMesh::GetMarkedArea( void ) const
{
	if ( m_markedArea )
	{
		return m_markedArea;
	}

	if ( m_selectedSet.Count() == 1 )
	{
		return m_selectedSet[0];
	}

	return NULL;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Free all resources of the mesh and reset it to empty state
 */
void CNavMesh::DestroyNavigationMesh( bool incremental )
{
	// these needs the nav area pointers to still be valid since some of them notify their destruction via the destructor
	m_selectedWaypoint = nullptr;
	m_selectedVolume = nullptr;
	m_selectedElevator = nullptr;
	m_selectedPrerequisite = nullptr;

	if (!incremental)
	{
		m_waypoints.clear();
		m_volumes.clear();
		m_elevators.clear();
		m_prerequisites.clear();
		DestroyAllNavBlockers();
		m_navcostmods.clear();
		m_entityAvoidanceObstacles.clear();
		m_avoidanceObstacles.clear();
	}

	m_blockedAreas.RemoveAll();
	m_avoidanceObstacleAreas.clear();
	m_transientAreas.clear();
	m_recomputeDataReason = RecomputeInternalDataReason::RECOMPUTEREASON_RESET;
	m_recomputeInternalDataTimer.Invalidate();

	if ( !incremental )
	{
		// destroy all areas
		CNavArea::m_isReset = true;

		// tell players to forget about the areas
		/*
		FOR_EACH_VEC( TheNavAreas, it )
		{
			EditDestroyNotification notification( TheNavAreas[it] );
			ForEachActor( notification );
		}
		*/

		// remove each element of the list and delete them
		FOR_EACH_VEC( TheNavAreas, it )
		{
			DestroyArea( TheNavAreas[ it ] );
		}

		TheNavAreas.RemoveAll();

		CNavArea::m_isReset = false;


		// destroy ladder representations
		DestroyLadders();
	}
	else
	{
		FOR_EACH_VEC( TheNavAreas, it )
		{
			TheNavAreas[ it ]->ResetNodes();
		}
	}

	// destroy all hiding spots
	DestroyHidingSpots();

	// destroy navigation nodes created during map generation
	CNavNode::CleanupGeneration();

	if ( !incremental )
	{
		// destroy the grid
		m_grid.RemoveAll();
		m_gridSizeX = 0;
		m_gridSizeY = 0;
	}

	// clear the hash table
	for( int i=0; i<HASH_TABLE_SIZE; ++i )
	{
		m_hashTable[i] = NULL;
	}

	if ( !incremental )
	{
		m_areaCount = 0;
		// Reset the next area and ladder IDs to 1
		CompressAllIDs();
		m_isLoaded = false;
	}

	SetEditMode( NORMAL );

	m_markedArea = NULL;
	m_selectedArea = NULL;
	m_lastSelectedArea = NULL;
	m_climbableSurface = false;
	m_markedLadder = NULL;
	m_selectedLadder = NULL;

	extmanager->GetMod()->OnNavMeshDestroyed();

#ifndef NO_SOURCEPAWN_API
	extmanager->SMAPI_OnNavMeshDestroyed();
#endif // !NO_SOURCEPAWN_API
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked on each game frame
 */
void CNavMesh::Update( void )
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("[NavBot] CNavMesh::Update", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (IsGenerating())
	{
		UpdateGeneration( 0.03f );
		return; // don't bother trying to draw stuff while we're generating
	}

	// Test all of the areas for blocked status
	if ( m_updateBlockedAreasTimer.HasStarted() && m_updateBlockedAreasTimer.IsElapsed() )
	{
		TestAllAreasForBlockedStatus();
		m_updateBlockedAreasTimer.Start(2.0f);
	}

	UpdateBlockedAreas();
	UpdateAvoidanceObstacles();
	UpdateAvoidanceObstacleAreas();
	UpdateNavBlockers();
	UpdateNavPathCostModifiers();

	if (m_recomputeInternalDataTimer.HasStarted() && m_recomputeInternalDataTimer.IsElapsed())
	{
		ComputeInternalData();
		m_recomputeInternalDataTimer.Invalidate();
	}

	if (sm_nav_edit.GetBool())
	{
		if (m_isEditing == false)
		{
			OnEditModeStart();
			m_isEditing = true;
		}

		DrawEditMode();

		if (sm_nav_waypoint_edit.GetBool())
		{
			DrawWaypoints();
		}

		if (sm_nav_volume_edit.GetBool())
		{
			DrawVolumes();
		}

		if (sm_nav_elevator_edit.GetBool())
		{
			DrawElevators();
		}

		if (sm_nav_prerequisite_edit.GetBool())
		{
			DrawPrerequisites();
		}
	}
	else
	{
		if (m_isEditing)
		{
			OnEditModeEnd();
			m_isEditing = false;
		}
	}

	if (sm_nav_show_danger.GetBool())
	{
		DrawDanger();
	}

#ifdef NAVMESH_REMOVED_FEATURES
	if (sm_nav_show_player_counts.GetBool())
	{
		DrawPlayerCounts();
	}

	if (sm_nav_show_func_nav_avoid.GetBool())
	{
		DrawFuncNavAvoid();
	}

	if (sm_nav_show_func_nav_prefer.GetBool())
	{
		DrawFuncNavPrefer();
	}
#endif // NAVMESH_REMOVED_FEATURES

	{
		FOR_EACH_VEC(TheNavAreas, it)
		{
			CNavArea* area = TheNavAreas[it];

			area->OnFrame();

			if (m_invokeAreaUpdateTimer.IsElapsed())
			{
				area->OnUpdate();
			}
		}

		if (m_invokeAreaUpdateTimer.IsElapsed())
		{
			m_invokeAreaUpdateTimer.Start(NAV_AREA_UPDATE_INTERVAL);
		}
	}

	if (m_invokeWaypointUpdateTimer.IsElapsed())
	{
		m_invokeWaypointUpdateTimer.Start(CWaypoint::UPDATE_INTERVAL);

		std::for_each(m_waypoints.begin(), m_waypoints.end(), [](const std::pair<WaypointID, std::shared_ptr<CWaypoint>>& object) {
			object.second->Update();
		});
	}

	if (m_invokeVolumeUpdateTimer.IsElapsed())
	{
		m_invokeVolumeUpdateTimer.Start(CNavVolume::UPDATE_INTERVAL);

		std::for_each(m_volumes.begin(), m_volumes.end(), [](const std::pair<unsigned int, std::shared_ptr<CNavVolume>>& object) {
			object.second->Update();
		});
	}

	if (m_invokeElevatorUpdateTimer.IsElapsed())
	{
		m_invokeElevatorUpdateTimer.Start(CNavElevator::UPDATE_INTERVAL);

		std::for_each(m_elevators.begin(), m_elevators.end(), [](const std::pair<unsigned int, std::shared_ptr<CNavElevator>>& object) {
			object.second->Update();
		});
	}

	if (m_invokePrereqUpdateTimer.IsElapsed())
	{
		m_invokePrereqUpdateTimer.Start(CNavPrerequisite::UPDATE_INTERVAL);

		std::for_each(m_prerequisites.begin(), m_prerequisites.end(), [](const std::pair<unsigned int, std::shared_ptr<CNavPrerequisite>>& object) {
			object.second->Update();
		});
	}

	// draw any walkable seeds that have been marked
	for (const WalkableSeedSpot& spot : m_walkableSeeds)
	{
		const float height = 50.0f;
		const float width = 25.0f;
		DrawLine( spot.pos, spot.pos + height * spot.normal, 3, 255, 0, 255 ); 
		DrawLine( spot.pos + Vector( width, 0, 0 ), spot.pos + height * spot.normal, 3, 255, 0, 255 ); 
		DrawLine( spot.pos + Vector( -width, 0, 0 ), spot.pos + height * spot.normal, 3, 255, 0, 255 ); 
		DrawLine( spot.pos + Vector( 0, width, 0 ), spot.pos + height * spot.normal, 3, 255, 0, 255 ); 
		DrawLine( spot.pos + Vector( 0, -width, 0 ), spot.pos + height * spot.normal, 3, 255, 0, 255 ); 
	}
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Check all nav areas inside the breakable's extent to see if players would now fall through
 */
class CheckAreasOverlappingBreakable
{
public:
	CheckAreasOverlappingBreakable( edict_t *breakable )
	{
		m_breakable = breakable;
		ICollideable *collideable = breakable->GetCollideable();
		collideable->WorldSpaceSurroundingBounds( &m_breakableExtent.lo, &m_breakableExtent.hi );

		const float expand = 10.0f;
		m_breakableExtent.lo += Vector( -expand, -expand, -expand );
		m_breakableExtent.hi += Vector(  expand,  expand,  expand );
	}

	bool operator() ( CNavArea *area )
	{
		if ( area->IsOverlapping( m_breakableExtent ) )
		{
			// area overlaps the breakable
			area->CheckFloor( m_breakable );
		}

		return true;
	}

private:
	Extent m_breakableExtent;
	edict_t *m_breakable;
};


//--------------------------------------------------------------------------------------------------------------
class NavRoundRestart
{
public:
	bool operator()( CNavArea *area )
	{
		area->OnRoundRestart();
		return true;
	}

	bool operator()( CNavLadder *ladder )
	{
		ladder->OnRoundRestart();
		return true;
	}
};


//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked when the round restarts
 */

void CNavMesh::FireGameEvent(IGameEvent* event)
{
	// For some reason the engine accepts null events
	if (event == nullptr)
		return;

	auto name = event->GetName();

	if (strncmp(name, "round_start", 11) == 0)
	{
		OnRoundRestart();
		PropagateOnRoundRestart();
	}
}

#if SOURCE_ENGINE >= SE_LEFT4DEAD
int CNavMesh::GetEventDebugID(void)
{
	return EVENT_DEBUG_ID_INIT;
}
#endif // SOURCE_ENGINE >= SE_LEFT4DEAD


//--------------------------------------------------------------------------------------------------------------
/**
 * Allocate the grid and define its extents
 */
void CNavMesh::AllocateGrid( float minX, float maxX, float minY, float maxY )
{
	m_grid.RemoveAll();

	m_minX = minX;
	m_minY = minY;

	m_gridSizeX = (int)((maxX - minX) / m_gridCellSize) + 1;
	m_gridSizeY = (int)((maxY - minY) / m_gridCellSize) + 1;

	m_grid.SetCount( m_gridSizeX * m_gridSizeY );
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Add an area to the mesh
 */
void CNavMesh::AddNavArea( CNavArea *area )
{
	if ( !m_grid.Count() )
	{
		// If we somehow have no grid (manually creating a nav area without loading or generating a mesh), don't crash
		AllocateGrid( 0, 0, 0, 0 );
	}

	// add to grid
	int loX = WorldToGridX( area->GetCorner( NORTH_WEST ).x );
	int loY = WorldToGridY( area->GetCorner( NORTH_WEST ).y );
	int hiX = WorldToGridX( area->GetCorner( SOUTH_EAST ).x );
	int hiY = WorldToGridY( area->GetCorner( SOUTH_EAST ).y );

	for( int y = loY; y <= hiY; ++y )
	{
		for( int x = loX; x <= hiX; ++x )
		{
			m_grid[ x + y*m_gridSizeX ].AddToTail( const_cast<CNavArea *>( area ) );
		}
	}

	// add to hash table
	int key = ComputeHashKey( area->GetID() );

	if (m_hashTable[key])
	{
		// add to head of list in this slot
		area->m_prevHash = nullptr;
		area->m_nextHash = m_hashTable[key];
		m_hashTable[key]->m_prevHash = area;
		m_hashTable[key] = area;
	}
	else
	{
		// first entry in this slot
		m_hashTable[key] = area;
		area->m_nextHash = nullptr;
		area->m_prevHash = nullptr;
	}

	if ( area->GetAttributes() & NAV_MESH_TRANSIENT )
	{
		m_transientAreas.push_back(area);
	}

	++m_areaCount;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Remove an area from the mesh
 */
void CNavMesh::RemoveNavArea( CNavArea *area )
{
	// add to grid
	int loX = WorldToGridX( area->GetCorner( NORTH_WEST ).x );
	int loY = WorldToGridY( area->GetCorner( NORTH_WEST ).y );
	int hiX = WorldToGridX( area->GetCorner( SOUTH_EAST ).x );
	int hiY = WorldToGridY( area->GetCorner( SOUTH_EAST ).y );

	for( int y = loY; y <= hiY; ++y )
	{
		for( int x = loX; x <= hiX; ++x )
		{
			m_grid[ x + y*m_gridSizeX ].FindAndRemove( area );
		}
	}

	// remove from hash table
	int key = ComputeHashKey( area->GetID() );

	if (area->m_prevHash)
	{
		area->m_prevHash->m_nextHash = area->m_nextHash;
	}
	else
	{
		// area was at start of list
		m_hashTable[key] = area->m_nextHash;

		if (m_hashTable[key])
		{
			m_hashTable[key]->m_prevHash = NULL;
		}
	}

	if (area->m_nextHash)
	{
		area->m_nextHash->m_prevHash = area->m_prevHash;
	}

	if ( area->GetAttributes() & NAV_MESH_TRANSIENT )
	{
		BuildTransientAreaList();
	}

	OnAvoidanceObstacleLeftArea(area);
	m_blockedAreas.FindAndRemove( area );

	--m_areaCount;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked when server loads a new map
 */
void CNavMesh::OnServerActivate( void )
{
	FOR_EACH_VEC( TheNavAreas, pit )
	{
		CNavArea *area = TheNavAreas[ pit ];
		area->OnServerActivate();
	}

	BuildTransientAreaList();

	// Some mods may not have round start events, call this at least once on every new map load
	OnRoundRestart();
	PropagateOnRoundRestart();
}

#ifdef NEXT_BOT

//--------------------------------------------------------------------------------------------------------------
class CRegisterPrerequisite
{
public:
	CRegisterPrerequisite( CFuncNavPrerequisite *prereq )
	{
		m_prereq = prereq;
	}

	bool operator() ( CNavArea *area )
	{
		area->AddPrerequisite( m_prereq );
		return true;
	}

	CFuncNavPrerequisite *m_prereq;
};

#endif

//--------------------------------------------------------------------------------------------------------------
/**
* Test all areas for blocked status
*/
void CNavMesh::TestAllAreasForBlockedStatus( void )
{
	FOR_EACH_VEC( TheNavAreas, pit )
	{
		CNavArea *area = TheNavAreas[ pit ];
		area->UpdateBlocked( true );
	}
}

void CNavMesh::RestartUpdateTimers()
{
	m_updateBlockedAreasTimer.Start(1.0f);
	m_invokeAreaUpdateTimer.Start(NAV_AREA_UPDATE_INTERVAL);
	m_invokeWaypointUpdateTimer.Start(CWaypoint::UPDATE_INTERVAL);
	m_invokeVolumeUpdateTimer.Start(CNavVolume::UPDATE_INTERVAL);
	m_invokeElevatorUpdateTimer.Start(CNavElevator::UPDATE_INTERVAL);
	m_invokePrereqUpdateTimer.Start(CNavPrerequisite::UPDATE_INTERVAL);
	m_updateNavBlockersTimer.Start(NAV_BLOCKERS_UPDATE_INTERVAL);
	m_updateAvoidanceObstaclesTimer.Start(UPDATE_AVOIDANCE_OBSTACLES_INTERVAL);
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked when a game round restarts
 */
void CNavMesh::OnRoundRestart( void )
{
#ifdef EXT_DEBUG
	META_CONPRINT("CNavMesh::OnRoundRestart\n");
#endif // EXT_DEBUG

	RestartUpdateTimers();
	RemoveAllEntitiesFromForcedSolidList(); // entities are deleted and re-created between rounds, clear the list
	ScheduleRecomputationOfInternalData(CNavMesh::RecomputeInternalDataReason::RECOMPUTEREASON_RESET);
	OnRoundRestart_AvoidanceObstacles();

	// map settings is NULL if no nav mesh is loaded
	if (m_mapsettings)
	{
		m_mapsettings->OnRoundRestart();
	}

#ifdef NEXT_BOT
	FOR_EACH_VEC( TheNavAreas, pit )
	{
		CNavArea *area = TheNavAreas[ pit ];
		area->RemoveAllPrerequisites();
	}

	// attach prerequisites
	for ( int i=0; i<IFuncNavPrerequisiteAutoList::AutoList().Count(); ++i )
	{
		CFuncNavPrerequisite *prereq = static_cast< CFuncNavPrerequisite* >( IFuncNavPrerequisiteAutoList::AutoList()[i] );

		Extent prereqExtent;
		prereqExtent.Init( prereq );

		CRegisterPrerequisite apply( prereq );

		ForAllAreasOverlappingExtent( apply, prereqExtent );
	}
#endif
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked when a game round restarts, but before entities are deleted and recreated
 */
void CNavMesh::OnRoundRestartPreEntity( void )
{
}

void CNavMesh::NotifyRoundRestart()
{
	TheNavMesh->OnRoundRestart();
	TheNavMesh->PropagateOnRoundRestart();
}

void CNavMesh::PropagateOnRoundRestart()
{
#ifdef EXT_DEBUG
	Msg("CNavMesh::PropagateOnRoundRestart\n");
#endif // EXT_DEBUG

	NavRoundRestart restart;
	ForAllAreas(restart);
	ForAllLadders(restart);

	std::for_each(m_waypoints.begin(), m_waypoints.end(), [](const std::pair<WaypointID, std::shared_ptr<CWaypoint>>& object) {
		object.second->OnRoundRestart();
	});

	std::for_each(m_elevators.begin(), m_elevators.end(), [](const std::pair<WaypointID, std::shared_ptr<CNavElevator>>& object) {
		object.second->OnRoundRestart();
	});

	std::for_each(m_volumes.begin(), m_volumes.end(), [](const std::pair<WaypointID, std::shared_ptr<CNavVolume>>& object) {
		object.second->OnRoundRestart();
	});

	std::for_each(m_prerequisites.begin(), m_prerequisites.end(), [](const std::pair<WaypointID, std::shared_ptr<CNavPrerequisite>>& object) {
		object.second->OnRoundRestart();
	});

	std::for_each(m_navblockers.begin(), m_navblockers.end(), [](std::unique_ptr<INavBlocker>& blocker) {
		blocker->OnRoundRestart();
	});
}

//--------------------------------------------------------------------------------------------------------------
void CNavMesh::BuildTransientAreaList( void )
{
	m_transientAreas.clear();

	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area->GetAttributes() & NAV_MESH_TRANSIENT )
		{
			m_transientAreas.push_back(area);
		}
	}
}

void CNavMesh::UpdateAvoidanceObstacles(void)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CNavMesh::UpdateAvoidanceObstacles", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (!m_updateAvoidanceObstaclesTimer.IsElapsed()) { return; }
	m_updateAvoidanceObstaclesTimer.Start(UPDATE_AVOIDANCE_OBSTACLES_INTERVAL);

#ifdef EXT_DEBUG
	for (auto& ptr : m_avoidanceObstacles)
	{
		if (!static_cast<bool>(ptr))
		{
			smutils->LogError(myself, "NULL avoidance obstacle instance!");
		}
	}
#endif // EXT_DEBUG

	// remove invalid instances
	{
		auto it = std::remove_if(std::begin(m_avoidanceObstacles), std::end(m_avoidanceObstacles), [](const std::unique_ptr<INavAvoidanceObstacle>& obj) {
			return !obj->IsValid();
		});
		m_avoidanceObstacles.erase(it, m_avoidanceObstacles.end());
	}

	std::for_each(std::begin(m_avoidanceObstacles), std::end(m_avoidanceObstacles), [](const std::unique_ptr<INavAvoidanceObstacle>& obj) {
		obj->Update();
	});
}

//--------------------------------------------------------------------------------------------------------------
void CNavMesh::GridToWorld( int gridX, int gridY, Vector *pos ) const
{
	gridX = clamp( gridX, 0, m_gridSizeX-1 );
	gridY = clamp( gridY, 0, m_gridSizeY-1 );

	pos->x = m_minX + gridX * m_gridCellSize;
	pos->y = m_minY + gridY * m_gridCellSize;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Given a position, return the nav area that IsOverlapping and is *immediately* beneath it
 */
CNavArea *CNavMesh::GetNavArea( const Vector &pos, float beneathLimit ) const
{
	if ( !m_grid.Count() )
		return NULL;

	// get list in cell that contains position
	int x = WorldToGridX( pos.x );
	int y = WorldToGridY( pos.y );
	NavAreaVector *areaVector = &m_grid[ x + y*m_gridSizeX ];

	// search cell list to find correct area
	CNavArea *use = NULL;
	float useZ = -99999999.9f;
	Vector testPos = pos + Vector( 0, 0, 5 );

	FOR_EACH_VEC( (*areaVector), it )
	{
		CNavArea *area = (*areaVector)[ it ];

		// check if position is within 2D boundaries of this area
		if (area->IsOverlapping( testPos ))
		{
			// project position onto area to get Z
			float z = area->GetZ( testPos );

			// don't use area  above us
			if (z <= testPos.z
			// don't use area is too far below us
					&& z >= pos.z - beneathLimit
					// if area is higher than the one we have, use this instead
					&& z > useZ)
			{
				use = area;
				useZ = z;
			}
		}
	}

	return use;
}

CNavArea* CNavMesh::GetNavArea(const Vector& pos, const CNavArea* ignore, const float beneathLimit) const
{
	if (m_grid.Count() <= 0)
		return nullptr;

	// get list in cell that contains position
	int x = WorldToGridX(pos.x);
	int y = WorldToGridY(pos.y);
	NavAreaVector* areaVector = &m_grid[x + y * m_gridSizeX];

	// search cell list to find correct area
	CNavArea* use = nullptr;
	float useZ = -99999999.9f;
	Vector testPos = pos + Vector(0, 0, 5);

	FOR_EACH_VEC((*areaVector), it)
	{
		CNavArea* area = (*areaVector)[it];

		if (area == ignore)
		{
			continue;
		}

		// check if position is within 2D boundaries of this area
		if (area->IsOverlapping(testPos))
		{
			// project position onto area to get Z
			float z = area->GetZ(testPos);

			// don't use area  above us
			if (z <= testPos.z
				// don't use area is too far below us
				&& z >= pos.z - beneathLimit
				// if area is higher than the one we have, use this instead
				&& z > useZ)
			{
				use = area;
				useZ = z;
			}
		}
	}

	return use;
}

//----------------------------------------------------------------------------
// Given a position, return the nav area that IsOverlapping and is *immediately* beneath it
//----------------------------------------------------------------------------
CNavArea *CNavMesh::GetNavArea( edict_t *pEntity, int nFlags, float flBeneathLimit ) const
{
	if ( !m_grid.Count() )
		return NULL;

	IPlayerInfo *pBCC = playerinfomanager->GetPlayerInfo(pEntity);
	Vector testPos = pEntity->GetCollideable()->GetCollisionOrigin();

	float flStepHeight = 1e-3;
	bool isPlayer = UtilHelpers::IsPlayerIndex(gamehelpers->IndexOfEdict(pEntity));

	if ( isPlayer )
	{
		/**
		 * TODO
		// Check if we're still in the last area
		CNavArea *pLastNavArea = pBCC->GetLastKnownArea();
		if ( pLastNavArea && pLastNavArea->IsOverlapping( testPos ) )
		{
			float flZ = pLastNavArea->GetZ( testPos );
			if ( ( flZ <= testPos.z + navgenparams->step_height ) && ( flZ >= testPos.z - navgenparams->step_height ) )
				return pLastNavArea;
		}
		 */
		flStepHeight = navgenparams->step_height;
	}

	// get list in cell that contains position
	int x = WorldToGridX( testPos.x );
	int y = WorldToGridY( testPos.y );
	NavAreaVector *areaVector = &m_grid[ x + y*m_gridSizeX ];

	// search cell list to find correct area
	CNavArea *use = NULL;
	float useZ = -99999999.9f;

	bool bSkipBlockedAreas = ( ( nFlags & GETNAVAREA_ALLOW_BLOCKED_AREAS ) == 0 );
	FOR_EACH_VEC( (*areaVector), it )
	{
		CNavArea *pArea = (*areaVector)[ it ];

		// check if position is within 2D boundaries of this area
		if ( !pArea->IsOverlapping( testPos )
		// don't consider blocked areas
				|| ( bSkipBlockedAreas && isPlayer
						&& pArea->IsBlocked( pBCC->GetTeamIndex() ) ))
			continue;

		// project position onto area to get Z
		float z = pArea->GetZ( testPos );

		// if area is above us, skip it
		if ( z > testPos.z + flStepHeight
		// if area is too far below us, skip it
				|| z < testPos.z - flBeneathLimit
		// if area is lower than the one we have, skip it
				|| z <= useZ )
			continue;

		use = pArea;
		useZ = z;
	}

	// Check LOS if necessary
	if ( use && ( nFlags & GETNAVAREA_CHECK_LOS ) && ( useZ < testPos.z - flStepHeight ) )
	{
		// trace directly down to see if it's below us and unobstructed
		trace_t result;
		trace::line(testPos, Vector(testPos.x, testPos.y, useZ), MASK_PLAYERSOLID_BRUSHONLY, nullptr, COLLISION_GROUP_NONE, result);

		if ( ( result.fraction != 1.0f ) && ( fabs( result.endpos.z - useZ ) > flStepHeight ) )
			return NULL;
	}
	return use;
}


CNavArea* CNavMesh::FindNavAreaByIDViaLoop(unsigned int id)
{
	FOR_EACH_VEC(TheNavAreas, it)
	{
		CNavArea* area = TheNavAreas[it];

		if (area->GetID() == id)
		{
			return area;
		}
	}

	return nullptr;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Given a position in the world, return the nav area that is closest
 * and at the same height, or beneath it.
 * Used to find initial area if we start off of the mesh.
 * @todo Make sure area is not on the other side of the wall from goal.
 */
CNavArea *CNavMesh::GetNearestNavArea( const Vector &pos, float maxDist, bool checkLOS, bool checkGround, int team ) const
{
	if ( !m_grid.Count() )
		return nullptr;	

	CNavArea *close = nullptr;
	float closeDistSq = maxDist * maxDist;

	// quick check
	if ( !checkLOS && !checkGround )
	{
		close = GetNavArea( pos );
		if ( close )
		{
			return close;
		}
	}

	// ensure source position is well behaved
	Vector source;
	source.x = pos.x;
	source.y = pos.y;
	if ( !GetGroundHeight( pos, &source.z ) )
	{
		if ( !checkGround )
		{
			source.z = pos.z;
		}
		else
		{
			return nullptr;
		}
	}

	source.z += navgenparams->half_human_height;

	// find closest nav area

	// use a unique marker for this method, so it can be used within a SearchSurroundingArea() call
	static unsigned int searchMarker = librandom::generate_random_int(0, 1024 * 1024);

	++searchMarker;

	if ( searchMarker == 0 )
	{
		++searchMarker;
	}


	// get list in cell that contains position
	int originX = WorldToGridX( pos.x );
	int originY = WorldToGridY( pos.y );

	int shiftLimit = ceil(maxDist / m_gridCellSize);

	//
	// Search in increasing rings out from origin, starting with cell
	// that contains the given position.
	// Once we find a close area, we must check one more step out in
	// case our position is just against the edge of the cell boundary
	// and an area in an adjacent cell is actually closer.
	// 
	for( int shift=0; shift <= shiftLimit; ++shift )
	{
		for( int x = originX - shift; x <= originX + shift; ++x )
		{
			if ( x < 0 || x >= m_gridSizeX )
				continue;

			for( int y = originY - shift; y <= originY + shift; ++y )
			{
				if ( y < 0 || y >= m_gridSizeY

				// only check these areas if we're on the outer edge of our spiral
						|| (x > originX - shift &&
					 x < originX + shift &&
					 y > originY - shift &&
					 y < originY + shift) )
					continue;

				NavAreaVector *areaVector = &m_grid[ x + y*m_gridSizeX ];

				// find closest area in this cell
				FOR_EACH_VEC( (*areaVector), it )
				{
					CNavArea *area = (*areaVector)[ it ];

					// skip if we've already visited this area
					if ( area->m_nearNavSearchMarker == searchMarker
							// don't consider blocked areas
							|| area->IsBlocked( team )
							// don't consider area that is overhead
							|| area->GetCenter().z - pos.z > navgenparams->human_height)
						continue;

					// mark as visited
					area->m_nearNavSearchMarker = searchMarker;

					Vector areaPos;
					area->GetClosestPointOnArea( source, &areaPos );

					// TERROR: Using the original pos for distance calculations.  Since it's a pure 3D distance,
					// with no Z restrictions or LOS checks, this should work for passing in bot foot positions.
					// This needs to be ported back to CS:S.
					float distSq = ( areaPos - pos ).LengthSqr();

					// keep the closest area
					if ( distSq >= closeDistSq )
						continue;

					// check LOS to area
					// REMOVED: If we do this for !anyZ, it's likely we wont have LOS and will enumerate every area in the mesh
					// It is still good to do this in some isolated cases, however
					if ( checkLOS )
					{
						trace_t result;

						// make sure 'pos' is not embedded in the world
						trace::line(pos, pos + Vector(0, 0, navgenparams->step_height), MASK_PLAYERSOLID_BRUSHONLY, nullptr, COLLISION_GROUP_NONE, result);

						// it was embedded - move it out
						Vector safePos = result.startsolid ? result.endpos + Vector( 0, 0, 1.0f )
									: pos;

						// Don't bother tracing from the nav area up to safePos.z if it's within navgenparams->step_height of the area, since areas can be embedded in the ground a bit
						float heightDelta = fabs(areaPos.z - safePos.z);
						if ( heightDelta > navgenparams->step_height )
						{
							// trace to the height of the original point
							trace::line(areaPos + Vector(0, 0, navgenparams->step_height), Vector(areaPos.x, areaPos.y, safePos.z), MASK_PLAYERSOLID_BRUSHONLY, nullptr, COLLISION_GROUP_NONE, result);
							
							if ( result.fraction != 1.0f )
							{
								continue;
							}
						}

						// trace to the original point's height above the area
						trace::line(safePos, Vector(areaPos.x, areaPos.y, safePos.z + navgenparams->step_height), MASK_PLAYERSOLID_BRUSHONLY, nullptr, COLLISION_GROUP_NONE, result);

						if ( result.fraction != 1.0f )
						{
							continue;
						}
					}

					closeDistSq = distSq;
					close = area;

					// look one more step outwards
					shiftLimit = shift+1;
				}
			}
		}
	}

	return close;
}


//----------------------------------------------------------------------------
// Given a position in the world, return the nav area that is closest
// and at the same height, or beneath it.
// Used to find initial area if we start off of the mesh.
// @todo Make sure area is not on the other side of the wall from goal.
//----------------------------------------------------------------------------
CNavArea *CNavMesh::GetNearestNavArea( edict_t *pEntity, int nFlags, float maxDist ) const
{
	if ( !m_grid.Count() )
		return NULL;

	// quick check
	CNavArea *pClose = GetNavArea( pEntity, nFlags );
	int index = gamehelpers->IndexOfEdict(pEntity);
	return pClose ? pClose
		: GetNearestNavArea(pEntity->GetCollideable()->GetCollisionOrigin(),
			maxDist,
			(nFlags & GETNAVAREA_CHECK_LOS) != 0,
			(nFlags & GETNAVAREA_CHECK_GROUND) != 0,
			index > 0 && index <= gpGlobals->maxClients
			? playerinfomanager->GetPlayerInfo(pEntity)->GetTeamIndex() : NAV_TEAM_ANY);
}

CNavArea* CNavMesh::GetNearestNavArea(CBaseEntity* entity, float maxDist, bool checkLOS, bool checkGround, int team) const
{
	entities::HBaseEntity be(entity);

	Vector origin = be.GetAbsOrigin();

	CNavArea* result = GetNearestNavArea(origin, maxDist, checkLOS, checkGround, team);

	return result;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Given an ID, return the associated area
 */
CNavArea *CNavMesh::GetNavAreaByID( unsigned int id ) const
{
	if (id == 0)
		return NULL;

	int key = ComputeHashKey( id );

	for( CNavArea *area = m_hashTable[key]; area; area = area->m_nextHash )
	{
		if (area->GetID() == id)
		{
			return area;
		}
	}

	return NULL;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Given an ID, return the associated ladder
 */
CNavLadder *CNavMesh::GetLadderByID( unsigned int id ) const
{
	if (id == 0)
		return nullptr;

	for ( int i=0; i<m_ladders.Count(); ++i )
	{
		CNavLadder *ladder = m_ladders[i];
		if ( ladder->GetID() == id )
		{
			return ladder;
		}
	}

	return NULL;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Return radio chatter place for given coordinate
 */
unsigned int CNavMesh::GetPlace( const Vector &pos ) const
{
	CNavArea *area = GetNearestNavArea( pos, true );
	return area != nullptr ?  area->GetPlace() : UNDEFINED_PLACE;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Load the place names from a file
 */
void CNavMesh::LoadPlaceDatabase( void )
{
	NavPlaceDatabaseLoader loader;

	m_placeMap.clear();

	ParseGlobalPlaceDatabase(loader);
	ParseModPlaceDatabase(loader);
	loader.SetAllowOverriding(true); // allow map specific place names to override existing places
	ParseMapPlaceDatabase(loader);

	auto& places = loader.GetEntries();

	Place index = 1U;

	for (auto& entry : places)
	{
		std::string placeKey{ entry.first };

		auto pair = std::make_pair(placeKey, entry.second);

		m_placeMap[index] = pair;
		index++;
	}

#ifdef EXT_DEBUG
	smutils->LogMessage(myself, "Loaded place database with %i places.", m_placeMap.size());
#endif // EXT_DEBUG
}

void CNavMesh::ParseGlobalPlaceDatabase(NavPlaceDatabaseLoader& loader)
{
	std::unique_ptr<char[]> szPath = std::make_unique<char[]>(PLATFORM_MAX_PATH);
	smutils->BuildPath(SourceMod::Path_SM, szPath.get(), PLATFORM_MAX_PATH, "data/navbot/nav_places.cfg");
	std::filesystem::path path{ szPath.get() };

	if (!loader.ParseFile(path))
	{
		smutils->LogError(myself, "Failed to parse Nav global place database at \"%s\".", szPath.get());
	}
}

void CNavMesh::ParseModPlaceDatabase(NavPlaceDatabaseLoader& loader)
{
	std::unique_ptr<char[]> szPath = std::make_unique<char[]>(PLATFORM_MAX_PATH);
	const char* mod = extmanager->GetMod()->GetModFolder().c_str();
	smutils->BuildPath(SourceMod::Path_SM, szPath.get(), PLATFORM_MAX_PATH, "data/navbot/%s/nav_places.cfg", mod);
	std::filesystem::path path{ szPath.get() };

	// Only print in debug builds to avoid confusion since it's not an error.
#ifdef EXT_DEBUG
	if (!loader.ParseFile(path))
	{
		rootconsole->ConsolePrint("Could not parse Nav mod specific place database. <%s>", szPath.get());
	}
#endif // EXT_DEBUG
}

void CNavMesh::ParseMapPlaceDatabase(NavPlaceDatabaseLoader& loader)
{
	std::unique_ptr<char[]> szPath = std::make_unique<char[]>(PLATFORM_MAX_PATH);
	CBaseMod* basemod = extmanager->GetMod();
	Mods::MapNameType type = Mods::MapNameType::MAPNAME_CLEAN;

	if (CExtManager::ModUsesWorkshopMaps())
	{
		if (CExtManager::ShouldPreferUniqueMapNames())
		{
			type = Mods::MapNameType::MAPNAME_UNIQUE;
		}
	}

	std::string mapname = basemod->GetCurrentMapName(type);
	const char* mod = extmanager->GetMod()->GetModFolder().c_str();
	smutils->BuildPath(SourceMod::Path_SM, szPath.get(), PLATFORM_MAX_PATH, "data/navbot/%s/%s_places.cfg", mod, mapname.c_str());

	// if the file doesn't exists, try inverting the map name type if workshop maps are supported since it's may be searching for a unique map name.
	if (!std::filesystem::exists(szPath.get()) && CExtManager::ModUsesWorkshopMaps())
	{
		mapname = basemod->GetCurrentMapName(Mods::InvertMapNameType(type));
		const char* mod = extmanager->GetMod()->GetModFolder().c_str();
		smutils->BuildPath(SourceMod::Path_SM, szPath.get(), PLATFORM_MAX_PATH, "data/navbot/%s/%s_places.cfg", mod, mapname.c_str());
	}

	std::filesystem::path path{ szPath.get() };

	if (!loader.ParseFile(path))
	{
		rootconsole->ConsolePrint("Could not parse Nav map specific place database. <%s>", szPath.get());
	}

	// parse includes

	loader.SetAllowOverriding(false); // don't allow includes to override existing entries

	int parses = 0;
	constexpr auto MAX_INCLUDES = 5;

	while (loader.HasIncludeFile())
	{
		if (++parses >= MAX_INCLUDES)
		{
			smutils->LogError(myself, "Nav Mesh place name database loader: Error, maximum includes (%i) reached!", MAX_INCLUDES);
			return;
		}

		const std::string& includename = loader.GetIncludeFile();

		smutils->BuildPath(SourceMod::Path_SM, szPath.get(), PLATFORM_MAX_PATH, "data/navbot/%s/%s.cfg", mod, includename.c_str());

		if (!std::filesystem::exists(szPath.get()))
		{
			smutils->LogError(myself, "Nav Mesh place name database loader: Cannot parse included file! File \"%s\" does not exists!", szPath.get());
			return;
		}

		path = std::filesystem::path{ szPath.get() };

		if (!loader.ParseFile(path))
		{
			smutils->LogError(myself, "Nav Mesh place name database loader: Include file \"%s\" could not be parsed!", szPath.get());
		}
	}
}

//--------------------------------------------------------------------------------------------------------------

const std::string* CNavMesh::GetPlaceHash(const Place place) const
{
	auto it = m_placeMap.find(place);

	if (it == m_placeMap.end())
	{
		return nullptr;
	}

	auto& name = it->second.first;
	return &name;
}

const std::string* CNavMesh::GetPlaceName(const Place place) const
{
	auto it = m_placeMap.find(place);

	if (it == m_placeMap.end())
	{
		return nullptr;
	}

	auto& name = it->second.second;
	return &name;
}

Place CNavMesh::GetPlaceFromName(const std::string& name) const
{
	auto it = std::find_if(m_placeMap.begin(), m_placeMap.end(), [&name](const std::pair<const Place, std::pair<std::string, std::string>>& object) {
		if (object.second.first == name)
		{
			return true;
		}

		return false;
	});

	if (it != m_placeMap.end())
	{
		return it->first;
	}

	return UNDEFINED_PLACE;
}

//--------------------------------------------------------------------------------------------------------------
Place CNavMesh::NameToPlace(const char* name) const
{
	for (auto& obj : m_placeMap)
	{
		const auto& str = obj.second.first; // first is the key name

		if (FStrEq(str.c_str(), name))
		{
			return obj.first;
		}
	}

	return UNDEFINED_PLACE;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Given the first part of a place name, return a place ID or zero if no place is defined, or the partial match is ambiguous
 */
Place CNavMesh::PartialNameToPlace( const char *name ) const
{
	Place found = UNDEFINED_PLACE;
	bool isAmbiguous = false;

	for (auto& obj : m_placeMap)
	{
		if (!strncasecmp(obj.second.first.c_str(), name, std::strlen(name)))
		{
			// check for exact match in case of subsets of other strings
			if (!strcasecmp(obj.second.first.c_str(), name))
			{
				found = NameToPlace(obj.second.first.c_str());
				isAmbiguous = false;
				break;
			}

			if (found != UNDEFINED_PLACE)
			{
				isAmbiguous = true;
			}
			else
			{
				found = NameToPlace(obj.second.first.c_str());
			}
		}
	}

	if (isAmbiguous)
		return UNDEFINED_PLACE;

	return found;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Given a partial place name, fill in possible place names for ConCommand autocomplete
 */
int CNavMesh::PlaceNameAutocomplete( char const *partial, char commands[ COMMAND_COMPLETION_MAXITEMS ][ COMMAND_COMPLETION_ITEM_LENGTH ] )
{
	if (V_strlen(partial) >= COMMAND_COMPLETION_ITEM_LENGTH)
	{
		return 0;
	}

	char cmd[COMMAND_COMPLETION_ITEM_LENGTH + 2];
	V_strncpy(cmd, partial, sizeof(cmd));

	// skip to start of argument
	char* partialArg = V_strrchr(cmd, ' ');
	if (partialArg == NULL)
	{
		return 0;
	}

	// chop command from partial argument
	*partialArg = '\000';
	++partialArg;

	int partialArgLength = V_strlen(partialArg);

	int count = 0;

	for (auto& pair : m_placeMap)
	{
		if (count >= COMMAND_COMPLETION_MAXITEMS)
		{
			break;
		}

		if (V_strnicmp(pair.second.first.c_str(), partialArg, partialArgLength) == 0)
		{
			V_snprintf(commands[count++], COMMAND_COMPLETION_ITEM_LENGTH, "%s %s", cmd, pair.second.first.c_str());
		}
	}

	return count;
}

std::optional<std::string> CNavMesh::GetPlaceDisplayName(Place place) const
{
	auto it = m_placeMap.find(place);

	if (it == m_placeMap.end())
	{
		return std::nullopt;
	}

	return it->second.second;
}

//--------------------------------------------------------------------------------------------------------------
typedef const char * SortStringType;
int StringSort (const SortStringType *s1, const SortStringType *s2)
{
	return strcmp( *s1, *s2 );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Output a list of names to the console
 */
void CNavMesh::PrintAllPlaces( void ) const
{
	if (m_placeMap.empty())
	{
		Msg( "There are no entries in the Place database.\n" );
		return;
	}

	Msg("Nav place name list: \n");

	int i = 0;

	for (const auto& object : m_placeMap)
	{
		Msg(" %s ", object.second.first.c_str());
		
		if (++i > 4)
		{
			Msg("\n");
			i = 0;
		}
	}

	Msg("\n\n");
}

class CTraceFilterGroundEntities : public CTraceFilterWalkableEntities
{
	typedef CTraceFilterWalkableEntities BaseClass;

public:
	CTraceFilterGroundEntities(CBaseEntity* passentity, int collisionGroup, unsigned int flags)
		: BaseClass( passentity, collisionGroup, flags )
	{
	}

	bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override
	{
		CBaseEntity* pEntity = trace::EntityFromEntityHandle(pHandleEntity);

		if (pEntity != nullptr)
		{
			if (UtilHelpers::FClassnameIs(pEntity, "prop_door") ||
				UtilHelpers::FClassnameIs(pEntity, "prop_door_rotating") ||
				UtilHelpers::FClassnameIs(pEntity, "func_breakable"))
			{
				return false;
			}
		}

		return BaseClass::ShouldHitEntity(pHandleEntity, contentsMask);
	}
};

bool CNavMesh::GetGroundHeight( const Vector &pos, float *height, Vector *normal )
{
	constexpr auto flMaxOffset = 100.0f;

	CTraceFilterGroundEntities filter(nullptr, COLLISION_GROUP_NONE, WALK_THRU_EVERYTHING);

	trace_t result;
	Vector to( pos.x, pos.y, pos.z - 10000.0f );
	Vector from( pos.x, pos.y, pos.z + navgenparams->half_human_height + 1e-3f );

	while( to.z - pos.z < flMaxOffset ) 
	{
		trace::line(from, to, MASK_PLAYERSOLID_BRUSHONLY, &filter, result);

		if (!result.startsolid && ((result.fraction == 1.0f) || ((from.z - result.endpos.z) >= navgenparams->half_human_height)))
		{
			*height = result.endpos.z;

			if (normal)
			{
				*normal = !result.plane.normal.IsZero() ? result.plane.normal : Vector(0.0f, 0.0f, 1.0f);
			}

			return true;
		}

		to.z = ( result.startsolid ) ? from.z : result.endpos.z;
		from.z = to.z + navgenparams->half_human_height + 1e-3f;
	}

	*height = 0.0f;

	if ( normal )
	{
		normal->Init( 0.0f, 0.0f, 1.0f );
	}

	return false;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Return the "simple" ground height below this point in "height".
 * This function is much faster, but less tolerant. Make sure the give position is "well behaved".
 * Return false if position is invalid (outside of map, in a solid area, etc).
 */
bool CNavMesh::GetSimpleGroundHeight( const Vector &pos, float *height, Vector *normal ) const
{
	Vector to;
	to.x = pos.x;
	to.y = pos.y;
	to.z = pos.z - 9999.9f;

	trace_t result;

	trace::line(pos, to, GetGenerationTraceMask(), nullptr, COLLISION_GROUP_NONE, result);

	if (result.startsolid)
		return false;

	*height = result.endpos.z;

	if (normal)
		*normal = result.plane.normal;

	return true;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Show danger levels for debugging
 */
void CNavMesh::DrawDanger( void ) const
{
	edict_t* host = UtilHelpers::GetListenServerHost();

	if (!UtilHelpers::IsValidEdict(host))
	{
		return;
	}

	SourceMod::IGamePlayer* player = playerhelpers->GetGamePlayer(host);

	if (!player || player->GetPlayerInfo() == nullptr)
	{
		return;
	}

	const Vector origin = player->GetPlayerInfo()->GetAbsOrigin();
	int team = player->GetPlayerInfo()->GetTeamIndex();

	CNavArea* area = GetNavArea(origin);

	if (!area)
	{
		return;
	}

	INavAreaCollector<CNavArea> collector(area, 1024.0f);

	collector.Execute();

	if (!collector.IsCollectedAreasEmpty())
	{
		for (CNavArea* area : collector.GetCollectedAreas())
		{
			NDebugOverlay::Text(area->GetCenter(), true, NDEBUG_PERSIST_FOR_ONE_TICK, "Area Danger Team #%i : %3.2f", team, area->GetDanger(team));
		}
	}
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Show current player counts for debugging.
 * NOTE: Assumes two teams.
 */
void CNavMesh::DrawPlayerCounts( void ) const
{
	/*
	CFmtStr msg;

	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if (area->GetPlayerCount() > 0)
		{
			Text(area->GetCenter(),
					msg.sprintf("%d (%d/%d)", area->GetPlayerCount(),
							area->GetPlayerCount(1), area->GetPlayerCount(2)),
					false, NDEBUG_PERSIST_FOR_ONE_TICK);
		}
	}
	*/
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Draw bot avoidance areas from func_nav_avoid entities
 */
void CNavMesh::DrawFuncNavAvoid( void ) const
{
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area->HasFuncNavAvoid() )
		{
			area->DrawFilled( 255, 0, 0, 255 );
		}
	}
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Draw bot preference areas from func_nav_prefer entities
 */
void CNavMesh::DrawFuncNavPrefer( void ) const
{
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area->HasFuncNavPrefer() )
		{
			area->DrawFilled( 0, 255, 0, 255 );
		}
	}
}


#ifdef NEXT_BOT
//--------------------------------------------------------------------------------------------------------------
/**
 * Draw bot preference areas from func_nav_prerequisite entities
 */
void CNavMesh::DrawFuncNavPrerequisite( void ) const
{
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area->HasPrerequisite() )
		{
			area->DrawFilled( 0, 0, 255, 255 );
		}
	}
}
#endif


//--------------------------------------------------------------------------------------------------------------
/**
 * Increase the danger of nav areas containing and near the given position
 */
void CNavMesh::IncreaseDangerNearby( int teamID, float amount, CNavArea *startArea, const Vector &pos, float maxRadius, float dangerLimit )
{
	if (startArea == NULL)
		return;

	CNavArea::MakeNewMarker();
	CNavArea::ClearSearchLists();

	startArea->AddToOpenList();
	startArea->SetTotalCost( 0.0f );
	startArea->Mark();

	float finalDanger = amount;

	if ( dangerLimit > 0.0f && startArea->GetDanger( teamID ) + finalDanger > dangerLimit )
	{
		// clamp danger to given limit
		finalDanger = dangerLimit - startArea->GetDanger( teamID );
	}

	startArea->IncreaseDanger( teamID, finalDanger );

	
	while( !CNavArea::IsOpenListEmpty() )
	{
		// get next area to check
		CNavArea *area = CNavArea::PopOpenList();
		
		// explore adjacent areas
		for( int dir=0; dir<NUM_DIRECTIONS; ++dir )
		{
			int count = area->GetAdjacentCount( (NavDirType)dir );
			for( int i=0; i<count; ++i )
			{
				CNavArea *adjArea = area->GetAdjacentArea( (NavDirType)dir, i );

				if (!adjArea->IsMarked())
				{
					// compute distance from danger source
					float cost = (adjArea->GetCenter() - pos).Length();
					if (cost <= maxRadius)
					{
						adjArea->AddToOpenList();
						adjArea->SetTotalCost( cost );
						adjArea->Mark();

						finalDanger = amount * cost/maxRadius;

						if ( dangerLimit > 0.0f && adjArea->GetDanger( teamID ) + finalDanger > dangerLimit )
						{
							// clamp danger to given limit
							finalDanger = dangerLimit - adjArea->GetDanger( teamID );
						}

						adjArea->IncreaseDanger( teamID, finalDanger );
					}
				}
			}
		}
	}
}


//--------------------------------------------------------------------------------------------------------------
static void CommandNavRemoveJumpAreas( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavRemoveJumpAreas();
}
static ConCommand sm_nav_remove_jump_areas( "sm_nav_remove_jump_areas", CommandNavRemoveJumpAreas, "Removes legacy jump areas, replacing them with connections.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavDelete( void )
{
	if (!extension->IsCommandIssuedByServerAdmin() || !CNavMesh::IsEditing())
		return;

	TheNavMesh->CommandNavDelete();
	TheNavMesh->NotifyDangerousEditCommandWasUsed();
}
static ConCommand sm_nav_delete( "sm_nav_delete", CommandNavDelete, "Deletes the currently highlighted Area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//-------------------------------------------------------------------------------------------------------------- 
static void CommandNavDeleteMarked( void ) 
{ 
	if (!extension->IsCommandIssuedByServerAdmin() || !CNavMesh::IsEditing())
		return;

	TheNavMesh->CommandNavDeleteMarked(); 
	TheNavMesh->NotifyDangerousEditCommandWasUsed();
} 
static ConCommand sm_nav_delete_marked( "sm_nav_delete_marked", CommandNavDeleteMarked, "Deletes the currently marked Area (if any).", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_flood_select, "Selects the current Area and all Areas connected to it, recursively. To clear a selection, use this command again.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavFloodSelect( args );
}


//--------------------------------------------------------------------------------------------------------------
void CommandNavToggleSelectedSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleSelectedSet();
}
static ConCommand sm_nav_toggle_selected_set( "sm_nav_toggle_selected_set", CommandNavToggleSelectedSet, "Toggles all areas into/out of the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavStoreSelectedSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavStoreSelectedSet();
}
static ConCommand sm_nav_store_selected_set( "sm_nav_store_selected_set", CommandNavStoreSelectedSet, "Stores the current selected set for later retrieval.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavRecallSelectedSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavRecallSelectedSet();
}
static ConCommand sm_nav_recall_selected_set( "sm_nav_recall_selected_set", CommandNavRecallSelectedSet, "Re-selects the stored selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavAddToSelectedSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavAddToSelectedSet();
}
static ConCommand sm_nav_add_to_selected_set( "sm_nav_add_to_selected_set", CommandNavAddToSelectedSet, "Add current area to the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_add_to_selected_set_by_id, "Add specified area id to the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavAddToSelectedSetByID( args );
}


//--------------------------------------------------------------------------------------------------------------
void CommandNavRemoveFromSelectedSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavRemoveFromSelectedSet();
}
static ConCommand sm_nav_remove_from_selected_set( "sm_nav_remove_from_selected_set", CommandNavRemoveFromSelectedSet, "Remove current area from the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavToggleInSelectedSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleInSelectedSet();
}
static ConCommand sm_nav_toggle_in_selected_set( "sm_nav_toggle_in_selected_set", CommandNavToggleInSelectedSet, "Remove current area from the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavClearSelectedSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavClearSelectedSet();
}
static ConCommand sm_nav_clear_selected_set( "sm_nav_clear_selected_set", CommandNavClearSelectedSet, "Clear the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


#if 0

//----------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_dump_selected_set_positions, "Write the (x,y,z) coordinates of the centers of all selected nav areas to a file.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	const NavAreaVector &selectedSet = TheNavMesh->GetSelectedSet();

	CUtlBuffer fileBuffer( 4096, 1024*1024, CUtlBuffer::TEXT_BUFFER );

	for( int i=0; i<selectedSet.Count(); ++i )
	{
		const Vector &center = selectedSet[i]->GetCenter();

		fileBuffer.Printf( "%f %f %f\n", center.x, center.y, center.z );
	}

	// filename is local to game dir for Steam, so we need to prepend game dir for regular file save
	char gamePath[256];
	engine->GetGameDir( gamePath, 256 );

	char filename[256];
	Q_snprintf(filename, sizeof(filename), "%s\\maps\\%s_xyz.txt", gamePath,
			STRING(gpGlobals->mapname));

	if ( !filesystem->WriteFile( filename, "MOD", fileBuffer ) )
	{
		Warning( "Unable to save %d bytes to %s\n", fileBuffer.Size(), filename );
	}
	else
	{
		DevMsg( "Write %d nav area center positions to '%s'.\n", selectedSet.Count(), filename );
	}
};


//----------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_show_dumped_positions, "Show the (x,y,z) coordinate positions of the given dump file.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	CUtlBuffer fileBuffer( 4096, 1024*1024, CUtlBuffer::TEXT_BUFFER );

	// filename is local to game dir for Steam, so we need to prepend game dir for regular file save
	char gamePath[256];
	engine->GetGameDir( gamePath, 256 );

	char filename[256];
	Q_snprintf(filename, sizeof(filename), "%s\\maps\\%s_xyz.txt", gamePath,
			STRING(gpGlobals->mapname));

	if ( !filesystem->ReadFile( filename, "MOD", fileBuffer ) )
	{
		Warning( "Unable to read %s\n", filename );
	}
	else
	{
		while( true )
		{
			Vector center;
			if ( fileBuffer.Scanf( "%f %f %f", &center.x, &center.y, &center.z ) <= 0 )
			{
				break;
			}


			NDebugOverlay::Cross3D( center, 5.0f, 255, 255, 0, true, 99999.9f );
		}
	}
};

#endif // 0

//----------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_larger_than, "Select nav areas where both dimensions are larger than the given size.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	if ( args.ArgC() > 1 )
	{
		float minSize = atof( args[1] );

		int selectedCount = 0;

		for( int i=0; i<TheNavAreas.Count(); ++i )
		{
			CNavArea *area = TheNavAreas[i];

			if ( area->GetSizeX() > minSize && area->GetSizeY() > minSize )
			{
				TheNavMesh->AddToSelectedSet( area );
				++selectedCount;
			}
		}

		DevMsg( "Selected %d areas with dimensions larger than %3.2f units.\n", selectedCount, minSize );
	}
}


//--------------------------------------------------------------------------------------------------------------
void CommandNavBeginSelecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavBeginSelecting();
}
static ConCommand sm_nav_begin_selecting( "sm_nav_begin_selecting", CommandNavBeginSelecting, "Start continuously adding to the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavEndSelecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavEndSelecting();
}
static ConCommand sm_nav_end_selecting( "sm_nav_end_selecting", CommandNavEndSelecting, "Stop continuously adding to the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavBeginDragSelecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavBeginDragSelecting();
}
static ConCommand sm_nav_begin_drag_selecting( "sm_nav_begin_drag_selecting", CommandNavBeginDragSelecting, "Start dragging a selection area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavEndDragSelecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavEndDragSelecting();
}
static ConCommand sm_nav_end_drag_selecting( "sm_nav_end_drag_selecting", CommandNavEndDragSelecting, "Stop dragging a selection area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavBeginDragDeselecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavBeginDragDeselecting();
}
static ConCommand sm_nav_begin_drag_deselecting( "sm_nav_begin_drag_deselecting", CommandNavBeginDragDeselecting, "Start dragging a selection area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavEndDragDeselecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavEndDragDeselecting();
}
static ConCommand sm_nav_end_drag_deselecting( "sm_nav_end_drag_deselecting", CommandNavEndDragDeselecting, "Stop dragging a selection area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavRaiseDragVolumeMax( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavRaiseDragVolumeMax();
}
static ConCommand sm_nav_raise_drag_volume_max( "sm_nav_raise_drag_volume_max", CommandNavRaiseDragVolumeMax, "Raise the top of the drag select volume.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavLowerDragVolumeMax( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavLowerDragVolumeMax();
}
static ConCommand sm_nav_lower_drag_volume_max( "sm_nav_lower_drag_volume_max", CommandNavLowerDragVolumeMax, "Lower the top of the drag select volume.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavRaiseDragVolumeMin( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavRaiseDragVolumeMin();
}
static ConCommand sm_nav_raise_drag_volume_min( "sm_nav_raise_drag_volume_min", CommandNavRaiseDragVolumeMin, "Raise the bottom of the drag select volume.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavLowerDragVolumeMin( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavLowerDragVolumeMin();
}
static ConCommand sm_nav_lower_drag_volume_min( "sm_nav_lower_drag_volume_min", CommandNavLowerDragVolumeMin, "Lower the bottom of the drag select volume.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavToggleSelecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleSelecting();
}
static ConCommand sm_nav_toggle_selecting( "sm_nav_toggle_selecting", CommandNavToggleSelecting, "Start or stop continuously adding to the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavBeginDeselecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavBeginDeselecting();
}
static ConCommand sm_nav_begin_deselecting( "sm_nav_begin_deselecting", CommandNavBeginDeselecting, "Start continuously removing from the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavEndDeselecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavEndDeselecting();
}
static ConCommand sm_nav_end_deselecting( "sm_nav_end_deselecting", CommandNavEndDeselecting, "Stop continuously removing from the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavToggleDeselecting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleDeselecting();
}
static ConCommand sm_nav_toggle_deselecting( "sm_nav_toggle_deselecting", CommandNavToggleDeselecting, "Start or stop continuously removing from the selected set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_half_space, "Selects any areas that intersect the given half-space.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavSelectHalfSpace( args );
}


//--------------------------------------------------------------------------------------------------------------
void CommandNavBeginShiftXY( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavBeginShiftXY();
}
static ConCommand sm_nav_begin_shift_xy( "sm_nav_begin_shift_xy", CommandNavBeginShiftXY, "Begin shifting the Selected Set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavEndShiftXY( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavEndShiftXY();
}
static ConCommand sm_nav_end_shift_xy( "sm_nav_end_shift_xy", CommandNavEndShiftXY, "Finish shifting the Selected Set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavSelectInvalidAreas( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSelectInvalidAreas();
}
static ConCommand sm_nav_select_invalid_areas( "sm_nav_select_invalid_areas", CommandNavSelectInvalidAreas, "Adds all invalid areas to the Selected Set.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_blocked_areas, "Adds all blocked areas to the selected set", FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSelectBlockedAreas();
}


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_obstructed_areas, "Adds all obstructed areas to the selected set", FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSelectObstructedAreas();
}


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_damaging_areas, "Adds all damaging areas to the selected set", FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSelectDamagingAreas();
}


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_stairs, "Adds all stairway areas to the selected set", FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSelectStairs();
}


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_orphans, "Adds all orphan areas to the selected set (highlight a valid area first).", FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSelectOrphans();
}


//--------------------------------------------------------------------------------------------------------------
void CommandNavSplit( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSplit();
}
static ConCommand sm_nav_split( "sm_nav_split", CommandNavSplit, "To split an Area into two, align the split line using your cursor and invoke the split command.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavMakeSniperSpots( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavMakeSniperSpots();
}
static ConCommand sm_nav_make_sniper_spots( "sm_nav_make_sniper_spots", CommandNavMakeSniperSpots, "Chops the marked area into disconnected sub-areas suitable for sniper spots.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavMerge( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavMerge();
}
static ConCommand sm_nav_merge( "sm_nav_merge", CommandNavMerge, "To merge two Areas into one, mark the first Area, highlight the second by pointing your cursor at it, and invoke the merge command.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
#if SOURCE_ENGINE >= SE_ORANGEBOX
static void CommandNavMark(const CCommand& args)
#else
static void CommandNavMark()
#endif // SOURCE_ENGINE >= SE_ORANGEBOX
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavMark( args );
}
static ConCommand sm_nav_mark( "sm_nav_mark", CommandNavMark, "Marks the Area or Ladder under the cursor for manipulation by subsequent editing commands.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavUnmark( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavUnmark();
}
static ConCommand sm_nav_unmark( "sm_nav_unmark", CommandNavUnmark, "Clears the marked Area or Ladder.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavBeginArea( void )
{
	if (!extension->IsCommandIssuedByServerAdmin() || !CNavMesh::IsEditing())
		return;

	TheNavMesh->CommandNavBeginArea();
}
static ConCommand sm_nav_begin_area( "sm_nav_begin_area", CommandNavBeginArea, "Defines a corner of a new Area or Ladder. To complete the Area or Ladder, drag the opposite corner to the desired location and issue a 'nav_end_area' command.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavEndArea( void )
{
	if (!extension->IsCommandIssuedByServerAdmin() || !CNavMesh::IsEditing())
		return;

	TheNavMesh->CommandNavEndArea();
}
static ConCommand sm_nav_end_area( "sm_nav_end_area", CommandNavEndArea, "Defines the second corner of a new Area or Ladder and creates it.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavConnect( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavConnect();
}
static ConCommand sm_nav_connect( "sm_nav_connect", CommandNavConnect, "To connect two Areas, mark the first Area, highlight the second Area, then invoke the connect command. Note that this creates a ONE-WAY connection from the first to the second Area. To make a two-way connection, also connect the second area to the first.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavDisconnect( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavDisconnect();
}
static ConCommand sm_nav_disconnect( "sm_nav_disconnect", CommandNavDisconnect, "To disconnect two Areas, mark an Area, highlight a second Area, then invoke the disconnect command. This will remove all connections between the two Areas.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavDisconnectOutgoingOneWays( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavDisconnectOutgoingOneWays();
}
static ConCommand sm_nav_disconnect_outgoing_oneways( "sm_nav_disconnect_outgoing_oneways", CommandNavDisconnectOutgoingOneWays, "For each area in the selected set, disconnect all outgoing one-way connections.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavSplice( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavSplice();
}
static ConCommand sm_nav_splice( "sm_nav_splice", CommandNavSplice, "To splice, mark an area, highlight a second area, then invoke the splice command to create a new, connected area between them.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavCrouch( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_CROUCH );
}
static ConCommand sm_nav_crouch( "sm_nav_crouch", CommandNavCrouch, "Toggles the 'must crouch in this area' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavPrecise( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_PRECISE );
}
static ConCommand sm_nav_precise( "sm_nav_precise", CommandNavPrecise, "Toggles the 'dont avoid obstacles' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


#if 0 /* Removed: The attribute is only used during nav mesh generation, setting this manually does nothing. */
//--------------------------------------------------------------------------------------------------------------
static void CommandNavJump( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_JUMP );
}
static ConCommand sm_nav_jump( "sm_nav_jump", CommandNavJump, "Toggles the 'traverse this area by jumping' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );
#endif // 0


//--------------------------------------------------------------------------------------------------------------
static void CommandNavNoJump( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_NO_JUMP );
}
static ConCommand sm_nav_no_jump( "sm_nav_no_jump", CommandNavNoJump, "Toggles the 'dont jump in this area' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavStop( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_STOP );
}
static ConCommand sm_nav_stop( "sm_nav_stop", CommandNavStop, "Toggles the 'must stop when entering this area' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavWalk( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_WALK );
}
static ConCommand sm_nav_walk( "sm_nav_walk", CommandNavWalk, "Toggles the 'traverse this area by walking' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavRun( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_RUN );
}
static ConCommand sm_nav_run( "sm_nav_run", CommandNavRun, "Toggles the 'traverse this area by running' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavAvoid( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_AVOID );
}
static ConCommand sm_nav_avoid( "sm_nav_avoid", CommandNavAvoid, "Toggles the 'avoid this area when possible' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavTransient( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_TRANSIENT );
}
static ConCommand sm_nav_transient( "sm_nav_transient", CommandNavTransient, "Toggles the 'area is transient and may become blocked' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavDontHide( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_DONT_HIDE );
}
static ConCommand sm_nav_dont_hide( "sm_nav_dont_hide", CommandNavDontHide, "Toggles the 'area is not suitable for hiding spots' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavStand( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_STAND );
}
static ConCommand sm_nav_stand( "sm_nav_stand", CommandNavStand, "Toggles the 'stand while hiding' flag used by the AI system.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavNoAutoBlockers( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavToggleAttribute( NAV_MESH_NO_AUTO_BLOCKERS );
}
static ConCommand sm_nav_no_auto_blockers( "sm_nav_no_auto_blockers", CommandNavNoAutoBlockers, "Toggles the no auto blockers attribute. Areas with this attribute cannot be blocked by automatic blockers.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavStrip( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->StripNavigationAreas();
}
static ConCommand sm_nav_strip( "sm_nav_strip", CommandNavStrip, "Strips all Hiding Spots, Approach Points, and Encounter Spots from the current Area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavSave( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	if (TheNavMesh->Save())
	{
		Msg( "Navigation map '%s' saved.\n", TheNavMesh->GetFilename() );
	}
	else
	{
		const char *filename = TheNavMesh->GetFilename();
		Msg( "ERROR: Cannot save navigation map '%s'.\n", (filename) ? filename : "(null)" );
	}
}
static ConCommand sm_nav_save( "sm_nav_save", CommandNavSave, "Saves the current Navigation Mesh to disk.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavLoad( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	if (TheNavMesh->Load() != NAV_OK)
	{
		Msg( "ERROR: Navigation Mesh load failed.\n" );
	}
}
static ConCommand sm_nav_load( "sm_nav_load", CommandNavLoad, "Loads the Navigation Mesh for the current map.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static int PlaceNameAutocompleteCallback( char const *partial, char commands[ COMMAND_COMPLETION_MAXITEMS ][ COMMAND_COMPLETION_ITEM_LENGTH ] )
{
	return TheNavMesh->PlaceNameAutocomplete( partial, commands );
}


//--------------------------------------------------------------------------------------------------------------
#if SOURCE_ENGINE >= SE_ORANGEBOX
static void CommandNavUsePlace( const CCommand &args )
#else
static void CommandNavUsePlace(void)
#endif
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	if (args.ArgC() == 1)
	{
		// no arguments = list all available places
		TheNavMesh->PrintAllPlaces();
	}
	else
	{
		// single argument = set current place
		Place place = TheNavMesh->PartialNameToPlace( args[ 1 ] );

		if (place == UNDEFINED_PLACE)
		{
			Msg( "Ambiguous\n" );
		}
		else
		{
			Msg("Current place set to '%s'\n", TheNavMesh->GetPlaceName(place)->c_str());
			TheNavMesh->SetNavPlace( place );
		}
	}
}
static ConCommand sm_nav_use_place( "sm_nav_use_place", CommandNavUsePlace, "If used without arguments, all available Places will be listed. If a Place argument is given, the current Place is set.", FCVAR_GAMEDLL | FCVAR_CHEAT, PlaceNameAutocompleteCallback );


//--------------------------------------------------------------------------------------------------------------
#if SOURCE_ENGINE >= SE_ORANGEBOX
static void CommandNavPlaceReplace(const CCommand& args)
#else
static void CommandNavPlaceReplace(void)
#endif
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	if (args.ArgC() != 3)
	{
		// no arguments
		Msg( "Usage: nav_place_replace <OldPlace> <NewPlace>\n" );
	}
	else
	{
		// two arguments - replace the first place with the second
		Place oldPlace = TheNavMesh->PartialNameToPlace( args[ 1 ] );
		Place newPlace = TheNavMesh->PartialNameToPlace( args[ 2 ] );

		if ( oldPlace == UNDEFINED_PLACE || newPlace == UNDEFINED_PLACE )
		{
			Msg( "Ambiguous\n" );
		}
		else
		{
			FOR_EACH_VEC( TheNavAreas, it )
			{
				CNavArea *area = TheNavAreas[it];
				if ( area->GetPlace() == oldPlace )
				{
					area->SetPlace( newPlace );
				}
			}
		}
	}
}
static ConCommand sm_nav_place_replace( "sm_nav_place_replace", CommandNavPlaceReplace, "Replaces all instances of the first place with the second place.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavPlaceList( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	std::unordered_set<Place> allplaces;
	allplaces.reserve(512);

	FOR_EACH_VEC( TheNavAreas, nit )
	{
		Place place = TheNavAreas[ nit ]->GetPlace();

		if (place > 0)
		{
			allplaces.emplace(place);
		}
	}

	Msg("Map uses %d place names:\n", static_cast<int>(allplaces.size()));

	for (auto& place : allplaces)
	{
		Msg("    %s\n", TheNavMesh->GetPlaceName(place)->c_str());
	}
}
static ConCommand sm_nav_place_list( "sm_nav_place_list", CommandNavPlaceList, "Lists all place names used in the map.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavTogglePlaceMode( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavTogglePlaceMode();
}
static ConCommand sm_nav_toggle_place_mode( "sm_nav_toggle_place_mode", CommandNavTogglePlaceMode, "Toggle the editor into and out of Place mode. Place mode allows labelling of Area with Place names.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
#if SOURCE_ENGINE >= SE_ORANGEBOX
static void CommandNavSetPlaceMode( const CCommand &args )
#else
static void CommandNavSetPlaceMode(void)
#endif
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	bool on = true;
	if ( args.ArgC() == 2 )
	{
		on = (atoi( args[ 1 ] ) != 0);
	}

	if ( on != TheNavMesh->IsEditMode( CNavMesh::PLACE_PAINTING ) )
	{
		TheNavMesh->CommandNavTogglePlaceMode();
	}
}
static ConCommand sm_nav_set_place_mode( "sm_nav_set_place_mode", CommandNavSetPlaceMode, "Sets the editor into or out of Place mode. Place mode allows labelling of Area with Place names.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavPlaceFloodFill( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavPlaceFloodFill();
}
static ConCommand sm_nav_place_floodfill( "sm_nav_place_floodfill", CommandNavPlaceFloodFill, "Sets the Place of the Area under the cursor to the curent Place, and 'flood-fills' the Place to all adjacent Areas. Flood-filling stops when it hits an Area with the same Place, or a different Place than that of the initial Area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavPlaceSet( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavPlaceSet();
}
static ConCommand sm_nav_place_set( "sm_nav_place_set", CommandNavPlaceSet, "Sets the Place of all selected areas to the current Place.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavPlacePick( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavPlacePick();
}
static ConCommand sm_nav_place_pick( "sm_nav_place_pick", CommandNavPlacePick, "Sets the current Place to the Place of the Area under the cursor.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavTogglePlacePainting( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavTogglePlacePainting();
}
static ConCommand sm_nav_toggle_place_painting( "sm_nav_toggle_place_painting", CommandNavTogglePlacePainting, "Toggles Place Painting mode. When Place Painting, pointing at an Area will 'paint' it with the current Place.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavMarkUnnamed( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavMarkUnnamed();
}
static ConCommand sm_nav_mark_unnamed( "sm_nav_mark_unnamed", CommandNavMarkUnnamed, "Mark an Area with no Place name. Useful for finding stray areas missed when Place Painting.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavCornerSelect( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavCornerSelect();
}
static ConCommand sm_nav_corner_select( "sm_nav_corner_select", CommandNavCornerSelect, "Select a corner of the currently marked Area. Use multiple times to access all four corners.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_corner_raise, "Raise the selected corner of the currently marked Area.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavCornerRaise( args );
}


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_corner_lower, "Lower the selected corner of the currently marked Area.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavCornerLower( args );
}


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_corner_place_on_ground, "Places the selected corner of the currently marked Area on the ground.", FCVAR_GAMEDLL | FCVAR_CHEAT )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavCornerPlaceOnGround( args );
}

CON_COMMAND_F(sm_nav_corner_place_at_feet, "Places the selected corner of the currently marked Area on the player's Z.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	if (!extension->IsCommandIssuedByServerAdmin())
		return;

	DECLARE_COMMAND_ARGS;

	TheNavMesh->CommandNavCornerPlaceAtFeet(args);
}

CON_COMMAND_F(sm_nav_corner_place_on_ground_custom, "Places the selected corner of the currently marked Area on the ground.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	if (!extension->IsCommandIssuedByServerAdmin())
		return;

	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		META_CONPRINT("[SM] Usage: sm_nav_corner_place_on_ground_custom <origin or height offset> [bool: raise adjacent areas]\n");
		META_CONPRINT("origin will use your current Z value as a starting point.\n");
		return;
	}

	const char* arg1 = args[1];

	bool raiseAdjacent = true;

	if (args.ArgC() >= 3)
	{
		raiseAdjacent = UtilHelpers::StringToBoolean(args[2]);
	}

	if (strncasecmp(arg1, "origin", 6) == 0)
	{
		Vector pos = extmanager->GetListenServerHost()->GetAbsOrigin();
		TheNavMesh->CommandNavCornerPlaceOnGroundCustom(0.0f, &pos, raiseAdjacent);
		return;
	}

	float offset = atof(arg1);
	TheNavMesh->CommandNavCornerPlaceOnGroundCustom(offset, nullptr, raiseAdjacent);
}

//--------------------------------------------------------------------------------------------------------------
static void CommandNavWarpToMark( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavWarpToMark();
}
static ConCommand sm_nav_warp_to_mark( "sm_nav_warp_to_mark", CommandNavWarpToMark, "Warps the player to the marked area.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavLadderFlip( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavLadderFlip();
}
static ConCommand sm_nav_ladder_flip( "sm_nav_ladder_flip", CommandNavLadderFlip, "Flips the selected ladder's direction.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavGenerate( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->BeginGeneration();
}
static ConCommand sm_nav_generate( "sm_nav_generate", CommandNavGenerate, "Generate a Navigation Mesh for the current map and save it to disk.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavGenerateIncremental( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->BeginGeneration( CNavMesh::INCREMENTAL_GENERATION );
}
static ConCommand sm_nav_generate_incremental( "sm_nav_generate_incremental", CommandNavGenerateIncremental, "Generate a Navigation Mesh for the current map and save it to disk.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavAnalyze( void )
{
	if ( extension->IsCommandIssuedByServerAdmin() && sm_nav_edit.GetBool() )
	{
		TheNavMesh->BeginAnalysis();
	}
}
static ConCommand sm_nav_analyze( "sm_nav_analyze", CommandNavAnalyze, "Re-analyze the current Navigation Mesh and save it to disk.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
#if SOURCE_ENGINE >= SE_ORANGEBOX
static void CommandNavAnalyzeScripted(const CCommand& args)
{
	if (!extension->IsCommandIssuedByServerAdmin())
		return;

	const char* pszCmd = NULL;
	int count = args.ArgC();
	if (count > 0)
	{
		pszCmd = args[1];
	}

	bool bForceAnalyze = pszCmd && !Q_stricmp(pszCmd, "force");

	if (TheNavMesh->IsAnalyzed() && !bForceAnalyze)
	{
		engine->ServerCommand("quit\n");
		return;
	}

	if (sm_nav_edit.GetBool())
	{
		TheNavMesh->BeginAnalysis(true);
	}
}
static ConCommand sm_nav_analyze_scripted("sm_nav_analyze_scripted", CommandNavAnalyzeScripted, "commandline hook to run a nav_analyze and then quit.", FCVAR_GAMEDLL | FCVAR_CHEAT | FCVAR_HIDDEN);
#endif // SOURCE_ENGINE >= SE_ORANGEBOX

//--------------------------------------------------------------------------------------------------------------
void CommandNavMarkWalkable( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavMarkWalkable();
}


//--------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavMarkWalkable( void )
{
	Vector pos;

	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	if (sm_nav_edit.GetBool())
	{
		// we are in edit mode, use the edit cursor's location
		pos = GetEditCursorPosition();
	}
	else
	{
		// we are not in edit mode, use the position of the local player
		entities::HBaseEntity be(gamehelpers->EdictOfIndex(1));
		pos = be.GetAbsOrigin();
	}

	// snap position to the sampling grid
	pos.x = SnapToGrid( pos.x, true );
	pos.y = SnapToGrid( pos.y, true );

	Vector normal;
	if ( !FindGroundForNode( &pos, &normal ) )
	{
		Msg( "ERROR: Invalid ground position.\n" );
		return;
	}

	AddWalkableSeed( pos, normal );

	Msg( "Walkable position marked.\n" );
}

static ConCommand sm_nav_mark_walkable( "sm_nav_mark_walkable", CommandNavMarkWalkable, "Mark the current location as a walkable position. These positions are used as seed locations when sampling the map to generate a Navigation Mesh.", FCVAR_GAMEDLL | FCVAR_CHEAT );

static void CommandNavSeedWalkableSpots()
{
	TheNavMesh->CommandNavSeedWalkableSpots();
	Msg("Walkable spots added!\n");
}

void CNavMesh::CommandNavSeedWalkableSpots(void)
{
	AddWalkableSeeds();
}

static ConCommand sm_nav_seed_walkable_spots("sm_nav_seed_walkable_spots", CommandNavSeedWalkableSpots, "Automatically adds walkable positions.", FCVAR_GAMEDLL | FCVAR_CHEAT);

//--------------------------------------------------------------------------------------------------------------
static void CommandNavClearWalkableMarks( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->ClearWalkableSeeds();
}
static ConCommand sm_nav_clear_walkable_marks( "sm_nav_clear_walkable_marks", CommandNavClearWalkableMarks, "Erase any previously placed walkable positions.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
static void CommandNavCompressID( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CompressAllIDs();
}
static ConCommand sm_nav_compress_id( "sm_nav_compress_id", CommandNavCompressID, "Re-orders area and ladder ID's so they are continuous.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
#ifdef TERROR
void CommandNavShowLadderBounds( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	CFuncSimpleLadder *ladder = NULL;
	while( (ladder = dynamic_cast< CFuncSimpleLadder * >(gEntList.FindEntityByClassname( ladder, "func_simpleladder" ))) != NULL )
	{
		Vector mins, maxs;
		ladder->CollisionProp()->WorldSpaceSurroundingBounds( &mins, &maxs );
		ladder->m_debugOverlays |= OVERLAY_TEXT_BIT | OVERLAY_ABSBOX_BIT;
		NDebugOverlay::Box( vec3_origin, mins, maxs, 0, 255, 0, 0, 600 );
	}
}
static ConCommand nav_show_ladder_bounds( "nav_show_ladder_bounds", CommandNavShowLadderBounds, "Draws the bounding boxes of all func_ladders in the map.", FCVAR_GAMEDLL | FCVAR_CHEAT );
#endif

//--------------------------------------------------------------------------------------------------------------
static void CommandNavBuildLadder( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavBuildLadder();
}
static ConCommand sm_nav_build_ladder( "sm_nav_build_ladder", CommandNavBuildLadder, "Attempts to build a nav ladder on the climbable surface under the cursor.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------
static void NavEditClearAllAttributes( void )
{
	NavAttributeClearer clear( (NavAttributeType)0xFFFF );
	TheNavMesh->ForAllSelectedAreas( clear );
	TheNavMesh->ClearSelectedSet();
}
static ConCommand SMClearAllNavAttributes( "sm_wipe_nav_attributes", NavEditClearAllAttributes, "Clear all nav attributes of selected area.", FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------
bool NavAttributeToggler::operator() ( CNavArea *area )
{
	// only toggle if dealing with a single selected area
	if ( TheNavMesh->IsSelectedSetEmpty() && (area->GetAttributes() & m_attribute) != 0 )
	{
		area->SetAttributes( area->GetAttributes() & (~m_attribute) );
	}
	else
	{
		area->SetAttributes( area->GetAttributes() | m_attribute );
	}

	return true;
}


//--------------------------------------------------------------------------------------------------------
NavAttributeLookup TheNavAttributeTable[] =
{
	{ "CROUCH", NAV_MESH_CROUCH },
	{ "JUMP", NAV_MESH_JUMP },
	{ "PRECISE", NAV_MESH_PRECISE },
	{ "NO_JUMP", NAV_MESH_NO_JUMP },
	{ "STOP", NAV_MESH_STOP },
	{ "RUN", NAV_MESH_RUN },
	{ "WALK", NAV_MESH_WALK },
	{ "AVOID", NAV_MESH_AVOID },
	{ "TRANSIENT", NAV_MESH_TRANSIENT },
	{ "DONT_HIDE", NAV_MESH_DONT_HIDE },
	{ "STAND", NAV_MESH_STAND },
	{ "NO_AUTO_BLOCKERS", NAV_MESH_NO_AUTO_BLOCKERS },
	{ "STAIRS", NAV_MESH_STAIRS },
	{ "NO_MERGE", NAV_MESH_NO_MERGE },
	{ "OBSTACLE_TOP", NAV_MESH_OBSTACLE_TOP },
/*
#ifdef TERROR
	{ "PLAYERCLIP", (NavAttributeType)CNavArea::NAV_PLAYERCLIP },
	{ "BREAKABLEWALL", (NavAttributeType)CNavArea::NAV_BREAKABLEWALL },
#endif
*/
	{ NULL, NAV_MESH_INVALID }
};


/**
 * Can be used with any command that takes an attribute as its 2nd argument
 */
static int NavAttributeAutocomplete( const char *input, char commands[ COMMAND_COMPLETION_MAXITEMS ][ COMMAND_COMPLETION_ITEM_LENGTH ] )
{
	return 0; // disable this until the crash is resolved

	//if ( Q_strlen( input ) >= COMMAND_COMPLETION_ITEM_LENGTH )
	//{
	//	return 0;
	//}
	//
	//char command[ COMMAND_COMPLETION_ITEM_LENGTH+1 ];
	//Q_strncpy( command, input, sizeof( command ) );
	//
	//// skip to start of argument
	//char *partialArg = Q_strrchr( command, ' ' );
	//if ( partialArg == NULL )
	//{
	//	return 0;
	//}
	//
	//// chop command from partial argument
	//*partialArg = '\000';
	//++partialArg;
	//
	//int partialArgLength = Q_strlen( partialArg );

	//int count = 0;
	//for( unsigned int i=0; TheNavAttributeTable[i].name && count < COMMAND_COMPLETION_MAXITEMS; ++i )
	//{
	//	if ( !Q_strnicmp( TheNavAttributeTable[i].name, partialArg, partialArgLength ) )
	//	{
	//		// Add to the autocomplete array
	//		Q_snprintf( commands[ count++ ], COMMAND_COMPLETION_ITEM_LENGTH, "%s %s", command, TheNavAttributeTable[i].name );
	//	}
	//}

	//return count;
}


//--------------------------------------------------------------------------------------------------------
static NavAttributeType NameToNavAttribute( const char *name )
{
	for( unsigned int i=0; TheNavAttributeTable[i].name; ++i )
	{
		if ( !Q_stricmp( TheNavAttributeTable[i].name, name ) )
		{
			return TheNavAttributeTable[i].attribute;
		}
	}
	
	return (NavAttributeType)0;
}


//--------------------------------------------------------------------------------------------------------
#if SOURCE_ENGINE >= SE_ORANGEBOX
void NavEditClearAttribute(const CCommand& args)
#else
void NavEditClearAttribute(void)
#endif // SOURCE_ENGINE >= SE_ORANGEBOX
{
	DECLARE_COMMAND_ARGS;

	if ( args.ArgC() != 2 )
	{
		Msg( "Usage: %s <attribute>\n", args[0] );
		return;
	}
	
	NavAttributeType attribute = NameToNavAttribute( args[1] );

	if ( attribute != 0 )
	{
		NavAttributeClearer clear( attribute );
		TheNavMesh->ForAllSelectedAreas( clear );
		TheNavMesh->ClearSelectedSet();
		return;
	}
	
	Msg( "Unknown attribute '%s'", args[1] );		
}
static ConCommand SMNavClearAttribute( "sm_nav_clear_attribute", NavEditClearAttribute, "Remove given nav attribute from all areas in the selected set.", FCVAR_CHEAT);


//--------------------------------------------------------------------------------------------------------
#if SOURCE_ENGINE >= SE_ORANGEBOX
void NavEditMarkAttribute(const CCommand& args)
#else
void NavEditMarkAttribute(void)
#endif // SOURCE_ENGINE >= SE_ORANGEBOX
{
	DECLARE_COMMAND_ARGS;

	if ( args.ArgC() != 2 )
	{
		Msg( "Usage: %s <attribute>\n", args[0] );
		return;
	}

	NavAttributeType attribute = NameToNavAttribute( args[1] );

	if ( attribute != 0 )
	{
		NavAttributeSetter setter( attribute );	
		TheNavMesh->ForAllSelectedAreas( setter );
		TheNavMesh->ClearSelectedSet();
		return;
	}

	Msg( "Unknown attribute '%s'", args[1] );		
}
static ConCommand SMNavMarkAttribute( "sm_nav_mark_attribute", NavEditMarkAttribute, "Set nav attribute for all areas in the selected set.", FCVAR_CHEAT, NavAttributeAutocomplete );


/* IN PROGRESS:
//--------------------------------------------------------------------------------------------------------------
void CommandNavPickArea( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavPickArea();
}
static ConCommand nav_pick_area( "nav_pick_area", CommandNavPickArea, "Marks an area (and corner) based on the surface under the cursor.", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavResizeHorizontal( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavResizeHorizontal();
}
static ConCommand nav_resize_horizontal( "nav_resize_horizontal", CommandNavResizeHorizontal, "TODO", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavResizeVertical( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavResizeVertical();
}
static ConCommand nav_resize_vertical( "nav_resize_vertical", CommandNavResizeVertical, "TODO", FCVAR_GAMEDLL | FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
void CommandNavResizeEnd( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	TheNavMesh->CommandNavResizeEnd();
}
static ConCommand nav_resize_end( "nav_resize_end", CommandNavResizeEnd, "TODO", FCVAR_GAMEDLL | FCVAR_CHEAT );
*/


//--------------------------------------------------------------------------------------------------------------
/**
 * Destroy ladder representations
 */
void CNavMesh::DestroyLadders( void )
{
	for ( int i=0; i<m_ladders.Count(); ++i )
	{
		OnEditDestroyNotify( m_ladders[i] );
		delete m_ladders[i];
	}

	m_ladders.RemoveAll();

	m_markedLadder = nullptr;
	m_selectedLadder = nullptr;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Strip the "analyzed" data out of all navigation areas
 */
void CNavMesh::StripNavigationAreas( void )
{
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		area->Strip();
	}

	m_isAnalyzed = false;
}

//--------------------------------------------------------------------------------------------------------------

HidingSpotVector TheHidingSpots;


//--------------------------------------------------------------------------------------------------------------
/**
 * Hiding Spot factory
 */
HidingSpot *CNavMesh::CreateHidingSpot( void ) const
{
	return new HidingSpot;
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::DestroyHidingSpots( void )
{
	// remove all hiding spot references from the nav areas
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		area->m_hidingSpots.clear();
	}

	HidingSpot::m_nextID = 0;

	for (auto spot : TheHidingSpots)
	{
		delete spot;
	}

	TheHidingSpots.clear();
}

//--------------------------------------------------------------------------------------------------------------
//--------------------------------------------------------------------------------------------------------------
/**
 * Construct a Hiding Spot.  Assign a unique ID which may be overwritten if loaded.
 */
HidingSpot::HidingSpot( void )
{
	m_pos = Vector( 0, 0, 0 );
	m_id = m_nextID++;
	m_marker = 0;
	m_flags = 0;
	m_area = nullptr;

	TheHidingSpots.push_back(this);
}


//--------------------------------------------------------------------------------------------------------------
void HidingSpot::Save(std::fstream& filestream, uint32_t version)
{
	filestream.write(reinterpret_cast<char*>(&m_id), sizeof(m_id));
	filestream.write(reinterpret_cast<char*>(&m_pos), sizeof(Vector));
	filestream.write(reinterpret_cast<char*>(&m_flags), sizeof(m_flags));
}


//--------------------------------------------------------------------------------------------------------------
void HidingSpot::Load(std::fstream& filestream, uint32_t version)
{
	filestream.read(reinterpret_cast<char*>(&m_id), sizeof(m_id));
	filestream.read(reinterpret_cast<char*>(&m_pos), sizeof(Vector));
	filestream.read(reinterpret_cast<char*>(&m_flags), sizeof(m_flags));

	// update next ID to avoid ID collisions by later spots
	if (m_id >= m_nextID)
		m_nextID = m_id+1;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Hiding Spot post-load processing
 */
NavErrorType HidingSpot::PostLoad( void )
{
	// set our area
	m_area = TheNavMesh->GetNavArea( m_pos + Vector( 0, 0, navgenparams->half_human_height ) );

	if ( !m_area )
	{
		smutils->LogError(myself, "HidingSpot::PostLoad A Hiding Spot is off of the Nav Mesh at setpos %.0f %.0f %.0f", m_pos.x, m_pos.y, m_pos.z);
	}

	return NAV_OK;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Given a HidingSpot ID, return the associated HidingSpot
 */
HidingSpot *GetHidingSpotByID( unsigned int id )
{
	for (auto spot : TheHidingSpots)
	{
		if (spot->GetID() == id)
		{
			return spot;
		}
	}

	return nullptr;
}


//--------------------------------------------------------------------------------------------------------
// invoked when the area becomes blocked
void CNavMesh::OnAreaBlocked( CNavArea *area )
{
	if ( !m_blockedAreas.HasElement( area ) )
	{
		m_blockedAreas.AddToTail( area );
	}
}


//--------------------------------------------------------------------------------------------------------
// invoked when the area becomes un-blocked
void CNavMesh::OnAreaUnblocked( CNavArea *area )
{
	m_blockedAreas.FindAndRemove( area );
}


//--------------------------------------------------------------------------------------------------------
void CNavMesh::UpdateBlockedAreas( void )
{
	for ( int i=0; i<m_blockedAreas.Count(); ++i )
	{
		CNavArea *area = m_blockedAreas[i];
		area->UpdateBlocked();
	}
}

void CNavMesh::UpdateNavBlockers()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CNavMesh::UpdateNavBlockers", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (m_updateNavBlockersTimer.IsElapsed())
	{
		// Remove any blocker that is no longer valid
		m_navblockers.erase(std::remove_if(m_navblockers.begin(), m_navblockers.end(), [](const std::unique_ptr<INavBlocker>& blocker) {
			return !blocker->IsValid();
		}), m_navblockers.end());

		std::for_each(m_navblockers.begin(), m_navblockers.end(), [](std::unique_ptr<INavBlocker>& blocker) {
			blocker->Update();
		});

		m_updateNavBlockersTimer.Start(NAV_BLOCKERS_UPDATE_INTERVAL);
	}
}

void CNavMesh::UpdateNavPathCostModifiers()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CNavMesh::UpdateNavPathCostModifiers", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (m_updateNavPathCostModsTimer.IsElapsed())
	{
		m_navcostmods.erase(std::remove_if(m_navcostmods.begin(), m_navcostmods.end(), [](const std::unique_ptr<INavPathCostMod>& mod) {
			return !mod->IsValid();
		}), m_navcostmods.end());

		std::for_each(m_navcostmods.begin(), m_navcostmods.end(), [](std::unique_ptr<INavPathCostMod>& mod) {
			mod->OnUpdate();
		});

		m_updateNavPathCostModsTimer.Start(INavPathCostMod::UPDATE_RATE);
	}
}

//--------------------------------------------------------------------------------------------------------
void CNavMesh::RegisterAvoidanceObstacle( INavAvoidanceObstacle *obstruction )
{
	auto it = std::find_if(m_avoidanceObstacles.begin(), m_avoidanceObstacles.end(), [&obstruction](const std::unique_ptr<INavAvoidanceObstacle>& object) {
		return object.get() == obstruction;
	});

	if (it == m_avoidanceObstacles.end())
	{
		m_avoidanceObstacles.emplace_back(obstruction);
	}
}


//--------------------------------------------------------------------------------------------------------
void CNavMesh::UnregisterAvoidanceObstacle( INavAvoidanceObstacle *obstruction )
{
	auto it = std::remove_if(m_avoidanceObstacles.begin(), m_avoidanceObstacles.end(), [&obstruction](const std::unique_ptr<INavAvoidanceObstacle>& object) {
		return object.get() == obstruction;
	});

	m_avoidanceObstacles.erase(it, m_avoidanceObstacles.end());
}

//--------------------------------------------------------------------------------------------------------
// invoked when the area becomes blocked
void CNavMesh::OnAvoidanceObstacleEnteredArea( CNavArea *area )
{
	EXT_ASSERT(area != nullptr, "OnAvoidanceObstacleEnteredArea called with NULL area!");

	if (m_avoidanceObstacleAreas.find(area->GetID()) == m_avoidanceObstacleAreas.end())
	{
		m_avoidanceObstacleAreas.try_emplace(area->GetID(), area);
	}
}

//--------------------------------------------------------------------------------------------------------
// invoked when the area becomes un-blocked
void CNavMesh::OnAvoidanceObstacleLeftArea( CNavArea *area )
{
	m_avoidanceObstacleAreas.erase(area->GetID());
}


//--------------------------------------------------------------------------------------------------------
void CNavMesh::UpdateAvoidanceObstacleAreas( void )
{
	std::vector<unsigned int> to_remove;

	for (const auto& [id, area] : m_avoidanceObstacleAreas)
	{
		if (!area->UpdateAvoidanceObstacles())
		{
			to_remove.push_back(id);
		}
	}

	for (const unsigned int& id : to_remove)
	{
		m_avoidanceObstacleAreas.erase(id);
	}
}

void CNavMesh::OnRoundRestart_AvoidanceObstacles(void)
{
	m_avoidanceObstacleAreas.clear();

	for (auto& ptr : m_avoidanceObstacles)
	{
		if (ptr->IsValid())
		{
			ptr->OnRoundRestart();
		}
	}
}

void CNavMesh::OnRecomputeInternalData_AvoidanceObstacles(void)
{
	for (auto& ptr : m_avoidanceObstacles)
	{
		if (ptr->IsValid())
		{
			ptr->OnRecomputeInternalData();
		}
	}
}

//--------------------------------------------------------------------------------------------------------
void CNavMesh::BeginVisibilityComputations( void )
{
}

//--------------------------------------------------------------------------------------------------------
/**
 * Invoked when custom analysis step is complete
 */
void CNavMesh::EndVisibilityComputations( void )
{
}

//--------------------------------------------------------------------------------------------------------------
CNavArea *CNavMesh::CreateArea( void ) const
{
	return new CNavArea(GetNavPlace());
}

//--------------------------------------------------------------------------------------------------------------
void CNavMesh::DestroyArea( CNavArea *pArea ) const
{
	delete pArea;
}

CNavLadder* CNavMesh::CreateLadder() const
{
	return new CNavLadder;
}

void CNavMesh::ComputeDoorBlockers()
{
	auto func = [this](int index, edict_t* edict, CBaseEntity* entity) {
		if (entity)
		{
			CDoorNavBlocker* blocker = this->CreateDoorBlocker();
			blocker->Init(entity);
			blocker->Register();
		}

		return true;
	};

	UtilHelpers::ForEachEntityOfClassname("func_door*", func);
	UtilHelpers::ForEachEntityOfClassname("prop_door_rotating", func);

	auto& extradoors = GetMapSettings()->GetAdditionalDoorClassnames();

	for (auto& classname : extradoors)
	{
		UtilHelpers::ForEachEntityOfClassname(classname.c_str(), func);
	}
}

void CNavMesh::ComputeBreakableBlockers()
{
	if (m_noAutoBreakables) { return; }

	auto func = [this](int index, edict_t* edict, CBaseEntity* entity) {
		if (entity)
		{
			CFuncBreakableNavBlocker* blocker = this->CreateBreakableBlocker();
			blocker->Init(entity);
			blocker->Register();
		}

		return true;
	};

	UtilHelpers::ForEachEntityOfClassname("func_breakable", func);
}

void CNavMesh::ComputeFuncBrushBlockers()
{
	auto func = [this](int index, edict_t* edict, CBaseEntity* entity) {
		if (entity)
		{
			CFuncBrushNavBlocker* blocker = this->CreateBrushBlocker();
			blocker->Init(entity);
			blocker->Register();
		}

		return true;
	};

	UtilHelpers::ForEachEntityOfClassname("func_brush", func);
}

void CNavMesh::ComputePhysPropsAvoidanceObstacles()
{
	auto func = [this](int index, edict_t* edict, CBaseEntity* entity) {
		if (entity)
		{
			int collisiongroup = reinterpret_cast<IServerEntity*>(entity)->GetCollideable()->GetCollisionGroup();

			// skip props with COLLISION_GROUP_DEBRIS collision group
			if (collisiongroup == static_cast<int>(Collision_Group_t::COLLISION_GROUP_DEBRIS))
			{
				return true;
			}

			this->CreateEntityAvoidanceObstacle(entity);
		}

		return true;
	};

	UtilHelpers::ForEachEntityOfClassname("prop_phys*", func);
}

std::shared_ptr<CWaypoint> CNavMesh::CreateWaypoint() const
{
	return std::make_shared<CWaypoint>();
}

std::shared_ptr<CNavVolume> CNavMesh::CreateVolume() const
{
	return std::make_shared<CNavVolume>();
}

std::shared_ptr<CNavElevator> CNavMesh::CreateElevator() const
{
	return std::make_shared<CNavElevator>();
}

std::shared_ptr<CNavPrerequisite> CNavMesh::CreatePrerequisite() const
{
	return std::make_shared<CNavPrerequisite>();
}

CDoorNavBlocker* CNavMesh::CreateDoorBlocker() const
{
	return new CDoorNavBlocker;
}

CFuncBreakableNavBlocker* CNavMesh::CreateBreakableBlocker() const
{
	return new CFuncBreakableNavBlocker;
}

CFuncBrushNavBlocker* CNavMesh::CreateBrushBlocker() const
{
	return new CFuncBrushNavBlocker;
}

void CNavMesh::RebuildWaypointMap()
{
	std::unordered_map<WaypointID, std::shared_ptr<CWaypoint>> temp;
	temp.reserve(m_waypoints.size());
	temp.swap(m_waypoints);

	m_waypoints.clear();

	for (auto& wpt : temp)
	{
		m_waypoints[wpt.second->GetID()] = std::move(wpt.second);
	}

	temp.clear();
}

void CNavMesh::RebuildVolumeMap()
{
	std::unordered_map<unsigned int, std::shared_ptr<CNavVolume>> temp;
	temp.reserve(m_volumes.size());
	temp.swap(m_volumes);

	m_volumes.clear();

	for (auto& volume : temp)
	{
		m_volumes[volume.second->GetID()] = std::move(volume.second);
	}

	temp.clear();
}

void CNavMesh::RebuildElevatorMap()
{
	std::unordered_map<unsigned int, std::shared_ptr<CNavElevator>> temp;
	temp.reserve(m_elevators.size());
	temp.swap(m_elevators);

	m_elevators.clear();

	for (auto& elevator : temp)
	{
		m_elevators[elevator.second->GetID()] = std::move(elevator.second);
	}

	temp.clear();
}

void CNavMesh::RebuildPrerequisiteMap()
{
	std::unordered_map<unsigned int, std::shared_ptr<CNavPrerequisite>> temp;
	temp.reserve(m_prerequisites.size());
	temp.swap(m_prerequisites);

	m_prerequisites.clear();

	for (auto& prerequisite : temp)
	{
		m_prerequisites[prerequisite.second->GetID()] = std::move(prerequisite.second);
	}

	temp.clear();
}

void CNavMesh::CompressAllIDs()
{
	CNavArea::CompressIDs(TheNavMesh);
	CNavLadder::CompressIDs(TheNavMesh);
	CompressWaypointsIDs();
	CompressVolumesIDs();
	CompressElevatorsIDs();
	CompressPrerequisiteIDs();
}

void CNavMesh::ShiftAllIDsToTop()
{
	unsigned int top = 1U;

	FOR_EACH_VEC(TheNavAreas, it)
	{
		CNavArea* area = TheNavAreas[it];
		
		if (area->GetID() >= top)
		{
			top = area->GetID() + 1U;
		}
	}

	CNavArea::m_nextID = top;
	top = 1U;

	FOR_EACH_VEC(m_ladders, it)
	{
		CNavLadder* ladder = m_ladders[it];

		if (ladder->GetID() >= top)
		{
			top = ladder->GetID() + 1U;
		}
	}

	CNavLadder::m_nextID = top;
	top = 1U;
	WaypointID wpTop = 1U;

	for (auto& waypoint : m_waypoints)
	{
		if (waypoint.second->GetID() >= wpTop)
		{
			wpTop = waypoint.second->GetID() + 1U;
		}
	}

	CWaypoint::g_NextWaypointID = wpTop;

	for (auto& volume : m_volumes)
	{
		if (volume.second->GetID() >= top)
		{
			top = volume.second->GetID() + 1U;
		}
	}

	CNavVolume::s_nextID = top;
	top = 1U;

	for (auto& elevator : m_elevators)
	{
		if (elevator.second->GetID() >= top)
		{
			top = elevator.second->GetID() + 1U;
		}
	}

	CNavElevator::s_nextID = top;
	top = 1U;

	for (auto& prereq : m_prerequisites)
	{
		if (prereq.second->GetID() >= top)
		{
			top = prereq.second->GetID() + 1U;
		}
	}

	CNavPrerequisite::s_nextID = top;

#ifdef EXT_DEBUG
	META_CONPRINTF("Top area ID: %u\n", CNavArea::m_nextID);
	META_CONPRINTF("Top ladder ID: %u\n", CNavLadder::m_nextID);
	META_CONPRINTF("Top waypoint ID: %u\n", CWaypoint::g_NextWaypointID);
	META_CONPRINTF("Top volume ID: %u\n", CNavVolume::s_nextID);
	META_CONPRINTF("Top elevator ID: %u\n", CNavElevator::s_nextID);
	META_CONPRINTF("Top prerequisite ID: %u\n", CNavPrerequisite::s_nextID);
#endif // EXT_DEBUG
}

void CNavMesh::RemovePathCostModifier(const INavPathCostMod* pathcostmod)
{
	for (auto it = m_navcostmods.begin(); it != m_navcostmods.end(); it++)
	{
		const INavPathCostMod* ptr = it->get();

		if (ptr == pathcostmod)
		{
			m_navcostmods.erase(it);
			return;
		}
	}
}

std::optional<const std::shared_ptr<CWaypoint>> CNavMesh::AddWaypoint(const Vector& origin)
{
	std::shared_ptr<CWaypoint> wpt = CreateWaypoint();

	if (m_waypoints.count(wpt->GetID()) > 0)
	{
#ifdef EXT_DEBUG
		Warning("CNavMesh::AddWaypoint duplicate waypoint ID %i\n", wpt->GetID());
#endif // EXT_DEBUG

		return std::nullopt;
	}

	wpt->SetOrigin(origin);
	wpt->FindNavArea();
	m_waypoints[wpt->GetID()] = wpt;

	return wpt;
}

std::optional<const std::shared_ptr<CNavVolume>> CNavMesh::AddNavVolume(const Vector& origin)
{
	std::shared_ptr<CNavVolume> volume = CreateVolume();

	if (m_volumes.count(volume->GetID()) > 0)
	{
#ifdef EXT_DEBUG
		Warning("CNavMesh::AddNavVolume duplicate volume ID %i\n", volume->GetID());
#endif // EXT_DEBUG

		return std::nullopt;
	}

	volume->SetOrigin(origin);
	Vector mins(-64.0f, -64.0f, 0.0f);
	Vector maxs(64.0f, 64.0f, 64.0f);
	volume->SetBounds(mins, maxs);

	m_volumes[volume->GetID()] = volume;
	return volume;
}

std::optional<const std::shared_ptr<CNavElevator>> CNavMesh::AddNavElevator(CBaseEntity* elevator)
{
	std::shared_ptr<CNavElevator> navelev = CreateElevator();

	if (m_elevators.count(navelev->GetID()) > 0)
	{
#ifdef EXT_DEBUG
		Warning("CNavMesh::AddNavElevator duplicate elevator ID %i\n", navelev->GetID());
#endif // EXT_DEBUG

		return std::nullopt;
	}

	// entity will be null when loading from a save
	if (elevator != nullptr)
	{
		navelev->AssignElevatorEntity(elevator);
	}

	m_elevators[navelev->GetID()] = navelev;
	return navelev;
}

void CNavMesh::RemoveWaypoint(CWaypoint* wpt)
{
	WaypointID key = wpt->GetID();

	if (m_waypoints.count(key) == 0)
	{
		Warning("Waypoint %i is a stray!\n", key);
		return; // Stray waypoint? (Reminder that waypoints are always created as shared_ptr)
	}

	for (auto& pair : m_waypoints)
	{
		auto& other = pair.second;

		if (other->GetID() == key)
			continue; // skip self

		other->NotifyWaypointDestruction(wpt);
	}

	m_waypoints.erase(key);
}

void CNavMesh::RemoveAllWaypoints()
{
	m_selectedWaypoint = nullptr;
	m_waypoints.clear();
}

void CNavMesh::RemoveSelectedVolume()
{
	if (!m_selectedVolume)
	{
		return;
	}

	unsigned int key = m_selectedVolume->GetID();
	m_volumes.erase(key);
	m_selectedVolume = nullptr;
}

void CNavMesh::SetSelectedVolume(CNavVolume* volume)
{
	if (volume == nullptr)
	{
		m_selectedVolume = nullptr;
	}

	for (auto& i : m_volumes)
	{
		if (i.second.get() == volume)
		{
			m_selectedVolume = i.second;
			return;
		}
	}
}

std::optional<const std::shared_ptr<CNavPrerequisite>> CNavMesh::AddNavPrerequisite(const Vector* origin)
{
	std::shared_ptr<CNavPrerequisite> prereq = CreatePrerequisite();

	if (m_prerequisites.count(prereq->GetID()) > 0)
	{
#ifdef EXT_DEBUG
		Warning("CNavMesh::AddNavPrerequisite duplicate prerequisite ID %i\n", prereq->GetID());
#endif // EXT_DEBUG

		return std::nullopt;
	}

	if (origin)
	{
		prereq->SetOrigin(*origin);
	}

	m_prerequisites[prereq->GetID()] = prereq;
	return prereq;
}

void CNavMesh::CompressWaypointsIDs()
{
	CWaypoint::g_NextWaypointID = 0;

	for (auto& pair : m_waypoints)
	{
		auto& wpt = pair.second;
		wpt->m_ID = CWaypoint::g_NextWaypointID;
		CWaypoint::g_NextWaypointID++;
	}

	RebuildWaypointMap();
}

void CNavMesh::CompressVolumesIDs()
{
	CNavVolume::s_nextID = 0;

	for (auto& pair : m_volumes)
	{
		auto& volume = pair.second;
		volume->m_id = CNavVolume::s_nextID;
		CNavVolume::s_nextID++;
	}


	RebuildVolumeMap();
}

void CNavMesh::CompressElevatorsIDs()
{
	CNavElevator::s_nextID = 0;

	for (auto& pair : m_elevators)
	{
		auto& elevator = pair.second;
		elevator->m_id = CNavElevator::s_nextID;
		CNavElevator::s_nextID++;
	}

	RebuildElevatorMap();
}

void CNavMesh::SetSelectedElevator(CNavElevator* elevator)
{
	if (elevator == nullptr)
	{
		m_selectedElevator = nullptr;
	}

	if (m_selectedElevator.get() == elevator)
	{
		m_selectedElevator = nullptr;
	}

	for (auto& pair : m_elevators)
	{
		if (pair.second.get() == elevator)
		{
			m_selectedElevator = pair.second;
			Msg("Selected elevator %i\n", pair.second->GetID());
			return;
		}
	}
}

void CNavMesh::SelectNearestWaypoint(const Vector& start)
{
	std::shared_ptr<CWaypoint> nearest = nullptr;
	float best = 99999999.0f;

	std::for_each(m_waypoints.begin(), m_waypoints.end(), [&nearest, &best, &start](const std::pair<WaypointID, std::shared_ptr<CWaypoint>>& object) {

		float distance = (object.second->GetOrigin() - start).Length();

		if (distance <= CWaypoint::WAYPOINT_DELETE_SEARCH_DIST && distance < best)
		{
			nearest = object.second;
			best = distance;
		}
	});

	if (nearest)
	{
		m_selectedWaypoint = nearest;
		Msg("Selected waypoint %i\n", nearest->GetID());
	}
	else
	{
		Msg("No waypoint found!\n");
	}

}

void CNavMesh::SelectWaypointofID(WaypointID id)
{
	auto wpt = GetWaypointOfID<CWaypoint>(id);

	if (wpt.has_value())
	{
		m_selectedWaypoint = wpt.value();
		Msg("Selected waypoint %i \n", id);
		return;
	}

	Warning("Waypoint of ID %i not found! \n", id);
}

void CNavMesh::SelectNearestElevator(const Vector& point)
{
	float dist = FLT_MAX;
	std::shared_ptr<CNavElevator> nearest = nullptr;

	std::for_each(m_elevators.begin(), m_elevators.end(), [&dist, &nearest, &point](const std::pair<unsigned int, std::shared_ptr<CNavElevator>>& object) {
		float d = (object.second->GetElevatorOrigin() - point).Length();

		if (d < dist)
		{
			dist = d;
			nearest = object.second;
		}
	});

	if (nearest != nullptr)
	{
		Msg("Selected elevator #%i\n", nearest->GetID());
	}

	m_selectedElevator = nearest;
}

void CNavMesh::DeleteElevator(CNavElevator* elevator)
{
	m_selectedElevator = nullptr;

	unsigned int id = elevator->GetID();
	m_elevators.erase(id);
}

void CNavMesh::SetSelectedPrerequisite(CNavPrerequisite* prereq)
{
	if (prereq == nullptr)
	{
		m_selectedPrerequisite = nullptr;
		return;
	}

	for (auto& pair : m_prerequisites)
	{
		if (pair.second.get() == prereq)
		{
			m_selectedPrerequisite = pair.second;
			return;
		}
	}
}

bool CNavMesh::SelectPrerequisiteByID(unsigned int id)
{
	auto it = m_prerequisites.find(id);

	if (it == m_prerequisites.end())
	{
		return false;
	}

	m_selectedPrerequisite = it->second;
	return true;
}

void CNavMesh::SelectNearestPrerequisite(const Vector& point)
{
	float best = 9999999.0f;

	for (auto& pair : m_prerequisites)
	{
		const Vector& end = pair.second->GetOrigin();
		float range = (point - end).Length();
		
		if (range < best)
		{
			m_selectedPrerequisite = pair.second;
			best = range;
		}
	}
}

void CNavMesh::DeletePrerequisite(CNavPrerequisite* prereq)
{
	unsigned int id = prereq->GetID();
	m_prerequisites.erase(id);
	m_selectedPrerequisite = nullptr;
}

void CNavMesh::CompressPrerequisiteIDs()
{
	CNavPrerequisite::s_nextID = 0;

	for (auto& pair : m_prerequisites)
	{
		pair.second->m_id = CNavPrerequisite::s_nextID;
		CNavPrerequisite::s_nextID++;
	}

	RebuildPrerequisiteMap();
}

static ConVar sm_nav_force_climbable("sm_nav_force_climbable", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "If enabled, forces the current surface to be climbable.");

bool CNavMesh::IsClimbableSurface(const trace_t& tr) const
{
	/*
	* This function is called by CNavMesh::FindActiveNavArea to set the value of CNavMesh::m_climbableSurface
	* Ladders are an example of a climable surface
	*/

	if (sm_nav_force_climbable.GetBool()) { return true; }

	bool climbable = false;

	climbable = physprops->GetSurfaceData(tr.surface.surfaceProps)->game.climbable != 0;

	if (!climbable)
	{
		climbable = (tr.contents & CONTENTS_LADDER) != 0;
	}

	if (climbable)
	{
		// check if we're on the same plane as the original point when we're building a ladder
		if (IsEditMode(CREATING_LADDER))
		{
			if (m_surfaceNormal != m_ladderNormal)
			{
				climbable = false;
			}
		}

		if (m_surfaceNormal.z > 0.9f)
		{
			climbable = false; // don't try to build ladders on flat ground
		}
	}

	return climbable;
}
void CNavMesh::NotifyDangerousEditCommandWasUsed()
{
	m_isInDangerousState = true;
	extmanager->RemoveAllBots("Nav Mesh was edited, removing all bots.");
}

void CNavMesh::CollectAreasTouchingEntity(CBaseEntity* entity, const bool centerOnly, std::vector<CNavArea*>& output)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CNavMesh::CollectAreasTouchingEntity", "NavBot");
#endif // EXT_VPROF_ENABLED

	std::vector<CNavArea*> areas;
	Extent extent{ entity };
	ICollideable* collider = reinterpret_cast<IServerUnknown*>(entity)->GetCollideable();

	extent.lo.z -= navgenparams->half_human_height;
	extent.hi.z += navgenparams->half_human_height;

	// Collects areas within the entity's bounds
	CollectAreasOverlappingExtent<CNavArea>(extent, areas);

	// Use engine trace to filter which areas are actually touching the entity
	Ray_t ray;
	trace_t tr;
	Vector pos;

	for (CNavArea* area : areas)
	{
		pos = area->GetCenter();
		pos.z += navgenparams->half_human_height;
		ray.Init(pos, pos);
		enginetrace->ClipRayToCollideable(ray, MASK_ALL, collider, &tr);

		if (tr.startsolid)
		{
			output.push_back(area);
			continue;
		}

		if (centerOnly) { continue; }

		for (int c = 0; c < static_cast<int>(NavCornerType::NUM_CORNERS); c++)
		{
			pos = area->GetCorner(static_cast<NavCornerType>(c));
			pos.z += navgenparams->half_human_height;

			ray.Init(pos, pos);
			enginetrace->ClipRayToCollideable(ray, MASK_ALL, collider, &tr);

			if (tr.startsolid)
			{
				output.push_back(area);
				continue;
			}
		}
	}
}

void CNavMesh::CollectAreasTouchingEntity(CBaseEntity* entity, std::vector<CNavArea*>& output)
{
	std::vector<CNavArea*> areas;
	Extent extent{ entity };

	extent.lo.z -= navgenparams->half_human_height;
	extent.hi.z += navgenparams->half_human_height;

	// Collects areas within the entity's bounds
	CollectAreasOverlappingExtent<CNavArea>(extent, areas);

	for (CNavArea* area : areas)
	{
		if (area->IsCollidingWith(entity, navgenparams->human_crouch_height, false))
		{
			output.push_back(area);
		}
	}
}

void CNavMesh::RegisterNavBlocker(INavBlocker* blocker)
{
	m_navblockers.emplace_back(blocker);
	blocker->PostRegister();
}

void CNavMesh::UnregisterNavBlocker(INavBlocker* blocker)
{
	INavBlocker::NotifyBlockerDestruction<CNavArea> functor{ blocker };
	CNavMesh::ForAllAreas<decltype(functor)>(functor);

	m_navblockers.erase(std::remove_if(m_navblockers.begin(), m_navblockers.end(), [&blocker](const std::unique_ptr<INavBlocker>& obj) {
		return obj.get() == blocker;
	}), m_navblockers.end());
}

void CNavMesh::DestroyAllNavBlockers()
{
	m_navblockers.clear();
}

INavEntityAvoidanceObstacle* CNavMesh::CreateEntityAvoidanceObstacle(CBaseEntity* entity)
{
	std::uintptr_t key = reinterpret_cast<std::uintptr_t>(entity);
	if (m_entityAvoidanceObstacles.find(key) != m_entityAvoidanceObstacles.end())
	{
		return nullptr;
	}

	CNavEntityAvoidanceObstacle* obstruction = new CNavEntityAvoidanceObstacle(entity);
	RegisterEntityAvoidanceObstacle(key, obstruction);
	RegisterAvoidanceObstacle(obstruction);
	return obstruction;
}

void CNavMesh::ComputeInternalData()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CNavMesh::ComputeInternalData", "NavBotExpensive");
#endif // EXT_VPROF_ENABLED

	m_navblockers.erase(std::remove_if(m_navblockers.begin(), m_navblockers.end(), [](const std::unique_ptr<INavBlocker>& blocker) {
		return blocker->RemoveOnRecompute();
	}), m_navblockers.end());

	std::for_each(m_navblockers.begin(), m_navblockers.end(), [](std::unique_ptr<INavBlocker>& blocker) {
		blocker->OnRecomputeInternalData();
	});

	OnRecomputeInternalData_AvoidanceObstacles();
	ComputeDoorBlockers();
	ComputeBreakableBlockers();
	ComputeFuncBrushBlockers();
	ComputePhysPropsAvoidanceObstacles();
}

void NavNotifyClientsOfReload::operator()(CBaseExtPlayer* player)
{
	player->ClearLastKnownNavArea();

	if (player->MyBotPointer() != nullptr)
	{
		player->MyBotPointer()->Reset();
	}
}

void CNavMesh::CommandNavDebugAutoBlockers()
{
	std::for_each(m_navblockers.begin(), m_navblockers.end(), [](std::unique_ptr<INavBlocker>& blocker) {
		META_CONPRINTF("Nav Blocker: \"%s\". Valid: %s. Status (ANY TEAM): %s \n",
			blocker->GetName(), 
			UtilHelpers::textformat::FormatBool(blocker->IsValid()), 
			blocker->IsBlocked(NAV_TEAM_ANY) ? "BLOCKED" : "UNBLOCKED");
		blocker->PrintDebugInfo();
	});
}

CON_COMMAND_F(sm_nav_import, "Imports an existing official navigation mesh.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	TheNavMesh->ImportFromGame();
}

CON_COMMAND_F(sm_nav_rcbot2_import, "Imports waypoints from RCBot2", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	TheNavMesh->ImportWaypointsFromRCBot2();
}

CON_COMMAND_F(sm_nav_debug_blockers, "Shows debug information of nav blockers.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	TheNavMesh->CommandNavDebugAutoBlockers();
}
