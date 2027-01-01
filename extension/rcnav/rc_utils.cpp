#include NAVBOT_PCH_FILE
#include "rc_utils.h"

namespace rcnav::utils
{
	void SourceVecToRecastVec(const Vector& in, float* out)
	{
		out[0] = in.x;   // Source forward -> Recast X
		out[1] = in.z;   // Source up      -> Recast Y (up)
		out[2] = -in.y;   // Source left    -> Recast -Z
	}

	void RecastVecToSourceVec(const float* in, Vector& out)
	{
		out.x = in[0];    // Recast X  -> Source forward
		out.y = -in[2];   // Recast -Z -> Source left
		out.z = in[1];    // Recast Y  -> Source up
	}

	Vector RecastVecToSourceVec(const float* in)
	{
		Vector out;
		RecastVecToSourceVec(in, out);
		return out;
	}

	Vector RecastVecToSourceVec(float x, float y, float z)
	{
		return { x, -z, y };
	}

	void SourceBoxToRecastBox(const Vector& mins, const Vector& maxs, float* bmin, float* bmax)
	{
		// Convert both corners, then take the per-axis min and max
		// so the result stays valid after the Y axis is negated.
		float a[3], b[3];
		SourceVecToRecastVec(mins, a);
		SourceVecToRecastVec(maxs, b);

		for (int i = 0; i < 3; ++i)
		{
			bmin[i] = std::min(a[i], b[i]);
			bmax[i] = std::max(a[i], b[i]);
		}
	}

	void RecastBoxToSourceBox(const float* bmin, const float* bmax, Vector& mins, Vector& maxs)
	{
		Vector a, b;
		RecastVecToSourceVec(bmin, a);
		RecastVecToSourceVec(bmax, b);

		mins.x = std::min(a.x, b.x);
		mins.y = std::min(a.y, b.y);
		mins.z = std::min(a.z, b.z);

		maxs.x = std::max(a.x, b.x);
		maxs.y = std::max(a.y, b.y);
		maxs.z = std::max(a.z, b.z);
	}
}