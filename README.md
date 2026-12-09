# Boto VR

GameCube and Wii games in VR, running on the Valve Steam Frame. Meta Quest (2, 3, 3S, Pro), Vive XR Elite and PC VR builds are coming.

It's my own project, built on the VR work of iChris4's [dolphinXR](https://github.com/iChris4/dolphinXR/), which is based on [Dolphin](https://dolphin-emu.org/). I also make [Azahar VR](https://github.com/simplysanatori/AzaharVR) for 3DS, DS and GBA games.

![Boto VR](docs/images/cover.jpg)

Not released yet. The install steps below are for the first release, 0.1.0 (beta).

## Features

- Stereoscopic 3D and Immersive 3D, matched to your IPD
- Switch between VR and Flat live
- VR menu with global and per-game settings
- Start another game without leaving VR
- **Edit Controls** for every GameCube and Wii controller
- Mods, cheats, texture packs and game fixes in the app
- Super Resolution and Frame Generation, off by default

## How it works

- The game runs on the Frame itself and draws both eyes. Nothing is streamed from a PC.
- You supply your own game files.
- Meta Quest (2, 3, 3S, Pro) and Vive XR Elite (one APK) and PC VR (Linux, Windows) are built but not yet tried on a headset.

## Requirements

- A Steam Frame with 250 MB free
- Your own GameCube and Wii games

## Install

For the first release. In Konsole on the Frame:

1. Download `botovr-<version>-linux-arm64.tar.gz` from [Releases](https://github.com/simplysanatori/BotoVR/releases).
2. Unpack it and run the installer:

   ```sh
   mkdir -p ~/Downloads/botovr
   tar -xzf ~/Downloads/botovr-<version>-linux-arm64.tar.gz -C ~/Downloads/botovr
   bash ~/Downloads/botovr/install.sh
   ```

- [Frametanium Plus](https://github.com/simplysanatori/FrametaniumPlus): add `simplysanatori/BotoVR`.
- [FrameDrop](https://framedropvr.com): [Install with FrameDrop](https://framedropvr.com/install?manifest=https%3A%2F%2Fgithub.com%2Fsimplysanatori%2FBotoVR%2Freleases%2Flatest%2Fdownload%2Fbotovr.framedrop.json).

To see what the installer would do first, run it with `--dry-run`. Building it yourself: [user guide](docs/USER_GUIDE.md#build-and-install-from-a-pc).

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
| Hold **L3** for 1 second | Stereoscopic 3D or Immersive |
| Both bumpers, then **View** and **Menu** | VR or Flat |
| Hold **R3** for 1 second | Reset the screen or view |
| Grip | Move the screen |
| Grip and D-Pad up or down | **Screen Curve** |

Full list: [docs/CONTROLS.md](docs/CONTROLS.md).

## Update

Quit the emulator, then install the new version the same way.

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

[Sponsor iChris4](https://github.com/sponsors/iChris4), who makes dolphinXR, or [buy me a coffee](https://ko-fi.com/sana748653).

## Credits

thejerf's [Baiji](https://github.com/thejerf/baijiSteamVR) inspired me to start this. I wanted one that stays maintained and gets new features, some of them also in [Azahar VR](https://github.com/simplysanatori/AzaharVR).

- [dolphinXR](https://github.com/iChris4/dolphinXR/) by iChris4: the VR modes, VR Patches and Wii Remote motion
- [Dolphin](https://dolphin-emu.org/): the emulator
- [Azahar VR](https://github.com/simplysanatori/AzaharVR): the VR menu, Dynamic Resolution, Super Resolution and Frame Generation
- [libretro-thumbnails](https://github.com/libretro-thumbnails): covers and banners
- Mods, cheats and texture packs: their authors, named in the app

Full list: [Externals/licenses.md](Externals/licenses.md). Not affiliated with Nintendo, Valve or the Dolphin project.

## Licence

GPLv3 or any later version. Dolphin's own files are GPLv2 or later. See [COPYING](COPYING) and [LICENSES](LICENSES).

## How this was made

I started this project and used AI (Claude) to speed up development. I write, review and fix code by hand all the way through, keep the AI's work checked and reined in, and aim to keep the port as lightweight as possible. I test it on my own Steam Frame.
