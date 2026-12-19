# FlyCam

FlyCam is an optional, separate camera mod for the supported Windows x86 DirectX 9 Homesickness client. It uses [flyff-modloader](https://github.com/d3ede/flyff-modloader/releases) factory-filter ABI v1 (baseline f1). Install the loader separately. Copy only `mods/flycam.dll` into the client's `mods` directory. Keep the loader's root `d3d9.dll` and any other mods in place. FlyCam can run independently of FENB. Remove the DLL with the game closed to uninstall.

Start in the world with the character idle and the game window focused.

| Input | Action |
| --- | --- |
| Alt + C | Enter or leave free flight |
| Mouse | Look around without holding a button |
| W / S, A / D | Move along the view direction and strafe |
| Ctrl / Space | Descend / ascend |
| Shift | Hold for four times the current speed |
| Z / X | Slow down / speed up, hold to repeat. Base range 0.25–128 world units per second |
| Alt + wheel / middle click | Adjust vertical field of view from 15° to 110° / restore the game projection |
| R + wheel / middle click | Adjust mouse sensitivity from 0.1× to 5× / reset to 1× |
| V | Toggle cinematic easing for movement and rotation |
| H | Toggle a clean frame, including the FlyCam indicator |
| J | Toggle the local character and recognized linked effects |
| F2 | Save a PNG screenshot to the game's `Capture` folder with a `FlyCam_` filename |

Hold the same modifier for the wheel and the middle-click reset. Ctrl only controls descent. Pause and Print Screen remain available to system screenshot tools. The white indicator appears briefly after a change. A filled circle marks an active toggle. Switching windows, minimizing the game or resetting the graphics device pauses movement. Focus the game again to resume at the same angle with the same settings. Changing player or world ends the flight.

F2 works during flight while the game has focus and the FENB panel is closed. It saves the full-resolution frame before the FlyCam indicator is drawn. H determines whether the game HUD appears in the image. Files use names such as `FlyCam_20261217_223000_123_000.png`; existing screenshots are never replaced. The folder is resolved beside the game executable, independently of the launcher's working directory. Holding F2 saves one image per press.

Shift + Enter opens the FENB panel during flight. While it is open the pointer controls the panel and the camera stays still. Closing it resumes flight at the same angle.

FlyCam consumes keyboard and mouse messages in flight, clears the client's held input and cancels pending local commands and auto-attack. World updates continue. Previously accepted actions, server events and movement already in progress can still occur. The available scenery depends on the client's loaded area. The sky and reflected environment use the flight orientation. Hiding the player also filters nearby equipment effects, including elemental ribbons, sparks and rings. For unrecognized or shared particles the filter checks the additive blend, shape and distance to the player. Shared textures also match when a nearby elemental layer was drawn in the current or previous frame. Unidentified effects can remain visible, and overlapping unowned effects of the same kind can be hidden.

Clean view hides the HUD and saves a copy of the scene before drawing the interface. Some screen-space elements appear between terrain and buildings. If the main camera resumes drawing the world, FlyCam discards the early copy and captures the updated scene at the next HUD pass. It restores the latest valid copy before presentation. Cooperating overlays can check the game window properties `Flyff.CleanFrame.v1` (omit UI and indicators) and `Flyff.CameraInput.v1` (leave keyboard, mouse and cursor control to the camera). FENB advertises its panel shortcut through `Flyff.SettingsPanel.v1` and sets `Flyff.PanelInput.v1` while the panel owns input. Treat the values as presence flags only. Other overlays drawn after the restore can remain visible. Matching render targets require one extra backbuffer-sized GPU allocation while clean view is active.

## Development

Run `./build-flycam.ps1 -Tests` with the local portable LLVM-MinGW compiler and Node.js. The module is written to `dist/flycam/mods/flycam.dll`. Add `-NativeTestImage` with a disposable copy of a supported executable to check native bindings and restoration without starting the game. For combined graphics tests, place a test copy of FENB.dll in `build/flycam`. Regenerate the camera-only texture hashes with `node tools/flycam-effects.mjs <client directory>`. For optional texture tests, place local DDS copies in `build/flycam/elements` and list their filenames in `list.txt` there. All generated proxies and test data stay in ignored directories. The module leaves unsupported hosts untouched.
