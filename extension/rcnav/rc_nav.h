#ifndef __NAVBOT_RCNAV_NAVMESH_H_
#define __NAVBOT_RCNAV_NAVMESH_H_

#include <Recast.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include "rc_nav_types.h"

class CRCMapMesh;

class CRCNavMesh
{
public:
	/**
	 * @brief Constructor.
	 * @param name Name of the nav mesh.
	 */
	CRCNavMesh(std::string_view name);
	virtual ~CRCNavMesh();

	void SetAgentInfo(rcnav::rcSEAgent& other);
	void SetNavGenParams(rcnav::rcSEGenerationParameters& other);

	// Gets the nav mesh name (used for identification)
	const std::string& GetName() const { return m_name; }
	void SetName(std::string_view name);
	const auto& GetAgentInfo() const { return m_agentinfo; }
	const auto& GetNavGenParams() const { return m_navgenparams; }

	const std::vector<float>& GetVerts() const { return m_rcverts; }
	int GetNumVerts() const { return static_cast<int>(m_rcverts.size()) / 3; }
	const std::vector<int>& GetTris() const { return m_rctris; }
	int GetNumTris() const { return static_cast<int>(m_rctris.size() / 3); }
	const std::vector<unsigned char>& GetAreas() const { return m_rcareas; }

	// Does a full build of the nav mesh
	void FullBuild();
	// Invoked after building the nav mesh.
	void PostProcess();
	void DebugDraw() const;
	// Draws the nav mesh in one shot. (Static but better perf)
	void DrawOnce(const float duration) const;
	// Called when the map ends.
	virtual void OnMapEnd();

	dtPolyRef GetNearestPoly(const Vector& vPoint, float fBeneathLimit, float fRadius) const;

protected:
	void BuildTriangles();
	void BuildSingleTile(int tx, int ty);

private:
	std::string m_name; // nav mesh name for identification
	rcnav::rcSEAgent m_agentinfo;
	rcnav::rcSEGenerationParameters m_navgenparams;
	std::array<float, 3> m_bmins;
	std::array<float, 3> m_bmaxs;
	dtNavMesh* m_navmesh;
	dtNavMeshQuery* m_navquery;

	std::vector<float> m_rcverts;
	std::vector<int> m_rctris;
	std::vector<unsigned char> m_rcareas;

	CRCNavMesh();
};


#endif // !__NAVBOT_RCNAV_NAVMESH_H_
