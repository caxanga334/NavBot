#include NAVBOT_PCH_FILE
#include <DetourCommon.h>
#include <DetourNavMeshBuilder.h>
#include <worldsize.h>
#include "rc_nav_draw.h"
#include "rc_utils.h"
#include "rc_nav_manager.h"
#include "rc_nav_map_mesh.h"
#include "rc_nav.h"

static ConVar sm_recast_draw_tile_colors("sm_recast_draw_tile_colors", "0", FCVAR_GAMEDLL, "If enabled, draw each tile with a different color.");
static ConVar sm_recast_max_draw_range("sm_recast_max_draw_range", "512.0", FCVAR_GAMEDLL, "Maximum range to draw recast nav mesh.");

CRCNavMesh::CRCNavMesh(std::string_view name) :
	CRCNavMesh()
{
	m_name.assign(name);
}

CRCNavMesh::CRCNavMesh()
{
	std::fill(m_bmins.begin(), m_bmins.end(), std::numeric_limits<float>::max());
	std::fill(m_bmaxs.begin(), m_bmaxs.end(), std::numeric_limits<float>::lowest());
	std::memset(&m_agentinfo, 0, sizeof(m_agentinfo));
	std::memset(&m_navgenparams, 0, sizeof(m_navgenparams));
	m_navmesh = nullptr;
	m_navquery = nullptr;
}

CRCNavMesh::~CRCNavMesh()
{
	if (m_navmesh)
	{
		dtFreeNavMesh(m_navmesh);
		m_navmesh = nullptr;
	}

	if (m_navquery)
	{
		dtFreeNavMeshQuery(m_navquery);
		m_navquery = nullptr;
	}
}

void CRCNavMesh::SetAgentInfo(rcnav::rcSEAgent& other)
{
	static_assert(std::is_trivially_copyable_v<rcnav::rcSEAgent> == true);
	std::memcpy(&m_agentinfo, &other, sizeof(rcnav::rcSEAgent));
}

void CRCNavMesh::SetNavGenParams(rcnav::rcSEGenerationParameters& other)
{
	static_assert(std::is_trivially_copyable_v<rcnav::rcSEGenerationParameters> == true);
	std::memcpy(&m_navgenparams, &other, sizeof(rcnav::rcSEGenerationParameters));
}

void CRCNavMesh::SetName(std::string_view name)
{
	m_name.assign(name);
}

void CRCNavMesh::BuildTriangles()
{
	m_rcverts.clear();
	m_rctris.clear();
	m_rcareas.clear();

	auto& mapmesh = CRCNavmeshManager::Get()->GetMapMesh();

	const std::vector<float>& verts = mapmesh.GetVerts();
	const std::vector<int>& tris = mapmesh.GetTris();
	const std::vector<unsigned char>& areas = mapmesh.GetAreas();

	// Grab the static triangles from the BSP
	m_rcverts.insert(m_rcverts.end(), verts.begin(), verts.end());
	m_rctris.insert(m_rctris.end(), tris.begin(), tris.end());
	m_rcareas.insert(m_rcareas.end(), areas.begin(), areas.end());

	// TO-DO: Dynamic triangles (entities, etc...)
}

void CRCNavMesh::FullBuild()
{
	BuildTriangles();

	rcContext* ctx = CRCNavmeshManager::Get()->GetLoggerContext();
	const std::vector<float>& verts = GetVerts();
	const int numverts = GetNumVerts();
	const std::vector<int>& tris = GetTris();
	// const int numtris = GetNumTris();
	// const std::vector<unsigned char>& areas = GetAreas();

	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "Nav mesh build started! <%s>", GetName().c_str());
	// Compute the map AABB (Recast coordinates, Y-up)
	std::fill(m_bmins.begin(), m_bmins.end(), std::numeric_limits<float>::max());
	std::fill(m_bmaxs.begin(), m_bmaxs.end(), std::numeric_limits<float>::lowest());
	rcCalcBounds(verts.data(), numverts, m_bmins.data(), m_bmaxs.data());
	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "Computed nav mesh bounds: mins %g %g %g maxs %g %g %g", m_bmins[0], m_bmins[1], m_bmins[2], m_bmaxs[0], m_bmaxs[1], m_bmaxs[2]);

	// cs 8 uses fewer tiles (so the nav mesh doesn't blow up on larger maps) and generates faster
	// but tiny hallways, near the player width is missed by the generation
	// 4 works well for these thin hallways but uses more tiles and generation is slower
	// may also blow up on larger maps.
	const float cs = m_navgenparams.cell_size;
	const int walkableRadius = static_cast<int>(std::ceil(m_agentinfo.radius / cs));
	const float tz = m_navgenparams.tile_size;
	m_navgenparams.border_size = walkableRadius + 3;

	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "cellSize %g cellHeight %g tileSize %i walkableRadius %i borderSize %i", 
		cs, m_navgenparams.cell_height, m_navgenparams.tile_size, walkableRadius, m_navgenparams.border_size);

	
	int gw = 0, gh = 0;
	rcCalcGridSize(m_bmins.data(), m_bmaxs.data(), cs, &gw, &gh);
	const int ntw = (gw + tz - 1) / tz;
	const int nth = (gh + tz - 1) / tz;

	if (ntw < 0 || nth < 0)
	{
		ctx->log(rcLogCategory::RC_LOG_ERROR, "Fatal nav mesh error: invalid number of tiles!");
		return;
	}

	// Navmesh-wide parameters
	dtNavMeshParams params;
	memset(&params, 0, sizeof(params));
	rcVcopy(params.orig, m_bmins.data());
	params.tileWidth = tz * cs;
	params.tileHeight = tz * cs;
	params.maxTiles = ntw * nth * 4; // room for a few layers per tile
	params.maxPolys = m_navgenparams.max_polys;
	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "tileWidth: %g tileHeight: %g", params.tileWidth, params.tileHeight);
	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "ntw: %i nth: %i maxTiles: %i maxPolys: %i", ntw, nth, params.maxTiles, params.maxPolys);

#ifndef DT_POLYREF64
	unsigned int tileBits = dtIlog2(dtNextPow2((unsigned int)params.maxTiles));
	unsigned int polyBits = dtIlog2(dtNextPow2((unsigned int)params.maxPolys));

	// Only allow 31 salt bits, since the salt mask is calculated using 32bit uint and it will overflow.
	unsigned int saltBits = dtMin((unsigned int)31, 32 - tileBits - polyBits);

	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "Tile Bits: %u Poly Bits: %u Salt Bits: %u", tileBits, polyBits, saltBits);

	if (saltBits < 10)
	{
		ctx->log(rcLogCategory::RC_LOG_ERROR, "Nav mesh ran out of bits to generate poly refs IDs!");
	}

#endif // !DT_POLYREF64

	m_navmesh = dtAllocNavMesh();
	if (dtStatusFailed(m_navmesh->init(&params)))
	{
		ctx->log(rcLogCategory::RC_LOG_ERROR, "Nav mesh \"%s\" initialization failed!", GetName().c_str());
		return;
	}

	m_navquery = dtAllocNavMeshQuery();

	if (dtStatusFailed(m_navquery->init(m_navmesh, 2048)))
	{
		ctx->log(rcLogCategory::RC_LOG_ERROR, "Nav mesh \"%s\" query initialization failed!", GetName().c_str());
		return;
	}

	auto tstart = std::chrono::high_resolution_clock::now();

	for (int y = 0; y < nth; ++y)
	{
		for (int x = 0; x < ntw; ++x)
		{
			BuildSingleTile(x, y);
		}
	}

	auto tend = std::chrono::high_resolution_clock::now();
	const std::chrono::duration<double, std::milli> millis = (tend - tstart);

	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "Nav mesh built! Time elapsed: %g ms", millis.count());
#ifdef EXT_DEBUG
	META_CONPRINT("Done building nav mesh! \n");
#endif // EXT_DEBUG
}

class dtFilterDebugDraw final : public dtQueryFilter
{
public:
	bool passFilter(const dtPolyRef ref, const dtMeshTile* tile, const dtPoly* poly) const final
	{
		return true;
	}
};

void CRCNavMesh::PostProcess()
{
}

void CRCNavMesh::DebugDraw() const
{
	CBaseExtPlayer* host = extmanager->GetListenServerHost();

	if (host != nullptr && m_navmesh != nullptr && m_navquery != nullptr)
	{
		CRCDebugOverlayDebugDraw draw(NDEBUG_PERSIST_FOR_ONE_TICK);
		unsigned char flags = DU_DRAWNAVMESH_OFFMESHCONS;

		if (sm_recast_draw_tile_colors.GetBool())
		{
			flags += DU_DRAWNAVMESH_COLOR_TILES;
		}

		draw.SetMaxDrawRange(sm_recast_max_draw_range.GetFloat());
		duDebugDrawNavMesh(&draw, *m_navmesh, flags);
	}
}

void CRCNavMesh::DrawOnce(const float duration) const
{
	CBaseExtPlayer* host = extmanager->GetListenServerHost();

	if (host != nullptr && m_navmesh != nullptr && m_navquery != nullptr)
	{
		CRCDebugOverlayDebugDraw draw(duration);
		unsigned char flags = DU_DRAWNAVMESH_OFFMESHCONS;

		if (sm_recast_draw_tile_colors.GetBool())
		{
			flags += DU_DRAWNAVMESH_COLOR_TILES;
		}

		draw.SetMaxDrawRange(sm_recast_max_draw_range.GetFloat());
		duDebugDrawNavMesh(&draw, *m_navmesh, flags);
	}
}

void CRCNavMesh::OnMapEnd()
{
	if (m_navmesh)
	{
		dtFreeNavMesh(m_navmesh);
		m_navmesh = nullptr;
	}

	if (m_navquery)
	{
		dtFreeNavMeshQuery(m_navquery);
		m_navquery = nullptr;
	}

	m_rcverts.clear();
	m_rctris.clear();
	m_rcareas.clear();
}

dtPolyRef CRCNavMesh::GetNearestPoly(const Vector& vPoint, float fBeneathLimit, float fRadius) const
{
	float pos[3];
	float center[3];
	rcnav::utils::SourceVecToRecastVec(vPoint, pos);

	center[0] = pos[0];
	center[1] = pos[1] - (fBeneathLimit / 2.0f) + 32.0f;
	center[2] = pos[2];

	// The search distance along each axis. [(x, y, z)]
	float polyPickExt[3];
	polyPickExt[0] = fRadius;
	polyPickExt[1] = (fBeneathLimit + 32.0f) / 2.0f;
	polyPickExt[2] = fRadius;

	dtFilterDebugDraw filter;
	dtPolyRef closestRef;
	dtStatus status = m_navquery->findNearestPoly(center, polyPickExt, &filter, &closestRef, nullptr);
	if (!dtStatusSucceed(status))
	{
		return 0;
	}

	return closestRef;
}


void CRCNavMesh::BuildSingleTile(int tx, int ty)
{
	rcContext* ctx = CRCNavmeshManager::Get()->GetLoggerContext();

	const float cs = m_navgenparams.cell_size;
	const float ch = m_navgenparams.cell_height;
	const int tileSize = m_navgenparams.tile_size;
	const int borderSize = m_navgenparams.border_size;
	const std::vector<float>& verts = GetVerts();
	const int numverts = GetNumVerts();
	const std::vector<int>& tris = GetTris();
	const int numtris = GetNumTris();

	// Tile bounds, expanded by the border
	const float tileMinX = m_bmins[0] + tx * tileSize * cs;
	const float tileMinZ = m_bmins[2] + ty * tileSize * cs;

	rcConfig cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.cs = cs;
	cfg.ch = ch;
	cfg.walkableSlopeAngle = 50.0f;
	cfg.walkableHeight = static_cast<int>(std::ceil(m_agentinfo.walkable_height / ch));
	cfg.walkableClimb = static_cast<int>(std::floor(m_agentinfo.step_size / ch));
	cfg.walkableRadius = static_cast<int>(std::ceil(m_agentinfo.radius / cs));
	cfg.maxEdgeLen = 12 * 8;                              // in voxels
	cfg.maxSimplificationError = 1.3f;
	cfg.minRegionArea = 4 * 4; // 8 * 8;
	cfg.mergeRegionArea = 20 * 20;
	cfg.maxVertsPerPoly = 6;
	cfg.detailSampleDist = cs * 6.0f;
	cfg.detailSampleMaxError = ch * 1.0f;
	cfg.tileSize = tileSize;
	cfg.borderSize = borderSize;

	cfg.bmin[0] = tileMinX - borderSize * cs;
	cfg.bmin[1] = m_bmins[1];
	cfg.bmin[2] = tileMinZ - borderSize * cs;
	cfg.bmax[0] = tileMinX + (tileSize + borderSize) * cs;
	cfg.bmax[1] = m_bmaxs[1];
	cfg.bmax[2] = tileMinZ + (tileSize + borderSize) * cs;

	cfg.width = tileSize + borderSize * 2;
	cfg.height = tileSize + borderSize * 2;

	// 1. Mark walkable triangles and rasterise them into a heightfield
	rcHeightfield* hf = rcAllocHeightfield();
	rcCreateHeightfield(ctx, *hf, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch);

	std::vector<unsigned char> triAreas(numtris, 0);
	rcMarkWalkableTriangles(ctx, cfg.walkableSlopeAngle, verts.data(), numverts, tris.data(), numtris, triAreas.data());
	rcRasterizeTriangles(ctx, verts.data(), numverts, tris.data(), triAreas.data(), numtris, *hf, cfg.walkableClimb);

	rcFilterLowHangingWalkableObstacles(ctx, cfg.walkableClimb, *hf);
	rcFilterLedgeSpans(ctx, cfg.walkableHeight, cfg.walkableClimb, *hf);
	rcFilterWalkableLowHeightSpans(ctx, cfg.walkableHeight, *hf);

	// 2. Compact, erode by agent radius, and partition into regions
	rcCompactHeightfield* chf = rcAllocCompactHeightfield();
	rcBuildCompactHeightfield(ctx, cfg.walkableHeight, cfg.walkableClimb, *hf, *chf);
	rcErodeWalkableArea(ctx, cfg.walkableRadius, *chf);
	rcBuildDistanceField(ctx, *chf);
	rcBuildRegions(ctx, *chf, cfg.borderSize, cfg.minRegionArea, cfg.mergeRegionArea);

	// 3. Contours and polygon mesh
	rcContourSet* cset = rcAllocContourSet();
	rcBuildContours(ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset);

	rcPolyMesh* pmesh = rcAllocPolyMesh();
	rcBuildPolyMesh(ctx, *cset, cfg.maxVertsPerPoly, *pmesh);

	rcPolyMeshDetail* dmesh = rcAllocPolyMeshDetail();
	rcBuildPolyMeshDetail(ctx, *pmesh, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dmesh);

	// Skip empty tiles (e.g. all void or outside the map)
	if (pmesh->npolys > 0)
	{
		// Set flags and areas for each polygon
		/*
		for (int i = 0; i < pmesh->npolys; ++i)
		{
			if (pmesh->areas[i] == RC_WALKABLE_AREA)
			{
				// pmesh->areas[i] = 0;                      // your walkable area id
				// pmesh->flags[i] = 1;                      // your walk flag
			}
		}
		*/

		// 4. Create Detour tile data
		dtNavMeshCreateParams dtParams;
		memset(&dtParams, 0, sizeof(dtParams));
		dtParams.verts = pmesh->verts;
		dtParams.vertCount = pmesh->nverts;
		dtParams.polys = pmesh->polys;
		dtParams.polyAreas = pmesh->areas;
		dtParams.polyFlags = pmesh->flags;
		dtParams.polyCount = pmesh->npolys;
		dtParams.nvp = pmesh->nvp;
		dtParams.detailMeshes = dmesh->meshes;
		dtParams.detailVerts = dmesh->verts;
		dtParams.detailVertsCount = dmesh->nverts;
		dtParams.detailTris = dmesh->tris;
		dtParams.detailTriCount = dmesh->ntris;
		dtParams.walkableHeight = m_agentinfo.walkable_height; // cfg.walkableHeight * ch;  // Detour uses world units
		dtParams.walkableRadius = m_agentinfo.radius; // cfg.walkableRadius * cs;
		dtParams.walkableClimb = m_agentinfo.step_size; // cfg.walkableClimb * ch;
		dtParams.tileX = tx;
		dtParams.tileY = ty;
		dtParams.tileLayer = 0;
		rcVcopy(dtParams.bmin, pmesh->bmin);
		rcVcopy(dtParams.bmax, pmesh->bmax);
		dtParams.cs = cs;
		dtParams.ch = ch;
		dtParams.buildBvTree = true;

		// Remove any previous data (navmesh owns and deletes the data).
		dtTileRef oldRef = m_navmesh->getTileRefAt(tx, ty, 0);
		m_navmesh->removeTile(oldRef, nullptr, nullptr);

		unsigned char* navData = nullptr;
		int navDataSize = 0;
		if (dtCreateNavMeshData(&dtParams, &navData, &navDataSize))
		{
			dtTileRef ref = 0;
			dtStatus status = m_navmesh->addTile(navData, navDataSize, DT_TILE_FREE_DATA, 0, &ref);

			if (dtStatusFailed(status))
			{
				dtFree(navData); // addTile did not take ownership
				ctx->log(rcLogCategory::RC_LOG_ERROR, "addTile failed! tx %i ty %i", tx, ty);
			}
		}
	}

	// Cleanup
	rcFreeHeightField(hf);
	rcFreeCompactHeightfield(chf);
	rcFreeContourSet(cset);
	rcFreePolyMesh(pmesh);
	rcFreePolyMeshDetail(dmesh);
}
