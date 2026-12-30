#pragma once

// Runs one of the game's actions (attack, power attack...) as if the player had asked for it. Game thread only.
inline bool NativeAction(RE::PlayerCharacter& player, RE::BGSAction* action)
{
    std::unique_ptr<RE::TESActionData> data(RE::TESActionData::Create());
    if (!data) return false;
    data->source = RE::NiPointer<RE::TESObjectREFR>(&player);
    data->action = action;
    using Execute = bool (*)(RE::TESActionData*);
    static REL::Relocation<Execute> execute{ RELOCATION_ID(40551, 41557) };
    return execute(data.get());
}
