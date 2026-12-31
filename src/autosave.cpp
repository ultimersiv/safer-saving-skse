#include "autosave.h"

#include "pch.h"

#include "config.h"
#include "notification.h"
#include "save-files.h"
#include "save-guard.h"

namespace
{
namespace Config    = SaferSaving::Config;
namespace SaveFiles = SaferSaving::SaveFiles;

constexpr auto kDisableSaving = RE::PlayerCharacter::ByCharGenFlag::kDisableSaving;
constexpr const char* kNotification{"Autosaving..."};

// the load menu renders an entry from the file name alone, so every field has to be real:
// <Kind><N>_<id>_<modded>_<name hex>_<location>_<play minutes>_<stamp>_<level>_1
constexpr std::string_view kNamePrefix{"Autosave"};
// vanilla rotation stays inside iAutoSaveCount, so 101 upwards never collides with it
constexpr std::uint32_t kSlotBase{100};
constexpr const char* kUnknownLocation{"Skyrim"};

// a longer gap is a pause, a load or a stall, and must not count as play time
constexpr std::uint32_t kMaxStepMS{250};
// play time before a save the engine refused is tried again; below the shortest interval
constexpr std::uint32_t kRetryMS{30 * 1000};
// kSaveGame comes before a write of about half a second; the rest is slack for a slow disk
constexpr std::uint32_t kWriteMS{10 * 1000};
constexpr std::int32_t kMinMinutes{1};
// six digits in the file name
constexpr std::int64_t kMaxPlayMinutes{999999};

// set by Configure on the main thread
std::uint32_t g_intervalMS{0};
std::uint32_t g_safeMS{0};
std::uint32_t g_slots{1};

// kSaveGame can arrive off the main thread; everything below it is main thread only
std::atomic<std::uint32_t> g_rearm{0};
static_assert(decltype(g_rearm)::is_always_lock_free);

std::uint32_t g_rearmSeen{0};
std::uint32_t g_lastTickMS{0};
std::uint32_t g_elapsedMS{0};
// how long saving has been possible without a break, capped at g_safeMS
std::uint32_t g_safeForMS{0};
std::uint32_t g_slot{0};
std::uint32_t g_generation{0};
bool g_due{false};
bool g_dispatched{false};
bool g_slotSeeded{false};

// asked of the engine but not yet confirmed by kSaveGame; empty when nothing is pending
std::string g_pendingName;
std::uint32_t g_pendingSlot{0};

// confirmed but maybe still being written; its slot is pruned kWriteMS after g_confirmedAtMS
std::string g_confirmedName;
std::uint32_t g_confirmedSlot{0};
std::uint32_t g_confirmedAtMS{0};

std::string HexOf(std::string_view a_text)
{
    constexpr char kDigits[]{"0123456789ABCDEF"};

    std::string out;
    out.reserve(a_text.size() * 2);
    for (const unsigned char c : a_text)
    {
        out.push_back(kDigits[c >> 4]);
        out.push_back(kDigits[c & 0xF]);
    }

    return out;
}

// cell id inside, worldspace outside; underscores go because the menu splits the name on them
std::string LocationName(RE::PlayerCharacter& a_player)
{
    const char* name = nullptr;
    if (const auto* cell = a_player.GetParentCell())
    {
        if (cell->IsInteriorCell())
        {
            name = cell->GetFormEditorID();
        }
        else if (const auto* world = cell->GetRuntimeData().worldSpace)
        {
            name = world->GetFormEditorID();
        }
    }

    if (!name || !*name)
    {
        return kUnknownLocation;
    }

    std::string location{name};
    std::erase(location, '_');
    return location.empty() ? kUnknownLocation : location;
}

std::uint32_t PlayMinutes(RE::PlayerCharacter& a_player)
{
    const auto seconds = a_player.GetPlayerRuntimeData().totalPlayingTime;
    if (seconds <= 0)
    {
        return 0;
    }

    return static_cast<std::uint32_t>((std::min)(seconds / 60, kMaxPlayMinutes));
}

std::string TimeStamp()
{
    const auto now = std::time(nullptr);
    std::tm local{};
    if (localtime_s(&local, &now) != 0)
    {
        return "00000000000000";
    }

    return std::format("{:04}{:02}{:02}{:02}{:02}{:02}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                       local.tm_hour, local.tm_min, local.tm_sec);
}

std::string SlotName(std::uint32_t a_slot, const RE::BGSSaveLoadManager& a_manager, RE::PlayerCharacter& a_player)
{
    return std::format("{}{}_{:08X}_{}_{}_{}_{:06}_{}_{}_1", kNamePrefix, kSlotBase + a_slot,
                       a_manager.currentCharacterID, a_manager.currentCharacterModded, HexOf(a_player.GetName()),
                       LocationName(a_player), PlayMinutes(a_player), TimeStamp(), a_player.GetLevel());
}

// which slot a file belongs to for this character, or zero; seeding and pruning share it so they
// can never disagree about what counts as ours
std::uint32_t SlotOf(std::string_view a_name, std::string_view a_ownId)
{
    if (!a_name.starts_with(kNamePrefix))
    {
        return 0;
    }

    const auto digits    = a_name.substr(kNamePrefix.size());
    std::uint32_t number = 0;
    const auto parsed    = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (parsed.ec != std::errc{} || number <= kSlotBase || number > kSlotBase + g_slots)
    {
        return 0;
    }

    const std::string_view rest{parsed.ptr, digits.data() + digits.size()};
    return rest.starts_with(a_ownId) ? number - kSlotBase : 0;
}

// by file time, because the engine save list is not reliably populated when a game has loaded
std::uint32_t NewestSlotOnDisk(const RE::BGSSaveLoadManager& a_manager)
{
    const auto& directory = SaveFiles::Directory();
    if (directory.empty())
    {
        return 0;
    }

    const auto ownId = SaveFiles::OwnId(a_manager);

    std::uint32_t newestSlot = 0;
    std::filesystem::file_time_type newestTime{};

    SaveFiles::ForEachEntry(directory,
                            [&](const std::filesystem::directory_entry& a_item)
                            {
                                // the ess alone; the co-save shares its time and a bak is older by definition
                                if (a_item.path().extension() != ".ess")
                                {
                                    return;
                                }

                                const auto name = SaveFiles::AsciiName(a_item.path().filename());
                                const auto slot = name ? SlotOf(*name, ownId) : 0;
                                if (slot == 0)
                                {
                                    return;
                                }

                                std::error_code ec;
                                const auto written = a_item.last_write_time(ec);
                                if (!ec && written > newestTime)
                                {
                                    newestTime = written;
                                    newestSlot = slot;
                                }
                            });

    return newestSlot;
}

// seeded here rather than on load: the save folder does not resolve at kPostLoadGame, but does by now
std::uint32_t NextSlot(const RE::BGSSaveLoadManager& a_manager)
{
    if (!g_slotSeeded)
    {
        g_slot       = NewestSlotOnDisk(a_manager);
        g_slotSeeded = true;
    }

    // only taken once the save is confirmed, so a refused one leaves the rotation where it was
    return (g_slot % g_slots) + 1;
}

// the timestamp in the name means the engine never overwrites a slot, so old files are ours to clear
void PruneSlot(std::uint32_t a_slot, std::string_view a_keep, const RE::BGSSaveLoadManager& a_manager)
{
    const auto& directory = SaveFiles::Directory();
    if (directory.empty())
    {
        return;
    }

    const auto ownId = SaveFiles::OwnId(a_manager);

    std::vector<std::filesystem::path> old;
    std::uintmax_t keptSize = 0;

    SaveFiles::ForEachEntry(directory,
                            [&](const std::filesystem::directory_entry& a_item)
                            {
                                // the ess, the co-save and any bak all carry the same name
                                const auto name = SaveFiles::AsciiName(a_item.path().filename());
                                if (!name || SlotOf(*name, ownId) != a_slot)
                                {
                                    return;
                                }

                                if (name->substr(0, name->find('.')) != a_keep)
                                {
                                    old.push_back(a_item.path());
                                }
                                else if (a_item.path().extension() == ".ess")
                                {
                                    std::error_code ec;
                                    const auto size = a_item.file_size(ec);
                                    keptSize        = ec ? 0 : size;
                                }
                            });

    // a write that failed must not take the slot's old save with it
    if (keptSize == 0)
    {
        logs::warn("{}.ess is missing or empty; slot {} keeps its old save", a_keep, a_slot);
        return;
    }

    for (const auto& path : old)
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
}

// the save kSaveGame names, without any folder or extension
std::string_view StemOf(std::string_view a_name)
{
    if (const auto slash = a_name.find_last_of("/\\"); slash != std::string_view::npos)
    {
        a_name.remove_prefix(slash + 1);
    }

    if (a_name.ends_with(".ess"))
    {
        a_name.remove_suffix(4);
    }

    return a_name;
}

// from the task queue after kSaveGame, which can be before the file is complete
void Confirm(std::string_view a_name)
{
    if (g_pendingName.empty() || a_name != g_pendingName)
    {
        return;
    }

    g_slot          = g_pendingSlot;
    g_confirmedSlot = g_pendingSlot;
    g_confirmedAtMS = RE::GetDurationOfApplicationRunTime();
    g_confirmedName = std::exchange(g_pendingName, {});
}

// what the engine would refuse with "You cannot save right now", plus our own veto behind the pause menu
bool CanDispatch(RE::PlayerCharacter* a_player)
{
    // the guard verdict already materialised, and flags we do not own too
    if (a_player->GetPlayerRuntimeData().byCharGenFlag.any(kDisableSaving))
    {
        return false;
    }

    // the engine would allow this one, but a save taken while paused resumes the game
    auto* ui = RE::UI::GetSingleton();
    if (ui && ui->GameIsPaused())
    {
        return false;
    }

    if (const auto* saveLoad = RE::BGSSaveLoadGame::GetSingleton())
    {
        if (saveLoad->GetSaveGameSaving() || saveLoad->GetSaveGameLoading() ||
            saveLoad->GetPositioningPlayerCharacter())
        {
            return false;
        }
    }

    // false skips the VR ESL probe
    const auto* data = RE::TESDataHandler::GetSingleton(false);
    if (data && data->GetGeometryRuntimeData().blockSave)
    {
        return false;
    }

    // some mods keep the journal open without pausing; a map lookup, so after the field reads
    return !ui || !ui->IsMenuOpen(RE::JournalMenu::MENU_NAME);
}

// from the task queue, a frame after Tick decided
void Write(std::uint32_t a_generation)
{
    g_dispatched = false;

    // a load since then, or autosave switched off, means this save is no longer wanted
    if (g_generation != a_generation || g_intervalMS == 0)
    {
        return;
    }

    auto* manager = RE::BGSSaveLoadManager::GetSingleton();
    auto* player  = RE::PlayerCharacter::GetSingleton();
    if (!manager || !player)
    {
        return;
    }

    // the sweep may be a quarter second stale by now, so make this one verdict exact
    SaferSaving::Reevaluate();
    if (!CanDispatch(player))
    {
        // still due, so the next tick tries again
        return;
    }

    const auto slot = NextSlot(*manager);
    const auto name = SlotName(slot, *manager, *player);

    // the slot's old file goes once kSaveGame names this one and the write has had time
    g_pendingName = name;
    g_pendingSlot = slot;

    SaferSaving::ShowNotification(kNotification);
    manager->Save(name.c_str());

    // a refused save sends no kSaveGame, so it is retried after a short wait instead of every frame
    g_due       = false;
    g_elapsedMS = g_intervalMS - kRetryMS;
}
} // namespace

void SaferSaving::AutoSave::Configure()
{
    // the mod switched off counts as autosave off, so a queued save is dropped too
    const auto minutes     = Config::enabled.GetValue() ? Config::autoSaveMinutes.GetValue() : 0;
    const auto clamped     = std::clamp(minutes, kMinMinutes, Config::kMaxIntervalMinutes);
    const auto slots       = std::clamp(Config::autoSaveSlots.GetValue(), Config::kMinSlots, Config::kMaxSlots);
    const auto interval    = minutes > 0 ? static_cast<std::uint32_t>(clamped) * 60u * 1000u : 0u;
    const auto safeSeconds = std::clamp(Config::autoSaveSafeSeconds.GetValue(), 0, Config::kMaxSafeSeconds);

    // switching back on starts a fresh interval rather than firing on stale progress
    if (g_intervalMS == 0 && interval != 0)
    {
        g_lastTickMS = 0;
        g_elapsedMS  = 0;
        g_safeForMS  = 0;
        g_due        = false;
    }

    g_intervalMS = interval;
    g_safeMS     = static_cast<std::uint32_t>(safeSeconds) * 1000u;
    g_slots      = static_cast<std::uint32_t>(slots);
}

void SaferSaving::AutoSave::OnGameLoaded()
{
    // a task queued by the old session must neither run nor leave dispatched set behind it
    ++g_generation;
    g_dispatched = false;
    g_lastTickMS = 0;
    g_elapsedMS  = 0;
    g_safeForMS  = 0;
    g_due        = false;
    g_slotSeeded = false;
    g_pendingName.clear();
    g_confirmedName.clear();
}

void SaferSaving::AutoSave::OnSaved(std::string_view a_name)
{
    // a counter, because this may not be the main thread and Tick owns the timer
    g_rearm.fetch_add(1, std::memory_order_relaxed);

    // the pending save is main thread state, so the match is made from the task queue
    if (const auto stem = StemOf(a_name); stem.starts_with(kNamePrefix))
    {
        SKSE::GetTaskInterface()->AddTask([name = std::string{stem}] { Confirm(name); });
    }
}

void SaferSaving::AutoSave::Tick()
{
    if (g_intervalMS == 0)
    {
        return;
    }

    // a save landed, ours or the player's, so the interval restarts
    if (const auto rearm = g_rearm.load(std::memory_order_relaxed); rearm != g_rearmSeen)
    {
        g_rearmSeen = rearm;
        g_elapsedMS = 0;
        g_due       = false;
    }

    // milliseconds since launch, so the time multiplier cannot skew the interval
    const auto now  = RE::GetDurationOfApplicationRunTime();
    const auto gap  = g_lastTickMS != 0 ? now - g_lastTickMS : 0u;
    const auto step = (std::min)(gap, kMaxStepMS);
    g_lastTickMS    = now;
    g_elapsedMS += step;

    if (!g_confirmedName.empty() && now - g_confirmedAtMS >= kWriteMS)
    {
        if (const auto* manager = RE::BGSSaveLoadManager::GetSingleton())
        {
            PruneSlot(g_confirmedSlot, g_confirmedName, *manager);
        }
        g_confirmedName.clear();
    }

    if (g_elapsedMS >= g_intervalMS)
    {
        g_due       = true;
        g_elapsedMS = 0;
    }

    // timed before a save is due, so one falling due after an unbroken safe run is not held back
    auto* player    = RE::PlayerCharacter::GetSingleton();
    const bool safe = player && CanDispatch(player);
    // a pausing menu blocks and unblocks with no tick in between, so a long gap breaks the run too
    g_safeForMS = safe && gap <= kMaxStepMS ? (std::min)(g_safeForMS + step, g_safeMS) : 0;

    // a blocked interval waits rather than skips: due stays set until a save is attempted
    if (!g_due || g_dispatched)
    {
        return;
    }

    if (!safe || g_safeForMS < g_safeMS)
    {
        return;
    }

    g_dispatched = true;

    // never save from inside an actor update; the task queue drains at the end of the frame
    SKSE::GetTaskInterface()->AddTask([generation = g_generation] { Write(generation); });
}
