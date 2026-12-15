#include NAVBOT_PCH_FILE
#include <amtl/am-float.h>
#include <sdkports/sdk_entityoutput.h>
#include <sdkports/sdk_subs.h>
#include <sdkports/sdk_doors.h>
#include <navmesh/nav_mesh.h>
#include <navmesh/nav_area.h>
#include <navmesh/nav_ladder.h>
#include <bot/basebot.h>

#include <manager.h>
#include <mods/basemod.h>
#include <entities/baseentity.h>
#include <bot/interfaces/path/meshnavigator.h>
#include "movement.h"

#ifdef EXT_VPROF_ENABLED
#include <tier0/vprof.h>
#endif // EXT_VPROF_ENABLED

#ifdef EXT_DEBUG
static ConVar cvar_dev_jump_hold_time("sm_navbot_dev_jump_hold_time", "1.0", FCVAR_GAMEDLL);
#endif // EXT_DEBUG

static ConVar sm_navbot_movement_climb_dj_time("sm_navbot_movement_climb_dj_time", "0.3", FCVAR_GAMEDLL, "Delay to perform the double jump whem climbing.");
static ConVar sm_navbot_movement_gap_dj_time("sm_navbot_movement_gap_dj_time", "0.6", FCVAR_GAMEDLL, "Delay to perform the double jump whem jumping over a gap.");
static ConVar sm_navbot_movement_jump_cooldown("sm_navbot_movement_jump_cooldown", "0.1", FCVAR_GAMEDLL, "Cooldown between jumps.");
static ConVar sm_navbot_movement_catapult_speed("sm_navbot_movement_catapult_speed", "550.0", FCVAR_GAMEDLL, "Speed to use in catapult velocity correction.");
static ConVar sm_navbot_movement_strafejump_max_angle("sm_navbot_movement_strafe_jump_max_angle", "75.0", FCVAR_GAMEDLL, "Maximum strafe angle for strafe jumps.");
static ConVar sm_navbot_movement_strafejump_look_angle_offset("sm_navbot_movement_strafe_look_angle_offset", "15.0", FCVAR_GAMEDLL, "Angle offset for strafe jump look.");
static ConVar sm_navbot_movement_stuck_log("sm_navbot_movement_stuck_log", "0", FCVAR_GAMEDLL, "Log every bot stuck event to SourceMod's log file.");
static ConVar sm_navbot_movement_watch_climb("sm_navbot_movement_watch_climb", "2.0", FCVAR_GAMEDLL,
	"Controls the movement interface watch for climb distance (Bot hull width multiplied by this convar)");
static ConVar sm_navbot_movement_jump_aligned_dot("sm_navbot_movement_jump_aligned_dot", "0.8", FCVAR_GAMEDLL, "Dot product result to consider a jump to be aligned.");
static ConVar sm_navbot_movement_gapjump_sprint_lookahead_dist("sm_navbot_movement_gapjump_sprint_lookahead_mult", "3.0", FCVAR_GAMEDLL,
	"Gap jump sprint lookahead distance multiplier. (Final value is the hull width multiplied by this)");
static ConVar sm_navbot_movement_ladder_enemy_range("sm_navbot_movement_ladder_enemy_range", "256.0", FCVAR_GAMEDLL, 
	"If a visible enemy is this close to the bot while climbing a ladder, they will stop to attack the enemy.");

CMovementTraverseFilter::CMovementTraverseFilter(CBaseBot* bot, IMovement* mover, const bool now) :
	trace::CTraceFilterSimple(bot->GetEntity(), mover->GetMovementCollisionGroup())
{
	m_me = bot;
	m_mover = mover;
	m_now = now;
	m_avoidEnt = nullptr;
}

bool CMovementTraverseFilter::ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask)
{
	CBaseEntity* pEntity = trace::EntityFromEntityHandle(pHandleEntity);

	if (pEntity == m_me->GetEntity())
	{
		return false; // Don't hit the bot itself
	}

	if (CTraceFilterSimple::ShouldHitEntity(pHandleEntity, contentsMask))
	{
		if (HasAvoidEntity() && IsAvoidEntity(pEntity))
		{
			return true;
		}

		return !(m_mover->IsEntityTraversable(pEntity, m_now));
	}

	return false;
}

CMovementObstacleFilter::CMovementObstacleFilter(CBaseBot* bot) :
	trace::CTraceFilterSimple(bot->GetEntity(), bot->GetMovementInterface()->GetMovementCollisionGroup())
{
	m_me = bot;
	m_mover = bot->GetMovementInterface();
}

bool CMovementObstacleFilter::ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask)
{
	if (trace::CTraceFilterSimple::ShouldHitEntity(pHandleEntity, contentsMask))
	{
		CBaseEntity* pEntity = trace::EntityFromEntityHandle(pHandleEntity);

		if (!pEntity) { return true; }

		return m_mover->IsEntityAnObstacle(pEntity);
	}

	return false;
}

CTraceFilterOnlyActors::CTraceFilterOnlyActors(CBaseEntity* pPassEnt, int collisionGroup) :
	trace::CTraceFilterSimple(pPassEnt, collisionGroup)
{
}

bool CTraceFilterOnlyActors::ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask)
{
	if (trace::CTraceFilterSimple::ShouldHitEntity(pHandleEntity, contentsMask))
	{
		CBaseEntity* pEntity = trace::EntityFromEntityHandle(pHandleEntity);

		if (pEntity && UtilHelpers::IsPlayer(pEntity))
		{
			return true;
		}
	}

	return false;
}

IMovement::IMovement(CBaseBot* bot) : IBotInterface(bot)
{
	m_ignoredEntities.reserve(32);
	_Reset();
}

IMovement::~IMovement()
{
}

const char* IMovement::MovementRequestPriorityTypeToString(MovementRequestPriority type)
{
	using namespace std::literals::string_view_literals;

	constexpr std::array names = {
		"MOVEREQUEST_PRIO_LOW"sv,
		"MOVEREQUEST_PRIO_MEDIUM"sv,
		"MOVEREQUEST_PRIO_HIGH"sv,
		"MOVEREQUEST_PRIO_VERY_HIGH"sv,
		"MOVEREQUEST_PRIO_CRITICAL"sv,
		"MOVEREQUEST_PRIO_MANDATORY"sv,
	};

	static_assert(names.size() == static_cast<std::size_t>(MovementRequestPriority::MAX_MOVEREQUEST_PRIO_TYPES), "Movement Request Priority name array and enum count mismatch!");

	return names[static_cast<std::size_t>(type)].data();
}

const char* IMovement::MovementTypeToString(MovementType type)
{
	using namespace std::literals::string_view_literals;

	constexpr std::array names = {
		"WALKING"sv,
		"RUNNING"sv,
		"SPRINTING"sv,
	};

	static_assert(names.size() == static_cast<std::size_t>(MovementType::MAX_MOVEMENT_TYPES), "Movement Type name array and enum count mismatch!");

	return names[static_cast<std::size_t>(type)].data();
}

bool IMovement::InitializeGameData(SourceMod::IGameConfig* cfgnavbot)
{
	const char* value = cfgnavbot->GetKeyValue("PlayerHull_StandHeight");
	if (value) { IMovement::s_playerhull.stand_height = atof(value); }

	value = cfgnavbot->GetKeyValue("PlayerHull_CrouchHeight");
	if (value) { IMovement::s_playerhull.crouch_height = atof(value); }

	value = cfgnavbot->GetKeyValue("PlayerHull_ProneHeight");
	if (value) { IMovement::s_playerhull.prone_height = atof(value); }

	value = cfgnavbot->GetKeyValue("PlayerHull_Width");
	if (value) { IMovement::s_playerhull.width = atof(value); }

	value = cfgnavbot->GetKeyValue("IMovement_StandingJumpBoost");
	if (value == nullptr) { return false; }
	IMovement::s_standingJumpBoost = UtilHelpers::parsers::ParseFloatClamped(value, 10.0f, 600.0f, 30.0f);

	value = cfgnavbot->GetKeyValue("IMovement_CrouchedJumpBoost");
	if (value == nullptr) { return false; }
	IMovement::s_crouchedJumpBoost = UtilHelpers::parsers::ParseFloatClamped(value, 30.0f, 900.0f, 120.0f);

	return true;
}

void IMovement::OnNavAreaChanged(CNavArea* oldArea, CNavArea* newArea)
{
	if (newArea->HasAttributes(static_cast<int>(NavAttributeType::NAV_MESH_STOP)))
	{
		DoCounterStrafe(0.5f);
		StopAndWait(0.5f);
	}
}

void IMovement::Reset()
{
	_Reset();
}

void IMovement::Update()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::Update", "NavBot");
#endif // EXT_VPROF_ENABLED

	CBaseBot* me = GetBot<CBaseBot>();
	m_maxspeed = me->GetMaxSpeed();

	if (m_autoResetMT && m_MTRequestTimer.HasStarted() && m_MTRequestTimer.IsElapsed())
	{
		m_MTRequestTimer.Invalidate();
		m_autoResetMT = false;
		ChangeMovementType(GetDefaultMovementType());
	}

	StuckMonitor();
	ObstacleBreakUpdate();
	TraverseLadder();
	ElevatorUpdate();
	StrafeJumpUpdate();

	const Vector& velocity = me->GetAbsVelocity();
	m_speed = velocity.Length();
	m_groundspeed = velocity.AsVector2D().Length();

	constexpr auto MIN_SPEED = 10.0f;

	if (m_speed > MIN_SPEED)
	{
		m_motionVector = velocity / m_speed;
	}

	if (m_groundspeed > MIN_SPEED)
	{
		m_groundMotionVector.x = velocity.x / m_speed;
		m_groundMotionVector.y = velocity.y / m_speed;
	}

	{
		const float curTime = gpGlobals->curtime;
		UpdateDeadAreas(curTime);
		UpdateCostModAreas(curTime);
	}

	if (m_slowUpdateTimer.IsElapsed())
	{
		m_slowUpdateTimer.Start(SLOW_UPDATE_INTERVAL);
		SlowUpdate();
	}

	// do this after the speeds calculations
	UpdateMovementButtons();

	if (IsUsingLadder() || IsUsingElevator() || IsStrafeJumping())
	{
		return;
	}

	if (m_doMidAirCJ.HasStarted() && m_doMidAirCJ.IsElapsed())
	{
		CrouchJump();
		m_doMidAirCJ.Invalidate();

		if (extmanager->GetMod()->GetModSettings()->AllowJumpAssist())
		{
			m_doJumpAssist = true;
		}

		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(255, 255, 0, "%s MID AIR CROUCH JUMP! \n", me->GetDebugIdentifier());
		}
	}

	if (UpdateCatapultLogic()) { return; }
	if (UpdatePushLadderLogic()) { return; }

	if (m_doJumpAssist)
	{
		m_doJumpAssist = false;
		DoJumpAssist();
	}

	// the code below should not run when the bot is using ladders

	if (m_isJumpingAcrossGap || m_isClimbingObstacle)
	{
		Vector toLanding = m_landingGoal - me->GetAbsOrigin();
		toLanding.z = 0.0f;
		toLanding.NormalizeInPlace();

		if (m_isAirborne)
		{
			me->GetControlInterface()->AimAt(me->GetEyeOrigin() + 100.0f * toLanding, IPlayerController::LOOK_MOVEMENT, 0.1f);

			if (IsOnGround())
			{
				OnJumpComplete();
			}
		}
		else // not airborne, jump!
		{
			if (!IsClimbingOrJumping())
			{
				CrouchJump();
			}

			if (m_isJumpingAcrossGap && GetRunSpeed() > 1.0f)
			{
				Vector velocity = me->GetAbsVelocity();

				// Cheat: helps with aligment
				velocity.x = GetRunSpeed() * toLanding.x;
				velocity.y = GetRunSpeed() * toLanding.y;

				me->SetAbsVelocity(velocity);
			}

			if (!IsOnGround())
			{
				m_isAirborne = true;
			}
		}

		MoveTowards(m_landingGoal, MOVEWEIGHT_CRITICAL, ALLOW_AIRSTRAFING_MOVEMENT);
	}
	else if (m_isJumping) // for simple jumps
	{
		if (m_isAirborne || m_jumpTimer.IsElapsed())
		{
			if (IsOnGround())
			{
				OnJumpComplete();
			}
		}
		else
		{
			if (!IsOnGround())
			{
				m_isAirborne = true;
			}
		}
	}

	if (m_counterStrafeTimer.HasStarted() && !m_counterStrafeTimer.IsElapsed())
	{
		constexpr auto DISABLE_COUNTERSTRAFE_SPEED = 80.0f;

		if (m_groundspeed <= DISABLE_COUNTERSTRAFE_SPEED)
		{
			m_counterStrafeTimer.Invalidate();
		}
		else
		{
			Vector forward = UtilHelpers::GetNormalizedVector(velocity);
			Vector strafeTo = me->GetAbsOrigin();
			strafeTo += (forward * -256.0f);
			MoveTowards(strafeTo, MOVEWEIGHT_COUNTERSTRAFE);
		}
	}

	if (m_isStopAndWait)
	{
		DoCounterStrafe(); // counter strafe to cancel any movement speed

		if (m_stopAndWaitTimer.IsElapsed())
		{
			m_stopAndWaitTimer.Invalidate();
			m_isStopAndWait = false;
		}
	}
}

void IMovement::Frame()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::Frame", "NavBot");
#endif // EXT_VPROF_ENABLED
}

float IMovement::GetHullWidth() const
{
	float scale = GetBot()->GetModelScale();
	return IMovement::s_playerhull.width * scale;
}

float IMovement::GetStandingHullHeight() const
{
	float scale = GetBot()->GetModelScale();
	return IMovement::s_playerhull.stand_height * scale;
}

float IMovement::GetCrouchedHullHeight() const
{
	float scale = GetBot()->GetModelScale();
	return IMovement::s_playerhull.crouch_height * scale;
}

float IMovement::GetProneHullHeight() const
{
	float scale = GetBot()->GetModelScale();
	return IMovement::s_playerhull.prone_height * scale;
}

unsigned int IMovement::GetMovementTraceMask() const
{
	return MASK_PLAYERSOLID;
}

int IMovement::GetMovementCollisionGroup() const
{
	return static_cast<int>(Collision_Group_t::COLLISION_GROUP_NONE);
}

float IMovement::GetDesiredSpeed() const
{
	return m_desiredspeed;
}

void IMovement::SetDesiredSpeed(float speed)
{
	m_desiredspeed = std::clamp(speed, 0.0f, m_maxspeed);
}

void IMovement::MoveTowards(const Vector& pos, const int weight, const bool allowAirStrafe)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::MoveTowards", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (allowAirStrafe && !IsOnGround())
	{
		AirStrafeTowards(pos, true, weight);
		return;
	}

	if (m_lastMoveWeight > weight)
	{
		return;
	}

	EXT_ASSERT(!(ke::IsInfinite(pos.x) || ke::IsNaN(pos.x)), "MoveTowards Invalid Pos X!");
	EXT_ASSERT(!(ke::IsInfinite(pos.y) || ke::IsNaN(pos.y)), "MoveTowards Invalid Pos Y!");
	EXT_ASSERT(!(ke::IsInfinite(pos.z) || ke::IsNaN(pos.z)), "MoveTowards Invalid Pos Z!");

	bool isFirstMove = m_lastMoveWeight == 0;
	m_lastMoveWeight = weight;

	CBaseBot* me = GetBot<CBaseBot>();
	IPlayerController* input = me->GetControlInterface();
	Vector origin = me->GetAbsOrigin();
	Vector eyeforward;
	me->EyeVectors(&eyeforward);
	m_stuck.OnMovementRequested();

	Vector2D forward(eyeforward.x, eyeforward.y);
	forward.NormalizeInPlace();
	Vector2D right(forward.y, -forward.x);

	// Build direction vector towards goal
	Vector2D to = (pos - me->GetAbsOrigin()).AsVector2D();
	to.NormalizeInPlace();

	float ahead = to.Dot(forward);
	float side = to.Dot(right);

	constexpr float epsilon = 0.25f;

	if (me->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		NDebugOverlay::Line(me->WorldSpaceCenter(), pos, 0, 255, 0, false, 0.2f);
	}

	// If we get multiple MoveTowards calls on the same frame, release old buttons first
	if (!isFirstMove)
	{
		input->ReleaseForwardButton();
		input->ReleaseBackwardsButton();
		input->ReleaseMoveLeftButton();
		input->ReleaseMoveRightButton();
		input->ReleaseMoveUpButton();
		input->ReleaseMoveDownButton();
	}

#if 0
	if (me->IsUnderWater())
	{
		// While underwater, use move up/down to adjust the bot's height

		/* const float distance2d = (origin - pos).AsVector2D().Length(); */
		const float heightdiff = std::abs(origin.z - pos.z);
		
		if (/* distance2d <= GetHullWidth() * 1.2f && */ heightdiff > GetStepHeight())
		{
			if (pos.z > origin.z)
			{
				input->PressMoveDownButton(0.2f);
			}
			else
			{
				input->PressMoveUpButton(0.2f);
			}
		}
	}
#endif // 0

	// handle ladder movement
	if (IsOnLadder() && IsUsingLadder() && m_ladderFSM.IsGoingUpOrDown())
	{
		// bot is on a ladder and wants to use it
		input->PressForwardButton();

		if (m_ladderFSM.m_ladder != nullptr)
		{
			Vector posOnLadder;
			CalcClosestPointOnLine(origin, m_ladderFSM.m_ladder->m_bottom, m_ladderFSM.m_ladder->m_top, posOnLadder);

			Vector alongLadder = m_ladderFSM.m_ladder->m_top - m_ladderFSM.m_ladder->m_bottom;
			alongLadder.NormalizeInPlace();

			Vector rightLadder = CrossProduct(alongLadder, m_ladderFSM.m_ladder->GetNormal());
			Vector away = origin - posOnLadder;

			const float error = DotProduct(away, rightLadder);
			away.NormalizeInPlace();

			const float tolerance = 5.0f + 0.25f * GetHullWidth();

			if (error > tolerance)
			{
				if (DotProduct(away, rightLadder) > 0.0f)
				{
					input->PressMoveLeftButton();
				}
				else
				{
					input->PressMoveRightButton();
				}
			}
		}
	}
	else
	{
		if (ahead > epsilon)
		{
			input->PressForwardButton();
		}
		else if (ahead < -epsilon)
		{
			input->PressBackwardsButton();
		}

		if (side <= -epsilon)
		{
			input->PressMoveLeftButton();
		}
		else if (side >= epsilon)
		{
			input->PressMoveRightButton();
		}
	}
}

void IMovement::DoWaterMove(const Vector& pos, const bool exitingwater, const int weight)
{
	CBaseBot* bot = GetBot<CBaseBot>();
	Vector origin = bot->GetAbsOrigin();
	// Z difference between the bot's current position and the move goal. If positive, the bot is above, else below
	const float heightDifference = origin.z - pos.z;
	const float distance2D = (origin - pos).AsVector2D().Length();
	const float heightTolerance = GetStepHeight();
	IPlayerController* input = bot->GetControlInterface();

	// look at the water exit position
	if (exitingwater)
	{
		FaceTowards(pos + Vector(0.0f, 0.0f, navgenparams->human_crouch_eye_height), true);
	}

	if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		bot->DebugPrintToConsole(0, 255, 255, "%s DO WATER MOVE GOAL <%s> HEIGHT DIFFERENCE %g EXITING WATER %s\n", bot->GetDebugIdentifier(), 
			UtilHelpers::textformat::FormatVector(pos), heightDifference, UtilHelpers::textformat::FormatBool(exitingwater));
	}

	// need to move up or down?
	if (std::abs(heightDifference) >= heightTolerance)
	{
		if (heightDifference < 0.0f || exitingwater)
		{
			input->PressMoveUpButton();
		}
		else
		{
			input->PressMoveDownButton();
		}

		// when adjusting heights, only move towards the goal if the bot is far, prevents overshooting the goal while changing heights
		if (exitingwater || (distance2D >= (GetHullWidth() * 2.0f) && heightDifference <= (GetStandingHullHeight() * 0.8f)))
		{
			MoveTowards(pos, weight);
		}

		return;
	}

	MoveTowards(pos, weight);
}

void IMovement::AirStrafeTowards(const Vector& pos, const bool allowBraking, const int weight)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::AirStrafeTowards", "NavBot");
#endif // EXT_VPROF_ENABLED

	// Implementation ported from https://github.com/Jump-Academy/smbl/blob/1c0b5e5f8ea200fb0e90241992b78e3b1de8098c/scripting/smbl/action/common/move/airstrafe.sp

	// Can't airstrafe while on the ground
	if (IsOnGround())
	{
		return;
	}

	if (m_lastMoveWeight > weight)
	{
		return;
	}

	bool isFirstMove = m_lastMoveWeight == 0;
	m_lastMoveWeight = weight;

	CBaseBot* me = GetBot<CBaseBot>();
	IPlayerController* input = me->GetControlInterface();

	// If we get multiple MoveTowards calls on the same frame, release old buttons first
	if (!isFirstMove)
	{
		input->ReleaseForwardButton();
		input->ReleaseBackwardsButton();
		input->ReleaseMoveLeftButton();
		input->ReleaseMoveRightButton();
		input->ReleaseMoveUpButton();
		input->ReleaseMoveDownButton();
	}

	const QAngle& eyeAngles = me->GetLocalEyeAngles();
	const Vector& absVel = me->GetAbsVelocity();
	QAngle angTangent;
	VectorAngles(absVel, angTangent);
	Vector origin = me->GetAbsOrigin();
	Vector eyePos = me->GetEyeOrigin();
	Vector to = (pos - origin);
	QAngle angTo;
	VectorAngles(to, angTo);
	const float dist2D = (pos - origin).AsVector2D().Length();
	const float angDisparity = AngleDiff(eyeAngles.y, angTangent.y);
	const float absAngDisparity = std::abs(angDisparity);
	const float vel2D = absVel.AsVector2D().Length();
	input->AimAt(pos, IPlayerController::LOOK_MOVEMENT, 1.0f, "Looking at airstrafe destination!");
	float yawDiff = input->GetYawDiff();
	SetDesiredSpeed(GetMaxSpeed() * 2.0f);
	input->PressCrouchButton();
	int r = 0, b = 255, g = 255;

	if (yawDiff > -45.0f && yawDiff < 45.0f)
	{
		if (absAngDisparity > 5.0f)
		{
			if (angDisparity > 0.0f)
			{
				input->PressMoveLeftButton();
				b = 0;
			}
			else
			{
				input->PressMoveRightButton();
				g = 0;
			}
		}
	}

	if (allowBraking)
	{
		constexpr auto AIRBRAKE_DECELERATION = 2112.0f;	// 32u/s additional speed reduction every tick (32/(1/66))
		constexpr auto AIRBRAKE_BUFFER = 15.0f;

		Vector to2D = UtilHelpers::math::BuildDirectionVectorIgnoreZ(origin, pos);
		float vel2DProjected = (absVel.x * to2D.x) + (absVel.y * to2D.y);
		float airBrakeProximity = vel2DProjected * vel2DProjected / (2.0f * AIRBRAKE_DECELERATION);

		if (dist2D - AIRBRAKE_BUFFER <= airBrakeProximity)
		{
			input->PressBackwardsButton();
			r = 255;
		}
	}

	if (me->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		NDebugOverlay::VertArrow(origin, pos, 5.0f, r, g, b, 127, true, 0.1f);
	}
}

void IMovement::AccelerateTowards(const Vector& pos, const float* speed, const float* delta, const int weight)
{
	if (m_lastMoveWeight > weight)
	{
		return;
	}

	// call move towards to setup button presses
	MoveTowards(pos, weight);

	CBaseBot* me = GetBot<CBaseBot>();

	const float accelspeed = speed != nullptr ? *speed : GetRunSpeed();
	const float deltaT = delta != nullptr ? *delta : me->GetLastUpdateTimeDelta();

	Vector velocity = me->GetAbsVelocity();
	Vector dir = UtilHelpers::math::BuildDirectionVector(me->GetAbsOrigin(), pos);
	dir.z = 0.0f;
	velocity += (dir * deltaT);
	me->SetAbsVelocity(velocity);
}

void IMovement::FaceTowards(const Vector& pos, const bool important)
{
	auto input = GetBot()->GetControlInterface();
	auto eyes = GetBot()->GetEyeOrigin();
	IPlayerController::LookPriority priority = important ? IPlayerController::LookPriority::LOOK_MOVEMENT : IPlayerController::LookPriority::LOOK_IDLE;

	Vector lookAt(pos.x, pos.y, eyes.z);
	input->AimAt(lookAt, priority, 0.1f, "IMovement::FaceTowards");
}

void IMovement::AdjustSpeedForPath(CMeshNavigator* path)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::AdjustSpeedForPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto& data = path->GetCursorData();
	auto goal = path->GetGoalSegment();

	if (GetBot()->IsUnderWater())
	{
		SetDesiredSpeed(GetRunSpeed());
		return;
	}

	if (!goal)
	{
		SetDesiredSpeed(GetRunSpeed());
		return;
	}

	auto next = path->GetNextSegment(goal);

	if (goal->type == AIPath::SEGMENT_LADDER_UP || goal->type == AIPath::SEGMENT_LADDER_DOWN)
	{
		SetDesiredSpeed(GetWalkSpeed());
		return;
	}

	if (goal->type == AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP || goal->type == AIPath::SegmentType::SEGMENT_BLAST_JUMP ||
		goal->type == AIPath::SegmentType::SEGMENT_CLIMB_UP || 
		goal->type == AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP || (next && next->type == AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP))
	{
		// on these conditions, always move at max speed
		SetDesiredSpeed(GetRunSpeed());
		return;
	}

	// adjust speed based on the path's curvature
	SetDesiredSpeed(GetRunSpeed() + fabs(data.curvature) * (GetWalkSpeed() - GetRunSpeed()));
}

void IMovement::AdjustMovementTypeForPath(const CMeshNavigator* path)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::AdjustMovementTypeForPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	auto goal = path->GetGoalSegment();
	CBaseBot* bot = GetBot();

	if (goal)
	{
		if (goal->type == AIPath::SegmentType::SEGMENT_JUMP_OVER_GAP)
		{
			const float maxrange = GetHullWidth() * sm_navbot_movement_gapjump_sprint_lookahead_dist.GetFloat();

			if ((bot->GetAbsOrigin() - goal->goal).IsLengthLessThan(maxrange))
			{
				// always sprint to clear any gaps
				RequestMovementTypeChange(MOVE_SPRINTING, MOVEREQUEST_PRIO_HIGH, 1.0f, true, "Sprinting for an incoming jump over gap!");
			}
		}
	}
}

void IMovement::DetermineIdealPostureForPath(const CMeshNavigator* path)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::DetermineIdealPostureForPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	CBaseBot* bot = GetBot<CBaseBot>();
	const float watchForClimbRange = GetHullWidth() * sm_navbot_movement_watch_climb.GetFloat();

	// if the bot is going to jump, don't crouch.
	if (path->IsDiscontinuityAhead(bot, AIPath::SegmentType::SEGMENT_CLIMB_UP, watchForClimbRange) ||
		path->IsDiscontinuityAhead(bot, AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP, watchForClimbRange))
	{
		return;
	}

	const BotPathSegment* goal = path->GetGoalSegment();

	if (goal)
	{
		if (AIPath::IsJumpSegment(goal->type))
		{
			// never crouch if the bot is going to jump
			return;
		}

		if (goal->area->HasAttributes(static_cast<int>(NavAttributeType::NAV_MESH_CROUCH)))
		{
			bot->GetControlInterface()->PressCrouchButton(0.25f);
			return;
		}
	}
	
	CNavArea* lastarea = bot->GetLastKnownNavArea();

	if (lastarea && lastarea->HasAttributes(static_cast<int>(NavAttributeType::NAV_MESH_CROUCH)))
	{
		bot->GetControlInterface()->PressCrouchButton(0.25f);
		return;
	}
}

void IMovement::Stop()
{
	auto input = GetBot()->GetControlInterface();
	input->ReleaseForwardButton();
	input->ReleaseBackwardsButton();
	input->ReleaseMoveLeftButton();
	input->ReleaseMoveRightButton();
}

void IMovement::ClimbLadder(const CNavLadder* ladder, CNavArea* dismount)
{
#ifdef EXT_DEBUG
	if (m_ladderFSM.m_ladderState != NOT_USING_LADDER)
	{
		Warning("IMovement::ClimbLadder called while climbing a ladder!\n");
	}
#endif // EXT_DEBUG

	m_ladderFSM.m_ladder = ladder;
	m_ladderFSM.m_ladderExit = dismount;
	m_wasLaunched = false;
	m_ladderFSM.m_ladderIsAligned = false;
	ChangeLadderState(LadderState::APPROACHING_LADDER_UP);

	CBaseBot* bot = GetBot<CBaseBot>();
	
	if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		bot->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 200, 0, 200, "%s CLIMBING LADDER! \n", bot->GetDebugIdentifier());

		m_ladderFSM.m_ladderExit->DrawFilled(255, 0, 255, 255, 5.0f, true);
		NDebugOverlay::Text(m_ladderFSM.m_ladderExit->GetCenter() + Vector(0.0f, 0.0f, navgenparams->step_height), "DISMOUNT AREA!", false, 5.0f);
	}
}

void IMovement::DescendLadder(const CNavLadder* ladder, CNavArea* dismount)
{
	m_ladderFSM.m_ladder = ladder;
	m_ladderFSM.m_ladderExit = dismount;
	m_wasLaunched = false;
	m_ladderFSM.m_ladderIsAligned = false;
	ChangeLadderState(LadderState::APPROACHING_LADDER_DOWN);

	auto bot = GetBot();

	if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		bot->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 200, 0, 200, "%s DESCENDING LADDER! \n", bot->GetDebugIdentifier());

		m_ladderFSM.m_ladderExit->DrawFilled(255, 0, 255, 255, 5.0f, true);
		NDebugOverlay::Text(m_ladderFSM.m_ladderExit->GetCenter() + Vector(0.0f, 0.0f, navgenparams->step_height), "DISMOUNT AREA!", false, 5.0f);
	}
}

void IMovement::Jump()
{
	if (!m_jumpCooldown.IsElapsed())
		return;

	CBaseBot* me = GetBot<CBaseBot>();

	// Cannot start a jump while holding the jump button
	if (IsOnGround() && me->GetControlInterface()->IsPressingJumpButton())
	{
		m_jumpCooldown.Start(sm_navbot_movement_jump_cooldown.GetFloat());
		me->GetControlInterface()->ReleaseJumpButton();

		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(255, 0, 0, "%s REJECTING JUMP: JUMP KEY IS CURRENTLY BEING PRESSED! \n", me->GetDebugIdentifier());
		}

		return;
	}

	m_isJumping = true;
	m_jumpTimer.Start(0.5f);

	me->GetControlInterface()->PressJumpButton();
}

void IMovement::CrouchJump()
{
	if (!m_jumpCooldown.IsElapsed())
	{
		if (GetBot<CBaseBot>()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			GetBot<CBaseBot>()->DebugPrintToConsole(255, 0, 0, "%s CROUCH JUMP REJECTED: JUMP COOLDOWN \n", GetBot<CBaseBot>()->GetDebugIdentifier());
		}

		return;
	}

	CBaseBot* me = GetBot<CBaseBot>();

	// Cannot jump while holding the jump button
	if (IsOnGround() && me->GetControlInterface()->IsPressingJumpButton())
	{
		m_jumpCooldown.Start(0.5f);
		me->GetControlInterface()->ReleaseJumpButton();
		me->GetControlInterface()->ReleaseCrouchButton();

		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(255, 0, 0, "%s REJECTING CROUCH JUMP: JUMP KEY IS CURRENTLY BEING PRESSED! \n", me->GetDebugIdentifier());
		}

		return;
	}

	m_isJumping = true;
	m_jumpTimer.Start(0.5f);

	if (extmanager->GetMod()->GetModSettings()->AllowJumpAssist() && IsOnGround())
	{
		m_doJumpAssist = true;
	}

#ifdef EXT_DEBUG
	me->GetControlInterface()->PressCrouchButton(cvar_dev_jump_hold_time.GetFloat());
	me->GetControlInterface()->PressJumpButton(cvar_dev_jump_hold_time.GetFloat());
#else
	me->GetControlInterface()->PressCrouchButton(1.0f);
	me->GetControlInterface()->PressJumpButton(1.0f);
#endif // EXT_DEBUG
}

void IMovement::DoubleJump()
{
	if (!m_jumpCooldown.IsElapsed())
		return;

	CBaseBot* me = GetBot<CBaseBot>();

	// Cannot jump while holding the jump button
	if (IsOnGround() && me->GetControlInterface()->IsPressingJumpButton())
	{
		m_jumpCooldown.Start(sm_navbot_movement_jump_cooldown.GetFloat());
		me->GetControlInterface()->ReleaseJumpButton();

		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(255, 0, 0, "%s REJECTING DOUBLE JUMP: JUMP KEY IS CURRENTLY BEING PRESSED! \n", me->GetDebugIdentifier());
		}

		return;
	}

	m_isJumping = true;
	m_jumpTimer.Start(1.0f);

	if (extmanager->GetMod()->GetModSettings()->AllowJumpAssist() && IsOnGround())
	{
		m_doJumpAssist = true;
	}

	GetBot()->GetControlInterface()->PressJumpButton(0.1f); // simple jump first

	m_doMidAirCJ.Start(sm_navbot_movement_climb_dj_time.GetFloat());
}

/**
 * @brief Makes the bot jump over a hole on the ground
 * @param landing jump landing target
 * @param forward jump unit vector
*/
void IMovement::JumpAcrossGap(const Vector& landing, const Vector& forward)
{
	// look towards the jump target
	GetBot()->GetControlInterface()->SnapAimAt(landing, IPlayerController::LOOK_MOVEMENT);
	GetBot()->GetControlInterface()->AimAt(landing, IPlayerController::LOOK_MOVEMENT, 1.0f, "Looking at jump over gap landing!");

	if (IsAbleToDoubleJump() && GapJumpRequiresDoubleJump(landing, forward))
	{
		Jump();
		
		m_doMidAirCJ.Start(sm_navbot_movement_gap_dj_time.GetFloat());

		if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			GetBot<CBaseBot>()->DebugPrintToConsole(70, 130, 180, "%s JUMP ACROSS GAP REQUIRES DOUBLE JUMP \n", GetBot<CBaseBot>()->GetDebugIdentifier());
		}
	}
	else
	{
		CrouchJump();
	}

	m_isJumpingAcrossGap = true;
	m_isClimbingObstacle = false;
	m_landingGoal = landing;
	m_isAirborne = false;

	if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		Vector top = GetBot()->GetAbsOrigin();
		top.z += GetMaxJumpHeight();

		NDebugOverlay::VertArrow(GetBot()->GetAbsOrigin(), top, 5.0f, 0, 0, 255, 255, false, 5.0f);
		NDebugOverlay::HorzArrow(top, landing, 5.0f, 0, 255, 0, 255, false, 5.0f);

		GetBot<CBaseBot>()->DebugPrintToConsole(70, 130, 180, "%s JUMP ACROSS GAP AT %3.2f %3.2f %3.2f \n", GetBot<CBaseBot>()->GetDebugIdentifier(), landing.x, landing.y, landing.z);
	}
}

bool IMovement::IsClimbPossible(const Vector& landingGoal, const Vector& landingForward, CBaseEntity* obstacle, const bool isDoubleJump) const
{
	AIPath::SegmentType segtype = isDoubleJump ? AIPath::SegmentType::SEGMENT_CLIMB_DOUBLE_JUMP : AIPath::SegmentType::SEGMENT_CLIMB_UP;
	CBaseBot* me = GetBot<CBaseBot>();
	const CMeshNavigator* nav = me->GetActiveNavigator();

	if (nav)
	{
		float watchForClimbRange = GetHullWidth() * sm_navbot_movement_watch_climb.GetFloat();

		if (!nav->IsDiscontinuityAhead(me, segtype, watchForClimbRange))
		{
			// navigation isn't planning to climb

			if (!IsStuck())
			{
				// not stuck on something, don't try to jump yet
				return false;
			}
		}
	}

	return true;
}

bool IMovement::ClimbUpToLedge(const Vector& landingGoal, const Vector& landingForward, CBaseEntity* obstacle)
{
	if (!IsClimbPossible(landingGoal, landingForward, obstacle, false))
	{
		return false;
	}

	CBaseBot* me = GetBot<CBaseBot>();

	// 60 degress tolerance ( t = cos(deg2rad(60)) )
	if (!me->IsMovingTowards2D(landingGoal, sm_navbot_movement_jump_aligned_dot.GetFloat()))
	{
		// Cheat: bot is not aliged, manually correct their velocity.
		Vector velocity = me->GetAbsVelocity();
		velocity.x = GetRunSpeed() * landingForward.x;
		velocity.y = GetRunSpeed() * landingForward.y;
		me->SetAbsVelocity(velocity);

		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(250, 128, 114, "%s CLIMB UP TO LEDGE: BOT MOTION VECTOR WAS NOT ALIGNED WITH JUMP GOAL. MANUALLY ALIGNED! \n", me->GetDebugIdentifier());
		}
	}

	CrouchJump(); // Always do a crouch jump
	MoveTowards(landingGoal, MOVEWEIGHT_STANDARD_JUMPS);

	m_isClimbingObstacle = true;
	m_isJumpingAcrossGap = false;
	m_landingGoal = landingGoal;
	m_isAirborne = false;

	// low priority look
	me->GetControlInterface()->AimAt(landingGoal, IPlayerController::LOOK_INTERESTING, 0.5f, "Looking at ledge to climb!");

	if (me->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		me->DebugPrintToConsole(70, 130, 180, "%s CLIMB UP TO LEDGE AT %3.2f %3.2f %3.2f \n", me->GetDebugIdentifier(), landingGoal.x, landingGoal.y, landingGoal.z);
	}

	return true;
}

bool IMovement::DoubleJumpToLedge(const Vector& landingGoal, const Vector& landingForward, CBaseEntity* obstacle)
{
	if (!IsClimbPossible(landingGoal, landingForward, obstacle, true))
	{
		return false;
	}

	if (!IsAbleToDoubleJump())
		return false;

	DoubleJump();

	m_isClimbingObstacle = true;
	m_isJumpingAcrossGap = false;
	m_landingGoal = landingGoal;
	m_isAirborne = false;

	// The second jump direction generally requires looking at the direction you want to move
	GetBot<CBaseBot>()->GetControlInterface()->AimAt(landingGoal, IPlayerController::LOOK_MOVEMENT, 0.2f, "Looking at ledge to climb!");

	if (GetBot<CBaseBot>()->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		GetBot<CBaseBot>()->DebugPrintToConsole(70, 130, 180, "%s DOUBLE JUMP TO LEDGE AT %3.2f %3.2f %3.2f \n", GetBot<CBaseBot>()->GetDebugIdentifier(), landingGoal.x, landingGoal.y, landingGoal.z);
	}

	return true;
}

bool IMovement::IsAbleToClimbOntoEntity(edict_t* entity) const
{
	if (entity == nullptr)
	{
		return false;
	}

	if (UtilHelpers::FClassnameIs(entity, "func_door*") == true || UtilHelpers::FClassnameIs(entity, "prop_door*") == true)
	{
		return false; // never climb doors
	}

	return true;
}

bool IMovement::IsAbleToUseOffMeshConnection(OffMeshConnectionType type, const NavOffMeshConnection* connection) const
{
	switch (type)
	{
	case OffMeshConnectionType::OFFMESH_DOUBLE_JUMP:
		return IsAbleToDoubleJump();
	case OffMeshConnectionType::OFFMESH_BLAST_JUMP:
		return IsAbleToBlastJump();
	case OffMeshConnectionType::OFFMESH_GRAPPLING_HOOK:
		return IsAbleToUseGrapplingHook();
	case OffMeshConnectionType::OFFMESH_STRAFE_JUMP:
		return IsAbleToStrafeJump();
	default:
		return true;
	}
}

bool IMovement::IsAscendingOrDescendingLadder()
{
	switch (m_ladderFSM.m_ladderState)
	{
	case IMovement::EXITING_LADDER_UP:
		[[fallthrough]];
	case IMovement::USING_LADDER_UP:
		[[fallthrough]];
	case IMovement::EXITING_LADDER_DOWN:
		[[fallthrough]];
	case IMovement::USING_LADDER_DOWN:
		return true;
	default:
		return false;
	}
}

bool IMovement::IsOnLadder()
{
	return GetBot()->GetMoveType() == MOVETYPE_LADDER;
}

bool IMovement::IsGap(const Vector& pos, const Vector& forward)
{
	trace_t result;
	trace::CTraceFilterNoNPCsOrPlayers filter(GetBot()->GetEntity(), COLLISION_GROUP_NONE);
	Vector start = pos + Vector(0.0f, 0.0f, GetStepHeight());
	// The end Vector originally was using GetMaxJumpHeight()
	// Changed to stepheight so the bots jump over small trenches
	Vector end = pos + Vector(0.0f, 0.0f, -GetStepHeight());
	trace::line(start, end, GetMovementTraceMask(), &filter, result);
	return result.fraction >= 1.0f && !result.startsolid;
}

bool IMovement::IsPotentiallyTraversable(const Vector& from, const Vector& to, float* fraction, const bool now, CBaseEntity** obstacle)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::IsPotentiallyTraversable", "NavBot");
#endif // EXT_VPROF_ENABLED

	float heightdiff = to.z - from.z;
	float jumplimit = GetMaxJumpHeight();

	if (GetMaxDoubleJumpHeight() > jumplimit && IsAbleToDoubleJump())
	{
		jumplimit = GetMaxDoubleJumpHeight();
	}

	if (heightdiff >= jumplimit)
	{
		Vector along = to - from;
		along.NormalizeInPlace();
		if (along.z > GetTraversableSlopeLimit()) // too high, can't climb this ramp
		{
			if (fraction != nullptr)
			{
				*fraction = 0.0f;
			}

			return false;
		}
	}

	trace_t result;
	CMovementTraverseFilter filter(GetBot(), this, now);
	const float hullsize = GetHullWidth() * 0.25f; // use a smaller hull since we won't resolve collisions now
	const float height = GetStepHeight();
	Vector mins(-hullsize, -hullsize, height);
	Vector maxs(hullsize, hullsize, GetCrouchedHullHeight());
	trace::hull(from, to, mins, maxs, GetMovementTraceMask(), &filter, result);

	if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		if (result.DidHit())
		{
			NDebugOverlay::SweptBox(from, to, mins, maxs, vec3_angle, 255, 0, 0, 255, 0.5f);
			NDebugOverlay::Sphere(result.endpos, 24.0f, 255, 0, 255, true, 0.5f);

			auto index = result.GetEntityIndex();

			if (index != -1)
			{
				char message[256];
				ke::SafeSprintf(message, sizeof(message), "Hit Entity %s", UtilHelpers::textformat::FormatEntity(result.m_pEnt));

				NDebugOverlay::Text(result.endpos, message, false, 0.5f);
				META_CONPRINTF("%s IMovement::IsPotentiallyTraversable \n  %s \n", GetBot()->GetDebugIdentifier(), message);
			}
		}
	}

	if (fraction != nullptr)
	{
		*fraction = result.fraction;
	}

	if (obstacle != nullptr)
	{
		*obstacle = result.m_pEnt;
	}

	return result.fraction >= 1.0f && !result.startsolid;
}

bool IMovement::HasPotentialGap(const Vector& from, const Vector& to, float* fraction)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::HasPotentialGap", "NavBot");
#endif // EXT_VPROF_ENABLED

	// get movement fraction
	float traversableFraction = 0.0f;
	IsPotentiallyTraversable(from, to, &traversableFraction, true);

	// Vector end = from + (to - from) * traversableFraction;
	Vector forward = to - from;
	const float length = forward.NormalizeInPlace();
	const float inc = GetHullWidth() * 0.5f;
	Vector start = from;
	Vector delta = inc * forward;

	// compute max loop steps
	std::size_t maxsteps = static_cast<std::size_t>(std::ceil((length + inc) / inc));

	for (std::size_t i = 0; i < maxsteps; i++)
	{
		float f = (inc * i);

		if (IsGap(start, forward))
		{
			if (fraction)
			{
				*fraction = (f - inc) / (length + inc);
			}

			return true;
		}

		start += delta;
	}

	if (fraction)
	{
		*fraction = 1.0f;
	}

	return false;
}

bool IMovement::IsEntityTraversable(CBaseEntity* entity, const bool now) const
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::IsEntityTraversable", "NavBot");
#endif // EXT_VPROF_ENABLED

	const int index = UtilHelpers::IndexOfEntity(entity);

	if (index == 0) // index 0 is the world, always solid
	{
		return false;
	}

	if (UtilHelpers::IsPlayerIndex(index))
	{
		return true; // assume players are walkable since they will either move out of the way or get killed
	}

	// Check special rules
	if (IsEntityNeverTraversable(entity))
	{
		return false;
	}

	const char* classname = gamehelpers->GetEntityClassname(entity);

	if (std::strcmp(classname, "func_door_rotating") == 0)
	{
		int togglestate = static_cast<int>(TOGGLE_STATE::TS_AT_BOTTOM);
		entprops->GetEntProp(entity, Prop_Data, "m_toggle_state", togglestate);

		// Toggle state is at top when a func_door_rotating is open
		if (togglestate == static_cast<int>(TOGGLE_STATE::TS_AT_TOP))
		{
			return false;
		}

		return true;
	}

	// other brush doors, assume walkable.
	if (UtilHelpers::StringMatchesPattern(classname, "func_door*", 0))
	{
		return true;
	}

	if (entprops->HasEntProp(entity, Prop_Data, "m_eDoorState"))
	{
		int doorstate = 0;
		entprops->GetEntProp(index, Prop_Data, "m_eDoorState", doorstate);

		if (doorstate == static_cast<int>(sdkdefs::DoorState_t::DOOR_STATE_OPEN))
		{
			return false; // open doors are obstacles
		}
	}

	if (std::strcmp(classname, "func_brush") == 0)
	{
		entities::HFuncBrush brush(gamehelpers->EdictOfIndex(index));
		auto solidity = brush.GetSolidity();
		
		switch (solidity)
		{
		case entities::HFuncBrush::BRUSHSOLID_TOGGLE:
		{
			// Consider as passable if FSOLID_NOT_SOLID is set.
			return (reinterpret_cast<IServerUnknown*>(entity)->GetCollideable()->GetSolidFlags() & FSOLID_NOT_SOLID) != 0;
		}
		case entities::HFuncBrush::BRUSHSOLID_NEVER:
			return true;
		case entities::HFuncBrush::BRUSHSOLID_ALWAYS:
			[[fallthrough]];
		default:
			return false;
		}
	}

	if (now)
	{
		return false;
	}

	constexpr int queryflags = CBaseBot::BREAKQUERYFLAG_NOEXPLOSIVES;

	return GetBot()->IsAbleToBreak(entity, queryflags);
}

bool IMovement::IsEntityNeverTraversable(CBaseEntity* entity) const
{
	// while they're breakable most of the time, the bot should always try to avoid them while pathing
	if (UtilHelpers::FClassnameIs(entity, "prop_phys*"))
	{
		return true;
	}

	return false;
}

bool IMovement::IsEntityAnObstacle(CBaseEntity* entity) const
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::IsEntityAnObstacle", "NavBot");
#endif // EXT_VPROF_ENABLED
	/*
	* Used by the navigator to determine if the given entity is an obstacle.
	* If this returns true, the navigator will check if the entity can be used or broken by the bot.
	*/

	int index = UtilHelpers::IndexOfEntity(entity);

	if (index == 0)
	{
		return true; // always collide with the world
	}

	if (modhelpers->IsPlayer(entity))
	{
		return false; // assume players aren't obstacles, bots will most likely attack them anyway if they're enemies
	}

	if (modhelpers->IsCombatCharacter(entity))
	{
		return false; // don't consider NPCs as obstacles
	}

	if (modhelpers->IsBreakableExplosive(entity))
	{
		return false; // don't break explosives near the bot
	}

#if 0 // disabled, should be the same as func_door
	const char* classname = gamehelpers->GetEntityClassname(entity);

	if (std::strcmp(classname, "func_door_rotating") == 0)
	{
		int togglestate = static_cast<int>(TOGGLE_STATE::TS_AT_BOTTOM);
		entprops->GetEntProp(entity, Prop_Data, "m_toggle_state", togglestate);

		// Toggle state is at top when a func_door_rotating is open
		if (togglestate == static_cast<int>(TOGGLE_STATE::TS_AT_TOP))
		{
			return false;
		}
	}
#endif // 0

	// m_bDoorGroup is exclusive to the brush based doors (and func_water).
	if (entprops->HasEntProp(entity, Prop_Data, "m_bDoorGroup"))
	{
		int togglestate = static_cast<int>(TOGGLE_STATE::TS_AT_BOTTOM);
		entprops->GetEntProp(entity, Prop_Data, "m_toggle_state", togglestate);

		if (togglestate == static_cast<int>(TOGGLE_STATE::TS_AT_TOP) || togglestate == static_cast<int>(TOGGLE_STATE::TS_GOING_UP))
		{
			// don't try to open doors that are already open
			return false;
		}
	}

	// Detect prop_door_rotating via it's unique m_eDoorState datamap property.
	if (entprops->HasEntProp(entity, Prop_Data, "m_eDoorState"))
	{
		int doorstate = 0;
		entprops->GetEntProp(entity, Prop_Data, "m_eDoorState", doorstate);

		// open doors aren't an obstacle, they aren't considered traversable so the bot navigator will try to walk around them
		switch (static_cast<sdkdefs::DoorState_t>(doorstate))
		{
		case sdkdefs::DoorState_t::DOOR_STATE_OPEN:
			[[fallthrough]];
		case sdkdefs::DoorState_t::DOOR_STATE_OPENING:
			return false;
		default:
			break;
		}
	}

	return true;
}

bool IMovement::IsOnGround()
{
	// ground ent was not being realiable for some reason.
	// return GetBot()->GetGroundEntity() != nullptr;
	// TO-DO: See if it's worth to cache the m_fFlags pointer
	int flags = 0;
	entprops->GetEntProp(GetBot<CBaseBot>()->GetEntity(), Prop_Send, "m_fFlags", flags);
	return (flags & FL_ONGROUND) != 0;
}

bool IMovement::IsCompletelyCrouched() const
{
	// m_bDucked seems reliable, at least on the modern SDK 2013
	// Could try changing to checking FL_DUCKING flag

	bool result = false;
	entprops->GetEntPropBool(GetBot<CBaseBot>()->GetEntity(), Prop_Send, "m_bDucked", result);
	return result;
}

bool IMovement::IsInCrouchTransition() const
{
	bool result = false;
	entprops->GetEntPropBool(GetBot<CBaseBot>()->GetEntity(), Prop_Send, "m_bDucking", result);
	return result;
}

/**
 * @brief Checks if a request for movement has been made recently
 * @param time Max time in seconds to consider a movement request
 * @return true if a request was made, false otherwise
*/
bool IMovement::IsAttemptingToMove(const float time) const
{
	return m_stuck.movementrequesttimer.HasStarted() && m_stuck.movementrequesttimer.IsLessThen(time);
}

float IMovement::GetStuckDuration() const
{
	if (m_stuck.isstuck)
	{
		return m_stuck.stucktimer.GetElapsedTime();
	}

	return 0.0f;
}

void IMovement::ClearStuckStatus(const char* reason)
{
	m_stuck.ClearStuck(GetBot()->GetAbsOrigin());

	if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		GetBot()->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 255, 200, 200, "ClearStuckStatus: %s \n", reason ? reason : "");
	}
}

bool IMovement::IsAreaTraversable(const CNavArea* area) const
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::IsAreaTraversable", "NavBot");
#endif // EXT_VPROF_ENABLED

	CBaseBot* bot = GetBot<CBaseBot>();

	if (area->IsBlocked(bot->GetCurrentTeamIndex()))
	{
		return false;
	}

	if (IsDeadArea(area))
	{
		return false;
	}

	return true;
}

void IMovement::AdjustPathCrossingPoint(const CNavArea* fromArea, const CNavArea* toArea, const Vector& fromPos, Vector* crosspoint)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::AdjustPathCrossingPoint", "NavBot");
#endif // EXT_VPROF_ENABLED

	// Compute a direction vector point towards the crossing point
	Vector forward = (*crosspoint - fromPos);
	forward.z = 0.0f;
	forward.NormalizeInPlace();
	Vector left(-forward.y, forward.x, 0.0f);

	if (left.IsZero())
	{
		return;
	}

	trace::CTraceFilterNoNPCsOrPlayers filter(GetBot()->GetEntity(), COLLISION_GROUP_NONE);
	trace_t result;
	float hullwidth = GetHullWidth();
	Vector mins(-hullwidth, -hullwidth, GetStepHeight());
	Vector maxs(hullwidth, hullwidth, GetStandingHullHeight());
	const Vector& endPos = *crosspoint;
	
	trace::hull(fromPos, endPos, mins, maxs, GetMovementTraceMask(), &filter, result);

	if (!result.DidHit())
	{
		return; // no collision
	}

	if (GetBot()->IsDebugging(BOTDEBUG_PATH))
	{
		NDebugOverlay::SweptBox(fromPos, endPos, mins, maxs, vec3_angle, 255, 0, 0, 255, 0.2f);
	}

	// direct path is blocked, try left first

	trace::hull(fromPos, endPos + (left * hullwidth), mins, maxs, GetMovementTraceMask(), &filter, result);

	if (!result.DidHit())
	{
		*crosspoint = endPos + (left * hullwidth);

		if (GetBot()->IsDebugging(BOTDEBUG_PATH))
		{
			NDebugOverlay::SweptBox(fromPos, *crosspoint, mins, maxs, vec3_angle, 0, 255, 0, 255, 0.2f);
		}

		return;
	}

	// try right
	trace::hull(fromPos, endPos + (left * -hullwidth), mins, maxs, GetMovementTraceMask(), &filter, result);

	if (!result.DidHit())
	{
		*crosspoint = endPos + (left * -hullwidth);

		if (GetBot()->IsDebugging(BOTDEBUG_PATH))
		{
			NDebugOverlay::SweptBox(fromPos, *crosspoint, mins, maxs, vec3_angle, 0, 255, 0, 255, 0.2f);
		}

		return;
	}
}

void IMovement::TryToUnstuck()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::TryToUnstuck", "NavBot");
#endif // EXT_VPROF_ENABLED

	CBaseBot* bot = GetBot<CBaseBot>();

	if (bot->IsOnLadder())
	{
		if (m_ladderFSM.m_ladderState == NOT_USING_LADDER)
		{
			// bot got stuck on a ladder
			CNavArea* area = bot->GetLastKnownNavArea();

			if (area != nullptr)
			{
				bot->GetControlInterface()->AimAt(area->GetCenter(), IPlayerController::LOOK_CRITICAL, 0.2f, "Stuck on Ladder");
				Jump();
				bot->GetControlInterface()->PressUseButton();
			}
		}
		else if (m_ladderFSM.m_ladderState == IMovement::LadderState::USING_LADDER_UP)
		{
			/*
				* If going up a ladder, the bot may get stuck near the top if the ladder is inside a vent (IE: in cs_assault).
				* Do a trace to see if there is anything blocking player movement above, if yes, crouch.
			*/

			Vector start = bot->GetAbsOrigin();
			Vector end = start;
			end.z += (GetStandingHullHeight() * 2.0f);
			trace_t tr;
			trace::line(start, end, MASK_PLAYERSOLID, bot->GetEntity(), COLLISION_GROUP_PLAYER, tr);

			if (tr.fraction < 1.0f)
			{
				bot->GetControlInterface()->PressCrouchButton(0.5f);
			}
		}

		return;
	}

	// Jumping in these states will probably cause more issues than fix then, don't try to do anything.
	if (m_isJumping || m_isJumpingAcrossGap || m_isClimbingObstacle || m_isUsingCatapult || IsUsingElevator())
	{
		return;
	}

	if (!IsOnGround())
	{
		return;
	}

	const CModSettings* modsettings = extmanager->GetMod()->GetModSettings();

	if (!IsBreakingObstacle())
	{
		CBaseEntity* pGroundEntity = bot->GetGroundEntity();

		if (pGroundEntity)
		{
			entities::HBaseEntity groundent{ pGroundEntity };

			// not world ent
			if (groundent.GetIndex() != 0)
			{
				if (bot->IsAbleToBreak(pGroundEntity))
				{
					BreakObstacle(pGroundEntity);
					return;
				}
			}
		}

		if (modsettings->AllowUnstuckCheats())
		{
			if (modsettings->AllowUnstuckTeleport() && sdkcalls->IsTeleportAvailable() && m_stuck.counter >= modsettings->GetUnstuckTeleportThreshold())
			{
				CMeshNavigator* path = bot->GetActiveNavigator();

				if (path && path->GetGoalSegment())
				{
					UnstuckTeleport(bot, path, path->GetGoalSegment());
					return;
				}
			}
		}
	}

	Vector start = bot->GetEyeOrigin();
	Vector end(start.x, start.y, start.z + 64.0f);
	trace::CTraceFilterNoNPCsOrPlayers filter(bot->GetEntity(), COLLISION_GROUP_PLAYER_MOVEMENT);
	trace_t tr;
	trace::line(start, end, MASK_PLAYERSOLID, &filter, tr);

	if (!tr.DidHit())
	{
		if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			debugoverlay->AddLineOverlay(start, end, 0, 128, 0, true, 3.0f);
			bot->DebugPrintToConsole(255, 69, 0, "%s IMovement::TryToUnstuck No obstacle on top, crouch jumping! \n", bot->GetDebugIdentifier());
		}

		CrouchJump();
		return;
	}

	// Sometimes the bot gets stuck while going up a ladder that requires crouching to exit. Jumping generally unstucks the bot.
	if (IsCompletelyCrouched())
	{
		Jump();
		return;
	}
}

void IMovement::ObstacleOnPath(CBaseEntity* obstacle, const Vector& goalPos)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::ObstacleOnPath", "NavBot");
#endif // EXT_VPROF_ENABLED

	// Wait for the bot to be actually stuck by the obstacle, prevents excessive jumping on slope/ramps
	if (GetGroundSpeed() > 16.0f)
	{
		return;
	}

	Vector mins(-8, -8, -8);
	Vector maxs(8, 8, 4);
	CBaseBot* me = GetBot();
	Vector start = me->GetAbsOrigin();
	Vector end = goalPos;
	end.z = start.z;

	trace::CTraceFilterNoNPCsOrPlayers filter(GetBot()->GetEntity(), COLLISION_GROUP_PLAYER_MOVEMENT);
	trace_t tr;
	trace::hull(start, end, mins, maxs, MASK_PLAYERSOLID, &filter, tr);

	if (!tr.startsolid && tr.fraction >= 0.9999f)
	{
		if (extmanager->GetMod()->GetModSettings()->AllowUnstuckCheats())
		{
			// Cheat: Align the bot velocity to help them clear the jump
			Vector forward = (goalPos - start);
			forward.z = 0.0f;
			forward.NormalizeInPlace();
			Vector velocity = me->GetAbsVelocity();
			velocity.x = GetRunSpeed() * forward.x;
			velocity.y = GetRunSpeed() * forward.y;
			me->SetAbsVelocity(velocity);
		}

		// Nothing ahead around eye level, JUMP!
		CrouchJump();

		if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			NDebugOverlay::SweptBox(start, end, mins, maxs, vec3_angle, 0, 156, 0, 255, 0.3f);
			GetBot()->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 200, 255, 200, "%s IMovement::ObstacleOnPath CLEAR \nGoal: <%3.2f, %3.2f, %3.2f> \n", GetBot()->GetDebugIdentifier(), goalPos.x, goalPos.y, goalPos.z);
		}
	}
	else
	{
		if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			NDebugOverlay::SweptBox(start, end, mins, maxs, vec3_angle, 255, 0, 0, 255, 0.3f);
			GetBot()->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 200, 255, 200, "%s IMovement::ObstacleOnPath NOT CLEAR \nGoal: <%3.2f, %3.2f, %3.2f> \n", GetBot()->GetDebugIdentifier(), goalPos.x, goalPos.y, goalPos.z);
		}
	}
}

bool IMovement::IsUsingElevator() const
{
	return m_elevator != nullptr;
}

void IMovement::UseElevator(const CNavElevator* elevator, const CNavArea* from, const CNavArea* to)
{
	if (from->GetMyElevatorFloor() == nullptr || to->GetMyElevatorFloor() == nullptr)
	{
		return;
	}

	CBaseBot* bot = GetBot();
	m_elevator = elevator;
	m_fromFloor = from->GetMyElevatorFloor();
	m_toFloor = to->GetMyElevatorFloor();
	m_elevatorTimeout.Invalidate();

	if (elevator->GetNumRiders() >= m_fromFloor->max_riders)
	{
		m_elevatorState = ElevatorState::WAIT_ELEVATOR_FULL;
	}
	else
	{
		m_elevatorState = ElevatorState::MOVE_TO_WAIT_POS;
		// 1 minute for each number of supported riders
		elevator->OperateElevator(bot, 60.0f * m_fromFloor->max_riders);
		elevator->AddRider();

		if (!elevator->IsOperator(bot))
		{
			elevator->WaitForRider(3.0f);
		}
	}
	
	SetDesiredSpeed(GetRunSpeed() * IMovement::ELEV_MOVESPEED_SCALE);

	if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		bot->DebugPrintToConsole(255, 105, 180, "%s Use Elevator #%i to go from area #%i to area #%i! Max riders on this floor: %i\n", 
			bot->GetDebugIdentifier(), m_elevator->GetID(), from->GetID(), to->GetID(), m_fromFloor->max_riders);
	}
}

bool IMovement::BreakObstacle(CBaseEntity* obstacle)
{
	if (!obstacle)
	{
		return false;
	}

	int index = gamehelpers->EntityToBCompatRef(obstacle);

	// Don't break worldspawn
	if (index == 0) { return false; }

	constexpr auto MIN_DAMAGE = 45.0f;
	int health = UtilHelpers::GetEntityHealth(UtilHelpers::IndexOfEntity(obstacle));
	float timeout = (static_cast<float>(health) / MIN_DAMAGE) + 2.0f;

	m_obstacleBreakData.m_obstacleEntity = obstacle;
	m_obstacleBreakData.m_isBreakingObstacle = true;
	m_obstacleBreakData.m_obstacleBreakTimeout.Start(timeout);
	m_obstacleBreakData.m_checkLOSTimer.Start(ObstacleBreakData::LOS_CHECK_INTERVAL);
	m_obstacleBreakData.m_initialPosition = UtilHelpers::getWorldSpaceCenter(obstacle);

	if (GetBot<CBaseBot>()->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		GetBot<CBaseBot>()->DebugPrintToConsole(0, 255, 255, "%s BREAKING OBSTACLE %s HEALTH %i TIMEOUT %g POSITION %s\n", 
			GetBot<CBaseBot>()->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(obstacle), health, timeout, 
			UtilHelpers::textformat::FormatVector(m_obstacleBreakData.m_initialPosition));
	}

	return true;
}

bool IMovement::IsUseableObstacle(CBaseEntity* entity, CBaseEntity** useTarget, int parentDepth)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::IsUseableObstacle", "NavBot");
#endif // EXT_VPROF_ENABLED

	const char* classname = gamehelpers->GetEntityClassname(entity);

	if (entprops->HasEntProp(entity, Prop_Data, "m_bDoorGroup"))
	{


		int spawnflags = 0;
		entprops->GetEntProp(entity, Prop_Data, "m_spawnflags", spawnflags);

		if (sdk::IsBitSet(spawnflags, sdk::doors::SF_DOOR_PUSE))
		{
			return true;
		}

		CBaseEntity* button = CheckIfDoorIsOpenByButtons(entity);

		if (button)
		{
			*useTarget = button;
			return true;
		}

		return false;
	}
	
	if (entprops->HasEntProp(entity, Prop_Data, "m_eDoorState"))
	{
		int state = 0;
		entprops->GetEntProp(entity, Prop_Data, "m_eDoorState", state);

		// closed and ajar doors should be open
		switch (static_cast<sdkdefs::DoorState_t>(state))
		{
		case sdkdefs::DoorState_t::DOOR_STATE_CLOSED:
			[[fallthrough]];
		case sdkdefs::DoorState_t::DOOR_STATE_AJAR:
			return true;
		default:
			return false;
		}
	}

	// Some maps uses prop_dynamic on doors, these doesn't have any open/closed state.
	// However sometimes the entity is parented to a door
	if (parentDepth == 0 && std::strncmp(classname, "prop_dynamic", 12) == 0)
	{
		CBaseEntity* parent = nullptr;
		entprops->GetEntPropEnt(entity, Prop_Data, "m_hParent", nullptr, &parent);

		if (parent != nullptr)
		{
			return IsUseableObstacle(parent, useTarget, parentDepth + 1);
		}
	}

	// Query map specific settings
	if (TheNavMesh->GetMapSettings()->IsUseableObstacle(entity, useTarget))
	{
		return true;
	}

	return false;
}

bool IMovement::UseCatapult(const Vector& start, const Vector& landing)
{
	m_catapultStartPosition = start;
	m_landingGoal = landing;
	m_isUsingCatapult = true;
	m_catapultCorrectVelocityTimer.Invalidate();
	Vector lookat = start;
	lookat.z += navgenparams->human_eye_height;
	GetBot<CBaseBot>()->GetControlInterface()->AimAt(lookat, IPlayerController::LOOK_MOVEMENT, 0.25f, "Looking at catapult!");

	if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		GetBot()->DebugPrintToConsole(255, 105, 180, "%s USE CATAPULT FROM %g %g %g TO %g %g %g!\n", GetBot()->GetDebugIdentifier(),
			start.x, start.y, start.z, landing.x, landing.y, landing.z);
		debugoverlay->AddLineOverlay(start, landing, 255, 165, 0, true, 15.0f);
	}

	return true;
}

bool IMovement::DoStrafeJump(const Vector& start, const Vector& end)
{
	constexpr auto DEBUG_ARROW_WIDTH = 4.0f;
	m_sjEndPoint = end;
	bool result = CalculateStrafeJumpMidPoint(start, end);

	if (result)
	{
		SetDesiredSpeed(GetRunSpeed());
		MoveTowards(start, MOVEWEIGHT_PRIORITY);
		m_strafeJumpState = StrafeJumpState::STRAFEJUMP_INIT;

		if (GetBot<CBaseBot>()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			NDebugOverlay::HorzArrow(start, m_sjMidPoint, DEBUG_ARROW_WIDTH, 0, 180, 0, 255, true, 5.0f);
			NDebugOverlay::HorzArrow(m_sjMidPoint, end, DEBUG_ARROW_WIDTH, 0, 180, 0, 255, true, 5.0f);
		}
	}

	return result;
}

void IMovement::OnDoneBreakingObstacle(CBaseEntity* obstacle, const bool istimedout)
{
	CBaseBot* me = GetBot<CBaseBot>();

	if (me->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		me->DebugPrintToConsole(255, 255, 0, "%s DONE BREAKING OBSTACLE %s. IS TIME OUT: %s \n",
			me->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(obstacle), istimedout ? "YES" : "NO");
	}

	if (extmanager->GetMod()->GetModSettings()->ShouldUseMovementBreakAssist())
	{
		if (istimedout && obstacle)
		{
			CBaseEntity* myentity = me->GetEntity();
			variant_t emptyvariant;

			UtilHelpers::io::FireInput(obstacle, "InputBreak", myentity, myentity, emptyvariant);
		}
	}

	m_obstacleBreakData.Reset();
	me->GetControlInterface()->ReleaseAllAttackButtons();
}

bool IMovement::RequestMovementTypeChange(MovementType type, MovementRequestPriority priority, float duration, const bool autoReset, const char* reason)
{
	CBaseBot* me = GetBot<CBaseBot>();

	if (!m_MTRequestTimer.IsElapsed() && priority < m_lastMTRequestPriority)
	{
		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(255, 0, 0, "%s MOVEMENT TYPE CHANGE REQUEST DENIED! TYPE: \"%s\" PRIORITY: \"%s\" DURATION: %3.2f REASON: %s \n",
				me->GetDebugIdentifier(), 
				IMovement::MovementTypeToString(type),
				IMovement::MovementRequestPriorityTypeToString(priority),
				duration,
				reason != nullptr ? reason : "");
		}

		return false;
	}

	// if the current type is the request type, just update the timer and the priority
	if (GetMovementType() == type)
	{
		m_lastMTRequestPriority = priority;
		m_MTRequestTimer.Start(duration);
		m_autoResetMT = autoReset;
		return true;
	}

	if (me->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		me->DebugPrintToConsole(255, 0, 0, "%s MOVEMENT TYPE CHANGED! OLD TYPE: \"%s\" NEW TYPE: \"%s\" PRIORITY: \"%s\" DURATION: %3.2f REASON: %s \n",
			me->GetDebugIdentifier(),
			IMovement::MovementTypeToString(GetMovementType()),
			IMovement::MovementTypeToString(type),
			IMovement::MovementRequestPriorityTypeToString(priority),
			duration,
			reason != nullptr ? reason : "");
	}

	m_lastMTRequestPriority = priority;
	m_MTRequestTimer.Start(duration);
	m_autoResetMT = autoReset;
	ChangeMovementType(type);

	return true;
}

void IMovement::AddDeadArea(const CNavArea* area, const float duration)
{
	if (duration > 0.0f)
	{
		float time = gpGlobals->curtime + duration;
		m_deadAreas.insert_or_assign(area->GetID(), time);
	}
	else
	{
		m_deadAreas.insert_or_assign(area->GetID(), -1.0f);
	}
}

void IMovement::AddCostModArea(const CNavArea* area, const float costMult, const float duration)
{
	if (duration > 0.0f)
	{
		float time = gpGlobals->curtime + duration;
		m_costModAreas.insert_or_assign(area->GetID(), std::make_pair(costMult, time));
	}
	else
	{
		m_costModAreas.insert_or_assign(area->GetID(), std::make_pair(costMult, -1.0f));
	}
}

void IMovement::RemoveCostModArea(const CNavArea* area)
{
	m_costModAreas.erase(area->GetID());
}

bool IMovement::IsDeadArea(const CNavArea* area) const
{
	return m_deadAreas.find(area->GetID()) != m_deadAreas.end();
}

void IMovement::RemoveDeadArea(const CNavArea* area)
{
	m_deadAreas.erase(area->GetID());
}

void IMovement::GetCostMod(const CNavArea* area, float& cost) const
{
	auto it = m_costModAreas.find(area->GetID());

	if (it != m_costModAreas.end())
	{
		cost *= it->first;
	}
}

void IMovement::UsePushLadder(const bool goingup, const Vector& destination)
{
	if (m_pushLadderData.IsActive()) { return; }

	m_pushLadderData.Start(goingup, destination);

	CBaseBot* bot = GetBot<CBaseBot>();
	Vector origin = bot->GetAbsOrigin();
	float distance = (origin - destination).Length();
	float maxtime = std::max(5.0f, ((distance / 100.0f) + 3.0f));
	m_pushLadderData.StartTimer(maxtime);
	bot->GetCombatInterface()->StopLookingAround(maxtime);

	if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		bot->DebugPrintToConsole(0, 127, 127, "%s STARTED USING PUSH LADDER! GOING UP <%s> GOAL <%s> \n", 
			bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatBool(goingup), UtilHelpers::textformat::FormatVector(destination));
	}
}

void IMovement::DoSimpleObstacleScan(const float scanRange, const Vector* dir, const float traceSize)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::DoSimpleObstacleScan", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (!m_simpleObstacleScanCooldown.IsElapsed())
	{
		return;
	}

	if (IsBreakingObstacle()) { return; }

	CBaseBot* bot = GetBot<CBaseBot>();
	float sxy, sz;

	if (traceSize >= 1.0f)
	{
		sxy = traceSize;
		sz = traceSize;
	}
	else
	{
		sxy = (GetHullWidth() * 0.5f) - 1.0f;
		sz = (GetStandingHullHeight() * 0.5f);
	}

	Vector traceMins(-sxy, -sxy, -sz);
	Vector traceMaxs(sxy, sxy, sz);
	Vector eyePos = bot->GetEyeOrigin();
	Vector endPos;

	if (dir != nullptr)
	{
		endPos = eyePos + ((*dir) * scanRange);
	}
	else
	{
		Vector forward;
		bot->EyeVectors(&forward);
		endPos = eyePos + (forward * scanRange);
	}

	trace::CTraceFilterSimple filter(bot->GetEntity(), COLLISION_GROUP_NONE);
	trace_t tr;
	trace::hull(eyePos, endPos, traceMins, traceMaxs, MASK_SOLID, &filter, tr);

	if (tr.DidHit() && tr.m_pEnt != nullptr && tr.DidHitNonWorldEntity())
	{
		if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			NDebugOverlay::SweptBox(eyePos, tr.endpos, traceMins, traceMaxs, QAngle(0.0f, 0.0f, 0.0f), 255, 0, 0, 60, 2.0f);
			bot->DebugPrintToConsole(255, 255, 0, "%s IMovement::DoSimpleObstacleScan HIT %s\n", bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(tr.m_pEnt));
		}

		CBaseEntity* dummy = nullptr;

		if (IsUseableObstacle(tr.m_pEnt, &dummy))
		{
			bot->GetControlInterface()->PressUseButton();
			m_simpleObstacleScanCooldown.Start(3.0f);
			return;
		}

		if (bot->IsAbleToBreak(tr.m_pEnt))
		{
			BreakObstacle(tr.m_pEnt);
			m_simpleObstacleScanCooldown.Start(3.0f);
			return;
		}
	}
	else
	{
		if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			NDebugOverlay::SweptBox(eyePos, tr.endpos, traceMins, traceMaxs, QAngle(0.0f, 0.0f, 0.0f), 0, 200, 0, 60, 0.5f);
		}
	}

	m_simpleObstacleScanCooldown.Start(0.5f);
}

bool IMovement::IsEntityInIgnoreList(CBaseEntity* entity) const
{
	if (m_ignoredEntities.empty()) { return false; }
	if (entity == nullptr) { return false; }

	for (auto& [ehandle, timer] : m_ignoredEntities)
	{
		if (timer.IsElapsed())
		{
			continue;
		}

		if (ehandle.Get() == entity)
		{
			return true;
		}
	}

	return false;
}

void IMovement::AddEntityToIgnoreList(CBaseEntity* entity, float duration, bool update)
{
	if (entity == nullptr) { return; }
	if (duration <= 0.1f) { return; }

	if (GetBot()->IsDebugging(BOTDEBUG_MISC))
	{
		GetBot()->DebugPrintToConsole(255, 165, 0, "%s ENTITY %s ADDED TO IGNORE LIST!\n", GetBot()->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(entity));
	}

	for (auto& [ehandle, timer] : m_ignoredEntities)
	{
		if (ehandle.Get() == entity)
		{
			if (!update)
			{
				return;
			}

			timer.Start(duration);
			return;
		}
	}

	auto& [ehandle, timer] = m_ignoredEntities.emplace_back();
	ehandle.Set(entity);
	timer.Start(duration);
}

static void LogStuck(const CBaseBot* bot, const int count)
{
	if (!sm_navbot_movement_stuck_log.GetBool()) { return; }

	namespace tf = UtilHelpers::textformat;
	char strArea[32];
	std::memset(strArea, 0, sizeof(strArea));

	CNavArea* area = bot->GetLastKnownNavArea();

	if (area)
	{
		ke::SafeSprintf(strArea, sizeof(strArea), "Area #%u", area->GetID());
	}
	else
	{
		ke::SafeStrcpy(strArea, sizeof(strArea), "NULL LAST KNOWN NAV AREA");
	}

	Vector pos = bot->GetAbsOrigin();
	smutils->LogError(myself, "Bot \"%s\" got stuck at <%s>. Consecutive stuck events: %i, %s", 
		bot->GetClientName(), tf::FormatVector(pos), count, strArea);
}

void IMovement::StuckMonitor()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::StuckMonitor", "NavBot");
#endif // EXT_VPROF_ENABLED

	CBaseBot* bot = GetBot<CBaseBot>();
	Vector origin = bot->GetAbsOrigin();
	constexpr auto STUCK_RADIUS = 100.0f; // distance the bot has to move to consider not stuck

	if (!bot->IsAlive())
	{
		return;
	}

	if (m_ladderFSM.IsWaiting())
	{
		// not stuck, waiting on a ladder
		m_stuck.UpdateNotStuck(origin);
		return;
	}

	// These have timeout timers, don't send stuck events.
	if (IsUsingElevator() || IsBreakingObstacle())
	{
		m_stuck.UpdateNotStuck(origin);
		return;
	}

	// bot hasn't moved in a while. A bot can't be stuck if it doesn't want to move
	if (m_stuck.IsIdle())
	{
		m_stuck.UpdateNotStuck(origin);
		return;
	}

	if (m_stuck.isstuck)
	{
		// bot is stuck
		if (bot->IsRangeGreaterThan(m_stuck.GetStuckPos(), STUCK_RADIUS))
		{
			ClearStuckStatus("Stuck Monitor: No longer stuck.");
			bot->OnUnstuck();
			m_stuck.UpdateNotStuck(origin);

			if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
			{
				bot->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 200, 255, 200, "%s UNSTUCK! \n", bot->GetDebugIdentifier());
				NDebugOverlay::Circle(m_stuck.GetStuckPos() + Vector(0.0f, 0.0f, 5.0f), QAngle(-90.0f, 0.0f, 0.0f), 5.0f, 0, 255, 0, 255, true, 1.0f);
			}
		}
		else
		{
			if (m_stuck.stuckrechecktimer.IsElapsed())
			{
				m_stuck.stuckrechecktimer.Start(1.0f);

				// resend stuck event
				bot->OnStuck();
				TryToUnstuck();
				m_stuck.counter++; // still stuck, increase counter
				LogStuck(bot, m_stuck.counter);
#ifndef NO_SOURCEPAWN_API
				extmanager->SMAPI_OnBotStuck(bot->GetIndex(), m_stuck.counter);
#endif // !NO_SOURCEPAWN_API

				if (m_stuck.counter > extmanager->GetMod()->GetModSettings()->GetStuckSuicideThreshold())
				{
					smutils->LogMessage(myself, "Bot \"%s\" suicided due to being stuck for too long. %g %g %g", bot->GetClientName(), origin.x, origin.y, origin.z);
					bot->DelayedFakeClientCommand("kill");
					ClearStuckStatus("Kill command sent."); // don't spam the log files
				}

				if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
				{
					bot->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 200, 255, 200, "%s STILL STUCK AT %g %g %g! \n", bot->GetDebugIdentifier(), origin.x, origin.y, origin.z);
					NDebugOverlay::Circle(m_stuck.GetStuckPos() + Vector(0.0f, 0.0f, 5.0f), QAngle(-90.0f, 0.0f, 0.0f), 5.0f, 255, 0, 0, 255, true, 1.0f);
				}
			}
		}
	}
	else // bot is NOT stuck
	{
		if (bot->IsRangeGreaterThan(m_stuck.GetStuckPos(), STUCK_RADIUS))
		{
			// bot moved, update position
			m_stuck.UpdateNotStuck(origin);
		}
		else
		{
			float minspeed = GetMinimumMovementSpeed() / 4.0f;
			float mintimeforstuck = STUCK_RADIUS / minspeed;

			if (m_stuck.stucktimer.IsGreaterThen(mintimeforstuck))
			{
				// bot is taking too long to move, consider it stuck
				m_stuck.Stuck(bot);
				bot->OnStuck();
				TryToUnstuck();
				LogStuck(bot, m_stuck.counter);
#ifndef NO_SOURCEPAWN_API
				extmanager->SMAPI_OnBotStuck(bot->GetIndex(), m_stuck.counter);
#endif // !NO_SOURCEPAWN_API

				if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
				{
					bot->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 200, 255, 200, "%s GOT STUCK AT %g %g %g! \n", bot->GetDebugIdentifier(), origin.x, origin.y, origin.z);
					NDebugOverlay::Circle(origin + Vector(0.0f, 0.0f, 5.0f), QAngle(-90.0f, 0.0f, 0.0f), 5.0f, 255, 0, 0, 255, true, 1.0f);
				}
			}
		}
	}
}

void IMovement::TraverseLadder()
{
	if (IsBreakingObstacle())
	{
		// stop ladder logic if the bot is breaking an obstacle in their path
		return;
	}

	if (LadderHandleEnemy())
	{
		// Focus on the enemy
		return;
	}

	LadderState newState;

	switch (m_ladderFSM.GetState())
	{
	case IMovement::APPROACHING_LADDER_UP:
		newState = ApproachUpLadder();
		break;
	case IMovement::EXITING_LADDER_UP:
		newState = DismountLadderTop();
		break;
	case IMovement::USING_LADDER_UP:
		newState = UseLadderUp();
		break;
	case IMovement::APPROACHING_LADDER_DOWN:
		newState = ApproachDownLadder();
		break;
	case IMovement::EXITING_LADDER_DOWN:
		newState = DismountLadderBottom();
		break;
	case IMovement::USING_LADDER_DOWN:
		newState = UseLadderDown();
		break;
	default:
		return;
	}

	if (newState != m_ladderFSM.GetState())
	{
		CBaseBot* me = GetBot<CBaseBot>();

		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(255, 255, 0, "%s LADDER STATE CHANGED FROM %i TO %i \n", me->GetDebugIdentifier(), static_cast<int>(m_ladderFSM.GetState()), static_cast<int>(newState));
		}

		ChangeLadderState(newState);
	}
}

void IMovement::ElevatorUpdate()
{
	if (m_elevatorState == NOT_USING_ELEVATOR)
	{
		return;
	}

	ElevatorState initialState = m_elevatorState;

	switch (m_elevatorState)
	{
	case IMovement::MOVE_TO_WAIT_POS:
		m_elevatorState = EState_MoveToWaitPosition();
		break;
	case IMovement::WAIT_ELEVATOR_FULL:
		m_elevatorState = EState_WaitElevatorFull();
		break;
	case IMovement::CALL_ELEVATOR:
		m_elevatorState = EState_CallElevator();
		break;
	case IMovement::WAIT_FOR_ELEVATOR:
		m_elevatorState = EState_WaitForElevator();
		break;
	case IMovement::ENTER_ELEVATOR:
		m_elevatorState = EState_EnterElevator();
		break;
	case IMovement::OPERATE_ELEVATOR:
		m_elevatorState = EState_OperateElevator();
		break;
	case IMovement::WAIT_FOR_RIDERS:
		m_elevatorState = EState_WaitForRiders();
		break;
	case IMovement::RIDE_ELEVATOR:
		m_elevatorState = EState_RideElevator();
		break;
	case IMovement::EXIT_ELEVATOR:
		m_elevatorState = EState_ExitElevator();
		break;
	default:
		CleanUpElevator(initialState);
		return;
	}

	if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT) && initialState != m_elevatorState)
	{
		GetBot()->DebugPrintToConsole(255, 105, 180, "%s Elevator State Transition From [%i] to [%i]!\n", GetBot()->GetDebugIdentifier(), static_cast<int>(initialState), static_cast<int>(m_elevatorState));
	}

	// transition to not using elevator state
	if (m_elevatorState == NOT_USING_ELEVATOR)
	{
		CleanUpElevator(initialState);
	}
}

void IMovement::ObstacleBreakUpdate()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::ObstacleBreakUpdate", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (!m_obstacleBreakData.IsBreakingObstacle())
	{
		return;
	}

	CBaseEntity* obstacle = m_obstacleBreakData.GetObstacle();

	if (m_obstacleBreakData.m_obstacleBreakTimeout.IsElapsed() || obstacle == nullptr)
	{
		OnDoneBreakingObstacle(obstacle, m_obstacleBreakData.m_obstacleBreakTimeout.IsElapsed());
		return;
	}

	if (modhelpers->IsBreakableBroken(obstacle))
	{
		OnDoneBreakingObstacle(obstacle, false);
		return;
	}

	CBaseBot* bot = GetBot();
	Vector eyepos = bot->GetEyeOrigin();
	Vector origin = bot->GetAbsOrigin();
	Vector pos;
	Vector center = UtilHelpers::getWorldSpaceCenter(obstacle);
	UtilHelpers::math::CalcClosestPointOfEntity(obstacle, eyepos, pos);
	bot->GetInventoryInterface()->SelectBestWeaponForBreakables();

	if (m_obstacleBreakData.m_checkLOSTimer.IsElapsed())
	{
		m_obstacleBreakData.m_checkLOSTimer.Start(ObstacleBreakData::LOS_CHECK_INTERVAL);

		trace::CTraceFilterSimple filter(bot->GetEntity(), COLLISION_GROUP_NONE);
		trace_t tr;
		trace::line(eyepos, center, MASK_SOLID, &filter, tr);

		if (tr.fraction < 1.0f && tr.m_pEnt != obstacle)
		{
			if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
			{
				NDebugOverlay::HorzArrow(eyepos, center, 4.0f, 255, 0, 0, 255, true, 5.0f);
				bot->DebugPrintToConsole(255, 0, 0, "%s OBSTACLE BREAK IS OBSTRUCTED, ABORTED! HIT SOLID (%s) AT <%s> \n", 
					UtilHelpers::textformat::FormatEntity(tr.m_pEnt), UtilHelpers::textformat::FormatVector(tr.endpos));
			}

			OnDoneBreakingObstacle(obstacle, false);
			return;
		}
	}
	
	MoveTowards(center, MOVEWEIGHT_CRITICAL);

	if ((eyepos - pos).IsLengthLessThan(256.0f))
	{
		if (center.z < origin.z)
		{
			bot->GetControlInterface()->PressCrouchButton();
		}

		bot->GetControlInterface()->AimAt(pos, IPlayerController::LOOK_MOVEMENT, 0.5f, "Looking at breakable entity!");

		if (bot->GetControlInterface()->IsAimOnTarget())
		{
			bot->GetCombatInterface()->DoPrimaryAttack();
		}
	}
}

void IMovement::CleanUpElevator(ElevatorState oldState)
{
	if (oldState != ElevatorState::WAIT_ELEVATOR_FULL)
	{
		m_elevator->RemoveRider();

		if (m_elevator->GetNumRiders() <= 0)
		{
			m_elevator->ResetElevator(1.0f);
		}
	}

	m_elevator = nullptr;
	m_fromFloor = nullptr;
	m_toFloor = nullptr;
	m_elevatorTimeout.Invalidate();
	SetDesiredSpeed(GetRunSpeed());
}

void IMovement::OnJumpComplete()
{
	CBaseBot* me = GetBot<CBaseBot>();

	if (m_isJumpingAcrossGap)
	{
		// the bot some times backtracks, either falling or entering a loop
		// force the path to update it's goal position
		me->UpdateLastKnownNavArea(true);
		if (me->GetActiveNavigator()) { me->GetActiveNavigator()->InvalidateAndRepath(); }
	}

	// jump complete
	m_isJumpingAcrossGap = false;
	m_isClimbingObstacle = false;
	m_isAirborne = false;
	m_isJumping = false;
	m_wasLaunched = false;
	m_jumpTimer.Invalidate();
	m_jumpCooldown.Start(sm_navbot_movement_jump_cooldown.GetFloat());
	me->UpdateLastKnownNavArea(true);
	DoCounterStrafe(0.25f); // experimental to regain control post landing
	StopAndWait(0.25f); // wait some time for better precision in consecutive jumps
	me->GetControlInterface()->ReleaseJumpButton();
	me->GetControlInterface()->ReleaseCrouchButton();

	if (me->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		me->DebugPrintToConsole(0, 170, 0, "%s JUMP COMPLETE \n", me->GetDebugIdentifier());
	}
}

bool IMovement::CalculateStrafeJumpMidPoint(const Vector& start, const Vector& end)
{
	CBaseBot* bot = GetBot<CBaseBot>();
	trace::CTraceFilterSimple filter(bot->GetEntity(), COLLISION_GROUP_PLAYER_MOVEMENT);
	trace_t tr;
	const float halfhull = GetHullWidth() * 0.5f;
	const float halfheight = GetStandingHullHeight() * 0.5f;
	const Vector mins{ -halfhull, -halfhull, 0.0f };
	const Vector maxs{ halfhull, halfhull, halfheight };
	const Vector dir = UtilHelpers::math::BuildDirectionVector(start, end);
	const Vector offset{ 0.0f, 0.0f, halfheight };
	const float midrange = ((end - start).Length()) * 0.5f;
	const Vector traceStart = start + offset;
	float limit = sm_navbot_movement_strafejump_max_angle.GetFloat();

	for (float y = 5.0f; y <= limit; y += 5.0f)
	{
		QAngle angle{ 0.0f, y, 0.0f };
		Vector newdir;
		VectorRotate(dir, angle, newdir);
		Vector midpoint = traceStart + (newdir * midrange);

		trace::hull(traceStart, midpoint, mins, maxs, MASK_PLAYERSOLID, &filter, tr);

		if (!tr.DidHit())
		{
			m_sjMidPoint = midpoint;
			m_sjIsToTheLeft = true;
			return true;
		}
	}

	limit *= -1.0f;

	for (float y = -5.0f; y >= limit; y -= 5.0f)
	{
		QAngle angle{ 0.0f, y, 0.0f };
		Vector newdir;
		VectorRotate(dir, angle, newdir);
		Vector midpoint = traceStart + (newdir * midrange);

		trace::hull(traceStart, midpoint, mins, maxs, MASK_PLAYERSOLID, &filter, tr);

		if (!tr.DidHit())
		{
			m_sjMidPoint = midpoint;
			m_sjIsToTheLeft = false;
			return true;
		}
	}

	return false;
}

void IMovement::StrafeJumpUpdate()
{
	StrafeJumpState next;

	switch (m_strafeJumpState)
	{
	case StrafeJumpState::STRAFEJUMP_INIT:
		next = StrafeJump_Init();
		break;
	case StrafeJumpState::STRAFEJUMP_TO_MIDPOINT:
		next = StrafeJump_ToMidPoint();
		break;
	case StrafeJumpState::STRAFEJUMP_TO_ENDPOINT:
		next = StrafeJump_ToEndPoint();
		break;
	default:
		return;
	}

	m_strafeJumpState = next;
}

void IMovement::UnstuckTeleport(CBaseBot* bot, CMeshNavigator* navigator, const BotPathSegment* goal)
{
	const BotPathSegment* ground = navigator->GetFirstGroundSegment(goal);

	if (!ground) { return; }

	Vector old = bot->GetAbsOrigin();
	sdkcalls->CBaseEntity_Teleport(bot->GetEntity(), &ground->goal);
	ClearStuckStatus("Teleported!");
	smutils->LogMessage(myself, "NavBot \"%s\" was unstuck teleported from \"setpos %g %g %g\" to \"setpos %g %g %g\" Area [%u]!", 
		bot->GetClientName(), old.x, old.y, old.z, ground->goal.x, ground->goal.y, ground->goal.z, goal->area->GetID());
}

void IMovement::DoJumpAssist()
{
//	if (sdkcalls->IsTeleportAvailable())
//	{
		CBaseBot* bot = GetBot<CBaseBot>();
		Vector velocity = bot->GetAbsVelocity();
		// bots do a crouch jump when doing a gap jump but we don't the crouched boost in this specific case
		const float boost = (IsCompletelyCrouched() && !IsJumpingAcrossGap()) ? IMovement::s_crouchedJumpBoost : IMovement::s_standingJumpBoost;
		velocity.z += boost;

		// teleport has some side effects
		// sdkcalls->CBaseEntity_Teleport(bot->GetEntity(), nullptr, nullptr, &velocity);
		bot->SetAbsVelocity(velocity);
//	}
}

void IMovement::SlowUpdate()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("IMovement::SlowUpdate", "NavBot");
#endif // EXT_VPROF_ENABLED

	// Remove NULL and elapsed ignored entities
	std::erase_if(m_ignoredEntities, [](const std::pair<CHandle<CBaseEntity>, CountdownTimer>& obj) {
		if (obj.first.Get() == nullptr || obj.second.IsElapsed())
		{
			return true;
		}

		return false;
	});
}

bool IMovement::LadderHandleEnemy()
{
	const CKnownEntity* threat = GetBot()->GetSensorInterface()->GetPrimaryKnownThreat(ISensor::ONLY_VISIBLE_THREATS);

	if (threat)
	{
		const Vector eyePos = GetBot()->GetEyeOrigin();
		const Vector& lkp = threat->GetLastKnownPosition();

		if ((eyePos - lkp).IsLengthLessThan(sm_navbot_movement_ladder_enemy_range.GetFloat()))
		{
			// ignore enemies below me when going up
			if (m_ladderFSM.GetState() == LadderState::USING_LADDER_UP && lkp.z < eyePos.z)
			{
				return false;
			}

			// ignore enemies above me when going down
			if (m_ladderFSM.GetState() == LadderState::USING_LADDER_DOWN && lkp.z > eyePos.z)
			{
				return false;
			}

			return true;
		}
	}

	return false;
}

// approach a ladder that we will go up
IMovement::LadderState IMovement::ApproachUpLadder()
{
	if (!m_ladderFSM.HasLadder())
	{
		return NOT_USING_LADDER;
	}

	// remember, the ladder is facing the opposide direction of the bot, -1.0 means the bot is facing the ladder directly
	constexpr float FACING_LADDER_DOT = -0.85f;
	
	// the ladder should always have a connection to the ladder exit area, if not let it crash to notify a programmer
	const LadderToAreaConnection* connection = m_ladderFSM.m_ladder->GetConnectionToArea(m_ladderFSM.m_ladderExit);
	CBaseBot* bot = GetBot<CBaseBot>();
	const Vector origin = bot->GetAbsOrigin();
	const bool debugging = bot->IsDebugging(BOTDEBUG_MOVEMENT);

	// above the ladder
	if (origin.z >= m_ladderFSM.m_ladder->m_top.z)
	{
		return NOT_USING_LADDER;
	}

	const bool isOnLadder = IsOnLadder();

	if (m_ladderFSM.m_ladderTimer.IsElapsed())
	{
		if (!isOnLadder)
		{
			// failed to grab ladder
			return NOT_USING_LADDER;
		}
	}

	if (isOnLadder)
	{
		bot->GetControlInterface()->ReleaseMovementButtons();

		if (!m_ladderFSM.m_ladderWait.HasStarted())
		{
			m_ladderFSM.m_ladderWait.Start(0.25f);
			bot->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 0, 200, 200, "%s GRABBED LADDER (UP)! \n", bot->GetDebugIdentifier());
		}
		else if (m_ladderFSM.m_ladderWait.IsElapsed())
		{
			bot->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 0, 200, 200, "%s WAIT TIMER EXPIRED (UP)! \n", bot->GetDebugIdentifier());
			return USING_LADDER_UP; // wait timer expired, we are on a ladder
		}
	}
	else
	{
		if (origin.z < m_ladderFSM.m_ladderMoveGoal.z - GetStepHeight())
		{
			// bot fell or something
			return NOT_USING_LADDER;
		}

		Vector to = UtilHelpers::math::BuildDirectionVector(origin, m_ladderFSM.m_ladderMoveGoal);
		const float dot = DotProduct(to, m_ladderFSM.m_ladder->GetNormal());

		// not facing the ladder, move in front of it.
		if (!m_ladderFSM.m_ladderIsAligned && dot > FACING_LADDER_DOT)
		{
			Vector moveTo = m_ladderFSM.m_ladderMoveGoal + (m_ladderFSM.m_ladder->GetNormal() * GetHullWidth() * 1.6f);
			MoveTowards(moveTo, MOVEWEIGHT_CRITICAL);
			FaceTowards(moveTo + Vector(0.0f, 0.0f, navgenparams->human_eye_height), true);

			if (debugging)
			{
				bot->DebugPrintToConsole(180, 220, 180, "%s APPROACHUPLADDER : NOT FACING LADDER! %g \n", bot->GetDebugIdentifier(), dot);
				NDebugOverlay::HorzArrow(origin, moveTo, 8.0f, 255, 0, 0, 255, true, NDEBUG_PERSIST_FOR_ONE_TICK);
			}
		}
		else
		{
			// move to the ladder connection point (this is on the ladder)
			MoveTowards(m_ladderFSM.m_ladderMoveGoal, MOVEWEIGHT_CRITICAL);
			FaceTowards(m_ladderFSM.m_ladderMoveGoal + Vector(0.0f, 0.0f, navgenparams->human_eye_height), true);
			const Vector& point = connection->GetConnectionPoint();
			m_ladderFSM.m_ladderIsAligned = true;

			if (bot->GetRangeTo(point) < CBaseExtPlayer::PLAYER_USE_RADIUS)
			{
				if (m_ladderFSM.m_useLadderTimer.IsElapsed())
				{
					bot->GetControlInterface()->PressUseButton();
					m_ladderFSM.m_useLadderTimer.Start(0.2f);
				}
			}
		}

	}

	if (debugging)
	{
		NDebugOverlay::Cross3D(m_ladderFSM.m_ladderMoveGoal, 24.0f, 0, 128, 0, true, NDEBUG_PERSIST_FOR_ONE_TICK);
		NDebugOverlay::Line(bot->GetAbsOrigin(), m_ladderFSM.m_ladderMoveGoal, 0, 128, 0, true, NDEBUG_PERSIST_FOR_ONE_TICK);
	}

	return APPROACHING_LADDER_UP;
}

IMovement::LadderState IMovement::ApproachDownLadder()
{
	if (!m_ladderFSM.HasLadder())
	{
		return NOT_USING_LADDER;
	}

	CBaseBot* me = GetBot<CBaseBot>();
	auto origin = me->GetAbsOrigin();
	const float z = origin.z;
	const bool debug = me->IsDebugging(BOTDEBUG_MOVEMENT);

	if (z <= m_ladderFSM.m_ladder->m_bottom.z + GetMaxJumpHeight())
	{
		m_ladderFSM.m_ladderTimer.Start(2.0f);
		return EXITING_LADDER_DOWN;
	}

	Vector climbPoint{ 0.0f, 0.0f, 0.0f };

	if (!IsOnGround())
	{
		// Airborne, probably missed the ladder, move towards it to grab it
		climbPoint = m_ladderFSM.m_ladder->m_top - (0.5f * GetHullWidth() * m_ladderFSM.m_ladder->GetNormal());

		if (!me->IsMovingTowards(climbPoint, 0.95f) && !m_wasLaunched)
		{
			// Cheat: Launch towards the ladder climb point to help the bot grab it
			Vector launch = me->CalculateLaunchVector(climbPoint, GetWalkSpeed());
			me->SetAbsVelocity(launch);
			m_wasLaunched = true;
		}
	}
	else if (m_ladderFSM.m_ladder->GetLadderType() == CNavLadder::USEABLE_LADDER)
	{
		// useable ladder top/bottom positions are at the center of the ladder
		climbPoint = m_ladderFSM.m_ladder->m_top;
	}
	else
	{
		climbPoint = m_ladderFSM.m_ladder->m_top + (0.8f * GetHullWidth() * m_ladderFSM.m_ladder->GetNormal());
	}

	climbPoint.z = m_ladderFSM.m_ladder->ClampZ(z - (GetStepHeight() / 4.0f));

	Vector to = climbPoint - origin;
	to.z = 0.0f;
	float mountRange = to.NormalizeInPlace();
	Vector moveGoal = climbPoint;

	if (debug)
	{
		NDebugOverlay::HorzArrow(GetBot()->GetAbsOrigin(), moveGoal, 4.0f, 0, 255, 0, 255, false, 0.2f);
		NDebugOverlay::Cross3D(moveGoal, 12.0f, 0, 0, 255, false, 0.2f);
	}

	if (IsOnLadder())
	{
		GetBot()->GetControlInterface()->ReleaseMovementButtons();

		if (!m_ladderFSM.m_ladderWait.HasStarted())
		{
			m_ladderFSM.m_ladderWait.Start(0.25f);
			GetBot()->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 0, 200, 200, "%s GRABBED LADDER (DOWN)! \n", GetBot()->GetDebugIdentifier());
		}
		else if (m_ladderFSM.m_ladderWait.IsElapsed())
		{
			GetBot()->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 0, 200, 200, "%s WAIT TIMER EXPIRED (DOWN)! \n", GetBot()->GetDebugIdentifier());
			return USING_LADDER_DOWN; // wait timer expired, we are on a ladder
		}
	}
	else
	{
		Vector lookAt = m_ladderFSM.m_ladder->m_top;
		lookAt.z = m_ladderFSM.m_ladder->ClampZ(z);

		GetBot()->GetControlInterface()->AimAt(lookAt, IPlayerController::LOOK_MOVEMENT, 0.1f, "Looking at ladder mount position!");
		MoveTowards(moveGoal, MOVEWEIGHT_CRITICAL);

		if (m_ladderFSM.m_ladder->GetLadderType() == CNavLadder::USEABLE_LADDER)
		{

			// useable ladder within use range, press use button.
			if (GetBot()->GetAbsOrigin().AsVector2D().DistTo(m_ladderFSM.m_ladder->m_top.AsVector2D()) < CBaseExtPlayer::PLAYER_USE_RADIUS)
			{
				if (m_ladderFSM.m_useLadderTimer.IsElapsed())
				{
					GetBot()->GetControlInterface()->PressUseButton();
					m_ladderFSM.m_useLadderTimer.Start(0.5f);
					GetBot()->DebugPrintToConsole(BOTDEBUG_MOVEMENT, 0, 156, 200, "%s USE LADDER\n", GetBot()->GetDebugIdentifier());
				}
			}
		}
	}

	return APPROACHING_LADDER_DOWN;
}

IMovement::LadderState IMovement::UseLadderUp()
{
	if (!m_ladderFSM.HasLadder() || m_ladderFSM.m_ladderTimer.IsElapsed())
	{
		return NOT_USING_LADDER;
	}

	auto bot = GetBot<CBaseBot>();
	auto input = bot->GetControlInterface();
	auto origin = bot->GetAbsOrigin();
	const float z = origin.z;
	const float z_dist = std::abs(m_ladderFSM.m_ladderGoalZ - z);
	DoSimpleObstacleScan(CBaseExtPlayer::PLAYER_USE_RADIUS, nullptr, -1.0f); // open any doors that may be in the ladder's path

	if (!IsOnLadder())
	{
		// Some ladders are very short at the top and the bot will frequently overshoot it
		if (z >= m_ladderFSM.m_ladderGoalZ || z >= m_ladderFSM.m_ladder->m_top.z)
		{
			return EXITING_LADDER_UP;
		}

		// fell off the ladder before reaching the goal height
		return NOT_USING_LADDER;
	}

	// crouch if the exit tells me to crouch
	if (m_ladderFSM.m_ladderExit->HasAttributes(NavAttributeType::NAV_MESH_CROUCH))
	{
		if (z_dist <= (GetStandingHullHeight() * 1.5f))
		{
			input->PressCrouchButton(0.2f);
		}
	}

	// Bot is not at the top of the ladder but is above the landing nav area height plus some offset distance
	if (z >= m_ladderFSM.m_ladderGoalZ)
	{

		if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			bot->DebugPrintToConsole(0, 128, 0, "%s: USE LADDER (UP) REACHED Z GOAL (z >= m_ladderGoalZ)\n", GetBot()->GetDebugIdentifier());
		}

		return EXITING_LADDER_UP;
	}

	if (z >= m_ladderFSM.m_ladder->m_top.z)
	{
		// reached ladder top

		if (z < m_ladderFSM.m_ladderGoalZ)
		{
			const CNavLadder* ladder = m_ladderFSM.m_ladder;
			const CNavLadder* nextLadder = ladder->GetLinkedTopLadder();

			if (nextLadder != nullptr)
			{
				if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
				{
					bot->DebugPrintToConsole(255, 255, 0, "%s: USE LADDER (UP) LADDER TOP, MOVING TO NEXT LINKED LADDER #%u -> #%u\n",
						GetBot()->GetDebugIdentifier(), ladder->GetID(), nextLadder->GetID());
				}

				m_ladderFSM.m_ladder = nextLadder;
				return USING_LADDER_UP;
			}
		}

		if (bot->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			bot->DebugPrintToConsole(0, 128, 0, "%s: USE LADDER (UP) REACHED Z GOAL (z >= m_ladder->m_top.z)\n", GetBot()->GetDebugIdentifier());
		}

		return EXITING_LADDER_UP;
	}

	Vector goal = origin + 100.0f * (-m_ladderFSM.m_ladder->GetNormal() + Vector(0.0f, 0.0f, 2.0f));
	input->AimAt(goal, IPlayerController::LOOK_MOVEMENT, 0.1f, "Going up a ladder.");
	MoveTowards(goal, MOVEWEIGHT_CRITICAL);

	if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
	{
		NDebugOverlay::VertArrow(origin, goal, 4.0f, 0, 255, 0, 255, false, 0.2f);
		NDebugOverlay::Cross3D(goal, 12.0f, 0, 0, 255, false, 0.2f);
		m_ladderFSM.m_ladderExit->DrawFilled(0, 255, 255, 200);
		NDebugOverlay::Text(m_ladderFSM.m_ladderExit->GetCenter(), false, 0.1f, "LADDER EXIT AREA %3.2f", m_ladderFSM.m_ladderGoalZ);
		NDebugOverlay::Text(origin, false, 0.1f, "BOT Z: %3.2f", origin.z);
		GetBot()->DebugPrintToConsole(51, 153, 153, "%s: Using Ladder Up. Distance to Z goal: %3.2f\n", GetBot()->GetDebugIdentifier(), m_ladderFSM.m_ladderGoalZ - z);
	}

	return USING_LADDER_UP;
}

IMovement::LadderState IMovement::UseLadderDown()
{
	if (!m_ladderFSM.HasLadder() || m_ladderFSM.m_ladderTimer.IsElapsed())
	{
		return NOT_USING_LADDER;
	}

	CBaseBot* me = GetBot<CBaseBot>();
	auto input = me->GetControlInterface();
	auto origin = me->GetAbsOrigin();
	const float z = origin.z;
	const bool isOnLadder = IsOnLadder();
	const bool isDebugging = me->IsDebugging(BOTDEBUG_MOVEMENT);
	DoSimpleObstacleScan(CBaseExtPlayer::PLAYER_USE_RADIUS, nullptr, -1.0f); // open any doors that may be in the ladder's path

	// Fell off the ladder
	if (!isOnLadder)
	{
		if (z <= m_ladderFSM.m_ladder->m_bottom.z)
		{
			return NOT_USING_LADDER;
		}

		// move towards the ladder to grab it again
		if (!IsOnGround())
		{
			Vector goal = origin + 100.0f * (-m_ladderFSM.m_ladder->GetNormal() + Vector(0.0f, 0.0f, -2.0f));
			input->AimAt(goal, IPlayerController::LOOK_MOVEMENT, 0.1f);
			MoveTowards(goal, MOVEWEIGHT_CRITICAL);

			if (isDebugging)
			{
				debugoverlay->AddTextOverlay(origin + Vector(0.0f, 0.0f, 24.0f), 0.1f, "BOT OFF LADDER!");
				NDebugOverlay::HorzArrow(origin, goal, 8.0f, 255, 0, 0, 255, true, 0.1f);
			}

			return USING_LADDER_DOWN;
		}
	}

	if (z <= m_ladderFSM.m_ladderGoalZ)
	{
		return EXITING_LADDER_DOWN;
	}

	if (z <= m_ladderFSM.m_ladder->m_bottom.z)
	{
		const CNavLadder* ladder = m_ladderFSM.m_ladder;
		const CNavLadder* nextLadder = ladder->GetLinkedBottomLadder();

		if (nextLadder != nullptr)
		{
			m_ladderFSM.m_ladder = nextLadder;

			if (isDebugging)
			{
				me->DebugPrintToConsole(255, 255, 0, "%s REACHED LADDER BOTTOM, MOVING TO NEXT LINKED LADDER #%u -> #%u \n", 
					me->GetDebugIdentifier(), ladder->GetID(), nextLadder->GetID());
			}

			return USING_LADDER_DOWN;
		}

		return EXITING_LADDER_DOWN;
	}

	Vector goal = origin + 100.0f * (m_ladderFSM.m_ladder->GetNormal() + Vector(0.0f, 0.0f, -2.0f));
	input->AimAt(goal, IPlayerController::LOOK_MOVEMENT, 0.1f);
	MoveTowards(goal, MOVEWEIGHT_CRITICAL);

	if (isDebugging)
	{
		NDebugOverlay::VertArrow(origin, goal, 4.0f, 0, 255, 0, 255, false, 0.2f);
		NDebugOverlay::Cross3D(goal, 12.0f, 0, 0, 255, false, 0.2f);
		me->DebugPrintToConsole(51, 153, 153, "%s: Using Ladder Down. Distance to Z goal: %3.2f\n", me->GetDebugIdentifier(), std::abs(m_ladderFSM.m_ladderGoalZ - z));
	}

	return USING_LADDER_DOWN;
}

IMovement::LadderState IMovement::DismountLadderTop()
{
	if (!m_ladderFSM.HasLadder())
	{
		return NOT_USING_LADDER;
	}

	CBaseBot* me = GetBot<CBaseBot>();
	const Vector origin = me->GetAbsOrigin();
	auto input = me->GetControlInterface();
	const Vector& dismountGoal = m_ladderFSM.m_ladderExit->GetCenter();
	const bool isOnLadder = IsOnLadder();
	const bool isOnGround = IsOnGround();
	const float stepHeight = GetStepHeight();

	if (m_ladderFSM.m_ladderTimer.IsElapsed())
	{
		if (!isOnLadder)
		{
			return NOT_USING_LADDER;
		}

		// if below the dismount position Z, try climbing again
		if (origin.z < dismountGoal.z)
		{
			if (origin.z >= (dismountGoal.z - stepHeight))
			{
				Vector launch = me->CalculateLaunchVector(dismountGoal, 200.0f);
				me->SetAbsVelocity(launch);
			}

			return USING_LADDER_UP;
		}
	}

	input->AimAt(dismountGoal + Vector(0.0f, 0.0f, GetCrouchedHullHeight()), IPlayerController::LOOK_MOVEMENT, 0.5f, "Looking at ladder top dismount goal!");

	// on ground and above the ladder exit point, dismount
	if (isOnGround && origin.z >= (dismountGoal.z - stepHeight))
	{
		if (isOnLadder)
		{
			input->PressJumpButton();
		}

		return NOT_USING_LADDER;
	}

	// not on a ladder, not on the ground and above the dismount goal Z, probably overshot the ladder and airborne
	if (!isOnLadder && !isOnGround && origin.z >= (dismountGoal.z - stepHeight))
	{
		// Fake jump off the ladder
		Vector launch = me->CalculateLaunchVector(dismountGoal, GetWalkSpeed());
		me->SetAbsVelocity(launch);
		return NOT_USING_LADDER;
	}

	if (input->IsAimOnTarget())
	{
		MoveTowards(dismountGoal, MOVEWEIGHT_CRITICAL);

		if (isOnLadder)
		{
			Vector to = UtilHelpers::math::BuildDirectionVectorIgnoreZ(origin, dismountGoal);
			Vector normal = m_ladderFSM.m_ladder->GetNormal();
			normal.z = 0.0f;
			float dot = DotProduct(to, normal);

			// If the bot to dismount point direction matches the ladder normal, jumping is required to get off the ladder
			if (dot >= 0.9f)
			{
				input->PressJumpButton();
			}
		}

		// Not on the ladder and is on solid ground
		if (!isOnLadder && isOnGround)
		{
			// See if there are any gaps on the ground, if yes we simulate a fake jump
			if (HasPotentialGap(origin, dismountGoal, nullptr))
			{
				// Fake jump off the ladder
				Vector launch = me->CalculateLaunchVector(dismountGoal, GetWalkSpeed());
				me->SetAbsVelocity(launch);
			}

			return NOT_USING_LADDER;
		}
	}

	return EXITING_LADDER_UP;
}

IMovement::LadderState IMovement::DismountLadderBottom()
{
	if (!m_ladderFSM.HasLadder())
	{
		return NOT_USING_LADDER;
	}

	CBaseBot* me = GetBot<CBaseBot>();
	auto input = me->GetControlInterface();
	const Vector origin = me->GetAbsOrigin();
	Vector toExit = (m_ladderFSM.m_ladderExit->GetCenter() - origin);
	toExit.z = 0.0f;
	toExit.NormalizeInPlace();
	Vector lookAt = me->GetEyeOrigin() + (toExit * 256.0f);
	const bool isOnLadder = IsOnLadder();
	const bool isOnGround = IsOnGround();
	const Vector& moveGoal = m_ladderFSM.m_ladderExit->GetCenter();

	input->AimAt(lookAt, IPlayerController::LOOK_MOVEMENT, 0.2f, "Looking at ladder dismount area!");
	MoveTowards(moveGoal, MOVEWEIGHT_CRITICAL);

	
	if (!isOnLadder)
	{
		if (isOnGround)
		{
			// Off the ladder and touching ground
			return NOT_USING_LADDER;
		}

		if (HasPotentialGap(origin, moveGoal, nullptr))
		{
			// Fake jump off the ladder
			Vector launch = me->CalculateLaunchVector(moveGoal, GetWalkSpeed());
			me->SetAbsVelocity(launch);
			return NOT_USING_LADDER;
		}
	}

	return EXITING_LADDER_DOWN;
}

void IMovement::OnLadderStateChanged(LadderState oldState, LadderState newState)
{
	// time to climb is the length divided by this value
	constexpr auto LADDER_TIME_DIVIDER = 20.0f;
	CBaseBot* me = GetBot<CBaseBot>();

	switch (newState)
	{
	case IMovement::NOT_USING_LADDER:
	{
		m_wasLaunched = false;
		m_ladderFSM.Reset();
		SetDesiredSpeed(GetRunSpeed());
		me->UpdateLastKnownNavArea(true);
		return;
	}
	case IMovement::EXITING_LADDER_UP:
	case IMovement::EXITING_LADDER_DOWN:
	{
		m_ladderFSM.m_ladderTimer.Start(4.0f);
		m_ladderFSM.m_ladderWait.Invalidate();
		SetDesiredSpeed(GetRunSpeed());
		m_wasLaunched = false;
		return;
	}

	case IMovement::APPROACHING_LADDER_UP:
	{
		float z = GetBot()->GetAbsOrigin().z;
		z = m_ladderFSM.m_ladder->ClampZ(z);

		m_ladderFSM.m_ladderMoveGoal = m_ladderFSM.m_ladder->m_bottom;
		m_ladderFSM.m_ladderMoveGoal.z = z;
		me->GetControlInterface()->SnapAimAt(m_ladderFSM.m_ladderMoveGoal, IPlayerController::LOOK_MOVEMENT);
		m_ladderFSM.m_ladderTimer.Start(4.0f);
		SetDesiredSpeed(GetWalkSpeed());
		return;
	}
	case IMovement::USING_LADDER_UP:
	{
		// calculate Z goal

		if (m_ladderFSM.m_ladder->GetLadderType() == CNavLadder::LadderType::USEABLE_LADDER)
		{
			m_ladderFSM.m_ladderGoalZ = m_ladderFSM.m_ladder->GetConnectionToArea(m_ladderFSM.m_ladderExit)->GetConnectionPoint().z - (GetStepHeight() * 0.5f);
		}
		else
		{
			// for simple ladders, try to go a little above it
			m_ladderFSM.m_ladderGoalZ = m_ladderFSM.m_ladder->GetConnectionToArea(m_ladderFSM.m_ladderExit)->GetConnectionPoint().z + GetCrouchedHullHeight();
		}
		
		float time = m_ladderFSM.m_ladder->m_length / LADDER_TIME_DIVIDER;
		m_ladderFSM.m_ladderTimer.Start(time);
		SetDesiredSpeed(GetRunSpeed());
		return;
	}
	case IMovement::APPROACHING_LADDER_DOWN:
	{
		m_ladderFSM.m_ladderTimer.Start(4.0f);
		Vector lookAt = m_ladderFSM.m_ladder->m_top;
		lookAt.z = m_ladderFSM.m_ladder->ClampZ(me->GetAbsOrigin().z);
		me->GetControlInterface()->SnapAimAt(lookAt, IPlayerController::LOOK_MOVEMENT);
		SetDesiredSpeed(GetWalkSpeed());
		return;
	}
	case IMovement::USING_LADDER_DOWN:
	{
		// calculate Z goal
		m_ladderFSM.m_ladderGoalZ = m_ladderFSM.m_ladder->GetConnectionToArea(m_ladderFSM.m_ladderExit)->GetConnectionPoint().z + (GetStepHeight() * 0.5f);
		Vector lookAt = m_ladderFSM.m_ladder->m_top;
		lookAt.z = m_ladderFSM.m_ladderGoalZ;
		me->GetControlInterface()->SnapAimAt(lookAt, IPlayerController::LOOK_MOVEMENT);
		float time = m_ladderFSM.m_ladder->m_length / LADDER_TIME_DIVIDER;
		m_ladderFSM.m_ladderTimer.Start(time);
		SetDesiredSpeed(GetRunSpeed());
		return;
	}
	default:
		return;
	}
}

IMovement::ElevatorState IMovement::EState_WaitElevatorFull()
{
	if (!m_elevatorTimeout.HasStarted())
	{
		m_elevatorTimeout.StartRandom(10.0f, 20.0f);
	}

	if (m_elevatorTimeout.IsElapsed())
	{
		// try to look for an alternative route.
		AddCostModArea(m_fromFloor->GetArea(), 50.0f, 5.0f);

		return ElevatorState::NOT_USING_ELEVATOR;
	}

	// wait for everybody to exit the elevator
	if (m_elevator->GetNumRiders() == 0)
	{
		// do a full reset
		return ElevatorState::NOT_USING_ELEVATOR;
	}

	return ElevatorState::WAIT_ELEVATOR_FULL;
}

IMovement::ElevatorState IMovement::EState_MoveToWaitPosition()
{
	/* The first state for riding elevators. 
	* The bot will move to the wait position first for aligment purposes.
	*/

	CBaseBot* me = GetBot();

	if (m_fromFloor->wait_position.IsZero(0.5f))
	{
		m_elevatorTimeout.Invalidate();
		return ElevatorState::CALL_ELEVATOR;
	}

	Vector myPos = me->GetAbsOrigin();
	float zDiff = std::fabs(myPos.z - m_fromFloor->wait_position.z);

	if (zDiff > GetStepHeight())
	{
		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(255, 0, 0, "%s <Elevator Move to Wait Position> Z diff > step height!\n    %3.2f > %3.2f \n    (%3.2f, %3.2f, %3.2f) (%3.2f, %3.2f, %3.2f) \n", 
				me->GetDebugIdentifier(), zDiff, GetStepHeight(), myPos.x, myPos.y, myPos.z, m_fromFloor->wait_position.x, m_fromFloor->wait_position.y, m_fromFloor->wait_position.z);
		}

		return ElevatorState::NOT_USING_ELEVATOR;
	}

	if (me->GetRangeTo(m_fromFloor->wait_position) < IMovement::ELEV_MOVE_RANGE)
	{
		if (m_elevator->GetType() == CNavElevator::ElevatorType::AUTO_TRIGGER)
		{
			return ElevatorState::ENTER_ELEVATOR; // activated by a trigger, just enter it
		}

		m_elevatorTimeout.Invalidate();
		return ElevatorState::CALL_ELEVATOR;
	}

	MoveTowards(m_fromFloor->wait_position, MOVEWEIGHT_CRITICAL);

	return ElevatorState::MOVE_TO_WAIT_POS;
}

IMovement::ElevatorState IMovement::EState_CallElevator()
{
	/* Move towars the elevator call button and press it. Fails if the call button is invalid. */

	if (!m_elevatorTimeout.HasStarted())
	{
		float time = m_fromFloor->GetDistanceTo(m_toFloor) / m_elevator->GetSpeed();
		float extra = m_elevator->IsMultiFloorElevator() ? 10.0f : 5.0f; // 10 extra seconds for multi floor type, else 5

		m_elevatorTimeout.Start(time + extra);
	}

	if (m_elevatorTimeout.IsElapsed())
	{
		if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			GetBot()->DebugPrintToConsole(255, 105, 180, "%s Call Elevator timed out!\n", GetBot()->GetDebugIdentifier());
		}

		return ElevatorState::NOT_USING_ELEVATOR;
	}

	// Elevator is already here, get in and use it
	if (m_fromFloor->is_here)
	{
		m_elevatorTimeout.Invalidate();
		return ElevatorState::ENTER_ELEVATOR;
	}

	// Elevator is not on this floor, press the call button
	CBaseEntity* callbutton = m_fromFloor->call_button.handle.Get();

	if (callbutton == nullptr)
	{
		return ElevatorState::NOT_USING_ELEVATOR;
	}

	if (bool locked = false; entprops->GetEntPropBool(callbutton, Prop_Data, "m_bLocked", locked))
	{
		if (locked)
		{
			// if the button is locked, wait until it's unlocked
			return ElevatorState::CALL_ELEVATOR;
		}
	}
	
	CBaseBot* bot = GetBot();
	float minrange = (CBaseExtPlayer::PLAYER_USE_RADIUS * 0.9f);

	if (m_fromFloor->shootable_button)
	{
		bot->GetInventoryInterface()->SelectBestHitscanWeapon();
		auto weapon = bot->GetInventoryInterface()->GetActiveBotWeapon();

		if (weapon)
		{
			minrange = weapon->GetWeaponInfo()->GetAttackInfo(botweapons::AttackType::PRIMARY).GetMaxRange();
		}
	}

	// leave pressing the call button to the operator
	if (!m_elevator->IsOperator(bot))
	{
		if (!m_elevator->HasOperator())
		{
			// take over the current elevator
			m_elevator->OperateElevator(bot, 30.0f);
			return ElevatorState::CALL_ELEVATOR;
		}

		return ElevatorState::CALL_ELEVATOR;
	}

	{
		Vector pos = UtilHelpers::getWorldSpaceCenter(callbutton);
		MoveTowards(pos, MOVEWEIGHT_CRITICAL);
		bot->GetControlInterface()->AimAt(pos, IPlayerController::LOOK_MOVEMENT, 0.1f, "Looking at elevator call button!");

		if ((bot->GetEyeOrigin() - pos).IsLengthLessThan(minrange))
		{
			if (bot->GetControlInterface()->IsAimOnTarget())
			{
				if (m_fromFloor->shootable_button)
				{
					bot->GetControlInterface()->PressAttackButton(0.2f);
				}
				else
				{
					if (!UtilHelpers::io::FirePlayerUse(callbutton, bot->GetEntity(), bot->GetEntity()))
					{
						bot->GetControlInterface()->PressUseButton();
					}
				}

				return ElevatorState::WAIT_FOR_ELEVATOR;
			}
		}
	}

	return ElevatorState::CALL_ELEVATOR;
}

IMovement::ElevatorState IMovement::EState_WaitForElevator()
{
	/* 
	 * The call button has been pressed, wait for the elevator to arrive at my current floor 
	 * Timeout timer for safety.
	 */

	if (!m_elevatorTimeout.HasStarted())
	{
		float time = m_fromFloor->GetDistanceTo(m_toFloor) / m_elevator->GetSpeed();
		float extra = m_elevator->IsMultiFloorElevator() ? 10.0f : 5.0f; // 10 extra seconds for multi floor type, else 5

		m_elevatorTimeout.Start(time + extra);
	}

	if (m_elevatorTimeout.IsElapsed())
	{
		if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			GetBot()->DebugPrintToConsole(255, 105, 180, "%s Wait Elevator timed out!\n", GetBot()->GetDebugIdentifier());
		}

		return ElevatorState::NOT_USING_ELEVATOR;
	}

	CBaseBot* me = GetBot();

	// elevator has arrived, time to enter it
	if (m_fromFloor->is_here)
	{
		m_elevatorTimeout.Invalidate();
		
		if (m_elevator->GetNumRiders() > 1)
		{
			// give some time for bots to enter
			m_elevator->WaitForRider(2.0f);
		}

		return ElevatorState::ENTER_ELEVATOR;
	}

	// move back to wait position
	if (m_fromFloor->wait_position.IsZero(0.5f))
	{
		return ElevatorState::WAIT_FOR_ELEVATOR;
	}

	if (me->GetRangeTo(m_fromFloor->wait_position) > IMovement::ELEV_MOVE_RANGE)
	{
		MoveTowards(m_fromFloor->wait_position, MOVEWEIGHT_CRITICAL);
	}

	return ElevatorState::WAIT_FOR_ELEVATOR;
}

IMovement::ElevatorState IMovement::EState_EnterElevator()
{
	// get inside the elevator (elevator nav area center)

	CBaseBot* me = GetBot();

	if (!m_elevator->IsOperator(me))
	{
		// constantly yell for the operator to wait for me
		m_elevator->WaitForRider(1.0f);
	}

	if (!m_fromFloor->is_here)
	{
		// failed to enter and elevator left without me
		return ElevatorState::NOT_USING_ELEVATOR;
	}

	const Vector& pos = m_fromFloor->GetArea()->GetCenter();
	MoveTowards(pos, MOVEWEIGHT_CRITICAL);

	float zDiff = fabs(pos.z - me->GetAbsOrigin().z);

	if (zDiff > GetMaxJumpHeight())
	{
		return ElevatorState::NOT_USING_ELEVATOR;
	}

	if (me->GetRangeTo(pos) <= ELEV_MOVE_RANGE)
	{
		return ElevatorState::OPERATE_ELEVATOR;
	}

	return ElevatorState::ENTER_ELEVATOR;
}

IMovement::ElevatorState IMovement::EState_OperateElevator()
{
	// press the elevator use button, fail if it doesn't have one

	CBaseEntity* button = m_fromFloor->use_button.handle.Get();

	if (button == nullptr)
	{
		return NOT_USING_ELEVATOR;
	}

	CBaseBot* me = GetBot();

	if (!m_elevator->IsOperator(me))
	{
		if (!m_elevator->HasOperator())
		{
			// take over the current elevator
			m_elevator->OperateElevator(me, 30.0f);
		}

		auto floor = m_elevator->GetStoppedFloor();

		if (floor != m_fromFloor)
		{
			// elevator left
			return ElevatorState::RIDE_ELEVATOR;
		}

		return ElevatorState::OPERATE_ELEVATOR;
	}

	Vector pos = UtilHelpers::getWorldSpaceCenter(button);
	float minrange = (CBaseExtPlayer::PLAYER_USE_RADIUS * 0.9f);

	if (m_fromFloor->shootable_button)
	{
		me->GetInventoryInterface()->SelectBestHitscanWeapon();
		auto weapon = me->GetInventoryInterface()->GetActiveBotWeapon();

		if (weapon)
		{
			minrange = weapon->GetWeaponInfo()->GetAttackInfo(botweapons::AttackType::PRIMARY).GetMaxRange();
		}
	}

	MoveTowards(pos, MOVEWEIGHT_CRITICAL);
	me->GetControlInterface()->AimAt(pos, IPlayerController::LOOK_MOVEMENT, 0.1f, "Looking at elevator use button!");

	if ((me->GetEyeOrigin() - pos).IsLengthLessThan(minrange))
	{
		if (m_elevator->IsWaitingForRiders())
		{
			return ElevatorState::WAIT_FOR_RIDERS;
		}

		if (me->GetControlInterface()->IsAimOnTarget())
		{
			if (m_fromFloor->shootable_button)
			{
				me->GetControlInterface()->PressAttackButton(0.2f);
			}
			else
			{
				/*
				* Cheat: Try to send the "USE" input directly. Bots always aims at the button's center but this won't work if the button is made out of multiple brushes.
				* The center is the AABB center and the bot actually needs to aim on the button's BSP model to use it.
				* This means parsing the BSP model data and figuring out the closest button brush to the bot.
				* Too complex and parsing BSP files is a can of worms.
				* This little cheat is simple and the distance check before will prevent bots from pressing the buttom from far away.
				*/
				if (!UtilHelpers::io::FirePlayerUse(button, me->GetEntity(), me->GetEntity()))
				{
					me->GetControlInterface()->PressUseButton();
				}
			}

			m_elevatorTimeout.Invalidate();
			return ElevatorState::RIDE_ELEVATOR;
		}
	}

	return ElevatorState::OPERATE_ELEVATOR;
}

IMovement::ElevatorState IMovement::EState_WaitForRiders()
{
	m_elevatorTimeout.Invalidate();

	if (!m_elevator->IsWaitingForRiders())
	{
		return ElevatorState::OPERATE_ELEVATOR;
	}

	return ElevatorState::WAIT_FOR_RIDERS;
}

IMovement::ElevatorState IMovement::EState_RideElevator()
{
	// ride the elevator by standing still
	// fail on timeout

	if (!m_elevatorTimeout.HasStarted())
	{
		float time = m_fromFloor->GetDistanceTo(m_toFloor) / m_elevator->GetSpeed();
		float extra = m_elevator->IsMultiFloorElevator() ? 10.0f : 5.0f; // 10 extra seconds for multi floor type, else 5

		m_elevatorTimeout.Start(time + extra);
		GetBot()->GetControlInterface()->AimAt(m_toFloor->GetArea()->GetCenter(), IPlayerController::LOOK_MOVEMENT, 0.5f, "Riding elevator!");
	}

	if (m_elevatorTimeout.IsElapsed())
	{
		if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			GetBot()->DebugPrintToConsole(255, 105, 180, "%s Ride Elevator timed out!\n", GetBot()->GetDebugIdentifier());
		}

		return ElevatorState::NOT_USING_ELEVATOR;
	}

	// additional checks for multi floor elevators
	if (m_elevator->IsMultiFloorElevator())
	{
		// get the floor the elevator is stopped at
		auto currentFloor = m_elevator->GetStoppedFloor();

		// if the elevator is stopped and is not my goal floor or my initial floor, operate it again
		if (currentFloor != nullptr && currentFloor != m_toFloor && currentFloor != m_fromFloor)
		{
			// A multifloor elevator has stopped, press the use button again

			if (!currentFloor->HasUseButton())
			{
				return ElevatorState::NOT_USING_ELEVATOR;
			}

			if (GetBot()->IsDebugging(BOTDEBUG_MOVEMENT))
			{
				GetBot()->DebugPrintToConsole(255, 105, 180, "%s Multi-Floor elevator is stopped but I am not at my destination! Operating elevator again!\n", GetBot()->GetDebugIdentifier());
			}

			m_fromFloor = currentFloor; // update from floor to the current floor
			m_elevatorTimeout.Invalidate();
			return ElevatorState::OPERATE_ELEVATOR; // go to operate state to press the new use button
		}
	}

	// elevator arrived at my target, exit it!
	if (m_toFloor->is_here)
	{
		m_elevatorTimeout.Invalidate();
		return ElevatorState::EXIT_ELEVATOR;
	}

	return ElevatorState::RIDE_ELEVATOR;
}

IMovement::ElevatorState IMovement::EState_ExitElevator()
{
	CBaseBot* me = GetBot();

	// if no wait position, just end it.
	if (m_toFloor->wait_position.IsZero(0.5f))
	{
		return ElevatorState::NOT_USING_ELEVATOR;
	}

	float zDiff = fabs(m_toFloor->wait_position.z - me->GetAbsOrigin().z);

	if (zDiff > GetMaxJumpHeight())
	{
		return ElevatorState::NOT_USING_ELEVATOR;
	}

	// move to exit position
	MoveTowards(m_toFloor->wait_position, MOVEWEIGHT_CRITICAL);

	// exit position reached, time to go back to normal navigation
	if (me->GetRangeTo(m_toFloor->wait_position) < IMovement::ELEV_MOVE_RANGE)
	{
		return ElevatorState::NOT_USING_ELEVATOR;
	}

	return ElevatorState::EXIT_ELEVATOR;
}

IMovement::StrafeJumpState IMovement::StrafeJump_Init()
{
	CBaseBot* me = GetBot<CBaseBot>();

	// fell before the bot could jump
	if (!IsOnGround())
	{
		return NOT_STRAFE_JUMPING;
	}

	const Vector start = me->GetAbsOrigin();
	Vector dir = UtilHelpers::math::BuildDirectionVector(start, GetStrafeJumpMidPoint());
	float speed = GetRunSpeed();
	Vector velocity = me->GetAbsVelocity();
	// cheat: make the bot be at full speed during the initial jump and also aligned
	velocity.x = speed * dir.x;
	velocity.y = speed * dir.y;
	me->SetAbsVelocity(velocity);
	CrouchJump();

	return STRAFEJUMP_TO_MIDPOINT;
}

static void CalculateStrafeJumpLookAtPos(const bool isLeft, const Vector& veldir, const Vector& origin, Vector& out)
{
	float angleOffset = sm_navbot_movement_strafejump_look_angle_offset.GetFloat();

	if (isLeft)
	{
		angleOffset *= -1.0f; // when strafing to the left, look to the right
	}

	QAngle angle{ 0.0f, angleOffset, 0.0f };
	Vector dir;
	VectorRotate(veldir, angle, dir);
	out = origin + (dir * 128.0f);
}

IMovement::StrafeJumpState IMovement::StrafeJump_ToMidPoint()
{
	CBaseBot* me = GetBot<CBaseBot>();
	// const float delta = me->GetLastUpdateTimeDelta() * 3.0f;
	MoveTowards(GetStrafeJumpEndPoint(), MOVEWEIGHT_CRITICAL);
	// AccelerateTowards(GetStrafeJumpMidPoint(), nullptr, &delta);
	const Vector origin = me->GetEyeOrigin();
	Vector veldir = me->GetAbsVelocity();
	veldir.z = 0.0f;
	veldir.NormalizeInPlace();
	Vector lookat;
	CalculateStrafeJumpLookAtPos(m_sjIsToTheLeft, veldir, origin, lookat);
	me->GetControlInterface()->AimAt(lookat, IPlayerController::LOOK_MOVEMENT, 0.2f, "Strafe jumping!");

	const Vector current = me->GetAbsOrigin();
	const float dist = (current - GetStrafeJumpMidPoint()).AsVector2D().Length();

	if (dist <= (GetHullWidth() * 0.5f))
	{
		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			me->DebugPrintToConsole(0, 180, 0, "%s REACHED STRAFE JUMP MIDPOINT <%g %g %g> (%g) \n", me->GetDebugIdentifier(), current.x, current.y, current.z, dist);
		}

		Vector vel = me->GetAbsVelocity();
		vel.z = 0.0f;
		const float myspeed = vel.Length();
		const float launchspeed = std::max(myspeed, GetWalkSpeed());

		Vector launch = me->CalculateLaunchVector(m_sjEndPoint, launchspeed);
		me->SetAbsVelocity(launch);
		return STRAFEJUMP_TO_ENDPOINT;
	}

	// fell and hit ground
	if (IsOnGround())
	{
		return NOT_STRAFE_JUMPING;
	}

	return STRAFEJUMP_TO_MIDPOINT;
}

IMovement::StrafeJumpState IMovement::StrafeJump_ToEndPoint()
{
	CBaseBot* me = GetBot<CBaseBot>();
	MoveTowards(GetStrafeJumpEndPoint(), MOVEWEIGHT_CRITICAL);
	// const float delta = std::min(me->GetLastUpdateTimeDelta() * 8.0f, 1.0f);
	// AccelerateTowards(GetStrafeJumpEndPoint(), nullptr, &delta);
	// Vector lookat = GetStrafeJumpEndPoint();
	// lookat.z += GetCrouchedHullHeight();
	// me->GetControlInterface()->AimAt(lookat, IPlayerController::LOOK_MOVEMENT, 0.5f, "Strafe jumping!");

	const Vector origin = me->GetEyeOrigin();
	Vector veldir = me->GetAbsVelocity();
	veldir.z = 0.0f;
	veldir.NormalizeInPlace();
	Vector lookat;
	CalculateStrafeJumpLookAtPos(m_sjIsToTheLeft, veldir, origin, lookat);
	me->GetControlInterface()->AimAt(lookat, IPlayerController::LOOK_MOVEMENT, 0.2f, "Strafe jumping!");

	if (IsOnGround())
	{
		if (me->IsDebugging(BOTDEBUG_MOVEMENT))
		{
			const Vector current = me->GetAbsOrigin();
			const float zdiff = std::abs(current.z - m_sjEndPoint.z);
			me->DebugPrintToConsole(0, 180, 0, "%s STRAFE JUMP COMPLETE: ON GROUND (%g) \n", me->GetDebugIdentifier(), zdiff);
		}

		me->UpdateLastKnownNavArea(true);
		return NOT_STRAFE_JUMPING;
	}

	return STRAFEJUMP_TO_ENDPOINT;
}

void IMovement::_Reset()
{
	m_ladderFSM.Reset();
	m_landingGoal = vec3_origin;
	m_jumpCooldown.Invalidate();
	m_jumpTimer.Invalidate();
	m_doMidAirCJ.Invalidate();
	m_isJumping = false;
	m_isClimbingObstacle = false;
	m_isJumpingAcrossGap = false;
	m_isAirborne = false;
	m_isUsingCatapult = false;
	m_wasLaunched = false;
	m_catapultCorrectVelocityTimer.Invalidate();
	m_stuck.Reset();
	m_motionVector = vec3_origin;
	m_groundMotionVector = vec2_origin;
	m_speed = 0.0f;
	m_groundspeed = 0.0f;
	m_maxspeed = GetBot()->GetMaxSpeed();
	m_desiredspeed = m_maxspeed;
	m_elevator = nullptr;
	m_fromFloor = nullptr;
	m_toFloor = nullptr;
	m_elevatorTimeout.Invalidate();
	m_elevatorState = NOT_USING_ELEVATOR;
	m_lastMoveWeight = 0;
	m_crouchToBreak = false;
	m_obstacleBreakData.Reset();
	m_catapultStartPosition = vec3_origin;
	m_isStopAndWait = false;
	m_doJumpAssist = false;
	m_stopAndWaitTimer.Invalidate();
	m_strafeJumpState = NOT_STRAFE_JUMPING;
	m_sjMidPoint = vec3_origin;
	m_sjEndPoint = vec3_origin;
	m_movementType = IMovement::MovementType::MOVE_RUNNING;
	m_lastMTRequestPriority = IMovement::MovementRequestPriority::MOVEREQUEST_PRIO_LOW;
	m_MTRequestTimer.Invalidate();
	m_autoResetMT = false;
	m_deadAreas.clear();
	m_costModAreas.clear();
	m_pushLadderData.Reset();
	m_simpleObstacleScanCooldown.Invalidate();
	m_ignoredEntities.clear();
	m_slowUpdateTimer.Start(SLOW_UPDATE_INTERVAL);
}

bool IMovement::UpdateCatapultLogic()
{
	CBaseBot* me = GetBot<CBaseBot>();

	if (m_isUsingCatapult)
	{
		if (!m_isAirborne)
		{
			// These require a precise aligment and movement (depends on the map).
			// To make things easier for bots and for nav mesh editing, we cheat a bit by correcting the bot's velocity mid flight.
			m_catapultCorrectVelocityTimer.Start(0.75f);

			if (!IsOnGround())
			{
				m_isAirborne = true;

				if (me->IsDebugging(BOTDEBUG_MOVEMENT))
				{
					me->DebugPrintToConsole(135, 206, 250, "%s CATAPULT AIRBORNE! \n", me->GetDebugIdentifier());
					const ICollideable* collider = me->GetCollideable();
					debugoverlay->AddBoxOverlay(collider->GetCollisionOrigin(), collider->OBBMins(), collider->OBBMaxs(), collider->GetCollisionAngles(), 135, 206, 250, 180, 15.0f);
					debugoverlay->AddLineOverlay(collider->GetCollisionOrigin(), m_landingGoal, 135, 206, 250, true, 15.0f);
				}

				return true;
			}

			// move towards the start position
			MoveTowards(m_catapultStartPosition, MOVEWEIGHT_CRITICAL);
		}
		else
		{
			if (IsOnGround())
			{
				// Landed, assume the destination was reached.
				m_isUsingCatapult = false;
				m_isAirborne = false;

				if (me->IsDebugging(BOTDEBUG_MOVEMENT))
				{
					me->DebugPrintToConsole(135, 206, 250, "%s CATAPULT COMPLETE! DISTANCE FROM LANDING GOAL: %g \n", me->GetDebugIdentifier(), me->GetRangeTo(m_landingGoal));
				}

				// force an update
				me->UpdateLastKnownNavArea(true);
				CMeshNavigator* nav = me->GetActiveNavigator();

				if (nav)
				{
					// Refresh the goal position so the bot doesn't try to walk back to the jump start
					nav->AdvanceGoalToNearest();
				}
			}
			else
			{
				if (m_catapultCorrectVelocityTimer.HasStarted() && m_catapultCorrectVelocityTimer.IsElapsed())
				{
					m_catapultCorrectVelocityTimer.Invalidate();
					Vector velocity = me->CalculateLaunchVector(m_landingGoal, sm_navbot_movement_catapult_speed.GetFloat());
					me->SetAbsVelocity(velocity);
				}

				// air strafe towards it
				MoveTowards(m_landingGoal, MOVEWEIGHT_CRITICAL);
				me->GetControlInterface()->AimAt(m_landingGoal, IPlayerController::LOOK_MOVEMENT, 0.2f, "Looking at catapult landing position!");
			}
		}

		return true; // block everything below
	}

	return false;
}

bool IMovement::UpdatePushLadderLogic()
{
	if (m_pushLadderData.GetTimer().IsElapsed())
	{
		// timed out
		m_pushLadderData.Reset();
		return false;
	}

	CBaseBot* bot = GetBot<CBaseBot>();
	Vector origin = bot->GetAbsOrigin();
	IPlayerController* input = bot->GetControlInterface();
	const Vector& exit = m_pushLadderData.GetExitPosition();
	Vector lookAt = exit;
	lookAt.z += navgenparams->half_human_height;
	input->AimAt(lookAt, IPlayerController::LOOK_MOVEMENT, 0.5f, "Push Ladder");

	if (m_pushLadderData.IsGoingUp())
	{
		if (origin.z >= exit.z)
		{
			m_pushLadderData.Reset();
			return false;
		}

		MoveTowards(exit, MOVEWEIGHT_CRITICAL);

		if (GetGroundSpeed() <= 32.0f)
		{
			input->PressJumpButton();
		}
	}
	else
	{
		if (origin.z <= exit.z + GetStepHeight())
		{
			m_pushLadderData.Reset();
			return false;
		}

		const Vector& velocity = bot->GetAbsVelocity();

		if (velocity.z >= -16.0f)
		{
			MoveTowards(exit, MOVEWEIGHT_CRITICAL);
		}
	}

	return true;
}

CBaseEntity* IMovement::CheckIfDoorIsOpenByButtons(CBaseEntity* door) const
{
	const char* targetname = entityprops::GetEntityTargetname(door);

	if (!targetname || targetname[0] == '\0') { return nullptr; }

	std::vector<CBaseEntity*> entities;
	UtilHelpers::io::CollectedConnectedEntities("func_button", targetname, entities);

	if (entities.empty()) { return nullptr; }
	if (entities.size() == 1) { return entities[0]; }

	Vector p1 = GetBot<CBaseBot>()->GetEyeOrigin();
	CBaseEntity* selected = nullptr;
	float best = std::numeric_limits<float>::max();
	CTraceFilterWorldAndPropsOnly filter;

	for (CBaseEntity* button : entities)
	{
		Vector p2 = UtilHelpers::getWorldSpaceCenter(button);
		float dist = (p1 - p2).LengthSqr();

		if (dist < best)
		{
			trace_t tr;
			trace::line(p1, p2, MASK_SOLID, &filter, tr);

			// depending on the map setup, the nearest button might be behind a wall
			if (tr.DidHit()) { continue; }

			best = dist;
			selected = button;
		}
	}

	return selected;
}
