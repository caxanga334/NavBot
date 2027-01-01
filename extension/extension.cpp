/**
 * vim: set ts=4 :
 * =============================================================================
 * SourceMod Sample Extension
 * Copyright (C) 2004-2008 AlliedModders LLC.  All rights reserved.
 * =============================================================================
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License, version 3.0, as published by the
 * Free Software Foundation.
 * 
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * As a special exception, AlliedModders LLC gives you permission to link the
 * code of this program (as well as its derivative works) to "Half-Life 2," the
 * "Source Engine," the "SourcePawn JIT," and any Game MODs that run on software
 * by the Valve Corporation.  You must obey the GNU General Public License in
 * all respects for all other code used.  Additionally, AlliedModders LLC grants
 * this exception to all derivative works.  AlliedModders LLC defines further
 * exceptions, found in LICENSE.txt (as of this writing, version JULY-31-2007),
 * or <http://www.sourcemod.net/license.php>.
 *
 * Version: $Id$
 */

#include NAVBOT_PCH_FILE
#include <filesystem>
#include <string>

#include "extension.h"
#include "manager.h"
#include "natives.h"
#include <util/entprops.h>
#include <util/helpers.h>
#include <util/librandom.h>
#include <util/sdkcalls.h>
#include <util/timers.h>
#include <mods/basemod.h>
#include <bot/basebot.h>
#include <sdkports/sdk_takedamageinfo.h>
#include "sourcepawn/misc.h"
#include "sourcepawn/spmanager.h"
#include "bot/interfaces/weapons/dynamic_priority_manager.h"
#include "util/gamedata_const.h"
#include "navmesh/nav_mesh.h"
#include "rcnav/rc_nav_manager.h"
#include "mod_loader.h"

#ifdef EXT_GENERATED_BUILD
#include <navbot_version_auto.h>
#endif // EXT_GENERATED_BUILD


#if defined(EXT_DEBUG)
#include "util/prediction.h"
#include <tier1/KeyValues.h>
#endif // defined(EXT_DEBUG)

#ifdef EXT_VPROF_ENABLED
#include <tier0/vprof.h>
#endif // EXT_VPROF_ENABLED

/**
 * @file extension.cpp
 * @brief Implement extension code here.
 */


CGlobalVars* gpGlobals = nullptr;
IVDebugOverlay* debugoverlay = nullptr;
// IVEngineServer* engine = nullptr;
IServerGameDLL* servergamedll = nullptr;
IServerGameEnts* servergameents = nullptr;
IEngineTrace* enginetrace = nullptr;
IEngineSound* enginesound = nullptr;
CNavMesh* TheNavMesh = nullptr;
IPlayerInfoManager* playerinfomanager = nullptr;
IServerGameClients* gameclients = nullptr;
IGameEventManager2* gameeventmanager = nullptr;
IPhysicsSurfaceProps* physprops = nullptr;
IVModelInfo* modelinfo = nullptr;
IMDLCache* imdlcache = nullptr;
IFileSystem* filesystem = nullptr;
ICvar* icvar = nullptr;
#if SOURCE_ENGINE <= SE_DARKMESSIAH
ICvar* g_pCVar = nullptr;
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH
IServerTools* servertools = nullptr;
IServerPluginHelpers* serverpluginhelpers = nullptr;
IStaticPropMgrServer* staticpropmgr = nullptr;
ISpatialPartition* partition = nullptr;
IPhysicsCollision* physicscollision = nullptr;

IBinTools* g_pBinTools = nullptr;
ISDKTools* g_pSDKTools = nullptr;
ISDKHooks* g_pSDKHooks = nullptr;

CBaseEntityList* g_EntList = nullptr;

IBotManager* botmanager = nullptr;
NavBotExt* extension = nullptr;
CExtManager* extmanager = nullptr;
NavBotExt g_NavBotExt;		/**< Global singleton for extension's main interface */


#ifdef EXT_GENERATED_BUILD
static ConVar navbot_version("sm_navbot_version", NAVBOT_BUILD_VERSION, FCVAR_NOTIFY | FCVAR_DONTRECORD | FCVAR_SPONLY, "Extension version convar.");
static ConVar navbot_commit("sm_navbot_commit", NAVBOT_BUILD_LONG_HASH, FCVAR_NOTIFY | FCVAR_DONTRECORD | FCVAR_SPONLY, "Extension version convar.");
#else
static ConVar navbot_version("sm_navbot_version", SMEXT_CONF_VERSION, FCVAR_NOTIFY | FCVAR_DONTRECORD | FCVAR_SPONLY, "Extension version convar.");
#endif // EXT_GENERATED_BUILD

static_assert(sizeof(Vector) == 12, "Size of Vector class is not 12 bytes (3 x 4 bytes float)!");

// v17 or lower: Use SourceHook
#if METAMOD_PLAPI_VERSION < 18

SH_DECL_HOOK1_void(IServerGameDLL, GameFrame, SH_NOATTRIB, 0, bool);

#if SOURCE_ENGINE <= SE_DARKMESSIAH
// Source 2006
SH_DECL_HOOK1_void(IServerGameClients, ClientCommand, SH_NOATTRIB, 0, edict_t*);
#else
// Source 2007 and newer
SH_DECL_HOOK2_void(IServerGameClients, ClientCommand, SH_NOATTRIB, 0, edict_t*, const CCommand&);
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH

SH_DECL_HOOK1_void(IServerGameClients, SetCommandClient, SH_NOATTRIB, 0, int);


#endif // METAMOD_PLAPI_VERSION < 18


SMEXT_LINK(&g_NavBotExt);

namespace Utils
{
	inline static void CreateDataDirectory(const char* mod)
	{
		std::unique_ptr<char[]> path = std::make_unique<char[]>(PLATFORM_MAX_PATH);
		smutils->BuildPath(SourceMod::Path_SM, path.get(), PLATFORM_MAX_PATH, "data/navbot/%s", mod);

		auto exists = std::filesystem::exists(path.get());

		if (!exists)
		{
			auto result = std::filesystem::create_directories(path.get());

			if (!result)
			{
				smutils->LogError(myself, "Failed to create data directory!");
			}
			else
			{
				smutils->LogMessage(myself, "Data directory created!");
			}
		}
	}

	inline static void CreateConfigDirectory(const char* mod)
	{
		std::unique_ptr<char[]> path = std::make_unique<char[]>(PLATFORM_MAX_PATH);
		smutils->BuildPath(SourceMod::Path_SM, path.get(), PLATFORM_MAX_PATH, "configs/navbot/%s", mod);

		auto exists = std::filesystem::exists(path.get());

		if (!exists)
		{
			auto result = std::filesystem::create_directories(path.get());

			if (!result)
			{
				smutils->LogError(myself, "Failed to create configs directory!");
			}
			else
			{
				smutils->LogMessage(myself, "Configs directory created!");
			}
		}
	}

	template <typename T, typename F>
	inline static T* GetOptionalInterface(ISmmAPI* ismm, F factory, std::string_view versionstr, int minver = -1)
	{
		void* ptr = ismm->VInterfaceMatch(factory, versionstr.data(), minver);

		if (ptr == nullptr)
		{
#ifdef EXT_DEBUG
			META_CONPRINTF("Could not get pointer to optional interface: %s \n", versionstr.data());
#endif // EXT_DEBUG

			return nullptr;
		}

		return reinterpret_cast<T*>(ptr);
	}
}

NavBotExt::NavBotExt()
{
	m_hookruncmd = false;
	m_botsAreSupported = true; // default to true, set to false on failures
	m_commandClientIndex = 0;
	m_cfg_navbot = nullptr;
	m_cfg_sdktools = nullptr;
	m_cfg_sdkhooks = nullptr;
}


bool NavBotExt::SDK_OnLoad(char* error, size_t maxlen, bool late)
{
	extension = this;
	m_hookruncmd = false;
	m_cfg_navbot = nullptr;
	m_cfg_sdkhooks = nullptr;
	m_cfg_sdktools = nullptr;
	// generate a random seed for the global generators
	librandom::ReSeedGlobalGenerators();

	CTimerSystem::CreateTimerSystem();

	if (!gameconfs->LoadGameConfigFile("navbot.games", &m_cfg_navbot, error, maxlen))
	{
		smutils->LogError(myself, "Failed to open NavBot gamedata file!");
		gameconfs->CloseGameConfigFile(m_cfg_navbot);
		return false;
	}

	if (!gameconfs->LoadGameConfigFile("sdktools.games", &m_cfg_sdktools, error, maxlen))
	{
		smutils->LogError(myself, "Failed to open SDKTools gamedata file!");
		gameconfs->CloseGameConfigFile(m_cfg_sdktools);
		return false;
	}

	if (!gameconfs->LoadGameConfigFile("sdkhooks.games", &m_cfg_sdkhooks, error, maxlen))
	{
		smutils->LogError(myself, "Failed to load SDKHooks gamedata!");
		gameconfs->CloseGameConfigFile(m_cfg_sdkhooks);
		return false;
	}

	if (!ExtModLoader::ModLoaderFileExists())
	{
		ke::SafeStrcpy(error, maxlen, "mod_loader.cfg not present, not parsing!");
		return false;
	}

	if (!GamedataConstants::Initialize(m_cfg_navbot))
	{
		ke::SafeStrcpy(error, maxlen, "Failed to initialize gamedata constants!");
		return false;
	}

	if (!CExtManager::ParseGamedata(m_cfg_navbot))
	{
		ke::SafeStrcpy(error, maxlen, "Failed to initialize manager gamedata!");
		return false;
	}

	if (!ICombat::DangerScanParseGamedata())
	{
		ke::SafeStrcpy(error, maxlen, "Failed to initialize combat interface gamedata!");
		return false;
	}

	if (!CRCNavmeshManager::InitGamedata(m_cfg_navbot))
	{
		ke::SafeStrcpy(error, maxlen, "Failed to initialize Recast gamedata!");
		return false;
	}

	const char* value = m_cfg_navbot->GetKeyValue("HookPlayerRunCMD");

	if (value)
	{
		int i = atoi(value);
		m_hookruncmd = (i != 0);
	}

	value = m_cfg_navbot->GetKeyValue("NoBots");

	if (value)
	{
		int i = atoi(value);

		if (i != 0)
		{
			smutils->LogMessage(myself, "Bot support disabled by gamedata!");
			m_botsAreSupported = false;
		}
	}

	value = m_cfg_navbot->GetKeyValue("NotSupported");

	if (value && UtilHelpers::StringToBoolean(value))
	{
		ke::SafeStrcpy(error, maxlen, "Error: This mod is not supported by NavBot!");
		return false;
	}

	int offset = 0;

	if (m_hookruncmd)
	{
		smutils->LogMessage(myself, "CBasePlayer::PlayerRunCommand hook enabled!");
	}

	if (!CBaseExtPlayer::InitHooks(m_cfg_navbot, m_cfg_sdkhooks, m_cfg_sdktools))
	{
		ke::SafeSprintf(error, maxlen, "Failed to setup player hooks!");
		return false;
	}

	if (!CBaseBot::InitHooks(m_cfg_navbot, m_cfg_sdkhooks, m_cfg_sdktools))
	{
		smutils->LogMessage(myself, "Bot support disabled: Failed to setup virtual hooks used by bots.");
		m_botsAreSupported = false;
	}

	if (!IMovement::InitializeGameData(m_cfg_navbot))
	{
		ke::SafeSprintf(error, maxlen, "Failed during IMovement gamedata initialization!");
		return false;
	}

	if (gamehelpers->GetGlobalEntityList() == nullptr)
	{
		ke::SafeSprintf(error, maxlen, "NULL g_EntList from IGameHelpers!");
		return false;
	}

	// Init will grab the offset values from the gamedata files.
	if (!sdkcalls->Init())
	{
		smutils->LogMessage(myself, "Bot support disabled: Failed to setup virtual SDK Calls used by bots.");
		m_botsAreSupported = false;
	}

	value = m_cfg_navbot->GetKeyValue("FailIfNoBots");

	if (value && atoi(value) != 0 && !m_botsAreSupported)
	{
		ke::SafeSprintf(error, maxlen, "Bot support is not available but gamedata tell us that bots should be supported for this mod!");
		return false;
	}

	// This stuff needs to be after any load failures so we don't causes other stuff to crash
	CONVAR_REGISTER(this);
	SourcePawnManager::Init();
	playerhelpers->AddClientListener(this);
	sharesys->AddDependency(myself, "bintools.ext", true, true);
	sharesys->AddDependency(myself, "sdktools.ext", true, true);
	sharesys->AddDependency(myself, "sdkhooks.ext", true, true);
	sharesys->RegisterLibrary(myself, "navbot");
	spmisc::RegisterNavBotMultiTargetFilter();

	MathLib_Init(2.2f, 2.2f, 0.0f, 2);

	return true;
}

void NavBotExt::SDK_OnUnload()
{
	CTimerSystem::DestroyTimerSystem();
	CDynamicPriorityManager::GetManager().OnShutdown();
	spmisc::UnregisterNavBotMultiTargetFilter();
	gameconfs->CloseGameConfigFile(m_cfg_navbot);
	gameconfs->CloseGameConfigFile(m_cfg_sdktools);
	gameconfs->CloseGameConfigFile(m_cfg_sdkhooks);
	m_cfg_navbot = nullptr;
	m_cfg_sdktools = nullptr;
	m_cfg_sdkhooks = nullptr;

	CRCNavmeshManager::s_instance = nullptr;

	delete TheNavMesh;
	TheNavMesh = nullptr;

	delete extmanager;
	extmanager = nullptr;

	spmanager->OnUnload();
#if SOURCE_ENGINE >= SE_ORANGEBOX
	ConVar_Unregister();
#endif // SOURCE_ENGINE >= SE_ORANGEBOX
}

void NavBotExt::SDK_OnAllLoaded()
{
	SM_GET_LATE_IFACE(BINTOOLS, g_pBinTools);
	SM_GET_LATE_IFACE(SDKTOOLS, g_pSDKTools);
	SM_GET_LATE_IFACE(SDKHOOKS, g_pSDKHooks);

	g_EntList = reinterpret_cast<CBaseEntityList*>(gamehelpers->GetGlobalEntityList());

	if (extmanager == nullptr)
	{
		extmanager = new CExtManager;
		extmanager->OnAllLoaded();

		const std::string& gamefolder = extmanager->GetMod()->GetModFolder();

		Utils::CreateDataDirectory(gamefolder.c_str());
		Utils::CreateConfigDirectory(gamefolder.c_str());

		if (!m_botsAreSupported)
		{
			extmanager->NotifyBotsAreUnsupported();
		}
	}

	if (TheNavMesh == nullptr)
	{
		auto mod = extmanager->GetMod();
		TheNavMesh = mod->NavMeshFactory();

		try
		{
			TheNavMesh->LoadEditSounds(m_cfg_navbot);
		}
		catch (const std::exception& ex)
		{
			smutils->LogError(myself, "Exception throw by CNavMesh::LoadEditSounds! %s", ex.what());
		}

		try
		{
			TheNavMesh->InitializeGameData(m_cfg_navbot);
		}
		catch (const std::exception& ex)
		{
			smutils->LogError(myself, "C++ exception throw during Nav Mesh gamedata initialization! %s", ex.what());
		}
	}

	CRCNavmeshManager::s_instance = std::make_unique<CRCNavmeshManager>();

	entprops->Init(true);
	sdkcalls->PostInit(); // setup the calls

	extmanager->GetMod()->RegisterCommands();
	TheNavMesh->RegisterCommands();

	extmanager->GetMod()->CreateNavMeshes(CRCNavmeshManager::Get());

#ifndef NO_SOURCEPAWN_API
	spmanager->SetupHandles();

	natives::setup(m_natives);
	natives::navmesh::setup(m_natives);
	natives::navarea::setup(m_natives);
	natives::navmesh::collector::setup(m_natives);
	natives::mods::setup(m_natives);
	natives::baseplayer::setup(m_natives);
	natives::bots::setup(m_natives);
	natives::bots::interfaces::path::setup(m_natives);
	natives::bots::interfaces::sensor::setup(m_natives);
	natives::bots::interfaces::playercontroller::setup(m_natives);
	natives::bots::interfaces::dynamicpriority::setup(m_natives);
	natives::utils::setup(m_natives);
	m_natives.push_back({ nullptr, nullptr });
	sharesys->AddNatives(myself, m_natives.data());
	smutils->LogMessage(myself, "Registered %i natives.", m_natives.size() - 1);
#endif // !NO_SOURCEPAWN_API

	SourceMod::sm_sendprop_info_t info;

	if (gamehelpers->FindSendPropInfo("CBasePlayer", "m_fFlags", &info))
	{
		SendProp* prop = info.prop;
		
		// Some mods changed m_fFlags to send 32 bits, in this case we can't validate it
		if (prop->m_nBits != PLAYER_FLAG_BITS && prop->m_nBits <= 13)
		{
			// If we get here this means the FL_* flags values are potentially wrong for this mod.
			smutils->LogError(myself, "CBasePlayer::m_fFlags networked bits (%i) doesn't match the SendProp::m_nBits (%i)!", PLAYER_FLAG_BITS, prop->m_nBits);
		}
	}
	else
	{
		// if we get here we have even bigger problems
		smutils->LogError(myself, "Failed to get CBasePlayer::m_fFlags SendProp!");
	}
}

bool NavBotExt::SDK_OnMetamodLoad(ISmmAPI* ismm, char* error, size_t maxlen, bool late)
{
	GET_V_IFACE_CURRENT(GetServerFactory, servergameents, IServerGameEnts, INTERFACEVERSION_SERVERGAMEENTS);
	GET_V_IFACE_CURRENT(GetEngineFactory, enginetrace, IEngineTrace, INTERFACEVERSION_ENGINETRACE_SERVER);
	GET_V_IFACE_CURRENT(GetEngineFactory, enginesound, IEngineSound, IENGINESOUND_SERVER_INTERFACE_VERSION);
	// GET_V_IFACE_ANY(GetEngineFactory, engine, IVEngineServer, INTERFACEVERSION_VENGINESERVER);
	// IGameEventManager2 needs to be GET_V_IFACE_CURRENT or an older version will be used and things are going to crash
	GET_V_IFACE_CURRENT(GetEngineFactory, gameeventmanager, IGameEventManager2, INTERFACEVERSION_GAMEEVENTSMANAGER2);
	GET_V_IFACE_CURRENT(GetEngineFactory, physprops, IPhysicsSurfaceProps, VPHYSICS_SURFACEPROPS_INTERFACE_VERSION);
	GET_V_IFACE_CURRENT(GetEngineFactory, modelinfo, IVModelInfo, VMODELINFO_SERVER_INTERFACE_VERSION);
	GET_V_IFACE_CURRENT(GetFileSystemFactory, filesystem, IFileSystem, FILESYSTEM_INTERFACE_VERSION);
	GET_V_IFACE_CURRENT(GetEngineFactory, imdlcache, IMDLCache, MDLCACHE_INTERFACE_VERSION);
	GET_V_IFACE_CURRENT(GetEngineFactory, icvar, ICvar, CVAR_INTERFACE_VERSION);
	GET_V_IFACE_CURRENT(GetEngineFactory, serverpluginhelpers, IServerPluginHelpers, INTERFACEVERSION_ISERVERPLUGINHELPERS);
	GET_V_IFACE_ANY(GetServerFactory, servergamedll, IServerGameDLL, INTERFACEVERSION_SERVERGAMEDLL);
	GET_V_IFACE_CURRENT(GetServerFactory, playerinfomanager, IPlayerInfoManager, INTERFACEVERSION_PLAYERINFOMANAGER);
	GET_V_IFACE_CURRENT(GetServerFactory, gameclients, IServerGameClients, INTERFACEVERSION_SERVERGAMECLIENTS);
#if SOURCE_ENGINE >= SE_ORANGEBOX
	GET_V_IFACE_CURRENT(GetServerFactory, servertools, IServerTools, VSERVERTOOLS_INTERFACE_VERSION);
#endif // SOURCE_ENGINE >= SE_ORANGEBOX
	GET_V_IFACE_CURRENT(GetEngineFactory, staticpropmgr, IStaticPropMgrServer, INTERFACEVERSION_STATICPROPMGR_SERVER);
	GET_V_IFACE_CURRENT(GetEngineFactory, partition, ISpatialPartition, INTERFACEVERSION_SPATIALPARTITION);
	GET_V_IFACE_ANY(GetEngineFactory, physicscollision, IPhysicsCollision, VPHYSICS_COLLISION_INTERFACE_VERSION);

	// Debugoverlay isn't available on dedicated servers.
	debugoverlay = Utils::GetOptionalInterface<IVDebugOverlay>(ismm, ismm->GetEngineFactory(), VDEBUG_OVERLAY_INTERFACE_VERSION);
	// It's possible to get around the lack of this interface and since this is a gamedll interface, not every mod may have it.
	botmanager = Utils::GetOptionalInterface<IBotManager>(ismm, ismm->GetServerFactory(), INTERFACEVERSION_PLAYERBOTMANAGER);

	gpGlobals = ismm->GetCGlobals();

	g_pCVar = icvar; // TO-DO: add #if source engine here

#if METAMOD_PLAPI_VERSION >= 18
	SetupHooks();
#endif // METAMOD_PLAPI_VERSION >= 18

#if METAMOD_PLAPI_VERSION >= 18
	m_hookGameFrame.Add(servergamedll);
	m_hookClientCommand.Add(gameclients);
	m_hookSetCommandClient.Add(gameclients);
#else

	SH_ADD_HOOK(IServerGameDLL, GameFrame, servergamedll, SH_MEMBER(this, &NavBotExt::Hook_GameFrame), true);

#if SOURCE_ENGINE <= SE_DARKMESSIAH
	// Source 2006
	SH_ADD_HOOK(IServerGameClients, ClientCommand, gameclients, SH_MEMBER(this, &NavBotExt::Hook_ClientCommand_OldEngine), true);
#else
	// 2007 and newer
	SH_ADD_HOOK(IServerGameClients, ClientCommand, gameclients, SH_MEMBER(this, &NavBotExt::Hook_ClientCommand), true);
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH

	SH_ADD_HOOK(IServerGameClients, SetCommandClient, gameclients, SH_MEMBER(this, &NavBotExt::Hook_IServerGameClients_SetCommandClient), false);

#endif // METAMOD_PLAPI_VERSION >= 18

	return true;
}

bool NavBotExt::SDK_OnMetamodUnload(char* error, size_t maxlen)
{

#if METAMOD_PLAPI_VERSION < 18

	SH_REMOVE_HOOK(IServerGameDLL, GameFrame, servergamedll, SH_MEMBER(this, &NavBotExt::Hook_GameFrame), false);

#if SOURCE_ENGINE <= SE_DARKMESSIAH
	// Source 2006
	SH_REMOVE_HOOK(IServerGameClients, ClientCommand, gameclients, SH_MEMBER(this, &NavBotExt::Hook_ClientCommand_OldEngine), true);
#else
	// 2007 and newer
	SH_REMOVE_HOOK(IServerGameClients, ClientCommand, gameclients, SH_MEMBER(this, &NavBotExt::Hook_ClientCommand), true);
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH

	SH_REMOVE_HOOK(IServerGameClients, SetCommandClient, gameclients, SH_MEMBER(this, &NavBotExt::Hook_IServerGameClients_SetCommandClient), false);

#endif // METAMOD_PLAPI_VERSION < 18

	return true;
}

void NavBotExt::OnCoreMapStart(edict_t* pEdictList, int edictCount, int clientMax)
{
#ifdef EXT_DEBUG
	META_CONPRINTF("[NavBot] OnCoreMapStart: %s\n", STRING(gpGlobals->mapname));
#endif // EXT_DEBUG

	librandom::ReSeedGlobalGenerators();
	extmanager->OnMapStart();
	CRCNavmeshManager::Get()->OnMapStart();
	GamedataConstants::OnMapStart(m_cfg_navbot);
	CTimerSystem::Get()->OnMapStart();
}

void NavBotExt::OnCoreMapEnd()
{
#ifdef EXT_DEBUG
	META_CONPRINT("[NavBot] OnCoreMapEnd\n");
#endif // EXT_DEBUG

	extmanager->OnMapEnd();
	CRCNavmeshManager::Get()->OnMapEnd();
	CTimerSystem::Get()->OnMapEnd();
}

bool NavBotExt::RegisterConCommandBase(ConCommandBase* pVar)
{
	return META_REGCVAR(pVar);
}

void NavBotExt::OnClientPutInServer(int client)
{
	extmanager->OnClientPutInServer(client);
}

void NavBotExt::OnClientDisconnecting(int client)
{
	extmanager->OnClientDisconnect(client);
}

#if METAMOD_PLAPI_VERSION >= 18
KHook::Return<void> NavBotExt::Hook_GameFrame(IServerGameDLL* pThis, bool simulating)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("NavBotExt::Hook_GameFrame", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (!simulating)
	{
		/* simulating will be false on empty dedicated servers. This allows the nav mesh generation to work. */
		if (TheNavMesh != nullptr && TheNavMesh->IsGenerating())
		{
			TheNavMesh->Update();
		}

		return { KHook::Action::Ignore };
	}

	if (TheNavMesh)
	{
		TheNavMesh->Update();
	}

	if (extmanager)
	{
		extmanager->Frame();
	}

	CTimerSystem::Get()->Think();

	return { KHook::Action::Ignore };
}

#if SOURCE_ENGINE <= SE_DARKMESSIAH
KHook::Return<void> NavBotExt::Hook_ClientCommand_OldEngine(IServerGameClients* pThis, edict_t* pEntity)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("NavBotExt::Hook_ClientCommand", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (extmanager != nullptr && UtilHelpers::IsValidEdict(pEntity))
	{
		auto player = playerhelpers->GetGamePlayer(pEntity);

		if (player != nullptr && player->IsInGame())
		{
			extmanager->OnClientCommand_OldEngine(pEntity, player);
		}
	}

	return { KHook::Action::Ignore };
}
#else
KHook::Return<void> NavBotExt::Hook_ClientCommand(IServerGameClients* pThis, edict_t* pEntity, const CCommand& args)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("NavBotExt::Hook_ClientCommand", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (extmanager != nullptr && UtilHelpers::IsValidEdict(pEntity))
	{
		auto player = playerhelpers->GetGamePlayer(pEntity);

		if (player != nullptr && player->IsInGame())
		{
			extmanager->OnClientCommand(pEntity, player, args);
		}
	}

	return { KHook::Action::Ignore };
}
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH

KHook::Return<void> NavBotExt::Hook_IServerGameClients_SetCommandClient(IServerGameClients* pThis, int index)
{
	m_commandClientIndex = index;
	return { KHook::Action::Ignore };
}

#else
	// v17 or lower
void NavBotExt::Hook_GameFrame(bool simulating)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("NavBotExt::Hook_GameFrame", "NavBot");
#endif // EXT_VPROF_ENABLED

	CRCNavmeshManager* nmm = CRCNavmeshManager::Get();

	if (nmm != nullptr)
	{
		nmm->Frame();
	}

	if (!simulating)
	{
		/* simulating will be false on empty dedicated servers. This allows the nav mesh generation to work. */
		if (TheNavMesh != nullptr && TheNavMesh->IsGenerating())
		{
			TheNavMesh->Update();
		}

		RETURN_META(MRES_IGNORED);
	}

	if (TheNavMesh)
	{
		TheNavMesh->Update();
	}

	if (extmanager)
	{
		extmanager->Frame();
	}

	CTimerSystem::Get()->Think();

	RETURN_META(MRES_IGNORED);
}

#if SOURCE_ENGINE <= SE_DARKMESSIAH
void NavBotExt::Hook_ClientCommand_OldEngine(edict_t* pEntity)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("NavBotExt::Hook_ClientCommand", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (extmanager != nullptr && UtilHelpers::IsValidEdict(pEntity))
	{
		auto player = playerhelpers->GetGamePlayer(pEntity);

		if (player != nullptr && player->IsInGame())
		{
			extmanager->OnClientCommand_OldEngine(pEntity, player);
		}
	}

	RETURN_META(MRES_IGNORED);
}
#else
void NavBotExt::Hook_ClientCommand(edict_t* pEntity, const CCommand& args)
{
#ifdef EXT_VPROF_ENABLED
	VPROF_BUDGET("NavBotExt::Hook_ClientCommand", "NavBot");
#endif // EXT_VPROF_ENABLED

	if (extmanager != nullptr && UtilHelpers::IsValidEdict(pEntity))
	{
		auto player = playerhelpers->GetGamePlayer(pEntity);

		if (player != nullptr && player->IsInGame())
		{
			extmanager->OnClientCommand(pEntity, player, args);
		}
	}

	RETURN_META(MRES_IGNORED);
}
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH

void NavBotExt::Hook_IServerGameClients_SetCommandClient(int index)
{
	m_commandClientIndex = index;
	RETURN_META(MRES_IGNORED);
}

#endif // METAMOD_PLAPI_VERSION >= 18

CBaseEntity* NavBotExt::GetCommandPlayer() const
{
	int idx = GetCommandClientIndex();

	if (idx > 0)
	{
		return gamehelpers->ReferenceToEntity(idx);
	}

	return nullptr;
}

bool NavBotExt::IsCommandIssuedByServerAdmin() const
{
	int idx = GetCommandClientIndex();

	// On dedicated server, must be console/RCON
	if (engine->IsDedicatedServer() && idx > 0)
	{
		return false;
	}

	// Listen server
	return idx <= 1;
}

#if METAMOD_PLAPI_VERSION >= 18

void NavBotExt::SetupHooks()
{
	m_hookGameFrame.Configure(&IServerGameDLL::GameFrame);
	m_hookGameFrame.AddContext(this, nullptr, &NavBotExt::Hook_GameFrame);
	m_hookClientCommand.Configure(&IServerGameClients::ClientCommand);
	m_hookClientCommand.AddContext(this, nullptr, &NavBotExt::Hook_ClientCommand);
	m_hookSetCommandClient.Configure(&IServerGameClients::SetCommandClient);
	m_hookSetCommandClient.AddContext(this, &NavBotExt::Hook_IServerGameClients_SetCommandClient, nullptr);
}

#endif // METAMOD_PLAPI_VERSION >= 18
