# Release notes

## Boto VR 0.3.0

Wii U games are now available on the Steam Frame, PC VR, Quest and XR Elite, and N64 games on Windows PC VR. Please report what you find.

**New**

- Wii U games (`.wua`) on two screens, with Z-Buffer 3D and Geometry 3D
- Wii U **Screen Layout**: Stacked, Side by Side or Wrist
- Wii U graphic packs by Cemu's community, in **Mods**
- Wii U downloads from your own RomM server
- N64 on Windows
- N64 cheats, widescreen and 60 FPS codes, in **Mods**
- **Mouse Mode** in VR on the Steam Frame and Linux: Secondary Screen or Pointer
- **View** > **Download Thumbnails** in the window
- Quest and XR Elite: start another game from the VR menu, 7z and rar mods, **Report a Problem**, JPEG covers

**Improved**

- VR profiles for Super Mario Sunshine, Sonic Heroes, Sonic Colors, Shadow the Hedgehog, Red Steel 2 and Wii Sports, from DolphinVR Redux
- Wide N64 boxes show as covers
- Quest and XR Elite: **Dynamic Resolution** and **Optimize** measure the GPU
- Windows: CPU load in **Stats**

**Fixed**

- Metroid Prime games: Samus's arm cannon was too far apart between the eyes in Stereoscopic 3D
- **Download Thumbnails?** also asks for games that were already in the list
- Windows: 7z and rar mods unpack, and mods work when the user folder has an accent in its name
- VIVE XR Elite: passthrough, and no stray cursor

## Boto VR 0.2.0

**New**

- N64 games in Flat, in 3D on the virtual screen and in Immersive, with save states, Fast Forward, RetroAchievements, covers and GameShark codes. Not in the Windows version yet
- Free camera mod for Super Mario 64, in the game's Mods list
- **Layer Separation**: 3D for 2D games such as Kirby's Epic Yarn and New Super Mario Bros. Wii
- **Online** tab: RetroAchievements, covers from SteamGridDB, and GameCube, Wii and N64 downloads from your own RomM server
- Achievement pop-ups in the headset, with unlock sounds
- Mario Kart Wii: first-person cockpit, hand steering and wide culling
- First-person view in Super Monkey Ball 1 and 2 and Sonic Adventure DX
- Gamepads in VR, with the same layout as the VR controllers
- **Screen While Zoomed**: shows scopes and zooms on a screen in Immersive

**Improved**

- With VR chosen and no game running, Boto VR's window is on a panel in VR
- Switch to VR and Switch to Flat work in any order, also with the menu open
- When VR can't start, the game runs in Flat and says why
- VR profiles for more games, five of them from DolphinVR Redux
- Dolphin's changes up to December 21, 2026. Save states from 0.1.0 don't load, so save in the game first

**Fixed**

- Steam Frame: switching from Flat to VR no longer crashes
- **Camera Anchor** and first-person patches move the camera
- Videos and pictures missing in Immersive in some games
- Frame Generation works with the new Lossless Scaling version

## Boto VR 0.1.0 (pre-release)

A pre-release for testing: GC and Wii games in VR. Not checked in a headset yet: Foveated Rendering following your eyes, Split GPU Work, the Quest/XR Elite APK and PC VR. Please report what you find.

**3D**

- Stereoscopic 3D and Immersive 3D, matched to your IPD. Set **3D Depth** to **Off** for plain 2D
- **Immersive Mode**: hold L3 for 1 second to turn it on or off
- Switch between VR and Flat during a game
- **Screen Curve**, and move or resize the screen with the grips
- Passthrough or Chroma Key background
- **HUD Depth** and **Window Parallax**
- **Side by Side** in Flat, for 3D TVs and monitors
- **World Scale** in Immersive

**VR menu**

- Global and per-game settings, save states with pictures, and Autosave
- Start another GC or Wii game from the VR menu, with covers, search and favourites
- Edit controls in the VR menu, with **Share Buttons** so one button can press several controls
- Fast Forward up to 400%
- Built-in updater

**Picture and speed**

- **Optimize** sets **Internal Resolution** and **Dynamic Resolution** for you
- **Super Resolution** (upscaling): AMD CAS or SGSR 1
- **Frame Generation** with your own Lossless Scaling (LSFG)
- **Black Frame Insertion** at 120 Hz
- Shaders: CRT and more, or your own
- **Foveated Rendering** in Immersive, following your eyes on a headset with eye tracking
- **Split GPU Work**, for a headset that freezes at a high Internal Resolution

**Mods**

- Download mods, cheats, texture packs and VR Patches in the app
- Riivolution mods: Retro Rewind with its own updates, and Deluxe X with its editions
- DolphinVR Redux's Wii Remote Motion

**Platforms**

- Steam Frame
- Meta Quest (2, 3, 3S, Pro) and VIVE XR Elite, in one APK
- PC VR on Windows and Linux: SteamVR, Monado or any OpenXR runtime

**Coming from Baiji VR 0.9**

- The installer moves your settings and saves, and renames the Steam entry
- Controls you changed in SteamVR's own controller bindings need setting again

