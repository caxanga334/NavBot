#include NAVBOT_PCH_FILE
#include <sdkports/debugoverlay_shared.h>
#include "rc_utils.h"
#include "rc_nav_draw.h"

void CRCDebugOverlayDebugDraw::begin(duDebugDrawPrimitives prim, float size)
{
	m_prim = prim;
	m_size = size;
	m_verts.clear();
}

void CRCDebugOverlayDebugDraw::vertex(const float x, const float y, const float z, unsigned int color)
{
	m_verts.push_back({ rcnav::utils::RecastVecToSourceVec(x, y, z), color});
}

void CRCDebugOverlayDebugDraw::DrawLine(const Vertex& a, const Vertex& b) const
{
	int r, g, bl, al;
	Unpack(a.color, r, g, bl, al);
	NDebugOverlay::LineAlphaRestricted(a.pos, b.pos, r, g, bl, al, !m_depthTest, m_duration, m_maxrange);
}

void CRCDebugOverlayDebugDraw::DrawTri(const Vertex& a, const Vertex& b, const Vertex& c) const
{
	int r, g, bl, al;
	Unpack(a.color, r, g, bl, al);
	// b and c and inverted here. The triangle is using recast's winding order, we need to invert to Source otherwise the triangle is rendered backwards.
	NDebugOverlay::TriangleRestricted(a.pos, c.pos, b.pos, r, g, bl, al, !m_depthTest, m_duration, m_maxrange);
}

void CRCDebugOverlayDebugDraw::DrawPoints() const
{
	// Each point becomes a small 3-axis cross.
	const float h = m_size * m_pointScale;
	for (const Vertex& v : m_verts)
	{
		int r, g, b, a;
		Unpack(v.color, r, g, b, a);
		const Vector& p = v.pos;
		const bool nd = !m_depthTest;

		NDebugOverlay::LineAlphaRestricted(Vector(p.x - h, p.y, p.z), Vector(p.x + h, p.y, p.z), r, g, b, a, nd, m_duration, m_maxrange);
		NDebugOverlay::LineAlphaRestricted(Vector(p.x, p.y - h, p.z), Vector(p.x, p.y + h, p.z), r, g, b, a, nd, m_duration, m_maxrange);
		NDebugOverlay::LineAlphaRestricted(Vector(p.x, p.y, p.z - h), Vector(p.x, p.y, p.z + h), r, g, b, a, nd, m_duration, m_maxrange);
	}
}
