#ifndef __NAVBOT_RCNAV_MAP_MESH_H_
#define __NAVBOT_RCNAV_MAP_MESH_H_

#include <bspfile.h>
#include <gamebspfile.h>
#include <vcollide.h>

class ICollisionQuery;
struct virtualmeshlist_t;

// Loads a BSP file parses it into a mesh for recast nav
class CRCMapMesh
{
public:
	CRCMapMesh();
	~CRCMapMesh(); // expecting this to need per game/mod code

	void Reset();

	const std::vector<float>& GetVerts() const { return m_rcverts; }
	int GetNumVerts() const { return static_cast<int>(m_rcverts.size()) / 3; }
	const std::vector<int>& GetTris() const { return m_rctris; }
	int GetNumTris() const { return static_cast<int>(m_rctris.size() / 3); }
	const std::vector<unsigned char>& GetAreas() const { return m_rcareas; }
	const std::vector<float>& GetNormals() const { return m_rcnormals; }

	/**
	 * @brief Called to generate the trimesh for Recast.
	 */
	void BuildTriangleData();

protected:
	/**
	 * @brief Invoked when loading a new map.
	 */
	void Init();
	/**
	 * @brief Invoked to determine if the given triangle is in a valid area.
	 * @param triangle Triangle represented by an array of vectors.
	 * @return True if the triangle is valid, false otherwise.
	 */
	bool IsTriangleInValidArea(const std::array<Vector, 3>& triangle) const;

	void BuildTriVertsFromWorld();
	void BuildTriVertsFromDisplacements();
	void BuildTriVertsFromStaticProps();
	void BuildTriVertsFromBrushes(int contentsMask);
	void BuildTriVertsFromAlwaysSolidEntities();
	void AddPhysicsCollisionToMesh(ICollisionQuery* query, const matrix3x4_t& transform, const bool invertWinding = false);
	void AddPhysicsCollisionToMesh(ICollisionQuery* query, const bool invertWinding = false);
	void AddCollisionModelToMesh(CPhysCollide* collide, const matrix3x4_t& transform, const bool invertWinding = false);
	void AddCollisionModelToMesh(CPhysCollide* collide, const bool invertWinding = false);
	void AddCollisionModelToMesh(vcollide_t* collide, const matrix3x4_t& transform, const bool invertWinding = false);
	void AddEntityCollisionMesh(CBaseEntity* entity);

	void ComputeNormals();

private:
	// Recash triangle data
	std::vector<float> m_rcverts;
	std::vector<int> m_rctris;
	std::vector<float> m_rcnormals; // face normals
	std::vector<unsigned char> m_rcareas;

	void BuildCollisionMeshFromVirtualMesh(const virtualmeshlist_t* pmeshes, const std::size_t nummeshes);
	// Builds displacements using the Lambda Wars's method.
	bool BuildTriVertsFromDisplacementBSPData();
	
#if SOURCE_ENGINE == SE_BMS
	void __BuildTriVertsFromBrushes_BMS(int contentsMask); // black mesa source function
#elif SOURCE_ENGINE == SE_EPISODEONE || SOURCE_ENGINE == SE_DARKMESSIAH
	void __BuildTriVertsFromBrushes_EP1(int contentsMask); // episode one/source 2004
#else
	void __BuildTriVertsFromBrushes(int contentsMask); // general purpose function
#endif // SOURCE_ENGINE == SE_BMS

	// build using the collision model from the engine. returns false on failure.
	bool __BuildWorldBrushFromCollisionModel();
	// build the world using Lambda Wars's method (fallback)
	void __BuildWorldBrushLW();
	
};


#endif // !__NAVBOT_RCNAV_MAP_MESH_H_
