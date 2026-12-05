#include "pch.h"

#include "autosave-blocker.h"
#include "autosave.h"
#include "config.h"
#include "input-listener.h"
#include "menu-listener.h"
#include "save-guard.h"
#include "save-prune.h"
#include "ui.h"

namespace
{
struct PlayerUpdate
{
    static void thunk(RE::PlayerCharacter* a_player, float a_delta)
    {
        func(a_player, a_delta);
        SaferSaving::Tick();
        SaferSaving::AutoSave::Tick();
    }

    static inline REL::Relocation<decltype(thunk)> func;
};

struct QuickSaveCanProcess
{
    static bool thunk(RE::MenuEventHandler* a_handler, RE::InputEvent* a_event)
    {
        // every quicksave event, as which one saves is unknown; not via the flag, which would stall the timed autosave
        if (a_event && SaferSaving::ManualSavesDisabled() && SaferSaving::IsQuicksaveEvent(*a_event))
        {
            return false;
        }

        // refresh before the original so it holds whether the flag is read here or in ProcessButton
        if (a_event && SaferSaving::IsQuicksavePress(*a_event))
        {
            SaferSaving::Reevaluate();
        }
        return func(a_handler, a_event);
    }

    static inline REL::Relocation<decltype(thunk)> func;
};

void InstallHooks()
{
    // Actor::Update is 0AD on SE/AE; VR adds a virtual earlier, shifting everything past 0x82 by one
    const std::size_t index = REL::Module::IsVR() ? 0xAE : 0xAD;

    REL::Relocation<std::uintptr_t> vtbl{RE::VTABLE_PlayerCharacter[0]};
    PlayerUpdate::func = vtbl.write_vfunc(index, PlayerUpdate::thunk);

    // MenuEventHandler::CanProcess is 01 everywhere; only ProcessButton shifts on AE and VR
    REL::Relocation<std::uintptr_t> quickSave{RE::VTABLE_QuickSaveLoadHandler[0]};
    QuickSaveCanProcess::func = quickSave.write_vfunc(0x1, QuickSaveCanProcess::thunk);
}

// kSaveGame carries the name of the save, null terminated
std::string_view SavedName(const SKSE::MessagingInterface::Message& a_message)
{
    const auto* name = static_cast<const char*>(a_message.data);
    return name ? std::string_view{name} : std::string_view{};
}

void OnMessage(SKSE::MessagingInterface::Message* a_message)
{
    if (!a_message)
    {
        return;
    }

    switch (a_message->type)
    {
        // every plugin is loaded by now, so the framework can be found whatever the load order
        case SKSE::MessagingInterface::kPostLoad:
            SaferSaving::UI::Register();
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            SaferSaving::RegisterMenuListener();
            SaferSaving::RegisterInputListener();
            SaferSaving::ApplyAutosaveBlock();
            break;
        case SKSE::MessagingInterface::kPostLoadGame:
            SaferSaving::OnGameLoaded();
            SaferSaving::ApplyAutosaveBlock();
            SaferSaving::AutoSave::OnGameLoaded();
            break;
        case SKSE::MessagingInterface::kNewGame:
            SaferSaving::BeginSettle();
            SaferSaving::ApplyAutosaveBlock();
            SaferSaving::AutoSave::OnGameLoaded();
            break;
        case SKSE::MessagingInterface::kSaveGame:
            SaferSaving::AutoSave::OnSaved(SavedName(*a_message));
            SaferSaving::SavePrune::OnSaved(SavedName(*a_message));
            break;
        default:
            break;
    }
}
} // namespace

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse);
    SaferSaving::Config::Load();
    SaferSaving::AutoSave::Configure();
    SaferSaving::SavePrune::Configure();
    InstallHooks();
    if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage))
    {
        logs::error("failed to register messaging listener");
        return false;
    }
    return true;
}
