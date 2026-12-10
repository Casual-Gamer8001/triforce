# Triforce VR (the launcher's Triforce VR tab)

The owner (12-06): "it will be a standalone version inside its own tab, dont leave things out, and make sure there is a
button to check for updates". Triforce VR is the VR version of Triforce that ParchmentWolf and its contributors publish
(github.com/ParchmentWolf/triforce, branch `vr-support`, GPL-3.0). The launcher builds it **whole and as they publish it**,
from the player's own game files, into a folder of its own beside the main game. Nothing of it is in Triforce's source or
release; nothing of the main game changes.

| Piece | Where |
|---|---|
| The tab (page) | `launcher/ui/vr.js`, `index.html` `#s-vr`, `app.css` (`.vrinfo`); shown only when the launcher's `hello` says `vr` (launcher-rs; the C# launcher has no VR commands) |
| The commands | `launcher-rs/crates/triforce-launcher/src/backend/vr.rs`: `vr.open`, `vr.check`, `vr.install` (asked first), `vr.update`, `vr.stop`, `vr.play`, `vr.folder`, `vr.page` |
| The logic | `launcher-rs/crates/tf-features/src/vr.rs` (`Vr`, `VrSource`) |
| The build | `tf-logic` `BuildRunner` with `BuildRequest::source_root` (their `make_game.py`, run from their source with the installed tools' Python, llvm-mingw, cpm, wgpu-native), `work_folder` (`%LOCALAPPDATA%\Triforce\build-vr`) and `side` (GameFolder, the mods' mark, icons and the menu entry left alone) |

## Install and update

1. GitHub's newest commit of the branch: `api.github.com/repos/ParchmentWolf/triforce/branches/vr-support`.
2. Its source: `codeload.github.com/ParchmentWolf/triforce/zip/<commit>` into `<install>\vr\source\<commit>\` (the zip's
   top folder taken off; entry names through the zip crate's `enclosed_name`). The tools' `work\` profiles and
   `third_party\sdl2\SDL2.dll` are copied in (make_game reads them from its own folder); `version.txt` = `vr-<commit10>`.
3. Khronos's OpenXR loader: `OpenXR.Loader.1.1.61.nupkg` (the OpenXR SDK release their headers pin), its SHA-256 pinned,
   `openxr_loader.dll` (x64) kept in `<install>\vr\openxr\1.1.61\` and copied beside the VR game's exe (their
   `gpu/vk/vk_xr.cpp` opens it there first).
4. The build: a new folder from the main game folder's kept `romfs\` and `.triforce_exefs\` (`--romfs`/`--exefs`), or
   the VR folder again (`--update`). Default folder: `Triforce VR` beside the main game folder (the same drive: its game
   files are hard links, and its caches are as big as the main game's), else `%USERPROFILE%\Games\Triforce VR`
   (setting `VrGameFolder`).
5. The folder's `triforce_env.txt` gets `HOOKSHOT_NO_UPDATE_CHECK=1`: the game's own update offer would build the folder
   again from the main tools' source. Updates come from the tab only.

Settings (registry `HKCU\Software\Triforce`): `VrSource` (the commit built: sha|date|message), `VrLatest` (the newest
seen and when), `VrGameFolder`. The tab asks GitHub by itself when it opens, at most every 6 hours; **Check for updates**
asks at once. **Play in VR** sets `vr=1` in the VR folder's `triforce_options.ini` (their 3D Style: VR) and starts it.

## Checked (12-06)

- Their branch at 97710a1490 built with the v0.9.3.1 tools from this PC's game files: `@@done`, Triforce.exe, renderer,
  their `vr_text` and `add_anims`, prompts, shaders prepared (lab folder).
- The page in a browser with the preview stand-in (`demo.js`: `#vr`): not installed, installing, installed, update
  available; the tab hidden without `hello.vr`.
- Not checked here: VR itself (no headset on this PC), Linux (the tab is Windows only for now: `hello.vr` is
  `cfg!(windows)`).
