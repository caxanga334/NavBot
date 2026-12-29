#ifndef __NAVBOT_BOT_SHARED_USE_ENTITY_TASK_H_
#define __NAVBOT_BOT_SHARED_USE_ENTITY_TASK_H_

#include <mods/basemod.h>
#include <sdkports/sdk_subs.h>

template <typename BotClass, typename PathCostClass>
class CBotSharedUseEntityTask : public AITask<BotClass>
{
public:
	// Min distance to consider the bot being close to the entity.
	static constexpr float CLOSE_DISTANCE = 256.0f;

	/**
	 * @brief Constructor.
	 * @param entity Entity the bot will use.
	 */
	CBotSharedUseEntityTask(CBaseEntity* entity) :
		m_entity(entity)
	{
		m_rangeToEntity = std::numeric_limits<float>::max();
		m_isMomentaryRotButton = sdk::buttons::IsMomentaryRotButton(entity);
		m_initialButtonPos = m_isMomentaryRotButton ? sdk::buttons::ComputeMomentaryRotButtonPos(entity) : -1.0f;
	}

	/**
	 * @brief Constructor.
	 * @tparam Func Validator function bool (BotClass* bot, CBaseEntity* entity)
	 * @param entity Entity the bot will use.
	 * @param fun Validator function.
	 */
	template <typename Func>
	CBotSharedUseEntityTask(CBaseEntity* entity, Func fun) :
		m_entity(entity)
	{
		m_rangeToEntity = std::numeric_limits<float>::max();
		m_validator = fun;
	}

	TaskResult<BotClass> OnTaskUpdate(BotClass* bot) override
	{
		if (m_timeout.HasStarted() && m_timeout.IsElapsed())
		{
			return AITask<BotClass>::Done("Task timed out!");
		}

		CBaseEntity* entity = m_entity.Get();

		if (bot->GetMovementInterface()->IsControllingMovements())
		{
			return AITask<BotClass>::Continue();
		}

		if (!entity)
		{
			return AITask<BotClass>::Done("Entity is NULL!");
		}

		if (m_validator)
		{
			bool result = m_validator(bot, entity);

			if (!result)
			{
				return AITask<BotClass>::Done("Task is no longer valid!");
			}
		}
		
		Vector eyePos = bot->GetEyeOrigin();
		Vector entityPos = UtilHelpers::getWorldSpaceCenter(entity);
		m_rangeToEntity = (entityPos - eyePos).Length();

		if (m_rangeToEntity <= CBaseExtPlayer::PLAYER_USE_RADIUS)
		{
			Vector usePos;
			UtilHelpers::math::CalcClosestPointOfEntity(entity, eyePos, usePos);

			IPlayerController* input = bot->GetControlInterface();
			input->AimAt(entityPos, IPlayerController::LOOK_PRIORITY, 0.5f, "Looking at USE entity!");
			CBaseEntity* obstruction = nullptr;

			if (!m_timeout.HasStarted())
			{
				if (m_isMomentaryRotButton)
				{
					// these buttons may take a longer time to press
					m_timeout.Start(30.0f);
				}
				else
				{
					m_timeout.Start(5.0f);
				}
			}

			if (input->IsAimOnTarget() && !modhelpers->IsUseObstructed(bot->GetEntity(), entity, &obstruction, &usePos))
			{
				input->PressUseButton();

				if (m_isMomentaryRotButton)
				{
					float pos = sdk::buttons::ComputeMomentaryRotButtonPos(entity);

					if ((pos == 0.0f || pos == 1.0f) && pos != m_initialButtonPos)
					{
						return AITask<BotClass>::Done("Momentary button reached end position!");
					}

					return AITask<BotClass>::Continue();
				}

				return AITask<BotClass>::Done("Use button pressed!");
			}

			if (obstruction)
			{
				if (bot->IsDebugging(BOTDEBUG_TASKS))
				{
					bot->DebugPrintToConsole(255, 255, 0, "%s USE ENTITY TASK: +USE IS OBSTRUCTED BY \"%s\"! \n", 
						bot->GetDebugIdentifier(), UtilHelpers::textformat::FormatEntity(obstruction));
				}

				if (bot->IsAbleToBreak(obstruction))
				{
					m_timeout.Invalidate();
					bot->GetMovementInterface()->BreakObstacle(obstruction);
					return AITask<BotClass>::Continue();
				}
			}
		}

		if (m_nav.NeedsRepath())
		{
			PathCostClass cost(bot);
			
			if (!m_nav.ComputePathToPosition(bot, entityPos, cost))
			{
				if (m_counter.Increase())
				{
					return AITask<BotClass>::Done("Too many pathing failures!");
				}
			}

			m_nav.StartRepathTimer();
		}

		m_nav.Update(bot);
		return AITask<BotClass>::Continue();
	}

	TaskEventResponseResult<BotClass> OnStuck(BotClass* bot) override
	{
		m_nav.Invalidate();

		if (m_counter.Increase())
		{
			return AITask<BotClass>::TryDone(PRIORITY_CRITICAL, "Too many pathing failures!");
		}

		return AITask<BotClass>::TryToMaintain(PRIORITY_MEDIUM);
	}

	TaskEventResponseResult<BotClass> OnMoveToFailure(BotClass* bot, CPath* path, IEventListener::MovementFailureType reason) override
	{
		if (m_counter.Increase())
		{
			return AITask<BotClass>::TryDone(PRIORITY_CRITICAL, "Too many pathing failures!");
		}

		return AITask<BotClass>::TryToMaintain(PRIORITY_MEDIUM);
	}

	QueryAnswerType ShouldAttack(CBaseBot* me, const CKnownEntity* them) override
	{
		if (m_rangeToEntity <= CLOSE_DISTANCE)
		{
			return ANSWER_NO;
		}

		return ANSWER_UNDEFINED;
	}

	QueryAnswerType ShouldHurry(CBaseBot* me) override
	{
		if (m_rangeToEntity <= CLOSE_DISTANCE)
		{
			return ANSWER_YES;
		}

		return ANSWER_UNDEFINED;
	}

	QueryAnswerType ShouldPickup(CBaseBot* me, CBaseEntity* item) override
	{
		CBaseEntity* entity = m_entity.Get();

		if (entity)
		{
			CBaseEntity* nearest = me->SelectNearestEntity(entity, item);

			if (nearest == entity)
			{
				// bot is closer to the use target, don't pick up items for now
				return ANSWER_NO;
			}
		}
		
		return ANSWER_UNDEFINED;
	}

	const char* GetName() const override { return "UseEntity"; }

protected:
	float GetDistanceToTargetEntity() const { return m_rangeToEntity; }
	CBaseEntity* GetTargetEntity() const { return m_entity.Get(); }

private:
	CHandle<CBaseEntity> m_entity;
	CMeshNavigator m_nav;
	CPathFailCounter m_counter;
	CountdownTimer m_timeout;
	float m_rangeToEntity;
	bool m_isMomentaryRotButton;
	float m_initialButtonPos;
	std::function<bool(BotClass*, CBaseEntity*)> m_validator;
};

#endif // !__NAVBOT_BOT_SHARED_USE_ENTITY_TASK_H_
