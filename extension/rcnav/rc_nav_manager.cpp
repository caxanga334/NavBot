#include NAVBOT_PCH_FILE
#include "rc_nav_draw.h"
#include "rc_nav_manager.h"
#include "rc_nav_logging.h"
#include <DetourDebugDraw.h>

static ConVar sm_recast_draw("sm_recast_draw", "0", FCVAR_GAMEDLL | FCVAR_CHEAT, "Draws the recast nav mesh.");

CRCNavmeshManager::CRCNavmeshManager()
{
	m_generationrunning.store(false);
	m_generationstate.store(GenerationState::GENSTATE_NONE);
	m_selectednavmesh = nullptr;
}

CRCNavmeshManager::~CRCNavmeshManager()
{
}

bool CRCNavmeshManager::InitGamedata(SourceMod::IGameConfig* cfg)
{
	std::memset(&CRCNavmeshManager::s_defaultgenparams, 0, sizeof(rcnav::rcSEGenerationParameters));

	const char* value = cfg->GetKeyValue("Recast_Cellsize");
	if (value != nullptr) { CRCNavmeshManager::s_defaultgenparams.cell_size = atof(value); }

	value = cfg->GetKeyValue("Recast_Cellheight");
	if (value != nullptr) { CRCNavmeshManager::s_defaultgenparams.cell_height = atof(value); }

	value = cfg->GetKeyValue("Recast_Tilesize");
	if (value != nullptr) { CRCNavmeshManager::s_defaultgenparams.tile_size = atof(value); }

	value = cfg->GetKeyValue("Recast_Maxpolys");
	if (value != nullptr) { CRCNavmeshManager::s_defaultgenparams.max_polys = atoi(value); }

	if (CRCNavmeshManager::s_defaultgenparams.cell_size <= 0 ||
		CRCNavmeshManager::s_defaultgenparams.cell_height <= 0 ||
		CRCNavmeshManager::s_defaultgenparams.tile_size <= 0 ||
		CRCNavmeshManager::s_defaultgenparams.max_polys < 256)
	{
		return false;
	}

	return true;
}

void CRCNavmeshManager::Frame()
{
	if (UpdateGeneration())
	{
		return;
	}

	DebugDraw();
}

void CRCNavmeshManager::OnMapStart()
{
	m_logger = std::make_unique<CRCLogger>("recast");
}

void CRCNavmeshManager::OnMapEnd()
{
	if (m_generationrunning.load())
	{
		smutils->LogMessage(myself, "Warning: Recast nav mesh generation is running. Main thread will be blocked until it's done.");
	}

	if (m_generationthread)
	{
		m_generationthread.reset(nullptr);
	}

	m_bsploader.Reset();
	m_mapmesh.Reset();
	m_logger.reset(nullptr);
	m_selectednavmesh = nullptr;
	SetGenerationState(CRCNavmeshManager::GenerationState::GENSTATE_NONE);

	for (auto& [name, nm] : m_navmeshes)
	{
		nm->OnMapEnd();
	}
}

void CRCNavmeshManager::OnRoundReset()
{
}

void CRCNavmeshManager::OnMapParsed()
{
}

void CRCNavmeshManager::OnMapMeshLoaded()
{
}

void CRCNavmeshManager::BeginGeneration()
{
	if (!IsGenerating())
	{
		SetGenerationState(GenerationState::GENSTATE_INIT);
	}
}

void CRCNavmeshManager::EditSelectNavMesh(const std::string& name)
{
	if (name.empty())
	{
		SetSelectedNavMesh(nullptr);
		return;
	}

	SetSelectedNavMesh(FindNavMesh(name));
}

void CRCNavmeshManager::DebugDraw() const
{
	if (sm_recast_draw.GetBool())
	{
		if (m_selectednavmesh != nullptr)
		{
			m_selectednavmesh->DebugDraw();
		}
	}
}

void CRCNavmeshManager::DrawTriMesh(const float duration) const
{
	CRCDebugOverlayDebugDraw draw(duration);
	draw.depthMask(false);

	duDebugDrawTriMesh(&draw, m_mapmesh.GetVerts().data(), m_mapmesh.GetNumVerts(), m_mapmesh.GetTris().data(), m_mapmesh.GetNormals().data(), m_mapmesh.GetNumTris(),
		nullptr, 1.0f);
}

void CRCNavmeshManager::DrawNavMeshOnce(const float duration) const
{
	if (IsGenerating())
	{
		return;
	}

	if (m_selectednavmesh != nullptr)
	{
		m_selectednavmesh->DrawOnce(duration);
	}
}

void CRCNavmeshManager::Reset()
{
	m_bsploader.Reset();
	m_mapmesh.Reset();

	for (auto& [name, nm] : m_navmeshes)
	{
		// TO-DO: Add a proper reset function
		nm->OnMapEnd();
	}
}

bool CRCNavmeshManager::RegisterNavMesh(std::unique_ptr<CRCNavMesh> navmesh)
{
	if (navmesh->GetName().empty())
	{
		return false;
	}

	if (FindNavMesh(navmesh->GetName()) != nullptr)
	{
		return false;
	}

	auto [element, result] = m_navmeshes.try_emplace(navmesh->GetName(), std::move(navmesh));
	return result;
}

void CRCNavmeshManager::LoadMap()
{
	m_bsploader.LoadBSPFile();
}

void CRCNavmeshManager::OnDoneGeneratingMeshes()
{
	SetGenerationState(GenerationState::GENSTATE_POST_PROCESS);

	if (m_logger)
	{
		m_logger->resetLog();
	}
}

bool CRCNavmeshManager::UpdateGeneration()
{
	GenerationState state = m_generationstate.load();

	switch (state)
	{
	case GenerationState::GENSTATE_NONE:
		return false;
	case GenerationState::GENSTATE_INIT:
	{
		META_CONPRINTF("%g: [Recast]: Nav mesh generation started. \n", gpGlobals->curtime);
		SetGenerationState(GenerationState::GENSTATE_LOAD_BSP);
		break;
	}
	case GenerationState::GENSTATE_LOAD_BSP:
	{
		if (m_bsploader.IsBSPParsed())
		{
			SetGenerationState(GenerationState::GENSTATE_BUILD_TRIMESH);
			break;
		}

		META_CONPRINTF("%g: [Recast]: Loading and parsing BSP file. \n", gpGlobals->curtime);
		LoadMap();
		SetGenerationState(GenerationState::GENSTATE_WAIT_FOR_BSP);
		break;
	}
	case GenerationState::GENSTATE_WAIT_FOR_BSP:
	{
		if (m_bsploader.IsBSPParsed())
		{
			META_CONPRINTF("%g: [Recast]: BSP file loaded. Building triangle mesh. \n", gpGlobals->curtime);
			SetGenerationState(GenerationState::GENSTATE_BUILD_TRIMESH);
			break;
		}

		break;
	}
	case GenerationState::GENSTATE_BUILD_TRIMESH:
	{
		auto tstart = std::chrono::high_resolution_clock::now();
		m_mapmesh.BuildTriangleData(); // this is a one shot op
		auto tend = std::chrono::high_resolution_clock::now();
		const std::chrono::duration<double, std::milli> millis = (tend - tstart);
		META_CONPRINTF("%g: [Recast]: Build triangle mesh took %g ms! \n", gpGlobals->curtime, millis.count());
		SetGenerationState(GenerationState::GENSTATE_BUILD_NAVMESH);
		break;
	}
	case GenerationState::GENSTATE_BUILD_NAVMESH:
	{
		META_CONPRINTF("%g: [Recast]: Building nav meshes. \n", gpGlobals->curtime);
		m_generationrunning.store(true);
		m_generationthread = std::make_unique<std::jthread>([this](std::stop_token stoken) {
			for (auto& [name, nm] : m_navmeshes)
			{
				if (stoken.stop_requested())
				{
					this->m_generationrunning.store(false);
					return;
				}

				// TO-DO: Each nav mesh is independent of each other, consider running one thread per nav mesh
				// Might need a thread pool
				nm->FullBuild();
			}

			this->m_generationrunning.store(false);
		});

		SetGenerationState(GenerationState::GENSTATE_WAIT_FOR_NAVMESH);
		break;
	}
	case GenerationState::GENSTATE_WAIT_FOR_NAVMESH:
	{
		if (!m_generationrunning.load())
		{
			OnDoneGeneratingMeshes();
		}

		break;
	}
	case GenerationState::GENSTATE_POST_PROCESS:
	{
		auto tstart = std::chrono::high_resolution_clock::now();

		for (auto& [name, nm] : m_navmeshes)
		{
			nm->PostProcess();
		}

		auto tend = std::chrono::high_resolution_clock::now();
		const std::chrono::duration<double, std::milli> millis = (tend - tstart);
		META_CONPRINTF("[Recast]: Post process nav meshes took %g ms! \n", millis.count());

		SetGenerationState(GenerationState::GENSTATE_NONE);
		break;
	}
	default:
		break;
	}

	return true;
}
