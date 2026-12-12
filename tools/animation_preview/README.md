# Sekiro Animation Preview

A small offline 3D player for extracted Sekiro animations. Search by character, bundle, or clip ID; play, loop, change speed, and scrub while you orbit the rig. Nothing is injected into the game, and the viewer binds to `127.0.0.1` only.

## Quick start (Windows x64)

Install Python 3.11+ (3.13 tested), PowerShell 7.2+, and Node.js/npm. Download [DS Anim Studio 4.9.9](https://github.com/Meowmaritus/DSAnimStudio/releases/tag/ver4.9.9) and extract it to `.cache/dev-tools/dsanimstudio`, or pass its folder on the command line. You also need your own Sekiro installation for the game's Oodle DLL and archives.

From the repository root:

```powershell
npm ci --prefix tools/animation_preview
pwsh -File tools/sekiro_extract_animations.ps1 -Character c0000
python tools/animation_preview/preview_server.py
```

The viewer looks for `pwsh` on `PATH`, then in the standard Windows PowerShell 7 install folder, then in a registered Codex runtime. This works from a Windows PowerShell 5.1 terminal without changing your system settings. The standalone extraction command above still requires `pwsh` on `PATH` or the full path to `pwsh.exe`.

Skip the extraction command if you already have an export. Use `-Character all` on the extractor to include other characters. If Sekiro is installed elsewhere use `-GameDir` for the extractor and `--game-dir` for the viewer. `--library` points at the export folder containing `bundles/`; `--studio-dir` points at the DS Anim Studio release folder. If both defaults exist, the viewer opens `.cache/animations/all` before `.cache/animations/c0000`. `--no-open` prints the URL without launching a browser. Stop the server with Ctrl+C.

The native view displays joints and root motion, not a game mesh, audio, effects, or combat events. It supports Sekiro's spline-compressed clips with a matching skeleton and the original bundle present. An unsupported clip reports a decode error instead of substituting another animation.

## Optional: textured Banana Agent preview

This specific profile supports **Ichimonji** (`a102_316000`) and the **sword thrust** (`a050_300000`). The other clips still work in the native skeleton view. For Ichimonji the forearms and fingers are adjusted to keep a two-handed grip on a preview sword; the body motion comes from the local game clip.

1. Install Blender's Python module and the UEFormat decompressor in your Python environment: `python -m pip install bpy==5.3.0 zstandard` (tested with Python 3.13 x64). Alternatively use `--blender-packages` for a directory installed with `pip --target`.
2. Get the [UEFormat Blender importer](https://github.com/h4lfheart/UEFormat). Point `--ueformat` at the `plugins/blender` directory containing `io_scene_ueformat`.
3. Point `--model-dir` at your own folder with `M_MED_BananaAgent.uemodel`, `M_MED_BananaAgent_FaceAcc.uemodel`, `T_Banana_Agent_Brown_Body_D.png`, and `T_M_MED_Banana_Agent_Head_D.png`. The default is `~/Downloads/skin`.

Pick **Banana Agent** in the View dropdown. The first selection bakes a textured animated GLB into a temporary local cache; subsequent plays reuse it during the same server run. No model, game data, dependency binaries, or rendered assets are included in this repository.

## Verification

With Wolf's extracted library and the dependencies configured at their default paths:

```powershell
cd tools/animation_preview
npm ci
npx playwright install chromium --only-shell
npm test
```

The browser tests decode and scrub real clips. The enemy and textured tests skip if their optional local inputs are absent. Those inputs are never fetched by the tests.

To check the Windows fallback on a machine with a standard or Codex installation, run the same tests from a terminal where `Get-Command pwsh` finds nothing. The viewer must still decode the first clip.
