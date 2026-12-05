#ifndef NAVBOT_SDKPORTS_TRACES_H_
#define NAVBOT_SDKPORTS_TRACES_H_

#include <vector>
#include <functional>
#include <eiface.h>
#include <IEngineTrace.h>

class CBaseEntity;
struct edict_t;

namespace trace
{
	// Converts an IHandleEntity* to CBaseEntity*
	const CBaseEntity* EntityFromEntityHandle(const IHandleEntity* pConstHandleEntity);
	// Converts an IHandleEntity* to CBaseEntity*
	CBaseEntity* EntityFromEntityHandle(IHandleEntity* pHandleEntity);
	// Converts an IHandleEntity* to CBaseEntity*, edict_t* and entity index
	void ExtractHandleEntity(IHandleEntity* pHandleEntity, CBaseEntity** outEntity, edict_t** outEdict, int& entity);

	class CTraceFilterSimple : public CTraceFilter
	{
	public:
		CTraceFilterSimple()
		{
			m_passEntity = nullptr;
			m_collisiongroup = 0;
			m_extraHitFunc = nullptr;
		}

		CTraceFilterSimple(CBaseEntity* pass, int collisiongroup)
		{
			m_passEntity = pass;
			m_collisiongroup = collisiongroup;
			m_extraHitFunc = nullptr;
		}

		CTraceFilterSimple(int collisiongroup, CBaseEntity* pass)
		{
			m_passEntity = pass;
			m_collisiongroup = collisiongroup;
			m_extraHitFunc = nullptr;
		}

		template <typename F>
		CTraceFilterSimple(CBaseEntity* pass, int collisiongroup, F extrafunc)
		{
			m_passEntity = pass;
			m_collisiongroup = collisiongroup;
			m_extraHitFunc = extrafunc;
		}

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;

		void SetCollisionGroup(int group) { m_collisiongroup = group; }
		void SetPassEntity(CBaseEntity* ent) { m_passEntity = ent; }

		/**
		 * @brief Sets an additional function to be called to determine if the trace should hit an entity.
		 * @tparam F bool (IHandleEntity* pHandleEntity, int contentsMask) function
		 * @param func Function to call.
		 */
		template <typename F>
		void SetExtraFunc(F func)
		{
			m_extraHitFunc = func;
		}

		void ClearExtraFunc() { m_extraHitFunc = nullptr; }

		int GetCollisionGroup() const { return m_collisiongroup; }
		CBaseEntity* GetPassEntity() const { return m_passEntity; }

	private:
		CBaseEntity* m_passEntity;
		std::function<bool(IHandleEntity* pHandleEntity, int contentsMask)> m_extraHitFunc;
		int m_collisiongroup;
	};

	class CTraceFilterOnlyNPCsAndPlayer : public CTraceFilterSimple
	{
	public:
		CTraceFilterOnlyNPCsAndPlayer() :
			CTraceFilterSimple(nullptr, COLLISION_GROUP_NONE)
		{
		}

		CTraceFilterOnlyNPCsAndPlayer(CBaseEntity* pPass, int collisionGroup) :
			CTraceFilterSimple(pPass, collisionGroup)
		{
		}

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;
	};

	class CTraceFilterPlayersOnly : public CTraceFilterSimple
	{
	public:
		CTraceFilterPlayersOnly(CBaseEntity* passent = nullptr) :
			CTraceFilterSimple(COLLISION_GROUP_NONE, passent)
		{
			m_team = -1;
		}

		CTraceFilterPlayersOnly(int team, CBaseEntity* passent) :
			CTraceFilterSimple(COLLISION_GROUP_NONE, passent)
		{
			m_team = team;
		}

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;

		TraceType_t	GetTraceType() const override
		{
			return TRACE_ENTITIES_ONLY;
		}

	private:
		int m_team;
	};

	class CTraceFilterNoNPCsOrPlayers : public CTraceFilterSimple
	{
	public:
		CTraceFilterNoNPCsOrPlayers(CBaseEntity* ignore = nullptr, int collisiongroup = COLLISION_GROUP_NONE) :
			CTraceFilterSimple(collisiongroup, ignore)
		{
		}

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;

	private:
	};

	/**
	 * @brief Trace filter that supports ignoring multiple entities stored on an std::vector
	 */
	class CTraceFilterIgnoreVector : public CTraceFilterSimple
	{
	public:
		CTraceFilterIgnoreVector() :
			CTraceFilterSimple(nullptr, COLLISION_GROUP_NONE)
		{
		}

		CTraceFilterIgnoreVector(std::vector<CBaseEntity*>&& ignoreVec) :
			CTraceFilterSimple(nullptr, COLLISION_GROUP_NONE)
		{
			m_ignoreList = ignoreVec;
		}

		void AddEntityToIgnore(CBaseEntity* ignore)
		{
			for (auto ent : m_ignoreList)
			{
				if (ent == ignore)
				{
					return;
				}
			}

			m_ignoreList.push_back(ignore);
		}

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;

	private:
		std::vector<CBaseEntity*> m_ignoreList;
	};

	/**
	 * @brief Trace filter that chains two filters together. Both must return true to hit the entity.
	 */
	class CTraceFilterChain : public CTraceFilter
	{
	public:
		// Both filters must be passed!
		CTraceFilterChain(ITraceFilter* filter1, ITraceFilter* filter2)
		{
			m_pFilter1 = filter1;
			m_pFilter2 = filter2;
		}

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override
		{
			bool result1 = m_pFilter1->ShouldHitEntity(pHandleEntity, contentsMask);
			bool result2 = m_pFilter2->ShouldHitEntity(pHandleEntity, contentsMask);
			return result1 && result2;
		}

	private:
		ITraceFilter* m_pFilter1;
		ITraceFilter* m_pFilter2;
	};

	/**
	 * @brief A trace filter that doesn't collide with any entity that derives from CBaseCombatCharacter
	 */
	class CTraceFilterIgnoreCombatChars : public CTraceFilterSimple
	{
	public:
		CTraceFilterIgnoreCombatChars() :
			CTraceFilterSimple(nullptr, COLLISION_GROUP_NONE)
		{
		}
		CTraceFilterIgnoreCombatChars(CBaseEntity* passEntity, int collisionGroup) :
			CTraceFilterSimple(passEntity, collisionGroup)
		{
		}

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;
	};

	class CTraceFilterTeam : public CTraceFilterSimple
	{
	public:
		/**
		 * @brief Constructor.
		 * @param teamNum Team to filter.
		 * @param hit If true, the filter will hit entities of the given team, else it will pass and hit entities of other teams.
		 * @param entity Optional entity to pass.
		 * @param collisiongroup Optional collision group. COLLISION_GROUP_NONE is the default.
		 */
		CTraceFilterTeam(int teamNum, bool hit, CBaseEntity* entity = nullptr, int collisiongroup = COLLISION_GROUP_NONE) :
			CTraceFilterSimple(entity, collisiongroup), m_teamNum(teamNum), m_isHit(hit)
		{
		}

		static constexpr bool HIT_THIS_TEAM = true; // for the constructor bool param, trace will be solid for the given team.
		static constexpr bool HIT_OTHER_TEAMS = false; // for the constructor bool param, trace will be solid for other teams.

		bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override;

	private:
		int m_teamNum;
		bool m_isHit;
	};

	inline void line(const Vector& start, const Vector& end, unsigned int mask, trace_t& result)
	{
		Ray_t ray;
		ray.Init(start, end);
		CTraceFilterSimple filter;
		enginetrace->TraceRay(ray, mask, &filter, &result);
	}

	inline void line(const Vector& start, const Vector& end, unsigned int mask, CBaseEntity* ignore, int collisiongroup, trace_t& result)
	{
		Ray_t ray;
		ray.Init(start, end);
		CTraceFilterSimple filter(collisiongroup, ignore);
		enginetrace->TraceRay(ray, mask, &filter, &result);
	}

	inline void line(const Vector& start, const Vector& end, unsigned int mask, ITraceFilter* filter, trace_t& result)
	{
		Ray_t ray;
		ray.Init(start, end);
		enginetrace->TraceRay(ray, mask, filter, &result);
	}

	inline void hull(const Vector& start, const Vector& end, const Vector& mins, const Vector& maxs, unsigned int mask, CBaseEntity* ignore, int collisiongroup, trace_t& result)
	{
		Ray_t ray;
		ray.Init(start, end, mins, maxs);
		CTraceFilterSimple filter(collisiongroup, ignore);
		enginetrace->TraceRay(ray, mask, &filter, &result);
	}

	inline void hull(const Vector& start, const Vector& end, const Vector& mins, const Vector& maxs, unsigned int mask, ITraceFilter* filter, trace_t& result)
	{
		Ray_t ray;
		ray.Init(start, end, mins, maxs);
		enginetrace->TraceRay(ray, mask, filter, &result);
	}

	inline void ray(const Ray_t& ray, unsigned int mask, ITraceFilter* filter, trace_t& result)
	{
		enginetrace->TraceRay(ray, mask, filter, &result);
	}

	inline int pointcontents(const Vector& point)
	{
		return enginetrace->GetPointContents(point);
	}
	/**
	 * @brief Checks via engine trace if the given point is in water.
	 * @param point Position to test for water.
	 * @return True if underwater, false otherwise.
	 */
	inline bool isinwater(const Vector& point)
	{
		return (pointcontents(point) & MASK_WATER) != 0;
	}

	/**
	 * @brief Checks if a specific point is within this entity's zone
	 * @param collideable Entity collideable
	 * @param point Point to check
	 * @none See: https://github.com/ValveSoftware/source-sdk-2013/blob/0d8dceea4310fde5706b3ce1c70609d72a38efdf/mp/src/game/server/triggers.cpp#L310-L318
	 * @hint Can be used to check if a point is inside a brush entity.
	 * @return true if the given point is inside the entity's collision, false otherwise
	 */
	inline bool pointwithin(ICollideable* collideable, const Vector& point)
	{
		Ray_t ray;
		ray.Init(point, point);
		trace_t result;
		enginetrace->ClipRayToCollideable(ray, MASK_ALL, collideable, &result);
		return result.startsolid;
	}

	inline bool pointwithin(edict_t* edict, const Vector& point)
	{
		ICollideable* collideable = edict->GetCollideable();

		if (collideable == nullptr)
		{
			return false;
		}

		Ray_t ray;
		ray.Init(point, point);
		trace_t result;
		enginetrace->ClipRayToCollideable(ray, MASK_ALL, collideable, &result);
		return result.startsolid;
	}

	inline bool pointwithin(CBaseEntity* entity, const Vector& point)
	{
		ICollideable* collideable = reinterpret_cast<IServerEntity*>(entity)->GetCollideable();

		if (collideable == nullptr)
		{
			return false;
		}

		Ray_t ray;
		ray.Init(point, point);
		trace_t result;
		enginetrace->ClipRayToCollideable(ray, MASK_ALL, collideable, &result);
		return result.startsolid;
	}

	inline bool pointwithin(IHandleEntity* entity, const Vector& point)
	{
		Ray_t ray;
		ray.Init(point, point);
		trace_t result;
		enginetrace->ClipRayToEntity(ray, MASK_ALL, entity, &result);
		return result.startsolid;
	}

	inline void pointwithin(ICollideable* collideable, const Vector& point, unsigned int mask, trace_t& result)
	{
		Ray_t ray;
		ray.Init(point, point);
		enginetrace->ClipRayToCollideable(ray, mask, collideable, &result);
	}

	inline void pointwithin(IHandleEntity* entity, const Vector& point, unsigned int mask, trace_t& result)
	{
		Ray_t ray;
		ray.Init(point, point);
		enginetrace->ClipRayToEntity(ray, mask, entity, &result);
	}

	inline bool pointoutisdeworld(const Vector& point)
	{
		return enginetrace->PointOutsideWorld(point);
	}

	inline ICollideable* entitytocollideable(IHandleEntity* entity)
	{
		return enginetrace->GetCollideable(entity);
	}

	// Given a point, trace downwards to find a solid ground (line)
	inline Vector getground(const Vector& point)
	{
		Vector end = point;
		end.z -= 16384.0f;
		CTraceFilterWorldAndPropsOnly filter;
		Ray_t ray;
		ray.Init(point, end);
		trace_t tr;
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &tr);
		return tr.endpos;
	}

	// Given a point, trace downwards to find a solid ground (hull)
	inline Vector getground(const Vector& point, const Vector& mins, const Vector& maxs)
	{
		Vector end = point;
		end.z -= 16384.0f;
		CTraceFilterWorldAndPropsOnly filter;
		Ray_t ray;
		ray.Init(point, end, mins, maxs);
		trace_t tr;
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &tr);
		return tr.endpos;
	}
	/**
	 * @brief Given a point, trace downwards to find a solid ground (line).
	 * @param point Trace start position.
	 * @param tr Trace result.
	 */
	inline void toground(const Vector& point, trace_t& tr)
	{
		Vector end(point);
		end.z -= 16384.0f;
		CTraceFilterWorldAndPropsOnly filter;
		Ray_t ray;
		ray.Init(point, end);
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &tr);
	}
	/**
	 * @brief Given a point, trace downwards to find a solid ground (line)
	 * @param point Trace start position.
	 * @param mask Trace mask.
	 * @param filter Trace filter.
	 * @param tr Trace result.
	 */
	inline void toground(const Vector& point, unsigned int mask, ITraceFilter* filter, trace_t& tr)
	{
		Vector end(point);
		end.z -= 16384.0f;
		Ray_t ray;
		ray.Init(point, end);
		enginetrace->TraceRay(ray, mask, filter, &tr);
	}
	/**
	 * @brief Given a point, trace upwards to find a solid ceiling (line)
	 * @param point Trace start position.
	 * @param mask Trace mask.
	 * @param filter Trace filter.
	 * @param tr Trace result.
	 */
	inline void toceiling(const Vector& point, unsigned int mask, ITraceFilter* filter, trace_t& tr)
	{
		Vector end(point);
		end.z += 16384.0f;
		Ray_t ray;
		ray.Init(point, end);
		enginetrace->TraceRay(ray, mask, filter, &tr);
	}

	/**
	 * @brief Gets the ground surface normal.
	 * @param point Point to trace downwards to get the ground from.
	 * @param normal Vector to store the normal result at.
	 * @return true if the trace hit something (ground was found). false otherwise.
	 */
	inline bool getgroundnormal(const Vector& point, Vector& normal)
	{
		Vector end = point;
		end.z -= 16384.0f;
		CTraceFilterWorldAndPropsOnly filter;
		Ray_t ray;
		ray.Init(point, end);
		trace_t tr;
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &tr);
		normal = tr.plane.normal;
		return tr.fraction < 1.0f;
	}

	/**
	 * @brief Given a point, returns the water surface.
	 * @param point Point to get the surface from.
	 * @return Water surface position.
	 */
	Vector getwatersurface(const Vector& point);
	/**
	 * @brief Utility function that checks if a given trace result is clear (did not collide with anything) to a given entity.
	 * @param entity Entity being tested, collisions with this entity are ignored.
	 * @param tr Trace result.
	 * @return true if the trace is clear, false otherwise.
	 */
	inline bool iscleartoentity(CBaseEntity* entity, const trace_t& tr)
	{
		if (!tr.DidHit() || tr.m_pEnt == entity)
		{
			return true;
		}

		return false;
	}
}

#endif // !NAVBOT_SDKPORTS_TRACES_H_


