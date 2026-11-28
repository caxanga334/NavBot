#ifndef __NAVBOT_ZPSBOT_TASKS_SCENARIO_HUMAN_OBJECTIVES_H_
#define __NAVBOT_ZPSBOT_TASKS_SCENARIO_HUMAN_OBJECTIVES_H_

class CZPSBotObjectiveFindItemTask : public AITask<CZPSBot>
{
public:
	AITask<CZPSBot>* InitialNextTask(CZPSBot* bot) override;

	TaskResult<CZPSBot> OnTaskStart(CZPSBot* bot, AITask<CZPSBot>* pastTask) override;
	TaskResult<CZPSBot> OnTaskUpdate(CZPSBot* bot) override;

	QueryAnswerType ShouldPickup(CBaseBot* me, CBaseEntity* item) override;

	const char* GetName() const override { return "ObjectiveFindItem"; }

private:
	CountdownTimer m_nextScanTimer;
	
	bool HasSpaceInInventory(CZPSBot* bot) const;
};

class CZPSBotObjectiveUseItemTask : public AITask<CZPSBot>
{
public:
	CZPSBotObjectiveUseItemTask()
	{
	}

	static bool IsPossible(CZPSBot* bot);

	TaskResult<CZPSBot> OnTaskStart(CZPSBot* bot, AITask<CZPSBot>* pastTask) override;
	TaskResult<CZPSBot> OnTaskUpdate(CZPSBot* bot) override;

	QueryAnswerType ShouldPickup(CBaseBot* me, CBaseEntity* item) override;
	QueryAnswerType ShouldAttack(CBaseBot* me, const CKnownEntity* them) override { return ANSWER_NO; }
	QueryAnswerType ShouldHurry(CBaseBot* me) override;
	QueryAnswerType ShouldSwitchToWeapon(CBaseBot* me, const CBotWeapon* weapon) override { return ANSWER_NO; }

	const char* GetName() const override { return "ObjectiveUseItem"; }

private:
	CMeshNavigator m_nav;
	CountdownTimer m_switchDelay;

	bool IsItemEquipped(CZPSBot* bot) const;
	void EquipRequiredItem(CZPSBot* bot);
	static constexpr float CLOSE_TO_GOAL_RANGE = 512.0f;
};

class CZPSBotObjectiveFollowItemCarrierTask : public AITask<CZPSBot>
{
public:
	static bool IsPossible(CZPSBot* bot, CBaseEntity** carrier);

	CZPSBotObjectiveFollowItemCarrierTask(CBaseEntity* carrier) :
		m_carrier(carrier)
	{
	}

	AITask<CZPSBot>* InitialNextTask(CZPSBot* bot) override;

	TaskResult<CZPSBot> OnTaskUpdate(CZPSBot* bot) override;

	QueryAnswerType ShouldAttack(CBaseBot* me, const CKnownEntity* them) override { return ANSWER_YES; }
	QueryAnswerType ShouldSwitchToWeapon(CBaseBot* me, const CBotWeapon* weapon) override { return ANSWER_YES; }

	const char* GetName() const override { return "ObjectiveFollowItemCarrier"; }

private:
	CHandle<CBaseEntity> m_carrier;
	CountdownTimer m_checkInventory;
};

class CZPSBotObjectiveDropItemTask : public AITask<CZPSBot>
{
public:
	static bool IsPossible(CZPSBot* bot);

	TaskResult<CZPSBot> OnTaskUpdate(CZPSBot* bot) override;

	QueryAnswerType ShouldAttack(CBaseBot* me, const CKnownEntity* them) override;
	QueryAnswerType ShouldHurry(CBaseBot* me) override;
	QueryAnswerType ShouldSwitchToWeapon(CBaseBot* me, const CBotWeapon* weapon) override;

	const char* GetName() const override { return "ObjectiveDropItem"; }

private:
	CMeshNavigator m_nav;
	CountdownTimer m_switchCooldown;

	bool OwnsRequiredItem(CZPSBot* bot) const;
	bool IsItemEquipped(CZPSBot* bot) const;
	void EquipRequiredItem(CZPSBot* bot);

	static constexpr float CLOSE_TO_GOAL_RANGE = 512.0f;
};

class CZPSBotObjectiveUseEntity : public CBotSharedUseEntityTask<CZPSBot, CZPSBotPathCost>
{
public:
	CZPSBotObjectiveUseEntity(CBaseEntity* entity);

	TaskResult<CZPSBot> OnTaskStart(CZPSBot* bot, AITask<CZPSBot>* pastTask) override;
	TaskResult<CZPSBot> OnTaskUpdate(CZPSBot* bot) override;

	TaskEventResponseResult<CZPSBot> OnReachedObjective(CZPSBot* bot, CBaseBot* other, int objectiveID, const std::any& data) override;

	QueryAnswerType IsCompletingObjective(CBaseBot* me, int objectiveID, const std::any& data) override;

private:
	CountdownTimer m_antiBlockCheck;
	bool m_notifiedOthers;
};

class CZPSBotObjectiveMoveToEntity : public AITask<CZPSBot>
{
public:
	TaskResult<CZPSBot> OnTaskUpdate(CZPSBot* bot) override;

	TaskEventResponseResult<CZPSBot> OnStuck(CZPSBot* bot) override;
	TaskEventResponseResult<CZPSBot> OnUnstuck(CZPSBot* bot) override;
	TaskEventResponseResult<CZPSBot> OnMoveToFailure(CZPSBot* bot, CPath* path, IEventListener::MovementFailureType reason) override;
	TaskEventResponseResult<CZPSBot> OnMoveToSuccess(CZPSBot* bot, CPath* path) override;

	const char* GetName() const override { return "ObjectiveMoveToEntity"; }

private:
	CMeshNavigator m_nav;
};

#endif // !__NAVBOT_ZPSBOT_TASKS_SCENARIO_HUMAN_OBJECTIVES_H_
