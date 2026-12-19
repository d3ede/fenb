<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/branding/approved/PNG/Dark/fenb-dark-horizontal-transparent.png">
  <source media="(prefers-color-scheme: light)" srcset="assets/branding/approved/PNG/Light/fenb-light-horizontal-transparent.png">
  <img src="assets/branding/approved/PNG/Light/fenb-light-horizontal-transparent.png" width="480" height="150" alt="FENB logo">
</picture>

# FENB

**A fresh look for the world of Flyff.**

A graphics mod inspired by ENBSeries, with adjustable effects and an in-game settings panel.

[![Release](https://img.shields.io/github/v/release/d3ede/fenb?color=7954B4&labelColor=17172D)](https://github.com/d3ede/fenb/releases/latest)
[![Windows](https://img.shields.io/badge/Windows-x86%20client-7954B4?labelColor=17172D)](https://github.com/d3ede/fenb/releases)
[![DirectX 9](https://img.shields.io/badge/DirectX-9-7954B4?labelColor=17172D)](https://github.com/d3ede/fenb/releases)
[![MIT License](https://img.shields.io/badge/license-MIT-7954B4?labelColor=17172D)](LICENSE)

**[Releases](https://github.com/d3ede/fenb/releases)** · [Comparisons](#in-game-comparisons) · [Features](#what-fenb-offers) · [Installation](#installation) · [Hotkeys](#hotkeys) · [Report an issue](https://github.com/d3ede/fenb/issues)

**New in 2.5a** · WeatherFX rain, snow and blowing sand, clearer world particles and equipment glow, and more natural marsh grass. [Release notes](docs/releases/2.5a.md).

</div>

---

## In-game comparisons

**Original above, FENB below.** Captured with [FlyCam](docs/FLYCAM.md). Click any comparison to see it at full resolution.

<details open>
<summary><strong>Lagoon at sunset</strong></summary>

[![Sunset over a palm-lined lagoon: original above, FENB below](assets/screenshots/06-sunset-lagoon-pair.png)](assets/screenshots/06-sunset-lagoon-pair.png)

</details>

<details>
<summary><strong>View 7 more comparisons</strong></summary>

**Palm oasis**

[![Palm trees reflected in an oasis: original above, FENB below](assets/screenshots/04-palm-oasis-pair.png)](assets/screenshots/04-palm-oasis-pair.png)

**Sandstorm**

[![Blowing sand between desert boulders: original above, FENB below](assets/screenshots/05-sandstorm-pair.png)](assets/screenshots/05-sandstorm-pair.png)

**Village at night**

[![Lamplight and grass outside the village houses: original above, FENB below](assets/screenshots/07-village-at-night-pair.png)](assets/screenshots/07-village-at-night-pair.png)

**Town square**

[![Streetlights and players in the town square: original above, FENB below](assets/screenshots/08-town-square-pair.png)](assets/screenshots/08-town-square-pair.png)

**Red-roofed tower**

[![Long shadows on the paving in front of a red-roofed tower: original above, FENB below](assets/screenshots/09-red-roofed-tower-pair.png)](assets/screenshots/09-red-roofed-tower-pair.png)

**Autumn marsh**

[![Autumn trees and tall grass at the water's edge: original above, FENB below](assets/screenshots/10-autumn-marsh-pair.png)](assets/screenshots/10-autumn-marsh-pair.png)

**Coastal arch**

[![Rock arch and islands reflected in pink light: original above, FENB below](assets/screenshots/11-coastal-arch-pair.png)](assets/screenshots/11-coastal-arch-pair.png)

</details>

## What FENB offers

| | Features |
| --- | --- |
| **Color & bloom** | Adjust exposure, contrast, saturation, temperature and soft light bloom. |
| **Materials** | A dedicated tab for light-dependent relief and highlights on recognized snow, stone, wood, sand and ground. Includes Azria tree bark, fine ground-snow grain and matching snow tones on winter trees, with a separate snow appearance control. Preserves the original texture files and geometry. Off by default. Optional image microcontrast is available separately in this tab. |
| **Trees** | Experimental repainted bark and crowns for recognized Flaris and Azria trees. Separate Bark and Foliage switches under World → Vegetation → Trees. Recognized older tree families use the new style wherever they appear, including Saint Morning. Flaris also recognizes seasonal winter models; Alternate style selects the previous look. The Trees switch is off by default. |
| **Snow** | World → Environment → Snow groups snowy grass, crowns, terrain, roofs and scenery. Snowdrifts adds irregular 3D snow on suitable terrain in Flaris and Azria. Winter ground cover follows native lighting, and Flaris grass adapts to the underlying ground palette. Overcast changes the sky independently of precipitation. Ice on water adds a static blue ice material without changing swimming or collisions. Remove native winter in Flaris restores summer terrain and leaves from the installed client. In Flaris, banks compress beneath the local player, leaving a narrow trail for about ten seconds; movement remains native. An optional subtle frosted border leaves the center and HUD clear. |
| **Weather** | World → Weather selects clear weather, rain or snow. Weather overrides remain local and preserve the server state. |
| **Clouds below islands** | World → Environment offers a toggle, three cloud textures and three tints. The four built-in profiles use rolling cloud banks in neutral white-gray. |
| **Dense grass** | Replaces recognized stock grass in the active world pass. Simple uses an imported Flyff Universe mesh and seasonal atlases. Detailed uses blade meshes with optional ground color adaptation. Three quality levels, distance, density, shape, wind and color controls. Roots follow terrain slopes and density tapers with distance from the character. The first high-end profile uses Detailed. The second high-end profile and the mid-range profile use Simple. |
| **Undergrowth** | Adds tall grass, animated bushes and flowering grass on recognized grassy terrain using the local client's models and textures. Each plant has its own switch and frequency slider. Optional bush varieties mix six looks, including 3D red berries, at the selected bush density. Off by default. |
| **Light & atmosphere** | SkyFX follows the game clock from peach dawn through blue daylight and coral sunset to a starry indigo night. It shares the sky with distance fog, water and paving reflections. SSAO has independent strengths for objects and terrain (0–4) and FENB grass (0–2). Other effects include sun rays, a smooth sun core and halo, depth of field, brightness adaptation and local lighting. Local lights fade in at dusk and switch off in daylight when the game clock is available. Recognized lamps and windows in Flaris, Saint Morning and Darkon can keep lighting nearby surfaces after they leave the frame. Enable Character lighting with particle processing to cast armor and elemental weapon colors onto nearby surfaces. |
| **Time & weather** | Live time-of-day controls, freeze time and clear/rain/snow with adjustable intensity on the supported Homesickness client. Time works with image effects disabled. Switch either override off to follow the game. |
| **ShadowFX** | Dynamic sun and moon shadows for scenery, characters and monsters. Set shadow and lighting distances independently. Adjust strength, softness and light tint under Image → ShadowFX. Scenery and characters have separate switches and length controls. ShadowFX replaces the game's projected shadows on supported surfaces. Off by default. |
| **WeatherFX** | Image → WeatherFX replaces selected effects when the client draws them. Choose any combination of wind-driven rain with ground splashes, drifting snow and blowing sand. Blowing sand follows the wind sources in Bahara and the Dead Sands of Darkon 3, even with fog disabled. The master switch defaults to off and keeps your selections. World → Weather still controls precipitation. |
| **WaterFX** | WaterFX 2.0 combines scenery reflections, depth-based transparency and subtle caustics. Running leaves a short wake, and landings create a wider ripple with spray. Coral Island, Azria and Kronna also have coastal waves and shoreline foam. Turn it off to restore manual wave, refraction and SSR controls. |
| **Surface reflections** | Polished paving and stone with captured sky, directional highlights and adjustable strength, roughness and distance. High scene quality can mirror rigid scenery on the street and on a raised paving level in the same scene. Remaining surfaces use screen-space reflections. Grass stays matte. |
| **Rain puddles** | Optional gradual rain accumulation and drying on recognized, nearly level paving, grass and soil. World-anchored irregular pools, captured sky and screen-space object reflections, and rain rings. Separate coverage by material, size, reflection strength and fill/dry times. Unknown textures and snow are excluded; sheltered ground cannot be detected. Off by default. |
| **Particle processing** | Post-processing automatically preserves the color and fine edges of world skill particles, including attacks, buffs and healing. Optional color, intensity, soft edges and local glow for recognized world particles, with detailed texture reconstruction, native blending and enhanced recognized world-light curtains. Smooth glow joins supported refinement trails into drifting mist. Supported flying boards have five trail styles and five separate particle shapes. Armor, weapon, board trail and board particle colors each have a hue wheel, RGB and HEX inputs. The game effects are the defaults. Extra particle styling and detailed effect quality are off by default. |
| **Antialiasing** | FXAA, SMAA and hardware MSAA where supported. |
| **FPS unlock** | Per-frame movement and animation on compatible Homesickness clients. FENB detects supported layout changes when enabled and checks camera, controls, effects and cloud timing separately. A failed optional check leaves the rest running. If the core simulation changes, FENB keeps native movement with independent camera and animation smoothing where available. Driver and VSync limits still apply. |
| **Engine boost** | In x86 MSVC builds, **Optimization → Engine boost** groups compatible draws, prepares poses on worker threads and reduces repeated mouse queries. Enabled by default and independent of effects and FPS unlock. Builds without the [engine module](docs/ENGINE.md) keep the optional multithreaded animation switch in the footer. |
| **Background activity** | Optional **Run in background** switch in the panel footer, beside **Unlock FPS**. Keeps native world updates and existing attacks running while minimized or inactive, independently of FPS unlock. Keeps the normal render loop and camera follow active; desktop key presses are ignored during background updates. Off by default; switching it off restores native background resource saving. |
| **Optimization** | Faster submission of native particle quads and cached resource lookups. Optional shop-sign and native effect filters, plus separate visibility switches and 1–200% draw-distance controls for other players, monsters and pets. 100% keeps native distance, your character and peaceful NPCs stay visible, and gameplay keeps running. |
| **Profiles** | Four built-in profiles. Both high-end variants use WaterFX 2.0, ShadowFX and surface reflections. Mid-range reduces grass density, drawing distances and reflection resolution. Low-end uses FXAA and lighter water, with dense grass, SSAO and ShadowFX disabled. All four keep the lightning trail and native skate particles. Armor and weapon colors stay native unless customized manually. |
| **In-game controls** | Grouped navigation and a dedicated settings pane in English, Russian, Spanish and Brazilian Portuguese. Inactive effect names stay readable, with status indicators, individual switches, numeric inputs and parameter resets. Small windows use a section dropdown. Tahoma typography, muted violet accents and the optional compact cursor are retained. FPS unlock and background activity stay together in the footer and remain independent between running clients. Processing preserves the game HUD. |
| **Automatic updates** | Optional background downloads through flyff-modloader f2. The loader applies updates on the next launch and restores the previous DLL if the new one fails to load. FENB adds missing settings to the existing INI when it starts. |

## Installation

### FENB 2.5a

Requires Windows and a 32-bit DirectX 9 Flyff client. Install [flyff-modloader](https://github.com/d3ede/flyff-modloader/releases) separately. The minimum verified version is f1 for graphics filtering. Choose [f2](https://github.com/d3ede/flyff-modloader/releases/tag/f2) for automatic updates.

1. Close all game clients. Place the loader's `d3d9.dll` beside `Neuz.exe`.
2. Download **[FENB-2.5a-win32.zip](https://github.com/d3ede/fenb/releases/download/v2.5a/FENB-2.5a-win32.zip)**. Copy `mods/FENB.dll` into the game's `mods/` folder and keep FENB's `LICENSES.txt` in the game root.
3. For a new installation, copy `FENB.ini` beside `Neuz.exe`. When upgrading, keep your existing INI and `FENB-presets/`. FENB adds missing settings to the INI on launch, preserving your existing values.
4. Launch the game and press **Shift + Enter** to open the panel.

**Migrating from [1.0a](https://github.com/d3ede/fenb/releases/tag/v1.0a) or earlier** requires these manual steps once. In step 1, replace the old FENB proxy with the loader. If another tool owns the root `d3d9.dll`, check compatibility before replacing it.

**Optional automatic updates** are available with f2. Create an empty `flyff-modloader.updates` beside `Neuz.exe` to enable updates for enrolled mods. The loader downloads verified DLLs in the background and applies them on the next launch. Create `mods/FENB.dll.updates-disabled` to exclude FENB. For 2.5a, update manually to install the new miniz license notice. DLL-only automatic updates to 2.5a are unavailable. [Update and recovery details](docs/RENDERING.md#modloader-updates-and-recovery).

**Manual updates** replace `mods/FENB.dll` and FENB's license notices with the game closed. To uninstall, remove `mods/FENB.dll`. Keep the loader if other mods use it.

## Hotkeys

| Shortcut | Action |
| --- | --- |
| **Shift + Enter** | Open or close the FENB panel. Either Shift key works. |
| **Right Shift + F12** | Toggle FENB image effects with the panel open or closed. |
| **Ctrl + S** | Save settings immediately while the panel is open. |
| **Esc** | Close the panel when not editing a text field. |

Settings also save automatically. The local time override remains active when image effects are disabled.

## Compatibility

FENB is in active development and currently targets the **Homesickness Flyff client**. Other Flyff clients are not yet verified. Native FPS and environment controls use structural function checks rather than a whole-file hash, allowing compatible client updates; changed or ambiguous renderer layouts remain unsupported.

Depth effects use **NVAPI on NVIDIA** and try **RESZ on AMD and Intel** when the driver passes a compatibility check. A slower Direct3D 9 fallback is available with compatible R32F targets. High MSAA settings can make this fallback expensive. AMD and Intel hardware testing is still pending. Unsupported effects fall back or remain inactive. Screen-space reflections depend on visible pixels. The mirrored view can include previously seen scenery outside the camera, including riverbanks in WaterFX 2.0. Objects the client has never submitted can still be missing. See the [rendering notes](docs/RENDERING.md) for effect details, limitations and local build instructions.

Found a problem? [Open an issue](https://github.com/d3ede/fenb/issues) with your FENB version, client, GPU and steps to reproduce it.
