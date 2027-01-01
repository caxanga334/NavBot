#ifndef __NAVBOT_RCNAV_UTILS_H_
#define __NAVBOT_RCNAV_UTILS_H_

namespace rcnav::utils
{
	// Converts a source vector to recast vector
	void SourceVecToRecastVec(const Vector& in, float* out);
	// Converts a recast vector to source vector.
	void RecastVecToSourceVec(const float* in, Vector& out);
	Vector RecastVecToSourceVec(const float* in);
	Vector RecastVecToSourceVec(float x, float y, float z);
	// Converts an axis-aligned Source box (mins/maxs) to Recast bmin/bmax.
	void SourceBoxToRecastBox(const Vector& mins, const Vector& maxs, float* bmin, float* bmax);
	// Converts an axis-aligned Recast box (bmin/bmax) to Source mins/maxs.
	void RecastBoxToSourceBox(const float* bmin, const float* bmax, Vector& mins, Vector& maxs);
}

#endif // !__NAVBOT_RCNAV_UTILS_H_
