#ifndef __NAVBOT_RC_NAV_TYPES_H_
#define __NAVBOT_RC_NAV_TYPES_H_

namespace rcnav
{
	// Recast Source Engine Agent
	struct rcSEAgent
	{
		float hull_width; // agent AABB hull width [Units: Source Engine Units]
		float stand_hull_height; // agent AABB max hull height when standing [Units: Source Engine Units]
		float croach_hull_height; // agent AABB max hull height when crouching [Units: Source Engine Units]
		float prone_hull_height; // agent AABB max hull height when proning [Units: Source Engine Units]
		float step_size; // maximum obstacle size a agent can walk over without jumping [Units: Source Engine Units]
		float max_walkable_slope_angle; // maximum slope angle the agent can walk [Units: degrees]
		float radius; // agent radius for nav mesh generation
		float radius_mult; // multiplier for radius (radius = hull_width * radius_mult)
		float walkable_height; // agent walkable height for nav mesh generation [Units: Source Engine Units]

		void CalcRadius();
	};

	// Source Engine Recast Nav mesh generation parameters
	struct rcSEGenerationParameters
	{
		float cell_size; // cell size in voxels
		float cell_height; // cell height in voxels
		float tile_size; // tile size
		float border_size;
		int max_polys; // max polys per tile
	};
}

#endif // !__NAVBOT_RC_NAV_TYPES_H_
