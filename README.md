# Boto VR

GC, Wii, N64 and Wii U games in VR on the Steam Frame, Meta Quest (2, 3, 3S, Pro), VIVE XR Elite and PC VR (Windows, Linux).

Based on thejerf's [Baiji VR](https://github.com/thejerf/baijiSteamVR), which is based on [DolphinVR Redux](https://github.com/iChris4/dolphinXR) and [Dolphin](https://github.com/dolphin-emu/dolphin).

I also make [Azahar VR](https://github.com/simplysanatori/AzaharVR), a 3DS, DS, GBA and GB/GBC emulator with various 3D modes and other QoL features.

![Boto VR](docs/images/cover.jpg)

## Features

- Stereoscopic and Immersive 3D, matched to your IPD
- 3D for 2D games such as Kirby's Epic Yarn (**Layer Separation**)
- Wii U's two screens: stacked, side by side or on your wrist
- Switch between VR and Flat live
- Custom VR menu with global and per-game settings
- Download mods, cheats, texture packs and game fixes in the app
- RetroAchievements, SteamGridDB covers and your own RomM server
- Super Resolution (AMD CAS, Snapdragon Game Super Resolution)
- Frame Generation (Lossless Scaling Frame Generation)

## Requirements

- A Steam Frame, Meta Quest (2, 3, 3S, Pro), VIVE XR Elite, or a PC VR headset on Windows or Linux
- 300 MB free
- Your own GC, Wii, N64 and Wii U (`.wua`) games

## Install

<details><summary>Steam Frame</summary>

1. Download `botovr-<version>-linux-arm64.tar.gz` from [Releases](https://github.com/simplysanatori/BotoVR/releases).
2. In Konsole, unpack it and run the installer:

   ```sh
   mkdir -p ~/Downloads/botovr
   tar -xzf ~/Downloads/botovr-<version>-linux-arm64.tar.gz -C ~/Downloads/botovr
   bash ~/Downloads/botovr/install.sh
   ```

3. Launch **Boto VR** from your Steam library.

Other installers:

- [Frametanium Plus](https://github.com/simplysanatori/FrametaniumPlus): add `simplysanatori/BotoVR`.
- [FrameDrop](https://framedropvr.com): [Install with FrameDrop](https://framedropvr.com/install?manifest=https%3A%2F%2Fgithub.com%2Fsimplysanatori%2FBotoVR%2Freleases%2Flatest%2Fdownload%2Fbotovr.framedrop.json).

To see what the installer would do first, run it with `--dry-run`. Building it yourself: [user guide](docs/USER_GUIDE.md#build-and-install-from-a-pc).

</details>
<details><summary>Meta Quest</summary>

1. Turn on [developer mode](https://developers.meta.com/horizon/documentation/native/android/mobile-device-setup/) and install [SideQuest](https://sidequestvr.com/setup-howto) on your PC.
2. Download `botovr-<version>-quest.apk` from [Releases](https://github.com/simplysanatori/BotoVR/releases).
3. Connect the Quest by USB and drag the APK onto SideQuest.
4. On the Quest, start **Boto VR** from **Unknown Sources** in your apps.
5. Allow access to all files when asked.
6. Choose **Add Folder** on the Games tab, or copy your games to `Android/data/io.github.simplysanatori.botovr/files/Games`.

</details>
<details><summary>VIVE XR Elite</summary>

1. Download `botovr-<version>-quest.apk` from [Releases](https://github.com/simplysanatori/BotoVR/releases).
2. Copy it to the headset's **Downloads** folder, then open it in **Settings** > **Storage** > **File browser** with **Allow unknown apps** on. Or install it from a PC:

   ```sh
   adb install -r botovr-<version>-quest.apk
   ```

3. Copy your games to `Android/data/io.github.simplysanatori.botovr/files/Games`.

</details>
<details><summary>PC (Windows and Linux)</summary>

- Windows: download `botovr-<version>-windows-x64.zip`, unzip it anywhere, start SteamVR, then `BotoVR.exe`.
- Linux: download `botovr-<version>-linux-x86_64.AppImage`, start SteamVR or another OpenXR runtime, then run the AppImage.

</details>

## First run

1. Add your games' folder in the settings, under **Paths**.
2. Choose **Download** when it asks **Download Thumbnails?** if you want covers and banners.
3. Double-click a game.

## Controls

![What each Frame button does in a game](docs/images/controls.png)

| Steam Frame | What it does |
|---|---|
| **A**, **B**, **X**, **Y** | The game's buttons, by position |
| Hold **Menu** for 1 second | VR menu |
| Hold **View** for 1.5 seconds | Stop the game |
| **View**, then right bumper | Quick Save |
| **View**, then right trigger | Fast Forward on or off |
| Hold **L3** for 1 second | Immersive Mode on or off |
| Both bumpers, then **View** and **Menu** | VR or Flat |
| Hold **R3** for 1 second | Reset the screen or view |
| Grip | Move the screen |
| Grip and D-Pad up or down | **Screen Curve** |

Full list: [docs/CONTROLS.md](docs/CONTROLS.md).

## Update

Boto VR checks GitHub once a day and shows a new version at the bottom of the Games tab: press **Update**. Or quit the emulator and install the new version the same way.

## Uninstall

In Konsole on the Frame. `--purge` also deletes your settings and saves. [More](docs/USER_GUIDE.md#uninstall).

```sh
~/botovr/bin/boto-vr-uninstall
```

## Troubleshooting

- The pointer is off in Stereoscopic 3D: recenter once.
- A game looks wrong in Immersive: switch to Stereoscopic 3D.
- Immersive is slow: turn on **Dynamic Resolution**.

More: [docs/USER_GUIDE.md](docs/USER_GUIDE.md#troubleshooting).

## Reporting a problem

In the window, choose **Help** > **Report a Problem**, then **Save Report**. Or use **Settings** > **General** > **Report a Problem** in the VR menu. Check the zip in Downloads, then attach it to an [issue](https://github.com/simplysanatori/BotoVR/issues). Nothing is sent unless you press **Send Report**. Please don't report Boto VR's problems to Dolphin.

## More

- [User guide](docs/USER_GUIDE.md)
- [Settings](docs/SETTINGS.md)
- [AGENTS.md](AGENTS.md): for developers and AI agents
- [Building from source](docs/build-runbook.md)
- [Changelog](docs/CHANGELOG.md)

## Support

[Sponsor iChris4](https://github.com/sponsors/iChris4), who makes DolphinVR Redux, or [buy me a coffee](https://ko-fi.com/sana748653).

## Credits

Boto VR started from the code of thejerf's [Baiji VR](https://github.com/thejerf/baijiSteamVR), which is what got me going on this. I wanted a GC and Wii emulator for VR that's actively maintained and has good QoL features. I was already doing a lot of this work in [Azahar VR](https://github.com/simplysanatori/AzaharVR), so now it can be shared across systems and emulators instead of done twice.

- [DolphinVR Redux](https://github.com/iChris4/dolphinXR) by iChris4: the VR modes, VR Patches and Wii Remote motion
- [Dolphin](https://dolphin-emu.org/): the emulator
- [mupen64plus](https://github.com/mupen64plus/mupen64plus-core) and [RT64](https://github.com/rt64/rt64): N64
- [Cemu](https://github.com/cemu-project/Cemu), [WatermelonU](https://github.com/SapphireRhodonite/Cemu) and [Crementif's Cemu for BetterVR](https://github.com/Crementif/Cemu): Wii U. Its graphic packs are by [Cemu's community](https://github.com/cemu-project/cemu_graphic_packs)
- [Azahar VR](https://github.com/simplysanatori/AzaharVR): the VR menu, Dynamic Resolution, Super Resolution and Frame Generation
- [libretro-thumbnails](https://github.com/libretro-thumbnails): covers and banners
- Achievement sounds: [Level Up 01](https://freesound.org/people/rhodesmas/sounds/320655/) by rhodesmas (CC BY 4.0), RetroArch's by ViRiX Dreamcore (CC BY-NC 3.0), and those of Dolphin, PPSSPP and DuckStation. [Details](Data/Sys/Achievements/README.txt)
- N64 cheats: mupen64plus, [Project64](https://github.com/project64/project64) and [libretro-database](https://github.com/libretro/libretro-database)
- Mods, other cheats and texture packs: their authors, named in the app

Full list: [Externals/licenses.md](Externals/licenses.md). Not affiliated with Nintendo, Valve or the Dolphin project.

## Licence

GPLv3 or any later version. Dolphin's own files are GPLv2 or later. See [COPYING](COPYING) and [LICENSES](LICENSES).

## How this was made

I started this project and used AI (Claude) to speed up development. I write, review and fix code by hand all the way through, keep the AI's work checked and reined in, and aim to keep the port as lightweight as possible. I test it on my own Steam Frame.
