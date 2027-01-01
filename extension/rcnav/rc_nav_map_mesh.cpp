#include NAVBOT_PCH_FILE
#include "rc_utils.h"
#include "rc_bsp_utils.h"
#include "rc_nav_bsp_loader.h"
#include "rc_nav_map_mesh.h"
#include "rc_nav_manager.h"
#include <util/timers.h>
#if SOURCE_ENGINE > SE_DARKMESSIAH
#include <mathlib/polyhedron.h>
#else
#include <polyhedron.h>
#endif // #SOURCE_ENGINE > SE_DARKMESSIAH
#include <vphysics/virtualmesh.h>
#include <worldsize.h>
#include <builddisp.h>
#include <memdbgoff.h>

static ConVar sm_recast_mapmesh_static_props("sm_recast_mapmesh_static_props", "1", FCVAR_GAMEDLL, "Include static prop into the map mesh.");
static ConVar sm_recast_mapmesh_displacements("sm_recast_mapmesh_displacements", "1", FCVAR_GAMEDLL, "Include displacements collision into the map mesh.");
static ConVar sm_recast_mapmesh_world("sm_recast_mapmesh_world", "1", FCVAR_GAMEDLL, "Include main world collision into the map mesh.");
static ConVar sm_recast_mapmesh_brushes("sm_recast_mapmesh_brushes", "1", FCVAR_GAMEDLL, "Include brushes info the map mesh.");

CRCMapMesh::CRCMapMesh()
{
}

CRCMapMesh::~CRCMapMesh()
{
}

void CRCMapMesh::Reset()
{
	m_rctris.clear();
	m_rcverts.clear();
	m_rcareas.clear();
	m_rcnormals.clear();
}

void CRCMapMesh::Init()
{
}

void CRCMapMesh::BuildTriangleData()
{
	BuildTriVertsFromWorld();
	BuildTriVertsFromStaticProps();
	BuildTriVertsFromBrushes(CONTENTS_PLAYERCLIP);
	BuildTriVertsFromDisplacements();
	BuildTriVertsFromAlwaysSolidEntities();

	ComputeNormals();
	CRCNavmeshManager::Get()->OnMapMeshLoaded();
}

bool CRCMapMesh::IsTriangleInValidArea(const std::array<Vector, 3>& triangle) const
{
	// TO-DO: Remove this function
#if 0
	Vector center = (triangle[0] + triangle[1] + triangle[2]) / 3.0f;
	Vector normal = CrossProduct(triangle[2] - triangle[0], triangle[1] - triangle[0]);
	VectorNormalize(normal);

	// Perform trace to get the surface property
	trace_t tr;
	trace::line(center + (normal * 2.0f), center + (-normal * 2.0f), MASK_SOLID, nullptr, COLLISION_GROUP_NONE, tr);

	if (tr.DidHit())
	{
		/*
		if ((tr.surface.flags & (SURF_SKY | SURF_SKY2D)) != 0)
		{
			return false;
		}
		*/

		// skip NPC clips
		if ((tr.contents & CONTENTS_MONSTERCLIP) != 0)
		{
			return false;
		}
	}
#endif // 0
	return true;
}

void CRCMapMesh::BuildTriVertsFromWorld()
{
	if (!sm_recast_mapmesh_world.GetBool())
	{
		return;
	}

	if (__BuildWorldBrushFromCollisionModel())
	{
		return;
	}

	__BuildWorldBrushLW();
}

void CRCMapMesh::BuildTriVertsFromDisplacements()
{
	if (!sm_recast_mapmesh_displacements.GetBool())
	{
		return;
	}

	auto ctx = CRCNavmeshManager::Get()->GetLoggerContext();
	Vector mins(MIN_COORD_FLOAT, MIN_COORD_FLOAT, MIN_COORD_FLOAT);
	Vector maxs(MAX_COORD_FLOAT, MAX_COORD_FLOAT, MAX_COORD_FLOAT);

	// try to grab everything in a single collide.
	// this will very likely fail on big maps.
	CPhysCollide* solid = enginetrace->GetCollidableFromDisplacementsInAABB(mins, maxs);

	if (solid != nullptr)
	{
		ICollisionQuery* query = physicscollision->CreateQueryModel(solid);

		if (query != nullptr)
		{
			matrix3x4_t transform;
			AngleMatrix(vec3_angle, vec3_origin, transform);
			AddPhysicsCollisionToMesh(query, transform);
			physicscollision->DestroyQueryModel(query);
		}

		physicscollision->DestroyCollide(solid);
		return;
	}
	
	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "NULL CPhysCollide from GetCollidableFromDisplacementsInAABB.");

	// query displacement in chunks so we don't get NULL results because of the triangle count.

#if 0 // not reliable, still misses a lot of displacements (insmod, ins_buhriz)
	constexpr float chunksize = 1024.0f;
	const float start = MIN_COORD_FLOAT;
	const std::size_t loopmax = (MAX_COORD_FLOAT / chunksize);
	bool gotsolid = false;

	for (std::size_t y = 0; y < loopmax; y++)
	{
		for (std::size_t x = 0; x < loopmax; x++)
		{
			for (std::size_t z = 0; z < loopmax; z++)
			{
				mins.Init(start + (chunksize * x), start + (chunksize * y), start + (chunksize * z));
				maxs.Init(start + (chunksize * (x + 1)), start + (chunksize * (y + 1)), start + (chunksize * (z + 1)));

				solid = enginetrace->GetCollidableFromDisplacementsInAABB(mins, maxs);

				if (solid != nullptr)
				{
					ICollisionQuery* query = physicscollision->CreateQueryModel(solid);

					if (query != nullptr)
					{
						ctx->log(rcLogCategory::RC_LOG_PROGRESS, "Got CPhysCollide from GetCollidableFromDisplacementsInAABB! Mins <%g %g %g> Maxs <%g %g %g>",
							mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z);
						gotsolid = true;
						matrix3x4_t transform;
						AngleMatrix(vec3_angle, vec3_origin, transform);
						AddPhysicsCollisionToMesh(query, transform);
						physicscollision->DestroyQueryModel(query);
					}

					physicscollision->DestroyCollide(solid);
					solid = nullptr;
				}
			}
		}
	}

	if (!gotsolid)
	{
		ctx->log(rcLogCategory::RC_LOG_WARNING, "Failed to build tri mesh for displacements! Ignore if the map doesn't have any.");
	}
#endif // 0

	// CPhysCollide was nullptr

#if 0 // disabled: generates garbage trimesh in dm_bounce. Lambda War's method works very well there.
#if SOURCE_ENGINE == SE_BMS
	constexpr int maxmeshes = 0x8000;
	auto meshes = std::make_unique<virtualmeshlist_t[]>(maxmeshes);
	const int nummeshes = enginetrace->GetMeshesFromDisplacementsInAABB(mins, maxs, meshes.get(), maxmeshes);

	if (nummeshes <= 0)
	{
		META_CONPRINTF("0 meshes from displacements! Map doesn't have displacements? \n");
		return;
	}

	BuildCollisionMeshFromVirtualMesh(meshes.get(), static_cast<std::size_t>(nummeshes));

#endif // SOURCE_ENGINE == SE_BMS
#endif // 0

	ctx->log(rcLogCategory::RC_LOG_PROGRESS, "Building displacements using the method from Lambda Wars.");
	BuildTriVertsFromDisplacementBSPData();
}

bool CRCMapMesh::BuildTriVertsFromDisplacementBSPData()
{
	// Ported from: https://github.com/lambdawars/lambdawars/blob/e9a727012ad86747ca2b72b9603ca6b8fb7fe9ec/src/game/server/recast/recast_mapmesh.cpp#L208

	auto& vertices = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPVertexes();
	auto& edges = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPEdges();
	auto& surfedges = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPSurfaceEdges();
	auto& faces = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPFaces();
	auto& dispinfo = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPDisplacementsInfo();
	auto& dispverts = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPDisplacementsVerts();
	auto& disptris = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPDisplacementsTris();

	// Build mapping from index to face
	std::vector<unsigned short> dispIndexToFaceIndex(faces.size(), std::numeric_limits<unsigned short>::max());

	for (std::size_t i = 0; i < faces.size(); i++)
	{
		if (faces[i].dispinfo == -1 || faces[i].dispinfo >= static_cast<short>(dispinfo.size()))
			continue;

		dispIndexToFaceIndex[faces[i].dispinfo] = static_cast<unsigned short>(i);
	}

	int iCurVert = 0;
	int iCurTri = 0;
	int i;
	for (std::size_t dispInfoIdx = 0; dispInfoIdx < dispinfo.size(); dispInfoIdx++)
	{
		const ddispinfo_t& dispInfo = dispinfo.at(dispInfoIdx);
		int nVerts = NUM_DISP_POWER_VERTS(dispInfo.power);
		int nTris = NUM_DISP_POWER_TRIS(dispInfo.power);

		// Find the face of this dispinfo
		unsigned short nFaceIndex = dispIndexToFaceIndex[dispInfoIdx];
		if (nFaceIndex == std::numeric_limits<unsigned short>::max())
			continue;

		CCoreDispInfo coreDisp;
		CCoreDispSurface* pDispSurf = coreDisp.GetSurface();
		pDispSurf->SetPointStart(dispInfo.startPosition);
		pDispSurf->SetContents(dispInfo.contents);

		coreDisp.InitDispInfo(dispInfo.power, dispInfo.minTess, dispInfo.smoothingAngle, dispverts.data() + iCurVert, disptris.data() + iCurTri);

		const dface_t* pFaces = &faces[nFaceIndex];
		pDispSurf->SetHandle(nFaceIndex);

		if (pFaces->numedges > 4)
			continue;

		Vector surfPoints[4];
		pDispSurf->SetPointCount(pFaces->numedges);
		int j;
		for (j = 0; j < pFaces->numedges; j++)
		{
			int eIndex = surfedges[pFaces->firstedge + j];
			if (eIndex < 0)
			{
				VectorCopy(vertices[edges[-eIndex].v[1]].point, surfPoints[j]);
			}
			else
			{
				VectorCopy(vertices[edges[eIndex].v[0]].point, surfPoints[j]);
			}
		}

		for (j = 0; j < 4; j++)
		{
			pDispSurf->SetPoint(j, surfPoints[j]);
		}

		pDispSurf->FindSurfPointStartIndex();
		pDispSurf->AdjustSurfPointData();

		if (pDispSurf->GetPointCount() != 4)
			continue;

		// Create the displacement from the set data
		coreDisp.Create();

		iCurVert += nVerts;
		iCurTri += nTris;

		// Create geometry for recast navigation mesh this data
		int iStartingVertIndex = GetNumVerts();

		int numVerts = coreDisp.GetSize();
		CoreDispVert_t* pVert = coreDisp.GetDispVertList();
		for (i = 0; i < numVerts; ++i)
		{
			const Vector& dispVert = pVert[i].m_Vert;
			float rcVec[3];
			rcnav::utils::SourceVecToRecastVec(dispVert, rcVec);
			m_rcverts.push_back(rcVec[0]);
			m_rcverts.push_back(rcVec[1]);
			m_rcverts.push_back(rcVec[2]);
		}

		unsigned short* pIndex = coreDisp.GetRenderIndexList();
		int numIndices = coreDisp.GetRenderIndexCount();

		i = 0;
		while (i + 2 < numIndices)
		{
			// TO-DO: Determine if changing winding order is always needed.
			m_rctris.push_back(iStartingVertIndex + pIndex[i]);
			m_rctris.push_back(iStartingVertIndex + pIndex[i + 2]);
			m_rctris.push_back(iStartingVertIndex + pIndex[i + 1]);
			m_rcareas.push_back(RC_NULL_AREA);

			i += 3;
		}
	}

	return true;
}

void CRCMapMesh::BuildTriVertsFromStaticProps()
{
	if (!sm_recast_mapmesh_static_props.GetBool())
	{
		return;
	}

	CUtlVector<ICollideable*> vec;
	// allocate enough memory to store all static props before passing it to the engine
	// if additional memory gets allocated by the engine, we may crash on the utlvector destructor.
	vec.EnsureCapacity(0x8000); // this should be enough for all engine branches
	staticpropmgr->GetAllStaticProps(&vec);

	FOR_EACH_VEC(vec, it)
	{
		ICollideable* collideable = vec[it];

		// TO-DO: Other solid types
		if (collideable->GetSolid() != SOLID_VPHYSICS)
		{
			continue;
		}

		const model_t* model = collideable->GetCollisionModel();
		const Vector& origin = collideable->GetCollisionOrigin();
		const QAngle& angles = collideable->GetCollisionAngles();

		if (model == nullptr)
		{
			continue;
		}

		vcollide_t* collide = modelinfo->GetVCollide(model);

		if (collide == nullptr || collide->solidCount == 0)
		{
			continue;
		}

		matrix3x4_t transform;
		AngleMatrix(angles, origin, transform);

		for (int i = 0; i < collide->solidCount; i++)
		{
			ICollisionQuery* query = physicscollision->CreateQueryModel(collide->solids[i]);

			if (query == nullptr)
			{
				continue;
			}

			AddPhysicsCollisionToMesh(query, transform, true);
			physicscollision->DestroyQueryModel(query);
		}
	}
}

#if SOURCE_ENGINE == SE_BMS

class CBrushQuery
{
public:
	CBrushQuery(void)
	{
		m_iCount = 0;
		m_pBrushes = NULL;
		m_iMaxBrushSides = 0;
		m_pReleaseFunc = NULL;
		m_pData = NULL;
	}
	~CBrushQuery(void)
	{
		ReleasePrivateData();
	}
	void ReleasePrivateData(void)
	{
		if (m_pReleaseFunc)
		{
			m_pReleaseFunc(this);
		}

		m_iCount = 0;
		m_pBrushes = NULL;
		m_iMaxBrushSides = 0;
		m_pReleaseFunc = NULL;
		m_pData = NULL;
	}

	inline int Count(void) const { return m_iCount; }
	inline uint32* Base(void) { return m_pBrushes; }
	inline uint32 operator[](int iIndex) const { return m_pBrushes[iIndex]; }
	inline uint32 GetBrushNumber(int iIndex) const { return m_pBrushes[iIndex]; }

	//maximum number of sides of any 1 brush in the query results
	inline int MaxBrushSides(void) const { return m_iMaxBrushSides; }

protected:
	int m_iCount;
	uint32* m_pBrushes;
	int m_iMaxBrushSides;
	void (*m_pReleaseFunc)(CBrushQuery*); //release function is almost always in a different dll than calling code
	void* m_pData;
};

#endif // SOURCE_ENGINE == SE_BMS


void CRCMapMesh::BuildTriVertsFromBrushes(int contentsMask)
{
	if (!sm_recast_mapmesh_brushes.GetBool())
	{
		return;
	}

#if SOURCE_ENGINE == SE_BMS
	// BuildBrushesFromBSPData(contentsMask);
	__BuildTriVertsFromBrushes_BMS(contentsMask);
#elif SOURCE_ENGINE == SE_EPISODEONE || SOURCE_ENGINE == SE_DARKMESSIAH
	__BuildTriVertsFromBrushes_EP1(contentsMask);
#else
	__BuildTriVertsFromBrushes(contentsMask);
#endif // SOURCE_ENGINE == SE_BMS

}

void CRCMapMesh::BuildTriVertsFromAlwaysSolidEntities()
{
	auto func = [this](int index, edict_t* edict, CBaseEntity* entity) {
		entities::HFuncBrush brush(entity);
		auto solid = brush.GetSolidity();

		if (solid == entities::HFuncBrush::BrushSolidities_e::BRUSHSOLID_ALWAYS)
		{
			this->AddEntityCollisionMesh(entity);
			return true;
		}

		if (solid == entities::HFuncBrush::BrushSolidities_e::BRUSHSOLID_TOGGLE)
		{
			const char* targetname = entityprops::GetEntityTargetname(entity);

			if (targetname == nullptr || targetname[0] == '\0')
			{
				// if the func_brush doesn't have a name, assume it will always be solid.
				this->AddEntityCollisionMesh(entity);
			}

			return true;
		}

		return true;
	};

	UtilHelpers::ForEachEntityOfClassname("func_brush", func);
}

void CRCMapMesh::AddPhysicsCollisionToMesh(ICollisionQuery* query, const matrix3x4_t& transform, const bool invertWinding)
{
	const int convexCount = query->ConvexCount();
	for (int c = 0; c < convexCount; ++c)
	{
		const int triCount = query->TriangleCount(c);
		for (int t = 0; t < triCount; ++t)
		{
			std::array<Vector, 3> triVerts;
			query->GetTriangleVerts(c, t, triVerts.data());

			if (!IsTriangleInValidArea(triVerts))
			{
				continue;
			}

			const int baseIndex = GetNumVerts();

			for (const Vector& tri : triVerts)
			{
				Vector out;
				VectorTransform(tri, transform, out);
				float rcVec[3];
				rcnav::utils::SourceVecToRecastVec(out, rcVec);
				m_rcverts.push_back(rcVec[0]);
				m_rcverts.push_back(rcVec[1]);
				m_rcverts.push_back(rcVec[2]);
			}

			if (invertWinding)
			{
				m_rctris.push_back(baseIndex);
				m_rctris.push_back(baseIndex + 2);
				m_rctris.push_back(baseIndex + 1);
			}
			else
			{
				m_rctris.push_back(baseIndex);
				m_rctris.push_back(baseIndex + 1);
				m_rctris.push_back(baseIndex + 2);
			}

			m_rcareas.emplace_back(RC_NULL_AREA);
		}
	}
}

void CRCMapMesh::AddPhysicsCollisionToMesh(ICollisionQuery* query, const bool invertWinding)
{
	const int convexCount = query->ConvexCount();
	for (int c = 0; c < convexCount; ++c)
	{
		const int triCount = query->TriangleCount(c);
		for (int t = 0; t < triCount; ++t)
		{
			std::array<Vector, 3> triVerts;
			query->GetTriangleVerts(c, t, triVerts.data());

			if (!IsTriangleInValidArea(triVerts))
			{
				continue;
			}

			const int baseIndex = GetNumVerts();

			for (const Vector& tri : triVerts)
			{
				float rcVec[3];
				rcnav::utils::SourceVecToRecastVec(tri, rcVec);
				m_rcverts.push_back(rcVec[0]);
				m_rcverts.push_back(rcVec[1]);
				m_rcverts.push_back(rcVec[2]);
			}

			if (invertWinding)
			{
				m_rctris.push_back(baseIndex);
				m_rctris.push_back(baseIndex + 2);
				m_rctris.push_back(baseIndex + 1);
			}
			else
			{
				m_rctris.push_back(baseIndex);
				m_rctris.push_back(baseIndex + 1);
				m_rctris.push_back(baseIndex + 2);
			}

			m_rcareas.emplace_back(RC_NULL_AREA);
		}
	}
}

void CRCMapMesh::AddCollisionModelToMesh(CPhysCollide* collide, const matrix3x4_t& transform, const bool invertWinding)
{
	ICollisionQuery* query = physicscollision->CreateQueryModel(collide);

	if (query == nullptr)
	{
		return;
	}

	AddPhysicsCollisionToMesh(query, transform, invertWinding);
	physicscollision->DestroyQueryModel(query);
}

void CRCMapMesh::AddCollisionModelToMesh(CPhysCollide* collide, const bool invertWinding)
{
	ICollisionQuery* query = physicscollision->CreateQueryModel(collide);

	if (query == nullptr)
	{
		return;
	}

	AddPhysicsCollisionToMesh(query, invertWinding);
	physicscollision->DestroyQueryModel(query);
}

void CRCMapMesh::AddCollisionModelToMesh(vcollide_t* collide, const matrix3x4_t& transform, const bool invertWinding)
{
	for (int i = 0; i < collide->solidCount; i++)
	{
		AddCollisionModelToMesh(collide->solids[i], transform, invertWinding);
	}
}

void CRCMapMesh::AddEntityCollisionMesh(CBaseEntity* entity)
{
	ICollideable* collideable = reinterpret_cast<IServerUnknown*>(entity)->GetCollideable();
	
	if (collideable->GetSolid() != SOLID_VPHYSICS)
	{
		META_CONPRINTF("AddEntityCollisionMesh: Entity %s does not uses VPHYSICS! %i != %i \n", UtilHelpers::textformat::FormatEntity(entity), 
			collideable->GetSolid(), SOLID_VPHYSICS);
		return;
	}

	const model_t* model = collideable->GetCollisionModel();

	if (model != nullptr)
	{
		vcollide_t* collide = modelinfo->GetVCollide(model);

		if (collide != nullptr)
		{
			matrix3x4_t transform;
			AngleMatrix(collideable->GetCollisionAngles(), collideable->GetCollisionOrigin(), transform);
			AddCollisionModelToMesh(collide, transform, true);
		}
	}
}

void CRCMapMesh::ComputeNormals()
{
	m_rcnormals.clear();
	m_rcnormals.resize(m_rctris.size());

	for (int i = 0; i < static_cast<int>(m_rctris.size()); i += 3)
	{
		const float* vertex0 = &m_rcverts[m_rctris[i + 0] * 3];
		const float* vertex1 = &m_rcverts[m_rctris[i + 1] * 3];
		const float* vertex2 = &m_rcverts[m_rctris[i + 2] * 3];

		// Construct two triangle edges
		float edge0[3];
		float edge1[3];
		for (int j = 0; j < 3; ++j)
		{
			edge0[j] = vertex1[j] - vertex0[j];
			edge1[j] = vertex2[j] - vertex0[j];
		}

		float* normal = &m_rcnormals[i];

		// Cross product
		normal[0] = edge0[1] * edge1[2] - edge0[2] * edge1[1];
		normal[1] = edge0[2] * edge1[0] - edge0[0] * edge1[2];
		normal[2] = edge0[0] * edge1[1] - edge0[1] * edge1[0];

		// Normalize
		float normalLength = sqrtf(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
		if (normalLength > 0)
		{
			normalLength = 1.0f / normalLength;
			normal[0] *= normalLength;
			normal[1] *= normalLength;
			normal[2] *= normalLength;
		}
	}
}

void CRCMapMesh::BuildCollisionMeshFromVirtualMesh(const virtualmeshlist_t* pmeshes, const std::size_t nummeshes)
{
	// experimental method used in BMS, did not work that wall.

	constexpr int maxtris = 0x10000;

	for (std::size_t i = 0; i < nummeshes; i++)
	{
		const virtualmeshlist_t& mesh = pmeshes[i];

		int tricount = 0;
		CPhysPolysoup* pDispCollideSoup = physicscollision->PolysoupCreate();

		if (pDispCollideSoup == nullptr)
		{
			continue;
		}

		for (int j = 0; j < mesh.indexCount; j += 3)
		{
			tricount += mesh.triangleCount;
			if (tricount > 65535)
			{
				physicscollision->PolysoupDestroy(pDispCollideSoup);
				continue;
			}

			if (j + 2 >= mesh.indexCount)
			{
				physicscollision->PolysoupDestroy(pDispCollideSoup);
				continue;
			}

			unsigned short i0 = mesh.indices[j + 0];
			unsigned short i1 = mesh.indices[j + 1];
			unsigned short i2 = mesh.indices[j + 2];

			if (i0 >= mesh.vertexCount || i1 >= mesh.vertexCount || i2 >= mesh.vertexCount)
			{
				physicscollision->PolysoupDestroy(pDispCollideSoup);
				continue;
			}

			Vector& v0 = mesh.pVerts[i0];
			Vector& v1 = mesh.pVerts[i1];
			Vector& v2 = mesh.pVerts[i2];

			physicscollision->PolysoupAddTriangle(pDispCollideSoup, v0, v1, v2, 0);
		}

		CPhysCollide* pCollide = physicscollision->ConvertPolysoupToCollide(pDispCollideSoup, false);
		physicscollision->PolysoupDestroy(pDispCollideSoup);

		if (pCollide == nullptr)
		{
			return;
		}

		matrix3x4_t transform;
		AngleMatrix(vec3_angle, vec3_origin, transform);
		AddCollisionModelToMesh(pCollide, transform);
		physicscollision->DestroyCollide(pCollide);
	}
}

#if SOURCE_ENGINE == SE_BMS

void CRCMapMesh::__BuildTriVertsFromBrushes_BMS(int contentsMask)
{
	const Vector mins(MIN_COORD_FLOAT, MIN_COORD_FLOAT, MIN_COORD_FLOAT);
	const Vector maxs(MAX_COORD_FLOAT, MAX_COORD_FLOAT, MAX_COORD_FLOAT);
	CBrushQuery query;
	enginetrace->GetBrushesInAABB(mins, maxs, query, contentsMask);

	constexpr float ON_EPSILON = 0.1f;
	constexpr int minimumBrushPlanes = 4;
	constexpr std::size_t maxbrushsides = 0x800;
	std::unique_ptr<BrushSideInfo_t[]> arr = std::make_unique<BrushSideInfo_t[]>(maxbrushsides);
	

	for (int i = 0; i < query.Count(); i++)
	{
		uint32 brushID = query.GetBrushNumber(i);
		int contents = 0;

		if ((contents & contentsMask) != 0)
		{
			continue;
		}

		int numsides = enginetrace->GetBrushInfo(static_cast<int>(brushID), contents, arr.get(), static_cast<int>(maxbrushsides));

		if (numsides < minimumBrushPlanes || numsides > MAX_MAP_BRUSHSIDES)
		{
			META_CONPRINTF("%s: invalid plane count %d for brush %u\n",
				__FUNCTION__, numsides, brushID);
			return;
		}

		std::vector<Vector4D> planes;

		for (int s = 0; s < numsides; s++)
		{
			BrushSideInfo_t& info = arr[s];
			Vector4D& vec = planes.emplace_back();
			vec.x = info.plane.normal.x;
			vec.y = info.plane.normal.y;
			vec.z = info.plane.normal.z;
			vec.w = info.plane.dist;
		}

		auto* polyhedron = GeneratePolyhedronFromPlanes(reinterpret_cast<float*>(planes.data()), static_cast<int>(planes.size()), ON_EPSILON, true);

		CPhysConvex* convex = physicscollision->ConvexFromConvexPolyhedron(*polyhedron);
		polyhedron->Release();

		if (convex != nullptr)
		{
			CPhysCollide* collide = physicscollision->ConvertConvexToCollide(&convex, 1);

			if (collide != nullptr)
			{
				AddCollisionModelToMesh(collide, true);
				physicscollision->DestroyCollide(collide);
			}
		}
	}
}

#elif SOURCE_ENGINE == SE_EPISODEONE || SOURCE_ENGINE == SE_DARKMESSIAH

void CRCMapMesh::__BuildTriVertsFromBrushes_EP1(int contentsMask)
{
	// Ported from Neotokyo
	// https://github.com/NeotokyoRebuild/neo/blob/352c3ace0f6973d1b2025b6553100e2bf7eab97b/src/game/server/nav_mesh.cpp#L3504

	const Vector mins(MIN_COORD_FLOAT, MIN_COORD_FLOAT, MIN_COORD_FLOAT);
	const Vector maxs(MAX_COORD_FLOAT, MAX_COORD_FLOAT, MAX_COORD_FLOAT);
	CUtlVector<int> brushIds;
	brushIds.EnsureCapacity(0x10000);
	enginetrace->GetBrushesInAABB(mins, maxs, &brushIds, contentsMask);

	if (brushIds.Count() > 1)
	{
		brushIds.Sort([](const int* lhs, const int* rhs) {
			return (*lhs > *rhs) - (*lhs < *rhs);
		});
	}

	constexpr int minimumBrushPlanes = 4;
	std::size_t maxPlanes = brushIds.Count() + 1U;
	std::size_t numPlanes = 0U;
	std::unique_ptr<CUtlVector<const cplane_t*>[]> planesOfBrushes = std::make_unique<CUtlVector<const cplane_t*>[]>(maxPlanes); // epic hack

	for (int i = 0; i < brushIds.Count(); ++i)
	{
		const int brushId = brushIds[i];

		if (i > 0 && brushId == brushIds[i - 1])
		{
			continue;
		}

		CUtlVector<const cplane_t*> planes;
		planes.EnsureCapacity(0x400);
		int contents = 0;

		if (!enginetrace->GetBrushInfo(brushId, &planes, &contents))
		{
			META_CONPRINTF("%s: could not read brush %d\n", __FUNCTION__, brushId);
			continue;
		}

		// GetBrushesInAABB can return brushes outside the contents mask.
		if ((contents & contentsMask) != 0)
		{
			continue;
		}

		if (planes.Count() < minimumBrushPlanes || planes.Count() > MAX_MAP_BRUSHSIDES)
		{
			META_CONPRINTF("%s: invalid plane count %d for brush %d\n",
				__FUNCTION__, planes.Count(), brushId);
			return;
		}

		auto arr = planesOfBrushes.get();
		CUtlVector<const cplane_t*>& vec = arr[numPlanes];
		vec.Swap(planes);

		if (++numPlanes >= maxPlanes)
		{
			META_CONPRINTF("Maximum number of planes reached!");
			break;
		}
	}

	constexpr float ON_EPSILON = 0.1f;

	for (std::size_t i = 0; i < numPlanes; i++)
	{
		auto arr = planesOfBrushes.get();
		CUtlVector<const cplane_t*>& planes = arr[i];

		std::vector<Vector4D> polys;

		FOR_EACH_VEC(planes, it)
		{
			auto plane = planes[it];
			polys.emplace_back(plane->normal.x, plane->normal.y, plane->normal.z, plane->dist);
		}

		auto* polyhedron = GeneratePolyhedronFromPlanes(reinterpret_cast<float*>(polys.data()), static_cast<int>(polys.size()), ON_EPSILON, true);

		if (polyhedron == nullptr)
		{
			return;
		}

		CPhysConvex* convex = physicscollision->ConvexFromConvexPolyhedron(*polyhedron);
		polyhedron->Release();

		if (convex != nullptr)
		{
			CPhysCollide* collide = physicscollision->ConvertConvexToCollide(&convex, 1);

			if (collide != nullptr)
			{
				matrix3x4_t transform;
				AngleMatrix(vec3_angle, vec3_origin, transform);
				AddCollisionModelToMesh(collide, transform, true);

				physicscollision->DestroyCollide(collide);
			}
		}
	}
}

#else

void CRCMapMesh::__BuildTriVertsFromBrushes(int contentsMask)
{
	// Ported from Neotokyo
	// https://github.com/NeotokyoRebuild/neo/blob/352c3ace0f6973d1b2025b6553100e2bf7eab97b/src/game/server/nav_mesh.cpp#L3504

	const Vector mins(MIN_COORD_FLOAT, MIN_COORD_FLOAT, MIN_COORD_FLOAT);
	const Vector maxs(MAX_COORD_FLOAT, MAX_COORD_FLOAT, MAX_COORD_FLOAT);
	CUtlVector<int> brushIds;
	brushIds.EnsureCapacity(0x10000);
	enginetrace->GetBrushesInAABB(mins, maxs, &brushIds, contentsMask);

	if (brushIds.Count() > 1)
	{
		brushIds.Sort([](const int* lhs, const int* rhs) {
			return (*lhs > *rhs) - (*lhs < *rhs);
		});
	}

	constexpr int minimumBrushPlanes = 4;
	// std::vector<CUtlVector<Vector4D>> planesOfBrushes;
	std::size_t maxPlanes = brushIds.Count() + 1U;
	std::size_t numPlanes = 0U;
	std::unique_ptr<CUtlVector<Vector4D>[]> planesOfBrushes = std::make_unique<CUtlVector<Vector4D>[]>(maxPlanes); // epic hack

	for (int i = 0; i < brushIds.Count(); ++i)
	{
		const int brushId = brushIds[i];

		if (i > 0 && brushId == brushIds[i - 1])
		{
			continue;
		}

		CUtlVector<Vector4D> planes;
		planes.EnsureCapacity(0x400);
		int contents = 0;

		if (!enginetrace->GetBrushInfo(brushId, &planes, &contents))
		{
			META_CONPRINTF("%s: could not read brush %d\n", __FUNCTION__, brushId);
			continue;
		}

		// GetBrushesInAABB can return brushes outside the contents mask.
		if ((contents & contentsMask) != 0)
		{
			continue;
		}

		if (planes.Count() < minimumBrushPlanes || planes.Count() > MAX_MAP_BRUSHSIDES)
		{
			META_CONPRINTF("%s: invalid plane count %d for brush %d\n",
				__FUNCTION__, planes.Count(), brushId);
			return;
		}

		for (int y = 0; y < planes.Count(); y++)
		{
			if (!planes[y].IsValid())
			{
				META_CONPRINTF("%s: invalid plane for brush %d\n", __FUNCTION__, brushId);
				return;
			}
		}

		auto arr = planesOfBrushes.get();
		CUtlVector<Vector4D>& vec = arr[numPlanes];
		vec.Swap(planes);

		if (++numPlanes >= maxPlanes)
		{
			META_CONPRINTF("Maximum number of planes reached!");
			break;
		}
	}

	constexpr float ON_EPSILON = 0.1f;

	for (std::size_t i = 0; i < numPlanes; i++)
	{
		auto arr = planesOfBrushes.get();
		CUtlVector<Vector4D>& planes = arr[i];

		auto* polyhedron = GeneratePolyhedronFromPlanes(planes.Base()->Base(), planes.Count(), ON_EPSILON, true);

		if (polyhedron == nullptr)
		{
			return;
		}

		CPhysConvex* convex = physicscollision->ConvexFromConvexPolyhedron(*polyhedron);
		polyhedron->Release();

		if (convex != nullptr)
		{
			CPhysCollide* collide = physicscollision->ConvertConvexToCollide(&convex, 1);

			if (collide != nullptr)
			{
				matrix3x4_t transform;
				AngleMatrix(vec3_angle, vec3_origin, transform);
				AddCollisionModelToMesh(collide, transform, true);

				physicscollision->DestroyCollide(collide);
			}
		}
	}
}

#endif // SOURCE_ENGINE == SE_BMS

bool CRCMapMesh::__BuildWorldBrushFromCollisionModel()
{
	auto ctx = CRCNavmeshManager::Get()->GetLoggerContext();

	CBaseEntity* pWorld = gamehelpers->ReferenceToEntity(0);

	if (pWorld != nullptr)
	{
		const model_t* model = UtilHelpers::getEntityModel(pWorld);

		if (model != nullptr)
		{
			vcollide_t* collide = modelinfo->GetVCollide(model);

			if (collide == nullptr)
			{
				// For some reason modelinfo returns a NULL vcollide_t from the worldspawn model_t on large maps.
				// However getting the vcollide_t from the model index works (so far). 
				collide = modelinfo->GetVCollide(reinterpret_cast<IServerEntity*>(pWorld)->GetModelIndex());
			}

			if (collide)
			{
				ctx->log(rcLogCategory::RC_LOG_PROGRESS, "Got vcollide_t for worldspawn! Solid count: %i", collide->solidCount);

				if (collide->solidCount == 0)
				{
					ctx->log(rcLogCategory::RC_LOG_ERROR, "0 solids for worldspawn!");
				}

				matrix3x4_t transform;
				AngleMatrix(UtilHelpers::getEntityAngles(pWorld), UtilHelpers::getEntityOrigin(pWorld), transform);
				AddCollisionModelToMesh(collide, transform, true);
				return true;
			}
			else
			{
				ctx->log(rcLogCategory::RC_LOG_ERROR, "NULL vcollide_t for worldspawn!");
			}
		}
		else
		{
			ctx->log(rcLogCategory::RC_LOG_ERROR, "NULL model for worldspawn!");
		}
	}
	else
	{
		ctx->log(rcLogCategory::RC_LOG_ERROR, "NULL CBaseEntity for worldspawn!");
	}

	return false;
}

void CRCMapMesh::__BuildWorldBrushLW()
{
	// Lambda wars method
	// https://github.com/lambdawars/lambdawars/blob/e9a727012ad86747ca2b72b9603ca6b8fb7fe9ec/src/game/server/recast/recast_mapmesh.cpp#L614

	auto& header = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPHeader();
	auto& models = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPModels();
	auto& physdata = CRCNavmeshManager::Get()->GetBSPLoader().GetBSPPhysCollision();

	// load brush models
	std::vector<vcollide_t> parsedphysmodels(models.size() + 1U);

	// Load PhysModel data
	const byte* physmodels = physdata.data();
	const byte* basephysmodels = physmodels;
	std::size_t nphysmodelsize = static_cast<std::size_t>(header.lumps[LUMP_PHYSCOLLIDE].filelen);

	dphysmodel_t physModel;
	// Variable length, etc. Last is null.
	do
	{
		std::memcpy(&physModel, physmodels, sizeof(physModel));
		physmodels += sizeof(physModel);

		if (physModel.dataSize > 0)
		{
			physicscollision->VCollideLoad(&parsedphysmodels[physModel.modelIndex], physModel.solidCount, (const char*)physmodels, physModel.dataSize + physModel.keydataSize);
			physmodels += physModel.dataSize;
			physmodels += physModel.keydataSize;
		}

		if (static_cast<std::size_t>((physmodels - basephysmodels)) > nphysmodelsize)
			break;

	} while (physModel.dataSize > 0);

	for (std::size_t i = 0; i < models.size(); i++)
	{
		const dmodel_t& model = models.at(i);

		//int contents = CalcBrushContents( fileContent, pModel->headnode );

		// Only parse the first brush (world) and clips
		// TODO: Should probably parse certain brush entities too
		if (i != 0 /*&& (contents & (CONTENTS_MONSTERCLIP)) == 0*/)
		{
			continue;
		}

		matrix3x4_t transform; // model to world transformation
		AngleMatrix(vec3_angle, model.origin, transform);

		for (int j = 0; j < parsedphysmodels[i].solidCount; j++)
		{
			AddCollisionModelToMesh(parsedphysmodels[i].solids[i], transform, true);
			// AddCollisionModelToMesh(transform, parsedphysmodels[i].solids[j], verts, triangles, CONTENTS_WATER);
		}
	}

}