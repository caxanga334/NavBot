#include NAVBOT_PCH_FILE
#include <extension.h>
#include <mods/blackmesa/blackmesadm_mod.h>
#include <mods/blackmesa/bmslib.h>
#include "bmbot.h"
#include "bmbot_inventory.h"

CBlackMesaBotInventory::CBlackMesaBotInventory(CBlackMesaBot* bot) :
	IInventory(bot)
{
}

CBlackMesaBotInventory::~CBlackMesaBotInventory()
{
}

bool CBlackMesaBotInventory::OwnsThisWeapon(const std::string& itemname) const
{
	std::string weaponname = bmslib::GetWeaponClassnameFromItem(itemname);

	if (weaponname.empty())
	{
		return false;
	}

	return HasWeapon(weaponname.c_str());
}

blackmesa::BMAmmoIndex CBlackMesaBotInventory::SelectRandomNeededAmmo() const
{
	std::vector<blackmesa::BMAmmoIndex> ammos;
	CBaseBot* me = GetBot();

	for (auto& weapon : GetAllWeapons())
	{
		if (weapon->IsValid())
		{
			const int lowprimary = weapon->GetWeaponInfo()->GetLowPrimaryAmmoThreshold();
			const int lowsecondary = weapon->GetWeaponInfo()->GetLowSecondaryAmmoThreshold();


			int index = weapon->GetBaseCombatWeapon().GetPrimaryAmmoType();

			if (index > 0)
			{
				int quantity = me->GetAmmoOfIndex(index);

				if (quantity <= lowprimary)
				{
					ammos.push_back(static_cast<blackmesa::BMAmmoIndex>(index));
				}
			}

			index = weapon->GetBaseCombatWeapon().GetSecondaryAmmoType();

			if (index > 0)
			{
				int quantity = me->GetAmmoOfIndex(index);

				if (quantity <= lowsecondary)
				{
					ammos.push_back(static_cast<blackmesa::BMAmmoIndex>(index));
				}
			}
		}
	}

	if (ammos.empty())
	{
		return blackmesa::BMAmmoIndex::Ammo_Invalid;
	}

	if (ammos.size() == 1)
	{
		return ammos[0];
	}

	blackmesa::BMAmmoIndex result = librandom::utils::GetRandomElementFromVector(ammos);

	return result;
}

bool CBlackMesaBotInventory::CanPickupWeapon(CBaseEntity* entity) const
{
	// full override for Black Mesa
	// No m_hOwner check, Black Mesa weapon pickups are proper pickups instead of weapons.

	const char* classname = gamehelpers->GetEntityClassname(entity);

	if (classname != nullptr && classname[0] != '\0' && std::strncmp(classname, "item_weapon_", 12) == 0)
	{
		// Special Black Mesa version that removes the item_* prefix before querying the inventory
		if (OwnsThisWeapon(classname))
		{
			return false;
		}

		std::string weaponname = bmslib::GetWeaponClassnameFromItem(classname);

		if (!weaponname.empty())
		{
			auto info = extmanager->GetMod()->GetWeaponInfoManager()->GetClassnameInfo(weaponname);

			if (info == nullptr)
			{
				return false;
			}

			if (info->IsWeaponOfType(WeaponInfo::WeaponType::NOT_USEABLE_WEAPON))
			{
				return false;
			}
		}
	}

	return true;
}
