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

#ifndef _INCLUDE_SOURCEMOD_EXTENSION_PROPER_H_
#define _INCLUDE_SOURCEMOD_EXTENSION_PROPER_H_

class CUserCmd;
class IMoveHelper;
class CTakeDamageInfo;

/**
 * @file extension.h
 * @brief Sample extension code header.
 */

#include <vector>

#include "smsdk_ext.h"

#include <const.h>

#include <engine/ivdebugoverlay.h>
#include <engine/IEngineTrace.h>
#include <engine/IEngineSound.h>
#include <engine/IStaticPropMgr.h>
#include <iplayerinfo.h>
#include <vphysics_interface.h>
#include <filesystem.h>
#include <datacache/imdlcache.h>
#include <igameevents.h>
#include <toolframework/itoolentity.h>
#include <entitylist_base.h>
#include <ISDKTools.h>
#include <IBinTools.h>
#include <ISDKHooks.h>
#include <ispatialpartition.h>

/**
 * @brief Sample implementation of the SDK Extension.
 * Note: Uncomment one of the pre-defined virtual functions in order to use it.
 */
class NavBotExt final : public SDKExtension, public IConCommandBaseAccessor, public SourceMod::IClientListener
{
public:
	NavBotExt();

	/**
	 * @brief This is called after the initial loading sequence has been processed.
	 *
	 * @param error		Error message buffer.
	 * @param maxlen	Size of error message buffer.
	 * @param late		Whether or not the module was loaded after map load.
	 * @return			True to succeed loading, false to fail.
	 */
	bool SDK_OnLoad(char *error, size_t maxlen, bool late) final;
	
	/**
	 * @brief This is called right before the extension is unloaded.
	 */
	void SDK_OnUnload() final;

	/**
	 * @brief This is called once all known extensions have been loaded.
	 * Note: It is is a good idea to add natives here, if any are provided.
	 */
	void SDK_OnAllLoaded() final;

	/**
	 * @brief Called when the pause state is changed.
	 */
	//virtual void SDK_OnPauseChange(bool paused);

	/**
	 * @brief this is called when Core wants to know if your extension is working.
	 *
	 * @param error		Error message buffer.
	 * @param maxlen	Size of error message buffer.
	 * @return			True if working, false otherwise.
	 */
	//virtual bool QueryRunning(char *error, size_t maxlen);
public:
#if defined SMEXT_CONF_METAMOD
	/**
	 * @brief Called when Metamod is requesting the extension (ISmmPlugin) interface.
	 *
	 * @param mvi			Struct that contains Metamod version, SourceHook version, Plugin version and Source Engine version.
	 * @param mli			Struct that contains the library file name and path being loaded.
	 * @return				The ISmmPlugin interface.
	 */
	// virtual METAMOD_PLUGIN* SDK_OnMetamodCreateInterface(const MetamodVersionInfo* mvi, const MetamodLoaderInfo* mli);

	/**
	 * @brief Called when Metamod is attached, before the extension version is called.
	 *
	 * @param error			Error buffer.
	 * @param maxlen		Maximum size of error buffer.
	 * @param late			Whether or not Metamod considers this a late load.
	 * @return				True to succeed, false to fail.
	 */
	bool SDK_OnMetamodLoad(ISmmAPI *ismm, char *error, size_t maxlen, bool late) final;

	/**
	 * @brief Called when Metamod is detaching, after the extension version is called.
	 * NOTE: By default this is blocked unless sent from SourceMod.
	 *
	 * @param error			Error buffer.
	 * @param maxlen		Maximum size of error buffer.
	 * @return				True to succeed, false to fail.
	 */
	bool SDK_OnMetamodUnload(char *error, size_t maxlen) final;

	/**
	 * @brief Called when Metamod's pause state is changing.
	 * NOTE: By default this is blocked unless sent from SourceMod.
	 *
	 * @param paused		Pause state being set.
	 * @param error			Error buffer.
	 * @param maxlen		Maximum size of error buffer.
	 * @return				True to succeed, false to fail.
	 */
	//virtual bool SDK_OnMetamodPauseChange(bool paused, char *error, size_t maxlen);
#endif

public:
	/**
	 * @brief Called on server activation before plugins receive the OnServerLoad forward.
	 *
	 * @param pEdictList		Edicts list.
	 * @param edictCount		Number of edicts in the list.
	 * @param clientMax			Maximum number of clients allowed in the server.
	 */
	void OnCoreMapStart(edict_t* pEdictList, int edictCount, int clientMax) final;

	/**
	 * @brief Called on level shutdown
	 *
	 */
	void OnCoreMapEnd() final;

	bool RegisterConCommandBase(ConCommandBase* pVar) final;

	// IClientListener callbacks
public:
	/**
	 * @brief Called when a client requests connection.
	 *
	 * @param client		Index of the client.
	 * @param error			Error buffer for a disconnect reason.
	 * @param maxlength		Maximum length of error buffer.
	 * @return				True to allow client, false to reject.
	 */
	bool InterceptClientConnect(int client, char* error, size_t maxlength) final
	{
		return true;
	}

	/**
	 * @brief Called when a client has connected.
	 *
	 * @param client		Index of the client.
	 */
	void OnClientConnected(int client) final
	{
	}

	/**
	 * @brief Called when a client is put in server.
	 *
	 * @param client		Index of the client.
	 */
	void OnClientPutInServer(int client) final;

	/**
	 * @brief Called when a client is disconnecting (not fully disconnected yet).
	 *
	 * @param client		Index of the client.
	 */
	void OnClientDisconnecting(int client) final;

	/**
	 * @brief Called when a client has fully disconnected.
	 *
	 * @param client		Index of the client.
	 */
	void OnClientDisconnected(int client) final
	{
	}

	/**
	 * @brief Called when a client has received authorization.
	 *
	 * @param client		Index of the client.
	 * @param authstring	Client Steam2 id, if available, else engine auth id.
	 */
	void OnClientAuthorized(int client, const char* authstring) final
	{
	}

	/**
	 * @brief Called when the server is activated.
	 */
	void OnServerActivated(int max_clients) final
	{
	}

	/**
	 * @brief Called once a client is authorized and fully in-game, but
	 * before admin checks are done.  This can be used to override the
	 * default admin checks for a client.
	 *
	 * By default, this function allows the authentication process to
	 * continue as normal.  If you need to delay the cache searching
	 * process in order to get asynchronous data, then return false here.
	 *
	 * If you return false, you must call IPlayerManager::NotifyPostAdminCheck
	 * for the same client, or else the OnClientPostAdminCheck callback will
	 * never be called.
	 *
	 * @param client		Client index.
	 * @return				True to continue normally, false to override
	 *						the authentication process.
	 */
	bool OnClientPreAdminCheck(int client) final
	{
		return true;
	}

	/**
	 * @brief Called once a client is authorized and fully in-game, and
	 * after all post-connection authorizations have been passed.  If the
	 * client does not have an AdminId by this stage, it means that no
	 * admin entry was in the cache that matched, and the user could not
	 * be authenticated as an admin.
	 *
	 * @param client		Client index.
	 */
	void OnClientPostAdminCheck(int client) final
	{
	}

	/**
	* @brief Notifies the extension that the maxplayers value has changed
	*
	* @param newvalue			New maxplayers value.
	*/
	void OnMaxPlayersChanged(int newvalue) final
	{
	}

	/**
	* @brief Notifies the extension that a clients settings changed
	*
	* @param client			Client index.
	*/
	void OnClientSettingsChanged(int client) final
	{
	}

	// API v18: SourceHook replaced with KHook
#if METAMOD_PLAPI_VERSION >= 18
	KHook::Return<void> Hook_GameFrame(IServerGameDLL* pThis, bool simulating);

#if SOURCE_ENGINE <= SE_DARKMESSIAH
	// Source 2006
	KHook::Return<void> Hook_ClientCommand_OldEngine(IServerGameClients* pThis, edict_t* pEntity);
#else
	// Source 2007 and newer
	KHook::Return<void> Hook_ClientCommand(IServerGameClients* pThis, edict_t* pEntity, const CCommand& args);
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH

	KHook::Return<void> Hook_IServerGameClients_SetCommandClient(IServerGameClients* pThis, int index);
#else
	// SourceHook (Legacy)

	void Hook_GameFrame(bool simulating); // Post hook

#if SOURCE_ENGINE <= SE_DARKMESSIAH
	// Source 2006
	void Hook_ClientCommand_OldEngine(edict_t* pEntity);
#else
	// Source 2007 and newer
	void Hook_ClientCommand(edict_t* pEntity, const CCommand& args);
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH

	void Hook_IServerGameClients_SetCommandClient(int index);

#endif // METAMOD_PLAPI_VERSION >= 18

	bool ShouldCallRunPlayerCommand() const { return !m_hookruncmd; }
	// True if we should SourceHook CBasePlayer::PlayerRunCommand
	bool ShouldHookRunPlayerCommand() const { return m_hookruncmd; }
	SourceMod::IGameConfig* GetExtensionGameData() { return m_cfg_navbot; }
	SourceMod::IGameConfig* GetSDKHooksGameData() { return m_cfg_sdkhooks; }
	SourceMod::IGameConfig* GetSDKToolsGameData() { return m_cfg_sdktools; }

	std::vector<sp_nativeinfo_t>& GetNativesVector() { return m_natives; }
	
	/**
	 * @brief Gets the entity index of the client who sent the last console command.
	 * @return Client entity index. Returns 0 for console/RCON.
	 */
	int GetCommandClientIndex() const { return m_commandClientIndex + 1; /* Convert from engine client index to client entity index. */ }
	/**
	 * @brief Gets the entity of the player who sent the last console command.
	 * @return Player entity. Returns NULL if the command was issued by the console/RCON.
	 */
	CBaseEntity* GetCommandPlayer() const;
	// Returns true if the last console command was issued by the server admin.
	bool IsCommandIssuedByServerAdmin() const;

private:
	bool m_hookruncmd;
	bool m_botsAreSupported; // true if it's possible to add bots
	int m_commandClientIndex;
	SourceMod::IGameConfig* m_cfg_navbot;
	SourceMod::IGameConfig* m_cfg_sdktools;
	SourceMod::IGameConfig* m_cfg_sdkhooks;
	std::vector<sp_nativeinfo_t> m_natives;

#if METAMOD_PLAPI_VERSION >= 18
	KHook::Virtual<IServerGameDLL, void, bool> m_hookGameFrame;
#if SOURCE_ENGINE <= SE_DARKMESSIAH
	KHook::Virtual<IServerGameClients, void, edict_t*> m_hookClientCommand;
#else
	KHook::Virtual<IServerGameClients, void, edict_t*, const CCommand&> m_hookClientCommand;
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH
	KHook::Virtual<IServerGameClients, void, int> m_hookSetCommandClient;

	void SetupHooks();
#endif // METAMOD_PLAPI_VERSION >= 18
};

extern NavBotExt* extension;
extern CGlobalVars* gpGlobals;
extern IVDebugOverlay* debugoverlay;
extern IServerGameDLL* servergamedll;
extern IServerGameEnts* servergameents;
extern IEngineTrace* enginetrace;
extern IEngineSound* enginesound;
extern IPlayerInfoManager* playerinfomanager;
extern IServerGameClients* gameclients;
extern IGameEventManager2* gameeventmanager;
extern IPhysicsSurfaceProps* physprops;
extern IVModelInfo* modelinfo;
extern IMDLCache* imdlcache;
extern IFileSystem* filesystem;
extern ICvar* icvar;
#if SOURCE_ENGINE <= SE_DARKMESSIAH
extern ICvar* g_pCVar;
#endif // SOURCE_ENGINE <= SE_DARKMESSIAH
extern IServerTools* servertools;
extern IServerPluginHelpers* serverpluginhelpers;
extern IStaticPropMgrServer* staticpropmgr;
extern ISpatialPartition* partition;
extern IPhysicsCollision* physicscollision;
extern CBaseEntityList* g_EntList;

extern IBinTools* g_pBinTools;
extern ISDKTools* g_pSDKTools;
extern ISDKHooks* g_pSDKHooks;

extern IBotManager* botmanager;

#endif // _INCLUDE_SOURCEMOD_EXTENSION_PROPER_H_
