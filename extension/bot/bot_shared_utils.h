#ifndef __NAVBOT_BASE_BOT_SHARED_UTILS_H_
#define __NAVBOT_BASE_BOT_SHARED_UTILS_H_

#include <vector>
#include <unordered_set>
#include <navmesh/nav_mesh.h>
#include <navmesh/nav_pathfind.h>
#include <sdkports/sdk_traces.h>
#include <bot/interfaces/decisionquery.h>
#include <bot/interfaces/path/basepath.h>
#include <mods/modhelpers.h>
#include <util/helpers.h>

namespace botsharedutils
{
	class TraceFilterVisibleSimple : public trace::CTraceFilterSimple
	{
	public:
		TraceFilterVisibleSimple();

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;

	private:
		bool EntityBlocksLOS(CBaseEntity* entity);
	};

	/**
	 * @brief Builds a vector of positions where an enemy might come from, starting from the bot's current position. Doesn't search Nav Elevators by default.
	 */
	class AimSpotCollector : public INavAreaCollector<CNavArea>
	{
	public:
		AimSpotCollector(CBaseBot* bot);
		bool ShouldCollect(CNavArea* area) override;
		void OnDone() override;
		// Swaps the collected aim spots to the given vector
		inline void ExtractAimSpots(std::vector<Vector>& spots) { spots.swap(m_aimSpots); }

	private:
		std::vector<Vector> m_aimSpots;
		std::unordered_set<unsigned int> m_checkedAreas;
		Vector m_aimOrigin;
		Vector m_vecOffset1;
		Vector m_vecOffset2;
		TraceFilterVisibleSimple m_filter;

		bool BlocksLOS(Vector endpos);
	};

	/**
	 * @brief Searches for Nav areas that are visible to a given position.
	 */
	class RandomDefendSpotCollector : public INavAreaCollector<CNavArea>
	{
	public:
		RandomDefendSpotCollector(const Vector& spot, CBaseBot* bot);

		bool ShouldSearch(CNavArea* area) override;
		bool ShouldCollect(CNavArea* area) override;

	private:
		CBaseBot* m_bot;
		Vector m_spot;
		Vector m_vecOffset;
		CNavArea* m_area;
		TraceFilterVisibleSimple m_filter;
	};

	/**
	 * @brief Searches for a random sniper spot.
	 */
	class RandomSnipingSpotCollector : public INavAreaCollector<CNavArea>
	{
	public:
		/**
		 * @brief Constructor
		 * @param spot Position the sniper wants to overwatch.
		 * @param bot The bot that will snipe.
		 * @param maxRange Maximum range allowed.
		 */
		RandomSnipingSpotCollector(const Vector& spot, CBaseBot* bot, const float maxRange = 4096.0f);

		bool ShouldSearch(CNavArea* area) override;
		bool ShouldCollect(CNavArea* area) override;
		void OnDone() override;

		// The snipe area if found
		inline CNavArea* GetSnipingArea() const { return m_snipeArea; }

	private:
		CBaseBot* m_bot;
		Vector m_spot;
		CNavArea* m_area;
		CNavArea* m_snipeArea;
		float m_minRange;
	};

	/**
	 * @brief Utility class for searching for a cover spot using the Nav Mesh.
	 */
	class FindCoverCollector : public INavAreaCollector<CNavArea>
	{
	public:
		/**
		 * @brief Constructor
		 * @param fromSpot Position to take cover from.
		 * @param radius Cover radius (minimum distance between cover and fromSpot).
		 * @param checkLOS If true, the cover must NOT have LOS to fromSpot.
		 * @param checkCorners If true, LOS will check the nav area's corners. If false, it only checks the center.
		 * @param maxSearchRange Maximum travel distance to search for cover.
		 * @param bot Bot that needs to take cover.
		 */
		FindCoverCollector(const Vector& fromSpot, const float radius, const bool checkLOS, const bool checkCorners, const float maxSearchRange, CBaseBot* bot);
		/**
		 * @brief Constructor
		 * @param fromSpot Position to take cover from.
		 * @param radius Cover radius (minimum distance between cover and fromSpot).
		 * @param checkLOS If true, the cover must NOT have LOS to fromSpot.
		 * @param checkCorners If true, LOS will check the nav area's corners. If false, it only checks the center.
		 * @param maxSearchRange Maximum travel distance to search for cover.
		 * @param origin Position to the entity that wants to find cover.
		 */
		FindCoverCollector(const Vector& fromSpot, const float radius, const bool checkLOS, const bool checkCorners, const float maxSearchRange, const Vector& origin);

		bool ShouldSearch(CNavArea* area) override;
		bool ShouldCollect(CNavArea* area) override;

	private:
		bool m_checkLOS; // if true, the cover spot must also block LOS
		bool m_checkCorners; // if true, check the nav area corners for LOS
		float m_minDistance; // minimum distance to cover spot
		Vector m_coverFrom; // find cover from this
		Vector m_vecOffset;
		Vector m_myPos; // position of the bot/entity that needs cover
		Vector m_dir;
		float m_cos;
		CBaseBot* m_bot;
		CTraceFilterWorldAndPropsOnly m_filter;
	};

	/**
	 * @brief Utility class for collecting reachable areas around the bot.
	 */
	template <typename AreaClass, typename BotClass>
	class IsReachableAreas : public INavAreaCollector<AreaClass>
	{
	public:
		// Alternative constructor for template argument deduction
		IsReachableAreas(BotClass* bot, AreaClass* startArea, const float limit) :
			INavAreaCollector<AreaClass>(startArea, limit), m_bot(bot)
		{
			InitBot(bot);
		}

		/**
		 * @brief Constructor.
		 * @param bot Bot
		 * @param limit Travel limit.
		 * @param searchLadders Allow searching ladders?
		 * @param searchLinks Allow searching off-mesh links?
		 * @param searchElevators Allow searching elevators?
		 */
		IsReachableAreas(BotClass* bot, const float limit, const bool searchLadders = true, const bool searchLinks = true, const bool searchElevators = true) :
			INavAreaCollector<AreaClass>(static_cast<AreaClass*>(bot->GetLastKnownNavArea()), limit, searchLadders, searchLinks, searchElevators, false), m_bot(bot)
		{
			InitBot(bot);
		}

		bool ShouldSearch(AreaClass* area) override
		{
			// always search the start area
			if (INavAreaCollector<AreaClass>::IsStartArea(area)) { return true; }

			if (m_bot->GetMovementInterface()->IsAreaTraversable(area))
			{
				auto node = INavAreaCollector<AreaClass>::GetNodeForArea(area);

				if (IsNavTraverseMethodViaGround(node->how))
				{
					if (!IsGroundMovementPossible(node->GetParentArea(), area))
					{
						return false;
					}
				}

				return true;
			}

			return false;
		}

		bool ShouldCollect(AreaClass* area) override
		{
			return m_bot->GetMovementInterface()->IsAreaTraversable(area);
		}

		// returns true if this area can be reached.
		const bool IsReachable(AreaClass* area, float* cost = nullptr) const
		{
			auto node = INavAreaCollector<AreaClass>::GetNodeForArea(area);

			if (node)
			{
				if (cost)
				{
					*cost = node->GetTravelCostFromStart();
				}

				return true;
			}

			return false;
		}

		BotClass* GetBot() const { return m_bot; }
	protected:
		bool IsTraversable(AreaClass* prevArea, AreaClass* area, const CNavLadder* ladder, const bool isUp) const override
		{
			if (ladder->IsBlocked(m_teamIndex))
			{
				return false;
			}

			return true;
		}

		bool IsTraversable(AreaClass* prevArea, AreaClass* area, const NavOffMeshConnection& conn) const override
		{
			return m_bot->GetMovementInterface()->IsAbleToUseOffMeshConnection(conn.GetType(), &conn);
		}

	private:
		BotClass* m_bot;
		float m_maxJumpHeight;
		float m_maxDrop;
		float m_maxGapJump;
		int m_teamIndex;

		void InitBot(BotClass* bot)
		{
			auto movement = bot->GetMovementInterface();

			if (movement->IsAbleToDoubleJump())
			{
				m_maxJumpHeight = movement->GetMaxDoubleJumpHeight();
			}
			else
			{
				m_maxJumpHeight = movement->GetMaxJumpHeight();
			}

			m_maxDrop = movement->GetMaxDropHeight();
			m_maxGapJump = movement->GetMaxGapJumpDistance();
			m_teamIndex = bot->GetCurrentTeamIndex();
		}

		bool IsGroundMovementPossible(const AreaClass* fromArea, const AreaClass* area) const
		{
			float heightDelta = fromArea->ComputeAdjacentConnectionHeightChange(area);

			if (heightDelta > m_maxJumpHeight)
			{
				// too high to climb up
				return false;
			}

			if (heightDelta < -m_maxDrop)
			{
				// too high to drop down
				return false;
			}

			float gaplength = fromArea->ComputeAdjacentConnectionGapDistance(area);

			if (gaplength > m_maxGapJump)
			{
				// gap too large for the bot to jump
				return false;
			}

			return true;
		}
	};

	template <typename AreaClass, typename BotClass>
	class SearchForCover : public IsReachableAreas<AreaClass, BotClass>
	{
	public:
		// Finds cover from the bot's primary threat
		SearchForCover(BotClass* bot, const float MinDistance = 512.0f) :
			IsReachableAreas<AreaClass, BotClass>(bot, 16384.0f)
		{
			CommonInit();
			m_fromPos.Init(0.0f, 0.0f, 0.0f);

			auto threat = bot->GetSensorInterface()->GetPrimaryKnownThreat(ISensor::ONLY_VISIBLE_THREATS);

			if (threat != nullptr)
			{
				if (threat->IsPlayer())
				{
					m_fromPos = threat->GetPlayerInstance()->GetEyeOrigin();
				}
				else
				{
					m_fromPos = UtilHelpers::getWorldSpaceCenter(threat->GetEntity());
				}
			}

			m_minDistanceFromThreat = MinDistance * MinDistance;
		}

		// Finds cover from the given position
		SearchForCover(BotClass* bot, const Vector& pos, const float MinDistance = 512.0f) :
			IsReachableAreas<AreaClass, BotClass>(bot, 16384.0f)
		{
			CommonInit();
			m_fromPos = pos;
			m_minDistanceFromThreat = MinDistance * MinDistance;
		}

		bool ShouldCollect(AreaClass* area) override
		{
			if (IsReachableAreas<AreaClass, BotClass>::ShouldCollect(area))
			{
				if (IsValidCoverArea(area))
				{
					m_coverArea = area;
					IsReachableAreas<AreaClass, BotClass>::EndSearch();
					return true;
				}
			}

			return false;
		}

		// Call this to search for cover, returns the cover area. NULL if none is found
		AreaClass* FindCover()
		{
			if (m_fromPos.IsZero())
			{
				return nullptr;
			}

			IsReachableAreas<AreaClass, BotClass>::Execute();
			return m_coverArea;
		}

	private:
		Vector m_fromPos; // position we are finding cover from
		AreaClass* m_coverArea;
		float m_zOffs1;
		float m_zOffs2;
		float m_minDistanceFromThreat;

		void CommonInit()
		{
			// ladders and elevators are too slow for cover purposes
			IsReachableAreas<AreaClass, BotClass>::SetSearchLadders(false);
			IsReachableAreas<AreaClass, BotClass>::SetSearchElevators(false);

			BotClass* bot = IsReachableAreas<AreaClass, BotClass>::GetBot();

			m_zOffs1 = bot->GetMovementInterface()->GetStandingHullHeight();
			m_zOffs2 = bot->GetMovementInterface()->GetCrouchedHullHeight();
			m_coverArea = nullptr;
		}

		bool IsAreaVisible(AreaClass* area)
		{
			if (area->IsPartiallyVisible(m_fromPos, m_zOffs1, MASK_VISIBLE) || area->IsPartiallyVisible(m_fromPos, m_zOffs2, MASK_VISIBLE))
			{
				return true;
			}

			return false;
		}

		bool IsValidCoverArea(AreaClass* area)
		{
			float rangeFromThreat = m_fromPos.DistToSqr(area->GetCenter());

			if (rangeFromThreat < m_minDistanceFromThreat)
			{
				return false;
			}

			float rangeFromBot = IsReachableAreas<AreaClass, BotClass>::GetBot()->GetRangeToSqr(area->GetCenter());

			// goal here is to filter out areas behind the threat, maybe switch to a dot product
			if (rangeFromThreat < rangeFromBot)
			{
				return false;
			}

			if (IsAreaVisible(area))
			{
				return false;
			}

			return true;
		}
	};

	/**
	 * @brief Utility class for spreading danger around nearby areas.
	 */
	class SpreadDangerToNearbyAreas : public INavAreaCollector<CNavArea>
	{
	public:
		/**
		 * @brief Constructor.
		 * @param start Starting nav area.
		 * @param teamid Team Index.
		 * @param travellimit Max travel to spread danger.
		 * @param danger Danger amount to add.
		 * @param maxdanger Max danger.
		 */
		SpreadDangerToNearbyAreas(CNavArea* start, int teamid, const float travellimit, const float danger, const float maxdanger);

		bool ShouldSearch(CNavArea* area) override;
		bool ShouldCollect(CNavArea* area) override;
		void OnDone() override;

	private:
		float m_danger;
		float m_limit;
		int m_teamid;
	};

	/**
	 * @brief Utility area collector for finding an area to retreat from current known threats
	 */
	class SelectRetreatArea : public INavAreaCollector<CNavArea>
	{
	public:
		enum class RetreatAreaPreference : int
		{
			NEAREST = 0, // Retreat to the nearest available area
			FURTHEST, // Retreat to the furthest available area
			RANDOM, // Retreat to a random available area

			MAX_RETREAT_AREA_TYPES
		};

		/**
		 * @brief Constructor.
		 * @param bot Bot that will be retreating.
		 * @param preference Retreat area selection preference type.
		 * @param minDistFromThreat Areas must be at least this far from enemies to be considered a valid retreat area.
		 * @param maxRetreatDist Maximum distance to search for a retreat area.
		 */
		SelectRetreatArea(CBaseBot* bot, RetreatAreaPreference preference = RetreatAreaPreference::RANDOM, const float minDistFromThreat = 512.0f, const float maxRetreatDist = 8192.0f);


		bool ShouldSearch(CNavArea* area) override;
		bool ShouldCollect(CNavArea* area) override;
		void OnDone() override;

		bool HasFoundRetreatArea() const { return m_retreatArea != nullptr; }
		const CNavArea* GetRetreatToArea() const { return m_retreatArea; }

	private:
		CBaseBot* m_bot;
		float m_mindistance; // minimum distance from threat
		RetreatAreaPreference m_preference;
		CNavArea* m_retreatArea;
	};

	/**
	 * @brief Utility nav area collector for seaching for reachable nav areas with hiding spots.
	 */
	class HidingSpotCollector : public IsReachableAreas<CNavArea, CBaseBot>
	{
	public:
		HidingSpotCollector(CBaseBot* bot, float maxDistance) :
			IsReachableAreas<CNavArea, CBaseBot>(bot, maxDistance)
		{
		}

		bool ShouldSearch(CNavArea* area) override;

		void OnDone() override;
		CNavArea* GetRandomHidingArea() const;

	private:
		std::vector<CNavArea*> m_hidingareas; // areas with hiding spots
	};

	/**
	 * @brief Utility nav area collector for selecting a nav area that isn't cleared of enemies. Useful for patrolling.
	 */
	class SelectReachableUnclearedArea : public IsReachableAreas<CNavArea, CBaseBot>
	{
	public:
		SelectReachableUnclearedArea(CBaseBot* bot);

		bool ShouldSearch(CNavArea* area) override;
		bool ShouldCollect(CNavArea* area) override;

	private:
		int m_teamIndex;
		int m_enemyTeamIndex;
		float m_timeLimit;
	};

	/**
	 * @brief Collects nav areas potentially visible to an observer. May test for field of view, max vision range and line of sight.
	 */
	class PotentiallyVisibleCollector : public INavAreaCollector<CNavArea>
	{
	public:
		// Constructor, 360 vision.
		PotentiallyVisibleCollector(const Vector& eyePos, const float maxVisionRange);
		/**
		 * @brief Constructor with FOV check.
		 * @param eyePos Position to test for visibility from.
		 * @param eyeAngles Eye angles used in FOV checks.
		 * @param maxVisionRange Maximum vision range from eye position.
		 * @param fov Field of view in degrees.
		 */
		PotentiallyVisibleCollector(const Vector& eyePos, const QAngle& eyeAngles, const float maxVisionRange, const float fov);
		/**
		 * @brief Constructor with FOV check.
		 * @param eyePos Position to test for visibility from.
		 * @param eyeDir Direction vector the eyes are facing
		 * @param maxVisionRange Maximum vision range from eye position.
		 * @param fov Field of view in degrees.
		 */
		PotentiallyVisibleCollector(const Vector& eyePos, const Vector& eyeDir, const float maxVisionRange, const float fov);

		bool ShouldSearch(CNavArea* area) override;
		bool ShouldCollect(CNavArea* area) override;

		/**
		 * @brief Sets if Line of Sight should be ignored.
		 * If enabled (true), don't do LOS test and collect areas behing onlys, only testing for distance and field of view.
		 * @param state State to set.
		 */
		void SetIgnoreLOS(bool state) { m_ignoreLOS = state; }
		bool IsIgnoringLOS() const { return m_ignoreLOS; }

	private:
		Vector m_eyePos;
		Vector m_forward;
		float m_halfcos;
		float m_maxVisionRange;
		bool m_ignoreLOS;

		bool UseFOV() const { return m_halfcos > -5.0f; }
		bool CheckRange() const { return m_maxVisionRange > 0.0f; }
		bool IsAreaVisible(CNavArea* area) const;
		void Init();
	};
}

namespace botsharedutils::weapons
{
	/**
	 * @brief Gets the max attack range for the current weapon. Determines if the bot used primary or secondary attack last.
	 * @param bot Bot to get the weapon from.
	 * @return Weapon's maximum attack range. Returns a large negative value on failure.
	 */
	float GetMaxAttackRangeForCurrentlyHeldWeapon(CBaseBot* bot);

	template <typename Bot, typename Nav>
	class WeaponPickupSelector : public UtilHelpers::IGenericFilter<CBaseEntity*>
	{
	public:
		WeaponPickupSelector(Bot* bot, const float searchRange, const char* pattern) :
			m_bot(bot), m_reachable(bot, searchRange)
		{
			m_patterns.emplace_back(pattern);
			m_teamIndex = m_bot->GetCurrentTeamIndex();
			m_candidates.reserve(64);
		}

		// Call this function to run the search, returns NULL if no weapon is found
		CBaseEntity* SelectWeapon()
		{
			if (!m_bot->GetInventoryInterface()->CanPickupAnyWeapons())
			{
				// skip the search
				return nullptr;
			}

			m_reachable.Execute();

			for (std::string& pattern : m_patterns)
			{
				UtilHelpers::ForEachEntityOfClassname(pattern.c_str(), *this);
			}

			if (m_candidates.empty())
			{
				return nullptr;
			}

			if (m_candidates.size() == 1)
			{
				return m_candidates.front();
			}

			// Use a random weapon, we don't know if the weapon spawns in the map are static or random
			// Always rushing to the best weapon may make the bots looks like they have cheats (they kinda do)
			// Also makes gameplay a bit more randomized
			return m_candidates.at(CBaseBot::s_botrng.GetRandomInt<std::size_t>(0U, m_candidates.size() - 1U));
		}

		virtual bool CanPickupWeapon(CBaseEntity* weapon, Nav* area) const
		{
			if (area == nullptr)
			{
				return false;
			}

			if (!IsAreaReachable(area))
			{
				return false;
			}

			if (!m_bot->GetInventoryInterface()->CanPickupWeapon(weapon))
			{
				return false;
			}

			if (m_bot->GetMovementInterface()->IsEntityInIgnoreList(weapon))
			{
				return false;
			}

			if (m_bot->GetBehaviorInterface()->ShouldPickup(m_bot, weapon) == QueryAnswerType::ANSWER_NO)
			{
				return false;
			}

			return true;
		}

		bool operator()(int index, edict_t* edict, CBaseEntity* entity)
		{
			if (this->IsSelected(entity))
			{
				m_candidates.emplace_back(entity);
			}

			return true;
		}

		bool IsAreaReachable(Nav* area) const { return m_reachable.IsReachable(area); }

		Bot* GetBot() const { return m_bot; }

	private:
		Bot* m_bot;
		int m_teamIndex;
		botsharedutils::IsReachableAreas<Nav, Bot> m_reachable;
		std::vector<CBaseEntity*> m_candidates; // list of valid weapons for pickup
		std::vector<std::string> m_patterns;

		bool IsSelected(CBaseEntity* object) override
		{
			// avoid having all bots go to the same weapon
			if (m_bot->GetSharedMemoryInterface()->WasItemRecentlyPickedUp(object))
			{
				return false;
			}

			CNavArea* area = TheNavMesh->GetNearestNavArea(UtilHelpers::getEntityOrigin(object), 256.0f, false, true, m_teamIndex);
			
			if (CanPickupWeapon(object, static_cast<Nav*>(area)))
			{
				return true;
			}

			return false;
		}
	};
}

namespace botsharedutils::aiming
{
	/**
	 * @brief Basic select between head, center and abs origin for aiming.
	 * @param bot Bot that will aim at this target.
	 * @param target Target to aim.
	 */
	void SelectDesiredAimSpotForTarget(CBaseBot* bot, CBaseEntity* target);
}

namespace botsharedutils::waypoints
{
	/**
	 * @brief Gets a random waypoint with the "roam" flag.
	 * @param bot Bot that will be using this waypoint.
	 * @param maxRange Maximum range between the bot and the waypoint. Negative for no limit.
	 * @return Random waypoint or NULL if none found.
	 */
	CWaypoint* GetRandomRoamWaypoint(CBaseBot* bot, const float maxRange = -1.0f);
	/**
	 * @brief Gets a random waypoint with the "defend" flag.
	 * @param bot Bot that will be using this waypoint.
	 * @param defendSpot Position the bot will defend, used in range calculations. If NULL, the bot position is used instead.
	 * @param maxRange Maximum range between the bot and the waypoint. Negative for no limit.
	 * @return Random waypoint or NULL if none found.
	 */
	CWaypoint* GetRandomDefendWaypoint(CBaseBot* bot, const Vector* defendSpot, const float maxRange = -1.0f);
	/**
	 * @brief Gets a random waypoint with the "sniper" flag.
	 * @param bot Bot that will be using this waypoint.
	 * @param defendSpot Position the bot will overwatch, used in range calculations. If NULL, the bot position is used instead.
	 * @param maxRange Maximum range between the bot and the waypoint. Negative for no limit.
	 * @return Random waypoint or NULL if none found.
	 */
	CWaypoint* GetRandomSniperWaypoint(CBaseBot* bot, const Vector* defendSpot, const float maxRange = -1.0f);
}

/**
 * @brief Threat selection
 */
namespace botsharedutils::threat
{
	const CKnownEntity* DefaultThreatSelection(CBaseBot* bot, const CKnownEntity* first, const CKnownEntity* second);
	const CKnownEntity* SelectNearestThreat(CBaseBot* bot, const CKnownEntity* first, const CKnownEntity* second);
	bool IsImmediateThreat(CBaseBot* bot, const CKnownEntity* threat);
}

namespace botsharedutils::search
{
	float GetDefaultMaxItemSearchDistance();

	// Entity pointer, path finding cost
	using EntitySearchData = std::pair<CBaseEntity*, float>;
	using SearchData = std::vector<EntitySearchData>;
	using SearchPatterns = std::vector<std::string>;

	/**
	 * @brief Utility class for searching and collecting reachable entities.
	 * 
	 * This does a breadth-first search.
	 * @tparam BotClass Bot class.
	 * @tparam NavClass Nav area class.
	 */
	template <typename BotClass, typename NavClass>
	class SearchReachableEntities
	{
	public:
		using Collector = botsharedutils::IsReachableAreas<NavClass, BotClass>;

		SearchReachableEntities(BotClass* bot, const float maxdist = -1.0f) :
			m_position(0.0f, 0.0f, 0.0f), m_checklos(false), m_checkground(true), m_checkcanpickup(true)
		{
			m_bot = bot;
			m_area = nullptr;

			if (maxdist <= 0.0f)
			{
				m_maxdist = GetDefaultMaxItemSearchDistance();
			}
			else
			{
				m_maxdist = maxdist;
			}
		}

		SearchReachableEntities(BotClass* bot, SearchPatterns&& patterns, const float maxdist = -1.0f) :
			m_patterns(patterns), m_position(0.0f, 0.0f, 0.0f), m_checklos(false), m_checkground(true), m_checkcanpickup(true)
		{
			m_bot = bot;
			m_area = nullptr;

			if (maxdist <= 0.0f)
			{
				m_maxdist = GetDefaultMaxItemSearchDistance();
			}
			else
			{
				m_maxdist = maxdist;
			}
		}

		virtual ~SearchReachableEntities() = default;

		// Adds an entity classname pattern to search. Example: item_healthkit, item_armor*
		void AddSearchPattern(const char* pattern) { m_patterns.emplace_back(pattern); }
		void AssignCollector(Collector* collector) { m_collector.reset(collector); }

		BotClass* GetBot() const { return m_bot; }
		void SetMaximumSearchDistance(float maxdist) { m_maxdist = maxdist; }
		float GetMaximumSearchDistance() const { return m_maxdist; }
		// Vector of search results containing reachable entities and the travel cost to reach it
		const SearchData& GetSearchResult() const { return m_data; }
		// True if the result vector is empty
		bool IsResultEmpty() const { return m_data.empty(); }
		// Returns a random entity.
		CBaseEntity* SelectRandomResult() const
		{
			if (IsResultEmpty()) { return nullptr; }

			if (m_data.size() == 1U) { return m_data[0].first; }

			const std::size_t index = randomgen->GetRandomInt<std::size_t>(0U, m_data.size() - 1U);
			return m_data[index].first;
		}
		// Returns the entity with the smallest travel cost.
		CBaseEntity* SelectNearest() const
		{
			if (IsResultEmpty()) { return nullptr; }

			CBaseEntity* ret = nullptr;
			float cost = std::numeric_limits<float>::max();
			
			for (auto& result : m_data)
			{
				if (result.second < cost)
				{
					cost = result.second;
					ret = result.first;
				}
			}

			return ret;
		}
		// Returns the entity with the largest travel cost.
		CBaseEntity* SelectFarthest() const
		{
			if (IsResultEmpty()) { return nullptr; }

			CBaseEntity* ret = nullptr;
			float cost = std::numeric_limits<float>::lowest();

			for (auto& result : m_data)
			{
				if (result.second > cost)
				{
					cost = result.second;
					ret = result.first;
				}
			}

			return ret;
		}
		// sets if GetNearestNavArea should check for LOS
		void SetCheckLOS(bool state) { m_checklos = state; }
		// sets if GetNearestNavArea should check for ground
		void SetCheckGround(bool state) { m_checkground = state; }
		// sets if ShouldPickup query should be used.
		void SetCheckCanPickup(bool state) { m_checkcanpickup = state; }
		// Returns true if the ShouldPickup query should be used.
		bool GetCheckCanPickup() const { return m_checkcanpickup; }
		// Call this to run the search
		void DoSearch()
		{
			if (!m_collector)
			{
				m_collector = std::make_unique<Collector>(m_bot, GetMaximumSearchDistance());
			}
			
			m_collector->Execute();

			for (const std::string& pattern : m_patterns)
			{
				UtilHelpers::ForEachEntityOfClassname(pattern.c_str(), *this);
			}
		}

		bool operator()(int index, edict_t* edict, CBaseEntity* entity)
		{
			if (entity && IsSelected(entity))
			{
				float cost = -1.0f;

				if (m_collector->IsReachable(GetEntityNavArea(), &cost))
				{
					m_data.emplace_back(entity, cost);
				}
			}

			return true;
		}

	protected:
		virtual Vector GetEntityPosition(CBaseEntity* entity) const
		{
			return UtilHelpers::getWorldSpaceCenter(entity);
		}

		virtual bool IsSelected(CBaseEntity* entity)
		{
			m_position = GetEntityPosition(entity);
			m_area = static_cast<NavClass*>(TheNavMesh->GetNearestNavArea(m_position, CPath::PATH_GOAL_MAX_DISTANCE_TO_AREA * 1.5f, m_checklos, m_checkground, m_bot->GetCurrentTeamIndex()));

			if (IsEntityValid(entity, m_area) && IsPossible(entity, m_bot, m_area))
			{
				return true;
			}

			return false;
		}

		// checks if the entity is valid
		virtual bool IsEntityValid(CBaseEntity* entity, NavClass* area)
		{
			if (!area)
			{
				return false;
			}
			
			// ignore invisible entities, these generally cannot be picked up.
			if (!modhelpers->IsEntityVisible(entity))
			{
				return false;
			}

			return true;
		}

		// checks if it's possible for the given bot
		virtual bool IsPossible(CBaseEntity* entity, BotClass* bot, NavClass* area)
		{
			if (!bot->GetMovementInterface()->IsAreaTraversable(static_cast<CNavArea*>(area)))
			{
				return false;
			}

			// Bot already tried to pickup this item and failed to reach it.
			if (bot->GetMovementInterface()->IsEntityInIgnoreList(entity))
			{
				return false;
			}

			// check game/mod specific pick up restrictions
			if (!modhelpers->CanPlayerPickUpItem(entity, bot->GetEntity()))
			{
				return false;
			}

			if (GetCheckCanPickup())
			{
				if (bot->GetBehaviorInterface()->ShouldPickup(static_cast<CBaseBot*>(bot), entity) == ANSWER_NO)
				{
					return false;
				}
			}

			return true;
		}

		NavClass* GetEntityNavArea() const { return m_area; }
		const Vector& GetEntityPosition() const { return m_position; }
		void SetEntityNavArea(NavClass* area) { m_area = area; }
		void SetEntityPosition(const Vector& vec) { m_position = vec; }

	private:
		BotClass* m_bot;
		SearchData m_data;
		SearchPatterns m_patterns;
		float m_maxdist;
		NavClass* m_area;
		Vector m_position;
		std::unique_ptr<Collector> m_collector;
		bool m_checklos;
		bool m_checkground;
		bool m_checkcanpickup;
	};

	class MarkVisibleAreasAsCleared : public IsReachableAreas<CNavArea, CBaseBot>
	{
	public:
		MarkVisibleAreasAsCleared(CBaseBot* bot);
		bool ShouldSearch(CNavArea* area) override;
		void OnDone() override;

		// for CNavArea::ForEachConnectedArea
		void operator()(CNavArea* connectedArea, NavTraverseType how);

	private:
		bool m_hasVisibleNeighbor;
		std::unordered_set<unsigned int> m_visibleAreas;
		ISensor* m_sensor;
	};
}

#endif // !__NAVBOT_BASE_BOT_SHARED_UTILS_H_
