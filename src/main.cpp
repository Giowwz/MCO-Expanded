#include "PCH.h"
#include "Settings.h"
#include "UI.h"
#include "NormalAttackInput.h"
#include "JumpHandoff.h"
#include "JumpOwnership.h"
#include "JumpDiagnostics.h"
#include "Logging.h"
#include <sstream>
#include <spdlog/sinks/ostream_sink.h>
#include <chrono>
#include "BashChainBuffer.h"
#include "BashAnnotations.h"
#include "BashBlockRelease.h"
#include "BashPowerEligibility.h"
#include "ImmediateBashRequest.h"
#include "OCPAPowerBash.h"
#include "AttackKeys.h"
#include "NativeAction.h"
#include "BashAdoptionDiagnostics.h"
#include "ImmediateBashLifeState.h"
#include "PerklessBash.h"
#include "ChargeRelease.h"
#include "LoopCharge.h"
#include "NPCCharge.h"
#include "AttackSpeed.h"
#include "AttackType.h"
#include "AttackKind.h"
#include "CombatInputGuard.h"
#include "BlockRecovery.h"
#include "MoveRecovery.h"
#include "MoveRelease.h"
#include "AnimationSink.h"
#include <Windows.h>
#include "InputKeys.h"
#include <vector>
#include <thread>
#include "Runtime.h"

namespace
{

	class MCOExpandedInput final :
		public RE::BSTEventSink<RE::InputEvent*>,
		public RE::BSTEventSink<RE::BSAnimationGraphEvent>
	{
	public:
		enum class ChainAttackKind : std::uint8_t
		{
			kNormal,
			kPower
		};

		static MCOExpandedInput& GetSingleton()
		{
			static MCOExpandedInput singleton;
			return singleton;
		}

		void CancelImmediateBash()
		{
			if (!_immediateBash.Owned()) return;
			_immediateBash.Cancel();
			if (auto* player = RE::PlayerCharacter::GetSingleton()) ClearBashPowerRequest(*player);
		}

		bool TryImmediatePowerBash(std::uint32_t key, int modifier)
		{
			BashAdoptionDiagnostics::Trace trace;
			RE::PlayerCharacter* player = nullptr;
			const auto& settings = Settings::GetSingleton();
			const auto record = [&](bool accepted) {
				spdlog::debug("Immediate power bash adoption {}: reason={} key={}/{} modifier={}/{} idle=000E8452 blocking={} held={} airborne={} attackState={} conditions={} perksRequired={} perksHeld={} playerID={} or={} unknown={} firstUnknownFunction={} unknownDetail={} route={}",
					accepted ? "ACCEPTED" : "REJECTED", trace.reason, key, settings.powerAttackKey.load(),
					modifier, settings.powerAttackModifier.load(), trace.blocking, trace.held, trace.airborne,
					player ? static_cast<int>(player->AsActorState()->GetAttackState()) : -1,
					trace.conditions, trace.required, trace.heldPerks, trace.playerID, trace.alternatives,
					trace.unknown, trace.firstUnknownFunction, trace.firstUnknownDetail, accepted ? "immediate_task" : "original_ocpa");
				return accepted;
			};
			using BashAdoptionDiagnostics::Check;
			if (!Check(settings.enablePower, "power_disabled", &trace) ||
				!Check(key == settings.powerAttackKey, "power_key_mismatch", &trace) ||
				!Check((modifier >= 2 ? modifier : -1) == settings.powerAttackModifier, "modifier_mismatch", &trace)) return record(false);
			player = RE::PlayerCharacter::GetSingleton();
			if (!Check(player != nullptr, "actor_invalid", &trace) ||
				!CanImmediatePowerBash(*player, &trace) || !NativePowerBashKnownEligible(*player, &trace)) return record(false);
			auto* normal = RE::TESForm::LookupByID<RE::BGSAction>(0x13005);
			auto* power = RE::TESForm::LookupByID<RE::BGSAction>(0x13383);
			if (!Check(normal != nullptr, "normal_action_missing", &trace) ||
				!Check(power != nullptr, "power_action_missing", &trace) ||
				!Check(SKSE::GetTaskInterface() != nullptr, "task_interface_missing", &trace)) return record(false);
			ClearBashPowerRequest(*player);
			const auto token = _immediateBash.Begin();
			SKSE::GetTaskInterface()->AddTask([token, normal, power] {
				auto& self = GetSingleton();
				if (!self._immediateBash.Take(token)) {
					spdlog::debug("Immediate power bash task skipped: reason=stale_token token={}", token);
					return;
				}
				auto* actor = RE::PlayerCharacter::GetSingleton();
				if (!actor) {
					spdlog::debug("Immediate power bash task skipped: reason=actor_invalid token={}", token);
					return;
				}
				// Clear before revalidation: no pending state survives cancellation,
				// interruption, a failed action, or a synchronous lifecycle callback.
				self.ClearBashPowerRequest(*actor);
				BashAdoptionDiagnostics::Trace taskTrace;
				std::vector<const void*> bypassNodes;
				if (!CanImmediatePowerBash(*actor, &taskTrace) || !NativePowerBashKnownEligible(*actor, &taskTrace, &bypassNodes)) {
					spdlog::debug("Immediate power bash task skipped: reason={} token={}", taskTrace.reason, token);
					return;
				}
				if (!actor->SetGraphVariableBool("MCO_BashPowerRequested", true)) {
					spdlog::debug("Immediate power bash task skipped: reason=request_variable_rejected token={}", token);
					return;
				}
				self._immediateBash.NativeStarted();
				const auto request = NowMilliseconds();
				self._bashPowerRequestTime.store(request);
				const bool prepared = NativeAction(*actor, normal);
				const bool inBash = actor->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash;
				// Let the native selector decide readiness; do not require an
				// animation callback to publish kBash before attempting power.
				const bool sent = [&] {
					PerklessBash::Scope scope(actor, bypassNodes);
					return prepared && NativeAction(*actor, power);
				}();
				if (sent && !bypassNodes.empty()) spdlog::debug("Perkless power bash accepted: missing mandatory perk bypassed for player request.");
				spdlog::debug("Eligible power bash dispatched immediately: {}; native preparation={}; delayed OCPA action not scheduled.", sent, prepared);
				if (!sent) {
					self.ClearBashPowerRequest(*actor);
					if (prepared && inBash && !IsMCOBash(*actor)) {
						const bool fallback = actor->NotifyAnimationGraph("bashStart");
						spdlog::debug("Immediate native power bash rejected; normal bash restored: {}.", fallback);
					}
				} else if (self._bashPowerRequestTime.load() == request) {
					// Preserve the request until authored entry clears it. This is
					// only the existing stale-request safety, never the power trigger.
					SchedulePowerRequestExpiry(request);
				}
			});
			return record(true);
		}

		void Register()
		{
			auto* input = RE::BSInputDeviceManager::GetSingleton();
			if (!input) {
				spdlog::critical("BSInputDeviceManager is unavailable; MCO Expanded input bridge was not registered.");
				return;
			}

			input->AddEventSink(static_cast<RE::BSTEventSink<RE::InputEvent*>*>(this));
			spdlog::info("Input bridge registered.");
		}

		void RegisterAnimationSink()
		{
			CancelImmediateBash();
			NormalAttackInput::Reset();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				spdlog::error("Player is unavailable; animation event sink was not registered.");
				return;
			}

			auto* sink = static_cast<RE::BSTEventSink<RE::BSAnimationGraphEvent>*>(this);
			player->RemoveAnimationGraphEventSink(sink);
			const bool registered = player->AddAnimationGraphEventSink(sink);
			const bool firstFailure = !registered && !_animationSinkFailed.exchange(true);
			_animationSinkReady.store(registered);
			_sprintAttackActive.store(false);
			_blockReleaseEpoch.fetch_add(1);
			_blockInputKnown.store(false);
			_blockHeld.store(false);
			{
				std::lock_guard lock(_blockRecoveryLock);
				_blockRecovery.Done();
			}
			PerklessBash::Request::Clear();
			_bashPowerRequestTime.store(0);
			_bashChain.End();
			_bashAnnotations.End();
			player->SetGraphVariableBool("MCO_BashPowerRequested", false);
			if (registered || firstFailure) spdlog::info("Player animation event sink registration result={}.", registered);
		}

		// True once the graph we listen to is gone. A graph that is still being built is asked again on the next press.
		bool AnimationGraphReplaced(const RE::PlayerCharacter& a_player)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
			if (!a_player.GetAnimationGraphManager(manager) || !manager || manager->graphs.empty() || !manager->graphs.front()) return false;
			const auto* sink = static_cast<RE::BSTEventSink<RE::BSAnimationGraphEvent>*>(this);
			for (const auto& graph : manager->graphs) {
				if (!graph) continue;
				const auto* source = graph->GetEventSource<RE::BSAnimationGraphEvent>();
				RE::BSSpinLockGuard lock(source->lock);
				if (ListensTo(*source, sink)) return false;
			}
			return true;
		}

		static bool HasKeyDown(RE::InputEvent* a_events)
		{
			for (auto* event = a_events; event; event = event->next)
				if (const auto* button = event->AsButtonEvent(); button && button->IsDown()) return true;
			return false;
		}

		RE::BSEventNotifyControl ProcessEvent(
			RE::InputEvent* const* a_events,
			RE::BSTEventSource<RE::InputEvent*>*) override
		{
			if (!a_events || !*a_events) {
				return RE::BSEventNotifyControl::kContinue;
			}

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Is3DLoaded()) {
				return RE::BSEventNotifyControl::kContinue;
			}

			// Entering the world by console raises no load or new game message; a graph can also be missing at that message.
			if (!_animationSinkReady.load()) RegisterAnimationSink();
			else if (HasKeyDown(*a_events) && AnimationGraphReplaced(*player)) {
				spdlog::info("The player's animation graph was replaced (race or form change); connecting to the new one.");
				JumpOwnership::Reset();
				RegisterAnimationSink();
			}
			NormalAttackInput::OnInput(*a_events);
			for (auto* event = *a_events; event; event = event->next) {
				if (IsMoving(*event)) TryMoveRecovery(*player);
				if (event->eventType != RE::INPUT_EVENT_TYPE::kButton) {
					continue;
				}

				auto* button = event->AsButtonEvent();
				if (!button) {
					continue;
				}

				const auto keyCode = InputKeys::Unified(*button);
				const auto* controls = RE::UserEvents::GetSingleton();
				// With a second key held, the attack or block button is one of our attacks and nothing else.
				const bool combo = AttackKeys::Combo(*button) != AttackKeys::Kind::kNone;
				const bool mappedBlock = !combo && IsBlockKey(*button);
				if (controls && !combo && (mappedBlock || button->QUserEvent() == controls->leftAttack)) {
					if (button->IsUp()) CancelImmediateBash();
					_blockInputKnown.store(true);
					_blockHeld.store(!button->IsUp());
					// The game repeats this event every frame while the key stays down.
					if (!button->IsUp()) TryBlockRecovery(*player);
					if (IsMCOBash(*player)) {
						SyncBashBlockIntent(*player);
						// Reapply after native input processing, which may otherwise
						// retain the pre-bash block intent after the button is released.
						SKSE::GetTaskInterface()->AddTask([] {
							if (auto* actor = RE::PlayerCharacter::GetSingleton(); actor && IsMCOBash(*actor)) {
								GetSingleton().SyncBashBlockIntent(*actor);
							}
						});
					}
				}
				if (keyCode) {
					if (button->IsDown()) {
						_pressedKeys.insert(*keyCode);
					} else if (button->IsUp()) {
						_pressedKeys.erase(*keyCode);
					}
				}

				const auto& settings = Settings::GetSingleton();
				ExpireBashPowerRequest(*player);
				if (AttackKeys::IsPowerKey(*button) && (button->IsDown() || button->IsUp())) {
					std::unique_lock lock(_chargeLock);
					const bool release = _charge.Key(button->IsDown());
					const int stage = _charge.stage;
					lock.unlock();
					if (release) DispatchChargeRelease(stage, "key released");
				}
				if (button->IsDown() || button->IsUp()) {
					const bool isPower = AttackKeys::IsPowerKey(*button);
					const bool isNormal = controls && !combo && button->QUserEvent() == controls->rightAttack;
					std::unique_lock lock(_chargeLock);
					bool release = isPower && _loopCharge.Key(true, button->IsDown());
					if (isNormal && _loopCharge.Key(false, button->IsDown())) release = true;
					lock.unlock();
					if (release) DispatchLoopRelease(isPower ? "power key released" : "normal key released");
				}

				if (!button->IsDown()) {
					continue;
				}

				const bool powerPressed = keyCode && WantedAttack(*player, *button, *keyCode, mappedBlock) == AttackKeys::Kind::kPower;
				auto* userEvents = RE::UserEvents::GetSingleton();
				const bool normalPressed = settings.enableNormal && !combo && userEvents &&
					button->QUserEvent() == userEvents->rightAttack;

				if (powerPressed || normalPressed) {
					AttackType::OnPress(*player, powerPressed);
					if (const auto* reason = CombatInputRejection()) {
						spdlog::debug("Combat input ignored: kind={} reason={}.", powerPressed ? "power" : "normal", reason);
						continue;
					}
				}

                if ((powerPressed || normalPressed) && JumpOwnership::IsActive(*player)) {
                    JumpDiagnostics::Note("Jump input retained by owner: kind={} key={} (physical event continues; no extra plugin attack request).",
                        powerPressed ? "power" : "normal", keyCode.value_or(0));
                    continue;
                }

				if (IsMCOBash(*player)) {
					SyncBashBlockIntent(*player);
					if (powerPressed || normalPressed) {
						HandleBashChainInput(*player, powerPressed ? ChainAttackKind::kPower : ChainAttackKind::kNormal);
					}
					continue;
				}

				// The graph keeps the blocking pose during OCPA's native preparation.
				// Its delayed bashPowerStart enters the power clip directly.
				if (powerPressed && player->IsBlocking() && !player->IsAttacking() && !IsPaused() && SupportsMCOBash(*player)) {
					if (_immediateBash.Pending()) continue; // OCPA invocation already transferred.
					std::vector<const void*> perkNodes;
					const bool perkRejected = NativePowerBashPerkRejected(*player);
					const bool perkBypassed = perkRejected && OCPAPowerBash::UsesDelayedAction() &&
						NativePowerBashKnownEligible(*player, nullptr, &perkNodes) && PerklessBash::Request::Arm(player, perkNodes);
					if (perkRejected && !perkBypassed) {
						// OCPA already submits the native normal preparation action.
						// Let that bash start now instead of hiding it until timeout.
						ClearBashPowerRequest(*player);
						spdlog::debug("Power bash required perk absent; native normal bash allowed immediately (no extra request).");
						continue;
					}
					const auto request = NowMilliseconds();
					_bashPowerRequestTime.store(request);
					const bool armed = player->SetGraphVariableBool("MCO_BashPowerRequested", true);
					if (armed) SchedulePowerRequestExpiry(request);
					else ClearBashPowerRequest(*player);
					spdlog::debug("OCPA power bash armed; blocking pose retained until native power start: {}; missing perk bypassed={}.", armed, perkBypassed);
					continue;
				}

				if (settings.enableSprintChaining && _sprintAttackActive.load()) {
					if (powerPressed) {
						HandleSprintChainInput(*player, ChainAttackKind::kPower);
					} else if (normalPressed) {
						HandleSprintChainInput(*player, ChainAttackKind::kNormal);
					}
					continue;
				}

				if (IsEligible(*player)) {
					if (powerPressed) {
						SendJumpAttackEvent(*player, "MCO_JumpPowerAttackStart", "power");
						AttackType::OnJumpAttack(*player, true);
					} else if (normalPressed) {
						SendJumpAttackEvent(*player, "MCO_JumpAttackStart", "normal");
						AttackType::OnJumpAttack(*player, false);
					}
					continue;
				}

				if (settings.enablePerklessSprintPower && powerPressed && CanStartSprintPowerAttack(*player)) {
					const bool sent = player->NotifyAnimationGraph("attackPowerStart_Sprint");
					spdlog::debug("Perkless sprint power input dispatched as 'attackPowerStart_Sprint' result={}.", sent);
					continue;
				}

				if (powerPressed && CanStartGroundPowerAttack(*player)) {
					const bool sent = player->NotifyAnimationGraph("attackPowerStartInPlace");
					spdlog::debug(
						"Ground power input dispatched on key-down as 'attackPowerStartInPlace' result={}.",
						sent);
					continue;
				}
			}

			// After the pass above, which starts sprint and jump attacks and prepares power bashes.
			if (AttackKeys::Active() && !CombatInputRejection()) {
				for (auto* event = *a_events; event; event = event->next) {
					const auto* button = event->AsButtonEvent();
					if (!button || !button->IsDown()) continue;
					const auto keyCode = InputKeys::Unified(*button);
					const auto wanted = keyCode ? WantedAttack(*player, *button, *keyCode, IsBlockKey(*button)) : AttackKeys::Kind::kNone;
					// The newest press counts. A dodge or block pressed while an attack is ending shows no animation yet.
					if (wanted == AttackKeys::Kind::kNone && !IsMoving(*event) && !IsWheel(*button)) AttackKeys::OtherPress();
					AttackKeys::Press(*player, wanted);
				}
			}

			return RE::BSEventNotifyControl::kContinue;
		}

		static bool IsWheel(const RE::ButtonEvent& a_button)
		{
			return a_button.GetDevice() == RE::INPUT_DEVICE::kMouse && (a_button.GetIDCode() == 8 || a_button.GetIDCode() == 9);
		}

		static bool IsBlockKey(const RE::ButtonEvent& a_button)
		{
			const auto* controls = RE::UserEvents::GetSingleton();
			const auto* mapping = RE::ControlMap::GetSingleton();
			return controls && mapping && mapping->GetMappedKey(controls->leftAttack.c_str(), a_button.GetDevice()) == a_button.GetIDCode();
		}

		// Which of our attack keys this press is.
		AttackKeys::Kind WantedAttack(RE::PlayerCharacter& a_player, const RE::ButtonEvent& a_button, std::uint32_t a_key, bool a_isBlockKey) const
		{
			if (const auto combo = AttackKeys::Combo(a_button); combo != AttackKeys::Kind::kNone) return combo;
			const auto& settings = Settings::GetSingleton();
			auto power = settings.PowerBinding(), art = settings.WeaponArtBinding();
			if (AttackKeys::Active())  // Those with a second key were just answered.
				for (auto* binding : { &power, &art }) if (binding->modifier >= 0) *binding = {};
			const auto held = [this](const AttackKeys::Binding& a_binding) {
				return a_binding.modifier >= 0 && _pressedKeys.contains(static_cast<std::uint32_t>(a_binding.modifier));
			};
			const auto wanted = AttackKeys::Wanted(a_key, power, art, held(power), held(art), a_isBlockKey, AttackKeys::Attacking(a_player), a_player.IsBlocking());
			return wanted == AttackKeys::Kind::kPower && !settings.enablePower ? AttackKeys::Kind::kNone : wanted;
		}

		RE::BSEventNotifyControl ProcessEvent(
			const RE::BSAnimationGraphEvent* a_event,
			RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
		{
			if (!a_event || a_event->holder != RE::PlayerCharacter::GetSingleton()) {
				return RE::BSEventNotifyControl::kContinue;
			}

			const std::string_view tag = a_event->tag.c_str();
			{
				std::unique_lock lock(_blockRecoveryLock);
				if (_weaponArtStart.Stray(tag, NowMilliseconds())) {
					lock.unlock();
					spdlog::debug("Weapon art: '{}' ignored; it came with the weapon art's own start.", tag);
					return RE::BSEventNotifyControl::kContinue;
				}
			}
			if (tag == "blockStop" || tag == "bashStop" || tag == "bashExit" ||
				tag == "attackStop" || tag == "MCO_EndAnimation" || tag == "staggerStart" ||
				tag == "MCO_BashInitiate" || tag == "MCO_BashPowerInitiate") CancelImmediateBash();
			if (auto* player = RE::PlayerCharacter::GetSingleton()) JumpOwnership::OnAnimation(*player, tag);
			if (auto* player = RE::PlayerCharacter::GetSingleton()) AttackType::OnAnimation(*player, tag);
			AttackKeys::OnAnimation(tag);
			NormalAttackInput::OnAnimation(tag);
			MoveReleaseHook::OnAnimation(tag);
			TrackCharge(tag);
			{
				std::lock_guard lock(_blockRecoveryLock);
				_blockRecovery.OnAnimation(tag, NowMilliseconds());
				_moveRecovery.OnAnimation(tag, NowMilliseconds());
			}
			if (tag == "Pie" || tag == "PIE" || tag == "pie") {
				_bashAnnotations.Capture(a_event->payload.c_str());
			}
			if (tag == "MCO_WinOpen" || tag == "MCO_PowerWinOpen" ||
				IsRecoveryEvent(tag)) {
				if (IsMCOBash(*RE::PlayerCharacter::GetSingleton())) RestoreBashAnnotations(*RE::PlayerCharacter::GetSingleton());
				// Graph modifiers publish their window variables during the event pass.
				// Dispatch after that pass, and discard work from a previous bash.
				const auto epoch = _bashChain.Epoch();
				SKSE::GetTaskInterface()->AddTask([epoch] {
					if (auto* player = RE::PlayerCharacter::GetSingleton(); player && IsMCOBash(*player)) {
						GetSingleton().DispatchBufferedBashChain(*player, epoch);
					}
				});
			}
			if (tag == "MCO_BashInitiate" || tag == "MCO_BashPowerInitiate" || tag == "MCO_BashPrepareExit") {
				SyncBashBlockIntent(*RE::PlayerCharacter::GetSingleton());
				ExpireBashPowerRequest(*RE::PlayerCharacter::GetSingleton());
				ClearBashPowerRequest(*RE::PlayerCharacter::GetSingleton());
				if (tag != "MCO_BashPrepareExit") {
					ScheduleBlockReleaseCheck(_blockReleaseEpoch.fetch_add(1) + 1);
					_bashChain.Begin();
					_bashAnnotations.Begin();
				} else {
					_bashChain.End();
					int intent = -1, right = -1, left = -1;
					RE::PlayerCharacter::GetSingleton()->GetGraphVariableInt("iWantBlock", intent);
					RE::PlayerCharacter::GetSingleton()->GetGraphVariableInt("iRightHandType", right);
					RE::PlayerCharacter::GetSingleton()->GetGraphVariableInt("iLeftHandType", left);
					spdlog::debug("Bash exit block sample: known={}, held={}, iWantBlock={} right={} left={}",
						_blockInputKnown.load(), _blockHeld.load(), intent, right, left);
				}
			} else if (tag == "bashStop" || tag == "bashExit") {
				_bashChain.End();
				_bashAnnotations.End();
				ClearBashPowerRequest(*RE::PlayerCharacter::GetSingleton());
			} else if (tag == "MCO_SprintAttackInitiate" || tag == "MCO_SprintPowerAttackInitiate") {
				ResetSprintChainState();
				_sprintAttackActive.store(true);
				spdlog::debug("Sprint chain window armed by animation event '{}'.", tag);
			} else if (tag == "MCO_WinOpen" && _sprintAttackActive.load()) {
				_normalWindowOpen.store(true);
			} else if (tag == "MCO_PowerWinOpen" && _sprintAttackActive.load()) {
				_powerWindowOpen.store(true);
			} else if (tag == "MCO_WinClose") {
				_normalWindowOpen.store(false);
			} else if (tag == "MCO_PowerWinClose") {
				_powerWindowOpen.store(false);
			} else if (
				tag == "attackStop" || tag == "MCO_EndAnimation" ||
				tag == "MCO_AttackInitiate" || tag == "MCO_PowerAttackInitiate") {
				_bashChain.End();
				_bashAnnotations.End();
				if (_sprintAttackActive.load()) {
					spdlog::debug("Sprint chain window disarmed by animation event '{}'.", tag);
				}
				ResetSprintChainState();
			}

			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		// Only queue game work from these short timers; never access an actor on
		// a background thread. Epoch/request checks cancel tasks after load/new bash.
		template <class Task>
		static void AfterDelay(int milliseconds, Task task)
		{
			std::thread([milliseconds, task = std::move(task)] {
				std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
				SKSE::GetTaskInterface()->AddTask(task);
			}).detach();
		}

		static void SchedulePowerRequestExpiry(std::int64_t request)
		{
			AfterDelay(800, [request] {
				auto& self = GetSingleton();
				if (self._bashPowerRequestTime.load() != request) return;
				if (auto* player = RE::PlayerCharacter::GetSingleton(); player && player->Is3DLoaded()) {
					self.ExpireBashPowerRequest(*player);
					if (self._bashPowerRequestTime.load() == request) SchedulePowerRequestExpiry(request);
				}
			});
		}

		static void ScheduleBlockReleaseCheck(std::uint64_t epoch, BashBlockRelease release = {})
        {
            AfterDelay(50, [epoch, release]() mutable {
                auto& self = GetSingleton();
                if (self._blockReleaseEpoch.load() != epoch) return;
                auto* player = RE::PlayerCharacter::GetSingleton();
                if (!player || !player->Is3DLoaded()) return;
                if (IsPaused()) {
                    release.Observe(false, false, true, false);
                    ScheduleBlockReleaseCheck(epoch, release);
                    return;
                }
                const auto physical = PhysicalBlockHeld();
                const bool known = physical.has_value();
                const bool held = physical.value_or(true);
                bool airborne = false;
                player->GetGraphVariableBool("bInJumpState", airborne);
                const bool busy = IsMCOBash(*player) || player->IsAttacking() || airborne;
                bool clean = false;
                if (known && !held) {
                    auto* state = player->AsActorState();
                    auto* controls = RE::PlayerControls::GetSingleton();
                    auto* handler = controls ? controls->attackBlockHandler : nullptr;
                    const bool wanted = state->actorState2.wantBlocking != 0;
                    const bool leftHeld = handler && handler->GetRuntimeData().heldLeft;
                    int graphIntent = -1;
                    player->GetGraphVariableInt("iWantBlock", graphIntent);
                    // An animation event alone does not release the native request.
                    // Touch only the released block side, never the attack state or
                    // heldRight/shared power-attack timer used by chained attacks.
                    state->actorState2.wantBlocking = 0;
                    if (handler) handler->GetRuntimeData().heldLeft = false;
                    player->SetGraphVariableInt("iWantBlock", 0);
                    const bool blocking = player->IsBlocking();
                    clean = !wanted && !leftHeld && graphIntent == 0 && !blocking;
                    if (wanted || leftHeld) {
                        spdlog::debug("Bash block release: native wantBlocking={} heldLeft={} -> false; busy={}", wanted, leftHeld, busy);
                    }
                    // Never interrupt a bash, follow-up attack, or airborne state.
                    if (!busy && blocking) {
                        const bool sent = player->NotifyAnimationGraph("blockStop");
                        if (Settings::GetSingleton().enableStateTrace)
                            spdlog::debug("Bash block release: idle blockStop result={}", sent);
                    }
                }
                if (release.Observe(known, held, busy, clean)) {
                    spdlog::debug("Bash block release completed after native and graph state settled.");
                    return;
                }
                ScheduleBlockReleaseCheck(epoch, release);
            });
        }

		static std::int64_t NowMilliseconds()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		static bool IsPaused()
		{
			auto* ui = RE::UI::GetSingleton();
			return ui && ui->GameIsPaused();
		}

		static const char* CombatInputRejection()
		{
			auto* ui = RE::UI::GetSingleton();
			const auto* controls = RE::PlayerControls::GetSingleton();
			const auto* mapping = RE::ControlMap::GetSingleton();
			CombatInputGuard guard;
			guard.paused = IsPaused();
			guard.menuOpen = ui && (ui->IsItemMenuOpen() || ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME));
			guard.playerInputBlocked = controls && controls->blockPlayerInput;
			guard.typing = mapping && mapping->GetRuntimeData().textEntryCount > 0;
			guard.fightingEnabled = !mapping || mapping->IsFightingControlsEnabled();
			return guard.Rejection();
		}

		void ClearBashPowerRequest(RE::PlayerCharacter& a_player)
		{
			_immediateBash.NativeFinished();
			if (const int hits = PerklessBash::Request::Clear(); hits >= 0) spdlog::debug("Perkless power bash request ended: perk checks skipped={}.", hits);
			_bashPowerRequestTime.store(0);
			a_player.SetGraphVariableBool("MCO_BashPowerRequested", false);
		}

		void ExpireBashPowerRequest(RE::PlayerCharacter& a_player)
		{
			const auto requested = _bashPowerRequestTime.load();
			if (requested && !IsPaused() && NowMilliseconds() - requested > 750) {
				ClearBashPowerRequest(a_player);
				// Native perk/stamina rejection must not strand the preparatory bash.
				// Resume the already-paid normal bash through its ordinary graph route.
				if (!IsMCOBash(a_player) && a_player.AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash &&
					!a_player.IsInKillMove() && a_player.AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn) {
					const bool sent = a_player.NotifyAnimationGraph("bashStart");
					spdlog::debug("Native power start did not arrive; normal-bash fallback submitted: {}.", sent);
				}
			}
		}

		static bool CanImmediatePowerBash(RE::PlayerCharacter& player, BashAdoptionDiagnostics::Trace* trace = nullptr)
		{
			bool airborne = false;
			player.GetGraphVariableBool("bInJumpState", airborne);
			const auto held = PhysicalBlockHeld();
			if (trace) { trace->airborne = airborne; trace->held = held ? static_cast<int>(*held) : -1; }
			using BashAdoptionDiagnostics::Check;
			return Check(player.Is3DLoaded(), "actor_3d_unloaded", trace) &&
				Check(!IsPaused(), "paused", trace) && Check(player.IsBlocking(), "not_blocking", trace) &&
				Check(!player.IsAttacking(), "attack_state_busy", trace) && Check(!ImmediateBashLifeState::Reject(player.AsActorState()->GetLifeState()), "actor_dead", trace) &&
				Check(!player.IsInKillMove(), "killmove", trace) && Check(!player.IsStaggering(), "staggering", trace) &&
				Check(!player.IsInRagdollState(), "ragdoll", trace) && Check(!airborne, "airborne", trace) &&
				Check(!JumpOwnership::IsActive(player), "jump_owned", trace) && Check(!IsMCOBash(player), "bash_active", trace) &&
				Check(!held || *held, "block_released", trace) && Check(SupportsMCOBash(player), "unsupported_equipment", trace);
		}

		static bool NativePowerBashKnownEligible(RE::PlayerCharacter& player, BashAdoptionDiagnostics::Trace* trace = nullptr, std::vector<const void*>* dispatchNodes = nullptr)
		{
			auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(0xE8452);
			using BashAdoptionDiagnostics::Check;
			if (!Check(idle != nullptr, "idle_missing", trace) ||
				!Check(idle->animEventName == "bashPowerStart", "event_mismatch", trace)) return false;
			std::vector<BashPowerEligibility::Condition> conditions;
			std::vector<const void*> missingPerks;
			for (auto* item = idle->conditions.head; item; item = item->next) {
				const auto& data = item->data;
				const auto& f = data.flags;
				const bool literalSubject = data.object == RE::CONDITIONITEMOBJECT::kSelf &&
					!f.usesAliases && !f.global && !f.usePackData && !f.swapTarget &&
					f.opCode == RE::CONDITION_ITEM_DATA::OpCode::kEqualTo && data.comparisonValue.f == 1.0f &&
					data.functionData.params[0] && !data.functionData.params[1];
				const bool perk = literalSubject && data.functionData.function == RE::FUNCTION_DATA::FunctionID::kHasPerk;
				const bool playerID = literalSubject && data.functionData.function == RE::FUNCTION_DATA::FunctionID::kGetIsID &&
					data.functionData.params[0] == player.GetActorBase();
				conditions.push_back({ f.isOR, perk,
					perk && player.HasPerk(static_cast<RE::BGSPerk*>(data.functionData.params[0])), playerID });
				if (perk && !conditions.back().perkPresent) missingPerks.push_back(item);
				if (trace) {
					++trace->conditions;
					trace->required += perk;
					trace->heldPerks += conditions.back().perkPresent;
					trace->playerID += playerID;
					trace->alternatives += f.isOR;
					if (!perk && !playerID) {
						++trace->unknown;
						if (trace->firstUnknownFunction < 0) {
							trace->firstUnknownFunction = static_cast<int>(data.functionData.function.underlying());
							trace->firstUnknownDetail = data.object != RE::CONDITIONITEMOBJECT::kSelf ? "non_subject" :
								f.usesAliases ? "alias" : f.global ? "global_comparison" : f.usePackData ? "package_parameter" :
								f.swapTarget ? "swapped_target" :
								(f.opCode != RE::CONDITION_ITEM_DATA::OpCode::kEqualTo || data.comparisonValue.f != 1.0f) ? "nonliteral_equal_one" :
								!data.functionData.params[0] ? "missing_parameter" : data.functionData.params[1] ? "second_parameter" :
								data.functionData.function == RE::FUNCTION_DATA::FunctionID::kGetIsID ? "player_id_mismatch" : "unknown_function";
						}
					}
				}
			}
			const bool bypass = Settings::GetSingleton().enablePerklessPowerBash.load() && PerklessBash::Available();
			const bool recognized = BashPowerEligibility::ProvenEligible(conditions, bypass);
			if (!recognized && trace) trace->reason = BashAdoptionDiagnostics::EligibilityReason(conditions, bypass);
			if (!recognized) return false;
			if (!bypass) missingPerks.clear();
			PerklessBash::Scope scope(&player, missingPerks);
			const bool native = idle->CheckConditions(&player, nullptr, true);
			if (!Check(native, "native_conditions_failed", trace)) return false;
			// Prove that the native evaluator actually used our exact-node scope.
			if (!Check(missingPerks.empty() || scope.Hits() != 0, "perk_bypass_not_observed", trace)) return false;
			if (dispatchNodes) *dispatchNodes = std::move(missingPerks);
			return true;
		}

		static bool NativePowerBashPerkRejected(RE::PlayerCharacter& player)
		{
			// Inspect the winning loaded record, not a hardcoded HasPerk(0x58F67).
			// A removed/replaced condition or an alternative OR route must retain
			// native selection. Never infer rejection from transient attack state.
			auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(0x000E8452);
			if (!idle || idle->animEventName != "bashPowerStart") return false;
			std::vector<BashPowerEligibility::Condition> conditions;
			for (auto* item = idle->conditions.head; item; item = item->next) {
				const auto& data = item->data;
				const auto& flags = data.flags;
				const bool required = data.functionData.function == RE::FUNCTION_DATA::FunctionID::kHasPerk &&
					data.object == RE::CONDITIONITEMOBJECT::kSelf &&
					!flags.usesAliases && !flags.global && !flags.usePackData && !flags.swapTarget &&
					flags.opCode == RE::CONDITION_ITEM_DATA::OpCode::kEqualTo && data.comparisonValue.f == 1.0f &&
					data.functionData.params[0] && !data.functionData.params[1];
				conditions.push_back({ flags.isOR, required,
					required && player.HasPerk(static_cast<RE::BGSPerk*>(data.functionData.params[0])) });
			}
			return BashPowerEligibility::HasRejectedRequiredPerk(conditions);
		}

		static bool IsMCOBash(RE::PlayerCharacter& a_player)
		{
			bool active = false;
			return a_player.GetGraphVariableBool("MCO_InBash", active) && active;
		}

		static bool SupportsMCOBash(RE::PlayerCharacter& player)
		{
			bool firstPerson = false;
			player.GetGraphVariableBool("IsFirstPerson", firstPerson);
			int left = -1, right = -1;
			return !firstPerson && player.GetGraphVariableInt("iLeftHandType", left) &&
				player.GetGraphVariableInt("iRightHandType", right) && left >= 0 && right >= 0 &&
				left != 7 && left != 11 && left != 12 && right != 7 && right != 12;
		}

		// The game repeats these events every frame while a movement key or the stick is held.
		static bool IsMoving(RE::InputEvent& a_event)
		{
			const auto* controls = RE::UserEvents::GetSingleton();
			if (!controls) return false;
			if (auto* button = a_event.AsButtonEvent()) {
				const auto& name = button->QUserEvent();
				return !button->IsUp() && (name == controls->forward || name == controls->back ||
					name == controls->strafeLeft || name == controls->strafeRight);
			}
			if (a_event.eventType != RE::INPUT_EVENT_TYPE::kThumbstick) return false;
			const auto& stick = static_cast<const RE::ThumbstickEvent&>(a_event);
			return stick.QUserEvent() == controls->move && MoveRecovery::StickMoved(stick.xValue, stick.yValue);
		}

		void TryMoveRecovery(RE::PlayerCharacter& a_player)
		{
			static const bool standalone = GetModuleHandleW(L"MCO.dll") != nullptr;
			if (standalone) return;
			std::unique_lock lock(_blockRecoveryLock);
			const bool wanted = _moveRecovery.Wanted(NowMilliseconds());
			lock.unlock();
			const auto* mapping = RE::ControlMap::GetSingleton();
			if (!wanted || CombatInputRejection() || (mapping && !mapping->IsMovementControlsEnabled())) return;

			// Not yet: a jump attack can reach recovery in the air. The next frame asks again.
			bool airborne = false;
			a_player.GetGraphVariableBool("bInJumpState", airborne);
			if (airborne || a_player.IsInMidair() || JumpOwnership::IsActive(a_player) || a_player.IsInKillMove()) return;

			lock.lock();
			_moveRecovery.open = false;
			lock.unlock();
			const bool ended = a_player.NotifyAnimationGraph("MCO_EndAnimation");
			spdlog::debug("Move recovery: ended={}.", ended);
			if (ended) MoveReleaseHook::Begin(a_player);
		}

		void TryBlockRecovery(RE::PlayerCharacter& a_player)
		{
			static const bool standalone = GetModuleHandleW(L"MCOBlockRecovery.dll") != nullptr;
			if (standalone) return;
			std::unique_lock lock(_blockRecoveryLock);
			const auto action = _blockRecovery.Wanted(NowMilliseconds());
			lock.unlock();
			if (action == BlockRecovery::Action::kNone || CombatInputRejection()) return;

			// Not yet: a jump attack can reach recovery in the air. The next frame asks again.
			bool airborne = false, firstPerson = false;
			a_player.GetGraphVariableBool("bInJumpState", airborne);
			a_player.GetGraphVariableBool("IsFirstPerson", firstPerson);
			if (airborne || firstPerson || a_player.IsInMidair() || JumpOwnership::IsActive(a_player)) return;
			const bool cancel = action == BlockRecovery::Action::kCancelRecovery;
			if (!cancel && a_player.IsAttacking()) return;

			lock.lock();
			_blockRecovery.Done();  // Before the events below, which come back through OnAnimation.
			lock.unlock();
			if (a_player.IsBlocking() || IsMCOBash(a_player) || a_player.IsInKillMove() ||
				a_player.IsStaggering() || a_player.IsInRagdollState() ||
				a_player.AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kDrawn) return;
			int right = -1, left = -1;
			a_player.GetGraphVariableInt("iRightHandType", right);
			a_player.GetGraphVariableInt("iLeftHandType", left);
			if (!BlockRecovery::CanBlockWith(right, left)) {
				spdlog::debug("Block recovery skipped: equipment right={} left={}.", right, left);
				return;
			}
			a_player.SetGraphVariableInt("iWantBlock", 1);
			const bool ended = cancel && a_player.NotifyAnimationGraph("MCO_EndAnimation");
			const bool raised = a_player.NotifyAnimationGraph("blockStart");
			// The game allows a bash only with its own block request set too. Without it, an attack press starts an
			// attack the block cannot play, and the player is stuck. The release check below clears it.
			if (raised) a_player.AsActorState()->actorState2.wantBlocking = 1;
			spdlog::debug("Block recovery: {} right={} left={} ended={} raised={}.",
				cancel ? "recovery cancelled" : "attack had ended", right, left, ended, raised);
			// The game may have missed this press, so make sure letting go lowers the block.
			ScheduleBlockReleaseCheck(_blockReleaseEpoch.fetch_add(1) + 1);
		}

		void SyncBashBlockIntent(RE::PlayerCharacter& a_player)
		{
			if (const auto held = PhysicalBlockHeld()) {
				_blockHeld.store(*held);
				_blockInputKnown.store(true);
			}
			if (_blockInputKnown.load()) {
				a_player.SetGraphVariableInt("iWantBlock", _blockHeld.load() ? 1 : 0);
			}
		}

		static std::optional<bool> PhysicalBlockHeld()
		{
			auto* input = RE::BSInputDeviceManager::GetSingleton();
			auto* mapping = RE::ControlMap::GetSingleton();
			auto* events = RE::UserEvents::GetSingleton();
			if (!input || !mapping || !events) return std::nullopt;
			// Not while that button does another attack, as with Shift.
			const auto attacks = [&](RE::INPUT_DEVICE a_device) { return AttackKeys::Claimed(InputKeys::Mapped(events->leftAttack.c_str(), a_device)); };
			bool known = false, held = false;
			const auto keyboardKey = mapping->GetMappedKey(events->leftAttack.c_str(), RE::INPUT_DEVICE::kKeyboard);
			if (auto* keyboard = input->GetKeyboard(); keyboard && keyboardKey > 0 && keyboardKey < 255) {
				known = true; held |= !attacks(RE::INPUT_DEVICE::kKeyboard) && (keyboard->GetRuntimeData().curState[keyboardKey] & 0x80) != 0;
			}
			const auto mouseKey = mapping->GetMappedKey(events->leftAttack.c_str(), RE::INPUT_DEVICE::kMouse);
			if (auto* mouse = input->GetMouse(); mouse && mouseKey < 8) {
				known = true; held |= !attacks(RE::INPUT_DEVICE::kMouse) && (mouse->GetRuntimeData().dInputNextState.rgbButtons[mouseKey] & 0x80) != 0;
			}
			const auto gamepadKey = mapping->GetMappedKey(events->leftAttack.c_str(), RE::INPUT_DEVICE::kGamepad);
			if (auto* gamepad = input->GetGamepad(); gamepad && input->IsGamepadEnabled() && gamepadKey != 255 && gamepadKey != 0xFFFFFFFF) {
				known = true; held |= !attacks(RE::INPUT_DEVICE::kGamepad) && gamepad->IsPressed(gamepadKey);
			}
			return known ? std::optional<bool>{held} : std::nullopt;
		}

		void RestoreBashAnnotations(RE::PlayerCharacter& player)
		{
			if (!_bashAnnotations.Active()) return;
			const auto restore = [&player](const char* name, int authored) {
				int current = -1;
				if (authored >= 0 && player.GetGraphVariableInt(name, current) && current != authored) {
					const bool written = player.SetGraphVariableInt(name, authored);
					spdlog::debug("Restored bash annotation {}: {} -> {}, result={}", name, current, authored, written);
				}
			};
			restore("MCO_nextattack", _bashAnnotations.Normal());
			restore("MCO_nextpowerattack", _bashAnnotations.Power());
		}

		void HandleBashChainInput(RE::PlayerCharacter& a_player, ChainAttackKind a_kind)
		{
			if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
				return;
			}
			const bool power = a_kind == ChainAttackKind::kPower;
			bool window = false;
			a_player.GetGraphVariableBool(power ? "MCO_BashPowerWindow" : "MCO_BashNormalWindow", window);
			bool recovery = false;
			a_player.GetGraphVariableBool("MCO_IsInRecovery", recovery);
			bool buffer = false;
			a_player.GetGraphVariableBool("MCO_BashBufferOpen", buffer);
			if (!window && !recovery && !buffer) {
				spdlog::debug("Bash {} chain ignored outside its MCO window.", power ? "power" : "normal");
				return;
			}
			if (!_bashChain.Queue(power)) return;
			if (!window && !recovery) {
				spdlog::debug("Bash {} input buffered locally until its annotation window; expires at bash exit.", power ? "power" : "normal");
			}
			DispatchBufferedBashChain(a_player, _bashChain.Epoch());
		}

		void DispatchBufferedBashChain(RE::PlayerCharacter& a_player, std::uint64_t a_epoch)
		{
			if (IsPaused() || !IsMCOBash(a_player)) return;
			bool normal = false, power = false, recovery = false;
			a_player.GetGraphVariableBool("MCO_BashNormalWindow", normal);
			a_player.GetGraphVariableBool("MCO_BashPowerWindow", power);
			a_player.GetGraphVariableBool("MCO_IsInRecovery", recovery);
			const int kind = _bashChain.Take(a_epoch, normal, power, recovery);
			if (!kind) return;
			const auto* event = kind == 2 ? "MCO_BashChainPower" : "MCO_BashChainNormal";
			RestoreBashAnnotations(a_player);
			const bool sent = a_player.NotifyAnimationGraph(event);
			if (!sent) _bashChain.Rejected();
			spdlog::debug("Bash chain '{}' submitted during open window: normal={}, power={}, recovery={}, result={}.", event, normal, power, recovery, sent);
		}

		void TrackCharge(std::string_view a_tag)
		{
			std::unique_lock lock(_chargeLock);
			const bool release = _charge.OnAnimation(a_tag);
			const auto state = _charge;
			const bool loopRelease = _loopCharge.OnAnimation(a_tag);
			lock.unlock();
			if (loopRelease) DispatchLoopRelease("key not held");
			if (ChargeRelease::IsStage(a_tag)) {
				spdlog::debug("Charge: {} stage={} held={}.", a_tag, state.stage, state.held);
			}
			if (release) DispatchChargeRelease(state.stage, "key not held");
		}

		void DispatchLoopRelease(std::string_view a_reason)
		{
			AttackType::OnLoopRelease();
			{
				// A recovery event inside the loop must not let moving or blocking cut the release attack.
				std::lock_guard lock(_blockRecoveryLock);
				_moveRecovery.open = false;
				_blockRecovery.Done();
			}
			spdlog::debug("Loop charge released: reason='{}'.", a_reason);
			SendLoopRelease(0);
		}

		// The release attack has no use for the event, so repeating it there does nothing.
		void SendLoopRelease(int a_elapsed)
		{
			AfterDelay(a_elapsed ? LoopCharge::kResendStep : 0, [a_elapsed] {
				auto& self = GetSingleton();
				std::unique_lock lock(self._chargeLock);
				const bool current = self._loopCharge.released;
				lock.unlock();
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!current || !player) return;
				player->NotifyAnimationGraph("attackRelease");
				if (a_elapsed < LoopCharge::kResendLimit) self.SendLoopRelease(a_elapsed + LoopCharge::kResendStep);
			});
		}

		static void DispatchChargeRelease(int a_stage, std::string_view a_reason)
		{
			// After the event pass, so the graph has already opened this stage's interval.
			SKSE::GetTaskInterface()->AddTask([a_stage, a_reason] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player) return;
				const bool sent = player->NotifyAnimationGraph("BFCOAttackstart_1");
				spdlog::debug("Charge release sent: stage={} reason='{}' result={}.", a_stage, a_reason, sent);
			});
		}

		void HandleSprintChainInput(RE::PlayerCharacter& a_player, ChainAttackKind a_kind)
		{
			const bool windowOpen = a_kind == ChainAttackKind::kPower ?
				_powerWindowOpen.load() : _normalWindowOpen.load();
			if (windowOpen) {
				DispatchSprintChainEvent(a_player, a_kind);
			} else {
				spdlog::debug(
					"Sprint {} chain input ignored outside its MCO window.",
					a_kind == ChainAttackKind::kPower ? "power" : "normal");
			}
		}

		static void DispatchSprintChainEvent(RE::PlayerCharacter& a_player, ChainAttackKind a_kind)
		{
			if (a_kind == ChainAttackKind::kPower) {
				SendSprintChainEvent(a_player, "attackPowerStartInPlace", "power");
			} else {
				SendSprintChainEvent(a_player, "attackStart", "normal");
			}
		}

		void ResetSprintChainState()
		{
			_sprintAttackActive.store(false);
			_normalWindowOpen.store(false);
			_powerWindowOpen.store(false);
		}

		static void SendSprintChainEvent(
			RE::PlayerCharacter& a_player,
			std::string_view a_event,
			std::string_view a_kind)
		{
			const bool sent = a_player.NotifyAnimationGraph(a_event);
			spdlog::debug(
				"Sprint {} chain input dispatched as graph event '{}' result={}.",
				a_kind,
				a_event,
				sent);
		}

		static bool IsEligible(RE::PlayerCharacter& a_player)
		{
			bool airborne = false;
			if (!a_player.GetGraphVariableBool("bInJumpState", airborne) || !airborne) {
				return false;
			}

			bool firstPerson = false;
			if (a_player.GetGraphVariableBool("IsFirstPerson", firstPerson) && firstPerson) {
				return false;
			}

			const auto* state = a_player.AsActorState();
			return state && state->GetWeaponState() == RE::WEAPON_STATE::kDrawn &&
				state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
				state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				state->GetFlyState() == RE::FLY_STATE::kNone && !a_player.IsInKillMove();
		}

		static bool CanStartSprintPowerAttack(RE::PlayerCharacter& a_player)
		{
			bool firstPerson = false;
			if (a_player.GetGraphVariableBool("IsFirstPerson", firstPerson) && firstPerson) {
				return false;
			}

			const auto* state = a_player.AsActorState();
			return state && state->IsSprinting() &&
				state->GetWeaponState() == RE::WEAPON_STATE::kDrawn &&
				state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
				state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				state->GetFlyState() == RE::FLY_STATE::kNone && !a_player.IsInKillMove();
		}

		static bool CanStartGroundPowerAttack(RE::PlayerCharacter& a_player)
		{
			bool bashing = false;
			a_player.GetGraphVariableBool("IsBashing", bashing);
			if (a_player.IsBlocking() || bashing) {
				return false;
			}

			bool firstPerson = false;
			if (a_player.GetGraphVariableBool("IsFirstPerson", firstPerson) && firstPerson) {
				return false;
			}

			bool airborne = false;
			if (a_player.GetGraphVariableBool("bInJumpState", airborne) && airborne) {
				return false;
			}

			const auto* state = a_player.AsActorState();
			return state && !state->IsSprinting() &&
				state->GetWeaponState() == RE::WEAPON_STATE::kDrawn &&
				state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
				state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				state->GetFlyState() == RE::FLY_STATE::kNone && !a_player.IsInKillMove();
		}

		static void SendJumpAttackEvent(
			RE::PlayerCharacter& a_player,
			std::string_view a_event,
			std::string_view a_kind)
		{
            JumpDiagnostics::Request(a_kind);
			// Preserve the baseline path when physically grounded (including its
			// bInJumpState landing overlap), and on unverified runtimes.
			if (a_player.IsInMidair() && Runtime::HooksVerified()) {
				const auto before = JumpHandoff::Read(a_player);
				if (before.AirborneOwner()) {
					const bool stopped = a_player.NotifyAnimationGraph("MCO_JumpStop");
					// Native dispatch can activate the destination subtree before it
					// returns. Verify actual clones, not Notify's acceptance boolean.
					const auto after = JumpHandoff::Read(a_player);
					if (!after.Ready() || !a_player.IsInMidair()) {
						JumpDiagnostics::Warn("Jump handoff unconfirmed: kind={} stop={} root={} default={} ready1HM={}; custom request withheld (not queued).",
							a_kind, stopped, after.rootState, after.defaultActive, after.ready1HM);
						return;
					}
					// Send immediately, before returning to ordinary input handling.
					const bool sent = a_player.NotifyAnimationGraph(a_event);
					JumpDiagnostics::Note("Jump handoff synchronous: kind={} root={}->14 default=1 ready1HM=1 stop={} event={} result={}.",
						a_kind, before.rootState, stopped, a_event, sent);
					return;
				}
				if (before.rootState != 14) {
					JumpDiagnostics::Warn("Jump owner unavailable or not jump/default: root={}; custom request withheld (not queued).", before.rootState);
					return;
				}
			}
			const bool graphSent = a_player.NotifyAnimationGraph(a_event);
			JumpDiagnostics::Note(
				"Airborne {} input dispatched directly as graph event '{}' result={}.",
				a_kind,
				a_event,
				graphSent);
		}

		std::atomic_bool _animationSinkReady{ false };
		std::atomic_bool _animationSinkFailed{ false };  // Log a failure once, not on every input.
		std::atomic_bool _sprintAttackActive{ false };
		std::atomic_bool _blockInputKnown{ false };
		std::atomic_bool _blockHeld{ false };
		std::atomic<std::uint64_t> _blockReleaseEpoch{ 0 };
		std::atomic<std::int64_t> _bashPowerRequestTime{ 0 };
		BashChainBuffer _bashChain;
		ImmediateBashRequest _immediateBash;
		BashAnnotations _bashAnnotations;
		std::atomic_bool _normalWindowOpen{ false };
		std::atomic_bool _powerWindowOpen{ false };
		std::mutex _chargeLock;
		ChargeRelease _charge;
		LoopCharge _loopCharge;
		std::mutex _blockRecoveryLock;
		WeaponArtStart _weaponArtStart;
		BlockRecovery _blockRecovery;
		MoveRecovery _moveRecovery;
		std::unordered_set<std::uint32_t> _pressedKeys;
	};

	bool ConfigureLogger()
	{
		try {
			std::filesystem::path path;
			if (const auto directory = SKSE::log::log_directory()) {
				path = *directory / "MCOExpanded.log";
			} else {
				path = std::filesystem::current_path() / "Data/SKSE/Plugins/MCOExpanded.log";
			}

			std::error_code error;
			std::filesystem::create_directories(path.parent_path(), error);
			auto logger = Logging::FileLogger(Settings::GetSingleton().enableMainLog, path, "global", Settings::GetSingleton().enableDetailedLog);
			spdlog::set_default_logger(std::move(logger));
			spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
			return true;
		} catch (...) {
			return false;
		}
	}

	void OnSKSEMessage(SKSE::MessagingInterface::Message* a_message)
	{
		if (a_message->type == SKSE::MessagingInterface::kPreLoadGame ||
			a_message->type == SKSE::MessagingInterface::kNewGame) MCOExpandedInput::GetSingleton().CancelImmediateBash();
		if (a_message->type == SKSE::MessagingInterface::kPostPostLoad) JumpOwnership::Install();
		if (a_message->type == SKSE::MessagingInterface::kPreLoadGame ||
			a_message->type == SKSE::MessagingInterface::kNewGame) JumpOwnership::Reset();
		if (a_message->type == SKSE::MessagingInterface::kPostLoad) {
			Settings::GetSingleton().ResolveKeys(AttackKeys::OtherModLoaded());
			const auto power = Settings::GetSingleton().PowerBinding(), art = Settings::GetSingleton().WeaponArtBinding();
			spdlog::info("Attack keys: power={} (modifier {}), weapon art={} (modifier {}).", power.key, power.modifier, art.key, art.modifier);
			MCOUI::Register();
		} else if (a_message->type == SKSE::MessagingInterface::kDataLoaded) {
			PerklessBash::Install();
			OCPAPowerBash::Install([](std::uint32_t key, int modifier) {
				return MCOExpandedInput::GetSingleton().TryImmediatePowerBash(key, modifier);
			});
			AttackKeys::Install([](std::uint32_t key, int modifier) {
				return MCOExpandedInput::GetSingleton().TryImmediatePowerBash(key, modifier);
			});
			JumpDiagnostics::Install();
			NPCCharge::Install();
			AttackSpeed::Install();
			AttackType::Install();
			MoveReleaseHook::Install();
			if (GetModuleHandleW(L"MCOBlockRecovery.dll"))
				spdlog::info("Block recovery: MCO Block Recovery is loaded; the built-in option stays inactive.");
			if (GetModuleHandleW(L"MCO.dll"))
				spdlog::info("Move recovery: MCO Universal Support is loaded; the built-in option stays inactive.");
			MCOExpandedInput::GetSingleton().Register();
		} else if (
			a_message->type == SKSE::MessagingInterface::kPostLoadGame ||
			a_message->type == SKSE::MessagingInterface::kNewGame) {
			MCOExpandedInput::GetSingleton().RegisterAnimationSink();
		}
	}
}

// One DLL for 1.5.97, 1.6.1170 and 1.7.104. The default data also declares the address library format of 1.7.99+.
SKSE_PLUGIN_VERSION = []() noexcept {
	SKSE::PluginVersionData data{};
	data.PluginVersion(REL::Version{ 1, 0, 1, 0 });
	data.PluginName("MCOExpanded");
	data.AuthorName("Giowwz");
	data.UsesAddressLibrary();
	data.UsesUpdatedStructs();
	return data;
}();

// Only 1.5.97 calls this; later versions read the data above.
SKSE_PLUGIN_QUERY(const SKSE::QueryInterface* a_skse, SKSE::PluginInfo* a_pluginInfo)
{
	a_pluginInfo->name = SKSEPlugin_Version.pluginName;
	a_pluginInfo->infoVersion = SKSE::PluginInfo::kVersion;
	a_pluginInfo->version = SKSEPlugin_Version.pluginVersion;
	return !a_skse->IsEditor() && a_skse->RuntimeVersion() == SKSE::RUNTIME_SSE_1_5_97;
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
    std::ostringstream startup;
    auto startupSink = std::make_shared<spdlog::sinks::ostream_sink_mt>(startup);
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("startup", startupSink));
    Settings::GetSingleton().Load();
    // A null logger is installed first so a failed file open cannot retain the startup stream.
    spdlog::set_default_logger(Logging::FileLogger(false, {}, "global"));
    ConfigureLogger();
    if (!startup.str().empty()) spdlog::info("Startup settings:\n{}", startup.str());
	spdlog::info("MCOExpanded 1.0.1 loading on Skyrim {}.", REL::Module::get().version().string());
	spdlog::debug("Jump-development: synchronous parent handoff with runtime clone verification; no deferred attacks.");

	auto* messaging = SKSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(OnSKSEMessage)) {
		spdlog::critical("Failed to register SKSE messaging listener.");
		return false;
	}

	return true;
}

