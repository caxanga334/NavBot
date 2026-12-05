#include NAVBOT_PCH_FILE
#include <sdkports/sdk_traces.h>
#include <mods/modhelpers.h>
#include "nav.h"
#include "nav_scripting.h"

// undef some stuff from mathlib that causes issues when using STL

#undef min
#undef max
#undef clamp

void navscripting::EntityLink::Save(std::fstream& filestream, uint32_t version)
{
	bool hasentity = !m_classname.empty();
	filestream.write(reinterpret_cast<char*>(&hasentity), sizeof(bool));

	if (hasentity)
	{
		std::uint64_t strlength = static_cast<uint64_t>(m_classname.size()) + 1U;
		filestream.write(reinterpret_cast<char*>(&strlength), sizeof(std::uint64_t));
		filestream.write(m_classname.c_str(), strlength);
		filestream.write(reinterpret_cast<char*>(&m_position), sizeof(Vector));

		bool hastargetname = !m_targetname.empty();
		filestream.write(reinterpret_cast<char*>(&hastargetname), sizeof(bool));
		
		if (hastargetname)
		{
			strlength = static_cast<uint64_t>(m_targetname.size()) + 1U;
			filestream.write(reinterpret_cast<char*>(&strlength), sizeof(std::uint64_t));
			filestream.write(m_targetname.c_str(), strlength);
		}
	}
}

void navscripting::EntityLink::Load(std::fstream& filestream, uint32_t version)
{
	bool hasentity = false;
	filestream.read(reinterpret_cast<char*>(&hasentity), sizeof(bool));

	if (hasentity)
	{
		std::uint64_t strlength = 0;
		filestream.read(reinterpret_cast<char*>(&strlength), sizeof(std::uint64_t));
		std::unique_ptr<char[]> classname = std::make_unique<char[]>(strlength + 2U);
		filestream.read(classname.get(), strlength);
		filestream.read(reinterpret_cast<char*>(&m_position), sizeof(Vector));
		m_classname.assign(classname.get());

		bool hastargetname = false;
		filestream.read(reinterpret_cast<char*>(&hastargetname), sizeof(bool));

		if (hastargetname)
		{
			strlength = 0;
			filestream.read(reinterpret_cast<char*>(&strlength), sizeof(std::uint64_t));
			std::unique_ptr<char[]> targetname = std::make_unique<char[]>(strlength + 2U);
			filestream.read(targetname.get(), strlength);
			m_targetname.assign(targetname.get());
		}
	}
}

void navscripting::EntityLink::PostLoad()
{
}

void navscripting::EntityLink::DebugDraw() const
{
	if (m_hEntity.IsValid())
	{
		CBaseEntity* pEnt = m_hEntity.Get();

		if (pEnt)
		{
			NDebugOverlay::EntityBounds(pEnt, 0, 255, 255, 128, NDEBUG_PERSIST_FOR_ONE_TICK);
		}
	}
}

void navscripting::EntityLink::LinkToEntity(CBaseEntity* entity)
{
	if (!entity)
	{
		m_hEntity = nullptr;
		m_classname.clear();
		m_targetname.clear();
		m_position.Init(0.0f, 0.0f, 0.0f);
		return;
	}

	m_hEntity = entity;
	const char* classname = entityprops::GetEntityClassname(entity);
	
	if (classname && classname[0] != '\0')
	{
		m_classname.assign(classname);
	}
	else
	{
		int ref = gamehelpers->EntityToBCompatRef(entity);
		smutils->LogError(myself, "navscripting::EntityLink::LinkToEntity -- Failed to get classname for entity #%i\n", ref);
	}

	const char* targetname = entityprops::GetEntityTargetname(entity);

	if (targetname && targetname[0] != '\0')
	{
		m_targetname.assign(targetname);
	}
	else
	{
		m_targetname.clear();
	}

	m_position = UtilHelpers::getWorldSpaceCenter(entity);
}

void navscripting::EntityLink::FindLinkedEntity()
{
	m_hEntity.Term();

	if (m_classname.empty())
	{
		return;
	}

	if (!m_targetname.empty())
	{
		CBaseEntity* entity = UtilHelpers::GetNearestNamedEntityOfClassname(m_position, m_classname.c_str(), m_targetname.c_str());

		if (entity)
		{
			SetActiveEntity(entity);
		}
		else
		{
			smutils->LogError(myself, "Nav Mesh: Could not find named entity! (classname: %s - targetname: %s)", m_classname.c_str(), m_targetname.c_str());
		}

		return;
	}

	// targetname not set, only search via classname
	CBaseEntity* entity = UtilHelpers::GetNearestEntityOfClassname(m_position, m_classname.c_str());

	if (entity)
	{
		SetActiveEntity(entity);
	}

	if (!m_hEntity.IsValid() && !m_classname.empty())
	{
		smutils->LogError(myself, "Nav: Entity Link failed to find entity! classname: \"%s\" targetname \"%s\"", m_classname.c_str(), m_targetname.c_str());
	}
}

const char* navscripting::ToggleCondition::TCTypeToString(navscripting::ToggleCondition::TCTypes type)
{
	using namespace std::literals::string_view_literals;

	constexpr std::array names = {
		"TYPE_NOT_SET"sv,
		"TYPE_ENTITY_EXISTS"sv,
		"TYPE_ENTITY_ALIVE"sv,
		"TYPE_ENTITY_ENABLED"sv,
		"TYPE_ENTITY_LOCKED"sv,
		"TYPE_ENTITY_TEAM"sv,
		"TYPE_ENTITY_TOGGLE_STATE"sv,
		"TYPE_ENTITY_DISTANCE"sv,
		"TYPE_ENTITY_VISIBLE"sv,
		"TYPE_TRACEHULL_SOLIDWORLD"sv,
		"TYPE_BASETOGGLE_POSITION"sv,
		"TYPE_PROPDOOR_STATE"sv,
		"TYPE_DOOR_OPEN"sv,
	};

	static_assert(names.size() == static_cast<std::size_t>(navscripting::ToggleCondition::TCTypes::MAX_TOGGLE_TYPES), "Toggle Type name array and enum size mismatch!");

	return names[static_cast<std::size_t>(type)].data();
}

void navscripting::ToggleCondition::Save(std::fstream& filestream, uint32_t version)
{
	m_targetEnt.Save(filestream, version);
	filestream.write(reinterpret_cast<char*>(&m_toggle_type), sizeof(TCTypes));
	filestream.write(reinterpret_cast<char*>(&m_iData), sizeof(int));
	filestream.write(reinterpret_cast<char*>(&m_flData), sizeof(float));
	filestream.write(reinterpret_cast<char*>(&m_vecData), sizeof(Vector));
	filestream.write(reinterpret_cast<char*>(&m_inverted), sizeof(bool));
}

void navscripting::ToggleCondition::Load(std::fstream& filestream, uint32_t version)
{
	m_targetEnt.Load(filestream, version);
	filestream.read(reinterpret_cast<char*>(&m_toggle_type), sizeof(TCTypes));
	filestream.read(reinterpret_cast<char*>(&m_iData), sizeof(int));
	filestream.read(reinterpret_cast<char*>(&m_flData), sizeof(float));
	filestream.read(reinterpret_cast<char*>(&m_vecData), sizeof(Vector));
	filestream.read(reinterpret_cast<char*>(&m_inverted), sizeof(bool));
}

void navscripting::ToggleCondition::PostLoad()
{
	m_targetEnt.PostLoad();
}

bool navscripting::ToggleCondition::RunTestCondition() const
{
	bool result = false;

	switch (m_toggle_type)
	{
	case navscripting::ToggleCondition::TYPE_NOT_SET:
		return true;
	case navscripting::ToggleCondition::TYPE_ENTITY_EXISTS:
		result = TestCondition_EntityExists();
		break;
	case navscripting::ToggleCondition::TYPE_ENTITY_ALIVE:
		result = TestCondition_EntityAlive();
		break;
	case navscripting::ToggleCondition::TYPE_ENTITY_ENABLED:
		result = TestCondition_EntityEnabled();
		break;
	case navscripting::ToggleCondition::TYPE_ENTITY_LOCKED:
		result = TestCondition_EntityLocked();
		break;
	case navscripting::ToggleCondition::TYPE_ENTITY_TEAM:
		result = TestCondition_EntityTeam();
		break;
	case navscripting::ToggleCondition::TYPE_ENTITY_TOGGLE_STATE:
		result = TestCondition_EntityToggleState();
		break;
	case navscripting::ToggleCondition::TYPE_ENTITY_DISTANCE:
		result = TestCondition_EntityDistance();
		break;
	case navscripting::ToggleCondition::TYPE_ENTITY_VISIBLE:
		result = TestCondition_EntityVisible();
		break;
	case navscripting::ToggleCondition::TYPE_TRACEHULL_SOLIDWORLD:
		result = TestCondition_TraceHullSolidWorld();
		break;
	case navscripting::ToggleCondition::TYPE_BASETOGGLE_POSITION:
		result = TestCondition_BaseToggle_Position();
		break;
	case navscripting::ToggleCondition::TYPE_PROPDOOR_STATE:
		result = TestCondition_PropDoor_State();
		break;
	case navscripting::ToggleCondition::TYPE_DOOR_OPEN:
		result = TestCondition_Door_Open();
		break;
	case navscripting::ToggleCondition::MAX_TOGGLE_TYPES:
		[[fallthrough]];
	default:
#ifdef EXT_DEBUG
		smutils->LogError(myself, "navscripting::ToggleCondition::RunTestCondition() running default: for type %i", static_cast<int>(m_toggle_type));
#endif // EXT_DEBUG
		return false;
	}

	if (m_inverted)
	{
		return !result;
	}

	return result;
}

void navscripting::ToggleCondition::DebugScreenOverlay(const float x, const float y, float duration, int r, int g, int b, int a) const
{
	NDebugOverlay::ScreenText(x, y, "--- TOGGLE CONDITION ---", r, g, b, a, duration);

	NDebugOverlay::ScreenText(x, y + 0.04f, r, g, b, a, duration, "Type: %s int: %i float: %3.2f Inverted: %s", 
		GetConditionName(), m_iData, m_flData, m_inverted ? "YES" : "NO");

	NDebugOverlay::ScreenText(x, y + 0.08f, r, g, b, a, duration, "classname: %s targetname: %s", 
		m_targetEnt.GetSavedClassname().c_str(), m_targetEnt.GetSavedTargetname().c_str());
}

void navscripting::ToggleCondition::OnTestConditionChanged() const
{
	CBaseEntity* entity = m_targetEnt.GetEntity();

	if (!entity)
	{
		return;
	}

	int index = gamehelpers->EntityToBCompatRef(entity);

	if (m_toggle_type == TCTypes::TYPE_ENTITY_ENABLED)
	{
		if (!entprops->HasEntProp(index, Prop_Data, "m_bDisabled"))
		{
			rootconsole->ConsolePrint("nav scripting: Toggle type set to entity enabled but target entity doesn't have \"m_bDisabled\" property!");
		}
	}
	else if (m_toggle_type == TCTypes::TYPE_ENTITY_LOCKED)
	{
		if (!entprops->HasEntProp(index, Prop_Data, "m_bLocked"))
		{
			rootconsole->ConsolePrint("nav scripting: Toggle type set to entity locked but target entity doesn't have \"m_bLocked\" property!");
		}
	}
	else if (m_toggle_type == TCTypes::TYPE_ENTITY_TOGGLE_STATE)
	{
		if (!entprops->HasEntProp(index, Prop_Data, "m_toggle_state"))
		{
			rootconsole->ConsolePrint("nav scripting: Toggle type set to entity toggle state but target entity doesn't have \"m_toggle_state\" property!");
		}
	}
	else if (m_toggle_type == TCTypes::TYPE_TRACEHULL_SOLIDWORLD)
	{
		if (m_flData < 1.0f)
		{
			rootconsole->ConsolePrint("nav scripting: Toggle type set to trace hull solid world but hull size (float data) is less than 1!");
		}
	}
	else if (m_toggle_type == TCTypes::TYPE_BASETOGGLE_POSITION)
	{
		if (!entprops->HasEntProp(entity, Prop_Data, "m_vecPosition1") || !entprops->HasEntProp(entity, Prop_Data, "m_vecPosition2"))
		{
			rootconsole->ConsolePrint("nav scripting: Toggle type set to base toggle position but the target entity isn't an instance of \"CBaseToggle\"!");
		}
	}
	else if (m_toggle_type == TCTypes::TYPE_PROPDOOR_STATE)
	{
		if (!entprops->HasEntProp(entity, Prop_Data, "m_eDoorState"))
		{
			rootconsole->ConsolePrint("nav scripting: Toggle type set to prop door state but entity doesn't have the \"m_eDoorState\" property!");
		}
	}
}

bool navscripting::ToggleCondition::TestCondition_EntityAlive() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		return UtilHelpers::IsEntityAlive(pEntity);
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_EntityEnabled() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		int index = gamehelpers->EntityToBCompatRef(pEntity);

		bool disabled = false;
		entprops->GetEntPropBool(index, Prop_Data, "m_bDisabled", disabled);

		return !disabled; // true when disabled, invert so it returns false when it's disabled
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_EntityLocked() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		int index = gamehelpers->EntityToBCompatRef(pEntity);

		bool locked = false;
		entprops->GetEntPropBool(index, Prop_Data, "m_bLocked", locked);

		return !locked; // return false if locked
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_EntityTeam() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		int team = modhelpers->GetEntityTeamNumber(pEntity);
		return team == m_iData;
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_EntityToggleState() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		int index = gamehelpers->EntityToBCompatRef(pEntity);

		int toggle_state = -1;
		entprops->GetEntProp(index, Prop_Data, "m_toggle_state", toggle_state);
		return toggle_state == m_iData;
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_EntityDistance() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		// Needs to be world space center since a brush entity origin will most likely be at 0,0,0
		const Vector origin = UtilHelpers::getWorldSpaceCenter(pEntity);
		float range = (m_vecData - origin).Length();

		return range < m_flData;
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_EntityVisible() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		int index = gamehelpers->EntityToBCompatRef(pEntity);

		int effects = 0;
		entprops->GetEntProp(index, Prop_Data, "m_fEffects", effects);

		if ((effects & EF_NODRAW) != 0)
		{
			return false; // nodraw set, entity is not visible
		}

		return true; // entity is visible
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_TraceHullSolidWorld() const
{
	CTraceFilterWorldAndPropsOnly filter;

	// minimum value of 1 for size
	float size = std::max(m_flData, 1.0f);
	Vector mins(-size, -size, -size);
	Vector maxs(size, size, size);
	trace_t tr;
	trace::hull(m_vecData, m_vecData, mins, maxs, MASK_SOLID, &filter, tr);

	return tr.DidHit();
}

bool navscripting::ToggleCondition::TestCondition_BaseToggle_Position() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		Vector position1;
		Vector position2;
		Vector local = UtilHelpers::getEntityLocalOrigin(pEntity);

		entprops->GetEntPropVector(pEntity, Prop_Data, "m_vecPosition1", position1);
		entprops->GetEntPropVector(pEntity, Prop_Data, "m_vecPosition2", position2);

		float flTravelDist = (position1 - position2).Length();
		float flCurDist = (position1 - local).Length();
		float position = flCurDist / flTravelDist;

		return m_flData >= position;
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_PropDoor_State() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		if (int state = 0; entprops->GetEntProp(pEntity, Prop_Data, "m_eDoorState", state))
		{
			return state == m_iData;
		}
	}

	return false;
}

bool navscripting::ToggleCondition::TestCondition_Door_Open() const
{
	CBaseEntity* pEntity = m_targetEnt.GetEntity();

	if (pEntity)
	{
		if (int state = 0; entprops->GetEntProp(pEntity, Prop_Data, "m_eDoorState", state))
		{
			if (state == static_cast<int>(sdkdefs::DoorState_t::DOOR_STATE_OPEN) ||
				state == static_cast<int>(sdkdefs::DoorState_t::DOOR_STATE_OPENING))
			{
				return true;
			}
		}

		if (int state = -1; entprops->GetEntProp(pEntity, Prop_Data, "m_toggle_state", state))
		{
			if (state == static_cast<int>(TOGGLE_STATE::TS_AT_TOP) ||
				state == static_cast<int>(TOGGLE_STATE::TS_GOING_UP))
			{
				return true;
			}
		}
	}

	return false;
}

namespace navscripting::concmd
{
	void PrintHelp()
	{
		META_CONPRINT("Available options:\n  -help -clear -setvectorme -setvectordata -setintdata -setfloatdata -setentity -toggleinverted -settoggletypebyid \n");
	}

	void ParseEditCommand(const CCommand& args, navscripting::ToggleCondition& tc)
	{
		CBaseExtPlayer* host = extmanager->GetListenServerHost();

		if (host == nullptr) { return; }

		if (args.FindArg("-help") != nullptr)
		{
			PrintHelp();
			return;
		}

		if (args.FindArg("-clear") != nullptr)
		{
			META_CONPRINT("Toggle condition cleared! \n");
			tc.clear();
			return;
		}

		if (args.FindArg("-setvectorme") != nullptr)
		{
			tc.SetVectorData(host->GetAbsOrigin());
			META_CONPRINTF("Vector data updated to <%s> \n", UtilHelpers::textformat::FormatVector(tc.GetVectorData()));
		}

		const char* szvecarg = args.FindArg("-setvectordata");

		if (szvecarg != nullptr)
		{
			Vector vec{ 0.0f, 0.0f, 0.0f };

			if (UtilHelpers::parsers::ParseVector(szvecarg, vec))
			{
				tc.SetVectorData(vec);
				META_CONPRINTF("Vector data updated to <%s> \n", UtilHelpers::textformat::FormatVector(tc.GetVectorData()));
			}
			else
			{
				META_CONPRINTF("Error: Could not parse a vector from \"%s\"! \n", szvecarg);
			}
		}

		int idata = args.FindArgInt("-setintdata", std::numeric_limits<int>::min());

		if (idata != std::numeric_limits<int>::min())
		{
			tc.SetIntegerData(idata);
			META_CONPRINTF("Integer data updated to %i \n", tc.GetIntegerData());
		}

		const char* szfloatarg = args.FindArg("-setfloatdata");

		if (szfloatarg != nullptr)
		{
			float val = atof(szfloatarg);
			tc.SetFloatData(val);
			META_CONPRINTF("Float data updated to %g \n", val);
		}

		int iEntIndex = args.FindArgInt("-setentity", INVALID_EHANDLE_INDEX);

		if (iEntIndex != INVALID_EHANDLE_INDEX)
		{
			CBaseEntity* pEntity = gamehelpers->ReferenceToEntity(iEntIndex);

			if (!pEntity)
			{
				META_CONPRINTF("Error: NULL entity of index \"%i\"! \n", iEntIndex);
			}
			else
			{
				tc.SetTargetEntity(pEntity);
				META_CONPRINTF("Entity link updated to \"%s\" \n", UtilHelpers::textformat::FormatEntity(pEntity));
			}
		}

		if (args.FindArg("-toggleinverted") != nullptr)
		{
			tc.ToggleInvertedCondition();
			META_CONPRINTF("Toggle condition is now %s! \n", tc.IsTestConditionInverted() ? "INVERTED" : "NOT INVERTED");
		}

		int tctypeidx = args.FindArgInt("-settoggletypebyid", -1);

		if (tctypeidx != -1)
		{
			navscripting::ToggleCondition::TCTypes type;

			if (navscripting::ToggleCondition::IndexToTCType(tctypeidx, type))
			{
				tc.SetToggleConditionType(type);
				META_CONPRINTF("Toggle condition type changed to \"%s\"! \n", navscripting::ToggleCondition::TCTypeToString(type));
			}
		}
	}
}
