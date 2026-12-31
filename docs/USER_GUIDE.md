# Boto VR: user guide

The short version is in the [README](../README.md). This guide has the rest: installing and removing in detail, your games, mods and texture packs, performance, troubleshooting and what a bug report holds. The controls are in [CONTROLS.md](CONTROLS.md) and the settings in [SETTINGS.md](SETTINGS.md).

## Status and known issues

The changes are listed in [CHANGELOG.md](CHANGELOG.md).

Known issues:

- Fire Emblem: Path of Radiance: the watchdog patch is for the US version only.
- SteamOS places the sound at Boto VR's window while it is visible. There is no per-app switch.

## Requirements

- A Steam Frame with about 300 MB free, plus your games
- Your own GameCube, Wii, N64 and Wii U games, dumped from your own discs, cartridges and console

Developer Mode is not needed.

## Install, update and uninstall

The README has the download, Frametanium and FrameDrop. The program is in `~/botovr` on the Frame. `install.sh --dry-run` shows what would happen without changing anything.

**Update** on the Games tab (and in the window's **Update Available**) downloads the new version and checks it against the release's `SHA256SUMS`. Then:

- Frame, installed in `~/botovr`: the new release's `install.sh` runs when you close Boto VR. Its log is `~/.local/share/botovr/Logs/boto-vr-update.log`. Start Boto VR again yourself; a start while it installs waits for it.
- Quest: Android's installer asks. The first time, Android asks you to allow installs from Boto VR.
- Vive XR Elite: Android's install page doesn't work in the headset, so copy the APK to the headset's Downloads folder and open it in **Settings > Storage > File browser**.
- Linux AppImage: the new AppImage replaces the old one when you close Boto VR.
- Windows, the Linux tarball and a Frame copy outside `~/botovr`: **Open GitHub** opens the release page.

Turn it off with **Check for Updates**. Debug and dev builds never check.

Version 0.9 was in `~/baiji`, with its settings in `~/.config/baiji`, its saves in `~/.local/share/baiji` and its cache in `~/.cache/baiji`. `install.sh` moves it: once `~/botovr` is complete it moves those folders to `~/.config/botovr`, `~/.local/share/botovr` and `~/.cache/botovr`, gives the settings files the new folder paths, removes `~/baiji` (its `bin/baiji-known-good` too) and renames the Steam entry to **Boto VR** (same entry, same play time). A new folder that is already there is never replaced; then the old one stays as it is, and the installer says so. The launcher does the same moves if the installer did not. If Steam was closed, only `~/baiji/bin/baiji-vr` stays, starting Boto VR for the old entry; run `install.sh` again with Steam open.

### Build and install from a PC

You need a Linux PC (x86-64) with Git and Podman, and Flatpak for the first build. The steps below copy it to the Frame over SSH, which Developer Mode turns on. Without SSH, copy `state/stage-frame/home/steamos/botovr` to `~/botovr` on the Frame yourself, then run `steamos-add-to-steam ~/botovr/bin/boto-vr` in Konsole.

#### Connect to the Frame

Turn on Developer Mode and SSH on the Frame. Valve's steps: <https://partner.steamgames.com/doc/steamhardware/steamframe/setup>. Then add this to `~/.ssh/config` on your PC, with your Frame's address:

```sshconfig
Host frame
    HostName 192.168.1.123
    User steamos
```

Check it with `ssh frame`. With another name, give that name to `deploy-frame.sh`.

#### Build

```sh
git clone --recurse-submodules https://github.com/simplysanatori/BotoVR.git
cd BotoVR
./scripts/compile-cross-sdk.sh
./scripts/deploy-frame.sh frame
ssh frame "steamos-add-to-steam ./botovr/bin/boto-vr"
```

The finished files are in `state/stage-frame/home/steamos/botovr` on your PC, and in `~/botovr` on the Frame. Add debug symbols with `DEBUG_SYMBOLS=1 ./scripts/compile-cross-sdk.sh`. Build notes, a release tarball and smoke tests are in [build-runbook.md](build-runbook.md).

To update, quit the emulator, then run this in the `BotoVR` folder on your PC:

```sh
git pull
git submodule update --init --recursive
./scripts/compile-cross-sdk.sh
./scripts/deploy-frame.sh frame
```

### Uninstall

Quit the emulator, then run `~/botovr/bin/boto-vr-uninstall` in a Desktop terminal. It removes the program folder (and version 0.9's `~/baiji`, if it is still there) and keeps your saves and settings.

- `--migrate` copies your GameCube memory cards and Wii saves into Dolphin's user folder: the Flatpak Dolphin's if it has been run once, otherwise `~/.local/share/dolphin-emu`, or a folder you name after it. Files already there are never overwritten. Save states are not copied; they rarely load in another Dolphin build.
- `--purge` also deletes the saves, settings and cache.
- `--dry-run` shows what would happen without changing anything.
- `--yes` does not ask for confirmation.

Remove the **Boto VR** entry from your Steam library by hand.

## First run

1. Add the folder with your games in the settings, under **Paths**. **File** > **Open** plays a single game.
2. In the settings, under **VR**: **Immersive Mode** off is Stereoscopic 3D, on is Immersive. **Flat** at the top plays in the window.
3. Double-click a game.

### N64 games

They are in the same folders and the same list (`.z64`, `.n64`, `.v64`). The N64 part is mupen64plus with RT64, and needs the Vulkan backend.

- The controls are the GameCube controller's, and the right stick is the C buttons.
- Cheats are GameShark codes. **Mods** lists the ones that ship with Boto VR, and downloads those of Project64 and libretro: widescreen, 60 FPS and more. A mod is downloaded from its author's page and put into the game as it starts: your file stays as it is.
- A mod has its own save file. A save state only loads in the version of the game it was made in, with or without the mod.
- **Layer Separation** does nothing in N64 games.

### Wii U games

They are in the same folders and the same list (`.wua`). The Wii U part is Cemu, and needs the Vulkan backend.

- The TV's picture is the Primary Screen, the GamePad's is the Secondary Screen. **Screen Layout** in **Position** puts the second one below, to the right or on your wrist. Point at it and pull the trigger to touch it.
- **3D Conversion** in **Settings** > **Graphics** chooses **Z-Buffer 3D** or **Geometry 3D**. The GamePad's picture, 2D games, menus and videos are flat.
- **Mods** downloads the graphic packs of Cemu's community, once for all games. A pack starts with the game's next start. Some games have none.
- There is no Immersive Mode, no save states, no RetroAchievements and no NetPlay.
- **Restart in Flat** starts the game again, so save in the game first.

### Covers

The covers, and the banners of games without one, come from libretro-thumbnails on GitHub. Nothing is downloaded until you say so: when you add a directory under **Paths**, or a refresh finds a new game, and the games lack covers or banners, a question offers **Download Thumbnails?** (**Download** or **Not Now**). It is not asked during a game. **Download Thumbnails** in a game's menu on the Games tab does the same at any time. To fetch them for every game in the list by itself, turn on **Download Game Covers** under **Interface** in the settings. With your own SteamGridDB key (**Online** tab of the VR menu's settings, or **VR** in the window's settings), games that libretro-thumbnails doesn't have are looked up on SteamGridDB: press **Download Thumbnails** under the key. **View** > **Download Thumbnails** in the window does the same for the whole list. A cover you put beside a game (`Game.cover.png` or `cover.png`) and covers already downloaded are used either way.

### Covers and Banners

**View** > **Grid View** shows the same covers as the VR menu's **Games** tab, and the banner of a game without one. The list shows banners. A GameCube game has one, a Wii game once it has a save; until then, the downloaded one is shown.

### Mods and texture packs

They are in the **Mods** tab of the VR menu, and on the **Mods** page of a game's properties. The list has 37 cheats, patches and game settings, 3 mods, and 24 texture packs. Some can be downloaded on the page; the others open their own page. A game's built-in patches are listed, too; some are on by default. Changes are for the game's next start.

## The VR menu

Hold **Menu** for 1 second. The rows of each tab are in [CONTROLS.md](CONTROLS.md#the-vr-menu).

- **Main**: Continue, Quick Save, Quick Load, Save State, Load State, Screenshot, Restart, Fast Forward (**Wii Home** in a Wii game), Close Game, **Switch to Flat**. In a Wii U game: **Swap Screens** and **Hide Secondary Screen** in place of the save states, and **Restart in Flat**
- **Games**: the games of the window's list. Choose one to play it instead; it asks first
- **Position**: Reset Position or Reset View, **Move Screens** (Touch, Focus 3 and Index controllers), Distance, Size, **Screen Curve**, Aspect Ratio, Lock Screen, **2D Parts on a Screen**
- **Controls**: your controller with the game's buttons, **Edit Controls** and **Shortcuts**
- **Mods**: **Mods and Cheats** and **Textures**
- **Stats**: **Show Stats** and **Stats Position**
- **Settings**: **General**, **Graphics** and **Immersive**: Background, Fast Forward Speed, Menu Pauses Game, Internal Resolution, Frame Pacing, Autosave, Pointer Beams, Messages, **World Scale** and more

A grip on the menu moves it until you let go.

**Global** and **Per-Game** at the top right say whose settings the page shows: every game's, or only this game's. The settings and the saved profiles are the same as in the window. The three dots have **Use Global Values for All**.

### Position and 3D

- **3D Depth** is a percentage of natural 3D. It follows your IPD and the screen's size; at 100% distant scenery sits at infinity.
- **Screen Curve** goes from Off to 90° in steps of 15°. It is greyed where the VR runtime cannot curve a screen.
- **World Scale** (Immersive): higher makes the world smaller.

### Immersive resolution

Immersive draws two steps over **Internal Resolution**, up to the size that covers the eye image. **Dynamic Resolution** (experimental) steps it down to the setting while the GPU is the limit.

### Stats

**Show Stats** keeps the numbers in view. **Stats Position** is **In Front**, a window you can move with a grip, or **On Wrist**, on the left controller while the back of that hand faces you. **Resolution** shows the Internal Resolution in use. With **Dynamic Resolution** on, the row lights for a few seconds when it changes, and **Last Change** says from what to what. The **Stats** tab shows the last second with **Show Stats** off, too.

### Edit Controls

The **Controls** tab has a chip for each controller of a Wii game: **GameCube**, **Wii Remote**, **+ Nunchuk**, **Sideways** and **Classic**, each with its own mapping. Well-known games start with the right one and a message says which. **Edit Controls** shows the drawing: choose a control, then press the Frame button for it. With **Share Buttons** on, one button can press several controls. **Profile** lists the mapping window's saved profiles. With **Per-Game**, the game gets its own copy. Face buttons are by position: the Frame's **B** is A, **A** is B, **Y** is X and **X** is Y. Tables are in [CONTROLS.md](CONTROLS.md#editing-the-controls).

### Messages

Short messages show in the headset. In Stereoscopic 3D the answer to a press is in the screen's corner. Warnings and internal errors show there, not in a dialog.

## Save states

**Quick Save** and **Quick Load** are on **View** and a bumper. **Save State** and **Load State** in the VR menu use slots with pictures. [Autosave](#autosave) keeps the last few.

## The window in Game Mode

Every window fits the panel. **Window Scale** in the VR settings sets the text size: 100, 150 or 200 percent, read at the start. The left stick or D-Pad moves, **A** twice starts a game, **B** goes back, the right stick scrolls. The window sits in SteamVR's theater at the start and after a VR game, and leaves it before one, which takes a few seconds (`TheaterDock`, see [SETTINGS.md](SETTINGS.md#the-window-in-steamvr)). Mods and texture packs download on the Frame.

## Fixes

- Fire Emblem: Path of Radiance: the freeze and the white screen. The GPU thread no longer races a FIFO reset or a stop of the reads, and the game's own GPU watchdog is off (US version). Confirmed on the Frame.
- Immersive: every draw has its state bound. Vulkan's validation layer found draws without it.
- A paused game no longer freezes while it saves a state.
- A save state loaded in VR puts each eye's picture back in its own eye, and there is no black frame after turning Immersive Mode on or off.
- The screen keeps one shape when a game changes video modes.
- No crash on exit after a VR game.
- A Wii Remote's Shake works in VR.
- Downloads work on the Frame (the system's CA certificates).

## VR and Flat

**Switch to Flat** on the **Main** page of the VR menu shows the game in the window, and so do both bumpers, then **View** and **Menu**. The **VR** button in the menu bar goes back, and so do the same four buttons, and holding **Menu** for 3 seconds (**A** is Yes, **B** is No). The next start uses the mode you switched to last.

The game starts again in the other mode and goes on where it was, which takes a few seconds. Memory cards and Wii saves stay as they are.

- Flat is for every game, also one with its own **Immersive Mode**. Back in VR each game has its own again.
- It does not work in RetroAchievements' Hardcore Mode, during NetPlay or with a recording.
- If the game cannot go on where it was, its state is kept in `StateSaves` as `<game ID>.mode-switch.sav`: **Emulation** > **Load State** > **Load State from File**.

In Flat, **Stereoscopic 3D Mode** (**Graphics** > **Enhancements**, or the **2D** button in the menu bar) shows Stereoscopic 3D's two eyes side by side in the window, for a 3D TV or 3D glasses. It works without a headset. Its 3D is set for the headset's screen (**Screen Size**) and a 65 mm IPD.

## Autosave

It saves every few minutes of play, when the VR menu opens and when you close the game. Load one in the VR menu. It is off by default.

## Performance

All of the performance switches are off by default, and experimental: see [SETTINGS.md](SETTINGS.md#performance). **Non-Blocking EFB Copies**, **Non-Blocking Perf Queries** and **Skip Overwritten Clears** do nothing in many games, such as Mario Kart: Double Dash!!, Kirby's Return to Dream Land and Fire Emblem: Path of Radiance.

### Performance test

Copy [perf-test.example.txt](perf-test.example.txt) to `~/.config/botovr/perf-test.txt` on the Frame and start a game. It goes through the settings in turns and puts them back. The results are in `~/.local/share/botovr/Logs/perf-test-<date-time>.txt`.

## Files

| What | Where on the Frame |
|---|---|
| Program | `~/botovr` |
| Settings | `~/.config/botovr` |
| Saves, save states and logs | `~/.local/share/botovr` |
| Cache | `~/.cache/botovr` |

Version 0.9's folders (`~/.config/baiji`, `~/.local/share/baiji`, `~/.cache/baiji`) are moved to these once, by the installer or the launcher.

## Troubleshooting

- The pointer is off in Stereoscopic 3D: recenter once.
- A 2D part looks wrong in Immersive: turn off **2D Parts on a Screen**. Or try **Exact 2D Depth** or **Fix Cut-Off 2D Parts** under **Advanced**.
- Objects are missing in Immersive: turn on **Show Missing Objects**.
- One eye looks wrong: turn off **Draw Both Eyes at Once**.
- **Immersive Mode** cannot be changed in the headset: where **Foveated Rendering** does not follow your eyes, turn it off.
- A game's effects look wrong: turn off **Non-Blocking EFB Copies**.
- A game is too slow: lower **Internal Resolution**. Some GameCube games are heavy for the Frame.
- Sound comes from the window's place: a SteamOS limit.

## Reporting a problem

- In the window: **Help** > **Report a Problem**. Write what happened. **Save Report** saves a zip in Downloads, **Send Report** sends it to the developer, and **See What's Sent** shows all of it.
- In the VR menu: **Settings** > **General** > **Report a Problem** saves the zip at once.
- After a crash, the next start of the window offers the same once. Nothing is sent unless you press **Send Report**.

Attach the zip to an [issue](https://github.com/simplysanatori/BotoVR/issues). It holds your words, the version, the system, the game, the settings, the mods and the last lines of the logs. The zip says `~` for your home folder and `<user>` for your name.

For a more detailed log, run `touch ~/.config/botovr/debug-logging` in Konsole on the Frame, play until the problem happens, then delete that file. The logs of the last runs are in `~/.local/share/botovr/Logs`.

Please don't report Boto VR's problems to Dolphin.

## Support upstream

dolphinXR: <https://github.com/sponsors/iChris4>

## Features in detail

The longer feature descriptions that used to be in the README.

### 3D modes

- **Stereoscopic 3D**: the game's world is rendered once for each eye, and each eye sees its own image on a virtual screen.
- **Immersive 3D**: the world is rendered at the headset's wide field of view, with 3DoF or 6DoF head tracking, two steps over **Internal Resolution**.
- **Natural 3D**: the gap between the two images is set from your IPD, the distance between your eyes. Too wide strains your eyes, too narrow looks flat. Matched, far scenery looks as far away as in real life.
- **Screen Curve** and adjustable **World Scale**
- **VR to Flat, live**: move a running game to a flat window in SteamVR and back to VR, right where you left off.

### Custom VR menu

A completely redesigned VR menu (following Material Design). Supports global and per-game settings.

<img src="images/menu-main.png" width="49%" alt="Main"> <img src="images/menu-games.png" width="49%" alt="Games">

- **Main**: save states, autosaves, screenshots and Fast Forward
- **Games**: your games list, with search, sorting and favourites
- **Position**: screen distance, size, curve and aspect ratio
- **Stats**: frame rate, game speed, resolution, Dynamic Resolution, upscaling, Frame Generation, late frames and GPU time
- **Controls**: custom controls for each controller, and the profiles to switch between
- **Mods**: mods, cheats and texture packs from public repositories, many downloadable in the app
- **Settings**, with **Report a Problem** and a support link

<img src="images/menu-position.png" width="49%" alt="Position"> <img src="images/menu-stats.png" width="49%" alt="Stats">

### Controller menu

Every GameCube and Wii controller is drawn with its defaults for the Steam Frame controllers.

<img src="images/menu-controls-gamecube.png" width="49%" alt="GameCube Controller"> <img src="images/menu-controls-nunchuk.png" width="49%" alt="Wii Remote and Nunchuk">

- **Wii games**: GameCube Controller, Wii Remote, Wii Remote + Nunchuk, Wii Remote (Sideways) or Classic Controller
- **Edit Controls**, with global and per-game mappings and saved profiles
- **Well-known games start with the right controller**: Kirby's Return to Dream Land and New Super Mario Bros. Wii with the Wii Remote (Sideways), Super Mario Galaxy with the Nunchuk

<img src="images/menu-edit-controls.png" width="49%" alt="Edit Controls"> <img src="images/menu-controls-sideways.png" width="49%" alt="Wii Remote (Sideways)">

### Mods, cheats and textures menu

- **Mods and cheats**: 40 for 23 games
- **Textures**: 24 texture packs from their original source, 10 of them downloadable in the app

<img src="images/menu-mods.png" width="49%" alt="Mods and Cheats"> <img src="images/menu-textures.png" width="49%" alt="Textures">

No texture pack is hosted by this project.

### Game-specific fixes

- **Fire Emblem: Path of Radiance** (USA): other Dolphin VR versions freeze or show a white screen. Both are fixed here.
- **Fixes to switch on under Mods**: Eternal Darkness, F-Zero GX, Luigi's Mansion, Metroid Prime, Star Fox Adventures, The Last Story, The Legend of Zelda: Skyward Sword and Wii Sports Resort
- **16:9 widescreen** in 12 games, such as The Wind Waker, Double Dash!!, Super Smash Bros. Melee and Pikmin 2
- **60 FPS** in Super Mario Sunshine and Pikmin 2

### Other fixes

- **Save states**: no freeze while saving; both eyes come back right in VR
- **Immersive 3D**: drawing errors
- **Wii Remote**: Shake works in VR
- The screen keeps one shape when a game changes video modes
- No crash on exit; errors show in the headset

### Experimental

Off by default: **Dynamic Resolution**, **Pin Emulation Threads**, **Performance Hint** and [more](SETTINGS.md#performance), with a [performance test](USER_GUIDE.md#performance-test).

### Controls

The README has the ten most-used controls. The full list, with the Flat and Game Mode ones, is [CONTROLS.md](CONTROLS.md). The picture of what each Frame button does is `images/controls.png`.

### More fixes for Immersive

- A game looks wrong in Immersive: switch to Stereoscopic 3D.
- Immersive is slow: turn on **Dynamic Resolution**.

### Quest, XR Elite and PC VR

Not released. [QUEST.md](QUEST.md) and [PCVR.md](PCVR.md) are my notes on both. **Edit Controls** for gamepads and the mouse is planned.
