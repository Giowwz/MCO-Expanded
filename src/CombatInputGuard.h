#pragma once

// Decides whether an attack key press belongs to gameplay. Pure, so it is unit tested.
struct CombatInputGuard
{
    bool paused = false;
    bool playerInputBlocked = false;
    bool typing = false;
    bool menuOpen = false;  // Item menus and dialogue, which some mods run unpaused.
    bool fightingEnabled = true;

    // Null when the press may start or chain an attack.
    const char* Rejection() const
    {
        if (paused) return "paused";
        if (typing) return "typing";
        if (menuOpen) return "menu_open";
        if (playerInputBlocked) return "player_input_blocked";
        if (!fightingEnabled) return "fighting_controls_disabled";
        return nullptr;
    }
};
