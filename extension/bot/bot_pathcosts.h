#ifndef __NAVBOT_BOT_PATHCOSTS_H_
#define __NAVBOT_BOT_PATHCOSTS_H_
/*
* Collection of default path costs for bots.
*/

#include <array>
#include "interfaces/path/basepath.h"
#include <navmesh/nav_consts.h>

class IMovement;
class CNavArea;
class CNavLadder;
class NavOffMeshConnection;
class CNavElevator;

/**
 * @brief Describes the movement capabilities of a human based player
 */
struct HumanMovementCaps_t
{
	HumanMovementCaps_t()
	{
		m_stepheight = 0.0f;
		m_maxjumpheight = 0.0f;
		m_maxdropheight = 0.0f;
		m_maxgapjumpdistance = 0.0f;
		m_gapheightdistmult = 0.0f;
		m_maxdjheight = 0.0f;
		m_candoublejump = false;
	}

	void Init(IMovement* movement);

	float m_stepheight; // step height, if greater than this we have to jump
	float m_maxjumpheight; // maximum crouch jump height, if greater than this, we have to double jump or impossible path if DJ is not a thing.
	float m_maxdropheight; // maximum height we can drop, if greater than this, impossible path
	float m_maxgapjumpdistance; // maximum length of a gap jump, if greather than this, impossible path
	float m_gapheightdistmult; 
	float m_maxdjheight; // maximum vertical height we can jump via double jump
	bool m_candoublejump; // can we double jump?

	float ComputeAdditionalGapJumpDistanceGain(const float deltaZ) const
	{
		// destination is above or at the current Z, no gain.
		if (deltaZ >= 0.0f)
		{
			return 0.0f;
		}

		return std::abs(deltaZ) * m_gapheightdistmult;
	}
};

/**
 * @brief Common path cost for ground movement
 */
class IGroundPathCost : public IPathCost
{
public:
	IGroundPathCost() :
		m_movecaps()
	{
		m_moveiface = nullptr;
		m_ignoreDanger = false;
		m_waterIsSafe = true; // true in most games
		m_teamindex = NAV_TEAM_ANY;
	}

	template <typename Bot>
	IGroundPathCost(Bot* bot)
	{
		IMovement* movement = bot->GetMovementInterface();
		m_movecaps.Init(movement);
		m_moveiface = movement;
		m_ignoreDanger = false;
		m_teamindex = bot->GetCurrentTeamIndex();
	}

	void SetIgnoreDanger(bool state) { m_ignoreDanger = state; }
	bool IsIngoringDanger() const { return m_ignoreDanger; }
	void SetTeamIndex(int index) { m_teamindex = index; }
	int GetTeamIndex() const { return m_teamindex; }
	// Returns true if falling in water cancels fall damage.
	bool IsWaterSafe() const { return m_waterIsSafe; }
	void SetWaterSafe(bool state) { m_waterIsSafe = state; }

protected:
	HumanMovementCaps_t m_movecaps;
	IMovement* m_moveiface;
	bool m_ignoreDanger;
	bool m_waterIsSafe;
	int m_teamindex;

	// Basic ground movement costs
	float GetGroundMovementCost(CNavArea* toArea, CNavArea* fromArea, const CNavLadder* ladder, const NavOffMeshConnection* link, const CNavElevator* elevator, float length) const;

	/**
	 * @brief Utility function for applying dynamic cost modifiers.
	 * @tparam T Bot class.
	 * @tparam A Area class.
	 * @tparam ignoreDeadEnds If true, don't run cost modifiers on dead ends and returns -1. (Dead ends are baseCost with negative values).
	 * @param bot Bot using the path.
	 * @param area Destination area. (toArea)
	 * @param baseCost Initial cost without any modifiers.
	 * @return Modified cost.
	 */
	template <typename T, typename A, bool ignoreDeadEnds = true>
	float ApplyCostModifiers(T* bot, A* area, const float baseCost) const
	{
		if constexpr (ignoreDeadEnds == true)
		{
			if (baseCost < 0.0f)
			{
				return -1.0f;
			}
		}

		float cost = baseCost;
		area->GetPathCost(baseCost, cost, bot);
		m_moveiface->GetCostMod(area, cost);
		return cost;
	}

private:
	// returns true if the given Z detla is too large to safely drop.
	bool CheckDrop(const CNavArea* toArea, const CNavArea* fromArea, const float deltaZ) const;
	// Handles jumps and drops, returns false if an impossible path
	bool HandleJumpsAndDrops(const CNavArea* toArea, const CNavArea* fromArea, float& dist) const;
	// Check if a gap jump is possible. Return false if the jump is not possible and the path should be blocked.
	bool CheckGapJump(const CNavArea* toArea, const CNavArea* fromArea, const float deltaZ) const;
	// Calculates the distance between from and to. If this function returns a negative distance, this is an impossible path.
	float ComputeDistance(const CNavArea* toArea, const CNavArea* fromArea, const CNavLadder* ladder, const NavOffMeshConnection* link, const CNavElevator* elevator, float length) const;
};

/**
 * @brief Template class for a basic path cost class implementation.
 * @tparam Bot Bot class
 */
template <typename Bot>
class CBasicPathCost : public IGroundPathCost
{
public:
	CBasicPathCost(Bot* bot, RouteType type = RouteType::DEFAULT_ROUTE) :
		IGroundPathCost(bot)
	{
		m_me = bot;
		m_rt = type;
	}

	float operator()(CNavArea* toArea, CNavArea* fromArea, const CNavLadder* ladder, const NavOffMeshConnection* link, const CNavElevator* elevator, float length) const override
	{
		float cost = GetGroundMovementCost(toArea, fromArea, ladder, link, elevator, length);
		cost = ApplyCostModifiers<Bot, CNavArea, true>(m_me, toArea, cost);

		if (cost < 0.0f)
		{
			return DEADEND_COST; // base reports dead end
		}

		return cost;
	}

	void SetRouteType(RouteType type) override { m_rt = type; }
	RouteType GetRouteType() const override { return m_rt; }
protected:
	Bot* GetBot() const { return m_me; }

private:
	Bot* m_me;
	RouteType m_rt;
};

#endif // !__NAVBOT_BOT_PATHCOSTS_H_
