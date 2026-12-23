# Safer Saving SKSE

Skyrim has a few issues that can make saves unstable or cause them to become corrupted, such a saving during a heavy
script load.
This mod tries to minimize the chances of that happening for longer running playthroughs.

## When saving is blocked

- In combat
- With enemies nearby, the same test vanilla uses before it lets you wait or fast travel
- Moving, sprinting or sneaking
- Jumping or falling
- Swimming or flying
- Mid-attack, including bow draws, bashes and spellcasting
- Weapon or spell drawn, including the draw and sheathe animations
- Staggered, knocked down or ragdolled
- Bleeding out, unconscious or dying
- In a killmove or a killcam, including bow and spell kills
- Mounted
- Sitting, sleeping, or moving in or out of furniture
- In a paired or scripted animation
- During a scripted scene, when the game has taken your controls
- During a scripted camera shot, while the furniture camera is on, or while the idle camera
  circles you
- Holding an object with grab or telekinesis
- Trespassing
- For 30 seconds after a loading screen, and after loading a save or starting a new game
- Before the player's surroundings have finished loading in
- With the inventory, a container, barter, gift, magic, favourites, map, skills, dialogue, book,
  crafting, lockpicking, level-up, training, sleep/wait, mist or a loading screen open

The journal and the save/load menus are never blocked, so a deliberate manual save is always
available when you are standing still, unless you turn manual saves off (see below).

## Why won't it save?

Press the quicksave key while saving is blocked and a message in the corner tells you which check
stopped it, for example "Cannot save: In combat." Autosaves and saves made by scripts stay
silent, so nothing appears unless you asked to save. Turn the messages off with
`[Notification] bEnabled = false`. The "Cannot save:" lead-in is `[Notification] sPrefix`; a space
before the reason is added for you, and leaving it blank shows the reason on its own.

## Autosaves

The default configuration disables the game's own autosaves on pause, travel, waiting and resting.
In their place the mod takes its own save every 15 minutes of play, and only when saving is safe by
the checks above. Set `[Autosave] bDisableVanilla = false` to leave the game to its usual autosaves.

Only time the game is actually running counts toward the interval — it does not tick while paused,
in a menu that pauses the game, or on a loading screen. If the interval runs out while saving is
blocked, the save is not skipped: it waits until saving has been safe without a break for
`[Autosave] iSafeSeconds` (a second by default), however long that takes, so it does not fire the
moment you stop moving. `0` saves at the first safe moment. The save also waits while the game is
paused or the journal is open, even with a mod that keeps the game running behind the journal. Any
save you make yourself restarts the interval. `[Autosave] iIntervalMinutes` changes the interval,
`0` turns it off, and `[Autosave] iSlots` sets how many slots it rotates through. The
saves show in the load menu as autosaves of the current character, numbered from 101, so vanilla
autosaves and your own saves are never touched. The file sitting in a slot is deleted once the new
save in that slot has been written, so the count stays at `iSlots` per character. If the game
refuses an autosave, nothing is deleted and it tries again after 30 seconds of play.

Four of the switches this changes (`bSaveOnPause`, `bSaveOnTravel`, `bSaveOnWait`, `bSaveOnRest`)
are the same four in the game's own Settings, Gameplay menu. They are put back every time you close
the journal, so changing them in-game will not stick while this is on. They live in
`SkyrimPrefs.ini`, which the game writes out itself, so turning the setting off again may not
restore them. Vanilla has all four on, if you need to put them back by hand.

## No manual saves

Set `[Saves] bDisableManual = true` to turn off saving by hand: the Save entry in the journal and
the quicksave key. With `[Notification]` on, the quicksave key then shows "Cannot save: Manual
saves disabled." The timed autosave, the game's own autosaves if you left them on, saves made by
scripts and the console's `save` command still happen. It is off by default.

## Old saves

Manual saves pile up. The quicksave is one file and autosaves rotate, but `Save1`, `Save2`, `Save3`
keep going. Set `[Saves] iMaxManualSaves` to keep only that many per character. Every manual save
then moves the oldest past the limit to the Recycle Bin, along with their `.skse` co-saves.
Quicksaves, autosaves and other characters are never touched. The default of `0` keeps everything.

If you already have more than the limit, the extras go at your next manual save. Windows deletes
them outright instead if the Recycle Bin is turned off for that drive or a file is too big for it.

## Requirements

[SKSE](https://skse.silverlock.org/)

[Address Library](https://www.nexusmods.com/skyrimspecialedition/mods/32444)

Optional: [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352) for the in-game menu

## Installing

Drop into your Skyrim install dir, or install the archive with your mod manager. Safe to uninstall at any time.

## Configuration

Every check above can be turned off individually, and the post-load wait can be changed or
disabled. The defaults match the list above, so the mod works without touching anything.

Settings live in `Data/SKSE/Plugins/SaferSaving.ini`. Do not edit that file; it is overwritten
on update. Create `SaferSaving_custom.ini` beside it and copy in only the lines you want to
change:

```ini
[Movement]
bSneaking = false

[State]
; allows saving while seated, together with bFurniture below
bAnimationDriven = false

[Camera]
bFurniture = false

[Load]
iSettleSeconds = 10

[Autosave]
; keeps the game's own autosaves
bDisableVanilla = false
; save every 30 minutes instead of 15
iIntervalMinutes = 30

[Saves]
; keeps the newest 20 manual saves per character
iMaxManualSaves = 20
```

Anything you leave out keeps its default. Notes go on their own line starting with ;, since a number with text
after it is ignored and the default is used.

To switch the whole mod off without uninstalling it, set `[General] bEnabled = false`. Saving is then never blocked,
no messages show, no timed autosaves are made and no old saves are cleaned up, whatever the other settings say. The
game's own autosave switches are left as they are, so turn them back on in Settings, Gameplay if you want them.

## In-game menu

With [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352) installed, every setting
is also in the Mod Control Panel under Safer Saving. The General page has the on/off switch for the whole mod, the
notification, the post-load wait, autosaves, manual saves and old saves; the Checks page has every check. Changes
take effect at once, with no restart, and are saved to `SaferSaving_custom.ini` so they are still there next time. A
setting put back to its default is taken out of that file again. Saving from the menu rewrites the whole file, which drops
comments at its very end and any line it cannot read, so the file as it was before your first change each session
is kept as `SaferSaving_custom.ini.bak`. Each page has a Reset to defaults button for its own settings.

The menu is optional. Without the framework the mod works the same, and the ini is the way to change it.

If your SKSE Menu Framework is too old for the menu, SaferSaving.log says which part is missing and the menu
stays off.

## Building

```
git clone --recurse-submodules <this repo>
xmake f -m releasedbg -y
xmake package
```

That produces `build/packages/SaferSaving-<version>.zip`, laid out for a mod manager. To copy the
DLL straight into a mod folder on every build instead, set `XSE_TES5_MODS_PATH` to your mod
manager's mods directory before running `xmake`. Requires xmake 3.0 or newer and MSVC with C++23.

Run the unit tests with `xmake build tests` followed by `xmake test`.

## License

Copyright (c) 2026 Ultimersiv

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License, version 3, as published by the
Free Software Foundation.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
this program. If not, see <https://www.gnu.org/licenses/>.
