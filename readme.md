<p align="center">
  <img src="assets/triforce.png" alt="Triforce" width="230">
</p>

<p align="center">
  <img src="assets/readme/title.svg" alt="TRIFORCE" width="480">
</p>

<p align="center">
  <b>Your game, native on your PC.</b><br>
  <sub>No emulator: Triforce builds a real Windows program on your PC, from your own copy of the game, and draws its graphics on Vulkan.</sub>
</p>

<p align="center">
  <a href="https://triforceproject.com"><img src="https://img.shields.io/badge/Download-Triforce%20Setup-D4A72C?style=for-the-badge&labelColor=111111" alt="Download Triforce Setup"></a>
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-D4A72C?style=for-the-badge&labelColor=111111" alt="Windows 10 | 11">
  <img src="https://img.shields.io/badge/Renderer-Vulkan%201.3-1E62E8?style=for-the-badge&labelColor=111111" alt="Vulkan 1.3">
  <img src="https://img.shields.io/badge/Native-No%20emulator-2FAA3A?style=for-the-badge&labelColor=111111" alt="No emulator">
  <img src="https://img.shields.io/badge/License-GPL--3.0%2B-C8202E?style=for-the-badge&labelColor=111111" alt="GPL-3.0+">
</p>

<p align="center">
  <a href="#the-three-pieces">About</a> &nbsp;◆&nbsp;
  <a href="#installing-triforce">Install</a> &nbsp;◆&nbsp;
  <a href="#every-time-you-play">Playing</a> &nbsp;◆&nbsp;
  <a href="#before-you-play">Settings</a> &nbsp;◆&nbsp;
  <a href="#controls">Controls</a> &nbsp;◆&nbsp;
  <a href="#convert-saves">Saves</a> &nbsp;◆&nbsp;
  <a href="#mods">Mods</a> &nbsp;◆&nbsp;
  <a href="#randomizer">Randomizer</a> &nbsp;◆&nbsp;
  <a href="#under-the-surface">How it works</a> &nbsp;◆&nbsp;
  <a href="#the-sages">Credits</a>
</p>

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/gold.svg" alt="" width="26"> The three pieces

**Triforce** is a native PC version of your game. Every piece has one job: to make it look and play on your PC exactly
the way it does on the console.

| | Piece | What it does |
|:-:|---|---|
| <img src="assets/readme/ruby.svg" alt="" width="20"> | **Power** · the recompiler | Turns the game's own ARM64 code into a Windows program ahead of time. No emulation at runtime, no CPU guessing. |
| <img src="assets/readme/sapphire.svg" alt="" width="20"> | **Wisdom** · the system | Plays the part of the console's operating system: files, saves, audio, controllers, threads and timing. |
| <img src="assets/readme/emerald.svg" alt="" width="20"> | **Courage** · the renderer | Rebuilds the console's graphics on Vulkan, with the game's own lighting, fog, water and foliage. |

What makes the game look right in Triforce:

- <img src="assets/readme/emerald.svg" alt="" width="16"> **Living forest:** trees with full canopies, ferns, grass,
  drifting leaves and fireflies, all drawn by the game's own GPU culling.
- <img src="assets/readme/sapphire.svg" alt="" width="16"> **True light:** ambient light probes keep the hero, signs and
  plants lit in the shade; the pond's water and the game's own fog are as the console shows them, with no tuned
  workarounds on top.
- <img src="assets/readme/ruby.svg" alt="" width="16"> **Steady play:** no freeze after loading a save, no exposure
  flicker, and GPU data that survives memory pools being rebuilt.
- <img src="assets/readme/gold.svg" alt="" width="16"> **Triforce Setup:** one small download that installs, builds,
  updates and launches the game, with your settings, controls and saves handled before the game even starts.

> [!IMPORTANT]
> **Bring your own game.** Triforce contains no game data, no keys and no ready-made executable, and it won't tell you
> how to get them. Everything is built **on your PC, from your own copy**, and everything it makes (the program, the
> generated code, shader caches and saves) stays yours. Don't share those files.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/emerald.svg" alt="" width="26"> Installing Triforce

*Every hero starts in the forest.* You download one small program, **Triforce Setup**, and it does the rest: the game
itself is assembled on your PC, from your copy, in one guided build.

### Before you start

| You need | Details |
|---|---|
| <img src="assets/readme/gold.svg" alt="" width="18"> Windows | 10 or 11, 64-bit. Nothing else to install: Setup runs on what Windows already has |
| <img src="assets/readme/sapphire.svg" alt="" width="18"> Graphics card | Vulkan 1.3 with mesh shaders, on an up-to-date driver (tested on NVIDIA) |
| <img src="assets/readme/ruby.svg" alt="" width="18"> Memory | 16 GB of RAM or more (the game uses about 10 GB) |
| <img src="assets/readme/emerald.svg" alt="" width="18"> Disk space | About 2 GB for Setup and its tools, and about 60 GB free while building |
| <img src="assets/readme/gold.svg" alt="" width="18"> Your game | Program `0400486024DEC000`, update v131072, build `e0f3ccfa`, as a `.nup` or as `romfs` + `exefs` folders. Other versions are refused. |

### Four steps to play

**1 · Download.** Get **`TriforceSetup.exe`** from the [newest release](https://triforceproject.com)
and run it.

**2 · Install.** Choose where Triforce goes (your own user folder by default, so no administrator prompt) and whether
you want it on the desktop and in the Start menu. Setup then fetches the Triforce tools (about 250 MB, once).

**3 · Forge your game.** Point Setup at your game, either the `.nup` or the `romfs` and `exefs` folders; it checks the
version first. Pick a language and a folder for the game, then press **Build**. The first build takes around
**40 minutes**, and your PC stays usable the whole time.

**4 · Play.** Press **Play**. Settings and controls are in the game's own **Options** screen.

From then on, the **Triforce** shortcut on your desktop and in the Start menu opens Setup first: that's where updates and saves live.

### Uninstalling

Remove **Triforce** from Windows' *Settings → Apps*. That takes Setup, its tools, its `save-backups` folder and the build's
work folder (`%LOCALAPPDATA%\Triforce\build`) away; your game folder and its saves stay until you delete them yourself.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/gold.svg" alt="" width="26"> Every time you play

Opening Triforce shows the **Welcome back** screen first: your game, your saves and the newest Triforce side by side.

- **A new version is out:** choose **Update & merge** to bring it into your game, or **Not now** to keep playing what you
  have; you'll be asked again next time. Updating downloads the new release and builds your game folder again from the
  game files it keeps. Only what changed is compiled again, so it usually takes a few minutes. **Your saves and
  settings stay.** Setup keeps itself up to date the same way.
- **You're up to date:** press **Continue**.
- **No internet, or the Triforce site is down:** Setup says so, and you play what you have.

Beside **Your game** on that screen are **Mods** (see [Mods](#mods)) and **Add to Steam**. Add to Steam puts the game
into your Steam library as a non-Steam game, with Triforce's own crest as its pictures; from there Steam starts the
game itself, without Setup. **Close Steam first:** Steam writes its own list of shortcuts when it closes, so Setup
changes nothing while Steam runs. Your other shortcuts stay as they are, the file as it was is kept beside the new one
(`shortcuts.vdf.triforce-backup`), and the same link takes the game out of Steam again.

**Sounds.** Once your game is built, Setup plays two of the game's own menu sounds: the decide sound when you choose a
button, a link or a row, and the cancel sound when you go back. They are read from your own game folder each time
Setup starts (a mod that replaces one of them is heard here as in the game) and kept in memory only: **no sound comes
with Setup**, so before a game is built it is silent. Moving the mouse makes no sound, and Setup stays quiet while
the game is running. **Sounds**, at the top of the window beside the minimize button, goes through **Off**, **Low**
(the start), **Medium** and **High** at each click.

Then come your settings, and **Start game**.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/sapphire.svg" alt="" width="26"> Settings

*Choose your path.* Settings live in the game's own **Options** screen (title screen or pause menu): the tabs Display,
Graphics, Performance, Audio, Controls, Gameplay, System and Debug sit beside the game's own list, and **L** / **R** switch
between them. Each tab's settings come in groups under the game's own separator: Display has Screen, HDR, Interface and
Accessibility; Graphics has Quality, Resolution, Detail, Looks (N64 Classic and ReShade) and Advanced; Performance has
Frame rate and Frame generation; Audio has Volume, Output, Microphone and Controller; Controls has Buttons, Sticks &
camera, Mouse & keyboard, Vibration and Motion; Gameplay has Game, Achievements, amiibo and Mod cheats; System has
Language, Saves, Problems and Online. A few long groups have a page of their own, opened from their row: **Color & tone**
(RenoDX's rows, Display), **HUD layout** (Display), **DualSense speaker** (Audio), **Hold to toggle** and
**Motion** (Controls), **Remembered settings** (N64 Classic). A setting that does nothing with the others as they are is
not shown (Paper white with HDR off, the DLSS model without DLSS). A few apply at the next start; the game asks. They're
saved in `triforce_options.ini` beside the game.

| Setting | Options |
|---|---|
| Fullscreen | Off, On |
| HDR | Off, Expanded, Native (the game's own HDR), Native + RenoDX, on an HDR display; with HDR on, Paper white 80 to 400 nits and Peak brightness 400 to 10,000 nits. Native + RenoDX applies at the next start (Off, Expanded and Native change at once) |
| RenoDX | With HDR Native + RenoDX: RenoDX's tone mapping in place of the game's own, and its rows. UI brightness (the HUD's and the menus' white); Tonemapper Vanilla, PsychoV35 or RenoDRT; Gamma correction Off, 2.2 or BT.1886 (2.4); Color space, Exposure, Middle gray, Highlights, Shadows, Contrast, Saturation and Bloom. With PsychoV35 also Match tone slope, Tone slope and Hue clip; with RenoDRT Highlight saturation, Blowout, Flare, Hue correction and Color grading |
| Frame generation | Off, Triforce (the renderer's own), AMD FSR 3.1 (frame interpolation; paused with HDR Native, where Triforce makes the frames; HDR Expanded works), AMD FSR (one frame made by AMD's frame generation library between each two of the game's, the HUD kept where the game drew it) where your card, driver and build have AMD's frame generation, shown with its version: AMD FSR (3.1.6) on a Radeon RX 6000 or 7000, FSR 4's on an RX 9000. Paused with HDR Native or RenoDX (the renderer's own makes the one frame there, as at 2x); HDR Expanded works; NVIDIA DLSS on an NVIDIA RTX card with a build that has NVIDIA's DLSS frame generation (an RTX 40 or 50 runs it; on Windows it applies at the next start) |
| Frame generation multiplier | With Triforce and AMD FSR 3.1: Auto, 2x up to 8x; with NVIDIA DLSS: 2x up to the card's most (4x on an RTX 50, 2x on an RTX 40). How many frames are made for each of the game's. Auto makes one frame for each refresh of the screen; a fixed multiplier above what the refresh can show wastes frames |
| VSync | On, Off: Off shows each frame at once, with a little less delay and possible tearing; the frame rate stays the cap's |
| Frame pacing | Off, Even, Steady (any rate), Steady (refresh steps). Even (the default): each frame is shown at an even interval, for less stutter at up to one frame of delay. Steady applies at the next start: the game is paced to a frame rate your PC holds where you are, never above the cap, and each frame is shown a period after the last: the frames come evenly, for some frame rate given up (on the lab's recorded Market frame times about 74 to 81 fps where it ran at 93 to 95, with the frame-to-frame jitter halved). The rate is measured by letting about 30 frames run unpaced every 12 s or so (and right away where frames run late), and it goes down within a second of a heavier scene and back up within one such probe of a lighter one; loads and single hitches do not move it. Any rate suits a screen with variable refresh (G-SYNC, FreeSync) or VSync off; refresh steps keeps to whole divisions of the refresh rate (at 240 Hz: 240, 120, 80, 60, 48, 40, 30) for VSync without variable refresh. The overlay's Full view shows the rate it holds. Where RivaTuner or Reflex limits the game, the cap holds as before. `HOS_FPS_STEADY=0`, `1` or `2` in `triforce_env.txt` over the row |
| Low latency | Off, On, On + Boost: NVIDIA Reflex on an NVIDIA card (Boost keeps the card's clocks up), AMD Anti-Lag 2 on an AMD one (Off, On); not shown where neither runs. With DLSS frame generation Reflex is always on, and it holds the frame rate cap where each frame starts in place of the game's own wait, so a frame waits once (where RivaTuner limits the game, RivaTuner does) |
| Frame rate cap | 30, 40, 45, 60, 90, 120, 144, 165, 240, Monitor's rate (your screen's refresh rate, up to 240), Uncapped (as fast as the PC can, the game still at real time; with VSync on, the screen's refresh rate is the limit). Past 60 is experimental; changes at once. Where RivaTuner Statistics Server is installed and running (Windows), the game puts this cap into RivaTuner's profile for `Triforce.exe` and RivaTuner limits the game instead of the game's own wait, once it is seen holding the game to it; with frame generation 2x to 8x or AMD FSR 4 the limit is the cap times the frames shown for each. Closing the game puts the profile back as it was, and after a crash the next start does (`triforce_rtss_profile.txt` beside the game keeps what it held). The game never starts RivaTuner. Changing that profile needs the game run as administrator (RivaTuner keeps its profiles under Program Files); without it a limit you set in RivaTuner yourself, at or under the cap, holds the game alone. With frame generation on Auto or DLSS frame generation, while the window is minimised and during movies (when the limit is the game's) the game limits itself. The overlay's Full view says who limits and why. `HOS_RTSS=0` in `triforce_env.txt` leaves RivaTuner out entirely |
| Upscaler | Game, NVIDIA DLSS, AMD FSR 3.1, AMD FSR 4 (named by the version AMD's library runs, such as AMD FSR 4.1), Intel XeSS (Windows: put `libxess.dll` from Intel's XeSS SDK beside the game yourself; Triforce never ships or downloads it), Off: those your card and build can run |
| Render resolution | Auto (the game's dynamic resolution), 100%, 75%, 67%, 50% with the game's own upscaler; with DLSS and FSR Auto, Native (100%: DLAA, or FSR's native anti-aliasing), Quality, Balanced, Performance, Ultra Performance. Applies at the next start |
| Anti-aliasing | Game SMAA, Off, FXAA, SMAA Ultra: how the 3D's edges are smoothed with the game's own upscaler. DLSS and FSR smooth them themselves, from frames the game's SMAA has not been over, and the row is then not shown |
| Sharpness | 0–100% (0, off, by default; around 50% suits DLSS and FSR): with DLSS or AMD FSR as the Upscaler the 3D before the HUD, with the game's own upscaler the picture at the window |
| N64 Classic | Off, Faithful, Remembered; changes at once, and **F7** turns it on and off (to the last one chosen). The game as the 1998 cartridge on a TV of then: the 3D drawn on a grid of 240 lines in place of the game's upscaler, its textures blurred, and a CRT TV over the picture (scanlines, the phosphor mask, colour bleed, glow, a curved screen). Faithful is always the same, at 20 frames a second; Remembered is set on its own page, **Remembered settings**: Frame rate (Frame rate cap, 60, 30, 20, 17: never above the cap, and movies keep the cap's), 3D resolution (240 to 720 lines), Colour (15-bit, 18-bit, Full), Dither, Texture blur, CRT TV, Scanlines, Mask (Auto, Off, Aperture grille, Slot mask, Shadow mask), Mask strength, Colour bleed, Glow, Curvature, Colour saturation, and Copy Faithful and Reset to defaults. Turning it on or off, or changing it, the TV switches off and on in half a second, as an old one did. While it is on, the Upscaler and the Anti-aliasing say N64 Classic, and these options are shown on the TV too, with the game's own screens (the mouse finds them under the curve; with HDR on they stay flat over it); the FPS counter stays flat over it. The TV is left out with HDR Native and with DLSS frame generation. `RX_VK_N64=0`, `1` or `2` in `triforce_env.txt` over the row |
| Evil HD | Off, On (Off unless you choose it; F2 in game): the fullest picture for a powerful PC: SMAA Ultra edges, 16x texture filtering, every texture whole, soft shadows in corners and creases, and the grass, plants, flowers and stones drawn 4 times as far (grass to 160 and 240 m instead of 40 and 60 m), so open fields such as Hyrule Field keep their grass into the distance (about 1 ms a frame there). Changes at once; the farther foliage reaches the areas entered after it is turned on. `HOS_EVIL_HD=0` or `1` in `triforce_env.txt` over the row for the foliage, `HOS_EVIL_HD_DIST=<1..4>` for how far (4 when not set) |
| Texture filtering | Game, 2x, 4x, 8x, 16x anisotropic |
| Texture detail | Automatic, Full, Reduced, Low: how large the game's textures are kept in video memory. Automatic goes by your card; applies at the next start |
| Foliage | Full, Reduced, Off: the grass, bushes, ferns, moss and small stones of each place, for a lighter load on lower-end PCs. Reduced has half the grass and no second layer of bushes, no moss and no frost; Off leaves them all out, and the leaves falling from the withered Deku Tree in Kokiri Forest too; the trees stay either way. Setup's build makes the lighter settings from your own game files (the `scenes` folder beside the game), so a game folder built before this row came gets them at Setup's next Update; applies at the next start. `HOS_FOLIAGE=0`, `1` or `2` in `triforce_env.txt` over the row |
| Rain | On, Off: Off leaves out the rain of rainy weather and the wet ground it leaves (Kakariko's storm, the graveyard's rain, the storm of the escape from Ganon's castle); a rainy day keeps its sky, light and fog. Made with the Foliage row's files; applies at the next start. `HOS_RAIN=1` in `triforce_env.txt` turns it off for a run |
| Fast pipeline link | Off, On (the Debug tab; on by default): new pipelines are first linked from prepared shader libraries, so fewer draws wait for the graphics driver. The first start with it compiles those libraries once; applies at the next start |
| Replay helper threads | Automatic, Off, 2 to 8 threads (the Debug tab): more of your processor's cores prepare each frame for the graphics card, where short trials as you play find that faster, or at once where the frame plainly waits for that work (and no trial where it cannot help). Automatic uses 2 or 3 by your processor, none with four cores or fewer; with DLSS or FSR on too, for upscaling or frame generation. Choose Off if frames flicker; applies at the next start |
| Lazy write-back | Off, On (the Debug tab; on by default, Windows only): what the GPU writes into memory the game shares with it is copied back only when something reads it there, not after every submission. Stays off with an AMD card's driver unless `RX_VK_LAZY_WB=1` is set; applies at the next start |
| Start next frame early | Off, On (the Debug tab; on by default; experimental): the game starts its next frame while the graphics card still draws the end of this one (the upscaling and the interface), where that end holds nothing the game reads back; other frames run as before. Applies at the next start (`RX_VK_TAIL_EARLY=1` or `=0` in `triforce_env.txt` over it) |
| Opaque textures as BC1 | Off, On (the Debug tab): the game's large textures that have no transparency kept in half the video memory, with the same picture. On by default; applies at the next start |
| Game language | The game's 16 languages, each by its own name (Deutsch, Русский, 日本語), as `language.txt` beside the game lists them; applies at the next start |
| Menu language | English (the default), Auto (the language the game runs in), Português (Brasil), Español (Latinoamérica), Español (España), Français, Deutsch, Italiano, Nederlands, Polski, Русский, 日本語, 한국어, 简体中文, 繁體中文: the language of this menu alone, at once. Machine-made translations; a text a language's table lacks stays English. Japanese, Korean and Chinese need a font of their letters: the game's own where its files have it, else the system's (Windows' own fonts, Noto Sans CJK on Linux) |
| Game speed | Real time (keeps normal pace), Per frame (slows down below 60 fps) |
| Output resolution | Connected monitors by name, Custom with editable width and height, Use current window size, and 1536x864 (handheld: the game's handheld profile, as if the console were undocked), 1920x1080, 2048x1152 (the game's own), 2560x1440, 3840x2160, 5120x1440, 5120x2160, 5120x2880; applies at the next start. The finished picture is scaled to the window by AMD FSR 1 when it is enlarged (sharpened only by the Sharpness row) and by the plain copy otherwise, and always by the plain copy with HDR Native, which keeps its 10 bits (`RX_VK_UPSCALE=<0..3>` in `triforce_env.txt` fixes the filter) |
| Aspect ratio | 16:9 (the game's own), 16:10, 21:9, 32:9, 4:3: the fixed shapes are for a screen or a window of that shape (a screen of another shape shows black bars); 4:3 is a TV's of 1998, for N64 Classic; applies at the next start. Every shape shows all that a 16:9 screen shows: a wider one adds at the sides, a narrower one (16:10, 4:3) above and below, the HUD across its width. Wider than 16:9, HUD position (Middle, or Screen edges: the HUD's sides at the screen's edges; changes at once) and Menu sides (Full width, Centred with blurred sides or black bars, or Extended: the menus at their 16:9 size, their sides at the screen's edges) show too |
| HUD placement | Game's (the default) or Custom: the hearts and magic, the action and item buttons and the minimap each moved (up to 15% of the picture either way) and sized (75% to 125%); changes at once. On a 16:9 or wider picture |
| Output shape | 16:9 (the game's own), 16:10, 21:9, 32:9: the picture's shape for a 16:9 Output resolution, at the same height. The fixed shapes are for a screen or a window of that shape (a screen of another shape shows black bars). An Output resolution that is not 16:9 (5120x1440, 5120x2160, or a screen's or Custom size of another shape) has its own shape: the row shows it and has nothing to choose. Applies at the next start |
| FPS counter | Off, On, Full: On is the frame rate in the top right corner; Full shows NX2navi's performance overlay there in its place (under the options while they are open), in the options' look and see-through: the build, the GPU's and the CPU's load and temperature, video memory and memory, the frame rate with its 1% and 0.1% lows, the frame times and their graph, the GPU's and the replay's time and waits per frame, the picture's settings and the GPU's and CPU's names (a "-" where the PC does not say: temperature and power need an NVIDIA or AMD card). It measures only while shown |
| Menu sounds | Off, 5% to 100% (80% unless you change it): the game's own interface sounds as you move through these settings, the tabs and the rows, read from your game files (a mod's when a mod replaces them). Under Master volume on the Audio tab; changes at once |
| Microphone gain | 25% to 400%: how loud the ocarina's microphone is (Audio tab, with a microphone chosen) |
| Mute in background | Off, On: no sound while another window has the focus (Audio tab) |
| Controller in background | Off, On: the pad keeps playing while another window has focus |
| Left stick dead zone, Right stick dead zone | Default (24%), or 0% to 50%: how far that stick moves before the game sees it |
| Rumble strength | Off, 25% to 300% of the game's rumble |
| Vibration curve | 0.20 to 1.50: below 1.00 the game's many weak rumbles are lifted so you can feel them; 1.00 is the game's |
| Trigger vibration | Off, On: an Xbox One or Series controller's triggers rumble too |
| Walk key | Off, Caps Lock, Shift, Ctrl, Tab: hold it with the movement keys and Link walks instead of running |
| Walk scale | 0.20 to 0.90: how far the movement keys push the stick while the Walk key is held |
| Invert mouse horizontal | Off, On: swaps left and right for the mouse, with either Mouse camera |
| Mouse turns items | On, Off: while L or R shows the row of items, moving the captured mouse left or right turns it one item at a time (the wheel turns it too, on Windows). Needs Mouse camera on Native or As the stick |
| Hold to toggle (Toggle ZL, ZR, L, R, A, B, X, Y, LS, RS) | Off, On, a row for each button: one press holds it and the next lets it go, for whatever is bound to it. Opening a menu or pressing Plus or Minus lets it go too |
| Camera centering | On, Off: Off stops the camera turning by itself the way Link moves (Controls tab) |
| Ocarina note (L), (R), (A), (Y), (X) (Controls page) | A gamepad button and up to two keys for each of the ocarina's five notes, none to begin with: the game's own buttons play until you bind one. A bound note answers only its own input while the ocarina waits for a note, and that input does its other job the rest of the time |
| Layout preset | Auto, Nintendo, Xbox / PC, Swap Face (Controls page; Custom once a face button is bound there): which face button is A, B, X and Y. Auto, a new profile's, follows the first controller: A on the right on a Switch controller, at the bottom on an Xbox, PlayStation, Steam or other PC controller. A profile that had a layout keeps it; Reset to defaults chooses Auto |
| Button prompts | Auto, Switch, Xbox, PlayStation 4, PlayStation 5, Steam Deck, Keyboard & mouse: the button icons the game shows (Controls page). Auto takes the controller connected when the game starts, or with none the device you used last in the game before (the keyboard and mouse the first time); Keyboard & mouse shows the key or mouse button each control is bound to. Applies at the next start |
| Text speed | Normal, 2x, 4x, Instant |
| Text size | Normal, 110%, 125%, 150%, 175%: the text of dialogue, Navi and signs |
| Damage taken | Half, Normal, Double, Quadruple: how much of his hearts Link loses from a hit (Gameplay tab) |
| Skip title screen | Off, On: the game starts straight on your newest save, Continue and Load pressed for you (Gameplay tab) |
| Skip opening | Off, On: a new game starts without the story movie and Navi waking Link (Gameplay tab) |
| Field of view | 50% to 150% of the game's own (Gameplay tab): how much of the world the camera shows while you play. It sets the 16:9 view, so a value looks the same on every screen, and a wider or narrower screen adds to it. Lower it for a closer view: on a 16:10 screen about 90%, on a 4:3 one about 75%, is the closer view those screens had when they cut off the 16:9 view's sides. Cutscenes keep their own view |
| Autosave | On, Off: Off skips the game's autosaves as you go from one area to another (Gameplay tab) |
| Export save | Your save as a zip in your Downloads folder (System tab; see *Export and import a save* below) |
| Export save for a bug report | The same zip with the logs and settings a problem report needs |
| Import a save | A save export of Triforce or NX2navi becomes your save at the next start |
| Bug capture (F8) | One folder with what a problem report needs (System tab; see *Bug capture* below) |
| Scan amiibo | A dump of one of your own figures from a folder `amiibo` beside the game (`.bin`, as the figure's tag has it: 532, 540 or 572 bytes, or a Flipper Zero `.nfc` file of it), put on the reader when the game looks for a figure. Only the figure's serial number and which figure it is are read from the file: no key is needed. Your dump is never written: data a game keeps on a figure goes to `amiibo/areas`. On the Gameplay tab under amiibo, and on the Debug tab (with Debug tools On) |
| Unlimited amiibo uses | Off, On: Off keeps the game's own rule, each figure gives its reward once a day. On lets a figure be scanned again at once, any number of times, and it gives its reward each time: choose it again in Scan amiibo for each scan. Your dumps are not changed; the game still notes each use in your save, so a figure used today with the row On counts as used today once it is Off (Gameplay tab, amiibo) |
| Movement speed | 1x, 1.25x, 1.5x, 2x, 3x: how fast Link walks, runs and swims, a testing tool (Debug tab, with Debug tools on) |
| Game flags | The game's story and world flags by name, read from your game files: see which are set in your save, and set or clear one (Debug tab) |
| Cutscenes | The game's events by name, read from your game files: start one (Debug tab) |
| No-clip flight | With the row on, double-tap Jump to take off and land: X (Space), or B with the game's Swap Jump Controls; hold Jump or R to climb, L to descend (Debug tab) |
| Inventory | Unlock or relock items and change amounts, given to Link as the game gives them: a sword is equipped, the bracelet and the gauntlets are worn (Debug tab) |
| Mod cheats | Off, On for each cheat of a mod's cheat file, under its own name (Gameplay tab, only with such a mod; see *Mods* below) |

In game, **F10** or **Alt+Enter** switches between a window and fullscreen. **F1** opens the same options from anywhere.
**F8** takes a bug capture.

**Discord status.** With Discord open on your PC (and the menu's Discord status row on), your status says "Triforce", where
Link is, his age, hearts, Gold Skulltula tokens and pieces of heart ("Kakariko Village - Adult"), and the version on the
title screen. You can write your own in `triforce_options.ini`, beside the game:

| Line | What it is |
| --- | --- |
| `discord_text=` | The status's text. `{break}` starts its second line. `{location}` where Link is, `{age}` Child or Adult, `{hearts}`, `{max_hearts}`, `{rupees}`, `{skulltulas}`, `{heart_pieces}`, `{version}`, `{release}`. `{location\|text}` shows text only while Link is somewhere, `{!location\|text}` only while he is not (the title screen) |
| `discord_image=` | The picture: an image key of the Discord application, or an `https://` link |
| `discord_image_text=` | The picture's text when you point at it |

The default is this one, the place and Link's stats over the version on the title screen (`discord_text=Triforce {release}`
is the old status, the version alone):
`discord_text={location|{location} - {age}{break}{hearts|❤️ {hearts}/{max_hearts} · }{skulltulas|🕷️ {skulltulas} · }{heart_pieces|💗 {heart_pieces}}}{!location|{version} {build}}`

Only that text goes to the Discord app on your PC; the game reads where Link is and his stats only while your text asks
for them.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/ruby.svg" alt="" width="26"> Controls

Play with a controller, or with keyboard and mouse. The **Controls** tab of the game's Options sets what presses
each of the console's buttons: one controller input and up to two keys.

Moving (<kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd>) and the camera (arrow keys, or <kbd>I</kbd> <kbd>J</kbd>
<kbd>K</kbd> <kbd>L</kbd>) are fixed.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/sapphire.svg" alt="" width="26"> Convert saves

Coming from NX2navi or an emulator? Your journey comes with you. **Convert saves** on the Welcome back screen brings
your NX2navi saves into Triforce, and moves saves of this game between Triforce and an emulator in either direction:

- **Into Triforce:** Setup looks for your saves by itself (an NX2navi game on this PC; Eden, yuzu, suyu, Sudachi,
  Citron, torzu and Ryujinx, and portable copies started from a desktop or Start menu shortcut), or you choose the
  folder.
- **Out of Triforce:** your Triforce saves go back to an emulator the same way.

Every slot comes across as it is. Whatever gets replaced is backed up first, in the `save-backups` folder beside Setup.
Close the game and the emulator before converting.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/emerald.svg" alt="" width="26"> Export and import a save

The **System** tab of the Options has three rows for your save. Each says under its help what it did and where the
file went.

| Row | What it does |
|---|---|
| **Export save** | Writes your save as `Triforce-save-<date>-<time>.zip` into your Downloads folder (beside the game when that folder can't be written): to keep, or to give to someone |
| **Export save for a bug report** | The same zip, its name ending in `-bug-report`, with `triforce_log.txt`, the log of the run before, `triforce_options.ini` and `triforce_hang.txt` added |
| **Import a save** | Takes such a zip, Triforce's or NX2navi's, from the `save-import` folder beside the game |

- The zip holds the save as the game last saved it, never one half written, and **never a game file**.
- **To import:** put the zip into the game folder's `save-import` folder (the row makes the folder the first time) and
  choose the row. It becomes your save **at the next start**; choose the row again before that to cancel. The save it
  replaces is kept in `user\save-backup\<id>\import-<date>-<time>`, and the zip moves to `save-import\imported`.
- A zip that is not a save export of Triforce or NX2navi, or is damaged, is refused and nothing changes.
- An emulator's save is a folder, not such a zip: use **Convert saves** above.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/ruby.svg" alt="" width="26"> Bug capture

When you see something wrong, press **F8** in the game's window (or choose **Bug capture (F8)** on the System tab). The
game goes on; a moment later a line at the foot of the screen names the folder that was written,
`captures\<date>-<time>` in the game folder:

| File | What |
|---|---|
| `frame.png` | The frame shown after the press, without the options or the FPS counter over it (an HDR picture brought to sRGB). Uncompressed: zip the folder to send it |
| `capture.txt` | The Triforce version, your CPU, RAM and system, the graphics card and driver as the log names them, the frame rate before the press, the map and Link's position while he is in play, the first sign of trouble in this run's log and the last run's, the options you changed from their defaults, and the switches set (a switch's value only when it is a number or on/off) |
| `log-tail.txt` | The last 400 lines of `triforce_log.txt` |
| `triforce_log.1.txt` | The last run's log, when there is one (after a crash and a start again, the crashed run's): whole up to 10 MB |
| `triforce_options.ini` | Your settings |
| `Triforce-save-<date>-<time>.zip` | Your save, as **Export save** writes it |

Send the folder with your report and say what you saw. Nothing leaves your PC by itself, and **no game file is in a
capture**; the logs' copies leave out your home folder and user name. Delete old ones whenever you like. A press while a capture is still being written is skipped. If you bound
F8 to one of the controls yourself, the key stays the game's and the row takes the capture.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/gold.svg" alt="" width="26"> Achievements

*On by default.* The Gameplay tab of the Options has an **Achievements** group: **Achievements** turns them off and on, at once, and **Achievement notices** turns off the notice and its sound alone (what you earn is still earned and listed). `HOS_ACHIEVEMENTS=0` in `triforce_env.txt` beside the game turns them off whole. Things you do in the game are marked as earned, as a console's or a store's achievements are: a notice at the
top of the screen shows the one you earned, with its icon and a sound at the **Menu sounds** row's volume.

- **The list:** **View achievements**, the group's first row, opens a page with every achievement, its icon, the
  line about it, and whether and when you earned it. Left, Right, Up and Down move; **L** and **R** turn the page.
  The notice says where it is.

- **35 come with Triforce:** the Spiritual Stones, the Master Sword, each medallion, the songs, Gold Skulltula tokens
  and a few items, and some odd ones (10 Magic Beans at once, a blade that will not last). They are earned by what Link carries, read from the save data once a second while a save is loaded.
  Nothing in the game or the save is changed.
- **Earned once, for the game folder:** `triforce_achievements.txt` beside the game keeps them, with the time. Loading
  an older save takes none away; delete the file to start over. `triforce_log.txt` has a line for each one earned.
- **Your own:** a file `achievements.txt` beside the game adds more, read at the start:

  ```
  [Name of the achievement]
  about: A line about it.
  icon: gem blue
  item Item_Token_Gold 30
  flag <a flag's name>
  ```

  A name of up to 40 characters, and 1 to 16 conditions that must all hold: `item <name> [<how many>]` (an item's
  name as `gpu/vk/oot_cheat_items.h` lists it) or `flag <name>` (a name from the Debug tab's **Game flags** page). The icon is
  drawn, not a picture file: a shape (`star`, `sword`, `gem`, `medal`, `note`, `token`, `shield`) and, if you like, a
  colour (`gold`, `green`, `red`, `blue`, `purple`, `orange`, `yellow`, `silver`); without the line it is a gold star.
  One that does not read is left out, and the log says how many.
- The Debug tab's inventory and flag tools earn them too: they change the same save data.

They are Triforce's own: Steam and Xbox do not see them.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/sapphire.svg" alt="" width="26"> Save files

*On by default.* Your saves so far are File 1, where they always were; nothing is moved. (`HOS_SAVE_FILES=0` in
`triforce_env.txt` beside the game turns it off.) You have three files to play, as the Nintendo 64 game did, and everything the game saves, its autosaves too, lives in
the file you chose: three playthroughs side by side.

- **At the title:** the game starts on the file you played last and shows its title as ever. Its list has one more
  entry under Mods, **Save Select**, which opens **Select a file**. The file marked *Playing* is the one the game
  started on: choose it and you are back in the game's own list. Choose another and **the game starts again on that
  file** (it reads its saves only at its start).
- **Each file's card** is laid out as the game's own load list: **the picture the game kept of the save** (Windows
  only), when it was last saved, **where you were**, your **hearts**, and the plate with the **medallions and
  Spiritual Stones** you hold. Triforce notes these as you play a file and keeps them beside it (`triforce_card.txt`):
  a file shows them once it has been played with save files on. The place is the map's own name, and the hearts
  appear only where the game's count of them is found (the log says which).
- **Your save so far is File 1.** Nothing is moved: File 1 is the `user` folder the game always had; File 2 and File 3
  are `user-2` and `user-3` beside it, made when you first play them. An empty file starts a new game.
- **While you play:** **Save files** on the System tab of the Options opens the same page. Save first: what is not
  saved in the file you are playing is lost when the game starts again on another.
- **Each file has its own achievements:** what a file earned is kept in its folder (`triforce_achievements.txt`), and
  the Achievements page shows the file you are playing. File 1 starts with what you had earned before.
- **Names:** `triforce_files.txt` beside the game keeps which file the next start plays and their names, a line each
  (`1=Spanky`, 24 characters at most). Edit it while the game is closed.
- **To copy or erase a file,** close the game and copy or delete its folder. The Options' save export and import act on the
  file you are playing; Triforce Setup's **Convert saves** acts on File 1.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/gold.svg" alt="" width="26"> If something goes wrong

| What happens | What to try |
|---|---|
| Setup says the build isn't supported | Check you chose the right game, with its update installed |
| Setup says the Triforce site could not be reached | Check your connection; you can still play what you have |
| A download stops halfway | Press **Try again**: it goes on from where it stopped |
| Setup says the new Setup could not start | It has put the Setup you had back in its place: press **Try again** to go on with it, and tell us in the Discord |
| The build stops | Press **Copy report** on that page and paste it into the Discord: it holds the build's last lines and Setup's log, without your user name |
| Setup says there is no room on a disk | Make room on the disk it names (it says how much it takes and how much is free), then press **Try again** |
| The game opens and closes straight away | Update your graphics driver |
| A short hitch the first time something appears | Expected for now: shaders are being prepared, and the same spot is smooth next time |
| The wrong language | Choose it in Options, System, Game language (or edit the code in `language.txt` beside the game; the file lists them all) |

Still stuck? Tell us in the [Triforce Discord](https://discord.gg/triforce): where you were in the game, your graphics
card, a screenshot or clip, and `triforce_log.txt` from the game folder. A bug capture (**F8**, above) has most of
that in one folder. **Never attach game files.**

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/emerald.svg" alt="" width="26"> Mods

Make a `mods` folder beside `Triforce.exe` and drop mods in with the usual layout, one folder a mod:

| In the mod's folder | What it is | When it takes effect |
|---|---|---|
| `romfs/...` | Files that replace or add game files | At the next start |
| `exefs/*.ips`, `exefs/*.pchtxt` | Patches of the game's code | At the next **build** of the game |
| `cheats/<build id>.txt` | A cheat file, as emulators take it | At the next start; each cheat is switched in the Options |

Deeper layouts such as `mods/contents/<title id>/<name>/romfs` work too: any folder up to four levels down that holds
a `romfs`, `exefs` or `cheats` folder is a mod.

- Start a folder's name with `-` or `_` to switch that mod off.
- Mods are taken in the order of their folder names, and where two change the same thing the name that sorts last
  wins: number them `01-…`, `02-…` to set the order.
- `triforce_log.txt` lists every mod that loaded, the files it supplied, its code patches and its cheats.

**Code patches.** The game's code is compiled ahead of time, so a patch of it is built in rather than loaded: put the
mod in, then build the game again into the same folder with Triforce Setup (from a clone:
`nx2/make_game.py --update <game folder>`). An update of the game builds them in again by itself. The build applies
the patches to its own copy of the game's code, never to your game files, says which it applied, and translates the
game again only when the patches changed.

- An `.ips` file is named after the build id of the code it patches (IPS or IPS32); a `.pchtxt` file names it in its
  `@nsobid-` line. A patch for another build of the game is refused, and the build says so.
- A patch file is applied whole or not at all. One that writes outside the game's code and data, a code cave among
  them (new code put into the empty space after the game's own), is refused.
- Taking a mod out or switching it off does not take its patch out of the game: build again. The game's log says at
  each start which patches are built in and which wait for a build, and `triforce_code_mods.txt` in the game folder
  lists what the last build applied.
- If a build stops in *Translating* or the game misbehaves with a patch, switch the mod off and build again.

**Cheats.** A cheat file is named after the first 16 digits of the game's build id (`E0F3CCFAF50065AE.txt` for the
supported game); one for another build is not read. Each of its cheats gets a row under **Mod cheats** on the Gameplay
tab of the Options, with the file's own name. A cheat is off until you switch it on, and one you switched on stays on
at the next start (`triforce_cheats.txt` in the game folder keeps the list; delete it to start with all off). A
master code (`{name}`) always runs.

- Cheats run once every frame of the game and can change the game's memory only: its heap and its data.
- A cheat that rewrites the game's instructions cannot work here and says so on its row: make it a code patch.
- A cheat with an opcode Triforce does not know is not run at all; its row and the log name the opcode.
- The first 96 cheats have a row.

**The Mods page.** Setup does the same for you, on the same folders: **Mods**, beside *Your game* on the Welcome back
screen, lists what is in the `mods` folder, what each mod carries, and which mod wins the files two of them share.

- **Add a mod** takes a `.zip`, `.7z` or `.rar` file, or drop one onto the page. It is unpacked inside the `mods`
  folder, checked, and the folder that holds `romfs` is put in place under the mod's name. (`.7z` and `.rar` are opened
  with Windows' own `tar.exe`; where a PC has none, Setup says so and you unpack the archive yourself.) An archive
  without a `romfs`, `exefs` or `cheats` folder, with several mods to choose from, or with anything that would land
  outside the `mods` folder is refused, with the reason.
- **Switch off** and **Switch on** put the `-` in front of the folder's name or take it away.
- The **arrows** move a mod earlier or later by numbering the folders `01-…`, `02-…`; the mod's own name stays.
- **Remove** moves the mod's folder into `mods\.removed`, which the game does not look at. Nothing is deleted: empty
  that folder yourself when you are sure.
- Nothing is changed while the game is running: close it first.
- RomFS mods and cheats take effect at the game's next start. Where a mod carries code patches, which are built into
  the game, the page says **Build again to apply** after such a mod was added, removed or switched.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/ruby.svg" alt="" width="26"> Randomizer

The **Randomizer** page in Triforce Setup shuffles where the items are, and every seed it makes can be finished. It runs
[OOTRR](https://github.com/ootrando/ootrr), the Ocarina of Time Remake Randomizer, made by its own team (free software,
GPL-3.0, as Triforce is). Its logic comes from the OoT Randomizer for the N64 game.

- **Get the randomizer** downloads OOTRR's release once (about 6 MB, from its GitHub page), checks it against the
  SHA-256 written into Triforce, and keeps it in the launcher's `randomizer\ootrr` folder (with your chosen settings, in
  `randomizer\choices.json`). It reads your game files on your PC only.
- **OOTRR's own updates:** the box under the seed card shows the OOTRR in use. Once a day when the page opens (or when
  you press **Check for updates**) it asks GitHub for OOTRR's newest release. **Update to** that version downloads it,
  checks it against the SHA256SUMS.txt of its own release, tries it, and uses it from then on. A version this launcher
  cannot read is refused, and the one in use stays. **Use the built-in OOTRR** goes back to the version Triforce came
  with. Seeds you made before keep the version they were made with.
- **New seed:** pick one of OOTRR's presets or set anything on the tabs, which are OOTRR's own (World, Shuffles, Keys,
  Goals, Starting items, Difficulty). The line under the list explains the setting under the cursor. Type a seed or
  draw one, choose the cosmetics (music, sound effects, colors, the title screen's Randomizer line), or paste someone's
  settings string. Then **Make the seed**. It takes about 15 seconds.
- Before a seed is made, OOTRR checks the settings. What this release cannot do yet is said on the seed card, and
  **Make the seed** waits until the settings change. Options that OOTRR marks as not ready are listed but cannot be
  chosen; a preset or a settings string that asks for one gets the default there, and the page says so.
- The seed goes into the game's `mods` folder as `Randomizer <seed>`, on, and your other seeds go off. Next to its game
  files are `ootrr\seed.ootrr`, `ootrr\spoiler.txt` and the settings it was made with. The game reads only its
  `romfs`.
- **Your seeds:** turn a seed on or off, open its spoiler log (you are asked first), copy its settings string to
  share a race, or remove it (to `mods\.removed`, as the Mods page does). **Turn every seed off** plays the game as it
  comes.
- **Start a new game in an empty file for each seed.** A save remembers what it has opened and picked up, so a save
  from the plain game or from another seed does not match the seed that is on.
- A mod that changes the same files as the seed, and whose folder sorts after it, wins those files. The page names
  such mods when the seed is made; the Mods page can order them.
- From OOTRR 0.9 on, the other mods that are on are merged into the seed as it is made, where they share its files. Keep
  them on while you play the seed, and make the seed again if you add, update or turn off one of them.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/sapphire.svg" alt="" width="26"> Under the surface

*Zora wisdom: what happens beneath the water.*

1. **Translate:** `nx2/lift.py` turns the game's ARM64 machine code into C.
2. **Compile:** `nx2/build.py` builds that C together with `host/`, which stands in for the console's operating system.
3. **Replay:** `host/nvn_native.c` captures every NVN2 graphics call the game makes, and `gpu/vk/` replays it on Vulkan.
4. **Shaders:** the console's Ampere shaders are lowered to Maxwell (`lower_to_maxwell.h`), then translated to SPIR-V.

The [development guide](docs/development.md) and [design notes](docs/design.md) go deeper.

<details>
<summary><b>Building from source</b></summary>

<br>

From a clone of this repository, the game is built with:

```powershell
python -I nx2/make_game.py --nup "C:\path\your-game.nup" --out "C:\Games\Triforce" --language en-US
```

Use `--romfs` and `--exefs` in place of `--nup` for unpacked folders, `--update <game folder>` to build a folder again
from the game files it keeps, or `--check` to only verify the game's version. You'll need Python 3 with `lz4`, `numpy`,
`capstone`, `unicorn` (2.1) and `zstandard`, plus the compiler and libraries described in the
[development guide](docs/development.md).

Triforce Setup lives in `setup/`: `setup\build.ps1 -Version vX.Y.Z` makes `TriforceSetup.exe`, and
`setup\pack_tools.ps1 -Tag vX.Y.Z` makes `Triforce-Tools.zip`. A release carries both files under the same tag.

</details>

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/emerald.svg" alt="" width="26"> Join the quest

The simplest help of all: **run Triforce on a graphics card nobody has tried yet, or play further than anyone has, and
report back.**

Want to do more? Fork it, fix what you find, and send the change back. Keep game files, keys and anything generated
from your game out of your fork. [CONTRIBUTING.md](CONTRIBUTING.md) explains the setup, the test commands, the code
style and what a good pull request looks like.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/gold.svg" alt="" width="26"> The Sages

*Seven Sages sealed the Triforce. These ones helped forge it.*

> **Triforce is built off Hookshot**, NotRexed's native recompilation project.
>
> **NX2navi has merged with Triforce.** The two projects go on as one, under this name.

- **Evil:** Triforce's creator and lead. Brought the forest back to life with
  the GPU culling fixes for trees, ferns, grass, falling leaves, fireflies and the tree canopies; fixed the ambient
  light probes, the pond's water, the game's own fog, the freeze after loading a save and the exposure flicker; made the
  rendering diagnostics tools and Triforce Setup.
- **NX2navi (chrg6 and its contributors):** the native port that merged with Triforce in November 2026, with its own
  recompiler, renderer and launcher for the same game. Its players and their saves come along (**Convert saves**
  finds an NX2navi game by itself), and its work is coming into Triforce release by release.
- **NotRexed:** Hookshot, the recompiler this build started from, as well as BlueShell (Mario Kart World),
  Skybound (Tears of the Kingdom) and the a64-kit tools.
- **Eden** and **Eglantine:** the shader recompiler and the console shader work.
- **suyu:** the graphics decoders and the AArch64 translator.
- **The OOTRR team:** the Ocarina of Time Remake Randomizer that the Randomizer page runs
  ([github.com/ootrando/ootrr](https://github.com/ootrando/ootrr), GPL-3.0).
- **Hyraald:** Hyrule Survivors, *The Village and the Temple*, the fan-made expansion the Play page switches on: new
  quests through Kakariko Village and Lake Hylia, the Temple of Light, and Sheik and Zelda to play as
  ([GameBanana](https://gamebanana.com/mods/743269), [source](https://github.com/raald/hyrule-survivors), CC BY-NC-ND 4.0).
  All of it is his: the launcher downloads his own installer from his page when a player asks for it, and that builds the
  mod from the player's own game files.
- **seedds (nxnative):** how task and mesh shaders really behave.
- **zortos293 (Lichii):** Ampere shader lowering, and the compare-exchange retry fix.
- **mstorsjo (llvm-mingw):** the Windows compiler that comes with the build, so no Visual Studio is needed.
- **kinnay (zbic)**, **Opus** and **SDL:** decompression, sound and controller input.
- **sostenesfreitas (ocarina-recomp):** an early README layout, and notes that confirmed the mesh stage's control
  section.
- **MythosOfs (Orchid):** the original fog and exposure workaround.
- **Carlos Lopez (clshortfuse) and [RenoDX](https://github.com/clshortfuse/renodx):** the HDR tone mapping, eye
  adaptation and colour grading of the optional RenoDX HDR build, from RenoDX's mod for this game.
- **Mesa (NAK):** the map of Ampere's instruction encoding.
- **PigeonMage:** the 3D model of the mask the Mask Salesman wears on the Mods screen
  ([Majora's Mask](https://sketchfab.com/3d-models/majoras-mask-e9cfcdf9875846f6b6137f0156cd4eb2), CC BY 4.0; placed on
  his head and its textures resized, credits in `triforce_assets\CREDITS.txt` beside the game).
- **Everyone who sent fixes:** SkippySteve (a great many of them), klimovich008, d3zessete, chrispository, vzeol,
  monsterlag, leonidasmark, Segmentree, Zorkats, ShyVortex, hiKareeem, gab9281, i900gaming and more.

<p align="center"><img src="assets/readme/divider.svg" alt="" width="100%"></p>

## <img src="assets/readme/ruby.svg" alt="" width="26"> License

Triforce is open source under the **GNU General Public License, version 3 or any later version**. You're free to use
it, study it, change it and share it, as long as anything you share stays under the same license, with its source
available. The full terms are in [LICENSE](LICENSE).

Parts of Triforce come from other GPL projects (NotRexed's recompiler, Eden, suyu and Orchid) and remain under the
GPL. Bundled components with their own GPL-compatible licenses (Sirit, Vulkan Memory Allocator, SDL, Opus, stb, zbic
and the a64-kit tools) keep their notices in their own folders. Triforce Setup's tools package also carries Python and
llvm-mingw, under their own licenses.

Hyrule Survivors is Hyraald's work, under his license (CC BY-NC-ND 4.0), and no part of it is in Triforce's source or
releases: the launcher fetches his unchanged installer from his GameBanana page on the player's request, with the Python
and packages it names (python.org, PyPI), and it builds the mod on that player's PC.

The optional RenoDX HDR support is worked from RenoDX, which is under the MIT license: its notice is in
[third_party/renodx/LICENSE.md](third_party/renodx/LICENSE.md). RenoDX's own shaders are never part of Triforce: a
build that asks for them downloads and compiles them on the builder's PC.

<sub>Triforce is a fan-made project with no connection to Nintendo, and Nintendo hasn't endorsed it. The Legend of
Zelda and Ocarina of Time are Nintendo's trademarks.</sub>
