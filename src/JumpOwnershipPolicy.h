#pragma once
#include <string_view>
#include <cstdint>
#include "RecoveryEvents.h"

namespace JumpOwnership
{
    inline std::uintptr_t ResolveSender(std::uintptr_t local, std::uintptr_t external, bool sameCharacter)
    {
        return local ? local : (sameCharacter ? external : 0);
    }
    // These are the verified 0_Master wildcard transitions that replace Default.
    // moveStart/Stop and JumpUp/Down are deliberately NOT in this list.
    inline bool ReplacesRootAnimation(std::string_view event)
    {
        return event == "JumpStandingStart" || event == "JumpDirectionalStart" ||
               event == "JumpFall" || event == "JumpFallDirectional" ||
               event == "JumpLand" || event == "JumpLandDirectional" || event == "JumpLandEnd";
    }
    inline bool ReleaseEvent(std::string_view event)
    {
        return event == "attackStop" || event == "PowerAttackStop" ||
               event == "MCO_EndAnimation" || IsRecoveryEvent(event);
    }
    inline bool GuardRoot(bool owned, int state, std::string_view event)
    {
        return owned && state == 14 && ReplacesRootAnimation(event);
    }
    inline bool GuardReadyCleanup(bool owned, std::string_view machine, int state,
        std::string_view event, bool sameMachineTemplateSender)
    {
        return owned && machine == "1HM_Behavior" && state == 10 &&
               event == "attackStop" && sameMachineTemplateSender;
    }
    // Guard only external ordinary selection at the owned attack subtree.
    // Lifecycle events emitted by clips/templates must retain their original meaning.
    inline bool OrdinaryAttackTarget(std::string_view machine, int state, std::string_view event)
    {
        const bool target = (machine == "1HM_Behavior" && state == 10) || machine == "1HM_AttackBehavior";
        return target && (event == "attackStart" || event == "attackPowerStartInPlace");
    }
    inline bool GuardOrdinaryAttack(bool owned, std::string_view machine, int state,
        std::string_view event, bool knownExternal, bool normalWindowOpen = false, bool powerWindowOpen = false)
    {
        if (!owned || !knownExternal || !OrdinaryAttackTarget(machine, state, event)) return false;
        return event == "attackStart" ? !normalWindowOpen : !powerWindowOpen;
    }
    struct Lifetime
    {
        bool jumpAttackActive{};
        bool pendingLanding{};
        bool normalWindowOpen{};
        bool powerWindowOpen{};
        bool normalHoldSent{};
        void ClearWindows()
        {
            normalWindowOpen = powerWindowOpen = normalHoldSent = false;
        }
        // Returns true only for a changed authored window, never for repeated annotations.
        bool OnAnimation(std::string_view event)
        {
            if (!jumpAttackActive) return false;
            if (event == "MCO_WinOpen" && !normalWindowOpen) {
                normalWindowOpen = true;
                normalHoldSent = false;
                return true;
            }
            if (event == "MCO_WinClose" && normalWindowOpen) {
                normalWindowOpen = false;
                return true;
            }
            if (event == "MCO_PowerWinOpen" && !powerWindowOpen) {
                powerWindowOpen = true;
                return true;
            }
            if (event == "MCO_PowerWinClose" && powerWindowOpen) {
                powerWindowOpen = false;
                return true;
            }
            return false;
        }
        bool TakeNormalHold(bool enabled, bool held, bool eligible)
        {
            if (!jumpAttackActive || !normalWindowOpen || normalHoldSent || !enabled || !held || !eligible) return false;
            normalHoldSent = true;
            return true;
        }
        void CancelNormalHold() { normalHoldSent = true; }
        bool Begin(int state)
        {
            if ((state != 410 && state != 415) || jumpAttackActive) return false;
            jumpAttackActive = true;
            pendingLanding = false;
            ClearWindows();
            return true;
        }
        bool ObserveLanding(bool midair)
        {
            if (!jumpAttackActive || midair || pendingLanding) return false;
            pendingLanding = true;
            return true;
        }
        bool End()
        {
            ClearWindows();
            if (!jumpAttackActive) return false;
            jumpAttackActive = false;
            return true;
        }
        bool ConsumeLanding()
        {
            const bool pending = pendingLanding;
            pendingLanding = false;
            return pending;
        }
    };
}
