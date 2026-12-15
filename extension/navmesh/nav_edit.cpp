//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//
// nav_edit.cpp
// Implementation of Navigation Mesh edit mode
// Author: Michael Booth, 2003-2004

#include NAVBOT_PCH_FILE

#include <mods/basemod.h>
#include <mods/modhelpers.h>
#include <entities/baseentity.h>
#include "nav_trace.h"
#include "nav_mesh.h"
#include "nav_waypoint.h"
#include "nav_volume.h"
#include "nav_prereq.h"
#include "nav_entities.h"
#include "nav_pathfind.h"
#include "nav_node.h"
#include "nav_colors.h"
#include <util/helpers.h>
#include <util/entprops.h>
#include <sdkports/debugoverlay_shared.h>
#include <sdkports/sdk_traces.h>
#include <sdkports/sdk_utils.h>
#include <entities/worldspawn.h>
#include "Color.h"
#include <sdkports/sdk_collisionutils.h>
#ifdef TERROR
#include "TerrorShared.h"
#endif

#ifdef DOTA_SERVER_DLL
#include "dota_npc_base.h"
#include "dota_player.h"
#endif

ConVar sm_nav_show_area_info( "sm_nav_show_area_info", "0.5", FCVAR_CHEAT, "Duration in seconds to show nav area ID and attributes while editing" );
ConVar sm_nav_snap_to_grid( "sm_nav_snap_to_grid", "0", FCVAR_CHEAT, "Snap to the nav generation grid when creating new nav areas" );
ConVar sm_nav_create_place_on_ground( "sm_nav_create_place_on_ground", "0", FCVAR_CHEAT, "If true, nav areas will be placed flush with the ground when created by hand." );
#ifdef DEBUG
ConVar sm_nav_draw_limit( "sm_nav_draw_limit", "50", FCVAR_CHEAT, "The maximum number of areas to draw in edit mode" );
#else
ConVar sm_nav_draw_limit( "sm_nav_draw_limit", "500", FCVAR_CHEAT, "The maximum number of areas to draw in edit mode" );
#endif
ConVar sm_nav_solid_props( "sm_nav_solid_props", "0", FCVAR_CHEAT, "Make props solid to nav generation/editing" );
ConVar sm_nav_create_area_at_feet( "sm_nav_create_area_at_feet", "0", FCVAR_CHEAT, "Anchor nav_begin_area Z to editing player's feet" );

ConVar sm_nav_drag_selection_volume_zmax_offset( "sm_nav_drag_selection_volume_zmax_offset", "32", FCVAR_CHEAT, "The offset of the nav drag volume top from center" );
ConVar sm_nav_drag_selection_volume_zmin_offset( "sm_nav_drag_selection_volume_zmin_offset", "32", FCVAR_CHEAT, "The offset of the nav drag volume bottom from center" );
ConVar sm_nav_show_blocked_filter("sm_nav_show_blocked_filter", "0", FCVAR_CHEAT | FCVAR_GAMEDLL, "If enabled, only show areas as blocked if they are blocked for your current team");

extern NavAreaVector TheNavAreas;

Color s_dragSelectionSetAddColor( 100, 255, 100, 96 );
Color s_dragSelectionSetDeleteColor( 255, 100, 100, 96 );

#if DEBUG_NAV_NODES
extern ConVar sm_nav_show_nodes;
#endif // DEBUG_NAV_NODES

constexpr auto NAV_EDIT_OVERLAY_X = 0.5f;
constexpr auto NAV_EDIT_OVERLAY_Y = 0.53f;

//--------------------------------------------------------------------------------------------------------------
static int GetGridSize( bool forceGrid = false )
{
	if ( TheNavMesh->IsGenerating() )
	{
		return static_cast<int>(navgenparams->generation_step_size);
	}

	int snapVal = sm_nav_snap_to_grid.GetInt();
	if ( forceGrid && snapVal == 0 )
	{
		snapVal = 1;
	}

	if ( snapVal == 0 )
	{
		return 0;
	}

	int scale = static_cast<int>(navgenparams->generation_step_size);
	switch ( snapVal )
	{
	case 3:
		scale = 1;
		break;
	case 2:
		scale = 5;
		break;
	case 1:
	default:
		break;
	}

	return scale;
}


//--------------------------------------------------------------------------------------------------------------
Vector CNavMesh::SnapToGrid( const Vector& in, bool snapX, bool snapY, bool forceGrid ) const
{
	int scale = GetGridSize( forceGrid );
	if ( scale == 0 )
	{
		return in;
	}

	Vector out( in );

	if ( snapX )
	{
		out.x = RoundToUnits( in.x, scale );
	}

	if ( snapY )
	{
		out.y = RoundToUnits( in.y, scale );
	}

	return out;
}

//--------------------------------------------------------------------------------------------------------------
float CNavMesh::SnapToGrid( float x, bool forceGrid ) const
{
	int scale = GetGridSize(forceGrid);

	if (scale == 0)
	{
		return x;
	}

	return RoundToUnits(x, scale);
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::GetEditVectors( Vector *pos, Vector *forward )
{
	if (!pos || !forward)
	{
		return;
	}

	CBaseExtPlayer* host = extmanager->GetListenServerHost();

	if (host == nullptr)
	{
		return;
	}

	// Vector dir;
	host->EyeVectors(forward);
	*pos = host->GetEyeOrigin();
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Change the edit mode
 */
void CNavMesh::SetEditMode( EditModeType mode )
{
	m_markedLadder = nullptr;
	m_markedArea = nullptr;
	m_markedCorner = NUM_CORNERS;
	
	m_editMode = mode;

	m_isContinuouslySelecting = false;
	m_isContinuouslyDeselecting = false;
	m_bIsDragDeselecting = false;
}


//--------------------------------------------------------------------------------------------------------------
bool CNavMesh::FindNavAreaOrLadderAlongRay(const Vector& start, const Vector& end, CNavArea** bestArea, CNavLadder** bestLadder, CNavArea* ignore) const
{
	if (m_grid.Count() == 0)
		return false;

	Ray_t ray;
	ray.Init(start, end, vec3_origin, vec3_origin);

	*bestArea = nullptr;
	*bestLadder = nullptr;

	float bestDist = 1.0f; // 0..1 fraction

	for (int i = 0; i < m_ladders.Count(); ++i)
	{
		CNavLadder* ladder = m_ladders[i];

		Vector left(0, 0, 0), right(0, 0, 0), up(0, 0, 0);
		VectorVectors(ladder->GetNormal(), right, up);
		right *= ladder->m_width * 0.5f;
		left = -right;

		Vector c1 = ladder->m_top + right;
		Vector c2 = ladder->m_top + left;
		Vector c3 = ladder->m_bottom + right;
		Vector c4 = ladder->m_bottom + left;
		float dist = IntersectRayWithTriangle(ray, c1, c2, c4, false);
		if (dist > 0 && dist < bestDist)
		{
			*bestLadder = ladder;
			bestDist = dist;
		}

		dist = IntersectRayWithTriangle(ray, c1, c4, c3, false);
		if (dist > 0 && dist < bestDist)
		{
			*bestLadder = ladder;
			bestDist = dist;
		}
	}

	Extent extent;
	extent.lo = extent.hi = start;
	extent.Encompass(end);

	int loX = WorldToGridX(extent.lo.x);
	int loY = WorldToGridY(extent.lo.y);
	int hiX = WorldToGridX(extent.hi.x);
	int hiY = WorldToGridY(extent.hi.y);

	for (int y = loY; y <= hiY; ++y)
	{
		for (int x = loX; x <= hiX; ++x)
		{
			NavAreaVector& areaGrid = m_grid[x + y * m_gridSizeX];

			FOR_EACH_VEC(areaGrid, it)
			{
				CNavArea* area = areaGrid[it];
				if (area == ignore)
					continue;

				Vector nw = area->m_nwCorner;
				Vector se = area->m_seCorner;
				Vector ne, sw;
				ne.x = se.x;
				ne.y = nw.y;
				ne.z = area->m_neZ;
				sw.x = nw.x;
				sw.y = se.y;
				sw.z = area->m_swZ;

				float dist = IntersectRayWithTriangle(ray, nw, ne, se, false);
				if (dist > 0 && dist < bestDist)
				{
					*bestArea = area;
					bestDist = dist;
				}

				dist = IntersectRayWithTriangle(ray, se, sw, nw, false);
				if (dist > 0 && dist < bestDist)
				{
					*bestArea = area;
					bestDist = dist;
				}
			}
		}
	}

	if (*bestArea)
	{
		*bestLadder = nullptr;
	}

	return bestDist < 1.0f;
}

CNavArea* CNavMesh::FindActiveNavAreaForPlayer(CBaseEntity* player) const
{
	CBaseExtPlayer* extpl = extmanager->GetPlayerOfEntity(player);

	if (!extpl)
	{
		return nullptr;
	}

	Vector from = extpl->GetEyeOrigin();
	Vector dir;
	Vector surfaceNormal(0.0f, 0.0f, 0.0f);
	Vector cursorPos(0.0f, 0.0f, 0.0f);
	CNavArea* area = nullptr;
	CNavLadder* ladder = nullptr;
	bool climbable = false;
	extpl->EyeVectors(&dir);
	float maxRange = 2000.0f;
	Vector to = from + maxRange * dir;
	trace_t result;
	CTraceFilterWalkableEntities filter(nullptr, COLLISION_GROUP_NONE, WALK_THRU_EVERYTHING);
	trace::line(from, to, GetGenerationTraceMask(), &filter, result);

	if (result.fraction != 1.0f)
	{
		surfaceNormal = result.plane.normal;
		climbable = IsClimbableSurface(result);
		cursorPos = result.endpos;

		// find the area the player is pointing at
		if (!climbable)
		{
			// Try to clip our trace to nav areas
			FindNavAreaOrLadderAlongRay(result.startpos, result.endpos + 100.0f * dir, &area, &ladder); // extend a few units into the ground

			// Failing that, get the closest area to the endpoint
			if (!area && !ladder)
			{
				area = TheNavMesh->GetNearestNavArea(result.endpos, 500.0f);
			}
		}

		return area;
	}

	// We started solid.  Look for areas in front of us.
	FindNavAreaOrLadderAlongRay(from, to, &area, &ladder);

	return area;
}


//--------------------------------------------------------------------------------------------------------------
/**
 *  Convenience function to find the nav area a player is looking at, for editing commands
 */
bool CNavMesh::FindActiveNavArea( void )
{
	m_splitAlongX = false;
	m_splitEdge = 0.0f;
	m_selectedArea = nullptr;
	m_climbableSurface = false;
	m_selectedLadder = nullptr;

	edict_t* ent = UTIL_GetListenServerEnt();

	if (ent == nullptr)
	{
		return false;
	}

	entities::HBaseEntity player(ent);

	Vector from, dir;
	GetEditVectors( &from, &dir );

	float maxRange = 2000.0f;		// 500
	bool isClippingRayAtFeet = false;

	if (sm_nav_create_area_at_feet.GetBool())
	{
		if (dir.z < 0)
		{
			float eyeHeight = player.GetViewOffset().z;
			if (eyeHeight != 0.0f)
			{
				float rayHeight = -dir.z * maxRange;
				maxRange = maxRange * eyeHeight / rayHeight;
				isClippingRayAtFeet = true;
			}
		}
	}

	Vector to = from + maxRange * dir;

	trace_t result;
	CTraceFilterWalkableEntities filter(nullptr, COLLISION_GROUP_NONE, WALK_THRU_EVERYTHING);
	trace::line(from, to, (sm_nav_solid_props.GetBool()) ? MASK_PLAYERSOLID : MASK_PLAYERSOLID_BRUSHONLY, &filter, result);

	if (result.fraction != 1.0f)
	{
		if ( !IsEditMode( CREATING_AREA ) )
		{
			m_surfaceNormal = result.plane.normal;
			// New virtual function added to handle differences between mods. Primarily due to Black Mesa
			m_climbableSurface = IsClimbableSurface(result);
		}

		if ( ( m_climbableSurface && !IsEditMode( CREATING_LADDER ) ) || !IsEditMode( CREATING_AREA ) )
		{
			float closestDistSqr = 200.0f * 200.0f;

			for ( int i=0; i<m_ladders.Count(); ++i )
			{
				CNavLadder *ladder = m_ladders[i];

				Vector absMin = ladder->m_bottom;
				Vector absMax = ladder->m_top;

				Vector left( 0, 0, 0), right(0, 0, 0), up( 0, 0, 0);
				VectorVectors( ladder->GetNormal(), right, up );
				right *= ladder->m_width * 0.5f;
				left = -right;

				absMin.x += std::min( left.x, right.x );
				absMin.y += std::min( left.y, right.y );

				absMax.x += std::max( left.x, right.x );
				absMax.y += std::max( left.y, right.y );

				Extent e;
				e.lo = absMin + Vector( -5, -5, -5 );
				e.hi = absMax + Vector( 5, 5, 5 );

				if ( e.Contains( m_editCursorPos ) )
				{
					m_selectedLadder = ladder;
					break;
				}

				if ( !m_climbableSurface )
					continue;

				float distSqr = ((ladder->m_bottom + ladder->m_top)/2).DistToSqr( m_editCursorPos );

				if ( distSqr < closestDistSqr )
				{
					m_selectedLadder = ladder;
					closestDistSqr = distSqr;
				}
			}
		}

		m_editCursorPos = result.endpos;

		// find the area the player is pointing at
		if ( !m_climbableSurface && !m_selectedLadder )
		{
			// Try to clip our trace to nav areas
			FindNavAreaOrLadderAlongRay( result.startpos, result.endpos + 100.0f * dir, &m_selectedArea, &m_selectedLadder ); // extend a few units into the ground

			// Failing that, get the closest area to the endpoint
			if ( !m_selectedArea && !m_selectedLadder )
			{
				m_selectedArea = TheNavMesh->GetNearestNavArea( result.endpos, 500.0f );
			}
		}

		CBaseExtPlayer* extplayer = extmanager->GetListenServerHost();
		if ( m_selectedArea && extplayer != nullptr)
		{
			float yaw = extplayer->GetEyeAngles().y;

			while (yaw > 360.0f)
				yaw -= 360.0f;

			while (yaw < 0.0f)
				yaw += 360.0f;

			if ((yaw < 45.0f || yaw > 315.0f) || (yaw > 135.0f && yaw < 225.0f))
			{
				m_splitEdge = SnapToGrid(result.endpos.y, true);
				m_splitAlongX = true;
			}
			else
			{
				m_splitEdge = SnapToGrid(result.endpos.x, true);
				m_splitAlongX = false;
			}
		}

		if ( !m_climbableSurface && !IsEditMode( CREATING_LADDER ) )
		{
			m_editCursorPos = SnapToGrid( m_editCursorPos );
		}

		return true;
	}
	if ( isClippingRayAtFeet )
	{
		m_editCursorPos = SnapToGrid( result.endpos );
	}

	if ( IsEditMode( CREATING_LADDER ) || IsEditMode( CREATING_AREA ) )
		return false;

	// We started solid.  Look for areas in front of us.
	FindNavAreaOrLadderAlongRay( from, to, &m_selectedArea, &m_selectedLadder );

	return (m_selectedArea != NULL || m_selectedLadder != NULL || isClippingRayAtFeet);
}


//--------------------------------------------------------------------------------------------------------------
bool CNavMesh::FindLadderCorners( Vector *corner1, Vector *corner2, Vector *corner3 )
{
	if ( !corner1 || !corner2 || !corner3 )
		return false;

	Vector ladderRight, ladderUp;
	VectorVectors( m_ladderNormal, ladderRight, ladderUp );

	Vector from, dir;
	GetEditVectors( &from, &dir );

	const float maxDist = 100000.0f;

	Ray_t ray;
	ray.Init( from, from + dir * maxDist, vec3_origin, vec3_origin );

	*corner1 = m_ladderAnchor + ladderUp * maxDist + ladderRight * maxDist;
	*corner2 = m_ladderAnchor + ladderUp * maxDist - ladderRight * maxDist;
	*corner3 = m_ladderAnchor - ladderUp * maxDist - ladderRight * maxDist;
	float dist = IntersectRayWithTriangle( ray, *corner1, *corner2, *corner3, false );
	if ( dist < 0 )
	{
		*corner2 = m_ladderAnchor - ladderUp * maxDist + ladderRight * maxDist;
		dist = IntersectRayWithTriangle( ray, *corner1, *corner2, *corner3, false );
	}

	*corner3 = m_editCursorPos;
	if ( dist > 0 && dist < maxDist )
	{
		*corner3 = from + dir * dist * maxDist;

		float val = (corner3->z - m_ladderAnchor.z) / ladderUp.z;

		*corner1 = m_ladderAnchor + val * ladderUp;
		*corner2 = *corner3 - val * ladderUp;

		return true;
	}

	return false;
}


//--------------------------------------------------------------------------------------------------------------
static bool CheckForClimbableSurface( const Vector &start, const Vector &end )
{
	trace_t result;

	trace::line(start, end, TheNavMesh->GetGenerationTraceMask(), nullptr, COLLISION_GROUP_NONE, result);

	return result.DidHit()
			&& (physprops->GetSurfaceData(result.surface.surfaceProps)->game.climbable != 0
					|| (result.contents & CONTENTS_LADDER) != 0);
}


//--------------------------------------------------------------------------------------------------------------
static void StepAlongClimbableSurface( Vector &pos, const Vector &increment, const Vector &probe )
{
	while ( CheckForClimbableSurface( pos + increment - probe, pos + increment + probe ) )
	{
		pos += increment;
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavBuildLadder( void )
{
	if ( !IsEditMode( NORMAL ) || !m_climbableSurface )
	{
		return;
	}

	// We've got a ladder at m_editCursorPos, with a normal of m_surfaceNormal
	Vector right, up;
	VectorVectors( -m_surfaceNormal, right, up );

	m_ladderNormal = m_surfaceNormal;

	Vector leftEdge = m_editCursorPos;
	Vector rightEdge = m_editCursorPos;

	// trace to the sides to find the width
	Vector probe = m_surfaceNormal * -navgenparams->half_human_width;
	const float StepSize = 1.0f;
	StepAlongClimbableSurface( leftEdge, right * -StepSize, probe );
	StepAlongClimbableSurface( rightEdge, right * StepSize, probe );

	Vector topEdge = (leftEdge + rightEdge) * 0.5f;
	Vector bottomEdge = topEdge;
	StepAlongClimbableSurface( topEdge, up * StepSize, probe );
	StepAlongClimbableSurface( bottomEdge, up * -StepSize, probe );

	CreateLadder( topEdge, bottomEdge, leftEdge.DistTo( rightEdge ), m_ladderNormal.AsVector2D(), 0.0f );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Flood fills all areas with current place
 */
class PlaceFloodFillFunctor
{
public:
	PlaceFloodFillFunctor( CNavArea *area )
	{
		m_initialPlace = area->GetPlace();
	}

	bool operator() ( CNavArea *area )
	{
		if (area->GetPlace() != m_initialPlace)
			return false;

		area->SetPlace( TheNavMesh->GetNavPlace() );

		return true;
	}

private:
	unsigned int m_initialPlace;
};


//--------------------------------------------------------------------------------------------------------------
/**
 * Called when edit mode has just been enabled
 */
void CNavMesh::OnEditModeStart( void )
{
	ClearSelectedSet();
	m_isContinuouslySelecting = false;
	m_isContinuouslyDeselecting = false;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Called when edit mode has just been disabled
 */
void CNavMesh::OnEditModeEnd( void )
{
}


//--------------------------------------------------------------------------------------------------------------
class DrawSelectedSet
{
public:
	DrawSelectedSet( const Vector &shift )
	{
		m_count = 0;
		m_shift = shift;
	}
	
	bool operator() ( CNavArea *area )
	{
		if (TheNavMesh->IsInSelectedSet( area ))
		{
			area->DrawSelectedSet( m_shift );
			++m_count;
		}
		
		return (m_count < sm_nav_draw_limit.GetInt());
	}
	
	int m_count;
	Vector m_shift;
};


//--------------------------------------------------------------------------------------------------------
class AddToDragSet
{
public:
	AddToDragSet( Extent &area, int zMin, int zMax, bool bDragDeselecting )
	{
		m_nTolerance = 1;
		m_dragArea = area;
		m_zMin = zMin - m_nTolerance;
		m_zMax = zMax + m_nTolerance;
		m_bDragDeselecting = bDragDeselecting;
	}

	bool operator() ( CNavArea *area )
	{
		bool bShouldBeInSelectedSet = m_bDragDeselecting;
		if ( ( TheNavMesh->IsInSelectedSet( area ) == bShouldBeInSelectedSet ) && area->IsOverlapping( m_dragArea ) && area->GetCenter().z >= m_zMin && area->GetCenter().z <= m_zMax )
		{
			TheNavMesh->AddToDragSelectionSet( area );
		}
		return true;
	}

	Extent m_dragArea;
	int m_zMin;
	int m_zMax;
	int m_nTolerance;
	bool m_bDragDeselecting;
};

//--------------------------------------------------------------------------------------------------------------
void CNavMesh::UpdateDragSelectionSet( void )
{
	if (UTIL_GetListenServerHost() == nullptr)
		return;

	Extent dragArea;
	int xmin = MIN( m_anchor.x, m_editCursorPos.x );
	int xmax = MAX( m_anchor.x, m_editCursorPos.x );
	int ymin = MIN( m_anchor.y, m_editCursorPos.y );
	int ymax = MAX( m_anchor.y, m_editCursorPos.y );

	dragArea.lo = Vector( xmin, ymin, m_anchor.z );
	dragArea.hi = Vector( xmax, ymax, m_anchor.z );

	ClearDragSelectionSet();

	AddToDragSet add( dragArea, m_anchor.z - m_nDragSelectionVolumeZMin, m_anchor.z + m_nDragSelectionVolumeZMax, m_bIsDragDeselecting );
	ForAllAreas( add );
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Draw navigation areas and edit them
 * @todo Clean the whole edit system up - its structure is legacy from peculiarities in GoldSrc.
 */
ConVar sm_nav_show_compass( "sm_nav_show_compass", "0", FCVAR_CHEAT );
void CNavMesh::DrawEditMode( void )
{
	edict_t* ent = UtilHelpers::GetListenServerHost();

	if (IsGenerating() || !UtilHelpers::IsValidEdict(ent))
		return;

	SourceMod::IGamePlayer* player = playerhelpers->GetGamePlayer(ent);

	if (player == nullptr || player->GetPlayerInfo() == nullptr)
		return;

#if SOURCE_ENGINE >= SE_ORANGEBOX
	// TODO: remove this when host_thread_mode 1 stops breaking NDEBUG_PERSIST_FOR_ONE_TICK overlays
	static ConVarRef host_thread_mode( "host_thread_mode" );
	host_thread_mode.SetValue( 0 );
#endif // SOURCE_ENGINE >= SE_ORANGEBOX

	const float maxRange = 1000.0f;		// 500

#if DEBUG_NAV_NODES
	if (sm_nav_show_nodes.GetBool())
	{
		for ( CNavNode *node = CNavNode::GetFirst(); node != NULL; node = node->GetNext() )
		{
			if ( m_editCursorPos.DistToSqr( *node->GetPosition() ) < 150*150 )
			{
				node->Draw();
			}
		}
	}
#endif // DEBUG_NAV_NODES

	Vector from, dir;
	GetEditVectors( &from, &dir );

	Vector to = from + maxRange * dir;

	/* IN_PROGRESS:
	if ( !IsEditMode( PLACE_PAINTING ) && nav_snap_to_grid.GetBool() )
	{
		Vector center = SnapToGrid( m_editCursorPos );

		const int GridCount = 3;
		const int GridArraySize = GridCount * 2 + 1;
		const int GridSize = GetGridSize();

		// fill in an array of heights for the grid
		Vector pos[GridArraySize][GridArraySize];
		int x, y;
		for ( x=0; x<GridArraySize; ++x )
		{
			for ( y=0; y<GridArraySize; ++y )
			{
				pos[x][y] = center;
				pos[x][y].x += (x-GridCount) * GridSize;
				pos[x][y].y += (y-GridCount) * GridSize;
				pos[x][y].z += 36.0f;

				GetGroundHeight( pos[x][y], &pos[x][y].z );
			}
		}

		for ( x=1; x<GridArraySize; ++x )
		{
			for ( y=1; y<GridArraySize; ++y )
			{
				NavDrawLine( pos[x-1][y-1], pos[x-1][y], NavGridColor );
				NavDrawLine( pos[x-1][y-1], pos[x][y-1], NavGridColor );

				if ( x == GridArraySize-1 )
				{
					NavDrawLine( pos[x][y-1], pos[x][y], NavGridColor );
				}

				if ( y == GridArraySize-1 )
				{
					NavDrawLine( pos[x-1][y], pos[x][y], NavGridColor );
				}
			}
		}
	}
	*/

	if ( FindActiveNavArea() || m_markedArea || m_markedLadder || !IsSelectedSetEmpty() || IsEditMode( CREATING_AREA ) || IsEditMode( CREATING_LADDER ) )
	{
		// draw cursor
		constexpr float cursorSize = 10.0f;

		if ( m_climbableSurface )
		{
			NDebugOverlay::Cross3D( m_editCursorPos, cursorSize, 0, 255, 0, true, NDEBUG_PERSIST_FOR_ONE_TICK );
		}
		else
		{
			NavDrawLine( m_editCursorPos + Vector( 0, 0, cursorSize ), m_editCursorPos,								NavCursorColor );
			NavDrawLine( m_editCursorPos + Vector( cursorSize, 0, 0 ), m_editCursorPos + Vector( -cursorSize, 0, 0 ),	NavCursorColor );
			NavDrawLine( m_editCursorPos + Vector( 0, cursorSize, 0 ), m_editCursorPos + Vector( 0, -cursorSize, 0 ),	NavCursorColor );

			if (sm_nav_show_compass.GetBool())
			{
				constexpr float offset = cursorSize * 1.5f;
				Vector pos = m_editCursorPos;
				AddDirectionVector( &pos, NORTH, offset );
				NDebugOverlay::Text( pos, "N", false, NDEBUG_PERSIST_FOR_ONE_TICK );

				pos = m_editCursorPos;
				AddDirectionVector( &pos, SOUTH, offset );
				NDebugOverlay::Text( pos, "S", false, NDEBUG_PERSIST_FOR_ONE_TICK );

				pos = m_editCursorPos;
				AddDirectionVector( &pos, EAST, offset );
				NDebugOverlay::Text( pos, "E", false, NDEBUG_PERSIST_FOR_ONE_TICK );

				pos = m_editCursorPos;
				AddDirectionVector( &pos, WEST, offset );
				NDebugOverlay::Text( pos, "W", false, NDEBUG_PERSIST_FOR_ONE_TICK );
			}
		}

		// show drag rectangle when creating areas and ladders
		if ( IsEditMode( CREATING_AREA ) )
		{
			float z = m_anchor.z + 2.0f;
			NavDrawLine( Vector( m_editCursorPos.x, m_editCursorPos.y, z ), Vector( m_anchor.x, m_editCursorPos.y, z ),	NavCreationColor );
			NavDrawLine( Vector( m_anchor.x, m_anchor.y, z ), Vector( m_anchor.x, m_editCursorPos.y, z ),					NavCreationColor );
			NavDrawLine( Vector( m_anchor.x, m_anchor.y, z ), Vector( m_editCursorPos.x, m_anchor.y, z ),					NavCreationColor );
			NavDrawLine( Vector( m_editCursorPos.x, m_editCursorPos.y, z ), Vector( m_editCursorPos.x, m_anchor.y, z ),	NavCreationColor );
		}
		else if ( IsEditMode( DRAG_SELECTING ) )
		{
			// Draw the drag select volume
			NavDrawVolume(Vector( m_anchor.x, m_anchor.y,  m_anchor.z + m_nDragSelectionVolumeZMax ),
					Vector( m_editCursorPos.x, m_editCursorPos.y, m_anchor.z - m_nDragSelectionVolumeZMin ),
					m_anchor.z, NavDragSelectionColor );

			UpdateDragSelectionSet();
			// Draw the drag selection set
			FOR_EACH_VEC( m_dragSelectionSet, it )
			{
				m_dragSelectionSet[ it ]->DrawDragSelectionSet( m_bIsDragDeselecting ?
						s_dragSelectionSetDeleteColor : s_dragSelectionSetAddColor );
			}
		}
		else if ( IsEditMode( CREATING_LADDER ) )
		{
			Vector corner1, corner2, corner3;
			if ( FindLadderCorners( &corner1, &corner2, &corner3 ) )
			{
				NavEditColor color = NavCreationColor;
				if ( !m_climbableSurface )
				{
					color = NavInvalidCreationColor;
				}

				NavDrawLine( m_ladderAnchor, corner1, color );
				NavDrawLine( corner1, corner3, color );
				NavDrawLine( corner3, corner2, color );
				NavDrawLine( corner2, m_ladderAnchor, color );
			}
		}

		if ( m_selectedLadder )
		{
			m_lastSelectedArea = NULL;

			// if ladder changed, print its ID
			if (m_selectedLadder != m_lastSelectedLadder || sm_nav_show_area_info.GetBool())
			{
				m_lastSelectedLadder = m_selectedLadder;

				// print ladder info
				char buffer[80];

				CBaseEntity *ladderEntity = m_selectedLadder->GetLadderEntity();
				if ( ladderEntity )
				{
					V_snprintf(buffer, sizeof(buffer), "Ladder #%d (Team %d)\n", m_selectedLadder->GetID(), entities::HBaseEntity(ladderEntity).GetTeam());
				}
				else
				{
					V_snprintf( buffer, sizeof( buffer ), "Ladder #%d\n", m_selectedLadder->GetID() );
				}

				debugoverlay->AddScreenTextOverlay(NAV_EDIT_OVERLAY_X, NAV_EDIT_OVERLAY_Y, NDEBUG_PERSIST_FOR_ONE_TICK, 255, 255,
						0, 128, buffer);
			}

			// draw the ladder we are pointing at and all connected areas
			m_selectedLadder->DrawLadder(true, this->m_markedLadder == m_selectedLadder,
					IsEditMode( PLACE_PAINTING ) );
			m_selectedLadder->DrawConnectedAreas(m_isPlacePainting);
		}

		if ( m_markedLadder && !IsEditMode( PLACE_PAINTING ) )
		{
			// draw the "marked" ladder
			m_markedLadder->DrawLadder(true, m_markedLadder == m_selectedLadder,
					IsEditMode( PLACE_PAINTING ));
		}

		if ( m_markedArea && !IsEditMode( PLACE_PAINTING ) )
		{
			// draw the "marked" area
			m_markedArea->Draw();
		}

		// find the area the player is pointing at
		if (m_selectedArea)
		{
			m_lastSelectedLadder = NULL;

			// if area changed, print its ID
			if ( m_selectedArea != m_lastSelectedArea )
			{
				m_showAreaInfoTimer.Start(sm_nav_show_area_info.GetFloat() );
				m_lastSelectedArea = m_selectedArea;
			}

			if (m_showAreaInfoTimer.HasStarted() && !m_showAreaInfoTimer.IsElapsed() )
			{
				char buffer[128];
				char attrib[128];
				char locName[128];

				if (m_selectedArea->HasPlaceName())
				{
					auto name = TheNavMesh->GetPlaceName(m_selectedArea->GetPlace());
					
					if (name != nullptr)
					{
						ke::SafeStrcpy(locName, sizeof(locName), name->c_str());
					}
					else
					{
						ke::SafeStrcpy(locName, sizeof(locName), "ERROR!");
					}
				}
				else
				{
					locName[0] = '\000';
				}

				if (IsEditMode( PLACE_PAINTING ))
				{
					attrib[0] = '\000';
				}
				else
				{
					attrib[0] = 0;
					int attributes = m_selectedArea->GetAttributes();
					if ( attributes & NAV_MESH_CROUCH )		Q_strncat( attrib, "CROUCH ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_JUMP )		Q_strncat( attrib, "JUMP ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_PRECISE )	Q_strncat( attrib, "PRECISE ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_NO_JUMP )	Q_strncat( attrib, "NO_JUMP ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_STOP )		Q_strncat( attrib, "STOP ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_RUN )		Q_strncat( attrib, "RUN ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_WALK )		Q_strncat( attrib, "WALK ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_AVOID )		Q_strncat( attrib, "AVOID ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_TRANSIENT )	Q_strncat( attrib, "TRANSIENT ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_DONT_HIDE )	Q_strncat( attrib, "DONT_HIDE ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_STAND )		Q_strncat( attrib, "STAND ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_NO_AUTO_BLOCKERS ) Q_strncat( attrib, "NO AUTO BLOCKERS ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_STAIRS )		Q_strncat( attrib, "STAIRS ", sizeof( attrib ), -1 );
					if ( attributes & NAV_MESH_OBSTACLE_TOP ) Q_strncat( attrib, "OBSTACLE ", sizeof( attrib ), -1 );

					if (sm_nav_show_blocked_filter.GetBool())
					{
						if (m_selectedArea->IsBlocked(player->GetPlayerInfo()->GetTeamIndex())) Q_strncat(attrib, "BLOCKED ", sizeof(attrib), -1);
					}
					else
					{
						if (m_selectedArea->IsBlocked(NAV_TEAM_ANY)) Q_strncat(attrib, "BLOCKED ", sizeof(attrib), -1);
					}

					if ( m_selectedArea->HasAvoidanceObstacle(navgenparams->step_height) )	Q_strncat( attrib, "OBSTRUCTED ", sizeof( attrib ), -1 );
					if ( m_selectedArea->IsDamaging() )		Q_strncat( attrib, "DAMAGING ", sizeof( attrib ), -1 );
					if ( m_selectedArea->IsUnderwater() )	Q_strncat( attrib, "UNDERWATER ", sizeof( attrib ), -1 );
					if (m_selectedArea->IsInShallowWater())	Q_strncat(attrib, "SHALLOWWATER ", sizeof(attrib), -1);
					if ( m_selectedArea->HasPrerequisite() )	Q_strncat(attrib, "PREREQUISITE ", sizeof(attrib), -1);

					if (m_selectedArea->HasNavBlockers()) { Q_strncat(attrib, "AUTOBLOCKER ", sizeof(attrib), -1); }

					int connected = 0;
					connected += m_selectedArea->GetAdjacentCount( NORTH );
					connected += m_selectedArea->GetAdjacentCount( SOUTH );
					connected += m_selectedArea->GetAdjacentCount( EAST );
					connected += m_selectedArea->GetAdjacentCount( WEST );
					connected += static_cast<int>(m_selectedArea->GetOffMeshConnectionCount());
					if (m_selectedArea->GetElevator() != nullptr) { connected += static_cast<int>((m_selectedArea->GetElevator()->GetFloors().size() - 1U)); }
					Q_strncat( attrib, UTIL_VarArgs( "%d Connections ", connected ), sizeof( attrib ), -1 );
				}

				Q_snprintf( buffer, sizeof( buffer ), "Area #%d %s %s\n", m_selectedArea->GetID(), locName, attrib );
				debugoverlay->AddScreenTextOverlay(NAV_EDIT_OVERLAY_X, NAV_EDIT_OVERLAY_Y, NDEBUG_PERSIST_FOR_ONE_TICK, 255, 255,
						0, 128, buffer);

				m_selectedArea->ShowAreaInfo(); // call so mods can add their own area info

				// do "place painting"
				if (m_isPlacePainting && m_selectedArea->GetPlace() != TheNavMesh->GetNavPlace()) 
				{
					m_selectedArea->SetPlace(TheNavMesh->GetNavPlace());
					PlayEditSound(CNavMesh::EditSoundType::SOUND_SWITCH_ON);
				}
			}

			// do continuous selecting into selected set
			if ( m_isContinuouslySelecting )
			{
				AddToSelectedSet( m_selectedArea );
			}
			else if ( m_isContinuouslyDeselecting )
			{
				// do continuous de-selecting into selected set
				RemoveFromSelectedSet( m_selectedArea );
			}

			if (IsEditMode( PLACE_PAINTING ))
			{
				m_selectedArea->DrawConnectedAreas(this);
			}
			else	// normal editing mode
			{
				// draw split line
				Extent extent;
				m_selectedArea->GetExtent( &extent );

				float yaw = extmanager->GetListenServerHost()->GetEyeAngles().y;
				while( yaw > 360.0f )
					yaw -= 360.0f;

				while( yaw < 0.0f )
					yaw += 360.0f;

				if (m_splitAlongX)
				{
					from.x = extent.lo.x;
					from.y = m_splitEdge;

					to.x = extent.hi.x;
					to.y = m_splitEdge;
				}
				else
				{
					from.x = m_splitEdge;
					from.y = extent.lo.y;

					to.x = m_splitEdge;
					to.y = extent.hi.y;
				}
				from.z = m_selectedArea->GetZ( from );
				to.z = m_selectedArea->GetZ( to );

				NavDrawLine( from, to, NavSplitLineColor );

				// draw the area we are pointing at and all connected areas
				m_selectedArea->DrawConnectedAreas(this);
			}
		}
		
		// render the selected set
		if (!IsSelectedSetEmpty())
		{
			Vector shift( 0, 0, 0 );
			
			if (IsEditMode( SHIFTING_XY ))
			{
				shift = m_editCursorPos - m_anchor;
				shift.z = 0.0f;
			}

			DrawSelectedSet draw( shift );

			// if the selected set is small, just blast it out
			if (m_selectedSet.Count() < sm_nav_draw_limit.GetInt())
			{
				FOR_EACH_VEC( m_selectedSet, it )
				{
					draw( m_selectedSet[ it ] );
				}
			}
			else
			{
				// draw the part nearest the player
				CNavArea *nearest = NULL;
				float nearRange = 9999999999.9f;

				FOR_EACH_VEC( m_selectedSet, it )
				{
					CNavArea *area = m_selectedSet[ it ];

					float range = (player->GetPlayerInfo()->GetAbsOrigin() - area->GetCenter()).LengthSqr();
					if (range < nearRange)
					{
						nearRange = range;
						nearest = area;
					}
				}
				SearchSurroundingAreas(nearest, nearest->GetCenter(), draw, -1,
						INCLUDE_INCOMING_CONNECTIONS | INCLUDE_BLOCKED_AREAS);
			}
		}
	}
}

void CNavMesh::DrawWaypoints()
{
	edict_t* ent = gamehelpers->EdictOfIndex(1);

	if (ent == nullptr || ent->GetIServerEntity() == nullptr)
		return;

	CBaseExtPlayer host(ent);
	Vector origin = host.GetAbsOrigin();

	std::for_each(m_waypoints.begin(), m_waypoints.end(), [this, &origin](const std::pair<WaypointID, std::shared_ptr<CWaypoint>>& object) {
		
		float distance = (object.second->GetOrigin() - origin).Length();

		if (distance <= CWaypoint::WAYPOINT_EDIT_DRAW_RANGE)
		{
			object.second->Draw();
		}
	});

	if (m_selectedWaypoint)
	{
		NDebugOverlay::Text(m_selectedWaypoint->GetOrigin() + Vector(0.0f, 0.0f, 24.0f), "SELECTED WAYPOINT", false, NDEBUG_PERSIST_FOR_ONE_TICK);
	}

}

void CNavMesh::DrawVolumes()
{
	CBaseExtPlayer* host = extmanager->GetListenServerHost();

	if (host == nullptr) { return; }

	Vector origin = host->GetAbsOrigin();
	CNavVolume* selected = m_selectedVolume.get();

	std::for_each(m_volumes.begin(), m_volumes.end(), [origin, selected](const std::pair<unsigned int, std::shared_ptr<CNavVolume>>& object) {

		float distance = (object.second->GetOrigin() - origin).Length();

		if (distance <= CNavVolume::MAX_DRAW_RANGE || selected == object.second.get())
		{
			object.second->Draw();
		}
	});

	if (m_selectedVolume)
	{
		m_selectedVolume->ScreenText();
	}
}

void CNavMesh::DrawElevators()
{
	CBaseExtPlayer* host = extmanager->GetListenServerHost();

	if (host == nullptr) { return; }

	Vector origin = host->GetAbsOrigin();
	CNavElevator* selected = m_selectedElevator.get();

	std::for_each(m_elevators.begin(), m_elevators.end(), [origin, selected](const std::pair<unsigned int, std::shared_ptr<CNavElevator>>& object) {

		float distance = (object.second->GetElevatorOrigin() - origin).Length();

		if (distance <= CNavElevator::MAX_DRAW_RANGE || selected == object.second.get())
		{
			object.second->Draw();
		}
	});

	if (m_selectedElevator)
	{
		m_selectedElevator->ScreenText();
	}
}

void CNavMesh::DrawPrerequisites()
{
	CBaseExtPlayer* host = extmanager->GetListenServerHost();

	if (host == nullptr) { return; }

	Vector origin = host->GetAbsOrigin();
	CNavPrerequisite* selected = m_selectedPrerequisite.get();

	std::for_each(m_prerequisites.begin(), m_prerequisites.end(), [origin, selected](const std::pair<unsigned int, std::shared_ptr<CNavPrerequisite>>& object) {

		float distance = (object.second->GetOrigin() - origin).Length();

		if (distance <= CNavPrerequisite::MAX_EDIT_DRAW_DISTANCE || selected == object.second.get())
		{
			object.second->Draw();
		}
	});

	if (m_selectedPrerequisite)
	{
		m_selectedPrerequisite->ScreenText();
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::SetMarkedLadder( CNavLadder *ladder )
{
	m_markedLadder = ladder;
	m_markedArea = nullptr;
	m_markedCorner = NUM_CORNERS;
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::SetMarkedArea( CNavArea *area )
{
	m_markedLadder = nullptr;
	m_markedArea = area;
	m_markedCorner = NUM_CORNERS;
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavDelete( void )
{
	edict_t *player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	NotifyDangerousEditCommandWasUsed();

	if (IsSelectedSetEmpty())
	{
		// the old way
		CNavArea *markedArea = GetMarkedArea(); 
		CNavLadder *markedLadder = GetMarkedLadder(); 
		FindActiveNavArea();

		if( markedArea )
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
			META_CONPRINTF("Deleted nav area #%u \n", markedArea->GetID());
			TheNavAreas.FindAndRemove( markedArea );
			TheNavMesh->OnEditDestroyNotify( markedArea );
			TheNavMesh->DestroyArea( markedArea );
		}
		else if( markedLadder )
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
			META_CONPRINTF("Deleted nav ladder #%u \n", markedLadder->GetID());
			m_ladders.FindAndRemove( markedLadder );
			OnEditDestroyNotify( markedLadder );
			delete markedLadder;
		} 
		else if ( m_selectedArea )
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
			META_CONPRINTF("Deleted nav area #%u \n", m_selectedArea->GetID());
			CNavArea* deadarea = m_selectedArea;
			TheNavAreas.FindAndRemove(deadarea);
			OnEditDestroyNotify(deadarea);
			TheNavMesh->DestroyArea(deadarea);
		}
		else if ( m_selectedLadder )
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
			META_CONPRINTF("Deleted nav ladder #%u \n", m_selectedLadder->GetID());
			CNavLadder* deadladder = m_selectedLadder;
			m_ladders.FindAndRemove(deadladder);
			OnEditDestroyNotify(deadladder);
			delete deadladder;
		}
	}
	else
	{
		// delete all areas in the selected set
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
		
		FOR_EACH_VEC( m_selectedSet, it )
		{
			CNavArea *area = m_selectedSet[ it ];
			
			TheNavAreas.FindAndRemove( area );
			
			OnEditDestroyNotify( area );
			
			TheNavMesh->DestroyArea( area );
		}
		
		Msg( "Deleted %d areas\n", m_selectedSet.Count() );
		
		ClearSelectedSet();		
	}
	
	StripNavigationAreas();

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
class SelectCollector
{
public:
	SelectCollector( void )
	{
		m_count =  0;
	}
	
	bool operator() ( CNavArea *area )
	{
		// already selected areas terminate flood select
		if (TheNavMesh->IsInSelectedSet( area ))
			return false;		
		
		TheNavMesh->AddToSelectedSet( area );
		++m_count;
		
		return true;
	}

	int m_count;
};


//-------------------------------------------------------------------------------------------------------------- 
void CNavMesh::CommandNavDeleteMarked( void ) 
{ 
	edict_t *player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return; 

	NotifyDangerousEditCommandWasUsed();

	CNavArea *markedArea = GetMarkedArea(); 
	if( markedArea ) 
	{ 
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
		TheNavMesh->OnEditDestroyNotify( markedArea );
		TheNavAreas.FindAndRemove( markedArea ); 
		TheNavMesh->DestroyArea( markedArea ); 
	} 

	CNavLadder *markedLadder = GetMarkedLadder(); 
	if( markedLadder ) 
	{ 
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
		m_ladders.FindAndRemove( markedLadder );
		OnEditDestroyNotify(markedLadder);
		delete markedLadder; 
	} 

	StripNavigationAreas(); 

	ClearSelectedSet();		

	SetMarkedArea( nullptr );				// unmark the mark area 
	SetMarkedLadder( NULL );			// unmark the mark ladder
	m_markedCorner = NUM_CORNERS;		// clear the corner selection 
}

void CNavMesh::CommandNavDeleteOverlappingFromSelectedSet()
{
	if (IsSelectedSetEmpty())
	{
		Warning("Selected set is empty!");
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	auto& selectedAreas = GetSelectedAreaSet();
	std::vector<unsigned int> oldareas;

	FOR_EACH_VEC(selectedAreas, i)
	{
		CNavArea* area = selectedAreas[i];
		oldareas.push_back(area->GetID());
	}

	CollectOverlappingAreas collector;

	CNavMesh::ForAllAreas(collector);
	int deleted = 0;

	for (auto area : collector.overlapping_areas)
	{
		if (IsInSelectedSet(area))
		{
			TheNavMesh->OnEditDestroyNotify(area);
			TheNavAreas.FindAndRemove(area);
			TheNavMesh->DestroyArea(area);
			deleted++;
		}
	}

	StripNavigationAreas();

	ClearSelectedSet();

	for (auto& id : oldareas)
	{
		CNavArea* area = GetNavAreaByID(id);

		if (area != nullptr)
		{
			AddToSelectedSet(area);
		}
	}

	SetMarkedArea(NULL);				// unmark the mark area 
	SetMarkedLadder(NULL);			// unmark the mark ladder
	m_markedCorner = NUM_CORNERS;		// clear the corner selection
	Msg("Deleted %i overlapping areas!\n", deleted);
	PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
}

CON_COMMAND_F(sm_nav_delete_overlapping_from_selected_set, "Deletes overlapping areas from the selected set.", FCVAR_CHEAT)
{
	TheNavMesh->CommandNavDeleteOverlappingFromSelectedSet();
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Select the current nav area and all recursively connected areas
 */
void CNavMesh::CommandNavFloodSelect( const CCommand &args )
{
	edict_t *player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )))
		return;

	FindActiveNavArea();

	CNavArea *start = m_selectedArea;
	if ( !start )
	{
		start = m_markedArea;
	}

	if ( start )
	{
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);

		int connections = INCLUDE_BLOCKED_AREAS | INCLUDE_INCOMING_CONNECTIONS;
		if ( args.ArgC() == 2 ) {
			if (FStrEq( "out", args[1] ) ) {
				connections = INCLUDE_BLOCKED_AREAS;
			}
			if ( FStrEq( "in", args[1] ) )
			{
				connections = INCLUDE_BLOCKED_AREAS | INCLUDE_INCOMING_CONNECTIONS | EXCLUDE_OUTGOING_CONNECTIONS;
			}
		}

		// collect all areas connected to this area
		SelectCollector collector;
		SearchSurroundingAreas( start, start->GetCenter(), collector, -1, connections );
		
		Msg( "Selected %d areas.\n", collector.m_count );
	}

	SetMarkedArea( nullptr );			// unmark the mark area
}


//--------------------------------------------------------------------------------------------------------------
/**
* Toggles all areas into/out of the selected set
*/
void CNavMesh::CommandNavToggleSelectedSet( void )
{
	edict_t *player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )))
		return;

	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);

	NavAreaVector notInSelectedSet;

	// Build a list of all areas not in the selected set
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[it];
		if ( !IsInSelectedSet( area ) )
		{
			notInSelectedSet.AddToTail( area );
		}
	}

	// Clear out the selected set
	ClearSelectedSet();

	// Add areas back into the selected set
	FOR_EACH_VEC( notInSelectedSet, nit )
	{
		AddToSelectedSet( notInSelectedSet[nit] );
	}

	Msg( "Selected %d areas.\n", notInSelectedSet.Count() );

	SetMarkedArea( nullptr );			// unmark the mark area
}


//--------------------------------------------------------------------------------------------------------------
/**
* Saves the current selected set for later retrieval.
*/
void CNavMesh::CommandNavStoreSelectedSet( void )
{
	edict_t *player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING ) ))
		return;

	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);

	m_storedSelectedSet.RemoveAll();
	FOR_EACH_VEC( m_selectedSet, it )
	{
		m_storedSelectedSet.AddToTail( m_selectedSet[it]->GetID() );
	}
}



//--------------------------------------------------------------------------------------------------------------
/**
* Restores an older selected set.
*/
void CNavMesh::CommandNavRecallSelectedSet( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING ) ))
		return;

	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);

	ClearSelectedSet();

	for ( int i=0; i<m_storedSelectedSet.Count(); ++i )
	{
		AddToSelectedSet( GetNavAreaByID( m_storedSelectedSet[i] ) );
	}

	Msg( "Selected %d areas.\n", m_selectedSet.Count() );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Add current area to selected set
 */
void CNavMesh::CommandNavAddToSelectedSet( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING ) ))
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		AddToSelectedSet( m_selectedArea );
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE);
	}
}

//--------------------------------------------------------------------------------------------------------------
/**
* Add area ID to selected set
*/
void CNavMesh::CommandNavAddToSelectedSetByID( const CCommand &args )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode(NORMAL) && !IsEditMode(PLACE_PAINTING))
			|| args.ArgC() < 2)
		return;

	int id = atoi( args[1] );
	CNavArea *area = GetNavAreaByID( id );
	if ( area )
	{
		AddToSelectedSet(area);
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE);
		Msg( "Added area %d.  ( to go there: setpos %f %f %f )\n", id, area->GetCenter().x, area->GetCenter().y, area->GetCenter().z + 5 );
	}
	else
	{
		Msg( "No area with id %d\n", id );
	}
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Remove current area from selected set
 */
void CNavMesh::CommandNavRemoveFromSelectedSet( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING ) ))
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		RemoveFromSelectedSet( m_selectedArea );
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
	}
}


//--------------------------------------------------------------------------------------------------------------
/**
* Add/remove current area from selected set
*/
void CNavMesh::CommandNavToggleInSelectedSet( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING ) ))
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		if (IsInSelectedSet( m_selectedArea ))
		{
			RemoveFromSelectedSet( m_selectedArea );
		}
		else
		{
			AddToSelectedSet( m_selectedArea );
		}
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
	}
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Clear the selected set to empty
 */
void CNavMesh::CommandNavClearSelectedSet( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING ) ))
		return;

	ClearSelectedSet();
	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Start continuously selecting areas into the selected set
 */
void CNavMesh::CommandNavBeginSelecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING ) ))
		return;

	m_isContinuouslySelecting = true;
	m_isContinuouslyDeselecting = false;
	
	PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Stop continuously selecting areas into the selected set
 */
void CNavMesh::CommandNavEndSelecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode(NORMAL) && !IsEditMode(PLACE_PAINTING)))
		return;
	m_isContinuouslySelecting = false;
	m_isContinuouslyDeselecting = false;

	PlayEditSound(CNavMesh::EditSoundType::SOUND_END_AREA);
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavBeginDragSelecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr
		|| (!IsEditMode(NORMAL) && !IsEditMode(PLACE_PAINTING)
					&& !IsEditMode(DRAG_SELECTING)))
		return;

	FindActiveNavArea();

	if ( IsEditMode( DRAG_SELECTING ) )
	{
		ClearDragSelectionSet();
		SetEditMode( NORMAL );
	}
	else
	{
		SetEditMode( DRAG_SELECTING );

		// m_anchor starting corner
		m_anchor = m_editCursorPos;
		m_nDragSelectionVolumeZMax = sm_nav_drag_selection_volume_zmax_offset.GetInt();
		m_nDragSelectionVolumeZMin = sm_nav_drag_selection_volume_zmin_offset.GetInt();
	}
	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavEndDragSelecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;

	if ( IsEditMode( DRAG_SELECTING ) )
	{
		// Transfer drag selected areas to the selected set
		FOR_EACH_VEC( m_dragSelectionSet, it )
		{
			AddToSelectedSet( m_dragSelectionSet[it] );
		}
		SetEditMode( NORMAL );
	}
	else
	{
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
	}

	ClearDragSelectionSet();
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavBeginDragDeselecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr
			|| (!IsEditMode(NORMAL) && !IsEditMode(PLACE_PAINTING)
					&& !IsEditMode(DRAG_SELECTING)))
		return;

	FindActiveNavArea();

	if ( IsEditMode( DRAG_SELECTING ) )
	{
		ClearDragSelectionSet();
		SetEditMode( NORMAL );
	}
	else
	{
		
		SetEditMode( DRAG_SELECTING );
		m_bIsDragDeselecting = true;

		// m_anchor starting corner
		m_anchor = m_editCursorPos;
		m_nDragSelectionVolumeZMax = sm_nav_drag_selection_volume_zmax_offset.GetInt();
		m_nDragSelectionVolumeZMin = sm_nav_drag_selection_volume_zmin_offset.GetInt();
	}
	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavEndDragDeselecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;

	if ( IsEditMode( DRAG_SELECTING ) )
	{
		// Remove drag selected areas from the selected set
		FOR_EACH_VEC( m_dragSelectionSet, it )
		{
			RemoveFromSelectedSet( m_dragSelectionSet[it] );
		}
		SetEditMode( NORMAL );
	}
	else
	{
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
	}

	ClearDragSelectionSet();
	m_bIsDragDeselecting = false;
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavRaiseDragVolumeMax( void )
{
	if (UTIL_GetListenServerEnt() == nullptr)
		return;

	m_nDragSelectionVolumeZMax += 32;
	sm_nav_drag_selection_volume_zmax_offset.SetValue( m_nDragSelectionVolumeZMax );
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavLowerDragVolumeMax( void )
{
	if (UTIL_GetListenServerEnt() == nullptr)
		return;

	m_nDragSelectionVolumeZMax = MAX( 0, m_nDragSelectionVolumeZMax - 32 );
	sm_nav_drag_selection_volume_zmax_offset.SetValue( m_nDragSelectionVolumeZMax );
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavRaiseDragVolumeMin( void )
{
	if (UTIL_GetListenServerEnt() == nullptr)
		return;

	m_nDragSelectionVolumeZMin = MAX( 0, m_nDragSelectionVolumeZMin - 32 );
	sm_nav_drag_selection_volume_zmin_offset.SetValue( m_nDragSelectionVolumeZMin );
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavLowerDragVolumeMin( void )
{
	if (UTIL_GetListenServerEnt() == nullptr)
		return;

	m_nDragSelectionVolumeZMin += 32;
	sm_nav_drag_selection_volume_zmin_offset.SetValue( m_nDragSelectionVolumeZMin );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Start/stop continuously selecting areas into the selected set
 */
void CNavMesh::CommandNavToggleSelecting( bool playSound )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr
			|| (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )) )
		return;

	m_isContinuouslySelecting = !m_isContinuouslySelecting;
	m_isContinuouslyDeselecting = false;

	if ( playSound )
	{
		if (m_isContinuouslySelecting)
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
		}
		else
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_END_AREA);
		}
	}
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Start continuously de-selecting areas from the selected set
 */
void CNavMesh::CommandNavBeginDeselecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr
			|| (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )) )
		return;

	m_isContinuouslyDeselecting = true;
	m_isContinuouslySelecting = false;
	
	PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Stop continuously de-selecting areas from the selected set
 */
void CNavMesh::CommandNavEndDeselecting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr
			|| (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )) )
		return;

	m_isContinuouslyDeselecting = false;
	m_isContinuouslySelecting = false;

	PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Start/stop continuously de-selecting areas from the selected set
 */
void CNavMesh::CommandNavToggleDeselecting( bool playSound )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr
			|| (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )) )
		return;

	m_isContinuouslyDeselecting = !m_isContinuouslyDeselecting;
	m_isContinuouslySelecting = false;

	if ( playSound )
	{
		PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
	}
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Selects all areas that intersect the half-space
 * Arguments: "+z 100", or "-x 30", etc.
 */
void CNavMesh::CommandNavSelectHalfSpace( const CCommand &args )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr
			|| (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )) )
		return;

	if ( args.ArgC() != 3 )
	{
		Warning( "Error:  <+X|-X|+Y|-Y|+Z|-Z> <value>\n" );
		return;
	}

	enum HalfSpaceType
	{
		PLUS_X, MINUS_X,
		PLUS_Y, MINUS_Y,
		PLUS_Z, MINUS_Z,	
	}
	halfSpace = PLUS_X;
	
	if (FStrEq( "+x", args[1] ))
	{
		halfSpace = PLUS_X;
	}
	else if (FStrEq( "-x", args[1] ))
	{
		halfSpace = MINUS_X;
	}
	else if (FStrEq( "+y", args[1] ))
	{
		halfSpace = PLUS_Y;
	}
	else if (FStrEq( "-y", args[1] ))
	{
		halfSpace = MINUS_Y;
	}
	else if (FStrEq( "+z", args[1] ))
	{
		halfSpace = PLUS_Z;
	}
	else if (FStrEq( "-z", args[1] ))
	{
		halfSpace = MINUS_Z;
	}

	float value = atof( args[2] );
	
	Extent extent;
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[it];
		area->GetExtent( &extent );
		
		switch( halfSpace )
		{
			case PLUS_X:
				if (extent.lo.x < value && extent.hi.x < value)
				{
					continue;
				}
				break;

			case PLUS_Y:
				if (extent.lo.y < value && extent.hi.y < value)
				{
					continue;
				}
				break;

			case PLUS_Z:
				if (extent.lo.z < value && extent.hi.z < value)
				{
					continue;
				}
				break;

			case MINUS_X:
				if (extent.lo.x > value && extent.hi.x > value)
				{
					continue;
				}
				break;

			case MINUS_Y:
				if (extent.lo.y > value && extent.hi.y > value)
				{
					continue;
				}
				break;

			case MINUS_Z:
				if (extent.lo.z > value && extent.hi.z > value)
				{
					continue;
				}
				break;
		}

		// toggle membership		
		if ( IsInSelectedSet( area ) )
		{
			RemoveFromSelectedSet( area );
		}
		else
		{
			AddToSelectedSet( area );	
		}
	}

	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Begin shifting selected set in the XY plane
 */
void CNavMesh::CommandNavBeginShiftXY( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;

	if (GetEditMode() == SHIFTING_XY)
	{
		SetEditMode( NORMAL );
		PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
		return;
	}
	SetEditMode( SHIFTING_XY );
	PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);

	// m_anchor starting corner
	m_anchor = m_editCursorPos;
}


//--------------------------------------------------------------------------------------------------------
/**
 * Shift a set of areas, and all connected ladders
 */
class ShiftSet
{
public:
	ShiftSet( const Vector &shift )
	{
		m_shift = shift;
	}

	bool operator()( CNavArea *area )
	{
		area->Shift( m_shift );

		const NavLadderConnectVector *ladders = area->GetLadders( CNavLadder::LADDER_UP );
		int it;
		for( it = 0; it < ladders->Count(); ++it )
		{
			CNavLadder *ladder = (*ladders)[ it ].ladder;
			if ( !m_ladders.HasElement( ladder ) )
			{
				ladder->Shift( m_shift );
				m_ladders.AddToTail( ladder );
			}
		}

		ladders = area->GetLadders( CNavLadder::LADDER_DOWN );
		for( it = 0; it < ladders->Count(); ++it )
		{
			CNavLadder *ladder = (*ladders)[ it ].ladder;
			if ( !m_ladders.HasElement( ladder ) )
			{
				ladder->Shift( m_shift );
				m_ladders.AddToTail( ladder );
			}
		}

		return true;
	}

private:
	CUtlVector< CNavLadder * > m_ladders;
	Vector m_shift;
};


//--------------------------------------------------------------------------------------------------------------
/**
 * End shifting selected set in the XY plane
 */
void CNavMesh::CommandNavEndShiftXY( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;

	SetEditMode( NORMAL );

	Vector shiftAmount = m_editCursorPos - m_anchor;
	shiftAmount.z = 0.0f;

	ShiftSet shift( shiftAmount );

	// update the position of all areas in the selected set
	TheNavMesh->ForAllSelectedAreas( shift );

	PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
}


//--------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_shift, "Shifts the selected areas by the specified amount", FCVAR_CHEAT )
{
	DECLARE_COMMAND_ARGS;

	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;

	TheNavMesh->SetEditMode( CNavMesh::NORMAL );

	Vector shiftAmount( vec3_origin );
	if ( args.ArgC() > 1 )
	{
		shiftAmount.x = atoi( args[1] );

		if ( args.ArgC() > 2 )
		{
			shiftAmount.y = atoi( args[2] );

			if ( args.ArgC() > 3 )
			{
				shiftAmount.z = atoi( args[3] );
			}
		}
	}

	ShiftSet shift( shiftAmount );

	// update the position of all areas in the selected set
	TheNavMesh->ForAllSelectedAreas( shift );

	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);
}



//--------------------------------------------------------------------------------------------------------
static void CommandNavCenterInWorld( void )
{
	if ( !extension->IsCommandIssuedByServerAdmin() )
		return;

	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;

	TheNavMesh->SetEditMode( CNavMesh::NORMAL );

	// Build the nav mesh's extent
	Extent navExtent;
	bool first = true;
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[it];
		if ( first )
		{
			area->GetExtent( &navExtent );
			first = false;
		}
		else
		{
			navExtent.Encompass( area->GetCorner( NORTH_WEST ) );
			navExtent.Encompass( area->GetCorner( NORTH_EAST ) );
			navExtent.Encompass( area->GetCorner( SOUTH_WEST ) );
			navExtent.Encompass( area->GetCorner( SOUTH_EAST ) );
		}
	}

	edict_t* worldEnt = gamehelpers->EdictOfIndex(0);
	// Get the world's extent
	if ( worldEnt == nullptr )
		return;

	Extent worldExtent;
	entities::HWorld world(worldEnt);
	worldExtent.lo = world.GetWorldMins();
	worldExtent.hi = world.GetWorldMaxs();

	// Compute the difference, and shift in XY
	Vector shift = ( navExtent.lo + navExtent.hi - worldExtent.lo - worldExtent.hi ) * 0.5f;
	shift.z = 0.0f;

	// update the position of all areas
	FOR_EACH_VEC( TheNavAreas, it )
	{
		TheNavAreas[ it ]->Shift( shift );
	}

	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_BEGIN_AREA);

	Msg( "Shifting mesh by %f,%f\n", shift.x, shift.y );
}
ConCommand sm_nav_world_center( "sm_nav_world_center", CommandNavCenterInWorld, "Centers the nav mesh in the world", FCVAR_CHEAT );


//--------------------------------------------------------------------------------------------------------------
/**
 * Add invalid areas to selected set
 */
void CNavMesh::CommandNavSelectInvalidAreas( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	ClearSelectedSet();

	Extent areaExtent;
	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area )
		{
			area->GetExtent( &areaExtent );
			for ( float x = areaExtent.lo.x; x + navgenparams->generation_step_size <= areaExtent.hi.x; x += navgenparams->generation_step_size )
			{
				for ( float y = areaExtent.lo.y; y + navgenparams->generation_step_size <= areaExtent.hi.y; y += navgenparams->generation_step_size )
				{
					float nw = area->GetZ( x, y );
					float ne = area->GetZ( x + navgenparams->generation_step_size, y );
					float sw = area->GetZ( x, y + navgenparams->generation_step_size );
					float se = area->GetZ( x + navgenparams->generation_step_size, y + navgenparams->generation_step_size );

					if ( !IsHeightDifferenceValid( nw, ne, sw, se ) ||
						!IsHeightDifferenceValid( ne, nw, sw, se ) ||
						!IsHeightDifferenceValid( sw, ne, nw, se ) ||
						!IsHeightDifferenceValid( se, ne, sw, nw ) )
					{
						AddToSelectedSet( area );
					}
				}
			}
		}
	}

	Msg( "Selected %d areas.\n", m_selectedSet.Count() );
	PlayEditSound(m_selectedSet.Count() > 0 ? CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE : CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Add blocked areas to selected set
 */
void CNavMesh::CommandNavSelectBlockedAreas( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	ClearSelectedSet();

	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area && area->IsBlocked( NAV_TEAM_ANY ) )
		{
			AddToSelectedSet( area );
		}
	}

	Msg( "Selected %d areas.\n", m_selectedSet.Count() );
	PlayEditSound(m_selectedSet.Count() > 0 ? CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE : CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Add obstructed areas to selected set
 */
void CNavMesh::CommandNavSelectObstructedAreas( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	ClearSelectedSet();

	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area && area->HasAvoidanceObstacle(navgenparams->step_height) )
		{
			AddToSelectedSet( area );
		}
	}

	Msg( "Selected %d areas.\n", m_selectedSet.Count() );
	PlayEditSound(m_selectedSet.Count() > 0 ? CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE : CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Add damaging areas to selected set
 */
void CNavMesh::CommandNavSelectDamagingAreas( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	ClearSelectedSet();

	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area && area->IsDamaging() )
		{
			AddToSelectedSet( area );
		}
	}

	Msg( "Selected %d areas.\n", m_selectedSet.Count() );
	PlayEditSound(m_selectedSet.Count() > 0 ? CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE : CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Adds stairs areas to the selected set
 */
void CNavMesh::CommandNavSelectStairs( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if ( player == nullptr || !IsEditMode( NORMAL ) )
		return;

	ClearSelectedSet();

	FOR_EACH_VEC( TheNavAreas, it )
	{
		CNavArea *area = TheNavAreas[ it ];

		if ( area && area->HasAttributes( NAV_MESH_STAIRS ) )
		{
			AddToSelectedSet( area );
		}
	}

	Msg( "Selected %d areas.\n", m_selectedSet.Count() );
	PlayEditSound(m_selectedSet.Count() > 0 ? CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE : CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
}


//--------------------------------------------------------------------------------------------------------------
// Adds areas not connected to mesh to the selected set
void CNavMesh::CommandNavSelectOrphans( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || (!IsEditMode( NORMAL ) && !IsEditMode( PLACE_PAINTING )) )
		return;

	FindActiveNavArea();

	CNavArea *start = m_selectedArea != nullptr ? m_selectedArea: m_markedArea;
	if ( start )
	{
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
		// collect all areas connected to this area
		SelectCollector collector;
		SearchSurroundingAreas( start, start->GetCenter(), collector, -1,
					INCLUDE_BLOCKED_AREAS | INCLUDE_INCOMING_CONNECTIONS );

		// toggle the selected set to reveal the orphans
		CommandNavToggleSelectedSet();
	}

	SetMarkedArea( nullptr );			// unmark the mark area

}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavSplit( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	NotifyDangerousEditCommandWasUsed();
	FindActiveNavArea();

	if ( m_selectedArea )
	{
		if (m_selectedArea->SplitEdit(m_splitAlongX, m_splitEdge))
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_SPLIT_AREA);
		}
		else
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_CONNECT_FAIL);
		}
	}

	StripNavigationAreas();

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
static bool MakeSniperSpots( CNavArea *area )
{
	if ( !area )
		return false;

	bool splitAlongX;
	float splitEdge;

	const float minSplitSize = 2.0f; // ensure the first split is larger than this

	float sizeX = area->GetSizeX();
	float sizeY = area->GetSizeY();

	if ( sizeX > navgenparams->generation_step_size && sizeX > sizeY )
	{
		splitEdge = RoundToUnits( area->GetCorner( NORTH_WEST ).x, navgenparams->generation_step_size );
		if ( splitEdge < area->GetCorner( NORTH_WEST ).x + minSplitSize )
			splitEdge += navgenparams->generation_step_size;
		splitAlongX = false;
	}
	else if ( sizeY > navgenparams->generation_step_size && sizeY > sizeX )
	{
		splitEdge = RoundToUnits( area->GetCorner( NORTH_WEST ).y, navgenparams->generation_step_size );
		if ( splitEdge < area->GetCorner( NORTH_WEST ).y + minSplitSize )
			splitEdge += navgenparams->generation_step_size;
		splitAlongX = true;
	}
	else
	{
		return false;
	}

	CNavArea *first, *second;
	if ( !area->SplitEdit( splitAlongX, splitEdge, &first, &second ) )
	{
		return false;
	}

	first->Disconnect( second );
	second->Disconnect( first );

	MakeSniperSpots( first );
	MakeSniperSpots( second );

	return true;
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavMakeSniperSpots( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		// recursively split the area
		MakeSniperSpots(m_selectedArea);
		PlayEditSound(CNavMesh::EditSoundType::SOUND_SPLIT_AREA);
	}
	else
	{
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
	}

	StripNavigationAreas();

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavMerge( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	NotifyDangerousEditCommandWasUsed();
	FindActiveNavArea();

	if ( m_selectedArea )
	{
		CNavArea *other = m_markedArea;
		if ( !m_markedArea && m_selectedSet.Count() == 1 )
		{
			other = m_selectedSet[0];
		}

		if ( other && other != m_selectedArea )
		{
			PlayEditSound(m_selectedArea->MergeEdit(this, other) ? CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE : CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
		}
		else
		{
			META_CONPRINT( "To merge, mark an area, highlight a second area, then invoke the merge command \n" );
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
		}
	}

	StripNavigationAreas();

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
	ClearSelectedSet();
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavMark( const CCommand &args )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;
		
	if (!IsSelectedSetEmpty())
	{
		// add or remove areas from the selected set
		if (IsInSelectedSet( m_selectedArea ))
		{
			// remove from set
			PlayEditSound(EditSoundType::SOUND_GENERIC_OFF);
			RemoveFromSelectedSet( m_selectedArea );
		}
		else
		{
			// add to set
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
			AddToSelectedSet( m_selectedArea );
		}
		return;
	}

	FindActiveNavArea();

	if ( m_markedArea || m_markedLadder )
	{
		// Unmark area or ladder
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		Msg("Area unmarked.\n");
		SetMarkedArea( nullptr );
	}
	else if ( args.ArgC() > 1 )
	{
		if ( FStrEq( args[1], "ladder" ) )
		{
			if ( args.ArgC() > 2 )
			{
				const char *ladderIDNameToMark = args[2];
				if ( ladderIDNameToMark )
				{
					unsigned int ladderIDToMark = atoi( ladderIDNameToMark );
					if ( ladderIDToMark != 0 )
					{
						CNavLadder *ladder = TheNavMesh->GetLadderByID( ladderIDToMark );
						if ( ladder )
						{
							PlayEditSound(EditSoundType::SOUND_GENERIC_OFF);
							SetMarkedLadder( ladder );
							Msg("Marked Ladder is connected to %d Areas\n", static_cast<int>(m_markedLadder->GetConnectionsCount()));
						}
					}
				}
			}
		}
		else
		{
			const char *areaIDNameToMark = args[1];
			if( areaIDNameToMark != NULL )
			{
				unsigned int areaIDToMark = atoi(areaIDNameToMark);
				if( areaIDToMark != 0 )
				{
					CNavArea *areaToMark = NULL;
					FOR_EACH_VEC( TheNavAreas, nit )
					{
						if( TheNavAreas[nit]->GetID() == areaIDToMark )
						{
							areaToMark = TheNavAreas[nit];
							break;
						}
					}
					if( areaToMark )
					{
						PlayEditSound(EditSoundType::SOUND_GENERIC_OFF);
						SetMarkedArea( areaToMark );

						int connected = 0;
						connected += GetMarkedArea()->GetAdjacentCount( NORTH );
						connected += GetMarkedArea()->GetAdjacentCount( SOUTH );
						connected += GetMarkedArea()->GetAdjacentCount( EAST );
						connected += GetMarkedArea()->GetAdjacentCount( WEST );
						connected += static_cast<int>(GetMarkedArea()->GetOffMeshConnectionCount());

						Msg( "Marked Area is connected to %d other Areas\n", connected );
					}
				}
			}
		}
	}
	else if ( m_selectedArea )
	{
		// Mark an area
		PlayEditSound(EditSoundType::SOUND_GENERIC_OFF);
		SetMarkedArea( m_selectedArea );

		int connected = 0;
		connected += GetMarkedArea()->GetAdjacentCount( NORTH );
		connected += GetMarkedArea()->GetAdjacentCount( SOUTH );
		connected += GetMarkedArea()->GetAdjacentCount( EAST );
		connected += GetMarkedArea()->GetAdjacentCount( WEST );
		connected += static_cast<int>(GetMarkedArea()->GetOffMeshConnectionCount());

		Msg( "Marked Area is connected to %d other Areas\n", connected );
	}
	else if ( m_selectedLadder )
	{
		// Mark a ladder
		PlayEditSound(EditSoundType::SOUND_GENERIC_OFF);
		SetMarkedLadder( m_selectedLadder );
		Msg("Marked Ladder is connected to %d Areas\n", static_cast<int>(m_markedLadder->GetConnectionsCount()));
	}

	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavUnmark( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE);
	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavBeginArea( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;

	if ( !(IsEditMode( CREATING_AREA ) || IsEditMode( CREATING_LADDER ) || IsEditMode( NORMAL )) )
	{
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	FindActiveNavArea();

	if ( IsEditMode( CREATING_AREA ) )
	{
		SetEditMode( NORMAL );
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
	}
	else if ( IsEditMode( CREATING_LADDER ) )
	{
		SetEditMode( NORMAL );
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
	}
	else if ( m_climbableSurface )
	{
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		
		SetEditMode( CREATING_LADDER );

		// m_ladderAnchor starting corner
		m_ladderAnchor = m_editCursorPos;
		m_ladderNormal = m_surfaceNormal;
	}
	else
	{
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		
		SetEditMode( CREATING_AREA );

		// m_anchor starting corner
		m_anchor = m_editCursorPos;
	}

	SetMarkedArea(nullptr);			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavEndArea( void )
{
	edict_t* player = UTIL_GetListenServerEnt();

	if (!player)
		return;

	if ( !(IsEditMode( CREATING_AREA ) || IsEditMode( CREATING_LADDER ) || IsEditMode( NORMAL )) )
	{
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	if ( IsEditMode( CREATING_AREA ) )
	{
		SetEditMode( NORMAL );
		
		// create the new nav area
		Vector endPos = m_editCursorPos;
		endPos.z = m_anchor.z;
		
		// We're a manually-created area, so let's look around to see what's nearby
		CNavArea *nearby = GetMarkedArea();
		if ( !nearby )
		{
			nearby = TheNavMesh->GetNearestNavArea( m_editCursorPos + Vector( 0, 0, navgenparams->human_height ),
					10000.0f, true );
		}
		if ( !nearby )
		{
			nearby = TheNavMesh->GetNearestNavArea( endPos + Vector( 0, 0, navgenparams->human_height ), 10000.0f, true );
		}
		if ( !nearby )
		{
			nearby = TheNavMesh->GetNearestNavArea( m_editCursorPos );
		}
		if ( !nearby )
		{
			nearby = TheNavMesh->GetNearestNavArea( endPos );
		}

		CNavArea *newArea = CreateArea();
		if (newArea == nullptr)
		{
			smutils->LogError(myself, "NavEndArea: FATAL! Failed to allocate nav area object, out of memory!");
			PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
			return;
		}
		
		newArea->Build( m_anchor, endPos );

		if ( nearby )
		{
			newArea->InheritAttributes( nearby );	// inherit from the nearby area
		}

		TheNavAreas.AddToTail( newArea );
		TheNavMesh->AddNavArea( newArea );
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);

		if (sm_nav_create_place_on_ground.GetBool())
		{
			newArea->PlaceOnGround( NUM_CORNERS );
		}

		// if we have a marked area, inter-connect the two
		if (GetMarkedArea())
		{
			Extent extent;
			GetMarkedArea()->GetExtent( &extent );

			if (m_anchor.x > extent.hi.x && m_editCursorPos.x > extent.hi.x)
			{
				GetMarkedArea()->ConnectTo( newArea, EAST );
				newArea->ConnectTo( GetMarkedArea(), WEST );
			}
			else if (m_anchor.x < extent.lo.x && m_editCursorPos.x < extent.lo.x)
			{
				GetMarkedArea()->ConnectTo( newArea, WEST );
				newArea->ConnectTo( GetMarkedArea(), EAST );
			}
			else if (m_anchor.y > extent.hi.y && m_editCursorPos.y > extent.hi.y)
			{
				GetMarkedArea()->ConnectTo( newArea, SOUTH );
				newArea->ConnectTo( GetMarkedArea(), NORTH );
			}
			else if (m_anchor.y < extent.lo.y && m_editCursorPos.y < extent.lo.y)
			{
				GetMarkedArea()->ConnectTo( newArea, NORTH );
				newArea->ConnectTo( GetMarkedArea(), SOUTH );
			}

			// propogate marked area to new area
			SetMarkedArea( newArea );
		}

		TheNavMesh->OnEditCreateNotify( newArea );
		Msg("Created new nav area #%u \n", newArea->GetID());
	}
	else if ( IsEditMode( CREATING_LADDER ) )
	{
		SetEditMode( NORMAL );
	
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);

		Vector corner1, corner2, corner3;
		if ( m_climbableSurface && FindLadderCorners( &corner1, &corner2, &corner3 ) )
		{
			// m_ladderAnchor and corner2 are at the same Z, and corner1 & corner3 share Z.
			Vector top = (m_ladderAnchor + corner2) * 0.5f;
			Vector bottom = (corner1 + corner3) * 0.5f;
			if ( top.z < bottom.z )
			{
				Vector tmp = top;
				top = bottom;
				bottom = tmp;
			}
			CreateLadder( top, bottom, m_ladderAnchor.DistTo( corner2 ), m_surfaceNormal.AsVector2D(),
					navgenparams->human_height );
		}
		else
		{
			PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
		}
	}
	else
	{
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
	}

	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavConnect( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	FindActiveNavArea();

	Vector center;
	float halfWidth;
	if ( m_selectedSet.Count() > 1 )
	{
		bool bValid = true;
		for ( int i = 1; i < m_selectedSet.Count(); ++i )
		{
			// Make sure all connections are valid
			CNavArea *first = m_selectedSet[0];
			CNavArea *second = m_selectedSet[i];

			NavDirType dir = second->ComputeLargestPortal( first, &center, &halfWidth );
			if (dir == NUM_DIRECTIONS)
			{
				PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
				bValid = false;
				break;
			}

			dir = first->ComputeLargestPortal( second, &center, &halfWidth );
			if (dir == NUM_DIRECTIONS)
			{
				PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
				bValid = false;
				break;
			}
		}

		if ( bValid )
		{
			for ( int i = 1; i < m_selectedSet.Count(); ++i )
			{
				CNavArea *first = m_selectedSet[0];
				CNavArea *second = m_selectedSet[i];

				NavDirType dir = second->ComputeLargestPortal( first, &center, &halfWidth );
				second->ConnectTo( first, dir );

				dir = first->ComputeLargestPortal( second, &center, &halfWidth );
				first->ConnectTo( second, dir );
				PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
			}
		}
	}
	else if ( m_selectedArea )
	{
		if ( m_markedLadder )
		{
			m_markedLadder->ConnectTo( m_selectedArea );
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		}
		else if ( m_markedArea )
		{
			NavDirType dir = GetMarkedArea()->ComputeLargestPortal( m_selectedArea, &center, &halfWidth );
			if (dir == NUM_DIRECTIONS)
			{
				PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
			}
			else
			{
				m_markedArea->ConnectTo( m_selectedArea, dir );
				PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
			}
		}
		else
		{
			if ( m_selectedSet.Count() == 1 )
			{
				CNavArea *area = m_selectedSet[0];
				NavDirType dir = area->ComputeLargestPortal( m_selectedArea, &center, &halfWidth );
				if (dir == NUM_DIRECTIONS)
				{
					PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
				}
				else
				{
					area->ConnectTo( m_selectedArea, dir );
					PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
				}
			}
			else
			{
				Msg( "To connect areas, mark an area, highlight a second area, then invoke the connect command. Make sure the cursor is directly north, south, east, or west of the marked area. \n" );
				PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
			}
		}
	}
	else if ( m_selectedLadder )
	{
		if ( m_markedArea )
		{
			m_markedArea->ConnectTo( m_selectedLadder );
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		}
		else
		{
			Msg( "To connect areas, mark an area, highlight a second area, then invoke the connect command. Make sure the cursor is directly north, south, east, or west of the marked area. \n" );
			PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
		}
	}

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
	ClearSelectedSet();
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavDisconnect( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	FindActiveNavArea();

	if ( m_selectedSet.Count() > 1 )
	{
		bool bValid = true;
		for ( int i = 1; i < m_selectedSet.Count(); ++i )
		{
			// 2 areas are selected, so connect them bi-directionally
			CNavArea *first = m_selectedSet[0];
			CNavArea *second = m_selectedSet[i];
			if ( !first->IsConnected( second, NUM_DIRECTIONS ) && !second->IsConnected( first, NUM_DIRECTIONS ) )
			{
				PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
				bValid = false;
				break;
			}
		}

		if ( bValid )
		{
			for ( int i = 1; i < m_selectedSet.Count(); ++i )
			{
				// 2 areas are selected, so connect them bi-directionally
				CNavArea *first = m_selectedSet[0];
				CNavArea *second = m_selectedSet[i];
				first->Disconnect( second );
				second->Disconnect( first );
			}
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		}
	}
	else if ( m_selectedArea )
	{
		if ( m_markedArea )
		{
			m_markedArea->Disconnect( m_selectedArea );
			m_selectedArea->Disconnect( m_markedArea );
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		}
		else if ( m_selectedSet.Count() == 1 )
		{
			m_selectedSet[0]->Disconnect( m_selectedArea );
			m_selectedArea->Disconnect( m_selectedSet[0] );
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		}
		else
		{
			if ( m_markedLadder )
			{
				m_markedLadder->Disconnect( m_selectedArea );
				m_selectedArea->Disconnect( m_markedLadder );
				PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
			}
			else
			{
				Msg( "To disconnect areas, mark an area, highlight a second area, then invoke the disconnect command. This will remove all connections between the two areas. \n" );
				PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
			}
		}
	}
	else if ( m_selectedLadder )
	{
		if ( m_markedArea )
		{
			m_markedArea->Disconnect( m_selectedLadder );
			m_selectedLadder->Disconnect( m_markedArea );
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		}
		if ( m_selectedSet.Count() == 1 )
		{
			m_selectedSet[0]->Disconnect( m_selectedLadder );
			m_selectedLadder->Disconnect( m_selectedSet[0] );
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		}
		else
		{
			Msg( "To disconnect areas, mark an area, highlight a second area, then invoke the disconnect command. This will remove all connections between the two areas. \n" );
			PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
		}
	}

	ClearSelectedSet();
	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
// Disconnect all outgoing one-way connects from each area in the selected set
void CNavMesh::CommandNavDisconnectOutgoingOneWays( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if ( !player || !IsEditMode( NORMAL ) )
		return;

	if ( m_selectedSet.Count() == 0 )
	{
		FindActiveNavArea();

		if ( !m_selectedArea )
		{
			return;
		}

		m_selectedSet.AddToTail( m_selectedArea );
	}

	for ( int i = 0; i < m_selectedSet.Count(); ++i )
	{
		CNavArea *area = m_selectedSet[i];

		CUtlVector< CNavArea * > adjVector;
		area->CollectAdjacentAreas( &adjVector );

		for( int j=0; j<adjVector.Count(); ++j )
		{
			CNavArea *adj = adjVector[j];

			if ( !adj->IsConnected( area, NUM_DIRECTIONS ) )
			{
				// no connect back - this is a one-way connection
				area->Disconnect( adj );
			}
		}
	}
	PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);

	ClearSelectedSet();
	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavSplice( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	NotifyDangerousEditCommandWasUsed();
	FindActiveNavArea();

	if ( m_selectedArea )
	{
		if (GetMarkedArea())
		{
			if (m_selectedArea->SpliceEdit(GetMarkedArea()))
			{
				PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
			}
		}
		else
		{
			META_CONPRINT( "To splice, mark an area, highlight a second area, then invoke the splice command to create an area between them. \n" );
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
		}
	}

	SetMarkedArea( nullptr );			// unmark the mark area
	ClearSelectedSet();
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Toggle an attribute on given area
 */
void CNavMesh::DoToggleAttribute( CNavArea *area, NavAttributeType attribute )
{
	area->SetAttributes( area->GetAttributes() ^ attribute );

	// keep a list of all "transient" nav areas
	if ((attribute & NAV_MESH_TRANSIENT) != 0)
	{
		if ( area->GetAttributes() & NAV_MESH_TRANSIENT )
		{
			m_transientAreas.push_back(area);
		}
		else
		{
			auto it = std::find(m_transientAreas.begin(), m_transientAreas.end(), area);

			if (it != m_transientAreas.end())
			{
				m_transientAreas.erase(it);
			}
		}
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavToggleAttribute( NavAttributeType attribute )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	if ( IsSelectedSetEmpty() )
	{
		// the old way
		FindActiveNavArea();

		if ( m_selectedArea )
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_TOGGLE);
			DoToggleAttribute( m_selectedArea, attribute );			
		}
	}
	else
	{
		// toggle the attribute in all areas in the selected set
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_TOGGLE);

		FOR_EACH_VEC( m_selectedSet, it )
		{
			DoToggleAttribute( m_selectedSet[ it ], attribute );
		}

		Msg( "Changed attribute in %d areas\n", m_selectedSet.Count() );

		ClearSelectedSet();		
	}

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavTogglePlaceMode( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr)
		return;
	SetEditMode(  IsEditMode( PLACE_PAINTING ) ? NORMAL : PLACE_PAINTING );
	PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavPlaceFloodFill( void )
{
	if (UTIL_GetListenServerEnt() == nullptr || !IsEditMode( PLACE_PAINTING ) )
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		PlaceFloodFillFunctor pff( m_selectedArea );
		SearchSurroundingAreas( m_selectedArea, m_selectedArea->GetCenter(), pff );
	}

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavPlaceSet( void )
{
	if (UTIL_GetListenServerEnt() == nullptr || !IsEditMode( PLACE_PAINTING ) )
		return;

	if ( !IsSelectedSetEmpty() )
	{
		FOR_EACH_VEC( m_selectedSet, it )
		{
			m_selectedSet[ it ]->SetPlace( TheNavMesh->GetNavPlace() );
		}
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavPlacePick( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( PLACE_PAINTING ) )
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		TheNavMesh->SetNavPlace( m_selectedArea->GetPlace() );
	}

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavTogglePlacePainting( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( PLACE_PAINTING ) )
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		if (m_isPlacePainting)
		{
			m_isPlacePainting = false;
			PlayEditSound(EditSoundType::SOUND_SWITCH_OFF);
		}
		else
		{
			m_isPlacePainting = true;

			PlayEditSound(EditSoundType::SOUND_SWITCH_ON);

			// paint the initial area
			m_selectedArea->SetPlace( TheNavMesh->GetNavPlace() );
		}
	}

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavMarkUnnamed( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		if (GetMarkedArea())
		{
			// EmitSound(player, "EDIT_MARK_UNNAMED.Enable" );
			SetMarkedArea( nullptr );
		}
		else
		{
			SetMarkedArea( nullptr );
			FOR_EACH_VEC( TheNavAreas, it )
			{
				CNavArea *area = TheNavAreas[ it ];

				if ( area->GetPlace() == 0 )
				{
					SetMarkedArea( area );
					break;
				}
			}
			if ( !GetMarkedArea() )
			{
				PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
			}
			else
			{
				PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE);

				int connected = 0;
				connected += GetMarkedArea()->GetAdjacentCount( NORTH );
				connected += GetMarkedArea()->GetAdjacentCount( SOUTH );
				connected += GetMarkedArea()->GetAdjacentCount( EAST );
				connected += GetMarkedArea()->GetAdjacentCount( WEST );
				connected += static_cast<int>(GetMarkedArea()->GetOffMeshConnectionCount());

				int totalUnnamedAreas = 0;
				FOR_EACH_VEC( TheNavAreas, it )
				{
					if ( TheNavAreas[ it ]->GetPlace() == 0 )
					{
						++totalUnnamedAreas;
					}
				}

				Msg( "Marked Area is connected to %d other Areas - there are %d total unnamed areas\n", connected, totalUnnamedAreas );
			}
		}
	}

	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavCornerSelect( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	FindActiveNavArea();

	if ( m_selectedArea )
	{
		if (GetMarkedArea())
		{
			int corner = (m_markedCorner + 1) % (NUM_CORNERS + 1);
			m_markedCorner = (NavCornerType)corner;
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ENABLE);
		}
		else
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DISABLE);
		}
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavCornerRaise( const CCommand &args )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	int amount = 1;
	if ( args.ArgC() > 1 )
	{
		amount = atoi( args[1] );
	}

	if (IsSelectedSetEmpty())
	{
		// the old way
		FindActiveNavArea();

		if ( m_selectedArea )
		{
			if (GetMarkedArea())
			{
				GetMarkedArea()->RaiseCorner( m_markedCorner, amount );
				PlayEditSound(CNavMesh::EditSoundType::SOUND_MOVE_CORNER);
			}
			else
			{
				PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DENIED);
			}
		}
	}
	else
	{
		// raise all areas in the selected set
		PlayEditSound(CNavMesh::EditSoundType::SOUND_MOVE_CORNER);

		FOR_EACH_VEC( m_selectedSet, it )
		{
			m_selectedSet[ it ]->RaiseCorner( NUM_CORNERS, amount, false );
		}

		Msg( "Raised %d areas\n", m_selectedSet.Count() );
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavCornerLower( const CCommand &args )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	int amount = -1;
	if ( args.ArgC() > 1 )
	{
		amount = -atoi( args[1] );
	}

	if (IsSelectedSetEmpty())
	{
		// the old way
		FindActiveNavArea();

		if ( m_selectedArea )
		{
			if (GetMarkedArea())
			{
				GetMarkedArea()->RaiseCorner( m_markedCorner, amount );
				PlayEditSound(CNavMesh::EditSoundType::SOUND_MOVE_CORNER);
			}
			else
			{
				PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DENIED);
			}
		}
	}
	else
	{
		// raise all areas in the selected set
		PlayEditSound(CNavMesh::EditSoundType::SOUND_MOVE_CORNER);

		FOR_EACH_VEC( m_selectedSet, it )
		{
			 m_selectedSet[ it ]->RaiseCorner( NUM_CORNERS, amount, false );
		}

		Msg( "Lowered %d areas\n", m_selectedSet.Count() );
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavCornerPlaceOnGround( const CCommand &args )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	float inset = 0.0f;
	if ( args.ArgC() == 2 )
	{
		inset = atof(args[1]);
	}

	if (IsSelectedSetEmpty())
	{
		// the old way
		FindActiveNavArea();

		if ( m_selectedArea )
		{
			if ( m_markedArea )
			{
				m_markedArea->PlaceOnGround( m_markedCorner, inset );
			}
			else
			{
				m_selectedArea->PlaceOnGround( NUM_CORNERS, inset );
			}
			PlayEditSound(CNavMesh::EditSoundType::SOUND_MOVE_CORNER);
		}
		else
		{
			PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_DENIED);
		}
	}
	else
	{
		// snap all areas in the selected set to the ground
		PlayEditSound(CNavMesh::EditSoundType::SOUND_MOVE_CORNER);

		FOR_EACH_VEC( m_selectedSet, it )
		{
			m_selectedSet[ it ]->PlaceOnGround( NUM_CORNERS, inset );
		}

		Msg( "Placed %d areas on the ground\n", m_selectedSet.Count() );
	}
}

void CNavMesh::CommandNavCornerPlaceAtFeet(const CCommand& args)
{
	edict_t* player = UTIL_GetListenServerEnt();

	if (player == nullptr || !IsEditMode(NORMAL))
		return;

	bool raiseadjareas = true;

	if (args.ArgC() > 1)
	{
		raiseadjareas = UtilHelpers::StringToBoolean(args[1]);
	}

	const Vector& origin = UtilHelpers::getEntityOrigin(player);

	if (m_markedArea)
	{
		if (m_markedCorner == NUM_CORNERS)
		{
			for (int i = 0; i < static_cast<int>(NavCornerType::NUM_CORNERS); i++)
			{
				Vector corner = m_markedArea->GetCorner(static_cast<NavCornerType>(i));
				float z = (origin.z - corner.z);
				m_markedArea->RaiseCorner(static_cast<NavCornerType>(i), static_cast<int>(std::round(z)), raiseadjareas);
			}
		}
		else
		{
			Vector corner = m_markedArea->GetCorner(m_markedCorner);
			float z = (origin.z - corner.z);
			m_markedArea->RaiseCorner(m_markedCorner, static_cast<int>(std::round(z)), raiseadjareas);
		}

		Msg("Area corner placed at %3.2f \n", origin.z);
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
	}
	else
	{
		Msg("Mark an area first! \n");
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
	}
}

void CNavMesh::CommandNavCornerPlaceOnGroundCustom(float z, const Vector* start, bool raiseAdjacent)
{
	trace_t tr;
	unsigned int mask = GetGenerationTraceMask();
	Vector end;

	if (m_markedArea)
	{
		if (m_markedCorner == NUM_CORNERS)
		{
			for (int i = 0; i < static_cast<int>(NavCornerType::NUM_CORNERS); i++)
			{
				Vector corner = m_markedArea->GetCorner(static_cast<NavCornerType>(i));
				float original_z = corner.z;
				corner.z = start != nullptr ? start->z : (corner.z + z);
				end = corner;
				end.z -= 8192.0f;
				trace::line(corner, end, mask, tr);
				float end_z = (tr.endpos.z - original_z);
				m_markedArea->RaiseCorner(static_cast<NavCornerType>(i), static_cast<int>(std::round(end_z)), raiseAdjacent);
			}
		}
		else
		{
			Vector corner = m_markedArea->GetCorner(m_markedCorner);
			float original_z = corner.z;
			corner.z = start != nullptr ? start->z : (corner.z + z);
			end = corner;
			end.z -= 8192.0f;
			trace::line(corner, end, mask, tr);
			float end_z = (tr.endpos.z - original_z);
			m_markedArea->RaiseCorner(m_markedCorner, static_cast<int>(std::round(end_z)), raiseAdjacent);
		}

		Msg("Area corner placed at ground. \n");
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
	}
	else
	{
		if (!IsSelectedSetEmpty())
		{
			FOR_EACH_VEC(m_selectedSet, it)
			{
				CNavArea* area = m_selectedSet[it];

				for (int i = 0; i < static_cast<int>(NavCornerType::NUM_CORNERS); i++)
				{
					Vector corner = area->GetCorner(static_cast<NavCornerType>(i));
					float original_z = corner.z;
					corner.z = start != nullptr ? start->z : (corner.z + z);
					end = corner;
					end.z -= 8192.0f;
					trace::line(corner, end, mask, tr);
					float end_z = (tr.endpos.z - original_z);
					area->RaiseCorner(static_cast<NavCornerType>(i), static_cast<int>(std::round(end_z)), raiseAdjacent);
				}
			}

			Msg("Area corner placed at ground. \n");
			PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
			return;
		}

		if (FindActiveNavArea() && m_selectedArea)
		{
			for (int i = 0; i < static_cast<int>(NavCornerType::NUM_CORNERS); i++)
			{
				Vector corner = m_selectedArea->GetCorner(static_cast<NavCornerType>(i));
				float original_z = corner.z;
				corner.z = start != nullptr ? start->z : (corner.z + z);
				end = corner;
				end.z -= 8192.0f;
				trace::line(corner, end, mask, tr);
				float end_z = (tr.endpos.z - original_z);
				m_selectedArea->RaiseCorner(static_cast<NavCornerType>(i), static_cast<int>(std::round(end_z)), raiseAdjacent);
			}

			Msg("Area corner placed at ground. \n");
			PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
			return;
		}


		Msg("Mark an area first! \n");
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
	}
}

//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavWarpToMark( void )
{
	edict_t* ent = UTIL_GetListenServerEnt();
	if (ent == nullptr || !IsEditMode( NORMAL ) )
		return;

	CNavArea *targetArea = GetMarkedArea();
	if ( !targetArea && !IsSelectedSetEmpty() )
	{
		targetArea = m_selectedSet[0];
	}
	IPlayerInfo* player = playerinfomanager->GetPlayerInfo(ent);
	if ( targetArea )
	{
		Vector origin = targetArea->GetCenter() + Vector( 0, 0, navgenparams->human_height );
		QAngle angles = player->GetAbsAngles();
		entities::HBaseEntity be(ent);
		be.Teleport(origin, &angles, nullptr);
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
	}
	else if ( GetMarkedLadder() )
	{
		CNavLadder *ladder = GetMarkedLadder();

		QAngle angles = player->GetAbsAngles();
		Vector origin = (ladder->m_top + ladder->m_bottom)/2;
		origin.x += ladder->GetNormal().x * navgenparams->generation_step_size;
		origin.y += ladder->GetNormal().y * navgenparams->generation_step_size;
		entities::HBaseEntity be(ent);
		be.Teleport(origin, &angles, nullptr);
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
	}
	else
	{
		PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
	}
}


//--------------------------------------------------------------------------------------------------------------
void CNavMesh::CommandNavLadderFlip( void )
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode( NORMAL ) )
		return;

	FindActiveNavArea();

	if ( m_selectedLadder )
	{
		// flip direction
		PlayEditSound(CNavMesh::EditSoundType::SOUND_MOVE_CORNER);
		m_selectedLadder->SetDir( OppositeDirection( m_selectedLadder->GetDir() ) );
	}

	SetMarkedArea( nullptr );			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
}

CON_COMMAND(sm_nav_offmesh_list_all_types, "List all available 'Link' connection types.")
{
	Msg("Off-Mesh Connection Types: \n");
	for (int i = 1; i < static_cast<int>(OffMeshConnectionType::MAX_OFFMESH_CONNECTION_TYPES); i++)
	{
		Msg("ID %i : %s \n", i, NavOffMeshConnection::OffMeshConnectionTypeToString(static_cast<OffMeshConnectionType>(i)));
	}
}

CON_COMMAND_F(sm_nav_offmesh_connect, "Connect nav areas via special link connections.", FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		Msg("Usage: sm_nav_offmesh_connect <offmesh type ID> \n");
		return;
	}

	long long input = atoll(args[1]);

	if (input <= static_cast<long long>(OffMeshConnectionType::OFFMESH_INVALID) || input >= static_cast<long long>(OffMeshConnectionType::MAX_OFFMESH_CONNECTION_TYPES))
	{
		Warning("Link type is invalid!\n");
		TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	std::uint32_t linktype = static_cast<std::uint32_t>(input);

	TheNavMesh->CommandNavConnectViaOffMeshLink(linktype);
}

void CNavMesh::CommandNavConnectViaOffMeshLink(std::uint32_t linktype)
{
	edict_t* ent = UTIL_GetListenServerEnt();

	if (ent == nullptr || !IsEditMode(NORMAL))
		return;

	/**
	 * Creates a special link between two areas
	 * 
	*/

	if (m_markedArea == nullptr)
	{
		META_CONPRINT("Mark a nav area first! \n");
		PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
		return;
	}

	CNavArea* startArea = m_markedArea;
	FindActiveNavArea();

	if (m_selectedArea == nullptr)
	{
		META_CONPRINT("Aim at the destination area! \n");
		PlayEditSound(EditSoundType::SOUND_CONNECT_FAIL);
		return;
	}

	CBaseExtPlayer player(ent);
	CNavArea* endArea = m_selectedArea;
	Vector linkEnd = player.GetAbsOrigin();

	if (!endArea->Contains(linkEnd))
	{
		META_CONPRINT("OffMesh destination outside destination nav area!\n");
	}

	if (startArea == endArea)
	{
		META_CONPRINTF("Start area and end area are the same! %p == %p \n", startArea, endArea);
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	startArea->ConnectTo(endArea, static_cast<OffMeshConnectionType>(linktype), m_linkorigin, linkEnd);
	NDebugOverlay::SweptBox(linkEnd, linkEnd, player.GetMins(), player.GetMaxs(), vec3_angle, 0, 128, 0, 255, 10.0f);
	NDebugOverlay::Line(m_linkorigin, linkEnd, 0, 0, 200, true, 10.0f);
	META_CONPRINTF("Creating a new offmesh connection between area #%i and area #%i \n", startArea->GetID(), endArea->GetID());
	PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);

	SetMarkedArea(nullptr);			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
	ClearSelectedSet();
}

CON_COMMAND_F(sm_nav_offmesh_disconnect, "Disconnect nav areas via special link connections.", FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		Msg("Usage: sm_nav_offmesh_disconnect <link type ID> \n");
		return;
	}

	long long input = atoll(args[1]);

	if (input <= static_cast<long long>(OffMeshConnectionType::OFFMESH_INVALID) || input >= static_cast<long long>(OffMeshConnectionType::MAX_OFFMESH_CONNECTION_TYPES))
	{
		Warning("Link type is invalid!\n");
		TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	uint32_t linktype = static_cast<uint32_t>(input);

	TheNavMesh->CommandNavDisconnectOffMeshLink(linktype);
}

void CNavMesh::CommandNavDisconnectOffMeshLink(uint32_t linktype)
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode(NORMAL))
		return;

	FindActiveNavArea();

	if (m_selectedSet.Count() > 1)
	{
		bool bValid = true;
		for (int i = 1; i < m_selectedSet.Count(); ++i)
		{
			// Make sure all connections are valid
			CNavArea* first = m_selectedSet[0];
			CNavArea* second = m_selectedSet[i];

			first->Disconnect(second, static_cast<OffMeshConnectionType>(linktype));
			PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
		}
	}
	else if (m_selectedArea)
	{
		if (m_markedArea)
		{
			m_markedArea->Disconnect(m_selectedArea, static_cast<OffMeshConnectionType>(linktype));
			PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
		}
		else
		{
			if (m_selectedSet.Count() == 1)
			{
				CNavArea* area = m_selectedSet[0];
				area->Disconnect(m_selectedArea, static_cast<OffMeshConnectionType>(linktype));
				PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
			}
			else
			{
				Msg("To disconnect areas, mark an area, highlight a second area, then invoke the connect command. Make sure the cursor is directly north, south, east, or west of the marked area.");
				PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
			}
		}
	}

	SetMarkedArea(NULL);			// unmark the mark area
	m_markedCorner = NUM_CORNERS;	// clear the corner selection
	ClearSelectedSet();
}

CON_COMMAND_F(sm_nav_offmesh_purge, "Removes all off-mesh connections from an area.", FCVAR_CHEAT)
{
	TheNavMesh->CommandNavPurgeAllOffmeshLinks();
}

void CNavMesh::CommandNavPurgeAllOffmeshLinks()
{
	if (m_markedArea)
	{
		m_markedArea->DisconnectAllOffMeshConnections();
		Msg("Removed all off-mesh connections from area #%i \n", m_markedArea->GetID());
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
		return;
	}

	if (!IsSelectedSetEmpty())
	{
		FOR_EACH_VEC(m_selectedSet, it)
		{
			CNavArea* area = m_selectedSet[it];
			area->DisconnectAllOffMeshConnections();
		}

		ClearSelectedSet();
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
		return;
	}

	if (FindActiveNavArea() && m_selectedArea != nullptr)
	{
		m_selectedArea->DisconnectAllOffMeshConnections();
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
		Msg("Removed all off-mesh connections from area #%i \n", m_selectedArea->GetID());
		return;
	}

	PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
	Msg("No nav area! \n");
}

CON_COMMAND_F(sm_nav_offmesh_set_origin, "Set the connection origin for creating new nav special links", FCVAR_CHEAT)
{
	TheNavMesh->CommandNavSetLinkOrigin();
}

void CNavMesh::CommandNavSetLinkOrigin()
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode(NORMAL))
		return;

	m_linkorigin = player->GetCollideable()->GetCollisionOrigin();
	NDebugOverlay::Box(m_linkorigin, Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f), 0, 220, 255, 125, 10.0f);
	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
}

CON_COMMAND_F(sm_nav_offmesh_warp_to_origin, "Teleports to the connection origin for creating new nav special links", FCVAR_CHEAT)
{
	TheNavMesh->CommandNavWarpToLinkOrigin();
}

void CNavMesh::CommandNavWarpToLinkOrigin() const
{
	edict_t* player = UTIL_GetListenServerEnt();
	if (player == nullptr || !IsEditMode(NORMAL))
		return;

	entities::HBaseEntity be(player);

	NDebugOverlay::Box(m_linkorigin, Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f), 0, 220, 255, 125, 10.0f);
	be.Teleport(m_linkorigin, nullptr, nullptr);
	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
}

CON_COMMAND_F(sm_nav_debug_test_blocked, "Tests nav areas for possible block status", FCVAR_CHEAT)
{
	TheNavMesh->CommandNavTestForBlocked();
}

void CNavMesh::CommandNavTestForBlocked() const
{
	if (m_markedArea != nullptr)
	{
		if (m_markedArea->HasSolidFloor())
		{
			Msg("Marked area has solid floor.\n");
		}

		if (m_markedArea->HasSolidObstruction())
		{
			Msg("Marked area has solid obstruction.\n");
		}
	}
	else
	{
		FOR_EACH_VEC(TheNavAreas, it)
		{
			auto area = TheNavAreas[it];

			area->HasSolidFloor();
			area->HasSolidObstruction();
		}
	}
}

//--------------------------------------------------------------------------------------------------------------
class RadiusSelect
{
	Vector m_origin;
	float m_radiusSquared;
	int m_selected;

public:
	RadiusSelect( const Vector &origin, float radius )
	{
		m_origin = origin;
		m_radiusSquared = radius * radius;
		m_selected = 0;
	}

	bool operator()( CNavArea *area )
	{
		if ( TheNavMesh->IsInSelectedSet( area ) )
			return true;

		Vector close;
		area->GetClosestPointOnArea( m_origin, &close );
		if ( close.DistToSqr( m_origin ) < m_radiusSquared )
		{
			TheNavMesh->AddToSelectedSet( area );
			++m_selected;
		}

		return true;
	}

	int GetNumSelected( void ) const
	{
		return m_selected;
	}
};


//--------------------------------------------------------------------------------------------------------------
CON_COMMAND_F(sm_nav_select_radius, "Adds all areas in a radius to the selection set", FCVAR_CHEAT )
{
	DECLARE_COMMAND_ARGS;

	if ( !extension->IsCommandIssuedByServerAdmin() || engine->IsDedicatedServer() )
		return;

	if ( args.ArgC() < 2 )
	{
		Msg( "Needs a radius\n" );
		return;
	}

	float radius = atof( args[ 1 ] );
	CBaseExtPlayer player(gamehelpers->EdictOfIndex(1));
	RadiusSelect select( player.GetAbsOrigin(), radius);
	TheNavMesh->ForAllAreas( select );

	Msg( "%d areas added to selection\n", select.GetNumSelected() );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Add area to the currently selected set
 */
void CNavMesh::AddToSelectedSet( CNavArea *area )
{
	if ( !area
	// make sure area is not already in list
			|| m_selectedSet.Find( area ) != m_selectedSet.InvalidIndex())
		return;
		
	m_selectedSet.AddToTail( area );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Remove area from the currently selected set
 */
void CNavMesh::RemoveFromSelectedSet( CNavArea *area )
{
	m_selectedSet.FindAndRemove( area );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Add area to the drag selection set
 */
void CNavMesh::AddToDragSelectionSet( CNavArea *area )
{
	if ( !area 	// make sure area is not already in list
			|| m_dragSelectionSet.Find( area ) != m_dragSelectionSet.InvalidIndex())
		return;
		
	m_dragSelectionSet.AddToTail( area );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Remove area from the drag selection set
 */
void CNavMesh::RemoveFromDragSelectionSet( CNavArea *area )
{
	m_dragSelectionSet.FindAndRemove( area );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Clear the currently selected set to empty
 */
void CNavMesh::ClearDragSelectionSet( void )
{
	m_dragSelectionSet.RemoveAll();
}

void CNavMesh::RemoveAndDestroyArea(CNavArea* area)
{
	TheNavAreas.FindAndRemove(area);
	TheNavMesh->OnEditDestroyNotify(area);
	TheNavMesh->DestroyArea(area);
}

void CNavMesh::RemoveAndDestroyLadder(CNavLadder* ladder)
{
	TheNavMesh->m_ladders.FindAndRemove(ladder);
	TheNavMesh->OnEditDestroyNotify(ladder);
	delete ladder;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Clear the currently selected set to empty
 */
void CNavMesh::ClearSelectedSet( void )
{
	m_selectedSet.RemoveAll();
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Return true if the selected set is empty
 */
bool CNavMesh::IsSelectedSetEmpty( void ) const
{
	return (m_selectedSet.Count() == 0);
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Return size of the selected set
 */
int CNavMesh::GetSelecteSetSize( void ) const
{
	return m_selectedSet.Count();
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Return the selected set
 */
const NavAreaVector &CNavMesh::GetSelectedSet( void ) const
{
	return m_selectedSet;
}

//--------------------------------------------------------------------------------------------------------------
/**
 * Return true if the given area is in the selected set
 */
bool CNavMesh::IsInSelectedSet( const CNavArea *area ) const
{
	FOR_EACH_VEC( m_selectedSet, it )
	{
		if (m_selectedSet[ it ] == area)
			return true;
	}
	
	return false;
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked when given area has just been added to the mesh in edit mode
 */
void CNavMesh::OnEditCreateNotify( CNavArea *newArea )
{
	FOR_EACH_VEC( TheNavAreas, it )
	{
		TheNavAreas[ it ]->OnEditCreateNotify( newArea );
	}
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked when given area has just been deleted from the mesh in edit mode
 */
void CNavMesh::OnEditDestroyNotify( CNavArea *deadArea )
{
	// clean up any edit hooks
	m_markedArea = nullptr;
	m_selectedArea = nullptr;
	m_lastSelectedArea = nullptr;
	m_selectedLadder = nullptr;
	m_lastSelectedLadder = nullptr;
	m_markedLadder = nullptr;

	OnAvoidanceObstacleLeftArea(deadArea);
	m_blockedAreas.FindAndRemove( deadArea );

	{
		auto it = std::remove(std::begin(m_transientAreas), std::end(m_transientAreas), deadArea);
		m_transientAreas.erase(it, std::end(m_transientAreas));
	}

	FOR_EACH_VEC( TheNavAreas, it )
	{
		TheNavAreas[ it ]->OnEditDestroyNotify( deadArea );
	}

	for (auto& elevator : m_elevators)
	{
		elevator.second->NotifyNavAreaDestruction(deadArea);
	}

	// EditDestroyNotification notification( deadArea );
	// ForEachActor( notification );
}


//--------------------------------------------------------------------------------------------------------------
/**
 * Invoked when given ladder has just been deleted from the mesh in edit mode
 * @TODO: Implement me
 */
void CNavMesh::OnEditDestroyNotify( CNavLadder *deadLadder )
{
}

CON_COMMAND(sm_nav_list_editors, "Shows a list of editors of the current loaded nav mesh file")
{
	auto& authorinfo = TheNavMesh->GetAuthorInfo();

	if (!authorinfo.HasCreatorBeenSet())
	{
		Msg("Author info not set! Author info is set when the nav mesh is saved to file. \n");
		return;
	}

	auto& op = authorinfo.GetCreator();

	Msg("Nav Mesh created by %s (%" PRIu64 ") \n", op.first.c_str(), op.second);

	if (authorinfo.GetEditorCount() > 0)
	{
		Msg("Edited by: \n");
	}

	for (auto& naveditor : authorinfo.GetEditors())
	{
		Msg("%s (%" PRIu64 ") \n", naveditor.first.c_str(), naveditor.second);
	}
}

void CNavMesh::LoadEditSounds(SourceMod::IGameConfig* gamedata)
{
	using namespace std::literals::string_view_literals;

	constexpr std::array keyNames = {
		"NavEdit_GenericBlip"sv,
		"NavEdit_GenericSuccess"sv,
		"NavEdit_GenericError"sv,
		"NavEdit_SwitchOn"sv,
		"NavEdit_SwitchOff"sv,
		"NavEdit_GenericOff"sv,
		"NavEdit_ConnectFail"sv,
		"NavEdit_GenericEnable"sv,
		"NavEdit_GenericDisable"sv,
		"NavEdit_WaypointAdd"sv,
		"NavEdit_BeginArea"sv,
		"NavEdit_EndArea"sv,
		"NavEdit_SplitArea"sv,
		"NavEdit_GenericToggle"sv,
		"NavEdit_MoveCorner"sv,
		"NavEdit_GenericDenied"sv,
	};

	static_assert(keyNames.size() == static_cast<size_t>(CNavMesh::EditSoundType::MAX_EDIT_SOUNDS), "EditSoundType enum and keyNames array size mismatch!");

	for (size_t i = 0; i < keyNames.size(); i++)
	{
		auto& key = keyNames[i];
		const char* soundfile = gamedata->GetKeyValue(key.data());

		if (soundfile == nullptr)
		{
			smutils->LogError(myself, "Failed to retrieve nav mesh edit sound for key \"%s\"!", key.data());
		}
		else
		{
			m_editsounds[i] = std::string(soundfile);
		}
	}
}

void CNavMesh::PlayEditSoundInternal(const std::string& sound) const
{
	char command[256];
	edict_t* host = gamehelpers->EdictOfIndex(1);
	ke::SafeSprintf(command, sizeof(command), "play %s", sound.c_str());
	engine->ClientCommand(host, "%s", command);
}

CON_COMMAND(sm_nav_print_map_name, "Prints the current map name used by the Navigaiton Mesh.")
{
	std::string cleanname = extmanager->GetMod()->GetCurrentMapName(Mods::MapNameType::MAPNAME_CLEAN);
	std::string uniquename = extmanager->GetMod()->GetCurrentMapName(Mods::MapNameType::MAPNAME_UNIQUE);
	rootconsole->ConsolePrint("Map (Clean): %s", cleanname.c_str());
	rootconsole->ConsolePrint("Map (Unique): %s", uniquename.c_str());
}

CON_COMMAND_F(sm_nav_build_useable_ladder, "Builds a new useable ladder.", FCVAR_CHEAT)
{
	CBaseExtPlayer host{ UtilHelpers::GetListenServerHost() };
	Vector start = host.WorldSpaceCenter();

	CBaseEntity* pLadder = UtilHelpers::GetNearestEntityOfClassname(start, "func_useableladder", 512.0f);

	if (pLadder == nullptr)
	{
		Warning("No \"func_useableladder\" entity found within 512 units!\n");
		TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	TheNavMesh->CreateUseableLadder(pLadder);
	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_SUCCESS);
}

void CNavMesh::CommandNavSelectNearestUseableLadder()
{
	CBaseExtPlayer host{ UtilHelpers::GetListenServerHost() };
	Vector start = host.WorldSpaceCenter();

	CNavLadder* nearest = nullptr;
	float dist = 512.0f; // max 512 units

	for (int i = 0; i < m_ladders.Count(); ++i)
	{
		CNavLadder* ladder = m_ladders[i];

		if (ladder->GetLadderType() != CNavLadder::USEABLE_LADDER)
			continue;

		float cd = (ladder->GetUseableLadderEntityOrigin() - start).Length();

		if (cd < dist)
		{
			cd = dist;
			nearest = ladder;
		}
	}

	if (nearest != nullptr)
	{
		m_markedLadder = nearest;
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
		Msg("Marked nearest ladder.\n");
	}
	else
	{
		Msg("No nearby ladder!\n");
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
	}
}



CON_COMMAND_F(sm_nav_select_nearest_useable_ladder, "Selects the nearest useable ladder.", FCVAR_CHEAT)
{
	TheNavMesh->CommandNavSelectNearestUseableLadder();
}

void CNavMesh::CommandNavSetUseableLadderDir()
{
	CBaseExtPlayer host{ UtilHelpers::GetListenServerHost() };
	Vector start = host.WorldSpaceCenter();

	CNavLadder* nearest = nullptr;
	float dist = 512.0f; // max 512 units

	for (int i = 0; i < m_ladders.Count(); ++i)
	{
		CNavLadder* ladder = m_ladders[i];

		if (ladder->GetLadderType() != CNavLadder::USEABLE_LADDER)
			continue;

		float cd = (ladder->GetUseableLadderEntityOrigin() - start).Length();

		if (cd < dist)
		{
			cd = dist;
			nearest = ladder;
		}
	}

	if (nearest != nullptr)
	{
		QAngle eyes = host.GetEyeAngles();
		NavDirType dir = AngleToDirection(eyes[YAW]);
		nearest->UpdateUseableLadderDir(dir);
		PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
	}
	else
	{
		Msg("No nearby ladder!\n");
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
	}
}

CON_COMMAND_F(sm_nav_useable_ladder_set_dir, "Sets the direction a useable ladder is facing.", FCVAR_CHEAT)
{
	TheNavMesh->CommandNavSetUseableLadderDir();
}

void CNavMesh::CommandNavMarkVolume(const CCommand& args)
{
	if (args.ArgC() > 1)
	{
		if (strncasecmp(args[1], "clear", 5) == 0)
		{
			m_selectedVolume = nullptr;
			TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
			return;
		}

		unsigned int id = static_cast<unsigned int>(std::atoi(args[1]));
		auto volume = GetVolumeOfID<CNavVolume>(id);

		if (volume.has_value())
		{
			m_selectedVolume = volume.value();
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
			return;
		}

		Warning("Volume of ID %i (%s) does not exists!\n", id, args[1]);
		PlayEditSound(EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	CBaseExtPlayer host(gamehelpers->EdictOfIndex(1));

	Vector eyePos = host.GetEyeOrigin();
	Vector forward;
	host.EyeVectors(&forward);

	Vector end = eyePos + (forward * 2048.0f);

	std::vector<std::shared_ptr<CNavVolume>> volumesFound;

	// first we search for volumes the client is looking at
	for (auto& i : m_volumes)
	{
		auto& volume = i.second;

		if (UtilHelpers::LineIntersectsAABB(eyePos, end, volume->m_calculatedMins, volume->m_calculatedMaxs))
		{
			volumesFound.push_back(volume);
		}
	}

	// one or more volumes were being aimed at, select the nearest.
	if (!volumesFound.empty())
	{
		std::shared_ptr<CNavVolume> found = nullptr;
		float nearest = 9999999.0f;

		for (auto& volume : volumesFound)
		{
			float distance = (volume->GetOrigin() - host.GetAbsOrigin()).Length();

			if (distance < nearest)
			{
				found = volume;
				nearest = distance;
			}
		}

		if (m_selectedVolume.get() == found.get())
		{
			m_selectedVolume = nullptr;
			PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
			return;
		}

		m_selectedVolume = found;
		Msg("Selected volume #%i\n", m_selectedVolume->GetID());
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
		return;
	}

	// if nothing is found, search by distance

	float best = 9999999.0f;
	m_selectedVolume = nullptr;

	for (auto& i : m_volumes)
	{
		auto& volume = i.second;
		float distance = (volume->GetOrigin() - host.GetAbsOrigin()).Length();
		
		if (distance < best)
		{
			best = distance;
			m_selectedVolume = volume;
		}
	}

	if (m_selectedVolume)
	{
		Msg("Selected volume #%i\n", m_selectedVolume->GetID());
		PlayEditSound(EditSoundType::SOUND_GENERIC_BLIP);
	}
}

CON_COMMAND_F(sm_nav_scripting_list_conditions, "Lists all available conditions type for scripting.", FCVAR_CHEAT)
{
	META_CONPRINT("Nav Scripting Condition Types: \n");

	for (int i = static_cast<int>(navscripting::ToggleCondition::TCTypes::TYPE_NOT_SET); i < static_cast<int>(navscripting::ToggleCondition::TCTypes::MAX_TOGGLE_TYPES); i++)
	{
		META_CONPRINTF("Type \"%s\" ID: %i \n", navscripting::ToggleCondition::TCTypeToString(static_cast<navscripting::ToggleCondition::TCTypes>(i)), i);
	}
}

CON_COMMAND_F(sm_nav_select_potentially_obstructed_areas, "Selects nav areas that are obstructed.", FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 3)
	{
		Msg("[SM] Usage: sm_nav_select_potentially_obstructed_areas <trace lower limit> <trace upper limit> <radius> \n");
		return;
	}

	float height1 = atof(args[1]);
	float height2 = atof(args[2]);
	float radius = atof(args[3]);

	if (height1 < 1.0f || height2 < 5.0f || radius < 32.0f)
	{
		TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	TheNavMesh->ClearSelectedSet();
	TheNavMesh->SetMarkedArea(nullptr);

	const Vector& origin = gamehelpers->EdictOfIndex(1)->GetCollideable()->GetCollisionOrigin();

	auto addObstructedAreasToSelectedSet = [&height1, &height2, &radius, &origin](CNavArea* area) -> bool {
		const Vector& center = area->GetCenter();

		if ((origin - center).Length() <= radius)
		{
			Vector start = center;
			Vector end = center;
			start.z += height2;
			end.z += height1;
			
			trace_t tr;
			trace::line(start, end, MASK_PLAYERSOLID, tr);

			if (tr.DidHit())
			{
				TheNavMesh->AddToSelectedSet(area);
			}
		}

		return true;
	};

	CNavMesh::ForAllAreas<decltype(addObstructedAreasToSelectedSet)>(addObstructedAreasToSelectedSet);
	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_SUCCESS);
}

void CNavMesh::CommandNavDisconnectDropDownAreas(const float minDrop)
{
	std::size_t count = 0U;

	FOR_EACH_VEC(m_selectedSet, it)
	{
		CNavArea* area = m_selectedSet[it];
		std::vector<CNavArea*> toDisconnect;
		auto functor = [&area, &minDrop, &toDisconnect](CNavArea* connectedArea) {
			const float height = area->ComputeAdjacentConnectionHeightChange(connectedArea);

			if (height < 0.0f && std::abs(height) >= minDrop)
			{
				toDisconnect.push_back(connectedArea);
			}
		};

		area->ForEachAdjacentArea(functor);

		for (CNavArea* other : toDisconnect)
		{
			area->Disconnect(other);

			if (other->IsConnected(area, NUM_DIRECTIONS))
			{
				other->Disconnect(area);

				if (area->IsConnected(other, NUM_DIRECTIONS))
				{
					area->Disconnect(other);
				}
			}

			count++;
		}
	}

	META_CONPRINTF("Disconnected %zu drop down areas. \n", count);
	PlayEditSound(EditSoundType::SOUND_GENERIC_SUCCESS);
}

CON_COMMAND_F(sm_nav_disconnect_dropdown_areas, "Disconnect drop down areas within the height limit from the selected set.", FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		META_CONPRINT("[SM] Usage: sm_nav_disconnect_dropdown_areas <drop down height limit> \n");
		return;
	}

	if (TheNavMesh->IsSelectedSetEmpty())
	{
		META_CONPRINT("You must add nav areas to the selected set first! \n");
		return;
	}

	float limit = atof(args[1]);

	if (limit < navgenparams->step_height)
	{
		META_CONPRINT("Invalid height limit value!\n");
		return;
	}

	TheNavMesh->CommandNavDisconnectDropDownAreas(limit);
}

CON_COMMAND_F(sm_nav_auto_create_teleports, "Automatically creates off-mesh connections for every trigger_teleport entity.", FCVAR_CHEAT)
{
	int created = 0;

	auto func = [&created](int index, edict_t* edict, CBaseEntity* entity) -> bool {
		if (entity)
		{
			Vector center = UtilHelpers::getWorldSpaceCenter(entity);
			Vector ground = trace::getground(center);
			CNavArea* startArea = TheNavMesh->GetNearestNavArea(ground, 200.0f, true, true);

			if (!startArea)
			{
				META_CONPRINTF("Skipping entity #s at %g %g %g : NULL nearest nav area (start)! \n", UtilHelpers::textformat::FormatEntity(entity), ground.x, ground.y, ground.z);
				return true;
			}

			char targetname[256];
			std::size_t length = 0U;

			if (!entprops->GetEntPropString(index, Prop_Data, "m_target", targetname, sizeof(targetname), length) || length < 1)
			{
				META_CONPRINTF("Skipping entity #%s : No targetname set! \n", UtilHelpers::textformat::FormatEntity(entity));
				return true;
			}

			int iTarget = UtilHelpers::FindEntityByTargetname(INVALID_EHANDLE_INDEX, targetname);

			if (iTarget == INVALID_EHANDLE_INDEX)
			{
				META_CONPRINTF("Skipping entity #%s : NULL m_target ent! (%s)\n", UtilHelpers::textformat::FormatEntity(entity), targetname);
				return true;
			}

			CBaseEntity* pentTarget = gamehelpers->ReferenceToEntity(iTarget);

			if (!pentTarget)
			{
				return true; // SM failed to get a CBaseEntity pointer
			}

			Vector destination = UtilHelpers::getWorldSpaceCenter(pentTarget);
			destination = trace::getground(destination);
			CNavArea* endArea = TheNavMesh->GetNearestNavArea(destination, 200.0f, true, true);

			if (!endArea)
			{
				META_CONPRINTF("Skipping entity #s at %g %g %g : NULL nearest nav area (end)! \n", 
					UtilHelpers::textformat::FormatEntity(entity), destination.x, destination.y, destination.z);
				return true;
			}

			if (startArea->IsConnectedToBySpecialLink(endArea))
			{
				return true; // already has link
			}

			startArea->ConnectTo(endArea, OffMeshConnectionType::OFFMESH_TELEPORTER, ground, destination);
			created++;
		}

		return true;
		};

	UtilHelpers::ForEachEntityOfClassname("trigger_teleport", func);
	META_CONPRINTF("Created %i teleporter connections. \n", created);
	TheNavMesh->ClearSelectedSet();
	TheNavMesh->SetMarkedArea(nullptr);
	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_SUCCESS);
}

void CNavMesh::CommandNavSelectAreasWithinEntity(CBaseEntity* pEntity, const std::string& classname, const bool centerOnly, const float heightOffset)
{
	ClearSelectedSet();
	SetMarkedArea(nullptr);
	Vector search;

	if (pEntity)
	{
		FOR_EACH_VEC(TheNavAreas, it)
		{
			CNavArea* area = TheNavAreas[it];

			search = area->GetCenter();
			search.z += heightOffset;

			if (UtilHelpers::pointIsWithinTrigger(pEntity, search))
			{
				AddToSelectedSet(area);
				continue;
			}

			if (centerOnly)
			{
				continue;
			}

			for (int c = 0; c < static_cast<int>(NUM_CORNERS); c++)
			{
				search = area->GetCorner(static_cast<NavCornerType>(c));
				search.z += heightOffset;

				if (UtilHelpers::pointIsWithinTrigger(pEntity, search))
				{
					AddToSelectedSet(area);
					break; // exit the corner loop
				}
			}
		}
	}
	else
	{
		auto functor = [this, &centerOnly, &heightOffset](int index, edict_t* edict, CBaseEntity* entity) {

			if (entity)
			{
				Vector search;

				FOR_EACH_VEC(TheNavAreas, it)
				{
					CNavArea* area = TheNavAreas[it];

					search = area->GetCenter();
					search.z += heightOffset;

					if (UtilHelpers::pointIsWithinTrigger(entity, search))
					{
						AddToSelectedSet(area);
						continue;
					}

					if (centerOnly)
					{
						continue;
					}

					for (int c = 0; c < static_cast<int>(NUM_CORNERS); c++)
					{
						search = area->GetCorner(static_cast<NavCornerType>(c));
						search.z += heightOffset;

						if (UtilHelpers::pointIsWithinTrigger(entity, search))
						{
							AddToSelectedSet(area);
							break; // exit the corner loop
						}
					}
				}
			}

			return true;
		};

		UtilHelpers::ForEachEntityOfClassname(classname.c_str(), functor);
	}

	int count = GetSelectedSet().Count();
	META_CONPRINTF("Selected %i areas!\n", count);
	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_SUCCESS);
}

CON_COMMAND_F(sm_nav_select_areas_within_entity, "Selects all nav areas that are within an entity bounds.", FCVAR_CHEAT | FCVAR_GAMEDLL)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 4)
	{
		META_CONPRINT("[SM] Usage: sm_nav_select_areas_within_entity <entity index or entity classname> <bool: search center only> <height offset> \n");
		return;
	}

	std::string classname;
	CBaseEntity* pEntity = nullptr;

	int index = atoi(args[1]);

	if (index == 0)
	{
		classname.assign(args[1]);
	}
	else
	{
		pEntity = gamehelpers->ReferenceToEntity(index);

		if (!pEntity)
		{
			META_CONPRINTF("NULL entity of index %i!\n", index);
			return;
		}

	}

	const bool centerOnly = UtilHelpers::StringToBoolean(args[2]);
	const float heightOffset = atof(args[3]);

	TheNavMesh->CommandNavSelectAreasWithinEntity(pEntity, classname, centerOnly, heightOffset);
}

void CNavMesh::CommandNavReloadMesh()
{
	TheNavMesh->ReloadNavigationMesh();
}

CON_COMMAND_F(sm_nav_reload, "Reloads the navigation mesh.", FCVAR_CHEAT | FCVAR_GAMEDLL)
{
	if (!extension->IsCommandIssuedByServerAdmin())
		return;

	TheNavMesh->CommandNavReloadMesh();
}

void CNavMesh::CommandNavMeasureDistance()
{
	if (!extension->IsCommandIssuedByServerAdmin())
		return;

	CNavArea* first = GetMarkedArea();

	if (!first)
	{
		META_CONPRINT("Mark an area first! \n");
		return;
	}

	CNavArea* second = nullptr;

	if (FindActiveNavArea())
	{
		second = m_selectedArea;
	}

	if (!second)
	{
		return;
	}

	if (first == second)
	{
		META_CONPRINT("Start and End areas can't be the same! \n");
		return;
	}

	float range_center = (first->GetCenter() - second->GetCenter()).Length();
	float range_center_2d = (first->GetCenter() - second->GetCenter()).Length2D();
	Vector point1, point2;

	first->GetClosestPointOnArea(second->GetCenter(), &point1);
	second->GetClosestPointOnArea(first->GetCenter(), &point2);

	float range_closest = (point1 - point2).Length();
	float range_closest_2d = (point1 - point2).Length2D();

	META_CONPRINTF("Distances between area #%u and area #%u \n", first->GetID(), second->GetID());
	META_CONPRINTF("Range (Center to Center): \n  3D: %g\n  2D: %g\n", range_center, range_center_2d);
	META_CONPRINTF("Range (Closest Point From Center): \n  3D: %g\n  2D: %g\n", range_closest, range_closest_2d);

	Vector c1, c2;
	float dummy;

	if (first->ComputeLargestPortal(second, &c1, &dummy) != NavDirType::NUM_DIRECTIONS)
	{
		second->GetClosestPointOnArea(c1, &c2);

		float range = (c1 - c2).Length();
		float range2D = (c1 - c2).Length2D();
		float height = (c2.z - c1.z);
		META_CONPRINTF("Range (Portal): \n  3D: %g\n  2D: %g\n  Height Change: %g\n", range, range2D, height);
		debugoverlay->AddLineOverlay(c1, c2, 0, 200, 0, true, 30.0f);
		NDebugOverlay::Cross3D(c1, 5.0f, 255, 0, 0, true, 30.0f);
		NDebugOverlay::Cross3D(c2, 5.0f, 255, 0, 0, true, 30.0f);
	}

	if (first->HasAnyConnectionsTo(second))
	{
		float adjheight = first->ComputeAdjacentConnectionHeightChange(second);
		float adjgap = first->ComputeAdjacentConnectionGapDistance(second);
		META_CONPRINTF("Adjacent Connection Height Change: %g\n", adjheight);
		META_CONPRINTF("Adjacent Connection Gap Distance: %g\n", adjgap);
	}


	PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
}

CON_COMMAND_F(sm_nav_measure_distance, "Measures the distances between two nav areas.", FCVAR_CHEAT | FCVAR_GAMEDLL)
{
	TheNavMesh->CommandNavMeasureDistance();
}

class NavEditCommandDrawBlockedStatusFunctor
{
public:

	void operator()(CNavArea* area)
	{
		if (area->IsBlocked(team))
		{
			area->DrawFilled(255, 102, 0, 127, 10.0f);
		}
		else
		{
			area->DrawFilled(100, 143, 255, 127, 10.0f);
		}
	}

	int team;
};

CON_COMMAND_F(sm_nav_draw_blocked_status, "Draws the blocked/unblocked status for each selected area.", FCVAR_CHEAT | FCVAR_GAMEDLL)
{
	DECLARE_COMMAND_ARGS;

	if (!extension->IsCommandIssuedByServerAdmin())
		return;

	if (args.ArgC() < 2)
	{
		META_CONPRINTF("[SM] Usage: sm_nav_draw_blocked_status <team>\n <team> : ANY MY or a number\n");
		return;
	}

	const char* arg1 = args[1];
	int team;

	if (strncasecmp(arg1, "ANY", 3) == 0)
	{
		team = NAV_TEAM_ANY;
	}
	else if (strncasecmp(arg1, "MY", 2) == 0)
	{
		team = extmanager->GetListenServerHost()->GetCurrentTeamIndex();
	}
	else
	{
		team = atoi(arg1);

		if (team < 0)
		{
			team = NAV_TEAM_ANY;
		}
		else if (team > static_cast<int>(NAV_TEAMS_ARRAY_SIZE))
		{
			META_CONPRINTF("Error: Given team number larger than max supported team indexes (%u) by the nav mesh!\n", NAV_TEAMS_ARRAY_SIZE);
			return;
		}
	}

	NavEditCommandDrawBlockedStatusFunctor functor;
	functor.team = team;
	TheNavMesh->ExecuteAreaEditCommand<CNavArea, NavEditCommandDrawBlockedStatusFunctor>(functor, true);
	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
	META_CONPRINT("ORANGE = blocked area\nBLUE = unblocked area\n");
}

CON_COMMAND_F(sm_nav_trace_make_entity_solid, "Adds the given entity to the list of forced solid list.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	if (!extension->IsCommandIssuedByServerAdmin())
		return;

	CBaseEntity* entity = nullptr;

	if (args.ArgC() > 1)
	{
		const char* arg1 = args[1];
		int iEntIndex = atoi(arg1);

		if (iEntIndex != 0)
		{
			entity = gamehelpers->ReferenceToEntity(iEntIndex);
		}
		else
		{
			META_CONPRINTF("Invalid entity index passed! %s \n", arg1);
			TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
			return;
		}
	}
	else
	{
		CBaseExtPlayer host{ UtilHelpers::GetListenServerHost() };

		Vector start = host.GetEyeOrigin();
		Vector forward;
		host.EyeVectors(&forward);
		Vector end = start + (forward * 16384.0f);

		trace::CTraceFilterNoNPCsOrPlayers filter{ host.GetEntity(), COLLISION_GROUP_PLAYER_MOVEMENT };
		trace_t tr;
		trace::line(start, end, MASK_PLAYERSOLID, &filter, tr);

		if (tr.DidHit() && tr.DidHitNonWorldEntity())
		{
			entity = tr.m_pEnt;
		}
		else
		{
			META_CONPRINT("Could not find any non-world entity!\n");
			TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
			return;
		}
	}

	if (!entity)
	{
		META_CONPRINT("NULL ent! \n");
		return;
	}

	TheNavMesh->AddEntityToForcedSolidList(entity);

	entities::HBaseEntity be{ entity };

	constexpr int tgstrlen = 256;
	char targetname[tgstrlen];

	std::size_t tglen = be.GetTargetName(targetname, tgstrlen);
	const char* classname = gamehelpers->GetEntityClassname(entity);

	META_CONPRINTF("Entity %s was added to the solid list!", classname);

	if (tglen > 2)
	{
		META_CONPRINTF(" Name: %s \n", targetname);
	}
	else
	{
		META_CONPRINTF(" \n");
	}

	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_SUCCESS);
}

CON_COMMAND_F(sm_nav_trace_clear_solid_entity_list, "Clears the entities added to the list of forced solid list.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	TheNavMesh->RemoveAllEntitiesFromForcedSolidList();
	META_CONPRINT("Forced solid entity list cleared!\n");
}

CON_COMMAND_F(sm_nav_merge_ladders, "Merges two ladders together", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 3)
	{
		META_CONPRINT("[SM] Usage: sm_nav_merge_ladders <bottom ladder ID> <top ladder ID> \n");
		return;
	}

	unsigned int l1 = static_cast<unsigned int>(atoi(args[1]));
	unsigned int l2 = static_cast<unsigned int>(atoi(args[2]));

	CNavLadder* bottom = TheNavMesh->GetLadderByID(l1);
	CNavLadder* top = TheNavMesh->GetLadderByID(l2);

	if (!bottom || !top)
	{
		META_CONPRINTF("Failed to get ladders of ID %u and %u!\n", l1, l2);
		return;
	}

	if (bottom == top)
	{
		META_CONPRINTF("Can't merge the ladder with itself!");
		return;
	}

	TheNavMesh->MergeLadders(bottom, top);
}

CON_COMMAND_F(sm_nav_dump_as_keyvalues, "Dumps nav mesh data to a keyvalues file.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	TheNavMesh->CommandNavDumpToKeyValues();
}

CON_COMMAND_F(sm_nav_highlight_unnamed_areas, "Highlights unnamed areas.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	if (extmanager->GetListenServerHost() == nullptr)
	{
		return;
	}

	std::vector<CNavArea*> unnamed;
	unnamed.reserve(2048);

	FOR_EACH_VEC(TheNavAreas, it)
	{
		CNavArea* area = TheNavAreas.Element(it);

		if (!area->HasPlaceName())
		{
			unnamed.push_back(area);
		}
	}

	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);

	if (unnamed.empty())
	{
		META_CONPRINT("No unnamed areas found! \n");
		return;
	}

	META_CONPRINTF("There are %zu unnamed areas! \n", unnamed.size());

	for (CNavArea* area : unnamed)
	{
		area->DrawFilled(255, 255, 255, 255, 10.0f);
	}
}

CON_COMMAND_F(sm_nav_corner_place_on_water_surface, "Places nav areas on the water surface.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	if (extmanager->GetListenServerHost() == nullptr)
	{
		return;
	}

	if (TheNavMesh->GetMarkedArea() != nullptr)
	{
		TheNavMesh->GetMarkedArea()->PlaceOnWaterSurface(TheNavMesh->GetMarkedCorner());
		return;
	}

	auto func = [](CNavArea* area) {
		area->PlaceOnWaterSurface(NavCornerType::NUM_CORNERS);
	};

	TheNavMesh->ExecuteAreaEditCommand<CNavArea>(func);
}

CON_COMMAND_F(sm_nav_draw_cleared_time, "Draws the nav area's cleared time.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	if (extmanager->GetListenServerHost() == nullptr)
	{
		return;
	}

	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		META_CONPRINT("[SM] Usage: sm_nav_draw_cleared_time <team index> \n");
		return;
	}

	int index = NAV_TEAM_ANY;

	try
	{
		index = std::stoi(args[1]);
	}
	catch (const std::exception& ex)
	{
		META_CONPRINTF("FATAL ERROR: %s \n", ex.what());
		return;
	}

	if (index < 0 || index >= MAX_TEAMS)
	{
		index = NAV_TEAM_ANY;
	}

	auto func = [&index](CNavArea* area) {
		const float time = area->GetTimeSinceLastCleared(index);
		NDebugOverlay::Text(area->GetCenter(), false, 10.0f, "%3.2f", time);
	};

	TheNavMesh->ExecuteAreaEditCommand<CNavArea>(func);
}

CON_COMMAND_F(sm_nav_change_generation_trace_mask, "Changes the generation trace mask used by the nav mesh.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	unsigned int mask = 0;

	if (args.ArgC() >= 2)
	{
		try
		{
			mask = static_cast<unsigned int>(std::stoul(args[1]));
		}
		catch (const std::exception& ex)
		{
			mask = 0;
			META_CONPRINTF("Error: %s \n", ex.what());
		}
	}

	TheNavMesh->CycleChangeGenerationTraceMask(mask);
}

CON_COMMAND_F(sm_nav_select_areas_touching_entity, "Selects nav areas that touches the given entity (Raycast)", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		META_CONPRINT("[SM] Usage: sm_nav_select_areas_touching_entity <ent index>\n");
		return;
	}

	CBaseEntity* pEntity = gamehelpers->ReferenceToEntity(atoi(args[1]));

	if (!pEntity)
	{
		META_CONPRINTF("NULL entity of index \"%s\"! \n", args[1]);
		return;
	}

	TheNavMesh->ClearSelectedSet();
	TheNavMesh->SetMarkedArea(nullptr);
	std::vector<CNavArea*> areas;
	TheNavMesh->CollectAreasTouchingEntity(pEntity, areas);

	if (areas.empty()) { return; }
	
	for (CNavArea* area : areas)
	{
		TheNavMesh->AddToSelectedSet(area);
	}

	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_SUCCESS);
	META_CONPRINTF("Selected %zu areas! \n", areas.size());
}

CON_COMMAND_F(sm_nav_area_print_positions, "Prints the coordinates of nav areas.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	auto func = [](CNavArea* area) {
		META_CONPRINTF("Area #%u\n Center: <%s> \n", area->GetID(), UtilHelpers::textformat::FormatVector(area->GetCenter()));

		for (int corner = 0; corner < static_cast<int>(NavCornerType::NUM_CORNERS); corner++)
		{
			Vector pos = area->GetCorner(static_cast<NavCornerType>(corner));
			META_CONPRINTF(" Corner #%i Pos: <%s> \n", corner, UtilHelpers::textformat::FormatVector(pos));
		}
	};

	TheNavMesh->ExecuteAreaEditCommand<CNavArea>(func);
}

CON_COMMAND_F(sm_nav_select_oob_areas, "Selects out of bounds nav areas.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	TheNavMesh->ClearSelectedSet();
	TheNavMesh->SetMarkedArea(nullptr);

	auto func = [](CNavArea* area) {

		if (trace::pointoutisdeworld(area->GetCenter()))
		{
			TheNavMesh->AddToSelectedSet(area);
		}

		return true;
	};

	CNavMesh::ForAllAreas(func);
	META_CONPRINTF("Selected %i out of bounds areas. \n", TheNavMesh->GetSelectedSet().Count());
}

CON_COMMAND_F(sm_nav_area_set_team_can_use, "Sets the team can use status for areas.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	if (!extension->IsCommandIssuedByServerAdmin())
	{
		return;
	}

	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 3)
	{
		META_CONPRINT("[SM] Usage: sm_nav_area_set_team_can_use <team index> <yes/no>\n");
		return;
	}

	int teamIndex = atoi(args[1]);
	bool canuse = UtilHelpers::StringToBoolean(args[2]);
	
	auto func = [teamIndex, canuse](CNavArea* area) {
		area->SetTeamCanUse(teamIndex, canuse);
	};

	TheNavMesh->ExecuteAreaEditCommand<CNavArea>(func);
	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
}

void CNavMesh::RegisterCommands()
{
	// Call the virtual one for derived classes
	RegisterModCommands();
}

static bool IsDropDownBlocked(const CNavArea* from, const CNavArea* to, NavDirType dir, const bool checkDrops)
{
	Vector center;
	Vector close;
	float dummy;
	from->ComputePortal(to, dir, &center, &dummy);
	Vector mins(-navgenparams->half_human_width, -navgenparams->half_human_width, 0.0f);
	Vector maxs(navgenparams->half_human_width, navgenparams->half_human_width, navgenparams->human_crouch_height);
	trace_t tr;
	CTraceFilterWalkableEntities filter(nullptr, COLLISION_GROUP_PLAYER, WALK_THRU_EVERYTHING);
	Vector start(center);
	Vector end;
	to->GetClosestPointOnArea(center, &close);
	end = close;
	start.z += navgenparams->step_height + 1.0f; // ignore anything the bot can step over
	end.z = start.z;
	AddDirectionVector(&end, dir, navgenparams->half_human_width * 2.0f);
	// trace a player sized hull in the
	trace::hull(start, end, mins, maxs, TheNavMesh->GetGenerationTraceMask(), &filter, tr);

	if (tr.startsolid || tr.allsolid || tr.fraction < 1.0f)
	{
		return true; // can't reach the neighbor area's edge
	}

	if (checkDrops)
	{
		start = end;
		end.z = to->GetZ(start);
		end.z += navgenparams->step_height;

		trace::hull(start, end, mins, maxs, TheNavMesh->GetGenerationTraceMask(), &filter, tr);

		if (tr.startsolid || tr.allsolid || tr.fraction < 1.0f)
		{
			return true; // can't reach the neighbor area's edge
		}
	}

	return false;
}

static void FixBadDropdowns(const bool highlightOnly, const bool checkDrops, CNavArea* area)
{
	std::vector<CNavArea*> badareas;

	auto func = [&badareas, area, checkDrops](CNavArea* neighborArea, NavTraverseType how) {
		if (!IsNavTraverseMethodViaGround(how))
		{
			// only care about adjacent connections
			return true;
		}

		if (neighborArea->HasAnyGroundConnectionsTo(area))
		{
			// dropdowns are always one ways
			return true;
		}

		float dz = area->ComputeAdjacentConnectionHeightChange(neighborArea);

		if (dz >= 0.0f)
		{
			// positive values are climb, we want drops
			return true;
		}

		if (dz > -navgenparams->step_height)
		{
			// ignore anything the bot can walk over to
			return true;
		}

		if (IsDropDownBlocked(area, neighborArea, static_cast<NavDirType>(how), checkDrops))
		{
			badareas.push_back(neighborArea);
		}

		return true;
	};

	area->SearchConnectedAreas(func);

	if (highlightOnly && !badareas.empty())
	{
		TheNavMesh->AddToSelectedSet(area);
	}
	else
	{
		for (CNavArea* bad : badareas)
		{
			area->Disconnect(bad);
			META_CONPRINTF("Disconnected bad drop down %u -> %u \n", area->GetID(), bad->GetID());
		}
	}
}

static void FixBadDropdowns(const bool highlightOnly, const bool checkDrops)
{
	auto func = [highlightOnly, checkDrops](CNavArea* area) {
		FixBadDropdowns(highlightOnly, checkDrops, area);
		return true;
	};

	CNavMesh::ForAllAreas(func);
}

CON_COMMAND_F(sm_nav_area_fix_bad_dropdowns, "Fixes bad drop down connections.", FCVAR_GAMEDLL | FCVAR_CHEAT)
{
	if (!extension->IsCommandIssuedByServerAdmin())
	{
		return;
	}

	DECLARE_COMMAND_ARGS;

	if (args.ArgC() < 2)
	{
		META_CONPRINT("[SM] Usage: sm_nav_area_fix_bad_dropdowns <action>\n");
		META_CONPRINT("Available actions:\n - fix: Finds bad drop downs and disconnect them.\n - highlight: Finds bad drop downs and add the areas to the selected set.\n");
		META_CONPRINT("Optionals: \n \"-checkdrop\" if enabled, also checks the player can drop into the area below. \n");
		return;
	}

	const char* action = args[1];
	TheNavMesh->ClearSelectedSet();
	TheNavMesh->SetMarkedArea(nullptr);
	bool checkdrop = false;

	if (args.FindArg("-checkdrop") != nullptr)
	{
		checkdrop = true;
	}

	if (ke::StrCaseCmp(action, "fix") == 0)
	{
		FixBadDropdowns(false, checkdrop);
	}
	else if (ke::StrCaseCmp(action, "highlight") == 0)
	{
		FixBadDropdowns(true, checkdrop);
	}
	else
	{
		META_CONPRINTF("Unknown action \"%s\"! \n", action);
		TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_ERROR);
		return;
	}

	TheNavMesh->PlayEditSound(CNavMesh::EditSoundType::SOUND_GENERIC_BLIP);
}
