#include NAVBOT_PCH_FILE
#include <limits>
#include <cmath>

#include <extension.h>
#include <manager.h>
#include <bot/interfaces/playercontrol.h>
#include <bot/interfaces/movement.h>
#include <mods/basemod.h>
#include <sdkports/debugoverlay_shared.h>
#include <navmesh/nav_elevator.h>

#include "basepath.h"

#ifdef EXT_VPROF_ENABLED
#include <tier0/vprof.h>
#endif // EXT_VPROF_ENABLED

#undef min
#undef max
#undef clamp

static ConVar sm_navbot_path_segment_draw_limit("sm_navbot_path_segment_draw_limit", "25", FCVAR_GAMEDLL | FCVAR_DONTRECORD, "Path segment draw limit.");
static ConVar sm_navbot_path_max_segments("sm_navbot_path_max_segments", "128", FCVAR_GAMEDLL | FCVAR_DONTRECORD, "Maximum number of path segments. Affects performance.");

CPath::CPath() :
	m_ageTimer(), m_destination(0.0f, 0.0f, 0.0f)
{
	m_segments.reserve(512);
	m_cursorPos = 0.0f;
	m_travelDistance = 0.0f;
	m_repathTimer.Invalidate();
}

CPath::~CPath()
{
	m_segments.clear();
}

bool CPath::BuildTrivialPath(const Vector& start, const Vector& goal)
{
	constexpr float NAV_MAX_DIST = 1024.0f;

	CNavArea* startArea = TheNavMesh->GetNearestNavArea(start, NAV_MAX_DIST, false, true);
	CNavArea* goalArea = TheNavMesh->GetNearestNavArea(goal, NAV_MAX_DIST, false, true);

	if (startArea == nullptr || goalArea == nullptr)
		return false;

	Invalidate(); // destroy any path that exists

	BotPathSegment* startSeg = &m_segments.emplace_back();
	BotPathSegment* endSeg = &m_segments.emplace_back();

	startSeg->area = startArea;
	startSeg->goal = start;
	startSeg->type = AIPath::SegmentType::SEGMENT_GROUND;
	startSeg->forward = goal - start;
	startSeg->length = startSeg->forward.NormalizeInPlace();
	endSeg->area = goalArea;
	endSeg->goal = goal;
	endSeg->type = AIPath::SegmentType::SEGMENT_GROUND;
	endSeg->forward = startSeg->forward;
	endSeg->distance = startSeg->length;

	m_ageTimer.Start();

	return true;
}

void CPath::Draw(const BotPathSegment* start, const float duration)
{
	int i = 0;
	const int limit = sm_navbot_path_segment_draw_limit.GetInt();

	constexpr float ARROW_WIDTH = 4.0f;

	const BotPathSegment* seg = start != nullptr ? start : GetFirstSegment();
	const BotPathSegment* next;

	while (seg != nullptr)
	{
		next = GetNextSegment(seg);

		if (!next)
		{
			return;
		}

		if (seg->ladder)
		{
			Drawladder(seg->ladder, seg->type, duration);
		}

		DrawSingleSegment(seg->goal, next->goal, seg->type, duration);

		seg = next;

		if (++i > limit)
		{
			return;
		}
	}
}

void CPath::DrawFullPath(const float duration)
{
	int i = 0;
	const int limit = sm_navbot_path_segment_draw_limit.GetInt();

	constexpr float ARROW_WIDTH = 4.0f;

	const BotPathSegment* seg = GetFirstSegment();
	const BotPathSegment* next;

	while (seg != nullptr)
	{
		next = GetNextSegment(seg);

		if (!next)
		{
			return;
		}

		if (seg->ladder)
		{
			Drawladder(seg->ladder, seg->type, duration);
		}

		DrawSingleSegment(seg->goal, next->goal, seg->type, duration);

		seg = next;

		if (++i > limit)
		{
			return;
		}
	}
}

// Gets the total length of the current path.
float CPath::GetPathLength() const
{
	if (m_segments.size() == 0)
	{
		return 0.0f;
	}

	return m_segments[m_segments.size() - 1].distance;
}

void CPath::MoveCursorToClosestPosition(const Vector& pos, SeekType type, float alongLimit)
{
	if (!IsValid())
	{
		return;
	}

	if (type == SEEK_ENTIRE_PATH || type == SEEK_AHEAD)
	{
		const BotPathSegment* segment;

		if (type == SEEK_AHEAD)
		{
			// continue search from existing data
			if (m_cursor.segment != nullptr)
			{
				segment = m_cursor.segment;
			}
			else
			{
				// get start instead
				segment = GetFirstSegment();
			}
		}
		else
		{
			// search entire path from the start
			segment = GetFirstSegment();
		}

		m_cursor.position = pos;
		m_cursor.segment = segment;
		float closeRangeSq = std::numeric_limits<float>::max();

		float distanceSoFar = 0.0f;
		while (alongLimit == 0.0f || distanceSoFar <= alongLimit)
		{
			auto next = GetNextSegment(segment);

			if (next != nullptr)
			{
				Vector close;
				CalcClosestPointOnLineSegment(pos, segment->goal, next->goal, close);

				float rangeSq = (close - pos).LengthSqr();
				if (rangeSq < closeRangeSq)
				{
					m_cursor.position = close;
					m_cursor.segment = segment;

					closeRangeSq = rangeSq;
				}
			}
			else
			{
				break;
			}

			distanceSoFar += segment->length;
			segment = next;
		}

		segment = m_cursor.segment;

		float t = (m_cursor.position - segment->goal).Length() / segment->length;

		m_cursorPos = segment->distance + t * segment->length;
		m_cursor.outdated = true;
	}
}

const CPath::PathCursor& CPath::GetCursorData()
{
	if (IsValid())
	{
		if (m_cursor.outdated == true)
		{
			constexpr auto error = 0.0001f;

			if (m_cursorPos < error || m_segments.size() < 2)
			{
				// path start
				auto& seg = m_segments[0];
				m_cursor.position = seg.goal;
				m_cursor.forward = seg.forward;
				m_cursor.curvature = seg.curvature;
				m_cursor.segment = &seg;
			}
			else if (m_cursorPos > GetPathLength() + error)
			{
				// path end
				auto& seg = m_segments[m_segments.size() - 1];
				m_cursor.position = seg.goal;
				m_cursor.forward = seg.forward;
				m_cursor.curvature = seg.curvature;
				m_cursor.segment = &seg;
			}
			else
			{
				// find segment along the path
				float lengthSoFar = 0.0f;
				auto current = GetFirstSegment();
				auto next = GetNextSegment(current);

				while (next != nullptr)
				{
					float length = current->length;

					if (lengthSoFar + length > m_cursorPos)
					{
						float overlap = m_cursorPos - lengthSoFar;
						float t = 0.0f;

						if (length > 0.0f)
						{
							t = overlap / length;
						}

						// apply interpolation
						m_cursor.position = current->goal + t * (next->goal - current->goal);
						m_cursor.forward = current->forward + t * (next->forward - current->forward);
						m_cursor.segment = current;

						constexpr float INFLUENCE_RADIUS = 100.0f;

						if (overlap < INFLUENCE_RADIUS)
						{
							if (length - overlap < INFLUENCE_RADIUS)
							{
								// near both start and end, needs interpolation
								float startCurvature = current->curvature * (1.0f - (overlap / INFLUENCE_RADIUS));
								float endCurvature = next->curvature * (1.0f - ((length - overlap) / INFLUENCE_RADIUS));

								m_cursor.curvature = (startCurvature + endCurvature) / 2.0f;
							}
							else
							{
								// near start
								m_cursor.curvature = current->curvature * (1.0f - (overlap / INFLUENCE_RADIUS));
							}
						}
						else if (length - overlap < INFLUENCE_RADIUS)
						{
							// near end
							m_cursor.curvature = next->curvature * (1.0f - ((length - overlap) / INFLUENCE_RADIUS));
						}

						break;
					}

					lengthSoFar += length;

					current = next;
					next = GetNextSegment(next);
				}
			}

			// cursor updated
			m_cursor.outdated = false;
		}
	}
	else // invalid path
	{
		m_cursor.Invalidate();
	}

	return m_cursor;
}

bool CPath::IsDiscontinuityAhead(CBaseBot* bot, AIPath::SegmentType type, float range) const
{
	const BotPathSegment* goal = GetGoalSegment();

	if (goal)
	{
		const BotPathSegment* current = GetPriorSegment(goal);
		if (current && current->type == type)
		{
			// we're on the discontinuity now
			return true;
		}

		float rangeSoFar = (goal->goal - bot->GetAbsOrigin()).Length();

		for (const BotPathSegment* s = goal; s; s = GetNextSegment(s))
		{
			if (rangeSoFar >= range)
			{
				break;
			}

			if (s->type == type)
			{
				return true;
			}

			rangeSoFar += s->length;
		}
	}

	return false;
}

/**
 * @brief Analyze the current path
 * @param bot Bot that will use this path
 * @param start Path start position
 * @return true if the path is valid for use
*/
bool CPath::ProcessCurrentPath(CBaseBot* bot, const Vector& start)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ProcessCurrentPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	IPlayerController* input = bot->GetControlInterface();
	IMovement* mover = bot->GetMovementInterface();

	// We don't need to process the entire path since path are supposed to be recalculated from time to time
	// this only affects long paths

	size_t maxSegments = static_cast<size_t>(sm_navbot_path_max_segments.GetInt());

	if (maxSegments >= 32U && m_segments.size() > maxSegments)
	{
		m_segments.erase(std::next(m_segments.begin(), maxSegments - 1), m_segments.end());
	}

	auto& startSeg = m_segments[0];

	// If the starting area is inside the start area, then use it
	if (startSeg.area->Contains(start))
	{
		startSeg.goal = start;
	}
	else
	{
		// otherwise move the path start to the nav area center
		startSeg.goal = startSeg.area->GetCenter();
	}

	// Enforce these
	startSeg.ladder = nullptr;
	startSeg.how = NUM_TRAVERSE_TYPES;
	startSeg.type = AIPath::SegmentType::SEGMENT_GROUND;

	std::stack<PathInsertSegmentInfo> insertstack;

	bool failed = false;

	// first iteration
	for (size_t i = 1; i < m_segments.size(); i++)
	{
		BotPathSegment* to = &m_segments[i];
		BotPathSegment* from = &m_segments[i - 1];

		switch (to->how)
		{
		case GO_NORTH:
			[[fallthrough]];
		case GO_EAST:
			[[fallthrough]];
		case GO_SOUTH:
			[[fallthrough]];
		case GO_WEST:
			if (!ProcessGroundPath(bot, i, start, from, to, insertstack))
			{
				failed = true;
			}
			break;
		case GO_LADDER_UP:
			[[fallthrough]];
		case GO_LADDER_DOWN:
			if (!ProcessLaddersInPath(bot, from, to, insertstack))
			{
				failed = true;
			}
			break;

		case GO_OFF_MESH_CONNECTION:
		{
			if (!ProcessOffMeshConnectionsInPath(bot, i, from, to, insertstack))
			{
				failed = true;
			}
			break;
		}
		case GO_ELEVATOR_UP:
			[[fallthrough]];
		case GO_ELEVATOR_DOWN:
		{
			if (!ProcessElevatorsInPath(bot, from, to, insertstack))
			{
				failed = true;
			}
			break;
		}
		default: // other types are not supported right now
			break;
		}

		if (failed)
			break; // exit loop
	}

	if (!failed)
	{
		// Second iteration, handle jump and climbing
		for (size_t i = 1; i < m_segments.size(); i++)
		{
			BotPathSegment* to = &m_segments[i];
			BotPathSegment* from = &m_segments[i - 1];

			if (from->how != NUM_TRAVERSE_TYPES && from->how > GO_WEST)
				continue;

			if (to->how > GO_WEST || to->type != AIPath::SegmentType::SEGMENT_GROUND)
				continue;

			if (to->how == GO_OFF_MESH_CONNECTION)
				continue;

			if (!ProcessPathJumps(bot, from, to, insertstack))
			{
				failed = true;
				break;
			}
		}
	}

	// Path process failed, clean up insert stack and exit
	if (failed)
	{
		return false;
	}

	// process insert stack and add any new needed segments into the path
	while (!insertstack.empty())
	{
		PathInsertSegmentInfo& insert = insertstack.top(); // get top element
		auto it = GetSegmentIterator(insert.Seg);

		if (it != m_segments.end() || (it == m_segments.end() && !insert.after)) // got iterator of where we need to insert
		{
			if (insert.after)
			{
				it++; // by default, it will be added before the element of the iterator
			}

			m_segments.insert(it, std::move(insert.newSeg));
		}

		insertstack.pop(); // remove top element
	}


	return true;
}

bool CPath::ProcessGroundPath(CBaseBot* bot, const size_t index, const Vector& start, BotPathSegment* from, BotPathSegment* to, std::stack<PathInsertSegmentInfo>& pathinsert)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ProcessGroundPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	IMovement* mover = bot->GetMovementInterface();

	from->area->ComputePortal(to->area, static_cast<NavDirType>(to->how), &to->portalcenter, &to->portalhalfwidth);

	// Compute the point the bot will cross to the next area
	ComputeAreaCrossing(bot, from->area, from->goal, to->area, static_cast<NavDirType>(to->how), &to->goal);

	// Keep a reachable height
	to->goal.z = from->area->GetZ(to->goal);

	if (ProcessWaterPath(bot, index, start, from, to, pathinsert))
	{
		// no need to do anything here
		return true;
	}

	Vector fromPos = from->goal;
	fromPos.z = from->area->GetZ(fromPos);
	Vector toPos = to->goal;
	toPos.z = to->area->GetZ(toPos);
	Vector groundNormal;
	from->area->ComputeNormal(&groundNormal);
	Vector alongPath = toPos - fromPos;
	const float expectedHeightDrop = -DotProduct(alongPath, groundNormal);

	if (expectedHeightDrop > mover->GetStepHeight())
	{
		Vector2D dir;
		DirectionToVector2D(static_cast<NavDirType>(to->how), &dir);

		constexpr float inc = 10.0f;
		const float maxPushDist = 2.0f * mover->GetHullWidth();
		const float halfWidth = mover->GetHullWidth() / 2.0f;
		const float hullHeight = mover->GetCrouchedHullHeight();

		float pushDist;
		for (pushDist = 0.0f; pushDist <= maxPushDist; pushDist += inc)
		{
			Vector pos = to->goal + Vector(pushDist * dir.x, pushDist * dir.y, 0.0f);
			Vector lowerPos = Vector(pos.x, pos.y, toPos.z);

			trace_t result;
			trace::CTraceFilterNoNPCsOrPlayers filter(bot->GetEntity(), COLLISION_GROUP_NONE);
			Vector v1(-halfWidth, -halfWidth, mover->GetStepHeight());
			Vector v2(halfWidth, halfWidth, hullHeight);

			trace::hull(pos, lowerPos, v1, v2, mover->GetMovementTraceMask(), &filter, result);

			if (result.fraction >= 1.0f)
			{
				// found clearance to drop
				break;
			}
		}

		Vector startDrop(to->goal.x + pushDist * dir.x, to->goal.y + pushDist * dir.y, to->goal.z);
		Vector endDrop(startDrop.x, startDrop.y, to->area->GetZ(to->goal));

		float ground;
		if (TheNavMesh->GetGroundHeight(endDrop, &ground))
		{
			if (startDrop.z > ground + mover->GetStepHeight())
			{
				to->goal = startDrop;
				to->type = AIPath::SegmentType::SEGMENT_DROP_FROM_LEDGE;

				BotPathSegment newSegment;
				newSegment.CopySegment(to);

				newSegment.goal.x = endDrop.x;
				newSegment.goal.y = endDrop.y;
				newSegment.goal.z = ground;
				newSegment.type = AIPath::SegmentType::SEGMENT_GROUND;
				
				CheckDropDownsForGapJumps(bot, from, to, &newSegment);
				pathinsert.emplace(to, newSegment, true);
			}
		}
	}

	return true;
}

bool CPath::ProcessWaterPath(CBaseBot* bot, const size_t index, const Vector& start, BotPathSegment* from, BotPathSegment* to, std::stack<PathInsertSegmentInfo>& pathinsert)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ProcessWaterPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	const Vector offset(0.0f, 0.0f, bot->GetMovementInterface()->GetStepHeight() * 0.5f);
	// Experimental: Query in real time using engine trace, hopefully not too expensive, as this actually support maps with dynamic water levels.
	const bool toUnderWater = trace::isinwater(to->goal + offset);

	// When going from land to underwater, the bot enters a loop of going back to land and entering water
	if (index <= 1 && toUnderWater)
	{
		if (bot->IsUnderWater())
		{
			from->goal = bot->GetAbsOrigin();
			to->goal = bot->GetAbsOrigin();

			return true;
		}
	}

	bool fromUnderwater = trace::isinwater(from->goal + offset);

	if (!fromUnderwater)
	{
		// the nav area could be on the water surface and the offset may cause it to miss
		Vector ground = trace::getground(from->goal);
		ground.z += 1.0f;
		fromUnderwater = trace::isinwater(ground);

		if (!fromUnderwater)
		{
			return false;
		}
	}

	Vector fromPos = from->goal;
	fromPos.z = from->area->GetZ(fromPos);
	Vector toPos = to->goal;
	toPos.z = to->area->GetZ(toPos);
	float heightDiff = std::abs(fromPos.z - toPos.z);

	if (heightDiff > bot->GetMovementInterface()->GetStepHeight())
	{
		// going out of the water
		if (!toUnderWater)
		{
			to->type = AIPath::SegmentType::SEGMENT_WATER_EXIT;
			to->goal = to->area->GetCenter();
			from->type = AIPath::SegmentType::SEGMENT_WATER_RAISE;
			// experimental
			from->goal = trace::getwatersurface(from->goal);
			return true;
		}

		// needs to go up
		if (toPos.z > fromPos.z)
		{
			to->type = AIPath::SegmentType::SEGMENT_WATER_RAISE;
		}
		else
		{
			to->type = AIPath::SegmentType::SEGMENT_WATER_LOWER;
		}

		return true;
	}

	// height difference not big enough, maybe there is a ramp, let standard ground movement handle this
	return false;
}

bool CPath::ProcessLaddersInPath(CBaseBot* bot, BotPathSegment* from, BotPathSegment* to, std::stack<PathInsertSegmentInfo>& pathinsert)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ProcessLaddersInPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	const CNavLadder* ladder = from->area->GetLadderConnectionToArea(to->area);

	if (ladder != nullptr)
	{
		to->ladder = ladder;
		const bool isUp = to->how == GO_LADDER_UP;
		to->type = isUp ? AIPath::SegmentType::SEGMENT_LADDER_UP : AIPath::SegmentType::SEGMENT_LADDER_DOWN;
		auto connect = ladder->GetConnectionToArea(from->area);

		if (connect != nullptr)
		{
			if (isUp)
			{
				to->goal = connect->GetConnectionPoint() + ladder->GetNormal() * bot->GetMovementInterface()->GetHullWidth();
				// the connection point is to the EXIT area, adjust the Z coordinates
				to->goal.z = ladder->ClampZ(from->area->GetCenter().z);
			}
			else
			{
				to->goal = connect->GetConnectionPoint() - ladder->GetNormal() * bot->GetMovementInterface()->GetHullWidth();
				// the connection point is to the EXIT area, adjust the Z coordinates
				to->goal.z = ladder->ClampZ(from->area->GetCenter().z);
			}
		}
		else
		{
			// one way connection to ladder, won't have pre-computed connection point
			Vector point = from->area->ComputeConnectionPointToLadder(ladder);

			if (isUp)
			{
				to->goal = point + ladder->GetNormal() * bot->GetMovementInterface()->GetHullWidth();
				// the connection point is to the EXIT area, adjust the Z coordinates
				to->goal.z = ladder->ClampZ(from->area->GetCenter().z);
			}
			else
			{
				to->goal = point - ladder->GetNormal() * bot->GetMovementInterface()->GetHullWidth();
				// the connection point is to the EXIT area, adjust the Z coordinates
				to->goal.z = ladder->ClampZ(from->area->GetCenter().z);
			}
		}

		return true;
	}

#if 0
	std::vector<const NavLadderConnect*> connections;
	from->area->GetAllLadderConnections(connections);

	for (const NavLadderConnect* connect : connections)
	{
		CNavLadder* ladder = connect->ladder;
		auto& ladderToAreaConns = ladder->GetConnections();

		for (auto& lac : ladderToAreaConns)
		{
			if (lac.GetConnectedArea() == to->area)
			{
				to->ladder = ladder;

				if (to->how == GO_LADDER_UP)
				{
					to->goal = lac.GetConnectionPoint() + ladder->GetNormal() * bot->GetMovementInterface()->GetHullWidth();
					// the connection point is to the EXIT area, adjust the Z coordinates
					to->goal.z = ladder->ClampZ(from->area->GetCenter().z);
					to->type = AIPath::SegmentType::SEGMENT_LADDER_UP;
				}
				else
				{
					to->goal = lac.GetConnectionPoint() - ladder->GetNormal() * bot->GetMovementInterface()->GetHullWidth();
					// the connection point is to the EXIT area, adjust the Z coordinates
					to->goal.z = ladder->ClampZ(from->area->GetCenter().z);
					to->type = AIPath::SegmentType::SEGMENT_LADDER_DOWN;
				}

				return true;
			}
		}
	}
#endif // 0

	if (bot->IsDebugging(BOTDEBUG_PATH) && bot->IsDebugging(BOTDEBUG_ERRORS))
	{
		bot->DebugPrintToConsole(255, 0, 0, "%s FAILED TO FIND A LADDER IN PATH TO GO FROM AREA %u TO AREA %u !\n",
			bot->GetDebugIdentifier(), from->area->GetID(), to->area->GetID());
	}

	// Failed to find a suitable ladder
	return false;
}

bool CPath::ProcessElevatorsInPath(CBaseBot* bot, BotPathSegment* from, BotPathSegment* to, std::stack<PathInsertSegmentInfo>& pathinsert)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ProcessElevatorsInPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	const CNavElevator* elevator = from->area->GetElevator();

#ifdef EXT_DEBUG
	if (elevator == nullptr)
	{
		smutils->LogError(myself, "CPath::ProcessElevatorsInPath from->area elevator == nullptr");
	}
#endif // EXT_DEBUG

	const CNavElevator::ElevatorFloor* fromFloor = from->area->GetMyElevatorFloor();

	from->goal = fromFloor->wait_position;

	BotPathSegment segment;
	segment.CopySegment(from);
	segment.goal = from->area->GetCenter();
	segment.area = to->area;
	segment.type = AIPath::SegmentType::SEGMENT_ELEVATOR;
	pathinsert.emplace(to, std::move(segment), false); // Insert before to

	to->goal = to->area->GetCenter();
	to->type = AIPath::SegmentType::SEGMENT_GROUND;

	return true;
}

bool CPath::ProcessPathJumps(CBaseBot* bot, BotPathSegment* from, BotPathSegment* to, std::stack<PathInsertSegmentInfo>& pathinsert)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ProcessPathJumps", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto mover = bot->GetMovementInterface();
	// get closest point from areas to test for a gap
	Vector closeto, closefrom;
	to->area->GetClosestPointOnArea(from->goal, &closeto);
	from->area->GetClosestPointOnArea(closeto, &closefrom);


	const float zdiff = closeto.z - closefrom.z;
	const float gaplength = (closeto - closefrom).AsVector2D().Length(); // gap distance (2D)
	const float fullstepsize = mover->GetStepHeight();
	const float hullwidth = mover->GetHullWidth();
	const float halfwidth = hullwidth * 0.5f;
	const float halfjumpheight = mover->GetMaxJumpHeight() * 0.5f;

	// distance between two areas is larger than the bot's hull width, a jump is required
	if (gaplength > hullwidth && std::abs(zdiff) <= halfjumpheight)
	{
		Vector landing;
		to->area->GetClosestPointOnArea(to->goal, &landing);
		Vector jumpfrom;
		from->area->GetClosestPointOnArea(landing, &jumpfrom);
		Vector jumpforward = landing - jumpfrom;
		jumpforward.NormalizeInPlace();

		// Adjust goal for optimal jump landing
		to->goal = landing + jumpforward * halfwidth;

		BotPathSegment newSegment;

		newSegment.CopySegment(from);
		newSegment.goal = jumpfrom - jumpforward * halfwidth;
		newSegment.type = AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP;

		pathinsert.emplace(from, std::move(newSegment), true);
	}
	else if (zdiff > fullstepsize) // too high to just walk, must climb/jump
	{
		AIPath::SegmentType type = AIPath::SegmentType::SEGMENT_CLIMB_UP; // default to simple jump

		if (zdiff > mover->GetMaxJumpHeight() && zdiff <= mover->GetMaxDoubleJumpHeight())
		{
			type = AIPath::SEGMENT_CLIMB_DOUBLE_JUMP;
		}

		// when climbing, start from the area center
		to->goal = to->area->GetCenter();
		// to->type = type; // mark this segment for jumping

		Vector jumppos;
		from->area->GetClosestPointOnArea(to->goal, &jumppos);
		
		// Create a new ground segment towards the jump position
		BotPathSegment newSegment;

		newSegment.CopySegment(from);
		newSegment.goal = jumppos;
		newSegment.type = type;

		pathinsert.emplace(from, std::move(newSegment), true);
	}

	return true;
}

bool CPath::ProcessOffMeshConnectionsInPath(CBaseBot* bot, const size_t index, BotPathSegment* from, BotPathSegment* to, std::stack<PathInsertSegmentInfo>& pathinsert)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ProcessOffMeshConnectionsInPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto link = from->area->GetOffMeshConnectionToArea(to->area);

	if (!link)
	{
		Warning("to->how == GO_OFF_MESH_CONNECTION but from->area nas no special link to to->area! \n");
		return false;
	}

	switch (link->GetType())
	{
	case OffMeshConnectionType::OFFMESH_GROUND:
		[[fallthrough]];
	case OffMeshConnectionType::OFFMESH_TELEPORTER:
	{
		// The path finding uses the bot last known nav area as a starting point.
		// If the bot is following a long off mesh link, it's possible the bot will enter a loop of going back to the starting area.
		// This is only a problem at the very start of the path

		if (index <= 1)
		{
			from->goal = bot->GetAbsOrigin();

			BotPathSegment segpoint_to_end;
			segpoint_to_end.CopySegment(from);
			segpoint_to_end.how = GO_OFF_MESH_CONNECTION;
			segpoint_to_end.type = AIPath::SEGMENT_GROUND;
			segpoint_to_end.goal = link->GetEnd();
			pathinsert.emplace(to, std::move(segpoint_to_end), false);
			break;
		}

		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		// Use AIPath::SEGMENT_TELEPORT_LINK if the off-mesh type is teleport
		between.type = link->GetType() == OffMeshConnectionType::OFFMESH_TELEPORTER ? AIPath::SEGMENT_TELEPORT_LINK : AIPath::SEGMENT_GROUND_NOSKIP;
		// add a segments between from and to.
		// the bot will go to from, them move to between and then move to to.
		// between goal is the special link position on the nav area.

		BotPathSegment post;

		post.CopySegment(&between);
		post.how = GO_OFF_MESH_CONNECTION;
		post.goal = link->GetEnd();
		post.area = to->area;
		post.type = AIPath::SEGMENT_GROUND_NOSKIP;

		pathinsert.emplace(to, std::move(between), false); // insert before 'to'
		pathinsert.emplace(to, std::move(post), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_BLAST_JUMP:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		between.type = AIPath::SEGMENT_BLAST_JUMP;
		// add a segments between from and to.
		// the bot will go to from, them move to between and then move to to.
		// between goal is the special link position on the nav area.

		// Create the blast jump segment that goes from the link start to the link end position.
		BotPathSegment rjseg;
		rjseg.CopySegment(from);
		rjseg.goal = link->GetEnd();
		rjseg.area = to->area;
		rjseg.how = GO_OFF_MESH_CONNECTION;
		rjseg.type = AIPath::SEGMENT_GROUND;

		pathinsert.emplace(from, std::move(between), true);
		pathinsert.emplace(to, std::move(rjseg), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_DOUBLE_JUMP:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		between.type = AIPath::SEGMENT_CLIMB_DOUBLE_JUMP;
		// add a segments between from and to.
		// the bot will go to from, them move to between and then move to to.
		// between goal is the special link position on the nav area.

		BotPathSegment post;

		post.CopySegment(&between);
		post.how = GO_OFF_MESH_CONNECTION;
		post.goal = link->GetEnd();
		post.area = to->area;
		post.type = AIPath::SEGMENT_GROUND;

		pathinsert.emplace(to, std::move(post), false);
		pathinsert.emplace(to, std::move(between), false); // insert before 'to'
		break;
	}
	case OffMeshConnectionType::OFFMESH_JUMP_OVER_GAP:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		between.type = AIPath::SEGMENT_JUMP_OVER_GAP;
		// add a segments between from and to.
		// the bot will go to from, them move to between and then move to to.
		// between goal is the special link position on the nav area.

		// Create the blast jump segment that goes from the link start to the link end position.
		BotPathSegment gapseg;
		gapseg.CopySegment(from);
		gapseg.area = to->area;
		gapseg.goal = link->GetEnd();
		gapseg.how = GO_OFF_MESH_CONNECTION;
		gapseg.type = AIPath::SEGMENT_GROUND;

		pathinsert.emplace(from, std::move(between), true);
		pathinsert.emplace(to, std::move(gapseg), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_CLIMB_UP:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		between.type = AIPath::SEGMENT_CLIMB_UP;

		BotPathSegment gapseg;
		gapseg.CopySegment(from);
		gapseg.area = to->area;
		gapseg.goal = link->GetEnd();
		gapseg.how = GO_OFF_MESH_CONNECTION;
		gapseg.type = AIPath::SEGMENT_GROUND;

		pathinsert.emplace(from, std::move(between), true);
		pathinsert.emplace(to, std::move(gapseg), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_DROP_DOWN:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		between.type = AIPath::SEGMENT_DROP_FROM_LEDGE;

		BotPathSegment gapseg;
		gapseg.CopySegment(from);
		gapseg.area = to->area;
		gapseg.goal = link->GetEnd();
		gapseg.how = GO_OFF_MESH_CONNECTION;
		gapseg.type = AIPath::SEGMENT_GROUND;

		pathinsert.emplace(from, std::move(between), true);
		pathinsert.emplace(to, std::move(gapseg), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_CATAPULT:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment seg1;

		seg1.CopySegment(from);
		seg1.goal = link->GetStart();
		seg1.how = GO_OFF_MESH_CONNECTION;
		seg1.type = AIPath::SEGMENT_CATAPULT;

		BotPathSegment seg2;
		seg2.CopySegment(from);
		seg2.area = to->area;
		seg2.goal = link->GetEnd();
		seg2.how = GO_OFF_MESH_CONNECTION;
		seg2.type = AIPath::SEGMENT_GROUND;

		pathinsert.emplace(from, std::move(seg1), true);
		pathinsert.emplace(to, std::move(seg2), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_STRAFE_JUMP:
	{
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		between.type = AIPath::SEGMENT_STRAFE_JUMP;

		BotPathSegment gapseg;
		gapseg.CopySegment(from);
		gapseg.area = to->area;
		gapseg.goal = link->GetEnd();
		gapseg.how = GO_OFF_MESH_CONNECTION;
		gapseg.type = AIPath::SEGMENT_GROUND;

		pathinsert.emplace(from, std::move(between), true);
		pathinsert.emplace(to, std::move(gapseg), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_GRAPPLING_HOOK:
	{
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment between;

		between.CopySegment(from);
		between.goal = link->GetStart();
		between.how = GO_OFF_MESH_CONNECTION;
		between.type = AIPath::SEGMENT_GRAPPLING_HOOK;

		BotPathSegment gapseg;
		gapseg.CopySegment(from);
		gapseg.area = to->area;
		gapseg.goal = link->GetEnd();
		gapseg.how = GO_OFF_MESH_CONNECTION;
		gapseg.type = AIPath::SEGMENT_GROUND_NOSKIP;

		pathinsert.emplace(from, std::move(between), true);
		pathinsert.emplace(to, std::move(gapseg), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_PUSH_LADDER:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment seg1;

		seg1.CopySegment(from);
		seg1.goal = link->GetStart();
		seg1.how = GO_OFF_MESH_CONNECTION;
		seg1.type = AIPath::SEGMENT_GROUND_NOSKIP;

		BotPathSegment seg2;
		seg2.CopySegment(from);
		seg2.area = to->area;
		seg2.goal = link->GetEnd();
		seg2.how = GO_OFF_MESH_CONNECTION;
		seg2.type = AIPath::SEGMENT_PUSH_LADDER;

		pathinsert.emplace(from, std::move(seg1), true);
		pathinsert.emplace(to, std::move(seg2), false);
		break;
	}
	case OffMeshConnectionType::OFFMESH_CHEAT_TELEPORT:
	{
		// link ends at the destination area's center.
		to->goal = to->area->GetCenter();
		to->type = AIPath::SEGMENT_GROUND;

		BotPathSegment seg1;

		seg1.CopySegment(from);
		seg1.goal = link->GetStart();
		seg1.how = GO_OFF_MESH_CONNECTION;
		seg1.type = AIPath::SEGMENT_GROUND_NOSKIP;

		BotPathSegment seg2;
		seg2.CopySegment(from);
		seg2.area = to->area;
		seg2.goal = link->GetEnd();
		seg2.how = GO_OFF_MESH_CONNECTION;
		seg2.type = AIPath::SEGMENT_CHEAT_TELEPORT;

		pathinsert.emplace(from, std::move(seg1), true);
		pathinsert.emplace(to, std::move(seg2), false);
		break;
	}
	default:
		smutils->LogError(myself, "CPath::ProcessOffMeshConnectionsInPath unhandled link type!");
		return false;
	}

	return true;
}

void CPath::ComputeAreaCrossing(CBaseBot* bot, CNavArea* from, const Vector& frompos, CNavArea* to, NavDirType dir, Vector* crosspoint)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::ComputeAreaCrossing", "NavBot");
#endif // EXT_VPROF_ENABLED

	from->ComputeClosestPointInPortal(to, dir, frompos, crosspoint);

#if 0 // not ideal, maybe this should become a designed set flag
	// small areas: centralize the navigation
	if (to->IsSmallerThan(bot->GetMovementInterface()->GetHullWidth() + 2.0f))
	{
		CentralizeAreaCrossing(bot, frompos, to, crosspoint);
	}
#endif
	
#if 0 // TO-DO: refactor this
	// Don't make adjustments to areas with precise attribute, trust the mesh
	if (!from->HasAttributes(static_cast<int>(NavAttributeType::NAV_MESH_PRECISE)) && !to->HasAttributes(static_cast<int>(NavAttributeType::NAV_MESH_PRECISE)))
	{
		bot->GetMovementInterface()->AdjustPathCrossingPoint(from, to, frompos, crosspoint);
	}
#endif // 0
}

void CPath::PostProcessPath(CBaseBot* bot)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CPath::PostProcessPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (m_segments.size() == 0)
		return;

	if (m_segments.size() == 1)
	{
		BotPathSegment* seg = &m_segments[0];

		seg->forward = vec3_origin;
		seg->length = 0.0f;
		seg->distance = 0.0f;
		seg->curvature = 0.0f;
		return;
	}

	float currentDistance = 0.0f;
	for (size_t i = 0; i < m_segments.size() - 1; i++)
	{
		BotPathSegment* from = &m_segments[i];
		BotPathSegment* to = &m_segments[i + 1];

		from->forward = to->goal - from->goal;
		from->length = from->forward.NormalizeInPlace();
		from->distance = currentDistance;
		currentDistance += from->length;
	}

	// calculate path curvature
	Vector2D fromVec, toVec;

	for (size_t i = 1; i < m_segments.size() - 1; i++)
	{
		BotPathSegment* to = &m_segments[i];
		BotPathSegment* from = &m_segments[i - 1];

		if (to->type != AIPath::SegmentType::SEGMENT_GROUND)
		{
			to->curvature = 0.0f;
			continue;
		}

		fromVec = from->forward.AsVector2D();
		fromVec.NormalizeInPlace();
		toVec = to->forward.AsVector2D();
		toVec.NormalizeInPlace();

		to->curvature = 0.5f * (1.0f - fromVec.Dot(toVec));

		Vector2D right(-fromVec.y, fromVec.x);

		if (toVec.Dot(right) < 0.0f)
		{
			to->curvature = -to->curvature; // negate curvature
		}
	}

	m_segments[0].curvature = 0.0f; // path start doesn't have curvature

	// path goal segment (end) keeps the direction of the last segment
	size_t last = m_segments.size() - 1;
	BotPathSegment* seglast = &m_segments[last];
	seglast->forward = m_segments[last - 1].forward;
	seglast->length = 0.0f;
	seglast->distance = currentDistance;
	seglast->curvature = 0.0f;

	m_ageTimer.Start();
}

void CPath::CentralizeAreaCrossing(CBaseBot* bot, const Vector& frompos, CNavArea* to, Vector* crosspoint)
{
	const Vector& center = to->GetCenter();
	Vector dir = UtilHelpers::math::BuildDirectionVector(frompos, center);
	QAngle angles;
	VectorAngles(dir, angles);
	const float yaw = angles.y;
	const bool AlongX = (yaw < 45.0f || yaw > 315.0f) || (yaw > 135.0f && yaw < 225.0f);

	if (!AlongX)
	{
		crosspoint->x = center.x;
	}
	else
	{
		crosspoint->y = center.y;
	}
}

void CPath::DrawSingleSegment(const Vector& v1, const Vector& v2, AIPath::SegmentType type, const float duration)
{
	constexpr float ARROW_WIDTH = 4.0f;

	NDebugOverlay::Sphere(v1, 5.0f, 0, 210, 255, true, duration);
	char name[64];
	ke::SafeSprintf(name, sizeof(name), "%s", AIPath::SegmentTypeToString(type));
	NDebugOverlay::Text(v1, name, false, duration);

	switch (type)
	{
	case AIPath::SegmentType::SEGMENT_DROP_FROM_LEDGE:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 0, 0, 255, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_CLIMB_UP:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 255, 0, 100, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP:
	{
		NDebugOverlay::HorzArrow(v1, v2, ARROW_WIDTH, 0, 200, 255, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_LADDER_UP:
	case AIPath::SegmentType::SEGMENT_LADDER_DOWN:
	{
		NDebugOverlay::HorzArrow(v1, v2, ARROW_WIDTH, 200, 255, 0, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 204, 0, 255, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_BLAST_JUMP:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 255, 0, 0, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_ELEVATOR:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 255, 0, 255, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_CATAPULT:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 2, 71, 254, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_WATER_LOWER:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 65, 253, 254, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_WATER_RAISE:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 65, 253, 254, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_WATER_EXIT:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 65, 253, 254, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_PUSH_LADDER:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 128, 0, 128, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_CHEAT_TELEPORT:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 255, 70, 162, 255, true, duration);
		break;
	}
	case AIPath::SegmentType::SEGMENT_TELEPORT_LINK:
	{
		NDebugOverlay::VertArrow(v1, v2, ARROW_WIDTH, 50, 225, 192, 255, true, duration);
		break;
	}
	default:
	{
		NDebugOverlay::HorzArrow(v1, v2, ARROW_WIDTH, 0, 255, 0, 255, true, duration);
		break;
	}
	}
}

void CPath::Drawladder(const CNavLadder* ladder, AIPath::SegmentType type, const float duration)
{
	constexpr auto LADDER_WIDTH = 8.0f;

	if (type == AIPath::SegmentType::SEGMENT_LADDER_UP)
	{
		NDebugOverlay::VertArrow(ladder->m_bottom, ladder->m_top, LADDER_WIDTH, 0, 255, 0, 255, true, duration);
	}
	else
	{
		NDebugOverlay::VertArrow(ladder->m_top, ladder->m_bottom, LADDER_WIDTH, 0, 100, 0, 255, true, duration);
	}
}

void CPath::CheckDropDownsForGapJumps(const CBaseBot* bot, BotPathSegment* from, BotPathSegment* dropStart, BotPathSegment* dropEnd) const
{
	Vector p1;
	Vector p2;
	from->area->GetClosestPointOnArea(dropEnd->goal, &p1);
	dropEnd->area->GetClosestPointOnArea(from->goal, &p2);
	const float oldZ1 = p1.z; // may need to restore it later
	const float oldZ2 = p2.z;
	p1.z = 0.0f;
	p2.z = 0.0f;

	if ((p1 - p2).IsLengthGreaterThan(bot->GetMovementInterface()->GetHullWidth() * 2.5f))
	{
		// distance between the two nav areas is greater than the bot's hull width (with some tolerance)
		p1.z = oldZ1;
		dropStart->goal = p1;
		// convert to a gap jump
		dropStart->type = AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP;
		p2.z = oldZ2;
		dropEnd->goal = p2;
	}
}

const Vector& CPath::GetStartPosition() const
{
	if (IsValid())
	{
		return m_segments[0].goal;
	}
	
	return vec3_origin;
}

const Vector& CPath::GetEndPosition() const
{
	if (IsValid())
	{
		return m_segments[m_segments.size() - 1].goal;
	}

	return vec3_origin;
}

