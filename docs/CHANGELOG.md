# Release notes

## Boto VR 0.1.0 (beta)

<!-- DRAFT: wording to be approved by the owner -->

The first Boto VR release: GC and Wii games in VR on the Steam Frame, Meta Quest, VIVE XR Elite and PC VR.

**3D and the screen**

- Stereoscopic 3D and Immersive 3D, matched to your IPD. **3D Depth** at **Off** is plain 2D
- **Immersive Mode**: hold the left stick down (L3) for 1 second to turn it on or off; **L3 Switches Immersive Mode** turns that off
- Switch between VR and Flat during a game: hold both bumpers, then press View and Menu together
- **Screen Curve**, and move or resize the screen with the grips
- **Background**: Black, Passthrough or Chroma Key, with **Key Colour**
- **Aspect Ratio**: 21:9, 16:10 and 3:2 as well
- **HUD Depth** and **Window Parallax** in Stereoscopic 3D
- **Stereoscopic 3D Mode** in Flat: **Side by Side** or **Side by Side Full Width**
- **World Scale** in Immersive: hold a grip and push the stick up or down

**VR menu**

- Global and per-game settings, save states with pictures, Autosave and **Show Stats**
- Grab the VR menu with a grip to move it
- Start another GC or Wii game from the VR menu, with covers, banners, search, sorting and favourites
- Edit the controls of GC and Wii games from the VR menu
- **Share Buttons** in Edit Controls: one button can press several controls
- **Fast Forward Speed** (150% to 400%) and **Fast Forward Audio** (Sped Up, Normal Pitch or Muted)
- **Menu Pauses Game** and **Menu Sounds**
- Stats beside the VR menu: **App FPS**, **Upscaling**, **Frame Gen**, temperatures and **Limit**
- **Report a Problem**, **Controls Page** and **About Boto VR**
- **Download Game Covers** and **Download Thumbnails**
- **Update** on the Games tab when a new version is out, and **Check for Updates** to turn the check off

**Picture and speed**

- **Optimize**: plays 10 seconds, then sets **Internal Resolution** and **Dynamic Resolution**
- **Super Resolution** (upscaling): AMD CAS or SGSR 1, with **Sharpness**
- **Frame Generation** in Stereoscopic 3D with your own Lossless Scaling (LSFG): 2x, 3x, or up to 60, 90 or 120 FPS
- **Black Frame Insertion** in Stereoscopic 3D at 120 Hz
- **Shader**: CRT, FXAA, 32-bit Colour, 16-bit Colour, Grayscale, Sepia or your own
- **Foveated Rendering** in Immersive follows your eyes on a headset with eye tracking <!-- keep only if the headset test works -->
- **Split GPU Work**, for a headset that freezes at a high Internal Resolution <!-- keep only if the headset test works -->

**Mods**

- Download mods, cheats, texture packs and VR Patches in the app. Riivolution mods such as Retro Rewind and Deluxe X work, with their options
- Retro Rewind updates from its own feed, and Deluxe X editions with **Add from File**
- DolphinVR Redux's Wii Remote Motion and performance options, off until you turn them on

**Platforms**

- An APK for Meta Quest (2, 3, 3S, Pro) and VIVE XR Elite <!-- keep only if the headset test works -->
- PC VR for Windows and Linux: SteamVR, Monado or any OpenXR runtime <!-- keep only if the headset test works -->

**Coming from Baiji VR 0.9**

- The installer moves your settings and saves, and renames the Steam entry
- Controls you changed in SteamVR's own controller bindings need setting again
