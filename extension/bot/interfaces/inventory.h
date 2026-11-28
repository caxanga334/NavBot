#ifndef NAVBOT_INVENTORY_INTERFACE_H_
#define NAVBOT_INVENTORY_INTERFACE_H_

#include <unordered_map>
#include <cstring>
#include <sdkports/sdk_timers.h>
#include "base_interface.h"
#include "weapon.h"

class CKnownEntity;

/**
 * @brief Inventory interface. Responsible for managing and keeping track of the bot inventory of items and weapons.
 */
class IInventory : public IBotInterface
{
public:
	IInventory(CBaseBot* bot);
	~IInventory() override;

	// default 1 second cooldown between weapon switches
	static constexpr float base_weapon_switch_cooldown() { return 1.0f; }

	// Reset the interface to it's initial state
	void Reset() override;
	// Called at intervals
	void Update() override;
	// Called every server frame
	void Frame() override;
	// Called to notify that the weapon info configuration file was reloaded.
	virtual void OnWeaponInfoConfigReloaded();
protected:
	// Creates a new bot weapon object, override to use mod specific class
	virtual CBotWeapon* CreateBotWeapon(CBaseEntity* weapon) { return new CBotWeapon(weapon); }

public:
	// Returns true if the bot has at least one weapon in the inventory (doesn't validate the weapons)
	inline bool HasAnyWeapons() const { return !m_weapons.empty(); }
	/**
	 * @brief Checks if the bot contains at least one weapon of the given type in their inventory.
	 * @param type Weapon type to search for.
	 * @param validate If true, check that the weapon entity is valid and owned by the bot.
	 * @return True if at least a single weapon is found, false otherwise.
	 */
	inline bool HasAnyWeaponOfType(WeaponInfo::WeaponType type, const bool validate = true) const
	{
		CBaseBot* bot = GetBot<CBaseBot>();

		for (auto& weapon : m_weapons)
		{
			if (validate)
			{
				if (!weapon->IsValid() || !weapon->IsOwnedByBot(bot)) { continue; }
			}

			if (weapon->GetWeaponInfo()->GetWeaponType() == type)
			{
				return true;
			}
		}

		return false;
	}

	/**
	 * @brief Runs a function on every valid bot weapon
	 * @tparam T a class with operator() overload with 1 parameter: (const CBotWeapon* weapon)
	 * @param functor function to run on every valid weapon
	 */
	template <typename T>
	inline void ForEveryWeapon(T& functor) const
	{
		for (auto& weapon : m_weapons)
		{
			if (!weapon->IsValid() || !weapon->IsOwnedByBot(GetBot<CBaseBot>()))
			{
				continue;
			}

			functor(weapon.get());
		}
	}

	/**
	 * @brief Finds the best weapon (highest static priority) that passes the filter.
	 * @tparam F Filter function bool (const CBaseBot* bot, const CBotWeapon* weapon, const WeaponInfo* info).
	 * @param filter Filter function. Returns true if the weapon CAN be selected.
	 * @return Selected weapon or NULL if none is found.
	 */
	template <typename F>
	const CBotWeapon* FindBestWeaponPassesFilter(F filter)
	{
		int bestprio = std::numeric_limits<int>::lowest();
		const CBotWeapon* weapon = nullptr;
		const CBaseBot* bot = GetBot<CBaseBot>();

		for (auto& weaponptr : m_weapons)
		{
			if (!weaponptr->IsValid() || !weaponptr->IsOwnedByBot(bot))
			{
				continue;
			}

			const WeaponInfo* info = weaponptr->GetWeaponInfo();

			if (filter(bot, weapon, info) == false)
			{
				continue;
			}

			if (info->GetPriority() > bestprio)
			{
				bestprio = info->GetPriority();
				weapon = weaponptr.get();
			}
		}

		return weapon;
	}

	/**
	 * @brief Finds a weapon by their entity classname.
	 * @param classname Weapon's entity classname to search for;
	 * @param validateOwnership If true, check that the bot still owns the weapon.
	 * @return Bot Weapon interface pointer or NULL if not found.
	 */
	const CBotWeapon* FindWeaponByClassname(const char* classname, const bool validateOwnership = true) const
	{
		for (auto& weaponptr : m_weapons)
		{
			if (weaponptr->IsValid() && std::strcmp(weaponptr->GetClassname().c_str(), classname) == 0)
			{
				if (validateOwnership && !weaponptr->IsOwnedByBot(GetBot<CBaseBot>()))
				{
					continue;
				}

				return weaponptr.get();
			}
		}

		return nullptr;
	}

	/**
	 * @brief Finds a weapon by their entity classname. Supports patterns with *
	 * 
	 * Example: FindWeaponByClassnamePattern("tf_weapon_sniper*")
	 * @param pattern Pattern to search for.
	 * @param validateOwnership If true, check if the weapon is still owned by the bot.
	 * @return Bot Weapon interface pointer or NULL if not found.
	 */
	const CBotWeapon* FindWeaponByClassnamePattern(const char* pattern, const bool validateOwnership = true) const;

	/**
	 * @brief Finds a weapon by their economy index.
	 * @param index Weapon's economy item index.
	 * @param validateOwnership If true, check if the weapon is still owned by the bot.
	 * @return Bot Weapon interface pointer or NULL if not found.
	 */
	const CBotWeapon* FindWeaponByEconIndex(const int index, const bool validateOwnership = true) const
	{
		for (auto& weaponptr : m_weapons)
		{
			if (weaponptr->IsValid() && weaponptr->GetWeaponEconIndex() == index)
			{
				if (validateOwnership && !weaponptr->IsOwnedByBot(GetBot<CBaseBot>()))
				{
					continue;
				}

				return weaponptr.get();
			}
		}

		return nullptr;
	}

	/**
	 * @brief Finds the first weapon that contains the given tag.
	 * @param tag Tag to search.
	 * @param validateOwnership If true, check if the weapon is still owned by the bot.
	 * @return Bot Weapon interface pointer or NULL if not found.
	 */
	const CBotWeapon* FindWeaponByTag(const std::string& tag, const bool validateOwnership = true) const
	{
		for (auto& weaponptr : m_weapons)
		{
			if (weaponptr->IsValid() && weaponptr->GetWeaponInfo()->HasTag(tag))
			{
				if (validateOwnership && !weaponptr->IsOwnedByBot(GetBot<CBaseBot>()))
				{
					continue;
				}

				return weaponptr.get();
			}
		}

		return nullptr;
	}

	/**
	 * @brief Finds the first weapon of the given weapon type.
	 * @param type Weapon type to search for.
	 * @param validateOwnership If true, check if the weapon is still owned by the bot.
	 * @return Bot Weapon interface pointer or NULL if not found.
	 */
	const CBotWeapon* FindWeaponByType(WeaponInfo::WeaponType type, const bool validateOwnership = true) const
	{
		for (auto& weaponptr : m_weapons)
		{
			if (weaponptr->IsValid() && weaponptr->GetWeaponInfo()->GetWeaponType() == type)
			{
				if (validateOwnership && !weaponptr->IsOwnedByBot(GetBot<CBaseBot>()))
				{
					continue;
				}

				return weaponptr.get();
			}
		}

		return nullptr;
	}

	/**
	 * @brief First the first weapon of the given weapon type and class.
	 * @param type Weapon type to search for.
	 * @param clss Weapon class to search for.
	 * @param validateOwnership If true, check if the weapon is still owned by the bot.
	 * @return Bot Weapon interface pointer or NULL if not found.
	 */
	const CBotWeapon* FindWeaponByTypeAndClass(WeaponInfo::WeaponType type, WeaponInfo::WeaponClass clss, const bool validateOwnership = true) const
	{
		for (auto& weaponptr : m_weapons)
		{
			if (weaponptr->IsValid() && weaponptr->GetWeaponInfo()->IsWeaponOfType(type) && weaponptr->GetWeaponInfo()->IsWeaponOfClass(clss))
			{
				if (validateOwnership && !weaponptr->IsOwnedByBot(GetBot<CBaseBot>()))
				{
					continue;
				}

				return weaponptr.get();
			}
		}
		
		return nullptr;
	}
	
	/**
	 * @brief Finds the first weapon of the given slot. This uses the slot defined in the configuration file.
	 * @param slot Slot to search.
	 * @param validateOwnership If true, check if the weapon is still owned by the bot.
	 * @return Bot Weapon interface pointer or NULL if not found. 
	 */
	const CBotWeapon* FindWeaponBySlot(const int slot, const bool validateOwnership = true) const
	{
		for (auto& weaponptr : m_weapons)
		{
			if (weaponptr->IsValid() && weaponptr->GetWeaponInfo()->GetSlot() == slot)
			{
				if (validateOwnership && !weaponptr->IsOwnedByBot(GetBot<CBaseBot>()))
				{
					continue;
				}

				return weaponptr.get();
			}
		}

		return nullptr;
	}
	/**
	 * @brief Finds a weapon for the bot to drop.
	 * @param ignore Optional weapon to ignore (don't drop).
	 * @param allowObjctiveItems If true, allows dropping weapons marked as objective items.
	 * @return Pointer to a weapon to drop. NULL if none is found.
	 */
	const CBotWeapon* FindWeaponToDrop(CBaseEntity* ignore = nullptr, const bool allowObjctiveItems = false) const
	{
		int bestprio = std::numeric_limits<int>::max();
		const CBotWeapon* weapon = nullptr;
		const CBaseBot* bot = GetBot<CBaseBot>();
		bool foundempty = false;

		for (auto& weaponptr : m_weapons)
		{
			if (!weaponptr->IsValid() || !weaponptr->IsOwnedByBot(bot))
			{
				continue;
			}

			if (ignore != nullptr && weaponptr->GetEntity() == ignore) { continue; }

			const WeaponInfo* info = weaponptr->GetWeaponInfo();

			if (!allowObjctiveItems && info->IsObjectiveItem()) { continue; }

			if (!weaponptr->CanBeDropped(bot)) { continue; }

			if (weaponptr->IsOutOfAmmo(bot))
			{
				// only set it as the best if we never found an empty weapon or if it has a lower priority.
				if (info->GetPriority() < bestprio || !foundempty)
				{
					bestprio = info->GetPriority();
					weapon = weaponptr.get();
					foundempty = true;
					continue;
				}
			}

			// if we found a weapon out of ammo, priorize it.
			if (foundempty) { continue; }

			if (info->GetPriority() < bestprio)
			{
				bestprio = info->GetPriority();
				weapon = weaponptr.get();
			}
		}

		return weapon;
	}
	// Returns the first out of ammo weapon instance.
	const CBotWeapon* FindFirstOutOfAmmoWeapon() const
	{
		const CBaseBot* bot = GetBot<CBaseBot>();

		for (auto& weaponptr : m_weapons)
		{
			if (!weaponptr->IsValid() || !weaponptr->IsOwnedByBot(bot))
			{
				continue;
			}

			if (weaponptr->IsOutOfAmmo(bot))
			{
				return weaponptr.get();
			}
		}

		return nullptr;
	}

	/**
	 * @brief Finds a combat grenade to throw at the given target position.
	 * @param target Target position.
	 * @return Grenade weapon instance. NULL if none is found.
	 */
	const CBotWeapon* FindCombatGrenade(const Vector& target) const;

	/**
	 * @brief Tells the inventory interface to equip this weapon.
	 * @param weapon Weapon to equip.
	 * @return Returns true if the weapon was equipped.
	 */
	virtual bool EquipWeapon(const CBotWeapon* weapon) const;
	/**
	 * @brief Tells the inventory interface to equip this weapon. Prefer using the CBotWeapon overload of this function.
	 * @param weapon Weapon to equip.
	 * @return Returns true if the weapon was equipped.
	 */
	virtual bool EquipWeapon(CBaseEntity* weapon) const;
	/**
	 * @brief Drops the currently held weapon. (NO-OP by default, each game implements how weapons are dropped).
	 */
	virtual void DropHeldWeapon() const {}
	/**
	 * @brief Checks if the bot has a weapon of the given classname.
	 * @param classname Weapon classname.
	 * @return true if the bot has the weapon.
	 */
	bool HasWeapon(const char* classname) const;
	/**
	 * @brief Checks if the bot owns this specific weapon entity.
	 * @param weapon Weapon entity;
	 * @return true if the bot owns this weapon.
	 */
	bool HasWeapon(CBaseEntity* weapon) const;
	/**
	 * @brief Queries if the bot a weapon of this type. This checks the weapon class and econ index instead of the weapon entity.
	 * NavBot equivalent to the game's CBaseCombatCharacter::Weapon_OwnsThisType function.
	 * @param weapon Weapon to check.
	 * @return True if the bot already owns a weapon, false otherwise.
	 */
	bool OwnsWeaponOfType(CBaseEntity* weapon) const;
	/**
	 * @brief Queries if the bot a weapon of this type. This checks the weapon class and econ index instead of the weapon entity.
	 * NavBot equivalent to the game's CBaseCombatCharacter::Weapon_OwnsThisType function.
	 * @param classname Classname to search.
	 * @param econindex Econ index to search. Pass IModHelpers::NO_ECON_INDEX to only search for classname.
	 * @return True if the bot already owns a weapon, false otherwise.
	 */
	bool OwnsWeaponOfType(const char* classname, int econindex) const;
	/**
	 * @brief Checks if a weapon instance is valid.
	 * Call this to avoid use-after-free crashes when storing weapon pointers.
	 * @param other Weapon to check.
	 * @return true if valid, false otherwise.
	 */
	bool IsValidWeaponInstance(const CBotWeapon* other) const
	{
		CBaseBot* bot = GetBot();

		for (const auto& ptr : m_weapons)
		{
			// skip invalid and dropped weapons.
			if (!ptr->IsValid() || !ptr->IsOwnedByBot(bot))
			{
				continue;
			}

			if (ptr.get() == other)
			{
				return true;
			}
		}

		return false;
	}
	/**
	 * @brief Gets a weapon CBaseEntity pointer (if owned by the bot)
	 * @param classname Weapon classname to search.
	 * @return Weapon entity pointer or NULL if the bot doesn't own a weapon of the given classname.
	 */
	CBaseEntity* GetWeaponEntity(const char* classname) const;
	/**
	 * @brief Given a weapon entity, returns a bot weapon interface pointer.
	 * @param weapon Weapon entity.
	 * @return Bot weapon interface pointer.
	 */
	const CBotWeapon* GetWeaponOfEntity(CBaseEntity* weapon) const;
	/**
	 * @brief Registers the given weapon to the bot inventory.
	 * @param weapon Weapon entity.
	 */
	virtual const CBotWeapon* AddWeaponToInventory(CBaseEntity* weapon);
	/**
	 * @brief Returns a bot weapon instance of the given weapon. A new one is created if needed. This function also validates that the bot actually owns the weapon.
	 * @param weapon Weapon entity.
	 * @return Bot weapon instance or NULL if not owned by the bot.
	 */
	virtual const CBotWeapon* GetOrCreateWeaponOfEntity(CBaseEntity* weapon);
	/**
	 * @brief Builds the bot inventory of weapons and items.
	 */
	virtual void BuildInventory();
	/**
	 * @brief Given a known threat, selects the best weapon from the current inventory.
	 * @param threat Threat, NULL is NOT accepted.
	 * @param typeOnly Optional weapon type filter. Leave at default value for any weapon useable in combat.
	 * @return True if a weapon the weapon was selected, false otherwise.
	 */
	virtual bool SelectBestWeaponForThreat(const CKnownEntity* threat, WeaponInfo::WeaponType typeOnly = WeaponInfo::WeaponType::MAX_WEAPON_TYPES);
	/**
	 * @brief Selects the best weapon from the bot inventory.
	 */
	virtual void SelectBestWeapon();
	/**
	 * @brief Selects (equips) the best (with the highest priority) weapon of the given type and class.
	 * @param type Weapon type to filter.
	 * @param clss Weapon class to filter. This is optional, pass MAX_WEAPON_CLASSES to ignore and only select by type.
	 * @param distance If positive and non zero, see if the weapon is within this range. Optional.
	 * @return True if the weapon was selected, false otherwise.
	 */
	virtual bool SelectBestWeaponOfTypeAndClass(WeaponInfo::WeaponType type,
		WeaponInfo::WeaponClass clss = WeaponInfo::WeaponClass::MAX_WEAPON_CLASSES, const float distance = -1.0f);
	/**
	 * @brief Selects the best weapon from the bot inventory to attack breakable entities (func_breakable, prop_physics, etc...)
	 */
	virtual void SelectBestWeaponForBreakables(const bool force = true);
	/**
	 * @brief Selects the best hitscan weapon from the bot inventory.
	 * @param meleeIsHitscan If true, consider melee weapon as hitscan.
	 */
	virtual void SelectBestHitscanWeapon(const bool meleeIsHitscan = true);
	// Gets the CBotWeapon pointer for the bot current active weapon. Can return NULL if the bot doesn't have an active weapon or the current weapon lacks a CBotWeapon.
	virtual const CBotWeapon* GetActiveBotWeapon() const;
	// Requests the bot inventory to be refreshed
	virtual void RequestRefresh() { m_updateWeaponsTimer.Invalidate(); }
	/**
	 * @brief @brief Checks if any weapon has low ammo.
	 * @param heldOnly If true, only checks the currently held weapon.
	 * @return True if the bot contains any weapons with low ammo. False otherwise.
	 */
	virtual bool IsAmmoLow(const bool heldOnly = true);

	void OnWeaponEquip(CBaseEntity* weapon) override;
	
	// Number of valid weapons this bot owns
	int GetOwnedWeaponCount() const;
	// Forces the stale weapons removal to run the next Update
	void ForceStaleWeaponsCheck() { m_purgeStaleWeaponsTimer.Invalidate(); }
	// returns the vector that stores the weapons
	const std::vector<std::unique_ptr<CBotWeapon>>& GetAllWeapons() const { return m_weapons; }
	const bool IsWeaponSwitchInCooldown() const { return m_weaponSwitchCooldown.HasStarted() && !m_weaponSwitchCooldown.IsElapsed(); }
	void StartWeaponSwitchCooldown(const float time = 0.5f) { m_weaponSwitchCooldown.Start(time); }
	// Starts the inventory update timer for delayed BuildInventory calls
	void StartInventoryUpdateTimer(const float time) { m_updateWeaponsTimer.Start(time); }

	/**
	 * @brief Utility function for refreshing the bots inventory.
	 */
	class RefreshInventory
	{
	public:
		RefreshInventory(const float delay)
		{
			m_delay = delay;
		}

		void operator()(CBaseBot* bot) const;

	private:
		float m_delay;
	};

	/**
	 * @brief Gets the best (highest priority) weapon with low ammo.
	 * @return Weapon with low ammo or NULL if none has low ammo.
	 */
	const CBotWeapon* GetBestLowAmmoWeapon() const;

	bool HasUseableWeaponAgainstThreat(const CKnownEntity* threat) const
	{
		return FindBestWeaponAgainstThreat(threat, WeaponInfo::WeaponType::MAX_WEAPON_TYPES) != nullptr;
	}

	// Returns the weapon drop distance. 
	virtual float GetWeaponDropDistance() const { return 512.0f; }
	/**
	 * @brief Queries if the bot needs to drop a weapon they're carrying in order to pickup the passed weapon.
	 * @param entity Weapon entity the bot wants to pick up.
	 * @return true if they should drop, false if not.
	 */
	virtual bool ShouldDropWeaponToPick(CBaseEntity* entity) const { return false; /* always false on base, each mod adds their own logic. */ }
	/**
	 * @brief Invoked to query if the bot can pickup any weapons at all.
	 * @return True if the bot can pickup weapons, false if they can't.
	 */
	virtual bool CanPickupAnyWeapons() const { return true; }
	/**
	 * @brief Invoked to determine if the bot can pickup this weapon instance.
	 * @param entity Weapon entity instance.
	 * @return True if the bot can pickup this weapon, false if they can't.
	 */
	virtual bool CanPickupWeapon(CBaseEntity* entity) const;

	// holds data used when selecting weapons.
	struct WeaponSelectData_t
	{
		WeaponSelectData_t()
		{
			bot = nullptr;
			threat = nullptr;
			range = 0.0f;
			underwater = false;
			targetPos.Init(0.0f, 0.0f, 0.0f);
			dir.Init(0.0f, 0.0f, 0.0f);
			profile = nullptr;
			weapon = nullptr;
			info = nullptr;
		}

		inline WeaponSelectData_t(const CBaseBot* bot_, const CKnownEntity* threat_) :
			WeaponSelectData_t()
		{
			Init(bot_, threat_);
		}

		inline WeaponSelectData_t(const CBaseBot* bot_, const Vector& pos) :
			WeaponSelectData_t()
		{
			Init(bot_, pos);
		}

		void Init(const CBaseBot* bot_, const CKnownEntity* threat_);
		void Init(const CBaseBot* bot_, const Vector& pos);
		inline void AssignWeapon(const CBotWeapon* weapon_)
		{
			this->weapon = weapon_;
			this->info = weapon_->GetWeaponInfo();
		}

		const CBaseBot* bot;
		const CKnownEntity* threat; // enemy, if any
		float range; // distance from bot to target
		bool underwater; // true if the bot is currently underwater
		Vector targetPos; // target position
		Vector dir; // direction towards the target position
		const DifficultyProfile* profile; // bot difficulty profile
		const CBotWeapon* weapon; // current weapon being tested
		const WeaponInfo* info; // weapon info of the current weapon

	};

protected:
	// deletes invalid weapons from the weapon storage vector
	void RemoveInvalidWeapons();

	void SetActiveWeaponCache(CBotWeapon* weapon) const { m_cachedActiveWeapon = weapon; }

	/**
	 * @brief Invoked to filter the best weapon to be used against the given threat.
	 * @param me The bot itself.
	 * @param threat The threat.
	 * @param first The first weapon.
	 * @param second The second weapon.
	 * @return The weapon the bot should use. NULL for none and end the loop.
	 */
	virtual const CBotWeapon* FilterBestWeaponForThreat(CBaseBot* me, const CKnownEntity* threat, const CBotWeapon* first, const CBotWeapon* second) const;
	// Returns true if the weapon can be used agains the given threat
	bool IsWeaponUseableForThreat(const WeaponSelectData_t& data) const;
	// Selects the weapon with the highest static priority (no dynamic priority support)
	const CBotWeapon* FilterSelectWeaponWithHighestStaticPriority(const CBotWeapon* first, const CBotWeapon* second) const;
	/**
	 * @brief Invoked when a new weapon is selected by the bot.
	 * @param weapon Weapon the bot just selected.
	 */
	virtual void OnBotWeaponEquipped(const CBotWeapon* weapon) const {}

	const CBotWeapon* FindBestWeaponAgainstThreat(const CKnownEntity* threat, WeaponInfo::WeaponType typeOnly) const;

private:
	std::vector<std::unique_ptr<CBotWeapon>> m_weapons;
	mutable CBotWeapon* m_cachedActiveWeapon;
	CountdownTimer m_updateWeaponsTimer;
	CountdownTimer m_purgeStaleWeaponsTimer;
	CountdownTimer m_weaponSwitchCooldown; // cooldown between weapon switches
};

#endif // !NAVBOT_INVENTORY_INTERFACE_H_
