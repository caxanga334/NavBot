#ifndef __NAVBOT_RCNAV_DRAW_H_
#define __NAVBOT_RCNAV_DRAW_H_

#include <DebugDraw.h>
#include <RecastDebugDraw.h>
#include <DetourDebugDraw.h>
#include <ivdebugoverlay.h>

// detour debug draw implementation using the engine's debug overlay interface
class CRCDebugOverlayDebugDraw final : public duDebugDraw
{
public:
	static constexpr float DEFAULT_MAX_DRAW_RANGE = 512.0f;

	explicit CRCDebugOverlayDebugDraw(float duration = 0.0f) noexcept
		: m_duration(duration), m_maxrange(DEFAULT_MAX_DRAW_RANGE) {}

	void SetPointScale(float scale) noexcept { m_pointScale = scale; }

	void depthMask(bool state) override { m_depthTest = state; }

	void SetMaxDrawRange(const float range) { m_maxrange = range; }

	void texture(bool) override {} // ignored

	void begin(duDebugDrawPrimitives prim, float size = 1.0f) override;

	void vertex(const float* pos, unsigned int color) override
	{
		vertex(pos[0], pos[1], pos[2], color);
	}

	void vertex(const float x, const float y, const float z, unsigned int color) override;

	void vertex(const float* pos, unsigned int color, const float* /*uv*/) override
	{
		vertex(pos[0], pos[1], pos[2], color);
	}

	void vertex(const float x, const float y, const float z, unsigned int color,
		const float /*u*/, const float /*v*/) override
	{
		vertex(x, y, z, color);
	}

	void end() override
	{
		if (m_verts.empty())
			return;

		switch (m_prim)
		{
		case DU_DRAW_POINTS:
			DrawPoints();
			break;
		case DU_DRAW_LINES:
			for (size_t i = 0; i + 1 < m_verts.size(); i += 2)
				DrawLine(m_verts[i], m_verts[i + 1]);
			break;
		case DU_DRAW_TRIS:
			for (size_t i = 0; i + 2 < m_verts.size(); i += 3)
				DrawTri(m_verts[i], m_verts[i + 1], m_verts[i + 2]);
			break;
		case DU_DRAW_QUADS:
			for (size_t i = 0; i + 3 < m_verts.size(); i += 4)
			{
				// Split quad (0,1,2,3) into triangles (0,1,2) and (0,2,3).
				DrawTri(m_verts[i], m_verts[i + 1], m_verts[i + 2]);
				DrawTri(m_verts[i], m_verts[i + 2], m_verts[i + 3]);
			}
			break;
		default:
			break;
		}

		m_verts.clear();
	}

private:
	struct Vertex
	{
		Vector pos;
		unsigned int color;
	};

	// unpacks a color, see duRGBA from DebugDraw.h
	static void Unpack(unsigned int c, int& r, int& g, int& b, int& a) noexcept
	{
		r = c & 0xff;
		g = (c >> 8) & 0xff;
		b = (c >> 16) & 0xff;
		a = (c >> 24) & 0xff;
	}

	void DrawLine(const Vertex& a, const Vertex& b) const;
	void DrawTri(const Vertex& a, const Vertex& b, const Vertex& c) const;
	void DrawPoints() const;

	float m_duration;
	float m_pointScale = 2.0f;
	bool m_depthTest = true;
	duDebugDrawPrimitives m_prim = DU_DRAW_LINES;
	float m_size = 1.0f;
	float m_maxrange;
	std::vector<Vertex> m_verts;
};

#endif // !__NAVBOT_RCNAV_DRAW_H_
