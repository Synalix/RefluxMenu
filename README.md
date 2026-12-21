<p align="center">
  <img src="assets/banner.png" alt="RefluxMenu, a mod menu for Drunken Goddess Reflux" width="100%">
</p>

A mod menu for **Drunken Goddess Reflux** on Steam. It sits on top of the game as an overlay, so you
can change your intoxication, coins, lives and more while you play, back up your save before trying
something risky, and jump back to it in a couple of seconds.

<!-- Put a wide screenshot or GIF of the menu over the game here, e.g.:
![RefluxMenu over the game](assets/hero.png)
-->

> [!WARNING]
> Some antivirus programs might flag or delete the menu. [Learn why and how to allow it](#antivirus).

## Features

<img src="assets/femme_stand.png" alt="Femme Soule" align="right" width="140">

- **Intoxication editing**: set your and Femme's current and max intoxication during a round.
- **God Mode** (F2): your intoxication stays at zero.
- **Freeze lives** so a bad round doesn't end your run.
- **Stat editing**: coins, player level, XP, story level, highest round, soul slots, hand size and more.
- **Save backups**: one click to back up, and one click to go back, even with the game running.
- **Updates your way**: click **Update** yourself, or switch to Auto and it installs by itself. Offsets for game patches update on their own.

<!-- Screenshots of each tab, e.g.:
| Match | Stats | Run | Config |
|---|---|---|---|
| ![](assets/match.png) | ![](assets/stats.png) | ![](assets/run.png) | ![](assets/config.png) |
-->

<br clear="right">

## Getting started

1. Download `RefluxMenu.exe` from the latest [release](../../releases/latest) and put it anywhere. It's
   the only file you need: the other files on the release page are used by the built-in updater.
2. Run `RefluxMenu.exe` and pick one:
   - **Install Auto-Start**: the menu opens by itself every time you start the game.
   - **Attach Now**: start the game first, then click this. Nothing gets installed.
3. In the game, press **Insert** to open the menu.

*Use at your own risk. See the [disclaimer](#disclaimer).*

<!-- Screenshot of the launcher window, e.g.:
![Launcher](assets/launcher.png)
-->

> [!NOTE]
> The menu uses your Steam install by default, on any drive. Got another copy? See
> [More than one install](#installs).

## Antivirus

Some antivirus programs flag the menu's `version.dll`, because a lot of game mods load the same way.
It isn't guaranteed to happen, and the full source code is here if you want to check it or
[build it yourself](#building-it-yourself).

If your antivirus deletes it, the launcher notices and shows a **Repair** button. To stop it from
happening again, add the game folder to your exclusions. In Windows Security:

1. Open **Virus & threat protection** → **Manage settings**.
2. Scroll to **Exclusions** → **Add or remove exclusions**.
3. Click **Add an exclusion** → **Folder** and pick the game's folder.

Every release is built from this code by GitHub Actions, with a public build log. GitHub lists a
SHA-256 next to each file on the Releases page, so you can check that your download matches.

## More info

<details>
<summary><b>Save backups</b></summary>

<br>

Backups go to `%APPDATA%\RefluxMenu\save_backups`. Your actual saves stay where the game keeps them.

When you pick a backup you can:

- **Load** it while the game is closed.
- **Queue** it, so it's restored the next time you quit.
- **Restart**, which closes the game, restores the backup and starts the game again in about two seconds.

Before any restore, the menu backs up the save you have at that moment, so you can always go back.
If that save is already backed up, or already is the backup you picked, no extra copy is made.

A restore is all or nothing: if any save file can't be replaced (for example Steam is still syncing
it), your saves are left exactly as they were.

If Steam asks about a Cloud conflict after a restore, pick the **local** files.

</details>

<details>
<summary><b>Updates and offline play</b></summary>

<br>

When the menu starts, it checks for two things:

- **A new version of the app.** The **Updates** button at the bottom right of the launcher and the
  in-game menu switches between two modes. **Manual** (default): when a new version is out, an
  **Update** button appears and nothing installs until you click it. **Auto**: new versions install
  by themselves. A downloaded update is applied the next time you start the game, or right away with
  **Restart**, which closes the game and starts it again. If the new version fails to load, the menu
  goes back to the version that worked. Every download is checked against GitHub's SHA-256 and its
  version number before it's used, and the menu never installs a version older than the one you have.
- **New offsets.** Game patches can move the memory locations the menu reads. Offsets for each game
  version live in the [`offsets`](offsets) folder, and the menu picks the one that matches your game.

The launcher shows which game version it detected. If
you need offsets for a different game version, pick it with the **< >** buttons; **Auto** goes back
to the detected one.

No internet? Nothing breaks. The menu keeps what it had and tries again next time.

If the game updates before new offsets are out, the **Scan UE5** button in the Config tab can usually
find them by itself.

</details>

<details id="installs">
<summary><b>More than one install</b></summary>

<br>

The launcher's **Game** row shows which copy of the game it works with. Steam's copy is the default.

- **Add a copy:** keep the launcher open and start the game from it, or click **Browse** and pick its folder.
- **Switch:** use the **< >** buttons. Your choice is remembered.

Auto-Start is installed and removed for each copy separately. Your saves and backups are shared,
because the game keeps one set of saves per Windows user.

</details>

<details>
<summary><b>Uninstalling</b></summary>

<br>

Open `RefluxMenu.exe` and click **Uninstall**. That removes `version.dll` from the selected game folder. The
game's own files are never changed.

</details>

<details id="building-it-yourself">
<summary><b>Building it yourself</b></summary>

<br>

You need Visual Studio with the **Desktop development with C++** workload. No other libraries.

```powershell
git clone https://github.com/Synalix/RefluxMenu.git
cd RefluxMenu
.\build.bat
```

The `build` folder ends up with `RefluxMenu.exe`, which already contains `RefluxCore.dll` and `version.dll`
(they're also left next to it, separately).

`.\build.bat dev` makes a dev build in `build-dev` instead. It has debug symbols, shows a **DEV**
badge, and never updates itself from GitHub.

</details>

## Disclaimer

This is a fan project and isn't affiliated with the game's developers or publisher. You use it at your
own risk. If something breaks, including a lost or corrupted save, that's on you, even if you made a
backup with this tool.

Found a bug, or the menu stopped working after a game update? Open an [issue](../../issues).

## License

The code is [MIT](LICENSE). The artwork in this README is from Drunken Goddess Reflux, © Alliance Arts
Inc., and isn't covered by that license.

<p align="center">
  <img src="assets/femme_bow.gif" alt="Femme Soule bowing" width="160"><br>
  <sub>Thanks for stopping by!</sub>
</p>
