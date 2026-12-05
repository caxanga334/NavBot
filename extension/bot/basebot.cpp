#include NAVBOT_PCH_FILE
#include <extension.h>
#include <manager.h>
#include <extplayer.h>
#include <util/helpers.h>
#include <util/entprops.h>
#include <util/sdkcalls.h>
#include <mods/basemod.h>
#include <tier1/convar.h>
#include <sdkports/sdk_takedamageinfo.h>
#include <sdkports/sdk_traces.h>
#include <am-float.h>
#include "basebot_behavior.h"
#include "basebot.h"

#ifdef EXT_VPROF_ENABLED
#include <tier0/vprof.h>
#endif // EXT_VPROF_ENABLED

ConVar cvar_bot_difficulty("sm_navbot_skill_level", "0", FCVAR_NONE, "Skill level group to use when selecting bot difficulty. Setting this to negative to generate a random profile for each bot.");
ConVar cvar_bot_disable_behavior("sm_navbot_debug_disable_gamemode_ai", "0", FCVAR_CHEAT | FCVAR_GAMEDLL, "When set to 1, disables game mode behavior for the bot AI.");

CBaseBot::CBaseBot(edict_t* edict) : CBaseExtPlayer(edict),
	m_cmd(),
	m_viewangles(0.0f, 0.0f, 0.0f), m_homepos(0.0f, 0.0f, 0.0f)
{
	m_lastUpdateTime = 0.0f;
	m_lastUpdateDelta = 0.0f;
	m_spawnTime = -1.0f;
	m_simulationtick = -1;
	m_profile = extmanager->GetMod()->GetBotDifficultyManager()->GetProfileForSkillLevel(cvar_bot_difficulty.GetInt());
	m_isfirstspawn = false;
	m_nextupdatetime.Invalidate();
	m_joingametime = 64;
	m_controller = nullptr; // bot manager will return NULL if called here because the FL_FAKECLIENT flag isn't set yet
	m_listeners.reserve(8);
	m_basecontrol = nullptr;
	m_basemover = nullptr;
	m_basesensor = nullptr;
	m_basebehavior = nullptr;
	m_baseinventory = nullptr;
	m_basecombat = nullptr;
	m_weaponselect = 0;
	m_weaponsubtype = 0;
	m_cmdtimer.Invalidate();
	m_cmdsents = 0;
	m_debugtextoffset = 0;
#if METAMOD_PLAPI_VERSION <= 17
	m_shhooks.reserve(32);
#endif // METAMOD_PLAPI_VERSION <= 17
	m_impulse = 0;
	m_lastPrerequisite = nullptr;
	m_activeNavigator = nullptr;

	AddHooks();
}

CBaseBot::~CBaseBot()
{
	m_interfaces.clear();
	m_listeners.clear();

#if METAMOD_PLAPI_VERSION <= 17
	for (auto& hook : m_shhooks)
	{
		SH_REMOVE_HOOK_ID(hook);
	}

	m_shhooks.clear();
#endif // METAMOD_PLAPI_VERSION <= 17
}

void CBaseBot::PostAdd()
{
	if (CExtManager::ShouldFixUpBotFlags())
	{
		entprops->SetEntProp(GetIndex(), Prop_Send, "m_fFlags", 0); // clear flags
		entprops->SetEntProp(GetIndex(), Prop_Send, "m_fFlags", FL_CLIENT | FL_FAKECLIENT); // set client and fakeclient flags
	}

	if (m_controller == nullptr && botmanager != nullptr)
	{
		m_controller = botmanager->GetBotController(GetEdict());
	}

#ifdef EXT_DEBUG
	META_CONPRINTF("CBaseBot::PostAdd m_controller = %p \n", m_controller);

	int flags = 0;
	entprops->GetEntProp(GetIndex(), Prop_Send, "m_fFlags", flags);

	if ((flags & FL_FAKECLIENT) == 0)
	{
		smutils->LogError(myself, "CBaseBot::PostAdd FL_FAKECLIENT not set for bot %s!", GetClientName());
	}
#endif // EXT_DEBUG
}

float CBaseBot::GetTimeSinceLastSpawn() const
{
	return gpGlobals->curtime - m_spawnTime;
}

std::vector<IEventListener*>* CBaseBot::GetListenerVector()
{
	return &m_listeners;
}

void CBaseBot::PlayerThink()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CBaseBot::PlayerThink", "NavBot");
#endif // EXT_VPROF_ENABLED

	CBaseExtPlayer::PlayerThink(); // Call base class function first

	m_debugtextoffset = 0;

	if (IsDebugging(BOTDEBUG_TASKS))
	{
		DebugFrame();
	}

	// this needs to be before the sleep check since spectator players are dead
	// bots created by plugins will have to be handled by the 
	if (--m_joingametime <= 0)
	{
		if (!HasJoinedGame() && CanJoinGame())
		{
			TryJoinGame();
			m_joingametime = TIME_TO_TICKS(1.0f);
		}
		else if (HasJoinedGame())
		{
			m_joingametime = TIME_TO_TICKS(20.0f); // if the bot is in-game already, run this check every 20 seconds
		}
	}

	if (SleepWhenDead() && GetPlayerInfo()->IsDead())
	{
		int deadbuttons = 0;
		DeadSleepThink(deadbuttons);
		BuildUserCommand(deadbuttons); // Still send empty usercommands while dead
		ExecuteQueuedCommands();
		return;
	}

	// Clear the move weight from the last frame
	GetMovementInterface()->ClearMoveWeight();

	Frame(); // Call bot frame

	int buttons = 0;
	auto control = GetControlInterface();

	if (m_nextupdatetime.IsElapsed())
	{
		m_nextupdatetime.Start(extmanager->GetMod()->GetModSettings()->GetUpdateRate());

		Update(); // Run period update

		// Process all buttons during updates
		control->ProcessButtons(buttons);
	}
	else // Not running a full update
	{
		// Keep last cmd buttons pressed + any new button pressed
		buttons = control->GetOldButtonsToSend();
	}

	// This needs to be the last call on a bot think cycle
	BuildUserCommand(buttons);
	control->OnPostRunCommand();
	// Execute the command at the end of the tick since the BOT AI might queue commands on this tick
	ExecuteQueuedCommands(); // Run queue commands
}

void CBaseBot::NavAreaChanged(CNavArea* old, CNavArea* current)
{
	/* 
	 * Called by the base class when updating the last known nav area 
	 * Propagate the event to the behavior
	*/

	this->OnNavAreaChanged(old, current);
}

void CBaseBot::RefreshDifficulty(const CDifficultyManager* manager)
{
	m_profile = manager->GetProfileForSkillLevel(cvar_bot_difficulty.GetInt());

	for (auto iface : m_interfaces)
	{
		iface->OnDifficultyProfileChanged();
	}
}

void CBaseBot::Reset()
{
	m_nextupdatetime.Invalidate();
	m_lastPrerequisite = nullptr;
	m_clearLastPrerequisiteTimer.Invalidate();
	m_weaponselect = 0;
	m_weaponsubtype = 0;

	for (auto iface : m_interfaces)
	{
		iface->Reset();
	}
}

void CBaseBot::Update()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CBaseBot::Update", "NavBot");
#endif // EXT_VPROF_ENABLED

	const float curtime = gpGlobals->curtime;

	m_lastUpdateDelta = curtime - m_lastUpdateTime;

#ifndef NO_SOURCEPAWN_API
	extmanager->SPAPI_CallPreBotUpdate(GetIndex());
#endif // !NO_SOURCEPAWN_API

	if (m_clearLastPrerequisiteTimer.HasStarted() && m_clearLastPrerequisiteTimer.IsElapsed())
	{
		m_clearLastPrerequisiteTimer.Invalidate();
		m_lastPrerequisite = nullptr;
	}

	for (auto iface : m_interfaces)
	{
		iface->Update();
	}

	m_lastUpdateTime = curtime;
}

void CBaseBot::Frame()
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CBaseBot::Frame", "NavBot");
#endif // EXT_VPROF_ENABLED

	for (auto iface : m_interfaces)
	{
		iface->Frame();
	}
}

float CBaseBot::GetRangeTo(const Vector& pos) const
{
	return (GetAbsOrigin() - pos).Length();
}

float CBaseBot::GetRangeTo(edict_t* edict) const
{
	return (GetAbsOrigin() - edict->GetCollideable()->GetCollisionOrigin()).Length();
}

float CBaseBot::GetRangeTo(CBaseEntity* entity) const
{
	return (GetAbsOrigin() - reinterpret_cast<IServerEntity*>(entity)->GetCollideable()->GetCollisionOrigin()).Length();
}

float CBaseBot::GetRangeToSqr(const Vector& pos) const
{
	return (GetAbsOrigin() - pos).LengthSqr();
}

float CBaseBot::GetRangeToSqr(edict_t* edict) const
{
	return (GetAbsOrigin() - edict->GetCollideable()->GetCollisionOrigin()).LengthSqr();
}

float CBaseBot::GetRangeToSqr(CBaseEntity* entity) const
{
	return (GetAbsOrigin() - reinterpret_cast<IServerEntity*>(entity)->GetCollideable()->GetCollisionOrigin()).LengthSqr();
}

bool CBaseBot::IsRangeGreaterThan(const Vector& pos, const float range) const
{
	Vector to = (pos - GetAbsOrigin());
	return to.Length() > range;
}

bool CBaseBot::IsRangeGreaterThan(edict_t* edict, const float range) const
{
	Vector to = (edict->GetCollideable()->GetCollisionOrigin() - GetAbsOrigin());
	return to.Length() > range;
}

bool CBaseBot::IsRangeGreaterThan(CBaseEntity* entity, const float range) const
{
	Vector to = (GetAbsOrigin() - reinterpret_cast<IServerEntity*>(entity)->GetCollideable()->GetCollisionOrigin());
	return to.Length() > range;
}

bool CBaseBot::IsRangeLessThan(const Vector& pos, const float range) const
{
	Vector to = (pos - GetAbsOrigin());
	return to.Length() < range;
}

bool CBaseBot::IsRangeLessThan(edict_t* edict, const float range) const
{
	Vector to = (edict->GetCollideable()->GetCollisionOrigin() - GetAbsOrigin());
	return to.Length() < range;
}

bool CBaseBot::IsRangeLessThan(CBaseEntity* entity, const float range) const
{
	Vector to = (GetAbsOrigin() - reinterpret_cast<IServerEntity*>(entity)->GetCollideable()->GetCollisionOrigin());
	return to.Length() < range;
}

bool CBaseBot::IsAbleToBreak(CBaseEntity* entity, const int flags)
{
	CBaseMod* mod = extmanager->GetMod();

	if ((flags & BREAKQUERYFLAG_NOEXPLOSIVES) != 0)
	{
		if (modhelpers->IsBreakableExplosive(entity))
		{
			return false;
		}
	}

	if (modhelpers->IsEntityDamageable(entity, mod->GetModSettings()->GetBreakableMaxHealth()) &&
		modhelpers->IsEntityDamageableBy(entity, GetEntity()) &&
		modhelpers->IsEntityBreakable(entity))
	{
		return true;
	}

	return false;
}

void CBaseBot::RegisterInterface(IBotInterface* iface)
{
	m_interfaces.push_back(iface);
	m_listeners.push_back(iface);
}

void CBaseBot::BuildUserCommand(const int buttons)
{
	if (!RunPlayerCommands())
	{
		return;
	}

	int commandnumber = m_cmd.command_number;
	auto mover = GetMovementInterface();
	auto control = GetControlInterface();

	m_cmd.Reset();

	commandnumber++;
	m_cmd.command_number = commandnumber;
	m_cmd.tick_count = gpGlobals->tickcount;
	m_cmd.impulse = static_cast<byte>(m_impulse);
	m_cmd.viewangles = m_viewangles; // set view angles
	m_cmd.weaponselect = m_weaponselect; // send weapon select
	m_cmd.weaponsubtype = m_weaponsubtype; // send weapon subtype
	m_cmd.buttons = buttons; // send buttons
	m_cmd.random_seed = CBaseBot::s_usercmdrng.GetRandomInt<int>(0, 0x7fffffff);

	float forwardspeed = 0.0f;
	float sidespeed = 0.0f;
	float upspeed = 0.0f;
	const float desiredspeed = mover->GetDesiredSpeed();

	if ((buttons & GamedataConstants::s_user_buttons.forward) != 0)
	{
		forwardspeed = desiredspeed;
	}
	else if ((buttons & GamedataConstants::s_user_buttons.backward) != 0)
	{
		forwardspeed = -desiredspeed;
	}

	if ((buttons & GamedataConstants::s_user_buttons.moveright) != 0)
	{
		sidespeed = desiredspeed;
	}
	else if ((buttons & GamedataConstants::s_user_buttons.moveleft) != 0)
	{
		sidespeed = -desiredspeed;
	}

	if (control->IsPressingMoveUpButton())
	{
		upspeed = desiredspeed;
	}
	else if (control->IsPressingMoveDownButton())
	{
		upspeed = -desiredspeed;
	}

	if (control->ShouldApplyScale())
	{
		forwardspeed = forwardspeed * control->GetForwardScale();
		sidespeed = sidespeed * control->GetSideScale();
	}

	m_cmd.forwardmove = forwardspeed;
	m_cmd.sidemove = sidespeed;
	m_cmd.upmove = upspeed;

	RunUserCommand(&m_cmd);

	m_weaponselect = 0;
	m_impulse = 0;
}

void CBaseBot::RunUserCommand(CBotCmd* ucmd)
{
#if EXT_DEBUG
	// Check the user command for invalid values

	if (ke::IsNaN<float>(ucmd->forwardmove) || ke::IsInfinite<float>(ucmd->forwardmove))
	{
		smutils->LogError(myself, "%s Bogus CBotCmd::forwardmove", GetClientName());
	}

	if (ke::IsNaN<float>(ucmd->sidemove) || ke::IsInfinite<float>(ucmd->sidemove))
	{
		smutils->LogError(myself, "%s Bogus CBotCmd::sidemove", GetClientName());
	}

	if (ucmd->viewangles.x < -89.0f || ucmd->viewangles.x > 89.0f)
	{
		smutils->LogError(myself, "%s Bogus CBotCmd::viewangles.x (PITCH)", GetClientName());
	}

#endif // EXT_DEBUG

	if (!extension->ShouldCallRunPlayerCommand()) // this mod already calls runplayermove on bots, we send the bot actual cmd on the hook
	{
		return;
	}

	if (sdkcalls->IsProcessUsercmdsAvailable())
	{
		sdkcalls->CBasePlayer_ProcessUsercmds(GetEntity(), ucmd);
		SnapEyeAngles(ucmd->viewangles);
	}
	else
	{
#ifdef EXT_DEBUG
		if (botmanager == nullptr && m_controller == nullptr)
		{
			smutils->LogError(myself, "FATAL: Current mod lacks the bot interface manager! This mod needs ProcessUsercmds!");
			return;
		}
#endif // EXT_DEBUG

		m_controller->RunPlayerMove(ucmd);
	}
}

IPlayerController* CBaseBot::GetControlInterface() const
{
	if (!m_basecontrol)
	{
		m_basecontrol = std::make_unique<IPlayerController>(const_cast<CBaseBot*>(this));
	}

	return m_basecontrol.get();
}

IMovement* CBaseBot::GetMovementInterface() const
{
	if (!m_basemover)
	{
		m_basemover = std::make_unique<IMovement>(const_cast<CBaseBot*>(this));
	}

	return m_basemover.get();
}

ISensor* CBaseBot::GetSensorInterface() const
{
	if (!m_basesensor)
	{
		m_basesensor = std::make_unique<ISensor>(const_cast<CBaseBot*>(this));
	}

	return m_basesensor.get();
}

IBehavior* CBaseBot::GetBehaviorInterface() const
{
	if (!m_basebehavior)
	{
		m_basebehavior = std::make_unique<CBaseBotBehavior>(const_cast<CBaseBot*>(this));
	}

	return m_basebehavior.get();
}

IInventory* CBaseBot::GetInventoryInterface() const
{
	if (!m_baseinventory)
	{
		m_baseinventory = std::make_unique<IInventory>(const_cast<CBaseBot*>(this));
	}

	return m_baseinventory.get();
}

ISquad* CBaseBot::GetSquadInterface() const
{
	if (!m_basesquad)
	{
		m_basesquad = std::make_unique<ISquad>(const_cast<CBaseBot*>(this));
	}

	return m_basesquad.get();
}

ICombat* CBaseBot::GetCombatInterface() const
{
	if (!m_basecombat)
	{
		m_basecombat = std::make_unique<ICombat>(const_cast<CBaseBot*>(this));
	}

	return m_basecombat.get();
}

ISharedBotMemory* CBaseBot::GetSharedMemoryInterface() const
{
	return extmanager->GetMod()->GetSharedBotMemory(GetCurrentTeamIndex());
}

void CBaseBot::Spawn()
{
	if (m_isfirstspawn == false)
	{
		m_isfirstspawn = true;
		FirstSpawn();
	}

#ifdef EXT_DEBUG

	auto speed = GetMaxSpeed();

	if (speed <= 0.1f)
	{
		// Warn developers if this is 0
		smutils->LogError(myself, "CBasePlayer::m_flMaxspeed == %g", speed);
	}

#endif // EXT_DEBUG

	m_spawnTime = gpGlobals->curtime;
	m_homepos = GetAbsOrigin();

	// Clear and force an update on the last known area so bot behavior correctly computes a path from the bot's current positon.
	// This must be done BEFORE the Reset call.
	ClearLastKnownNavArea();
	UpdateLastKnownNavArea(true);

#ifdef EXT_DEBUG
	// Limit this to debug builds. It may be triggered when the bot joins the server.
	if (GetLastKnownNavArea() == nullptr)
	{
		META_CONPRINTF("[NavBot] Warning: Bot spawned outside the nav mesh at <%g %g %g>! \n", m_homepos.x, m_homepos.y, m_homepos.z);
	}
#endif // EXT_DEBUG

	Reset();
}

void CBaseBot::FirstSpawn()
{
}

void CBaseBot::Killed()
{
}

void CBaseBot::OnTakeDamage_Alive(const CTakeDamageInfo& info)
{
}

void CBaseBot::TryJoinGame()
{
	SourceMod::IGameConfig* gamedata = extension->GetExtensionGameData();

	const char* command = gamedata->GetKeyValue("BotJoinGameCommand");

	if (command)
	{
		std::string szValue(command);
		std::stringstream stream(szValue);
		std::string token;

		while (std::getline(stream, token, ','))
		{
			DelayedFakeClientCommand(token.c_str());
		}
	}
}

/**
 * @brief Makes the bot select a weapon via console command 'use'.
 * @param szclassname Classname of the weapon to select
*/
void CBaseBot::SelectWeaponByCommand(const char* szclassname) const
{
	char command[128];
	ke::SafeSprintf(command, sizeof(command), "use %s", szclassname);
	serverpluginhelpers->ClientCommand(GetEdict(), command);
}

void CBaseBot::FakeClientCommand(const char* command) const
{
	serverpluginhelpers->ClientCommand(GetEdict(), command);
}

CBaseEntity* CBaseBot::SelectNearestEntity(CBaseEntity* first, CBaseEntity* second) const
{
	Vector origin = GetEyeOrigin();
	Vector p1 = UtilHelpers::getWorldSpaceCenter(first);
	Vector p2 = UtilHelpers::getWorldSpaceCenter(second);

	if ((p1 - origin).LengthSqr() <= (p2 - origin).Length2DSqr())
	{
		return first;
	}

	return second;
}

void CBaseBot::ExecuteQueuedCommands()
{
	if (m_cmdqueue.empty())
	{
		return;
	}

	if (!m_cmdtimer.HasStarted() || m_cmdtimer.IsGreaterThen(1.1f))
	{
		m_cmdtimer.Start();
		m_cmdsents = 0; // reset the counter
	}

	if (m_cmdsents >= CBaseBot::m_maxStringCommandsPerSecond)
	{
		return;
	}

	while (m_cmdsents <= CBaseBot::m_maxStringCommandsPerSecond)
	{
		// Keep pushing commands until empty or we hit the limit per second

		auto& next = m_cmdqueue.front();
		serverpluginhelpers->ClientCommand(GetEdict(), next.c_str());
		m_cmdqueue.pop();
		m_cmdsents++;

		if (m_cmdqueue.empty())
		{
			return;
		}
	}

}

bool CBaseBot::IsLineOfFireClear(const Vector& to) const
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("CBaseBot::IsLineOfFireClean", "NavBot");
#endif // EXT_VPROF_ENABLED

#if 0
	CBaseBotTraceFilterLineOfFire filter{ this };
#else
	CTraceFilterWorldAndPropsOnly filter;
#endif // 0
	trace_t result;
	trace::line(GetEyeOrigin(), to, MASK_SHOT, &filter, result);
	return !result.DidHit();
}

void CBaseBot::SendChatMessage(const char* message)
{
	constexpr std::size_t MAX_SIZE = 255U;

	std::unique_ptr<char[]> cmd = std::make_unique<char[]>(MAX_SIZE);

	ke::SafeSprintf(cmd.get(), MAX_SIZE, "say %s", message);
	DelayedFakeClientCommand(cmd.get());
}

void CBaseBot::SendTeamChatMessage(const char* message)
{
	constexpr std::size_t MAX_SIZE = 255U;

	std::unique_ptr<char[]> cmd = std::make_unique<char[]>(MAX_SIZE);

	ke::SafeSprintf(cmd.get(), MAX_SIZE, "say_team %s", message);
	DelayedFakeClientCommand(cmd.get());
}

CBaseBotTraceFilterLineOfFire::CBaseBotTraceFilterLineOfFire(const CBaseBot* bot, const bool ignoreAllies) :
	trace::CTraceFilterSimple(bot->GetEntity(), COLLISION_GROUP_NONE)
{
	m_bot = bot;
	m_sensor = bot->GetSensorInterface();
	m_ignoreAllies = ignoreAllies;
}

bool CBaseBotTraceFilterLineOfFire::ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask)
{
	if (trace::CTraceFilterSimple::ShouldHitEntity(pHandleEntity, contentsMask))
	{
		CBaseEntity* pEntity = trace::EntityFromEntityHandle(pHandleEntity);

		if (pEntity && !m_sensor->IsIgnored(pEntity))
		{
			// Don't collide with enemies
			if (m_sensor->IsEnemy(pEntity))
			{
				return false;
			}

			if (m_ignoreAllies && m_sensor->IsFriendly(pEntity))
			{
				return false;
			}
		}

		return true;
	}

	return false;
}