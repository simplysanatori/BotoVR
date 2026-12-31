# Settings

The tabs of the VR menu, in the order of its rail. **Global** and **Per-Game** at the top right choose whose settings a page shows: every game's, or the running one's. The window's **VR** settings use the same names. Everything else in the window is Dolphin's own.

## Main

| Button | What it does |
|---|---|
| **Continue** | Back to the game |
| **Quick Save**, **Quick Load** | Saves and loads the quick slot |
| **Save State**, **Load State** | Slots with pictures, and the autosaves |
| **Screenshot** | |
| **Restart** | |
| **Fast Forward** | In a Wii game, **Wii Home** |
| **Close Game** | Back to the window |
| **Switch to Flat** | The running game goes on in a flat window |
| **Swap Screens**, **Hide Secondary Screen** | In a Wii U game, in place of the save states |
| **Restart in Flat** | In a Wii U game, in place of **Switch to Flat**: the game starts again in a flat window |

## Games

| Control | What it does |
|---|---|
| **All**, **GameCube**, **Wii**, **N64**, **Wii U** | Which games are listed |
| Search | Finds games as you type |
| Sort | **Recently Played**, **Favourites First**, **Title** or **Play Time** |
| **Add Folder** | Adds a folder of games to the list |
| The three dots of a game | **Play** or **Continue**, **Favourite**, **Choose Another Cover**, **No Cover**, **Use My Own Image**, **Reset Cover** |

## Position

| Setting | What it does |
|---|---|
| **Reset Position** or **Reset View** | Back in front of you |
| **Move Screens** | Touch, Focus 3 and Index controllers: pauses the game while the grips move the screen. **B** or **Menu** to finish |
| **Distance**, **Size** | Of the screen. In Immersive, of the one for 2D parts |
| **Screen Curve** | Off to 90°, in steps of 15°. Greyed where the VR runtime cannot curve a screen |
| **Aspect Ratio** | Automatic, Standard (4:3), Widescreen (16:9), Ultrawide (21:9), 16:10 or 3:2. The last three are for games and codes that draw wider or narrower |
| **Lock Screen** | Keeps the grips from moving the screen |
| **2D Parts on a Screen** | Immersive: menus, videos and the HUD on a screen in front of you |

In a Wii U game, for the Secondary Screen (the GamePad's picture):

| Setting | What it does |
|---|---|
| **Screen Layout** | **Stacked** puts it below the Primary Screen, **Side by Side** to the right, **Wrist** on the wrist of the hand you don't aim with |
| **Screen Gap** | How far apart the two screens are |
| **Secondary Screen Size** | Also in **Wrist**, with a size of its own |
| **Secondary Screen Opacity**, **Wrist Angle**, **Arm Position** | **Wrist** only |
| **Detach Screens** | It moves on its own |
| **Swap Screens** | The two screens trade pictures |
| **Hide Secondary Screen** | Shows only the Primary Screen |
| **Gaze-Dim Secondary Screen**, **Dim Amount** | With eye tracking: dims it until you look at it |

## Controls

| Control | What it does |
|---|---|
| **Game**, **Shortcuts** | The game's controller, or the emulator's own buttons |
| **GameCube**, **Wii Remote**, **+ Nunchuk**, **Sideways**, **Classic** | The controller of a Wii game |
| **Edit Controls** | Changes the mapping. **Profile** switches between **Default** and the saved profiles. **Share Buttons** lets one button press several controls instead of swapping them |
| **Reset to Default** | The Steam Frame layout of this controller |

More: [CONTROLS.md](CONTROLS.md#editing-the-controls).

## Mods

| Page | What is on it |
|---|---|
| **Mods and Cheats** | Mods, cheats, patches and game settings for the game |
| **Textures** | Texture packs for the game |
| **VR Patches** | dolphinXR's scripts for the game: VR controls and first-person views. All off by default |

An N64 game has one list: its mods, cheats, widescreen, 60 FPS and other codes. A Wii U game has the graphic packs of Cemu's community, after one download for all games.

Changes are for the game's next start.

## Stats

| Setting | What it does |
|---|---|
| **Show Stats** | Shows the numbers while you play. Off by default |
| **Stats Position** | **In Front**, a window in the room that a grip moves, or **On Wrist**, on the left controller |

In Front is beside the VR menu while it is open. The tab shows the last second the game ran, with **Show Stats** off too.

| Number | What it is |
|---|---|
| **App FPS**, **Speed** | The game's frames a second, and its speed against full speed |
| **Frame Time**, **Peak Frame Time**, **Slow Frames** | Between two frames of the game: the average, the longest, and how many took half as long again as usual. Only with **Show Stats** on |
| **Display**, **Late Frames** | Pictures shown a second, and refreshes that got none in time (**Every Refresh** only) |
| **GPU Time** | What a frame takes on the GPU |
| **Resolution** | The Internal Resolution in use: **(Dynamic)** with **Dynamic Resolution** on, or else the setting when that is another |
| **Upscaling** | **Super Resolution** in use: **Off**, **AMD CAS** or **SGSR 1** |
| **Picture** | The size the game is drawn at |
| **Dynamic Resolution** | Off, or On with the range it moves in |
| **Last Change** | From what to what the resolution in use changed, and how long ago |
| **Frame Gen** | While **Frame Generation** is chosen: the choice, or what stops it (**No Lossless.dll**, **Unsupported**, **Error**, or **Next Game** when it was chosen during the game) |
| **Frame Gen FPS** | All the frames shown a second, and the in-between ones among them: **120 (+60)**. **(bypass)** when it adds none |
| **CPU**, **GPU**, **GPU Clock** | Their load and the GPU's speed, where the system says it. Only with **Show Stats** on |
| **CPU Temp**, **GPU Temp** | The hottest sensor of each, where the system has them. Only with **Show Stats** on |
| **Limit** | What holds the game back: **GPU**, **CPU**, **Thermal** (85 °C or more), **FPS Cap** (full speed, nothing late) or **None**. Only with **Show Stats** on |

The **Stats** tab of the VR menu shows the last second the game ran, with **Show Stats** off too.

## Settings

### General

| Setting | What it does |
|---|---|
| **Background** | **Black**, **Passthrough** (your room, if the headset can) or **Chroma Key** (one colour for Virtual Desktop or OBS to remove). Per game too |
| **Key Colour** | **Green**, **Blue** or **Magenta**, for Chroma Key |
| **Controllers** | **Automatic**, **Steam Frame**, **Meta Quest**, **Valve Index** or **Vive XR Elite / Focus 3**: which controllers the controls, pictures and buttons are for. Automatic uses the ones SteamVR reports. Not on the Frame |
| **L3 Switches Immersive Mode** | On by default: holding L3 for 1 second turns **Immersive Mode** on or off. Off, the game gets L3 as it is |
| **Window Scale** | Text and buttons in the window: 100%, 150% or 200%. From the next start. Only in Steam's Game Mode |
| **Menu Pauses Game** | On by default. Off, the game keeps running while the menu is open |
| **Pointer Beams** | Where the controllers point during a game. Off by default |
| **Messages** | Short messages in the headset. In Stereoscopic 3D, the answer to a press (**Quick Saved**, **Fast Forward**) is in the screen's top right corner for 1.5 seconds |
| **Menu Sounds** | A tick when the beam points at a control, a click when you press one. Steam's own click when Steam is installed. On by default |
| **Frame Pacing** | **Every Refresh**: a picture at each refresh of the headset. **Match Game**: one for each frame of the game, and SteamVR smooths the motion |
| **Refresh Rate** | **Off** leaves the headset's rate. A multiple of the game's frame rate is smoothest, for example 120 Hz for 60 FPS |
| **Fast Forward Speed** | 150%, 200%, 300% or 400%: 200% by default. Also in Flat |
| **Fast Forward Audio** | **Sped Up**, **Normal Pitch** or **Muted**. Per game too |
| **Autosave** | A state while you play and when you close the game. Off by default |
| **Every** | Minutes of play between two autosaves: 5 by default |
| **Keep** | How many: 3 by default |
| **Check for Updates** | Under **Updates**. Checks GitHub once a day for a new version. On by default. Also in the window, under **General**. Release builds only. [More](USER_GUIDE.md#install-update-and-uninstall) |
| **Download Game Covers** | Under **Games**. The same as in the window, below |
| **Download Thumbnails** | Covers and banners for all games that lack one |
| **Report a Problem** | Under **Help**. Saves a report in Downloads. Nothing is sent |
| **Controls Page** | Opens [CONTROLS.md](CONTROLS.md) on GitHub |
| **About Boto VR** | The version, and the build when you press it |
| **Support simplysanatori** | Opens ko-fi.com/sana748653 |

In a Wii U game, or while a mouse is there:

| Setting | What it does |
|---|---|
| **Motion Controls** | The controller or headset that acts as the GamePad's gyroscope: **Right Controller** by default |
| **Touchpad**, **Touchpad Side**, **Left Touchpad** | How a gamepad's touchpad touches the Secondary Screen: **Tap for Input** or **Click for Input** |
| **Pointer Dot** | The dot where a touchpad or the mouse points: **While Touching** by default |
| **Touchpad Recentre at Edge**, **Mouse Recentre at Edge** | A drag that reaches the screen's edge lifts and goes on from the middle. On for the mouse, off for a touchpad |
| **Mouse Mode** | Steam Frame and Linux: a cursor on the **Secondary Screen**, or a **Pointer** like a controller's. Outside Wii U games, **Off** or **Pointer**. Hold both buttons for 3 seconds to switch |
| **Cursor Speed** | How far the mouse moves its cursor |

### Graphics

| Setting | What it does |
|---|---|
| **3D Depth** | Stereoscopic 3D: how deep the picture is. **Natural** is set from your IPD and the screen's size. **Off** at 0: plain 2D, the same picture in both eyes, with **Convergence**, **HUD Depth** and **Window Parallax** greyed out |
| **3D Conversion** | In a Wii U game: **Geometry 3D** draws the scene for each eye, with cleaner edges and more GPU use. **Z-Buffer 3D** is fast, but edges around objects can smear. **Off** is plain 2D |
| **Convergence** | Stereoscopic 3D: the game distance that sits at the screen. Higher brings more of the world out of it |
| **Layer Separation** | Stereoscopic 3D: how far apart the layers of a 2D game are, such as Kirby's Epic Yarn. 0 turns it off. Not for N64 games |
| **HUD Depth** | Stereoscopic 3D: how far in front of or behind the screen the 2D HUD sits, below 0 nearer and above 0 farther. **Off** at 0 |
| **Window Parallax** | Stereoscopic 3D: moving your head sideways slides near things against far ones, like looking through a window. Off by default |
| **Internal Resolution** | How sharp the game is drawn |
| **Optimize** | Measures 10 seconds of play, then sets **Internal Resolution** and turns **Dynamic Resolution** on, so the game starts at the most the GPU had room for. It takes **Per-Game** or **Global** as the menu shows. In the window it is under **Performance** |
| **Super Resolution** | Draws the headset's picture with **AMD CAS** (sharpens, light on the GPU) or **SGSR 1** (upscales from the current frame). It takes the place of the post-processing shader while it is on. Off by default |
| **Sharpness** | How strongly **Super Resolution** sharpens edges: 75% by default |
| **Frame Generation** | Stereoscopic 3D: in-between frames made with Lossless Scaling's frame generation (LSFG), from your own Lossless.dll. **2x** and **3x** add one or two after each of the game's frames; **60**, **90** and **120** add as many as make that many frames a second. Never more than the headset's refresh rate. The picture comes about one game frame later, and fast motion can show smearing at the edges. After importing Lossless.dll during a game it starts with the next game. It waits for **Black Frame Insertion** to be off. Off by default, per game too |
| **Import Lossless.dll** | Copies Lossless.dll from your Lossless Scaling in Steam into Boto VR's user folder (`lsfg/Lossless.dll`). In the VR menu it looks in your Steam libraries; on the settings page you pick the file. Frame Generation also finds it in Steam's libraries by itself. Lossless Scaling is not part of Boto VR: you need your own copy |
| **Flow Scale** | How finely **Frame Generation** follows motion: 75% by default. Lower is lighter on the GPU |
| **Texture Filtering**, **Anisotropic Filtering**, **Anti-Aliasing** | |
| **Shader Compilation** | Ubershaders stutter less. Exclusive and Hybrid need more of the GPU |
| **Widescreen Hack** | More at the sides in games without widescreen. Objects can be missing there |
| **Skip EFB Access from CPU** | Faster. Some effects and game logic need it off |
| **Store EFB Copies to Texture Only** | Faster. Some effects need it off |
| **Store XFB Copies to Texture Only** | Faster. Some videos and loading screens need it off |
| **Foveated Rendering** | Immersive and Wii U games: **Off**, **Low**, **Medium** or **High**. Less detail outside where you look: it follows your eyes on a headset with eye tracking (and a GPU with shading rate images), and is fixed in the middle of the view elsewhere. Greyed out where the VR runtime and GPU can't do either. On the Steam Frame it starts at **Low**, and each level sets its own rings. Turning it on starts with the next game. Where it is fixed, it has to be off to change **Immersive Mode** in the headset |
| **Inner Ring Size**, **Middle Ring Size** | Under **Foveated Rendering** while it's on and follows your eyes: its rings, in percent of half the picture. 55% and 85% for **Low**, 40% and 70% for **Medium**, 20% and 45% for **High** |
| **Middle Ring Resolution**, **Outer Ring Resolution** | How much detail the rings keep. Default 1/4 and 1/16 |
| **Smart Foveated EFB** | With **Foveate the Game's Own Picture**: dolphinXR's way of choosing where detail is lowered. Off by default |
| **Gamma** | Darkens a picture that is too bright |
| **Shader** | **CRT**, **FXAA**, **32-bit Colour**, **16-bit Colour**, **Grayscale**, **Sepia**, and your own from the `Shaders` folder of the user folder. Each one costs a pass over each eye's picture. **Off** by default |

#### Performance

All are off by default. In the window they are under **Advanced**.

| Setting | What it does | Where |
|---|---|---|
| **Dynamic Resolution** | Stereoscopic 3D: up to two steps over **Internal Resolution** while the GPU has room. Immersive is drawn two steps over it (no more than fills the eye image); this steps it down, to the setting at the least, while the GPU is the limit. It remembers each game's level | both |
| **Pin Emulation Threads** | Keeps the main emulation threads on the fastest CPU cores. From the next game start | both |
| **Performance Hint** | Asks the VR runtime for high CPU and GPU speed. From the next game start | both |
| **Non-Blocking EFB Copies** | Does not wait for the GPU when the game copies the picture to memory | both |
| **Non-Blocking Perf Queries** | Does not wait for the GPU's answers about what was drawn | both |
| **Skip Overwritten Clears** | Leaves out clears that are drawn over anyway | Immersive |
| **Split GPU Work** | At 3x and above, sends each frame to the GPU in parts at the game's copies of the picture. For a headset that freezes at a high Internal Resolution | both |
| **Vulkan Recording Worker** | Records the GPU's commands on another thread. From the next game start | both |
| **Performance Log** | Writes a line a second to `perf.csv` in the Logs folder | both |
| **Black Frame Insertion** | At 120 Hz: a black frame after each picture of a 60 FPS game, for clearer motion. Dims the picture and may flicker. Games under 60 FPS show as without it. Off by default, per game too | Stereoscopic 3D |

### Immersive

| Setting | What it does |
|---|---|
| **Immersive Mode** | **On**: the game world around you. **Off**: Stereoscopic 3D, the game on a screen. Per game too. **Flat**, the game in the window, is a check box at the top of the window's VR settings |
| **World Scale** | How big the game world feels, in game units per metre. Higher makes the world smaller. In a game, hold a grip and push that hand's stick up or down |
| **3D Depth** | How deep the world looks. 100% is natural |
| **Lean Back**, **Camera Forward**, **Camera Height** | Where the camera is |
| **Head Tracking** | **Turn and Move** (6DoF), **Turn Only** (3DoF) or **Off** |
| **Screen While Zoomed** | Shows the game on a screen while it zooms in, as through a scope |
| **HUD Layer Separation** | Spreads the layers of the HUD apart in depth |
| **Remove Cinematic Bars** | The black bars at the top and bottom |
| **dolphinXR Rendering Fixes** | For games drawn upside down, with far depth, a moved scene or picture copies. On for Red Steel 2 |
| **Head-Cone CPU Culling** | Leaves out what is outside your headset's view. Faster; objects at the edges can go missing |
| **dolphinXR Wii Remote Motion** | MotionPlus, tilt and pointer from the VR controllers, as in dolphinXR. **Wii Remote Pitch** tilts it |
| **Screen Copies Follow Each Eye** | Effects such as Metroid Prime's charged shots line up in each eye |
| **Skip Background Fill** | Leaves out flat full-screen fills behind the scene |

### Online

| Setting | What it does |
|---|---|
| **Achievements** | Earns achievements in games with your RetroAchievements account |
| **Account** | Signs in or out |
| **Hardcore Mode** | No save states, cheats, VR patches or switching between VR and Flat. From the next game |
| **Pop-Ups**, **Pop-Up Position** | The pop-up when you unlock an achievement, and where it shows |
| **Unlock Sound** | One for GameCube, one for Wii |
| **Progress** | A bar when you get closer to an achievement |
| **Challenges** | A challenge's badge for a few seconds when it starts |
| **Leaderboard Attempts** | Your time or score during an attempt |
| **SteamGridDB Key** | Your own key, from SteamGridDB's API page, for covers |
| **Download Thumbnails** | Covers and banners for all games that lack one |
| **Server**, **Games** | Under **RomM**: your own RomM server, and its GameCube, Wii, Wii U and N64 games to download |

## Only in the window

| Setting | What it does |
|---|---|
| **Resolution Scale** | Of the eye images: higher is sharper and slower |
| **Dynamic Foveation** | Less detail only when the headset is busy |
| **Camera Anchor**, **Controller Anchor** | Only in games with an anchor set up |
| **Advanced** | Each one says what it does when you point at it |
| **Stereoscopic 3D Mode** | **Graphics** > **Enhancements**, Flat only: both eyes of Stereoscopic 3D in the window, with its **3D Depth**, **HUD Depth** and **Convergence**. **Side by Side** halves each eye's width, for 3D TVs; **Side by Side Full Width** doesn't. Off by default. The **2D** / **SBS** / **SBS Full** button in the menu bar picks them in turn |

### Game Covers

Under **Interface**.

| Setting | Default |
|---|---|
| **Download Game Covers** | off |

On, the covers for the games in the list, and banners for those without one, are downloaded from libretro-thumbnails on GitHub. Off, covers already on your computer are used, and adding a directory under **Paths**, or a new game found by a refresh, asks **Download Thumbnails?** for those games. GitHub sees your IP address and the names of the games that are asked for.

## The Window in SteamVR

`TheaterDock` under `[Interface]` in `Dolphin.ini`, in Game Mode only:

| Value | What it does |
|---|---|
| 1 (default) | The window is put in SteamVR's theater at the start and after a VR game, and back into the dashboard before one |
| 2 | It stays in the theater when a VR game starts |
| 0 | Off |
