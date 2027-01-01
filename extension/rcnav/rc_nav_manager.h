#ifndef __NAVBOT_RCNAV_MANAGER_H_
#define __NAVBOT_RCNAV_MANAGER_H_

#include "rc_nav.h"
#include "rc_nav_bsp_loader.h"
#include "rc_nav_map_mesh.h"
#include "rc_nav_types.h"

class NavBotExt;

class CRCNavmeshManager
{
public:
	CRCNavmeshManager();
	~CRCNavmeshManager();

	// Singleton to access the nav mesh manager
	static CRCNavmeshManager* Get() { return s_instance.get(); }

	static bool InitGamedata(SourceMod::IGameConfig* cfg);
	static inline rcnav::rcSEGenerationParameters s_defaultgenparams{};

	static int ConCommandAutoComplete_NavMeshNames(const char* partial, char commands[COMMAND_COMPLETION_MAXITEMS][COMMAND_COMPLETION_ITEM_LENGTH]);

	enum GenerationState
	{
		GENSTATE_NONE = 0, // not generating a nav mesh
		GENSTATE_INIT, // mesh generation requested, initialize
		GENSTATE_LOAD_BSP, // parse BSP file
		GENSTATE_WAIT_FOR_BSP, // wait for BSP file to be parsed (for engines with asyn file load)
		GENSTATE_BUILD_TRIMESH, // build the 'triangle mesh' that recast needs. done on the main thread for safe access to entity and collision data
		GENSTATE_BUILD_NAVMESH, // build navmeshes, done on a secondary thread
		GENSTATE_WAIT_FOR_NAVMESH, // wait for the nav mesh generation to end.
		GENSTATE_POST_PROCESS, // run post process on the nav meshes
	};

	void Frame(); // invoked on gameframe
	void OnMapStart();
	void OnMapEnd();
	void OnRoundReset();
	void OnMapParsed(); // invoked when the BSP file is parsed. No trimesh was generated for recast yet
	void OnMapMeshLoaded();
	void BeginGeneration();

	// Returns the map mesh
	const CRCMapMesh& GetMapMesh() const { return m_mapmesh; }
	const CRCBSPLoader& GetBSPLoader() const { return m_bsploader; }

	void DrawTriMesh(const float duration = 1.0f) const;
	void DrawNavMeshOnce(const float duration = 1.0f) const;
	void Reset();
	// Returns true if the manager is generating nav meshes
	const bool IsGenerating() const { return m_generationstate.load() != GenerationState::GENSTATE_NONE; }
	// Returns true if the nav mesh build thread is running.
	const bool IsBuildingNavMeshes() const { return m_generationrunning.load(); }

	rcContext* GetLoggerContext() const { return m_logger.get(); }

	/**
	 * @brief Register a nav mesh.
	 * @param navmesh Nav mesh to register.
	 * @return True if the nav mesh is registered. False if the nav mesh was not registered.
	 */
	bool RegisterNavMesh(std::unique_ptr<CRCNavMesh> navmesh);

	/**
	 * @brief Finds a nav mesh with the given name.
	 * @param name Name of the nav mesh to search.
	 * @return Nav mesh pointer or NULL if none exist.
	 */
	CRCNavMesh* FindNavMesh(const std::string& name) const
	{
		auto it = m_navmeshes.find(name);

		if (it != m_navmeshes.end())
		{
			return it->second.get();
		}

		return nullptr;
	}

	void EditSelectNavMesh(const std::string& name);

	// Returns the nav mesh currently selected for editing.
	CRCNavMesh* GetSelectedNavMesh() const { return m_selectednavmesh; }

private:
	std::unordered_map<std::string, std::unique_ptr<CRCNavMesh>> m_navmeshes;
	CRCBSPLoader m_bsploader;
	CRCMapMesh m_mapmesh;
	CRCNavMesh* m_selectednavmesh;
	std::atomic_bool m_generationrunning; // true if the generation thread is running
	std::atomic<GenerationState> m_generationstate;
	std::unique_ptr<std::jthread> m_generationthread;
	std::unique_ptr<rcContext> m_logger;

	friend class NavBotExt;
	static inline std::unique_ptr<CRCNavmeshManager> s_instance;

	void DebugDraw() const;
	void LoadMap();
	void OnDoneGeneratingMeshes();
	bool UpdateGeneration();
	void SetGenerationState(GenerationState state) { m_generationstate.store(state); }
	void SetSelectedNavMesh(CRCNavMesh* nm) { m_selectednavmesh = nm; }
};



#endif // !__NAVBOT_RCNAV_MANAGER_H_
