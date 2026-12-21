# Changelog

Offsets updates for new game patches are not listed here. They're published in the
[`offsets/`](offsets) folder and the menu downloads them on its own.

## v1.1.4

- **Use any copy of the game.** The launcher has a new **Game** row: switch between installs with **< >**,
  or click **Browse** to pick a folder on any drive. Steam's copy is still the default.
- **New copies are found when you start them.** Keep the launcher open, start the game, and that copy is
  added and selected.
- **Auto-Start is separate for each copy**, so switching no longer mixes up what is installed where.
- **Restart opens the same copy** you were playing.
- **Other mods are left alone.** If another mod already uses `version.dll` in the game folder, the menu
  doesn't overwrite or delete it.
- **Less work in the background.** The launcher no longer searches Steam's folders and every running
  program every few seconds.

## v1.1.3

- **Updating no longer leaves a `.old` file next to RefluxMenu.exe.** The previous version is kept as a
  fallback in `%APPDATA%\RefluxMenu\launcher_backup` instead (only the last one). A `.old` file left by
  an earlier update is moved there the next time you start the menu.

## v1.1.2

- **99 Showdowns in Hell saves are safe again.** The challenge mode runs as story level 5, but the menu
  treated anything above 4 as broken: with Auto-Sync on, any edit during the challenge wrote level 4 into
  your challenge save, and Fix Save "repaired" level 5 down to 4. The menu now keeps level 5 as it is,
  the same way the game does, and doesn't limit the challenge's round count to 3.
- **99 Showdowns in Hell no longer gets "fixed" into a broken run.** The challenge has no lives and no
  starting hand, but Fix Save counted that as problems and gave it lives and a hand. The Story Level row is
  locked while the challenge runs, and the Round row goes up to 98 there.
- **The Match tab works during matches.** The overlay said "NOT IN MATCH" in every story match and kept
  the intoxication rows, Sober Up and Instant Win switched off. It now sees the match as soon as it starts,
  in both Attach and Auto-Start mode, and shows the same turn number as the game.
- **Winning more than 3 times on a level is no longer "fixed" away.** After the third win you can keep
  playing on the same level, and the game keeps counting (4, 5, ...). Fix Save flagged that as an issue and
  set you back to 3. The Round row now goes up to 99.
- **No false "Fix Save (1 Issue)" after losing a match.** Losing saves a "go to the restroom, then rematch"
  state that the game handles itself. Fix Save called it stuck and cleared it, skipping the game's own
  rematch. It now leaves it alone.
- **Rounds Played now says "(Session)"**: the game doesn't store it in the save.
- **A queued save restore can't be swapped for another one by mistake.** If the launcher and the in-game
  menu both queued a restore, the second one said "Queued" but the first backup was the one restored.
  Now the second window tells you a restore is already waiting.
- **Restored saves get the time of the restore** instead of the backup's old date, so Steam Cloud sees
  them as your newest files.

## v1.1.1

- **Updates download the parts they need.** The in-game menu now downloads only the updated
  `RefluxCore.dll`. The launcher downloads its new `RefluxMenu.exe` plus the two DLLs from the release and
  installs those into the game right away. The DLLs built into `RefluxMenu.exe` are only used the very
  first time you install. Every download is checked (checksum and version) before anything is replaced.
- **If an update is already out when you click Install**, the launcher installs that newer version
  straight from GitHub instead of the older copy inside your download.
- **Max intoxication stops at 99**, the game's own limit. Base Max Intoxication and Permanent Intox Bonus
  can no longer add up to more than that, and the save never gets a bigger value than the game allows.
- **Clearer labels for values that don't last.** Base Max Intox, Base Max Hand and Max Soul Slots now say
  "(Session)": the game resets them to your level's values every time it loads. For a lasting change to
  max intoxication, use Permanent Intox Bonus.

## v1.1.0

- **One file to download.** `RefluxMenu.exe` now has everything built in: no zip, nothing to unzip.
  Put it anywhere and run it.
- **Simpler, safer updates.** The launcher and the in-game menu both update from that one file. It's
  checked before use (download checksum, version, and both parts inside it), and if anything doesn't
  match, your current version stays as it is.
- Updating from v1.0.x works as usual, from the launcher or in the game. The launcher tidies up the
  old `RefluxCore.dll` and `version.dll` that the zip left next to it.

## v1.0.1

Safety fixes for save editing and save backups. Update recommended.

- **Coins stop at 999**, the game's own limit. The old **+1k Coins** button is now **Max Coins**, and
  the Coins field no longer accepts more than 999. If you already have more than that, the menu leaves it alone.
- **Undo is safer.** It now puts back only the values you changed, so it no longer rewinds rounds, XP or
  levels you earned since. If you start a new run, the old undo point is dropped instead of being
  applied to the new run.
- **Max intoxication can't drop to 0 or below.** Base Max Intoxication and Permanent Intox Bonus now
  keep their total at 1 or more, because a save with a max of 0 could break the next match.
- **Backups are checked.** A backup only counts if every save file copied completely. If the game was
  saving at that moment, the backup is retried and, if it still fails, thrown away instead of being kept half-done.
- **Damaged backups are never loaded.** Before loading a backup, every file in it is checked. If one
  is broken, your current saves are not touched.
- **Failed loads undo themselves properly.** If a save file is locked while a backup is loading, every
  file goes back to how it was, including files the backup would have added.
- Your current saves can still be backed up and replaced even if they are already damaged.

## v1.0.0

First public release.

- In-game overlay with Match, Stats, Run and Config tabs
- God Mode, frozen lives, and editing for coins, XP, intoxication, hand size and more
- Save backups, with Load, Queue (restore when you quit) and Restart (quit, restore, relaunch in about 2 seconds)
- Auto-Start install that loads the menu with the game, plus rollback and uninstall
- Attach mode that changes no game files
- Game version picker: Auto, or a specific build, with offsets kept per build
- Updates your way: one **Updates** button switches between **Manual** (an **Update** button appears when a new version is out) and **Auto** (new versions install by themselves). Every download is checked against its SHA-256
- Offsets updated separately from the app, matched to your installed game build
- Detects when antivirus removed the installed files and offers a one-click repair
