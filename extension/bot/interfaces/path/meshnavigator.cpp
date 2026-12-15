#include NAVBOT_PCH_FILE
#include <util/gamedata_const.h>
#include <mods/basemod.h>
#include <entities/baseentity.h>
#include "meshnavigator.h"

#ifdef EXT_VPROF_ENABLED
#include <tier0/vprof.h>
#endif // EXT_VPROF_ENABLED

#undef min
#undef max
#undef clamp // ugly hack to be able to use std functions without conflicts with valve's mathlib

static ConVar sm_navbot_path_debug_climbing("sm_navbot_path_debug_climbing", "0", FCVAR_CHEAT | FCVAR_DONTRECORD, "Debugs automatic object climbing");
static ConVar sm_navbot_path_goal_tolerance("sm_navbot_path_goal_tolerance", "32", FCVAR_DONTRECORD, "Default navigator goal tolerance");
static ConVar sm_navbot_path_skip_ahead_distance("sm_navbot_path_skip_ahead_distance", "350", FCVAR_DONTRECORD, "Default navigator skip ahead distance");
static ConVar sm_navbot_path_obstacle_scan("sm_navbot_path_obstacle_scan", "0.5", FCVAR_DONTRECORD, "How frequently the navigation will scan for obstacles on the bot's path.");
static ConVar sm_navbot_path_break_enemy_visible("sm_navbot_path_break_enemy_visible", "1", FCVAR_DONTRECORD, "If enabled (default), bots will break obstacles while enemies are visible.");

#ifdef EXT_DEBUG
static ConVar sm_navbot_path_debug_goal("sm_navbot_path_debug_goal", "0", FCVAR_CHEAT | FCVAR_DONTRECORD, "Debugs navigator path goal.");
#endif // EXT_DEBUG


CMeshNavigator::CMeshNavigator() : CPath()
{
	float goaltolerance = sm_navbot_path_goal_tolerance.GetFloat();
	float skipahead = sm_navbot_path_skip_ahead_distance.GetFloat();

	goaltolerance = std::clamp(goaltolerance, 5.0f, 40.0f);
	skipahead = std::clamp(skipahead, -1.0f, 512.0f);

	m_goal = nullptr;
	m_goalTolerance = goaltolerance;
	m_skipAheadDistance = skipahead;
	m_waitTimer.Invalidate();
	m_avoidTimer.Invalidate();
	m_blocker.Term();
	m_didAvoidCheck = false;
	m_me = nullptr;
	m_useEntityMoveTo.Init(0.0f, 0.0f, 0.0f);
	m_useEntityAimAt.Init(0.0f, 0.0f, 0.0f);
	m_avoidIsLeftClear = true;
	m_avoidIsRightClear = true;
	m_isDodging = false;
	m_isUsingADoor = false;
	m_moveToPos.Init(0.0f, 0.0f, 0.0f);
	m_pLastObstacle = nullptr;
	m_dodgeGoal.Init(0.0f, 0.0f, 0.0f);
	m_distanceToTeleGoal = std::numeric_limits<float>::max();
}

CMeshNavigator::~CMeshNavigator()
{
	if (m_me != nullptr)
	{
		m_me->NotifyNavigatorDestruction(this);
	}
}

void CMeshNavigator::Invalidate()
{
	m_goal = nullptr;
	m_waitTimer.Invalidate();
	m_avoidTimer.Invalidate();
	m_blocker = nullptr;
	m_useEntityTimer.Invalidate();
	m_useTarget = nullptr;
	m_useEntityMoveTo = vec3_origin;
	m_useEntityAimAt = vec3_origin;
	m_useEntityCooldown.Invalidate();
	m_obstacleScanTimer.Invalidate();
	m_sameObstacleTimer.Invalidate();
	m_avoidIsLeftClear = true;
	m_avoidIsRightClear = true;
	m_avoidLeftEntity = nullptr;
	m_avoidRightEntity = nullptr;
	m_avoidingEntity = nullptr;
	m_moveToPos = vec3_origin;
	m_pLastObstacle = nullptr;
	m_distanceToTeleGoal = std::numeric_limits<float>::max();
	CPath::Invalidate();
}

void CMeshNavigator::OnPathChanged(CBaseBot* bot, AIPath::ResultType result)
{
	switch (result)
	{
	case AIPath::COMPLETE_PATH:
		[[fallthrough]];
	case AIPath::PARTIAL_PATH:
		m_goal = GetFirstSegment();
		/* Avoid backtracking by advancing the goal to the nearest segment, this occurs when the bot is performing air movements */
		SetBot(bot);
		AdvanceGoalToNearest();
		break;
	case AIPath::NO_PATH:
		[[fallthrough]];
	default:
		m_goal = nullptr;
		break;
	}
}

void CMeshNavigator::Update(CBaseBot* bot)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::Update", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (!IsValid() || m_goal == nullptr)
	{
		return; // no path or goal
	}

	auto mover = bot->GetMovementInterface();
	m_me = bot;
	bot->SetActiveNavigator(this);

	if (!m_waitTimer.IsElapsed())
	{
		return; // wait for something to stop blocking our path (like a door opening)
	}

	if (LadderUpdate(bot) || ElevatorUpdate(bot))
	{
		return; // bot is using a ladder or elevator
	}

	// the goal may become NULL in some edge cases due to ladders, return early to avoid a rare crash.
	if (m_goal == nullptr)
	{
		return;
	}

	if (!CheckProgress(bot))
	{
		return; // goal reached
	}

	if (mover->IsStoppedAndWaiting())
	{
		return;
	}

	if (mover->IsControllingMovements())
	{
		// bot movements are under control of the movement interface, likely performing an advanced movement that requires multiple steps such as a rocket jump.
		// Wait until it's done to continue moving the bot.
		return;
	}

	if (UpdateDodging(bot))
	{
		return;
	}

	if (OffMeshLinksUpdate(bot))
	{
		return; // handling special off-mesh connection
	}

	mover->DetermineIdealPostureForPath(this);
	mover->AdjustMovementTypeForPath(this);
	mover->AdjustSpeedForPath(this);

	if (m_obstacleScanTimer.IsElapsed())
	{
		m_obstacleScanTimer.Start(sm_navbot_path_obstacle_scan.GetFloat());

		if (CheckForObstacles(bot, m_goal))
		{
			return;
		}
	}

	Vector origin = bot->GetAbsOrigin();
	Vector forward = m_goal->goal - origin;
	auto input = bot->GetControlInterface();

	if (m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_UP || m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP || m_goal->type == AIPath::SegmentType::SEGMENT_BLAST_JUMP)
	{
		auto next = GetNextSegment(m_goal);
		if (next != nullptr)
		{
			forward = next->goal - origin;
		}
	}

	forward.z = 0.0f;
	const float goalRange = forward.NormalizeInPlace();
	Vector left(-forward.y, forward.x, 0.0f);

	// Causes issues when the bot is underwater
	if (left.IsZero() && !bot->IsUnderWater())
	{
		bot->OnMoveToFailure(this, IEventListener::FAIL_STUCK);

		// invalid path
		if (GetAge() > 0.0f)
		{
			Invalidate();
		}

		return;
	}

	Vector normal(0.0f, 0.0f, 1.0f);

	forward = CrossProduct(left, normal);
	left = CrossProduct(normal, forward);

	if (!Climbing(bot, m_goal, forward, left, goalRange))
	{
		if (!IsValid())
		{
			return; // path might become invalid from a failed climb
		}

		JumpOverGaps(bot, m_goal, forward, left, goalRange);
	}

	// It's possible that the path become invalid after a jump or climb attempt
	if (!IsValid())
	{
		return; 
	}

	CNavArea* myarea = bot->GetLastKnownNavArea();
	const bool isOnStairs = myarea->HasAttributes(NAV_MESH_STAIRS);
	const float tooHighDistance = mover->GetMaxJumpHeight();

	if (m_goal->ladder == nullptr && !mover->IsClimbingOrJumping() && !isOnStairs && m_goal->goal.z > origin.z + tooHighDistance)
	{
		constexpr auto CLOSE_RANGE = 25.0f;
		Vector2D to(origin.x - m_goal->goal.x, origin.y - m_goal->goal.y);

		if (mover->IsStuck() || to.IsLengthLessThan(CLOSE_RANGE))
		{
			auto next = GetNextSegment(m_goal);
			if (mover->IsStuck() || !next || (next->goal.z - origin.z > mover->GetMaxJumpHeight()) || !mover->IsPotentiallyTraversable(origin, next->goal, nullptr))
			{
				bot->OnMoveToFailure(this, IEventListener::FAIL_FELL_OFF_PATH);

				if (GetAge() > 0.0f)
				{
					Invalidate();
				}

				return;
			}
		}
	}

	Vector goalPos = m_goal->goal;

	if (IsUsingEntity())
	{
		UpdateUseEntity(bot, goalPos);
	}

	// avoid small obstacles
	forward = goalPos - origin;
	forward.z = 0.0f;
	float rangeToGoal = forward.NormalizeInPlace();

	left.x = -forward.y;
	left.y = forward.x;
	left.z = 0.0f;

	constexpr auto nearLedgeRange = 50.0f;
	if (rangeToGoal > nearLedgeRange || (m_goal && m_goal->type != AIPath::SegmentType::SEGMENT_CLIMB_UP && m_goal->type != AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP))
	{
		auto next = GetNextSegment(m_goal);
		bool shouldavoid = true;

		constexpr auto nearLadderRange = 55.0f; // avoid range is 50.0f * model scale. Most of the time the model scale will be 1.0f

		if (next && 
			(next->type == AIPath::SegmentType::SEGMENT_LADDER_UP || next->type == AIPath::SegmentType::SEGMENT_LADDER_DOWN) &&
			rangeToGoal < nearLadderRange)
		{
			// Ladders are generally placed against a wall
			// Don't try to walk around it
			shouldavoid = false;
		}

		if (shouldavoid)
		{
			goalPos = Avoid(bot, goalPos, forward, left);
		}
	}

	if (!HandleWaterMove(bot, goalPos, m_goal))
	{
		if (mover->IsOnGround())
		{
			auto eyes = bot->GetEyeOrigin();
			Vector lookat(goalPos.x, goalPos.y, eyes.z);

			// low priority look towards movement goal so the bot doesn't walk with a fixed look
			input->AimAt(lookat, IPlayerController::LOOK_PATH, 0.1f, "Looking at move goal (Ground).");
		}

		// move bot along path
		mover->MoveTowards(goalPos, IMovement::MOVEWEIGHT_NAVIGATOR, IMovement::ALLOW_AIRSTRAFING_MOVEMENT);
		SetMoveToPos(goalPos);
	}

#ifdef EXT_DEBUG
	if (sm_navbot_path_debug_goal.GetInt() > 1 && m_goal)
	{
		META_CONPRINTF("%s PATH GOAL SEG %s <%g %g %g> %g RANGE TO GOAL: %g\n",
			bot->GetDebugIdentifier(), AIPath::SegmentTypeToString(m_goal->type), m_goal->goal.x, m_goal->goal.y, m_goal->goal.z, m_goal->curvature, rangeToGoal);
	}
#endif // EXT_DEBUG

	if (bot->IsDebugging(BOTDEBUG_PATH))
	{
		auto start = GetGoalSegment();

		if (start != nullptr)
		{
			start = GetPriorSegment(start);
		}

		if (start != nullptr)
		{
			Draw(start, 0.1f);
		}

		NDebugOverlay::Sphere(goalPos, 5.0f, 255, 255, 0, true, 0.1f);
	}
}

bool CMeshNavigator::IsAtGoal(CBaseBot* bot)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::IsAtGoal", "NavBot");
#endif // EXT_VPROF_ENABLED

	IMovement* mover = bot->GetMovementInterface();
	auto current = GetPriorSegment(m_goal);
	Vector origin = bot->GetAbsOrigin();
	Vector toGoal = m_goal->goal - origin;

	// m_goal is the segment the bot is moving towards, if there is no prior segment, the bot is at the goal
	if (current == nullptr)
	{
		return true;
	}

#ifdef EXT_DEBUG
	const float DebugdistToGoal = (m_goal->goal - origin).Length();

	if (sm_navbot_path_debug_goal.GetInt() > 2 && m_goal)
	{
		META_CONPRINTF("%s IS AT GOAL %s <%g %g %g> %g RANGE TO GOAL: %g\n",
			bot->GetDebugIdentifier(), AIPath::SegmentTypeToString(m_goal->type), m_goal->goal.x, m_goal->goal.y, m_goal->goal.z, m_goal->curvature, DebugdistToGoal);
	}
#endif // EXT_DEBUG

	// For off-mesh connections, ask the movement interface first
	if (m_goal->how == NavTraverseType::GO_OFF_MESH_CONNECTION)
	{
		bool ret = false;
		if (mover->IsPathSegmentReached(this, m_goal, ret))
		{
			return ret;
		}
	}

	if (m_goal->type == AIPath::SegmentType::SEGMENT_DROP_FROM_LEDGE)
	{
		auto landing = GetNextSegment(m_goal);

		if (landing == nullptr)
		{
			return true; // goal reached or path is corrupt
		}
		if (origin.z - landing->goal.z < mover->GetStepHeight())
		{
			return true;
		}
	}
	else if (m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP ||
		m_goal->type == AIPath::SegmentType::SEGMENT_BLAST_JUMP ||
		m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_UP)
	{
		auto landing = GetNextSegment(m_goal);

		if (landing == nullptr)
		{
			return true; // goal reached or path is corrupt
		}
		if (origin.z > m_goal->goal.z + mover->GetStepHeight())
		{
			// bot can step to goal, reached
			return true;
		}

		if (!m_goal->area->HasAttributes(static_cast<int>(NavAttributeType::NAV_MESH_CROUCH)))
		{
			// don't try to climb while crouched
			if (mover->IsInCrouchTransition() || mover->IsCompletelyCrouched())
			{
				return false;
			}
		}
	}
	else if (m_goal->type == AIPath::SegmentType::SEGMENT_CATAPULT)
	{
		if (origin.z > m_goal->goal.z + mover->GetStepHeight())
		{
			// bot is above the catapult start
			return true;
		}
	}
	else if (m_goal->type == AIPath::SegmentType::SEGMENT_LADDER_UP || m_goal->type == AIPath::SegmentType::SEGMENT_LADDER_DOWN)
	{
		// experiental
		return bot->GetMovementInterface()->IsOnLadder();
	}
	else if (m_goal->type == AIPath::SegmentType::SEGMENT_WATER_RAISE)
	{
		const BotPathSegment* next = GetNextSegment(m_goal);

		if (next && next->type == AIPath::SegmentType::SEGMENT_WATER_EXIT)
		{
			if (bot->GetWaterLevel() <= static_cast<int>(entityprops::WaterLevel::WL_Waist))
			{
				return true;
			}
		}
	}
	else if (m_goal->type == AIPath::SegmentType::SEGMENT_WATER_EXIT)
	{
		if (bot->GetMovementInterface()->IsOnGround() && bot->GetWaterLevel() <= static_cast<int>(entityprops::WaterLevel::WL_Feet))
		{
			return true;
		}

		return false;
	}
	else if (m_goal->type == AIPath::SegmentType::SEGMENT_PUSH_LADDER)
	{
		if (mover->IsUsingPushLadder())
		{
			return true;
		}
	}
	else if (m_goal->type == AIPath::SegmentType::SEGMENT_TELEPORT_LINK)
	{
		float distance = bot->GetRangeTo(m_goal->goal);

		// if the current distance to the teleport goal is larger than the last computed distance, assume the bot was teleported
		// Can't use the next segment since the nav mesh is static and teleporters are not.
		if (distance > GetDistanceToTeleportGoal())
		{
			SetDistanceToTeleportGoal(std::numeric_limits<float>::max());
			return true;
		}

		// Memorize this distance
		SetDistanceToTeleportGoal(distance);
		return false;
	}
	else
	{
		auto next = GetNextSegment(m_goal);

		if (next)
		{
			Vector2D plane;

			if (current->ladder != nullptr)
			{
				plane = m_goal->forward.AsVector2D();
			}
			else
			{
				plane = current->forward.AsVector2D() + m_goal->forward.AsVector2D();
			}

			float dot = DotProduct2D(toGoal.AsVector2D(), plane);

			if (dot < 0.0001f && fabsf(toGoal.z) < mover->GetStandingHullHeight())
			{
				// If it's reachable, then the bot reached it
				if (toGoal.z < mover->GetStepHeight() &&
					mover->IsPotentiallyTraversable(origin, next->goal, nullptr, false) == true &&
					mover->HasPotentialGap(origin, next->goal, nullptr) == false)
				{
					return true;
				}
			}
		}
	}

	if (m_goal->type == AIPath::SegmentType::SEGMENT_STRAFE_JUMP && mover->IsStrafeJumping())
	{
		return true;
	}

	if (bot->IsUnderWater())
	{
		if (IsAtUnderwaterGoal(bot))
		{
			return true;
		}
	}

	// Check distance to goal
	if (toGoal.AsVector2D().IsLengthLessThan(GetGoalTolerance()))
	{
		return true;
	}

	return false;
}

bool CMeshNavigator::IsAtUnderwaterGoal(CBaseBot* bot)
{
	constexpr float UNDERWATER_MULT = 1.4f;

	const float distance2d = (bot->GetAbsOrigin() - m_goal->goal).AsVector2D().Length();

	if (m_goal->type == AIPath::SegmentType::SEGMENT_GROUND && distance2d <= GetGoalTolerance() * UNDERWATER_MULT)
	{
		return true;
	}

	return false;
}

/**
 * @brief Checks if the bot has reached the current path goal. If yes, iterate to the next segment
 * @return true if the bot still needs to move, false if the path goal was reached
*/
bool CMeshNavigator::CheckProgress(CBaseBot* bot)
{
	if (IsAtGoal(bot))
	{
		auto next = CheckSkipPath(bot, m_goal);
		auto mover = bot->GetMovementInterface();

		if (next == nullptr) // no segment to skip, move to next on the path
		{
			next = GetNextSegment(m_goal);
		}
#ifdef EXT_DEBUG
		else
		{
			if (sm_navbot_path_debug_goal.GetBool() && m_goal)
			{
				META_CONPRINTF("%s GOAL SEG REACHED %s NEXT PATH GOAL IS %s\n", 
					bot->GetDebugIdentifier(), AIPath::SegmentTypeToString(m_goal->type), AIPath::SegmentTypeToString(next->type));
			}
		}
#endif // EXT_DEBUG

		if (next == nullptr) // no next segment, only one segment remains on the path
		{
			if (mover->IsOnGround()) // must be on the ground to end the path
			{
				bot->OnMoveToSuccess(this); // Notify the path goal was reached

				// The bot might calculate a new path as a result of the move to success event
				// Only invalidate the current path if no new path was made
				if (GetAge() > 0.0f)
				{
					Invalidate();
				}

				return false;
			}
		}
		else // There are still some segments left to follow, move to the next
		{
			OnGoalSegmentReached(m_goal, next);
			m_goal = next;
		}
	}

	return true;
}

const BotPathSegment* CMeshNavigator::CheckSkipPath(CBaseBot* bot, const BotPathSegment* from) const
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::CheckSkipPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto mover = bot->GetMovementInterface();

	const BotPathSegment* skip = nullptr;

	if (m_skipAheadDistance > 0.0f)
	{
		skip = from;
		const Vector origin = bot->GetAbsOrigin();
		const float squared_range = m_skipAheadDistance * m_skipAheadDistance;

		while (skip != nullptr && skip->type == AIPath::SegmentType::SEGMENT_GROUND)
		{
			const float range = (skip->goal - origin).LengthSqr();

			if (range < squared_range)
			{
				auto next = GetNextSegment(skip);

				if (next == nullptr || next->type != AIPath::SegmentType::SEGMENT_GROUND)
				{
					break; // only skip ground segments
				}

				if (next->goal.z > origin.z + mover->GetStepHeight())
				{
					break; // going up a hill/stairs, don't skip
				}

				if (from->area->HasAttributes(NAV_MESH_PRECISE) || next->area->HasAttributes(NAV_MESH_PRECISE))
				{
					break; // don't skip precise areas
				}

				if (!from->area->HasAttributes(NAV_MESH_CROUCH) && next->area->HasAttributes(NAV_MESH_CROUCH))
				{
					break; // don't skip when entering crouch areas
				}

				if (from->area->HasAttributes(NAV_MESH_CROUCH) && !next->area->HasAttributes(NAV_MESH_CROUCH))
				{
					break; // and when exiting crouch areas
				}

				if (!mover->NavigatorAllowSkip(next->area))
				{
					break; // movement interface disallows skipping the next segment area
				}

				if (mover->IsPotentiallyTraversable(origin, next->goal, nullptr, false) && 
					mover->HasPotentialGap(origin, next->goal, nullptr) == false)
				{
					// only skip a segment if the bot is able to move directly to it from it's current position
					// and there isn't any holes on the ground

					if (bot->IsDebugging(BOTDEBUG_PATH))
					{
						NDebugOverlay::Text(next->goal + Vector(0.0f, 0.0f, 8.0f), "Segment Skipped!", false, 0.5f);
						NDebugOverlay::Sphere(next->goal, 6.0f, 0, 230, 255, true, 0.5f);
					}

					skip = next;
				}
				else
				{

					break; // unreachable, just keep following the path
				}
			}
			else
			{
				break; // max skip distance reached
			}
		}

		if (skip == from) // no segment to skip, return NULL
		{
			return nullptr;
		}
	}

	return skip;
}

bool CMeshNavigator::HandleWaterMove(CBaseBot* bot, Vector& goalPos, const BotPathSegment* seg)
{
	if (bot->GetWaterLevel() >= static_cast<int>(entityprops::WaterLevel::WL_Waist))
	{
		const Vector offset(0.0f, 0.0f, bot->GetMovementInterface()->GetStepHeight() * 0.5f);

		if (trace::isinwater(seg->goal + offset))
		{
			bot->GetMovementInterface()->DoWaterMove(seg->goal, false, IMovement::MOVEWEIGHT_NAVIGATOR);
		}
		else
		{
			bot->GetMovementInterface()->DoWaterMove(seg->goal, true, IMovement::MOVEWEIGHT_NAVIGATOR);
		}

		return true;
	}

	return false;
}

bool CMeshNavigator::CheckForObstacles(CBaseBot* bot, const BotPathSegment* goal)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::CheckForObstacles", "NavBot");
#endif // EXT_VPROF_ENABLED
	IMovement* mover = bot->GetMovementInterface();
	Vector origin = bot->GetAbsOrigin();
	Vector forward = (goal->goal - origin);
	const bool isDebugging = bot->IsDebugging(BOTDEBUG_PATH);
	const bool isCrouched = mover->IsCompletelyCrouched();
	forward.NormalizeInPlace();
	const float xysize = mover->GetHullWidth() * 0.5f;
	const float maxszsize = isCrouched ? mover->GetCrouchedHullHeight() - 2.0f : mover->GetStandingHullHeight() - 4.0f;
	const float minszsize = mover->GetStepHeight() + 0.5f;
	trace_t tr;
	CMovementObstacleFilter filter{ bot };
	Vector mins{ -xysize, -xysize, minszsize };
	Vector maxs{ xysize, xysize, maxszsize };
	Vector end = origin + (forward * (mover->GetHullWidth() * 1.5f));
	const unsigned int mask = mover->GetMovementTraceMask();

	EXT_ASSERT(maxs.z >= 1.0f, "Bad Maxs Z value!");

	// check if there is a potential obstacle ahead
	trace::hull(origin, end, mins, maxs, mask, &filter, tr);

	// trace collided with something
	if (tr.fraction < 1.0f)
	{
		CBaseEntity* obstacle = tr.m_pEnt;

		if (!obstacle)
		{
			return false;
		}

		if (isDebugging)
		{
			NDebugOverlay::SweptBox(origin, end, mins, maxs, vec3_angle, 255, 0, 0, 127, sm_navbot_path_obstacle_scan.GetFloat());
		}

		const bool isWorld = tr.DidHitWorld();
		
		if (isDebugging && !isWorld)
		{
			NDebugOverlay::Line(origin, tr.endpos, 255, 0, 0, true, sm_navbot_path_obstacle_scan.GetFloat());
			NDebugOverlay::Text(tr.endpos, "PATH OBSTACLE", true, sm_navbot_path_obstacle_scan.GetFloat());
			NDebugOverlay::EntityBounds(obstacle, 255, 255, 0, 75, sm_navbot_path_obstacle_scan.GetFloat());
		}

#ifndef NO_SOURCEPAWN_API
		if (extmanager->SMAPI_OnNavBotObstacleOnPath(bot, obstacle, isWorld, goal->goal))
		{
			return false;
		}
#endif // !NO_SOURCEPAWN_API

		mover->PreObstacleOnPath(obstacle, isWorld, goal->goal);

		if (!isWorld)
		{
			// can we break it?
			if (bot->IsAbleToBreak(obstacle) && ShouldBreakObstacles(bot))
			{
				if (!GamedataConstants::ShouldAlwaysBreak(obstacle))
				{
					CBaseEntity* last = GetLastPathObstacle();

					if (last != obstacle)
					{
						SetLastPathObstacle(obstacle);
						SetAvoidingEntity(obstacle); // try to walk around it
						m_sameObstacleTimer.Start(); // restart the timer

						if (isDebugging)
						{
							bot->DebugPrintToConsole(255, 255, 0, "%s BREAKABLE OBSTACLE ON PATH! %s \n",
								bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(obstacle));
						}

						// tell mover about it, maybe we can jump over it
						mover->ObstacleOnPath(obstacle, goal->goal);
						return false;
					}

					// wait a bit before breaking stuff
					if (m_sameObstacleTimer.IsLessThen(extmanager->GetMod()->GetModSettings()->GetPathBreakObstacleTime()))
					{
						mover->ObstacleOnPath(obstacle, goal->goal);
						return false;
					}
				}

				mover->BreakObstacle(obstacle);
				return true;
			}

			if (!IsUseEntityInCooldown() && !IsUsingEntity())
			{
				CBaseEntity* useTarget = nullptr;

				if (mover->IsUseableObstacle(obstacle, &useTarget))
				{
					if (!useTarget) { useTarget = obstacle; }

					if (isDebugging)
					{
						bot->DebugPrintToConsole(62, 255, 62, "%s USEABLE OBSTACLE ON PATH! %s\n",
							bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(obstacle));
					}

					UseEntity(bot, useTarget);
					return false;
				}
			}
		}
	}

	return false;
}

void CMeshNavigator::UseEntity(CBaseBot* bot, CBaseEntity* entity, const float time)
{
	if (!m_useEntityCooldown.IsElapsed()) { return; }

	m_useEntityTimer.Start(time);
	m_useTarget = entity;
	Vector origin = bot->GetAbsOrigin();
	Vector eyepos = bot->GetEyeOrigin();
	UtilHelpers::math::CalcClosestPointOfEntity(entity, origin, m_useEntityMoveTo);
	// experimental
	UtilHelpers::math::CalcClosestPointOfEntity(entity, eyepos, m_useEntityAimAt);
	ClassifyUseEntity(entity);

	if (bot->IsDebugging(BOTDEBUG_PATH))
	{
		bot->DebugPrintToConsole(255, 255, 0, "%s NAVIGATOR: USING ENTITY %s \n",
			bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(entity));
		NDebugOverlay::EntityBounds(entity, 255, 255, 0, 64, 2.0f);
	}
}

void CMeshNavigator::UpdateUseEntity(CBaseBot* bot, Vector& moveGoal)
{
	IMovement* mover = bot->GetMovementInterface();
	moveGoal = m_useEntityMoveTo;
	const float range = (bot->GetEyeOrigin() - m_useEntityAimAt).Length();

	if (range < CBaseExtPlayer::PLAYER_USE_RADIUS)
	{
		IPlayerController* input = bot->GetControlInterface();

		input->AimAt(m_useEntityAimAt, IPlayerController::LOOK_USE, 1.0f, "Looking at useable obstacle on my path!");

		if (input->IsAimOnTarget())
		{
			input->PressUseButton();
			StopUsingEntity();
			StartUseEntityCooldown(2.0f);

			if (IsUseEntityADoor())
			{
				constexpr float DOOR_BACKOFF_DIST = 96.0f;
				constexpr float DOOR_DODGE_TIME = 0.9f;
				Vector origin = bot->GetAbsOrigin();
				Vector to = UtilHelpers::math::BuildDirectionVectorIgnoreZ(origin, m_useEntityMoveTo);
				Vector pos = (m_useEntityMoveTo - (to * DOOR_BACKOFF_DIST));
				Vector ground = trace::getground(pos);
				
				if (std::abs(origin.z - ground.z) < mover->GetMaxJumpHeight())
				{
					// The door might open towards the bot, dodge it.
					DodgeTo(ground, DOOR_DODGE_TIME);
				}
			}
		}
	}
}

bool CMeshNavigator::IsTeleportPossible(CBaseBot* bot, const BotPathSegment* segment) const
{
	if (!sdkcalls->IsTeleportAvailable())
	{
		return false;
	}

	const Vector& mins = bot->GetCollideable()->OBBMins();
	const Vector& maxs = bot->GetCollideable()->OBBMaxs();
	Vector pos = segment->goal;
	pos.z += std::ceil(bot->GetMovementInterface()->GetStepHeight() * 0.25f);

	trace::CTraceFilterNoNPCsOrPlayers filter( bot->GetEntity(), COLLISION_GROUP_PLAYER );
	trace_t tr;
	trace::hull(pos, pos, mins, maxs, MASK_PLAYERSOLID, &filter, tr);

	if (tr.startsolid || tr.fraction < 1.0f)
	{
		if (bot->IsDebugging(BOTDEBUG_PATH))
		{
			bot->DebugPrintToConsole(255, 0, 0, "%s NAVIGATOR FAILED TO TELEPORT BOT: DESTINATION IS OBSTRUCTED! %s \n",
				bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(tr.m_pEnt));
			NDebugOverlay::SweptBox(pos, pos, mins, maxs, vec3_angle, 255, 0, 0, 127, 5.0f);
		}

		return false;
	}

	return true;
}

void CMeshNavigator::TeleportToSegment(CBaseBot* bot, const BotPathSegment* segment) const
{
	Vector pos = segment->goal;
	pos.z += std::ceil(bot->GetMovementInterface()->GetStepHeight() * 0.25f);

	Vector to = UtilHelpers::math::BuildDirectionVector(bot->GetEyeOrigin(), segment->goal);
	QAngle angles;
	VectorAngles(to, angles);
	Vector zero(0.0f, 0.0f, 0.0f);

	sdkcalls->CBaseEntity_Teleport(bot->GetEntity(), &pos, &angles, &zero);

	if (bot->IsDebugging(BOTDEBUG_PATH))
	{
		bot->DebugPrintToConsole(255, 255, 0, "%s TELEPORTED TO SEGMENT AT <%s> \n", bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatVector(pos));
	}
}

bool CMeshNavigator::ShouldBreakObstacles(CBaseBot* bot)
{
	if (!sm_navbot_path_break_enemy_visible.GetBool())
	{
		const ICombat::CombatData& cd = bot->GetCombatInterface()->GetCachedCombatData();
		// only break obstacles if there is no visible enemy, or the enemy LOF is obstructed
		return !cd.is_visible || !cd.can_fire;
	}

	return true;
}

bool CMeshNavigator::UpdateDodging(CBaseBot* bot)
{
	if (m_isDodging)
	{
		if (m_dodgeTimer.IsElapsed())
		{
			m_isDodging = false;
			return false;
		}

		bot->GetMovementInterface()->MoveTowards(m_dodgeGoal, IMovement::MOVEWEIGHT_NAVIGATOR * 2);
		return true;
	}

	return false;
}

void CMeshNavigator::ClassifyUseEntity(CBaseEntity* entity)
{
	// reset vars first
	m_isUsingADoor = false;

	if (entprops->HasEntProp(entity, Prop_Data, "m_bDoorGroup") || entprops->HasEntProp(entity, Prop_Data, "m_eDoorState"))
	{
		m_isUsingADoor = true;
	}
}

bool CMeshNavigator::Climbing(CBaseBot* bot, const BotPathSegment* segment, const Vector& forward, const Vector& right, const float goalRange)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::Climbing", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto mover = bot->GetMovementInterface();
	auto input = bot->GetControlInterface();
	auto myarea = bot->GetLastKnownNavArea();
	Vector origin = bot->GetAbsOrigin();
	const bool debug = sm_navbot_path_debug_climbing.GetBool();

	if (!mover->IsAbleToClimb())
	{
		return false;
	}

	if (mover->IsOnLadder())
	{
		return false; // Don't bother with climbing when using ladders
	}

	if (myarea && myarea->HasAttributes(NAV_MESH_NO_JUMP))
	{
		return false; // Don't try to climb on NO_JUMP areas.
	}

	Vector climbDir = forward;
	climbDir.z = 0.0f;
	climbDir.NormalizeInPlace();

	const float ledgeLookAheadDist = mover->GetHullWidth() - 1.0f;

	if (mover->IsClimbingOrJumping() || mover->IsAscendingOrDescendingLadder() || !mover->IsOnGround())
	{
		return false;
	}

	if (m_goal == nullptr)
	{
		return false;
	}

#if 0
	float rangeToGoal = (origin - m_goal->goal).Length();

	if (rangeToGoal - (mover->GetHullWidth() * 0.5f) > GetGoalTolerance())
	{
		return false;
	}
#endif

	if (TheNavMesh->IsAuthoritative())
	{
		// Authorative nav mesh can be trusted for climbing

#if 0
		/* For normal jumps and double jumps, wait until the bot is aligned before jumping */
		if (m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_UP || m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP)
		{
			// t = cos(deg2rad(X)) where X is a degree in angle
			constexpr float tolerance = 0.5f; // 60 degrees tolerance

			if (bot->GetAbsVelocity().Length() >= 100.0f && !bot->IsMovingTowards2D(m_goal->goal, tolerance))
			{
#ifdef EXT_DEBUG
				if (sm_navbot_path_debug_goal.GetInt() > 2)
				{
					META_CONPRINTF("%s CLIMB REJECTED! NOT ALIGNED! RANGE: %g\n",
						bot->GetDebugIdentifier(), rangeToGoal);
				}
#endif // EXT_DEBUG

				return false;
			}
		}
#endif

		if (m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_UP)
		{
			auto seg = GetNextSegment(m_goal);

			if (seg != nullptr)
			{
				Vector nearClimb;
				seg->area->GetClosestPointOnArea(origin, &nearClimb);
				climbDir = nearClimb - origin;
				climbDir.z = 0.0f;
				climbDir.NormalizeInPlace();

				if (mover->ClimbUpToLedge(nearClimb, climbDir, nullptr))
					return true;
			}
		}
		else if (m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP)
		{
			auto seg = GetNextSegment(m_goal);

			if (seg != nullptr)
			{
				Vector nearClimb;
				seg->area->GetClosestPointOnArea(origin, &nearClimb);
				climbDir = nearClimb - origin;
				climbDir.z = 0.0f;
				climbDir.NormalizeInPlace();

				if (mover->DoubleJumpToLedge(nearClimb, climbDir, nullptr))
					return true;
			}
		}
		else if (m_goal->type == AIPath::SegmentType::SEGMENT_BLAST_JUMP)
		{
			auto seg = GetNextSegment(m_goal);

			if (seg != nullptr)
			{
				Vector nearClimb = seg->goal;
				climbDir = nearClimb - origin;
				climbDir.z = 0.0f;
				climbDir.NormalizeInPlace();
				mover->BlastJumpTo(m_goal->goal, seg->goal, climbDir);
				return true;
			}
		}

		return false;
	}

	float heightDelta = -1.0f;
	const float tolerance = mover->GetCrouchedHullHeight();

	if (m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_UP)
	{
		auto after = GetNextSegment(m_goal);

		if (after)
		{
			Vector nearClimb;
			after->area->GetClosestPointOnArea(origin, &nearClimb);

			climbDir = nearClimb - origin;
			heightDelta = climbDir.z;
			climbDir.z = 0.0f;
			climbDir.NormalizeInPlace();
		}
	}

	// don't try to climb on stairs
	if (m_goal->area->HasAttributes(NAV_MESH_STAIRS) || (myarea && myarea->HasAttributes(NAV_MESH_STAIRS)))
	{
		return false;
	}

	// get the segment before our current goal (the one we just passed)
	auto current = GetPriorSegment(m_goal);

	if (current == nullptr)
	{
		return false;
	}

	Vector toGoal = m_goal->goal - origin;
	toGoal.NormalizeInPlace();

	if (toGoal.z < mover->GetTraversableSlopeLimit() && m_goal->type != AIPath::SegmentType::SEGMENT_CLIMB_UP &&
		mover->IsPotentiallyTraversable(origin, origin * ledgeLookAheadDist * toGoal, nullptr, true))
	{
		return false;
	}

	constexpr auto CLIMB_LOOK_AHEAD_RANGE = 150.0f;
	bool isPlannedClimb = false; // true if the path itself wants us to climb
	float plannedClimbZ = 0.0f;

	for (auto segment = current; segment != nullptr; segment = GetNextSegment(segment))
	{
		if (segment != current && (segment->goal - origin).AsVector2D().IsLengthGreaterThan(CLIMB_LOOK_AHEAD_RANGE))
		{
			break;
		}

		if (segment->type == AIPath::SegmentType::SEGMENT_CLIMB_UP)
		{
			isPlannedClimb = true;
			auto next = GetNextSegment(current);
			
			if (next)
			{
				plannedClimbZ = next->goal.z;
			}
			break;
		}
	}

	auto mask = mover->GetMovementTraceMask();
	trace_t result;
	CMovementTraverseFilter filter(bot, mover, true);

	const float hullWidth = mover->GetHullWidth();
	const float halfWidth = hullWidth * 0.5f;
	const float minHullHeight = mover->GetCrouchedHullHeight();
	const float minLedgeHeight = mover->GetStepHeight() + 0.1f;

	Vector skipStepHeightHullMin(-halfWidth, -halfWidth, minLedgeHeight);
	Vector skipStepHeightHullMax(halfWidth, halfWidth, minHullHeight + 0.1f);
	float ceilingFraction = 0.0f;

	Vector feet = origin;
	Vector ceiling(feet + Vector(0.0f, 0.0f, mover->GetMaxJumpHeight()));

	trace::hull(feet, ceiling, skipStepHeightHullMin, skipStepHeightHullMax, mask, &filter, result);

	ceilingFraction = result.fraction;

	bool backupTraceUsed = false;
	if (ceilingFraction < 1.0f || result.startsolid)
	{
		trace_t backupresult;
		const float backupDist = hullWidth * 0.25f;
		Vector backupFeet(feet - climbDir * backupDist);
		Vector backupCeiling(backupFeet + Vector(0, 0, mover->GetMaxJumpHeight()));

		trace::hull(backupFeet, backupCeiling, skipStepHeightHullMin, skipStepHeightHullMax, mask, &filter, backupresult);

		if (backupresult.startsolid == false && backupresult.fraction > ceilingFraction)
		{
			result = backupresult;
			ceilingFraction = result.fraction;
			feet = backupFeet;
			ceiling = backupCeiling;
			backupTraceUsed = true;
		}
	}

	float maxLedgeHeight = ceilingFraction * mover->GetMaxJumpHeight();

	if (maxLedgeHeight <= mover->GetStepHeight())
	{
		return false;
	}

	Vector climbHullMax(halfWidth, halfWidth, maxLedgeHeight);

	Vector ledgePos = feet;

	trace::hull(feet, feet + climbDir * ledgeLookAheadDist, skipStepHeightHullMin, climbHullMax, mask, &filter, result);

	if (bot->IsDebugging(BOTDEBUG_PATH) && debug)
	{
		NDebugOverlay::SweptBox(feet, feet + climbDir * ledgeLookAheadDist, skipStepHeightHullMin, climbHullMax, vec3_angle, 255, 100, 0, 255, 0.2f);
	}

	bool wasPotentialLedgeFound = result.DidHit() && !result.startsolid;

	if (wasPotentialLedgeFound)
	{
		if (bot->IsDebugging(BOTDEBUG_PATH) && debug)
		{
			NDebugOverlay::SweptBox(feet, feet + climbDir * ledgeLookAheadDist, skipStepHeightHullMin, climbHullMax, vec3_angle, 255, 100, 0, 255, 0.2f);
		}

		// what are we climbing over?
		CBaseEntity* hitentity = result.m_pEnt;
		int entindex = gamehelpers->EntityToBCompatRef(hitentity);
		edict_t* obstacle = gamehelpers->EdictOfIndex(entindex);

		if (!result.DidHitNonWorldEntity() || mover->IsAbleToClimbOntoEntity(obstacle))
		{

			// the low hull sweep hit an obstacle - note how 'far in' this is
			float ledgeFrontWallDepth = ledgeLookAheadDist * result.fraction;

			float minLedgeDepth = mover->GetHullWidth() / 2.0f;
			if (m_goal->type == AIPath::SegmentType::SEGMENT_CLIMB_UP)
			{
				// Climbing up to a narrow nav area indicates a narrow ledge.  We need to reduce our minLedgeDepth
				// here or our path will say we should climb but we'll forever fail to find a wide enough ledge.
				auto afterClimb = GetNextSegment(m_goal);
				if (afterClimb && afterClimb->area)
				{
					Vector depthVector = climbDir * minLedgeDepth;
					depthVector.z = 0;
					if (fabsf(depthVector.x) > afterClimb->area->GetSizeX())
					{
						depthVector.x = (depthVector.x > 0) ? afterClimb->area->GetSizeX() : -afterClimb->area->GetSizeX();
					}
					if (fabsf(depthVector.y) > afterClimb->area->GetSizeY())
					{
						depthVector.y = (depthVector.y > 0) ? afterClimb->area->GetSizeY() : -afterClimb->area->GetSizeY();
					}

					float areaDepth = depthVector.NormalizeInPlace();
					minLedgeDepth = std::min(minLedgeDepth, areaDepth);
				}
			}

			float ledgeHeight = minLedgeHeight;
			const float ledgeHeightIncrement = mover->GetStepHeight() / 2.0f;
			bool foundWall = false;
			bool foundLedge = false;
			float ledgeTopLookAheadRange = ledgeLookAheadDist;
			Vector climbHullMin(-halfWidth, -halfWidth, 0.0f);
			Vector climbHullMax(halfWidth, halfWidth, minHullHeight);
			// Vector wallPos;
			float wallDepth = 0.0f;

			bool isLastIteration = false;
			while (true)
			{

				trace::hull(feet + Vector(0.0f, 0.0f, ledgeHeight), feet + Vector(0.0f, 0.0f, ledgeHeight) + climbDir * ledgeTopLookAheadRange,
					climbHullMin, climbHullMax, mask, &filter, result);

				float traceDepth = ledgeTopLookAheadRange * result.fraction;

				if (!result.startsolid)
				{
					if (foundWall)
					{
						if ((traceDepth - ledgeFrontWallDepth) > minLedgeDepth)
						{
							bool isUsable = true;
							ledgePos = result.endpos;

							trace::hull(ledgePos, ledgePos + Vector(0, 0, -ledgeHeightIncrement), climbHullMin, climbHullMax, mask, &filter, result);

							ledgePos = result.endpos;

							constexpr auto MinGroundNormal = 0.7f;
							if (result.allsolid || !result.DidHit() || result.plane.normal.z < MinGroundNormal)
							{
								isUsable = false; // to steep for players to climb
							}
							else
							{
								if (heightDelta > 0.0f)
								{
									// if we're climbing to a specific ledge via a CLIMB_UP link, only climb to that ledge.
									// Do this only for the world (which includes static props) so we can still opportunistically
									// climb up onto breakable railings and physics props.
									if (result.DidHitWorld())
									{
										float potentialLedgeHeight = result.endpos.z - feet.z;
										if (fabsf(potentialLedgeHeight - heightDelta) > tolerance)
										{
											isUsable = false;
										}
									}
								}
							}

							if (isUsable)
							{
								Vector validLedgePos = ledgePos;
								constexpr auto edgeTolerance = 4.0f;
								const float maxBackUp = hullWidth;
								float backUpSoFar = edgeTolerance;
								Vector testPos = ledgePos;

								while (backUpSoFar < maxBackUp)
								{
									testPos -= edgeTolerance * climbDir;
									backUpSoFar += edgeTolerance;

									trace::hull(testPos, Vector(0.0f, 0.0f, -ledgeHeightIncrement), climbHullMin, climbHullMax, mask, &filter, result);

									if (bot->IsDebugging(BOTDEBUG_PATH) && debug)
									{
										NDebugOverlay::SweptBox(testPos, testPos + Vector(0, 0, -mover->GetStepHeight()),
											climbHullMin, climbHullMax, vec3_angle, 255, 0, 0, 255, 5.0f);
									}

									if (result.DidHit() && result.plane.normal.z >= MinGroundNormal)
									{
										ledgePos = result.endpos;
									}
									else
									{
										break;
									}
								}

								ledgePos += climbDir * halfWidth;
								Vector climbHullMinStep(climbHullMin);

								trace::hull(validLedgePos, ledgePos, climbHullMinStep, climbHullMax, mask, &filter, result);

								ledgePos = result.endpos;

								// now that we have a ledge position, trace to find the actual ground
								trace::hull(ledgePos + Vector(0.0f, 0.0f, mover->GetStepHeight()), ledgePos, climbHullMin, climbHullMax, mask, &filter, result);

								if (!result.startsolid)
								{
									ledgePos = result.endpos;
								}
							}

							if (isUsable)
							{
								// found a usable ledge here
								foundLedge = true;
								break;
							}
						}
					}
					else if (result.DidHit())
					{
						foundWall = true;
						wallDepth = traceDepth;

						// make sure the subsequent traces are at least minLedgeDepth deeper than
						// the wall we just found, or all ledge checks will fail
						float minTraceDepth = traceDepth + minLedgeDepth + 0.1f;

						if (ledgeTopLookAheadRange < minTraceDepth)
						{
							ledgeTopLookAheadRange = minTraceDepth;
						}
					}
					else if (ledgeHeight > mover->GetCrouchedHullHeight() && !isPlannedClimb)
					{
						break;
					}
				}

				ledgeHeight += ledgeHeightIncrement;

				if (ledgeHeight >= maxLedgeHeight)
				{
					if (isLastIteration)
					{
						break;
					}

					isLastIteration = true; // exit the inf loop
					ledgeHeight = maxLedgeHeight;
				}
			}

			if (foundLedge)
			{
				if (!mover->ClimbUpToLedge(ledgePos, climbDir, UtilHelpers::EdictToBaseEntity(obstacle)))
				{
					return false;
				}

				return true;
			}
		}
	}

	return false;
}

bool CMeshNavigator::JumpOverGaps(CBaseBot* bot, const BotPathSegment* segment, const Vector& forward, const Vector& right, const float goalRange)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::JumpOverGaps", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto mover = bot->GetMovementInterface();
	auto input = bot->GetControlInterface();

	if (!mover->IsAbleToJumpAcrossGap())
	{
		return false;
	}

	if (mover->IsClimbingOrJumping() || mover->IsAscendingOrDescendingLadder() || !mover->IsOnGround())
	{
		return false;
	}

	if (m_goal == nullptr)
	{
		return false;
	}

	// trace_t result;
	// CMovementTraverseFilter filter(bot, mover, true);

	const float hullWidth = mover->GetHullWidth();

	auto current = GetPriorSegment(m_goal);
	if (current == nullptr)
	{
		return false;
	}

	const float minGapJumpRange = 2.0f * hullWidth;

	const BotPathSegment* gap = nullptr;

	if (current->type == AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP)
	{
		gap = current;
	}
	else
	{
		float searchRange = goalRange;

		for (auto seg = m_goal; seg != nullptr; seg = GetNextSegment(seg))
		{
			if (searchRange > minGapJumpRange)
			{
				break;
			}

			if (seg->type == AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP)
			{
				gap = seg;
				break;
			}

			searchRange += seg->length;
		}
	}

	if (gap != nullptr)
	{

		const float halfWidth = hullWidth / 2.0f;

		if (mover->IsGap(bot->GetAbsOrigin() + halfWidth * gap->forward, gap->forward))
		{
			// there is a gap to jump over
			auto landing = GetNextSegment(gap);
			if (landing != nullptr)
			{
				mover->JumpAcrossGap(landing->goal, landing->forward);

				// if we're jumping over this gap, make sure our goal is the landing so we aim for it
				m_goal = landing;
				
				if (bot->IsDebugging(BOTDEBUG_PATH))
				{
					NDebugOverlay::Cross3D(m_goal->goal, 5.0f, 0, 255, 255, true, 5.0f);
					bot->DebugPrintToConsole(0, 255, 255, "%s [CMeshNavigator] JUMPING OVER GAP \n", bot->GetDebugIdentifier());
				}

				return true;
			}
		}
	}

	return false;
}

Vector CMeshNavigator::Avoid(CBaseBot* bot, const Vector& goalPos, const Vector& forward, const Vector& left)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::Avoid", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (!m_avoidTimer.IsElapsed())
	{
		return goalPos;
	}

	// don't check too frequently unless we hit something
	constexpr auto avoidInterval = 0.5f;
	m_avoidTimer.Start(avoidInterval);

	IMovement* mover = bot->GetMovementInterface();

	if (mover->IsClimbingOrJumping() || !mover->IsOnGround())
	{
		return goalPos;
	}

	//
	// Check for potential blockers along our path and wait if we're blocked
	//
	const Vector botorigin = bot->GetAbsOrigin();
	CBaseEntity* blocker = FindBlocker(bot);
	if (blocker != nullptr)
	{
		// wait for some time
		m_waitTimer.Start(avoidInterval * randomgen->GetRandomReal<float>(1.0f, 2.0f));
		m_blocker = blocker;

		return botorigin;
	}

	// don't avoid in precise navigation areas
	CNavArea* area = bot->GetLastKnownNavArea();
	if (area != nullptr && (area->GetAttributes() & NAV_MESH_PRECISE) != 0)
	{
		return goalPos;
	}

	// don't avoid if the goal nav area needs precise navigation
	if (m_goal && (m_goal->area->GetAttributes() & NAV_MESH_PRECISE) != 0)
	{
		return goalPos;
	}

	m_didAvoidCheck = true;

	trace_t result;
	CMovementTraverseFilter movementfilter(bot, mover, false);
	movementfilter.SetAvoidEntity(GetAvoidingEntity());
	unsigned int mask = mover->GetMovementTraceMask();
	const float size = mover->GetHullWidth() / 4.0f;
	const float stepHeight = mover->IsCompletelyCrouched() ? mover->GetStepHeight() : (mover->GetStepHeight() * 0.5f);
	const float offset = size + 2.0f;
	float range = mover->GetAvoidDistance();
	range *= bot->GetModelScale();

	Vector hullMin = Vector(-size, -size, stepHeight + 0.1f);
	Vector hullMax = Vector(size, size, mover->GetCrouchedHullHeight());
	CBaseEntity* door = nullptr;
	CBaseEntity* leftEnt = nullptr;
	CBaseEntity* rightEnt = nullptr;

	// check left side
	Vector leftFrom = bot->GetAbsOrigin() + offset * left;
	Vector leftTo = leftFrom + range * forward;

	m_avoidIsLeftClear = true;
	m_avoidIsRightClear = true;
	float leftAvoid = 0.0f;

	// going up a stairs/hill
	if (goalPos.z >= botorigin.z + mover->GetStepHeight() + 0.1f)
	{
		// adjust the lower trace bounds so it doesn't collide with the hill
		hullMin.z = hullMax.z - 12.0f;
	}

	trace::hull(leftFrom, leftTo, hullMin, hullMax, mask, &movementfilter, result);

	if (result.fraction < 1.0f || result.startsolid)
	{
		// emulate being against a wall
		if (result.startsolid)
		{
			result.fraction = 0.0f;
		}

		leftAvoid = std::clamp(1.0f - result.fraction, 0.0f, 1.0f);

		m_avoidIsLeftClear = false;

		// track any doors we need to avoid
		if (result.DidHitNonWorldEntity())
		{
			// TO-DO: might also be interesting to add func_door_rotating to here
			if (UtilHelpers::FClassnameIs(result.m_pEnt, "prop_door*"))
			{
				door = result.m_pEnt;
			}
		}

		leftEnt = result.m_pEnt;
	}

	// check right side
	Vector rightFrom = bot->GetAbsOrigin() - offset * left;
	Vector rightTo = rightFrom + range * forward;

	float rightAvoid = 0.0f;

	trace::hull(rightFrom, rightTo, hullMin, hullMax, mask, &movementfilter, result);

	if (result.fraction < 1.0f || result.startsolid)
	{
		// emulate being against a wall
		if (result.startsolid)
		{
			result.fraction = 0.0f;
		}

		rightAvoid = std::clamp(1.0f - result.fraction, 0.0f, 1.0f);

		m_avoidIsRightClear = false;

		if (result.DidHitNonWorldEntity())
		{
			if (UtilHelpers::FClassnameIs(result.m_pEnt, "prop_door*"))
			{
				door = result.m_pEnt;
			}
		}

		rightEnt = result.m_pEnt;
	}

	Vector adjustedGoal = goalPos;

	m_avoidLeftEntity = leftEnt;
	m_avoidRightEntity = rightEnt;

	// avoid doors directly in our way
	if (door != nullptr && !m_avoidIsLeftClear && !m_avoidIsRightClear)
	{
		auto doorent = entities::HBaseEntity(door);

		Vector forward, right, up;
		AngleVectors(doorent.GetAbsAngles(), &forward, &right, &up);

		constexpr float doorWidth = 100.0f;
		Vector doorEdge = doorent.GetAbsOrigin() - doorWidth * right;

		adjustedGoal.x = doorEdge.x;
		adjustedGoal.y = doorEdge.y;

		m_avoidTimer.Invalidate();
	}
	else if (!m_avoidIsLeftClear || !m_avoidIsRightClear)
	{
		float avoidResult = 0.0f;
		if (m_avoidIsLeftClear)
		{
			avoidResult = -rightAvoid;
			m_avoidObstacle = rightEnt;
		}
		else if (m_avoidIsRightClear)
		{
			avoidResult = leftAvoid;
			m_avoidObstacle = leftEnt;
		}
		else
		{
			// both left and right are blocked, avoid nearest
			constexpr float equalTolerance = 0.01f;
			if (std::abs(rightAvoid - leftAvoid) < equalTolerance)
			{
				m_avoidObstacle = leftEnt;
				return adjustedGoal;
			}
			if (rightAvoid > leftAvoid)
			{
				avoidResult = -rightAvoid;
				m_avoidObstacle = rightEnt;
			}
			else
			{
				avoidResult = leftAvoid;
				m_avoidObstacle = leftEnt;
			}
		}

		// adjust goal to avoid obstacle
		Vector avoidDir = 0.5f * forward - left * avoidResult;
		avoidDir.NormalizeInPlace();

		adjustedGoal = bot->GetAbsOrigin() + 100.0f * avoidDir;

		// do avoid check again next frame
		m_avoidTimer.Invalidate();
	}

	// If the bot did not hit a door and the blocking entity is the same for both left and right, notify movement
	if (door == nullptr && !m_avoidIsLeftClear && !m_avoidIsRightClear && leftEnt == rightEnt)
	{
		mover->ObstacleOnPath(leftEnt, goalPos);
	}

	if (bot->IsDebugging(BOTDEBUG_PATH))
	{
		if (m_avoidIsLeftClear)
			NDebugOverlay::SweptBox(leftFrom, leftTo, hullMin, hullMax, vec3_angle, 0, 255, 0, 255, 0.2f);
		else
			NDebugOverlay::SweptBox(leftFrom, leftTo, hullMin, hullMax, vec3_angle, 255, 0, 0, 255, 0.2f);

		if (m_avoidIsRightClear)
			NDebugOverlay::SweptBox(rightFrom, rightTo, hullMin, hullMax, vec3_angle, 0, 255, 0, 255, 0.2f);
		else
			NDebugOverlay::SweptBox(rightFrom, rightTo, hullMin, hullMax, vec3_angle, 255, 0, 0, 255, 0.2f);
	}

	return adjustedGoal;
}

CBaseEntity* CMeshNavigator::FindBlocker(CBaseBot* bot)
{
	auto behavior = bot->GetBehaviorInterface();

	// check if the bot cares about blockers
	if (behavior->IsBlocker(bot, nullptr, true) != ANSWER_YES)
		return nullptr;

	auto mover = bot->GetMovementInterface();

	trace_t result;
	CTraceFilterOnlyActors filter(bot->GetEntity(), COLLISION_GROUP_NONE);

	const float size = mover->GetHullWidth() / 4.0f;
	Vector mins(-size, -size, mover->GetStepHeight());
	Vector maxs(-size, -size, mover->GetCrouchedHullHeight());
	Vector from = bot->GetAbsOrigin();
	float range = 0.0f;
	auto mask = mover->GetMovementTraceMask();

	// maximum distance to look for blockers
	constexpr auto LOOK_FOR_BLOCKERS_AHEAD_MAX = 750.0f;

	MoveCursorToClosestPosition(bot->GetAbsOrigin());

	for (auto segment = GetCursorData().segment; segment != nullptr && range < LOOK_FOR_BLOCKERS_AHEAD_MAX; segment = GetNextSegment(segment))
	{
		Vector traceforward = segment->goal - from;
		float traceRange = traceforward.NormalizeInPlace();

		const float minTraceRange = mover->GetHullWidth() * 2.0f;

		if (traceRange < minTraceRange)
		{
			traceRange = minTraceRange;
		}

		trace::hull(from, from + traceRange * traceforward, mins, maxs, mask, &filter, result);

		if (result.DidHitNonWorldEntity())
		{
			auto hitent = entities::HBaseEntity(result.m_pEnt);
			Vector toBlocker = hitent.GetAbsOrigin() - bot->GetAbsOrigin();
			Vector alongPath = segment->goal - from;
			alongPath.z = 0.0f;

			if (DotProduct(toBlocker, alongPath) > 0.0f)
			{
				if (behavior->IsBlocker(bot, result.m_pEnt) == ANSWER_YES)
				{
					return result.m_pEnt; // found a blocker the bot cares about
				}
			}
		}

		from = segment->goal;
		range += segment->length;
	}

	return nullptr;
}

bool CMeshNavigator::OffMeshLinksUpdate(CBaseBot* bot)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::OffMeshLinksUpdate", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (!m_goal)
	{
		return false;
	}

	switch (m_goal->type)
	{
	case AIPath::SegmentType::SEGMENT_CATAPULT:
	{
		const BotPathSegment* next = GetNextSegment(m_goal);

		if (next)
		{
			if (bot->GetMovementInterface()->UseCatapult(m_goal->goal, next->goal))
			{
				return true;
			}
		}

		break;
	}
	case AIPath::SegmentType::SEGMENT_PUSH_LADDER:
	{
		const BotPathSegment* next = GetNextSegment(m_goal);

		if (next)
		{
			Vector origin = bot->GetAbsOrigin();

			bot->GetMovementInterface()->UsePushLadder(origin.z < m_goal->goal.z, m_goal->goal);
		}

		break;
	}
	case AIPath::SegmentType::SEGMENT_CHEAT_TELEPORT:
	{
		const BotPathSegment* next = GetNextSegment(m_goal);

		if (next)
		{
			if (IsTeleportPossible(bot, m_goal))
			{
				TeleportToSegment(bot, m_goal);
				SetGoalSegment(next);
				return true;
			}
		}

		break;
	}
	/*
	case AIPath::SegmentType::SEGMENT_STRAFE_JUMP:
	{
		const BotPathSegment* next = GetNextSegment(m_goal);
		const float range = bot->GetRangeTo(m_goal->goal) - (bot->GetMovementInterface()->GetHullWidth());

		if (next && range <= GetGoalTolerance())
		{
			if (bot->GetMovementInterface()->DoStrafeJump(m_goal->goal, next->goal))
			{
				return true;
			}
			else
			{
				if (bot->IsDebugging(BOTDEBUG_PATH))
				{
					bot->DebugPrintToConsole(255, 0, 0, "%s ERROR: PATH WANTS TO STRAFE JUMP BUT MOVEMENT RETURNED FALSE! \n", bot->GetDebugIdentifier());
				}
			}
		}

		break;
	}
	case AIPath::SegmentType::SEGMENT_GRAPPLING_HOOK:
	{
		const BotPathSegment* next = GetNextSegment(m_goal);
		const float range = bot->GetRangeTo(m_goal->goal) - (bot->GetMovementInterface()->GetHullWidth());

		if (next && range <= GetGoalTolerance())
		{
			if (bot->GetMovementInterface()->UseGrapplingHook(m_goal->goal, next->goal))
			{
				return true;
			}
		}

		break;
	} */
	}

	return false;
}

void CMeshNavigator::OnGoalSegmentReached(const BotPathSegment* goal, const BotPathSegment* next) const
{
	CBaseBot* bot = GetBot();

	if (!bot || !next) { return; }

	IMovement* mover = bot->GetMovementInterface();
	const Vector origin = bot->GetAbsOrigin();

	switch (goal->type)
	{
	case AIPath::SegmentType::SEGMENT_GRAPPLING_HOOK:
	{
		mover->UseGrapplingHook(origin, next->goal);
		break;
	}
	case AIPath::SegmentType::SEGMENT_STRAFE_JUMP:
	{
		if (!bot->GetMovementInterface()->DoStrafeJump(goal->goal, next->goal))
		{
			if (bot->IsDebugging(BOTDEBUG_PATH))
			{
				bot->DebugPrintToConsole(255, 0, 0, "%s ERROR: PATH WANTS TO STRAFE JUMP BUT MOVEMENT RETURNED FALSE! \n", bot->GetDebugIdentifier());
			}
		}

		break;
	}
	}

}

void CMeshNavigator::AdvanceGoalToNearest()
{
	if (!IsValid() || GetBot() == nullptr)
	{
		return;
	}

	CBaseBot* me = GetBot();

	const BotPathSegment* start = m_goal != nullptr ? m_goal : GetFirstSegment();

	if (!start)
	{
		return;
	}

	if (start->type != AIPath::SegmentType::SEGMENT_GROUND)
	{
		return;
	}

	const BotPathSegment* nearest = nullptr;
	float best_distance = me->GetRangeTo(start->goal);
	unsigned char max_i = 0U;
	constexpr unsigned char MAX_SEARCH_ITERATIONS = 15U;

	const BotPathSegment* next = GetNextSegment(start);

	while (next != nullptr)
	{
		// only skip ground segments
		if (next->type != AIPath::SegmentType::SEGMENT_GROUND) { break; }
		float dist = me->GetRangeTo(next->goal);

		if (dist < best_distance)
		{
			nearest = next;
			best_distance = dist;
			next = GetNextSegment(next);
		}
		else
		{
			if (max_i < MAX_SEARCH_ITERATIONS)
			{
				next = GetNextSegment(next);
				max_i++;
				continue;
			}

			break;
		}
	}

	if (nearest != nullptr && nearest != m_goal)
	{
		if (me->IsDebugging(BOTDEBUG_PATH))
		{
			me->DebugPrintToConsole(255, 215, 0, "%s PATH GOAL SEGMENT ADJUSTED FROM %g %g %g TO %g %g %g \n", me->GetDebugIdentifier(),
				start->goal.x, start->goal.y, start->goal.z, nearest->goal.x, nearest->goal.y, nearest->goal.z);
			Vector top = nearest->goal;
			top.z += 32.0f;
			NDebugOverlay::VertArrow(top, nearest->goal, 4.0f, 255, 215, 0, 255, true, 15.0f);

			top = start->goal;
			top.z += 32.0f;
			NDebugOverlay::VertArrow(top, start->goal, 4.0f, 255, 0, 0, 255, true, 15.0f);
		}

		m_goal = nearest;
	}
}

bool CMeshNavigator::LadderUpdate(CBaseBot* bot)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CMeshNavigator::LadderUpdate", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto input = bot->GetControlInterface();
	auto mover = bot->GetMovementInterface();
	Vector origin = bot->GetAbsOrigin();

	if (mover->IsUsingLadder())
	{
		return true; // movement is handled by the movement interface
	}

	if (m_goal->ladder == nullptr)
	{
		if (mover->IsOnLadder())
		{
			auto current = GetPriorSegment(m_goal);

			if (current == nullptr)
			{
				return false;
			}

			constexpr auto LADDER_LOOK_AHEAD_RANGE = 50.0f;
			for (auto seg = current; seg != nullptr; seg = GetNextSegment(seg))
			{
				if (seg != current && ((seg->goal - origin)).AsVector2D().IsLengthGreaterThan(LADDER_LOOK_AHEAD_RANGE))
				{
					break;
				}

				if (seg->ladder != nullptr && seg->how == GO_LADDER_DOWN && seg->ladder->m_length > mover->GetMaxJumpHeight())
				{
					float heightDelta = seg->goal.z - origin.z;

					if (fabsf(heightDelta) < mover->GetMaxJumpHeight())
					{
						m_goal = seg;
						break;
					}
				}
			}
		}

		if (m_goal->ladder == nullptr)
		{
			return false; // no ladder to use
		}
	}

	constexpr auto LADDER_MOUNT_RANGE = 50.0f;

	if (m_goal->how == GO_LADDER_UP)
	{
		if (!mover->IsUsingLadder() && origin.z > m_goal->ladder->m_top.z - mover->GetStepHeight())
		{
			// we've reached the ladder top
			m_goal = GetNextSegment(m_goal);
			return false;
		}

		Vector goal = m_goal->ladder->m_bottom;
		goal.z = m_goal->ladder->ClampZ(m_me->GetAbsOrigin().z);
		Vector2D to = (goal - origin).AsVector2D();
		input->AimAt(m_goal->ladder->m_top - 50.0f * m_goal->ladder->GetNormal() + Vector(0.0f, 0.0f, mover->GetCrouchedHullHeight()),
			IPlayerController::LOOK_MOVEMENT, 2.0f, "Looking at ladder to climb up!");

		const float range = to.NormalizeInPlace();
		constexpr float LADDER_ALIGN_RANGE = 128.0f;

		if (range < LADDER_ALIGN_RANGE)
		{
			Vector2D ladderNormal2D = m_goal->ladder->GetNormal().AsVector2D();
			float dot = DotProduct2D(ladderNormal2D, to);
			constexpr float cos = 0.9f;

			if (dot < cos)
			{
				// we're facing the ladder, just move straigh to it
				mover->MoveTowards(goal, IMovement::MOVEWEIGHT_PRIORITY);

				if (range < LADDER_MOUNT_RANGE)
				{
					// start climbing ladder
					mover->ClimbLadder(m_goal->ladder, m_goal->area);

				}
			}
			else // bot is not aligned with the ladder, rotate around it
			{
				Vector botperp(-to.y, to.x, 0.0f);
				Vector2D ladderperp(-ladderNormal2D.y, ladderNormal2D.x);

				Vector aligngoal = m_goal->ladder->m_bottom;
				float alignrange = LADDER_ALIGN_RANGE;

				if (dot < 0.0f)
				{
					// we're not behind the ladder
					alignrange = LADDER_MOUNT_RANGE + (1.0f * dot) * (alignrange - LADDER_MOUNT_RANGE);
				}

				aligngoal.x -= alignrange * to.x;
				aligngoal.y -= alignrange * to.y;

				if (DotProduct2D(to, ladderperp) < 0.0f)
				{
					aligngoal += 10.0f * botperp;
				}
				else
				{
					aligngoal -= 10.0f * botperp;
				}

				mover->MoveTowards(aligngoal, IMovement::MOVEWEIGHT_PRIORITY);
			}
		}
		else
		{
			return false; // use normal path finding to reach the ladder
		}	
	}
	else // going down a ladder
	{
		if (origin.z < m_goal->ladder->m_bottom.z + mover->GetStepHeight())
		{
			// bot origin is below the ladder botton origin, assume the bot is off the ladder
			m_goal = GetNextSegment(m_goal);
			return false;
		}
		
		auto ladder = m_goal->ladder;
		auto top = ladder->m_top;
		auto bottom = ladder->m_bottom;
		Vector mountPoint = top + (0.5f * mover->GetHullWidth() * ladder->GetNormal());
		mountPoint.z = m_goal->ladder->ClampZ(m_me->GetAbsOrigin().z);
		Vector2D to = (mountPoint - origin).AsVector2D();

		input->AimAt(bottom + 50.0f * ladder->GetNormal() + Vector(0.0f, 0.0f, mover->GetCrouchedHullHeight()), IPlayerController::LOOK_MOVEMENT, 0.25f);

		float range = to.NormalizeInPlace();

		// double mount range when going down, the movement interface handles this a lot better than us
		if (range < (LADDER_MOUNT_RANGE * 2.0f) || mover->IsOnLadder())
		{
			mover->DescendLadder(ladder, m_goal->area);

			// go to next goal since the movement interface will auto pilot the ladder
			m_goal = GetNextSegment(m_goal);
		}
		else
		{
			return false; // move towards the ladder top using normal pathing
		}
	}

	return false;
}

bool CMeshNavigator::ElevatorUpdate(CBaseBot* bot)
{
	if (bot->GetMovementInterface()->IsUsingElevator())
	{
		return true;
	}

	// LadderUpdate is called before this and may modify m_goal, NULL check so we don't crash.
	if (m_goal == nullptr)
	{
		return false;
	}

	if (m_goal->type == AIPath::SegmentType::SEGMENT_ELEVATOR)
	{
		const CNavElevator* elevator = m_goal->area->GetElevator();

		auto next = GetNextSegment(m_goal);

		if (!next)
		{
			if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
			{
				bot->DebugPrintToConsole(255, 0, 0, "%s CMeshNavigator::ElevatorUpdate next == nullptr! \n", bot->GetDebugIdentifier());
			}

			return false;
		}

		bot->GetMovementInterface()->UseElevator(elevator, m_goal->area, next->area);
		return true;
	}
	
	auto next = GetNextSegment(m_goal);

	// Skip some distance when entering elevators
	if (next && next->type == AIPath::SegmentType::SEGMENT_ELEVATOR)
	{
		const float range = bot->GetRangeTo(next->goal);
		Vector origin = bot->GetAbsOrigin();

		if (bot->GetMovementInterface()->IsPotentiallyTraversable(origin, next->goal, nullptr, true, nullptr) && range <= m_skipAheadDistance)
		{
			if (GetNextSegment(next) != nullptr)
			{
				bot->GetMovementInterface()->UseElevator(next->area->GetElevator(), m_goal->area, next->area);
				return true;
			}
		}
	}

	return false;
}

bool CMeshNavigatorAutoRepath::IsRepathNeeded(const Vector& goal)
{
	float tolerance = GetGoalTolerance() * GetGoalTolerance();

	return (goal - m_lastGoal).LengthSqr() > tolerance;
}

CPathFailCounter::CPathFailCounter()
{
	m_count = 0;
	m_limit = extmanager->GetMod()->GetModSettings()->GetStuckGiveUpThreshold();
}
