#ifndef SMNAV_BOT_TASK_SYSTEM_H_
#define SMNAV_BOT_TASK_SYSTEM_H_
#pragma once

#include <vector>
#include <stdexcept>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <functional>

#include <am-string.h>
#include <tier1/strtools.h>
#include <bot/bot_debug_shared.h>
#include "decisionquery.h"
#include "event_listener.h"
#include "sharedmemory.h"

// Forward declaration
template <typename BotClass> class AITask;
class CPath;
class CBaseEntity;
class CTakeDamageInfo;

// Types of results an AI Task can have
enum TaskResultType
{
	TASK_CONTINUE = 0, // Keep running the current task
	TASK_PAUSE, // Pause the current task for another task
	TASK_SWITCH, // Replaces the current task with another
	TASK_DONE, // End the current task
	TASK_MAINTAIN, // For events, try to keep the current task

	MAX_TASK_TYPES
};

// Priorities for the AI Task event response results
enum EventResultPriorityType
{
	PRIORITY_IGNORED = -1, // This result is ignored and is considered invalid
	PRIORITY_DONT_CARE = 0, // Use if possible but in the end don't care if it's not used
	PRIORITY_LOW,
	PRIORITY_MEDIUM,
	PRIORITY_HIGH,
	PRIORITY_CRITICAL,
	PRIORITY_MANDATORY, // This priority is special and will emit errors if it can't be used or collides with another

	MAX_EVENT_RESULT_PRIORITY_TYPES
};

template <typename BotClass>
class TaskResultInterface
{
public:
	TaskResultInterface(TaskResultType type = TASK_CONTINUE, AITask<BotClass>* nextTask = nullptr, const char* reason = nullptr)
	{
		m_resulttype = type;
		m_next = nextTask;
		m_reason = reason;
	}

	TaskResultType GetType() const { return m_resulttype; }
	bool IsContinue() const { return m_resulttype == TASK_CONTINUE; }
	bool IsPause() const { return m_resulttype == TASK_PAUSE; }
	bool IsSwitch() const { return m_resulttype == TASK_SWITCH; }
	bool IsDone() const { return m_resulttype == TASK_DONE; }
	bool IsMaintain() const { return m_resulttype == TASK_MAINTAIN; }
	// Returns true if a change is requested. (A change can be a pause, a switch or the task ending)
	bool IsRequestingChange() const
	{
		switch (m_resulttype)
		{
		case TASK_CONTINUE:
			return false;
		case TASK_PAUSE:
			[[fallthrough]];
		case TASK_SWITCH:
			[[fallthrough]];
		case TASK_DONE:
			return true;
		case TASK_MAINTAIN:
			[[fallthrough]];
		case MAX_TASK_TYPES:
			[[fallthrough]];
		default:
			return false;
		}
	}

	const bool HasNextTask() const { return m_next != nullptr; }
	AITask<BotClass>* GetNextTask() const { return m_next; }

	const char* GetReason() const { return m_reason; }

	const char* GetTypeName() const
	{
		switch (m_resulttype)
		{
		case TASK_CONTINUE:
			return "CONTINUE";
		case TASK_PAUSE:
			return "PAUSE";
		case TASK_SWITCH:
			return "SWITCH";
		case TASK_DONE:
			return "DONE";
		case TASK_MAINTAIN:
			return "MAINTAIN";
		case MAX_TASK_TYPES:
			[[fallthrough]];
		default:
			return "INVALID TASK TYPE";
		}
	}

	// Discard this result, deletes the stored task if any
	void DiscardResult()
	{
		if (m_next != nullptr)
		{
			delete m_next;
			m_next = nullptr;
		}
	}

	// Sets the next task to NULL without deleting it.
	void ClearNextTask()
	{
		m_next = nullptr;
	}

private:
	TaskResultType m_resulttype; // Task result type
	AITask<BotClass>* m_next; // Optional pointer to another AI Task if needed for the given result (pause and switch)
	const char* m_reason; // Reason for this change (for debugging the AI behavior)
};

template <typename BotClass>
class TaskResult : public TaskResultInterface<BotClass>
{
public:
	TaskResult(TaskResultType type = TASK_CONTINUE, AITask<BotClass>* nextTask = nullptr, const char* reason = nullptr) :
		TaskResultInterface<BotClass>(type, nextTask, reason)
	{
	}
};

template <typename BotClass>
class TaskEventResponseResult : public TaskResultInterface<BotClass>
{
public:
	TaskEventResponseResult(EventResultPriorityType priority = PRIORITY_DONT_CARE, TaskResultType type = TASK_CONTINUE, AITask<BotClass>* nextTask = nullptr, const char* reason = nullptr) : TaskResultInterface<BotClass>(type, nextTask, reason)
	{
		m_priority = priority;
	}

	EventResultPriorityType GetPriority() const { return m_priority; }

	const char* GetPriorityTypeName() const
	{
		switch (m_priority)
		{
		case PRIORITY_IGNORED:
			return "IGNORED";
		case PRIORITY_DONT_CARE:
			return "DONT CARE";
		case PRIORITY_LOW:
			return "LOW";
		case PRIORITY_MEDIUM:
			return "MEDIUM";
		case PRIORITY_HIGH:
			return "HIGH";
		case PRIORITY_CRITICAL:
			return "CRITICAL";
		case PRIORITY_MANDATORY:
			return "MANDATORY";
		case MAX_EVENT_RESULT_PRIORITY_TYPES:
			[[fallthrough]];
		default:
			return "INVALID EVENT PRIORITY TYPE";
		}
	}

private:
	EventResultPriorityType m_priority;
};


/**
 * @brief AI Task Manager is the root of the AI Task system. It act as a container for all running tasks.
 * @tparam BotClass Class of the bot
*/
template <typename BotClass>
class AITaskManager : public IEventListener, public IDecisionQuery
{
public:
	AITaskManager(AITask<BotClass>* initialTask);
	~AITaskManager() override;

	std::vector<IEventListener*>* GetListenerVector() override;

	bool IsRunningTasks() const { return m_task != nullptr; }

	void Reset(AITask<BotClass>* task);
	void Update(BotClass* bot);

	// Gets the task debug string. Returns NULL if not running a task.
	const char* GetTaskDebugString() const;

	// Notify that a task has ended, add it to the list of tasks for deallocation
	void NotifyTaskEnd(AITask<BotClass>* task) { m_taskbin.push_back(task); }

	template <typename Result, auto Func, typename ...Args>
	inline Result PropagateDecisionQuery(const Result& defaultValue, Args&&... _args)
	{
		Result __result = defaultValue;

		if (m_task)
		{
			AITask<BotClass>* __respondingTask = nullptr;
			for (__respondingTask = m_task; __respondingTask->GetNextTask() != nullptr; __respondingTask = __respondingTask->GetNextTask()) {}

			while (__respondingTask != nullptr && __result == defaultValue)
			{
				AITask<BotClass>* __previousTask = __respondingTask->GetPreviousTask();
				while (__respondingTask != nullptr && __result == defaultValue)
				{
					__result = std::invoke(Func, __respondingTask, std::forward<Args>(_args)...);
					__respondingTask = __respondingTask->GetTaskBelowMe();
				}

				__respondingTask = __previousTask;
			}
		}

		return __result;
	}

	QueryAnswerType ShouldAttack(CBaseBot* me, const CKnownEntity* them) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldAttack>(QueryAnswerType::ANSWER_UNDEFINED, me, them);
	}

	QueryAnswerType ShouldSeekAndDestroy(CBaseBot* me, const CKnownEntity* them) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldSeekAndDestroy>(QueryAnswerType::ANSWER_UNDEFINED, me, them);
	}

	QueryAnswerType ShouldPickup(CBaseBot* me, CBaseEntity* item) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldPickup>(QueryAnswerType::ANSWER_UNDEFINED, me, item);
	}

	QueryAnswerType ShouldHurry(CBaseBot* me) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldHurry>(QueryAnswerType::ANSWER_UNDEFINED, me);
	}

	QueryAnswerType ShouldRetreat(CBaseBot* me) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldRetreat>(QueryAnswerType::ANSWER_UNDEFINED, me);
	}

	QueryAnswerType IsIgnoringMapObjectives(CBaseBot* me) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::IsIgnoringMapObjectives>(QueryAnswerType::ANSWER_UNDEFINED, me);
	}

	QueryAnswerType IsBlocker(CBaseBot* me, CBaseEntity* blocker, const bool any = false) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::IsBlocker>(QueryAnswerType::ANSWER_UNDEFINED, me, blocker, any);
	}

	const CKnownEntity* SelectTargetThreat(CBaseBot* me, const CKnownEntity* threat1, const CKnownEntity* threat2) override
	{
		const CKnownEntity* result = nullptr;

		if (m_task)
		{
			AITask<BotClass>* respondingTask = nullptr;
			for (respondingTask = m_task; respondingTask->GetNextTask() != nullptr; respondingTask = respondingTask->GetNextTask()) {}

			while (respondingTask != nullptr && result == nullptr)
			{
				AITask<BotClass>* previousTask = respondingTask->GetPreviousTask();
				while (respondingTask != nullptr && result == nullptr)
				{
					result = respondingTask->SelectTargetThreat(me, threat1, threat2);
					respondingTask = respondingTask->GetTaskBelowMe();
				}

				respondingTask = previousTask;
			}
		}

		return result;
	}

	Vector GetTargetAimPos(CBaseBot* me, CBaseEntity* entity, DesiredAimSpot desiredAim = AIMSPOT_NONE) override
	{
		Vector result = vec3_origin;

		if (m_task)
		{
			AITask<BotClass>* respondingTask = nullptr;
			for (respondingTask = m_task; respondingTask->GetNextTask() != nullptr; respondingTask = respondingTask->GetNextTask()) {}

			while (respondingTask != nullptr && result == vec3_origin)
			{
				AITask<BotClass>* previousTask = respondingTask->GetPreviousTask();
				while (respondingTask != nullptr && result == vec3_origin)
				{
					result = respondingTask->GetTargetAimPos(me, entity, desiredAim);
					respondingTask = respondingTask->GetTaskBelowMe();
				}

				respondingTask = previousTask;
			}
		}

		return result;
	}

	Vector GetAimPosition(CBaseBot* me, const Vector& pos, botweapons::AttackType attacktype = botweapons::AttackType::MAX_ATTACK_TYPES) override
	{
		Vector result = vec3_origin;

		if (m_task)
		{
			AITask<BotClass>* respondingTask = nullptr;
			for (respondingTask = m_task; respondingTask->GetNextTask() != nullptr; respondingTask = respondingTask->GetNextTask()) {}

			while (respondingTask != nullptr && result == vec3_origin)
			{
				AITask<BotClass>* previousTask = respondingTask->GetPreviousTask();
				while (respondingTask != nullptr && result == vec3_origin)
				{
					result = respondingTask->GetAimPosition(me, pos, attacktype);
					respondingTask = respondingTask->GetTaskBelowMe();
				}

				respondingTask = previousTask;
			}
		}

		return result;
	}

	QueryAnswerType IsReady(CBaseBot* me) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::IsReady>(QueryAnswerType::ANSWER_UNDEFINED, me);
	}

	QueryAnswerType ShouldAssistTeammate(CBaseBot* me, CBaseEntity* teammate) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldAssistTeammate>(QueryAnswerType::ANSWER_UNDEFINED, me, teammate);
	}

	QueryAnswerType ShouldSwitchToWeapon(CBaseBot* me, const CBotWeapon* weapon) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldSwitchToWeapon>(QueryAnswerType::ANSWER_UNDEFINED, me, weapon);
	}

	bool IsRunningPluginCommand() override
	{
		return PropagateDecisionQuery<bool, &AITask<BotClass>::IsRunningPluginCommand>(false);
	}

	QueryAnswerType ShouldScopeWithWeapon(CBaseBot* me, const CBotWeapon* activeWeapon, const bool wantstoscope, const bool isscoped) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::ShouldScopeWithWeapon>(QueryAnswerType::ANSWER_UNDEFINED, me, activeWeapon, wantstoscope, isscoped);
	}

	QueryAnswerType IsCompletingObjective(CBaseBot* me, int objectiveID, const std::any& data) override
	{
		return PropagateDecisionQuery<QueryAnswerType, &AITask<BotClass>::IsCompletingObjective>(QueryAnswerType::ANSWER_UNDEFINED, me, objectiveID, data);
	}

private:
	friend class AITask<BotClass>;

	AITask<BotClass>* m_task; // The first task in the list
	std::vector<AITask<BotClass>*> m_taskbin; // Trash bin for dead tasks
	std::vector<IEventListener*> m_listeners; // Event listeners
	BotClass* m_bot;

	void CleanUpDeadTasks();
};

template<typename BotClass>
inline AITaskManager<BotClass>::AITaskManager(AITask<BotClass>* initialTask)
{
	m_task = initialTask;
	m_taskbin.reserve(16);
	m_listeners.reserve(2);
	m_bot = nullptr;

	m_listeners.push_back(m_task);
}

template<typename BotClass>
inline AITaskManager<BotClass>::~AITaskManager()
{
	delete m_task;

	for (auto task : m_taskbin)
	{
		delete task;
	}

	m_taskbin.clear();
	m_listeners.clear();
}

template<typename BotClass>
inline std::vector<IEventListener*>* AITaskManager<BotClass>::GetListenerVector()
{
	m_listeners.clear();
	
	if (m_task == nullptr)
	{
		return nullptr;
	}

	m_listeners.push_back(m_task); // always refresh before sending

	return &m_listeners;
}

template<typename BotClass>
inline void AITaskManager<BotClass>::Reset(AITask<BotClass>* task)
{
	delete m_task;
	CleanUpDeadTasks();

	m_task = task;

	m_listeners.clear();

	if (m_task != nullptr)
	{
		m_listeners.push_back(m_task);
	}
}

template<typename BotClass>
inline void AITaskManager<BotClass>::Update(BotClass* bot)
{
	if (IsRunningTasks() == false)
	{
		return;
	}

	if (m_bot == nullptr) { m_bot = bot; }

	if (bot->IsDebugging(BOTDEBUG_TASKS))
	{
		bot->DebugDisplayText(m_task->DebugString());
	}

	m_task = m_task->RunTask(bot, this, m_task->ProcessTaskUpdate(bot, this));

	CleanUpDeadTasks();
}

template<typename BotClass>
inline const char* AITaskManager<BotClass>::GetTaskDebugString() const
{
	if (!IsRunningTasks())
	{
		return "";
	}

	return m_task->DebugString();
}

template<typename BotClass>
inline void AITaskManager<BotClass>::CleanUpDeadTasks()
{
	for (auto task : m_taskbin)
	{
		delete task;
	}

	m_taskbin.clear();
}

template <typename BotClass>
class AITask : public IEventListener, public IDecisionQuery
{
public:
	AITask();
	~AITask() override;

	/**
	 * @brief Gets the bot running this task. Will be NULL if called before the task has started.
	 * @return Bot pointer.
	 */
	BotClass* GetBot() const { return m_bot; }
	// Returns true if the task has started.
	bool HasStarted() const { return m_hasStarted; }
	// Returns true if the task is paused.
	bool IsPaused() const { return m_isPaused; }

	/**
	 * @brief Called when the task is starting
	 * @param bot Bot performing this task
	 * @param pastTask Previous task or NULL if none
	 * @return Task result
	*/
	virtual TaskResult<BotClass> OnTaskStart(BotClass* bot, AITask<BotClass>* pastTask) { return Continue(); }
	/**
	 * @brief Called when running the task
	 * @param bot Bot performing this task
	 * @return Task result
	*/
	virtual TaskResult<BotClass> OnTaskUpdate(BotClass* bot) { return Continue(); }
	/**
	 * @brief Called when ending the task
	 * @param bot Bot performing this task
	 * @param nextTask Task that will replace this or NULL if none
	*/
	virtual void OnTaskEnd(BotClass* bot, AITask<BotClass>* nextTask) {}
	/**
	 * @brief Called when pausing this task for another task
	 * @param bot Bot performing this task
	 * @param nextTask Task that will run instead of the current task
	 * @return true if this task should be kept, false if it should end and be destroyed
	*/
	virtual bool OnTaskPause(BotClass* bot, AITask<BotClass>* nextTask) { return true; }
	/**
	 * @brief Called when resuming a paused task
	 * @param bot Bot performing this task
	 * @param pastTask Task that was running in place of this one
	 * @return Task result
	*/
	virtual TaskResult<BotClass> OnTaskResume(BotClass* bot, AITask<BotClass>* pastTask) { return Continue(); }

	// Task display name for debugging
	virtual const char* GetName() const = 0;

	const char* DebugString() const;
	char* BuildDebugString(char* name, const AITask<BotClass>* task) const;

	// These functions are used to trigger a state change on a Task.
	
	/**
	 * @brief Keep the current task running.
	 * @return Task result.
	 */
	[[nodiscard]] TaskResult<BotClass> Continue() const;
	/**
	 * @brief Switch to a new task, the current task will be destroyed
	 * @param newTask Task to switch to.
	 * @param reason Result reason. (Printed to console when debugging is enabled).
	 * @return Task result.
	 */
	[[nodiscard]] TaskResult<BotClass> SwitchTo(AITask<BotClass>* newTask, const char* reason) const;
	/**
	 * @brief Puts the current task on pause and begin running another one on it's place, the current task will be kept and returned to when the new task ends.
	 * @param newTask Task to start running.
	 * @param reason Result reason. (Printed to console when debugging is enabled).
	 * @return Task result.
	 */
	[[nodiscard]] TaskResult<BotClass> PauseFor(AITask<BotClass>* newTask, const char* reason) const;
	/**
	 * @brief Ends (stop running) the current task.
	 * The task object is automatically deleted.
	 * @param reason Result reason. (Printed to console when debugging is enabled).
	 * @return Task result.
	 */
	[[nodiscard]] TaskResult<BotClass> Done(const char* reason) const;
	/**
	 * @brief Try to keep the current task running. This is the default answer for events.
	 * Paused tasks will respond to the current event.
	 * @param priority Event response priority, the response with the highest priority is selected.
	 * @return Task event response result.
	 */
	[[nodiscard]] TaskEventResponseResult<BotClass> TryContinue(EventResultPriorityType priority = PRIORITY_DONT_CARE) const;
	/**
	 * @brief Try to switch to the given task.
	 * @param task Task to replace the current task.
	 * @param priority Event response priority, the response with the highest priority is selected.
	 * @param reason Result reason. (Printed to console when debugging is enabled).
	 * @return Task event response result.
	 */
	[[nodiscard]] TaskEventResponseResult<BotClass> TrySwitchTo(AITask<BotClass>* task, EventResultPriorityType priority = PRIORITY_DONT_CARE, const char* reason = nullptr) const;
	/**
	 * @brief Try to pause the current task and start another task on top of the current one.
	 * @param task Task to be started on top of the current task.
	 * @param priority Event response priority, the response with the highest priority is selected.
	 * @param reason Result reason. (Printed to console when debugging is enabled).
	 * @return Task event response result.
	 */
	[[nodiscard]] TaskEventResponseResult<BotClass> TryPauseFor(AITask<BotClass>* task, EventResultPriorityType priority = PRIORITY_DONT_CARE, const char* reason = nullptr) const;
	/**
	 * @brief Try to end the current task. The task will be deleted automatically.
	 * @param priority Event response priority, the response with the highest priority is selected.
	 * @param reason Result reason. (Printed to console when debugging is enabled).
	 * @return Task event response result.
	 */
	[[nodiscard]] TaskEventResponseResult<BotClass> TryDone(EventResultPriorityType priority = PRIORITY_DONT_CARE, const char* reason = nullptr) const;
	/**
	 * @brief Try to maintain the curernt task running. Tasks below this one won't respond to events.
	 * @param priority Event response priority, the response with the highest priority is selected.
	 * @return Task event response result.
	 */
	[[nodiscard]] TaskEventResponseResult<BotClass> TryToMaintain(EventResultPriorityType priority = PRIORITY_DONT_CARE) const;

	/**
	 * @brief Converts a standard task result to an event response result.
	 * @param priority Event response priority
	 * @param result Task result to convert.
	 * @return Event response result.
	 */
	[[nodiscard]] TaskEventResponseResult<BotClass> ConvertTaskResultToEventResponseResult(EventResultPriorityType priority, TaskResult<BotClass>& result) const;

	/*
	* Event functions. Override these to respond to an event.
	* Defaults to TryContinue which allows events to be passed to other tasks.
	* Any other result will block the propagation.
	*/

	virtual TaskEventResponseResult<BotClass> OnDebugMoveToCommand(BotClass* bot, const Vector& moveTo) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnNavAreaChanged(BotClass* bot, CNavArea* oldArea, CNavArea* newArea) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnStuck(BotClass* bot) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnUnstuck(BotClass* bot) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnMoveToFailure(BotClass* bot, CPath* path, IEventListener::MovementFailureType reason) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnMoveToSuccess(BotClass* bot, CPath* path) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnContact(BotClass* bot, CBaseEntity* pOther) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnIgnited(BotClass* bot, const CTakeDamageInfo& info) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnInjured(BotClass* bot, const CTakeDamageInfo& info) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnKilled(BotClass* bot, const CTakeDamageInfo& info) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnOtherKilled(BotClass* bot, CBaseEntity* pVictim, const CTakeDamageInfo& info) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnSight(BotClass* bot, CBaseEntity* subject) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnLostSight(BotClass* bot, CBaseEntity* subject) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnSound(BotClass* bot, CBaseEntity* source, const Vector& position, SoundType type, const float maxRadius) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnRoundStateChanged(BotClass* bot) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnFlagTaken(BotClass* bot, CBaseEntity* player) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnFlagDropped(BotClass* bot, CBaseEntity* player) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnControlPointCaptured(BotClass* bot, CBaseEntity* point) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnControlPointLost(BotClass* bot, CBaseEntity* point) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnControlPointContested(BotClass* bot, CBaseEntity* point) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnWeaponEquip(BotClass* bot, CBaseEntity* weapon) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnVoiceCommand(BotClass* bot, CBaseEntity* subject, int command) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnTruceChanged(BotClass* bot, const bool enabled) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnSquadEvent(BotClass* bot, SquadEventType evtype) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnObjectSapped(BotClass* bot, CBaseEntity* owner, CBaseEntity* saboteur) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnGameEvent(BotClass* bot, const IGameEvent* event, void* moddata) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnBombPlanted(BotClass* bot, const Vector& position, const int teamIndex, CBaseEntity* player, CBaseEntity* ent) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnBombDefused(BotClass* bot, const Vector& position, const int teamIndex, CBaseEntity* player, CBaseEntity* ent) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnDangerousEntityChanged(BotClass* bot, CBaseEntity* newent, CBaseEntity* oldent) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnCustomModEvent(BotClass* bot, const int id, const std::any& data) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnPluginCommand(BotClass* bot, PluginCommandTypes type, const PluginCommandData& data) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnGoingToTheObjective(BotClass* bot, CBaseBot* other, int objectiveID, const std::any& data) { return TryContinue(); }
	virtual TaskEventResponseResult<BotClass> OnReachedObjective(BotClass* bot, CBaseBot* other, int objectiveID, const std::any& data) { return TryContinue(); }

	/**
	 * @brief The task that comes after this
	 * @return NULL for none or pointer to a task that will be added after this task
	*/
	virtual AITask<BotClass>* InitialNextTask(BotClass* bot) { return nullptr; }

	// Gets the previous task in the list.
	AITask<BotClass>* GetPreviousTask() const { return m_prevTask; }
	// Gets the next task in the list.
	AITask<BotClass>* GetNextTask() const { return m_nextTask; }
	// Gets the task above me in the stack.
	AITask<BotClass>* GetTaskAboveMe() const { return m_topTask; }
	// Gets the task below me in the stack.
	AITask<BotClass>* GetTaskBelowMe() const { return m_bottomTask; }

protected:
	/**
	 * @brief (Experimental) Starts a new Next task for this task.
	 * 
	 * New tasks will be rejected if a replacement is already pending or a next taska already exists.
	 * @param bot 
	 * @param newTask Task to become the new next task.
	 * @param reason Reason for debugging
	 */
	void StartNewNextTask(BotClass* bot, AITask<BotClass>* newTask, const char* reason)
	{
		if (newTask != nullptr && this->m_hasStarted && this->m_nextTask == nullptr && this->m_replacementNextTask == nullptr)
		{
			if (bot->IsDebugging(BOTDEBUG_TASKS))
			{
				bot->DebugPrintToConsole(152, 251, 152, "%s TASK %s START NEW NEXT TASK: ACCEPTED NEW TASK %s. REASON: %s \n", bot->GetDebugIdentifier(), this->GetName(), newTask->GetName(), reason);
			}

			this->m_replacementNextTask = newTask;
			return;
		}

		if (bot->IsDebugging(BOTDEBUG_TASKS))
		{
			bot->DebugPrintToConsole(255, 105, 180, "%s TASK %s START NEW NEXT TASK: REJECTING NEW TASK \n", bot->GetDebugIdentifier(), this->GetName());
		}

		delete newTask; // reject it
	}

	// Returns true if this task or another task from the stack gave an answer to an event.
	bool HasAnsweredEvent() const { return m_hasAnsweredEvent; }

private:
	friend class AITaskManager<BotClass>;
	AITaskManager<BotClass>* m_manager;
	AITask<BotClass>* m_prevTask; // previous task on the list
	AITask<BotClass>* m_nextTask; // next task on the list
	AITask<BotClass>* m_topTask; // top of the stack
	AITask<BotClass>* m_bottomTask; // bottom of the stack
	AITask<BotClass>* m_replacementNextTask; // New task to become my next task
	BotClass* m_bot;
	std::vector<IEventListener*> m_listener; // Event Listeners
	mutable TaskEventResponseResult<BotClass> m_pendingEventResult;
	bool m_hasStarted;
	bool m_isPaused;
	bool m_hasAnsweredEvent; // keeps track if this or any task from the stack has answered the current event.

#ifdef EXT_DEBUG
	std::string m_debugName;
#endif

	// Sets if this task or another from the stack has given an answer to the current event being propagated.
	void SetEventAnswerState(bool state) { m_hasAnsweredEvent = state; }

	// Macros to help with repetitive code for event propagation between tasks

#define PROPAGATE_TASK_EVENT_WITH_NO_ARGS(EFUNC)						\
	if (m_hasStarted == false)											\
	{																	\
		return;															\
	}																	\
																		\
	AITask<BotClass>*__task = this;										\
	TaskEventResponseResult<BotClass> __eventResult;					\
	this->SetEventAnswerState(false);									\
																		\
	while (__task != nullptr)											\
	{																	\
		if (m_bot && m_bot->IsDebugging(BOTDEBUG_EVENTS))				\
		{																\
			m_bot->DebugPrintToConsole(BOTDEBUG_EVENTS, 100, 100, 100, "%s (%s) RECEIVED EVENT %s \n", m_bot->GetDebugIdentifier(), __task->GetName(), #EFUNC); \
		}																\
																		\
		__eventResult = __task->EFUNC(m_bot);							\
																		\
		if (__eventResult.IsContinue() == false) {						\
																		\
				break;													\
		}																\
																		\
				__task = __task->GetTaskBelowMe();						\
	}																	\
																		\
	if (__task)															\
	{																	\
																		\
		if (m_bot && __eventResult.IsRequestingChange() && m_bot->IsDebugging(BOTDEBUG_TASKS)) \
		{																						\
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", m_bot->GetDebugIdentifier()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", __task->GetName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 0, "responded to EVENT %s with ", #EFUNC); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "%s %s ", __eventResult.GetTypeName(), __eventResult.GetNextTask() ? __eventResult.GetNextTask()->GetName() : ""); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 100, 255, 0, "result PRIORITY (%s) ", __eventResult.GetPriorityTypeName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 0, 255, 0, "(%s) \n", __eventResult.GetReason() ? __eventResult.GetReason() : ""); \
		}																\
																		\
																		\
		__task->UpdatePendingEventResult(__eventResult);				\
		this->SetEventAnswerState(true);								\
	}																	\
																		\
	IEventListener::EFUNC();											\

#define PROPAGATE_TASK_EVENT_WITH_1_ARGS(EFUNC, ARG1)					\
	if (m_hasStarted == false)											\
	{																	\
		return;															\
	}																	\
																		\
	AITask<BotClass>*__task = this;										\
	TaskEventResponseResult<BotClass> __eventResult;					\
	this->SetEventAnswerState(false);									\
																		\
	while (__task != nullptr)											\
	{																	\
		if (m_bot && m_bot->IsDebugging(BOTDEBUG_EVENTS))				\
		{																\
			m_bot->DebugPrintToConsole(BOTDEBUG_EVENTS, 100, 100, 100, "%s (%s) RECEIVED EVENT %s \n", m_bot->GetDebugIdentifier(), __task->GetName(), #EFUNC); \
		}																\
		__eventResult = __task->EFUNC(m_bot, ARG1);						\
																		\
		if (__eventResult.IsContinue() == false) {						\
																		\
				break;													\
		}																\
																		\
				__task = __task->GetTaskBelowMe();						\
	}																	\
																		\
	if (__task)															\
	{																	\
																		\
		if (m_bot && __eventResult.IsRequestingChange() && m_bot->IsDebugging(BOTDEBUG_TASKS)) \
		{																						\
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", m_bot->GetDebugIdentifier()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", __task->GetName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 0, "responded to EVENT %s with ", #EFUNC); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "%s %s ", __eventResult.GetTypeName(), __eventResult.GetNextTask() ? __eventResult.GetNextTask()->GetName() : ""); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 100, 255, 0, "result PRIORITY (%s) ", __eventResult.GetPriorityTypeName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 0, 255, 0, "(%s) \n", __eventResult.GetReason() ? __eventResult.GetReason() : ""); \
		}																\
																		\
		__task->UpdatePendingEventResult(__eventResult);				\
		this->SetEventAnswerState(true);								\
	}																	\
																		\
	IEventListener::EFUNC(ARG1);										\

#define PROPAGATE_TASK_EVENT_WITH_2_ARGS(EFUNC, ARG1, ARG2)				\
	if (m_hasStarted == false)											\
	{																	\
		return;															\
	}																	\
																		\
	AITask<BotClass>*__task = this;										\
	TaskEventResponseResult<BotClass> __eventResult;					\
	this->SetEventAnswerState(false);									\
																		\
	while (__task != nullptr)											\
	{																	\
		if (m_bot && m_bot->IsDebugging(BOTDEBUG_EVENTS))				\
		{																\
			m_bot->DebugPrintToConsole(BOTDEBUG_EVENTS, 100, 100, 100, "%s (%s) RECEIVED EVENT %s \n", m_bot->GetDebugIdentifier(), __task->GetName(), #EFUNC); \
		}																\
		__eventResult = __task->EFUNC(m_bot, ARG1, ARG2);				\
																		\
		if (__eventResult.IsContinue() == false) {						\
																		\
				break;													\
		}																\
																		\
				__task = __task->GetTaskBelowMe();						\
	}																	\
																		\
	if (__task)															\
	{																	\
																		\
		if (m_bot && __eventResult.IsRequestingChange() && m_bot->IsDebugging(BOTDEBUG_TASKS)) \
		{																						\
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", m_bot->GetDebugIdentifier()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", __task->GetName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 0, "responded to EVENT %s with ", #EFUNC); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "%s %s ", __eventResult.GetTypeName(), __eventResult.GetNextTask() ? __eventResult.GetNextTask()->GetName() : ""); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 100, 255, 0, "result PRIORITY (%s) ", __eventResult.GetPriorityTypeName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 0, 255, 0, "(%s) \n", __eventResult.GetReason() ? __eventResult.GetReason() : ""); \
		}																\
																		\
		__task->UpdatePendingEventResult(__eventResult);				\
	}																	\
																		\
	IEventListener::EFUNC(ARG1, ARG2);									\

#define PROPAGATE_TASK_EVENT_WITH_3_ARGS(EFUNC, ARG1, ARG2, ARG3)		\
	if (m_hasStarted == false)											\
	{																	\
		return;															\
	}																	\
																		\
	AITask<BotClass>*__task = this;										\
	TaskEventResponseResult<BotClass> __eventResult;					\
	this->SetEventAnswerState(false);									\
																		\
	while (__task != nullptr)											\
	{																	\
		if (m_bot && m_bot->IsDebugging(BOTDEBUG_EVENTS))				\
		{																\
			m_bot->DebugPrintToConsole(BOTDEBUG_EVENTS, 100, 100, 100, "%s (%s) RECEIVED EVENT %s \n", m_bot->GetDebugIdentifier(), __task->GetName(), #EFUNC); \
		}																\
		__eventResult = __task->EFUNC(m_bot, ARG1, ARG2, ARG3);			\
																		\
		if (__eventResult.IsContinue() == false) {						\
																		\
				break;													\
		}																\
																		\
				__task = __task->GetTaskBelowMe();						\
	}																	\
																		\
	if (__task)															\
	{																	\
																		\
		if (m_bot && __eventResult.IsRequestingChange() && m_bot->IsDebugging(BOTDEBUG_TASKS)) \
		{																						\
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", m_bot->GetDebugIdentifier()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", __task->GetName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 0, "responded to EVENT %s with ", #EFUNC); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "%s %s ", __eventResult.GetTypeName(), __eventResult.GetNextTask() ? __eventResult.GetNextTask()->GetName() : ""); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 100, 255, 0, "result PRIORITY (%s) ", __eventResult.GetPriorityTypeName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 0, 255, 0, "(%s) \n", __eventResult.GetReason() ? __eventResult.GetReason() : ""); \
		}																\
																		\
		__task->UpdatePendingEventResult(__eventResult);				\
		this->SetEventAnswerState(true);								\
	}																	\
																		\
	IEventListener::EFUNC(ARG1, ARG2, ARG3);							\

#define PROPAGATE_TASK_EVENT_WITH_4_ARGS(EFUNC, ARG1, ARG2, ARG3, ARG4)	\
	if (m_hasStarted == false)											\
	{																	\
		return;															\
	}																	\
																		\
	AITask<BotClass>*__task = this;										\
	TaskEventResponseResult<BotClass> __eventResult;					\
	this->SetEventAnswerState(false);									\
																		\
	while (__task != nullptr)											\
	{																	\
		if (m_bot && m_bot->IsDebugging(BOTDEBUG_EVENTS))				\
		{																\
			m_bot->DebugPrintToConsole(BOTDEBUG_EVENTS, 100, 100, 100, "%s (%s) RECEIVED EVENT %s \n", m_bot->GetDebugIdentifier(), __task->GetName(), #EFUNC); \
		}																\
		__eventResult = __task->EFUNC(m_bot, ARG1, ARG2, ARG3, ARG4);	\
																		\
		if (__eventResult.IsContinue() == false) {						\
																		\
				break;													\
		}																\
																		\
				__task = __task->GetTaskBelowMe();						\
	}																	\
																		\
	if (__task)															\
	{																	\
																		\
		if (m_bot && __eventResult.IsRequestingChange() && m_bot->IsDebugging(BOTDEBUG_TASKS)) \
		{																						\
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", m_bot->GetDebugIdentifier()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", __task->GetName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 0, "responded to EVENT %s with ", #EFUNC); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "%s %s ", __eventResult.GetTypeName(), __eventResult.GetNextTask() ? __eventResult.GetNextTask()->GetName() : ""); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 100, 255, 0, "result PRIORITY (%s) ", __eventResult.GetPriorityTypeName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 0, 255, 0, "(%s) \n", __eventResult.GetReason() ? __eventResult.GetReason() : ""); \
		}																\
																		\
		__task->UpdatePendingEventResult(__eventResult);				\
		this->SetEventAnswerState(true);								\
	}																	\
																		\
	IEventListener::EFUNC(ARG1, ARG2, ARG3, ARG4);						\

#define PROPAGATE_TASK_EVENT_WITH_5_ARGS(EFUNC, ARG1, ARG2, ARG3, ARG4, ARG5)	\
	if (m_hasStarted == false)											\
	{																	\
		return;															\
	}																	\
																		\
	AITask<BotClass>*__task = this;										\
	TaskEventResponseResult<BotClass> __eventResult;					\
	this->SetEventAnswerState(false);									\
																		\
	while (__task != nullptr)											\
	{																	\
		if (m_bot && m_bot->IsDebugging(BOTDEBUG_EVENTS))				\
		{																\
			m_bot->DebugPrintToConsole(BOTDEBUG_EVENTS, 100, 100, 100, "%s (%s) RECEIVED EVENT %s \n", m_bot->GetDebugIdentifier(), __task->GetName(), #EFUNC); \
		}																\
		__eventResult = __task->EFUNC(m_bot, ARG1, ARG2, ARG3, ARG4, ARG5);	\
																		\
		if (__eventResult.IsContinue() == false) {						\
																		\
				break;													\
		}																\
																		\
				__task = __task->GetTaskBelowMe();						\
	}																	\
																		\
	if (__task)															\
	{																	\
																		\
		if (m_bot && __eventResult.IsRequestingChange() && m_bot->IsDebugging(BOTDEBUG_TASKS)) \
		{																						\
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", m_bot->GetDebugIdentifier()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", __task->GetName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 0, "responded to EVENT %s with ", #EFUNC); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "%s %s ", __eventResult.GetTypeName(), __eventResult.GetNextTask() ? __eventResult.GetNextTask()->GetName() : ""); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 100, 255, 0, "result PRIORITY (%s) ", __eventResult.GetPriorityTypeName()); \
			m_bot->DebugPrintToConsole(BOTDEBUG_TASKS, 0, 255, 0, "(%s) \n", __eventResult.GetReason() ? __eventResult.GetReason() : ""); \
		}																\
																		\
		__task->UpdatePendingEventResult(__eventResult);				\
		this->SetEventAnswerState(true);								\
	}																	\
																		\
	IEventListener::EFUNC(ARG1, ARG2, ARG3, ARG4, ARG5);				\


	std::vector<IEventListener*>* GetListenerVector() final
	{
		if (m_nextTask == nullptr)
		{
			// Either this or another task from the stack has given an answer to the current event.
			// Stop the propagation to avoid tasks from other stack from giving a response.
			if (HasAnsweredEvent())
			{
				return nullptr;
			}

			m_listener.clear();

			// See if any of the paused tasks on my stack has a next task set, if they do, pass that task to the loop
			for (AITask<BotClass>* task = GetTaskBelowMe(); task != nullptr; task = task->GetTaskBelowMe())
			{
				if (task->GetNextTask() != nullptr)
				{
					m_listener.push_back(task->GetNextTask());
				}
			}

			if (m_listener.empty())
			{
				return nullptr;
			}

			return &m_listener;
		}

		// Next task pointers might change so always refresh the list before sending
		m_listener.clear();
		m_listener.push_back(m_nextTask);

		// If neither this or other tasks from the stack gave an answer, allow it to propgate to any linked tasks from the stack.
		if (!HasAnsweredEvent())
		{
			// Also send the event to any paused tasks on my stack
			for (AITask<BotClass>* task = GetTaskBelowMe(); task != nullptr; task = task->GetTaskBelowMe())
			{
				if (task->GetNextTask() != nullptr)
				{
					m_listener.push_back(task->GetNextTask());
				}
			}
		}

		return &m_listener;
	}

	// If any task below me is done or switching to another task, then I am obsolete.
	bool IsObsolete() const
	{
		for (AITask<BotClass>* task = GetTaskBelowMe(); task != nullptr; task = task->GetTaskBelowMe())
		{
			if (task->m_pendingEventResult.IsDone() || task->m_pendingEventResult.IsSwitch())
			{
				return true;
			}
		}

		return false;
	}

	void ClearPendingEventResult() const
	{
		m_pendingEventResult = TryContinue(PRIORITY_IGNORED);
	}

	TaskResult<BotClass> ProcessPendingEvent()
	{
		if (m_pendingEventResult.IsRequestingChange())
		{
			TaskResult<BotClass> result(m_pendingEventResult.GetType(), m_pendingEventResult.GetNextTask(), m_pendingEventResult.GetReason());

			// clear event result
			ClearPendingEventResult();

			return result;
		}

		AITask<BotClass>* below = GetTaskBelowMe();

		while (below != nullptr)
		{
			if (below->m_pendingEventResult.IsPause())
			{
				TaskResult<BotClass> result(below->m_pendingEventResult.GetType(), below->m_pendingEventResult.GetNextTask(), below->m_pendingEventResult.GetReason());
				// clear the pending result of the task below me
				below->ClearPendingEventResult();
				return result;
			}

			below = below->GetTaskBelowMe();
		}

		return Continue();
	}

	void UpdatePendingEventResult(TaskEventResponseResult<BotClass>& result)
	{
		if (result.IsContinue() == true)
		{
			return;
		}

		if (result.GetPriority() >= m_pendingEventResult.GetPriority())
		{
#ifdef EXT_DEBUG
			if (m_pendingEventResult.GetPriority() == PRIORITY_MANDATORY)
			{
				META_CONPRINTF("[NAVBOT] %s::UpdatePendingEventResult PRIORITY_MANDATORY COLLISION! \n", GetName());
			}
#endif // EXT_DEBUG

			// We received a new result with higher priority, discard old result
			if (m_pendingEventResult.GetNextTask() != nullptr)
			{
				m_pendingEventResult.DiscardResult();
			}

			m_pendingEventResult = result;
		}
		else // New result has lower priority than the current one, just discard it
		{
			result.DiscardResult();
		}
	}

	AITask<BotClass>* RunTask(BotClass* bot, AITaskManager<BotClass>* manager, TaskResult<BotClass> result);

	TaskResult<BotClass> ProcessTaskStart(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* pastTask, AITask<BotClass>* belowTask);
	TaskResult<BotClass> ProcessTaskUpdate(BotClass* bot, AITaskManager<BotClass>* manager);
	void ProcessTaskEnd(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* nextTask);
	AITask<BotClass>* ProcessTaskPause(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* task);
	TaskResult<BotClass> ProcessTaskResume(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* task);

	void OnDebugMoveToCommand(const Vector& moveTo) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnDebugMoveToCommand, moveTo);
	}

	void OnNavAreaChanged(CNavArea* oldArea, CNavArea* newArea) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnNavAreaChanged, oldArea, newArea);
	}

	void OnStuck() final
	{
		PROPAGATE_TASK_EVENT_WITH_NO_ARGS(OnStuck);
	}

	void OnUnstuck() final
	{
		PROPAGATE_TASK_EVENT_WITH_NO_ARGS(OnUnstuck);
	}

	void OnMoveToFailure(CPath* path, IEventListener::MovementFailureType reason) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnMoveToFailure, path, reason);
	}

	void OnMoveToSuccess(CPath* path) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnMoveToSuccess, path);
	}

	void OnContact(CBaseEntity* pOther) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnContact, pOther);
	}

	void OnIgnited(const CTakeDamageInfo& info) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnIgnited, info);
	}

	void OnInjured(const CTakeDamageInfo& info) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnInjured, info);
	}

	void OnKilled(const CTakeDamageInfo& info) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnKilled, info);
	}

	void OnOtherKilled(CBaseEntity* pVictim, const CTakeDamageInfo& info) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnOtherKilled, pVictim, info);
	}

	void OnSight(CBaseEntity* subject) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnSight, subject);
	}

	void OnLostSight(CBaseEntity* subject) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnLostSight, subject);
	}

	void OnSound(CBaseEntity* source, const Vector& position, SoundType type, const float maxRadius) final
	{
		PROPAGATE_TASK_EVENT_WITH_4_ARGS(OnSound, source, position, type, maxRadius);
	}

	void OnRoundStateChanged() final
	{
		PROPAGATE_TASK_EVENT_WITH_NO_ARGS(OnRoundStateChanged);
	}

	void OnFlagTaken(CBaseEntity* player) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnFlagTaken, player);
	}

	void OnFlagDropped(CBaseEntity* player) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnFlagDropped, player);
	}

	void OnControlPointCaptured(CBaseEntity* point) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnControlPointCaptured, point);
	}

	void OnControlPointLost(CBaseEntity* point) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnControlPointLost, point);
	}

	void OnControlPointContested(CBaseEntity* point) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnControlPointContested, point);
	}

	void OnWeaponEquip(CBaseEntity* weapon) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnWeaponEquip, weapon);
	}

	void OnVoiceCommand(CBaseEntity* subject, int command) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnVoiceCommand, subject, command);
	}

	void OnTruceChanged(const bool enabled) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnTruceChanged, enabled);
	}

	void OnSquadEvent(SquadEventType evtype) final
	{
		PROPAGATE_TASK_EVENT_WITH_1_ARGS(OnSquadEvent, evtype);
	}

	void OnObjectSapped(CBaseEntity* owner, CBaseEntity* saboteur) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnObjectSapped, owner, saboteur);
	}

	void OnGameEvent(const IGameEvent* event, void* moddata) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnGameEvent, event, moddata);
	}

	void OnBombPlanted(const Vector& position, const int teamIndex, CBaseEntity* player, CBaseEntity* ent) final
	{
		PROPAGATE_TASK_EVENT_WITH_4_ARGS(OnBombPlanted, position, teamIndex, player, ent);
	}

	void OnBombDefused(const Vector& position, const int teamIndex, CBaseEntity* player, CBaseEntity* ent) final
	{
		PROPAGATE_TASK_EVENT_WITH_4_ARGS(OnBombDefused, position, teamIndex, player, ent);
	}

	void OnDangerousEntityChanged(CBaseEntity* newent, CBaseEntity* oldent) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnDangerousEntityChanged, newent, oldent);
	}

	void OnCustomModEvent(const int id, const std::any& data) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnCustomModEvent, id, data);
	}

	void OnPluginCommand(PluginCommandTypes type, const PluginCommandData& data) final
	{
		PROPAGATE_TASK_EVENT_WITH_2_ARGS(OnPluginCommand, type, data);
	}

	void OnGoingToTheObjective(CBaseBot* other, int objectiveID, const std::any& data) final
	{
		PROPAGATE_TASK_EVENT_WITH_3_ARGS(OnGoingToTheObjective, other, objectiveID, data);
	}

	void OnReachedObjective(CBaseBot* other, int objectiveID, const std::any& data) final
	{
		PROPAGATE_TASK_EVENT_WITH_3_ARGS(OnReachedObjective, other, objectiveID, data);
	}
};

template<typename BotClass>
inline AITask<BotClass>::AITask() : m_pendingEventResult(PRIORITY_IGNORED, TASK_CONTINUE, nullptr, nullptr)
{
	m_manager = nullptr;
	m_prevTask = nullptr;
	m_nextTask = nullptr;
	m_topTask = nullptr;
	m_bottomTask = nullptr;
	m_replacementNextTask = nullptr;
	m_bot = nullptr;
	m_hasStarted = false;
	m_isPaused = false;
	m_hasAnsweredEvent = false;
	m_listener.reserve(2);
}

template<typename BotClass>
inline AITask<BotClass>::~AITask()
{
	// If there is a task before me
	if (m_prevTask)
	{
		if (m_prevTask->m_nextTask == this)
		{
			// Update the next task of the task before me to a task that is below me
			m_prevTask->m_nextTask = m_bottomTask;
		}
	}

	AITask<BotClass>* iter = nullptr, * next = nullptr;
	for (iter = m_nextTask; iter != nullptr; iter = next)
	{
		next = iter->m_bottomTask;
		delete iter;
	}

	if (m_bottomTask)
	{
		// We're going away and is no longer above our below task
		m_bottomTask->m_topTask = nullptr;
	}

	// Any task above me is also going away
	delete m_topTask;

	// replacement task was not used, delete it
	delete m_replacementNextTask;

	m_pendingEventResult.DiscardResult();
	m_listener.clear();
}

template<typename BotClass>
inline const char* AITask<BotClass>::DebugString() const
{
	static char szdebug[256];

	szdebug[0] = '\0';

	auto root = this;
	while (root->m_prevTask)
	{
		root = root->m_prevTask;
	}

	return BuildDebugString(szdebug, root);
}

template<typename BotClass>
inline char* AITask<BotClass>::BuildDebugString(char* name, const AITask<BotClass>* task) const
{
	constexpr auto size = 256;

	ke::SafeStrcat(name, size, task->GetName());

	auto next = task->GetNextTask();
	if (next)
	{
		ke::SafeStrcat(name, size, "(");
		BuildDebugString(name, next);
		ke::SafeStrcat(name, size, ")");
	}

	auto below = task->GetTaskBelowMe();
	if (below)
	{
		ke::SafeStrcat(name, size, "<<");
		BuildDebugString(name, below);
	}

	return name;
}

template<typename BotClass>
inline TaskResult<BotClass> AITask<BotClass>::Continue() const
{
	return TaskResult<BotClass>(TASK_CONTINUE, nullptr, nullptr);
}

template<typename BotClass>
inline TaskResult<BotClass> AITask<BotClass>::SwitchTo(AITask<BotClass>* newTask, const char* reason) const
{
	return TaskResult<BotClass>(TASK_SWITCH, newTask, reason);
}

template<typename BotClass>
inline TaskResult<BotClass> AITask<BotClass>::PauseFor(AITask<BotClass>* newTask, const char* reason) const
{
	// Clear any pending events when pausing
	ClearPendingEventResult();
	return TaskResult<BotClass>(TASK_PAUSE, newTask, reason);
}

template<typename BotClass>
inline TaskResult<BotClass> AITask<BotClass>::Done(const char* reason) const
{
	return TaskResult<BotClass>(TASK_DONE, nullptr, reason);
}

template<typename BotClass>
inline TaskEventResponseResult<BotClass> AITask<BotClass>::TryContinue(EventResultPriorityType priority) const
{
	return TaskEventResponseResult<BotClass>(priority, TASK_CONTINUE, nullptr, nullptr);
}

template<typename BotClass>
inline TaskEventResponseResult<BotClass> AITask<BotClass>::TrySwitchTo(AITask<BotClass>* task, EventResultPriorityType priority, const char* reason) const
{
	return TaskEventResponseResult<BotClass>(priority, TASK_SWITCH, task, reason);
}

template<typename BotClass>
inline TaskEventResponseResult<BotClass> AITask<BotClass>::TryPauseFor(AITask<BotClass>* task, EventResultPriorityType priority, const char* reason) const
{
	return TaskEventResponseResult<BotClass>(priority, TASK_PAUSE, task, reason);
}

template<typename BotClass>
inline TaskEventResponseResult<BotClass> AITask<BotClass>::TryDone(EventResultPriorityType priority, const char* reason) const
{
	return TaskEventResponseResult<BotClass>(priority, TASK_DONE, nullptr, reason);
}

template<typename BotClass>
inline TaskEventResponseResult<BotClass> AITask<BotClass>::TryToMaintain(EventResultPriorityType priority) const
{
	return TaskEventResponseResult<BotClass>(priority, TASK_MAINTAIN, nullptr, nullptr);
}

template<typename BotClass>
inline TaskEventResponseResult<BotClass> AITask<BotClass>::ConvertTaskResultToEventResponseResult(EventResultPriorityType priority, TaskResult<BotClass>& result) const
{
	auto task = result.GetNextTask();
	result.ClearNextTask();
	return TaskEventResponseResult<BotClass>(priority, result.GetType(), task, result.GetReason());
}

template<typename BotClass>
inline AITask<BotClass>* AITask<BotClass>::RunTask(BotClass* bot, AITaskManager<BotClass>* manager, TaskResult<BotClass> result)
{
	AITask<BotClass>* newTask = result.GetNextTask();

#ifdef EXT_DEBUG
	this->m_debugName.assign(this->GetName());
#endif

	switch (result.GetType())
	{
	case TASK_PAUSE:
	{
		AITask<BotClass>* topTask = this;
		while (topTask->m_topTask != nullptr)
		{
			topTask = topTask->m_topTask;
		}

		if (bot->IsDebugging(BOTDEBUG_TASKS))
		{
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", bot->GetDebugIdentifier());
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, this->GetName());
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 150, 150, 200, " caused ");
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, topTask->GetName());
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 150, 150, 200, " to PAUSE for ");
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, newTask->GetName());

			if (result.GetReason())
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 150, 255, 150, " (%s)\n", result.GetReason());
			}
			else
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "\n");
			}
		}

		// Pause the task above us
		topTask = topTask->ProcessTaskPause(bot, manager, newTask);

		// Start the new task
		TaskResult<BotClass> startresult = newTask->ProcessTaskStart(bot, manager, topTask, topTask);

		return newTask->RunTask(bot, manager, startresult);
	}
	case TASK_SWITCH:
	{
		if (newTask == nullptr)
		{
			throw std::runtime_error("TASK_SWITCH result with NULL new task!");
		}

		if (bot->IsDebugging(BOTDEBUG_TASKS))
		{
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", bot->GetDebugIdentifier());

			if (this == newTask)
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 254, 254, 51, "START TASK ");
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, this->GetName());
			}
			else
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, this->GetName());
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 150, 150, 200, " SWITCH ");
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, newTask->GetName());
			}	

			if (result.GetReason())
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 150, 255, 150, " (%s)\n", result.GetReason());
			}
			else
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "\n");
			}
		}

		// We're changing tasks, end the current one
		this->ProcessTaskEnd(bot, manager, newTask);
		// And start the new one
		TaskResult<BotClass> startresult = newTask->ProcessTaskStart(bot, manager, this, this->m_bottomTask);

		if (this != newTask)
		{
			manager->NotifyTaskEnd(this);
		}

		return newTask->RunTask(bot, manager, startresult);
	}
	case TASK_DONE:
	{
		AITask<BotClass>* taskToResume = this->m_bottomTask;
		this->ProcessTaskEnd(bot, manager, taskToResume);

		if (bot->IsDebugging(BOTDEBUG_TASKS))
		{
			bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s ", bot->GetDebugIdentifier());

			if (taskToResume)
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "TASK DONE ");
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, this->GetName());
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 165, 0, " RESUME ");
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, taskToResume->GetName());
			}
			else
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, "TASK DONE ");
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, this->GetName());
			}

			if (result.GetReason())
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 150, 255, 150, " (%s)\n", result.GetReason());
			}
			else
			{
				bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "\n");
			}
		}

		// No task to resume, all tasks ended
		if (taskToResume == nullptr)
		{
			manager->NotifyTaskEnd(this);
			return nullptr;
		}

		TaskResult<BotClass> resumeresult = taskToResume->ProcessTaskResume(bot, manager, this);

		// send me to the trash list
		manager->NotifyTaskEnd(this);

		return taskToResume->RunTask(bot, manager, resumeresult);
	}
	case TASK_CONTINUE:
		[[fallthrough]];
	case TASK_MAINTAIN:
	{
		if (this->m_replacementNextTask)
		{
			if (bot->IsDebugging(BOTDEBUG_TASKS))
			{
				bot->DebugPrintToConsole(152, 251, 152, "%s TASK %s STARTING REPLACEMENT NEXT TASK: %s \n", bot->GetDebugIdentifier(), this->GetName(), this->m_replacementNextTask->GetName());
			}

			this->m_nextTask = this->m_replacementNextTask;
			this->m_nextTask->ProcessTaskStart(bot, manager, nullptr, nullptr);
			this->m_nextTask->m_prevTask = this;
			this->m_replacementNextTask = nullptr;
		}

		return this;
	}
	default:
		throw std::runtime_error("Unknown Task Result Type!");
		break;
	}

	return nullptr;
}

template<typename BotClass>
inline TaskResult<BotClass> AITask<BotClass>::ProcessTaskStart(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* pastTask, AITask<BotClass>* belowTask)
{
	m_hasStarted = true;
	m_bot = bot;
	m_manager = manager;

	if (bot->IsDebugging(BOTDEBUG_TASKS))
	{
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s", bot->GetDebugIdentifier());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 165, 0, " STARTING ");
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, GetName());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, " \n");
	}

	// Maintain the task list
	if (pastTask)
	{
		m_prevTask = pastTask->m_prevTask;
	}

	if (m_prevTask)
	{
		m_prevTask->m_nextTask = this;
	}

	m_bottomTask = belowTask;
	if (belowTask) // if there is a task below us, then place us on top of that task
	{
		belowTask->m_topTask = this;
	}

	m_topTask = nullptr;

	m_nextTask = InitialNextTask(bot);
	if (m_nextTask)
	{
		// Build Task list
		m_nextTask->m_prevTask = this;
		m_nextTask->RunTask(bot, manager, SwitchTo(m_nextTask, "Starting next task in list."));
	}

	// Start ourself
	TaskResult<BotClass> result = OnTaskStart(m_bot, pastTask);

	return result;
}

template<typename BotClass>
inline TaskResult<BotClass> AITask<BotClass>::ProcessTaskUpdate(BotClass* bot, AITaskManager<BotClass>* manager)
{
	if (IsObsolete())
	{
		return Done("Current task is obsolete");
	}

	if (m_hasStarted == false)
	{
		return SwitchTo(this, "Starting Task");
	}

	TaskResult<BotClass> eventResult = ProcessPendingEvent();
	// Answer to an event
	if (eventResult.IsContinue() == false)
	{
		return eventResult;
	}

	// If we have a next task, call update on it first
	if (m_nextTask)
	{
		m_nextTask = m_nextTask->RunTask(bot, manager, m_nextTask->ProcessTaskUpdate(bot, manager));
	}

	// Update me
	TaskResult<BotClass> myresult = OnTaskUpdate(bot);
	return myresult;
}

template<typename BotClass>
inline void AITask<BotClass>::ProcessTaskEnd(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* nextTask)
{
	if (m_hasStarted == false)
	{
		return; // we never started anyways
	}

	if (bot->IsDebugging(BOTDEBUG_TASKS))
	{
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s", bot->GetDebugIdentifier());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 0, 0, " ENDING ");
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, GetName());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, " \n");
	}

	m_hasStarted = false;

	// notify the other tasks on the list that we're ending
	AITask<BotClass>* iter = nullptr, * next = nullptr;
	for (iter = m_nextTask; iter != nullptr; iter = next)
	{
		next = iter->m_bottomTask;
		iter->ProcessTaskEnd(bot, manager, nextTask);
	}

	// Call my OnEnd
	OnTaskEnd(bot, nextTask);

	// Also end any tasks above me
	if (m_topTask)
	{
		m_topTask->ProcessTaskEnd(bot, manager, nextTask);
	}
}

template<typename BotClass>
inline AITask<BotClass>* AITask<BotClass>::ProcessTaskPause(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* task)
{
	if (bot->IsDebugging(BOTDEBUG_TASKS))
	{
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s", bot->GetDebugIdentifier());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 150, 150, 200, " PAUSING ");
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, GetName());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, " \n");
	}

	// Pause the next task on the list
	if (m_nextTask)
	{
		m_nextTask->ProcessTaskPause(bot, manager, task);
	}

	m_isPaused = true;

	bool shouldkeep = OnTaskPause(bot, task);

	// If OnTaskPause returns false, destroy this task
	if (shouldkeep == false)
	{
		// End me
		ProcessTaskEnd(bot, manager, nullptr);
		AITask<BotClass>* toreplace = m_bottomTask;
		manager->NotifyTaskEnd(this);
		return toreplace;
	}

	// We're paused but still exists
	return this;
}

template<typename BotClass>
inline TaskResult<BotClass> AITask<BotClass>::ProcessTaskResume(BotClass* bot, AITaskManager<BotClass>* manager, AITask<BotClass>* task)
{
	if (m_isPaused == false)
	{
		return Continue(); // what?
	}

	if (m_pendingEventResult.IsRequestingChange())
	{
		// Don't resume since a pending event will make changes to us
		return Continue();
	}

	if (bot->IsDebugging(BOTDEBUG_TASKS))
	{
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, "%s", bot->GetDebugIdentifier());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 165, 0, " RESUMING ");
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, GetName());
		bot->DebugPrintToConsole(BOTDEBUG_TASKS, 255, 255, 255, " \n");
	}

	m_isPaused = false;
	m_topTask = nullptr;

	if (m_prevTask)
	{
		// Add ourselves back to the list
		m_prevTask->m_nextTask = this;
	}

	// Tell the next tasks on my list to also resume
	if (m_nextTask)
	{
		m_nextTask->RunTask(bot, manager, m_nextTask->ProcessTaskResume(bot, manager, task));
	}

	// Actually resume me
	TaskResult<BotClass> result = OnTaskResume(bot, task);

	return result;
}

#endif // !SMNAV_BOT_TASK_SYSTEM_H_