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

**[Releases](https://github.com/d3ede/fenb/releases)** · [Effects](#effects-in-action) · [Comparisons](#in-game-comparisons) · [Installation](#installation) · [Hotkeys](#hotkeys) · [Report an issue](https://github.com/d3ede/fenb/issues)

**1.0a:** five hardware profiles, simple and detailed grass, Flaris winter scenery, configurable board trails and particles, rain puddles and expanded optimization controls. [Release notes](docs/releases/1.0a.md).

</div>

---

## What FENB offers

| | Features |
| --- | --- |
| **Color & bloom** | Adjust exposure, contrast, saturation, temperature and soft light bloom. |
| **Materials** | A dedicated tab for light-dependent relief and highlights on recognized snow, stone, wood, sand and ground. Includes Azria tree bark, fine ground-snow grain and matching snow tones on winter trees, with a separate snow appearance control. Preserves the original texture files and geometry. Off by default. Optional image microcontrast is available separately in this tab. |
| **Trees** | Experimental repainted bark and crowns for recognized Flaris and Azria trees. Separate Bark and Foliage switches under World → Vegetation → Trees. Recognized older tree families use the new style wherever they appear, including Saint Morning. Flaris also recognizes seasonal winter models; Alternate style selects the previous look. The Trees switch is off by default. |
| **Snow** | World → Environment → Snow groups snowy grass, crowns, terrain, roofs and scenery. Snowdrifts adds irregular 3D snow on suitable terrain in Flaris and Azria. Winter ground cover follows native lighting, and Flaris grass adapts to the underlying ground palette. Overcast changes the sky independently of precipitation. Ice on water adds a static blue ice material without changing swimming or collisions. Remove native winter in Flaris restores summer terrain and leaves from the installed client. In Flaris, banks compress beneath the local player, leaving a narrow trail for about ten seconds; movement remains native. An optional subtle frosted border leaves the center and HUD clear. |
| **Weather** | World → Weather selects clear weather, rain or snow. Weather overrides remain local and preserve the server state. |
| **Clouds below islands** | World → Environment offers a toggle, three cloud textures and three tints. High-end PC enables rolling cloud banks in cool blue-gray. |
| **Dense grass** | Replaces recognized stock grass in the active world pass. Simple uses an imported Flyff Universe mesh and seasonal atlases. Detailed uses blade meshes with optional ground color adaptation. Three quality levels, distance, density, shape, wind and color controls. Roots follow terrain slopes and density tapers with distance from the character. High-end PC uses detailed grass; Mid-range PC uses simple grass. Off by default. |
| **Undergrowth** | Adds tall grass, animated bushes and flowering grass on recognized grassy terrain using the local client's models and textures. Each plant has its own switch and frequency slider. Optional bush varieties mix six looks, including 3D red berries, at the selected bush density. Off by default. |
| **Light & atmosphere** | SSAO, sun rays, a smooth sun core and halo, reconstructed sky/cloud textures and fine night stars, distance and height fog, depth of field, brightness adaptation and local lighting. Enable Character lighting with particle processing to cast armor and elemental weapon colors onto nearby surfaces. |
| **Time & weather** | Live time-of-day controls, freeze time and clear/rain/snow with adjustable intensity on the supported Homesickness client. Time works with image effects disabled. Switch either override off to follow the game. |
| **WaterFX** | Animated wave shading, refraction, depth-based absorption, optional caustics and refractive footsteps. Separate Sky Only / SSR Performance / SSR Quality modes, reflection resolution and tracing controls. |
| **Surface reflections** | Polished paving and stone with captured sky, directional highlights and adjustable strength, roughness and distance. High scene quality adds a mirrored view of rigid scenery on one paving level. Other surfaces use screen-space reflections. Grass stays matte. |
| **Rain puddles** | Optional gradual rain accumulation and drying on recognized, nearly level paving, grass and soil. World-anchored irregular pools, captured sky and screen-space object reflections, and rain rings. Separate coverage by material, size, reflection strength and fill/dry times. Unknown textures and snow are excluded; sheltered ground cannot be detected. Off by default. |
| **Particle processing** | Optional color, intensity, soft edges and local glow for recognized world particles, with detailed texture reconstruction, native blending and enhanced recognized world-light curtains. Smooth glow joins supported refinement trails into drifting mist. Supported flying boards have five trail styles and five separate particle shapes. Armor, weapon, board trail and board particle colors each have a hue wheel, RGB and HEX inputs. The game effects are the defaults. Particle processing and detailed effect quality are off by default. |
| **Antialiasing** | FXAA, SMAA and hardware MSAA where supported. |
| **FPS unlock** | Optional per-frame movement, animation, input and camera updates on supported Homesickness builds, including the December 2026 client layout, while combat counters, particle motion and effect lifetimes retain their native timing. Cloud-layer drift follows elapsed time in both full and fallback modes. The fallback retains native actor positions, with camera smoothing and draw-scoped animation sampling where supported. Driver and VSync limits still apply. |
| **Background activity** | Optional **Run in background** switch in the panel footer, beside **Unlock FPS**. Keeps native world updates and existing attacks running while minimized or inactive, independently of FPS unlock. Keeps the normal render loop and camera follow active; desktop key presses are ignored during background updates. Off by default; switching it off restores native background resource saving. |
| **Optimization** | Faster submission of native particle quads and cached resource lookups. Optional shop-sign and native effect filters, plus separate visibility switches and 1–200% draw-distance controls for other players, monsters and pets. 100% keeps native distance, your character and peaceful NPCs stay visible, and gameplay keeps running. |
| **Profiles** | Five translated built-in profiles, ordered Default, High-end PC, Mid-range PC, Low-end PC and Potato. High-end PC enables local lighting, detailed grass, particle processing, paving reflections, full-resolution 48-step water SSR and subtle caustics. Mid-range PC keeps SSAO enabled and adds simple grass. Both enable surface appearance (strength 0.85, snow 0.9) and microcontrast (detail 0.45, texture contrast 0.65). Low-end PC disables SSAO; Potato uses FXAA and disables costly water and scene effects. Save your own profiles alongside them. Settings save automatically. |
| **In-game controls** | Grouped navigation and a dedicated settings pane in English, Russian, Spanish and Brazilian Portuguese. Inactive effect names stay readable, with status indicators, individual switches, numeric inputs and parameter resets. Small windows use a section dropdown. Tahoma typography, muted violet accents and the optional compact cursor are retained. FPS unlock and background activity stay together in the footer and remain independent between running clients. Processing preserves the game HUD. |
| **Automatic updates** | Optional background downloads through flyff-modloader f2. The loader applies updates on the next launch and restores the previous DLL if the new one fails to load. |

## Effects in action

In-game captures cropped to focus on each effect, without the HUD or minimap. Colors are unchanged from the captures. Click an image for the full-size crop.

<details>
<summary><strong>Color & weather — desaturated snowfall</strong></summary>

Reduced saturation and the snow weather override give the town a monochrome winter look.

![Town with reduced saturation and snow weather](assets/screenshots/effects/color-weather.png)

</details>

<details open>
<summary><strong>Local lighting — off / on</strong></summary>

The same lamppost with local lighting disabled and enabled. Look at the warm light on the benches and paving around its base.

| Off | On |
| :---: | :---: |
| ![Local lighting off: dim benches and paving beneath the lamppost](assets/screenshots/effects/local-lighting-off.png) | ![Local lighting on: warm illumination on the benches and paving](assets/screenshots/effects/local-lighting-on.png) |

</details>

<details open>
<summary><strong>Water reflections — three modes</strong></summary>

The same stretch of river with **Sky Only**, **SSR Performance** and **SSR Quality**. Compare the bridge and tree reflections; screen-space reflections depend on visible scene content.

| Sky Only | SSR Performance | SSR Quality |
| :---: | :---: | :---: |
| ![Sky Only: sky reflected in the river without screen-space scenery reflections](assets/screenshots/effects/reflection-sky-only.png) | ![SSR Performance: bridge and tree reflections in the river](assets/screenshots/effects/reflection-performance.png) | ![SSR Quality: bridge and tree reflections using the higher-quality mode](assets/screenshots/effects/reflection-quality.png) |

</details>

<details>
<summary><strong>Water appearance — different settings</strong></summary>

Three water configurations in the same scene, showing different surface color and reflection balance.

| Variation 1 | Variation 2 | Variation 3 |
| :---: | :---: | :---: |
| ![Water variation 1: a brighter teal surface with scenery reflections](assets/screenshots/effects/water-variation-01.png) | ![Water variation 2: a bluer surface with scenery reflections](assets/screenshots/effects/water-variation-02.png) | ![Water variation 3: a darker blue surface with scenery reflections](assets/screenshots/effects/water-variation-03.png) |

</details>

## In-game comparisons

**Original above, FENB below.** Each pair uses the same crop, with the game interface removed. Captures were taken moments apart, so animated objects may differ.

<details>
<summary><strong>01 — River</strong></summary>

![River: original above, FENB below](assets/screenshots/01-riverbank-pair.png)

</details>

<details>
<summary><strong>02 — Lake</strong></summary>

![Lake: original above, FENB below](assets/screenshots/02-lake-pair.png)

</details>

<details open>
<summary><strong>03 — Town</strong></summary>

![Town: original above, FENB below](assets/screenshots/03-town-pair.png)

</details>

## Installation

### Current source: flyff-modloader (unreleased)

**Runtime dependency:** Install [flyff-modloader](https://github.com/d3ede/flyff-modloader/releases) separately before adding FENB to `mods/`. Graphics filtering supports f1 and f2. Automatic updates require f2.

PowerShell and CMake builds now produce **`FENB.dll`** for the separate **flyff-modloader**. Put the
loader's `d3d9.dll` beside `Neuz.exe` and FENB in **`mods/FENB.dll`**. Keep
`FENB.ini`, `FENB-presets/` and FENB's `LICENSES.txt` in the game root. The DLL
continues using those settings and profiles automatically; copy the shipped
configuration only for a new installation. Shift + Enter and all other controls
are unchanged. Other compatible mods, including the adapted FTools DLL, share
`mods/`. The loader loads them alphabetically and passes DX9/Ex factories through
optional filters before the game receives them.

For migration, close the game, replace only the old FENB-owned root `d3d9.dll`
with the loader, then add `mods/FENB.dll`. Keep another tool's files intact.
**Updating:** With f2, create an empty `flyff-modloader.updates` beside `Neuz.exe`
to enable updates for enrolled mods. FENB enrolls automatically. The loader
downloads in the background and applies the verified DLL the next time the game
launches. Create `mods/FENB.dll.updates-disabled` to opt out for FENB. Manual
updates replace `mods/FENB.dll` while the game is closed. Keep your configuration
and profiles. See [update and recovery details](docs/RENDERING.md#modloader-updates-and-recovery).

Published 1.0a packages use the legacy installation below. Install a modloader
build manually once to start using loader-managed updates. In-game coexistence
still needs verification on the target client.

### Previously published proxy packages

**Requirements:** Windows and a compatible **32-bit DirectX 9 Flyff client** (`Neuz.exe`). No installer is needed.

1. Close the game. Download and extract **`FENB-<version>-win32.zip`** from the [latest release](https://github.com/d3ede/fenb/releases/latest).
2. Copy **`d3d9.dll`** and **`FENB.ini`** into the game folder, beside **`Neuz.exe`**, and keep **`LICENSES.txt`** with them. The archive's **`INSTALL.txt`** contains English instructions followed by Russian instructions. Built-in profiles are embedded in the DLL; `FENB-presets/` is created for your own profiles when needed.
3. Launch the game normally and press **Shift + Enter** to open the panel.
4. Choose a profile or adjust the effects to your liking. Changes save automatically.

The combined `LICENSES.txt` preserves FENB and third-party license notices, including the original rights to bundled game artwork. If the game folder already contains another `d3d9.dll`, back it up first; loading multiple graphics proxies together is not currently supported.

**Updating legacy proxy releases:** the **FENB updates** menu can install compatible proxy releases. The panel uses Windows PowerShell in the background and needs Internet access and write access to the game folder. **Restore previous version** schedules a rollback after exit. Moving to a modloader build requires the manual migration above. See [legacy update and recovery details](docs/RENDERING.md#legacy-panel-updates-and-recovery).

**Upgrading from 0.4a or earlier:** replace the DLL manually once to install the panel updater introduced in 0.5a. Keep your existing configuration and custom profiles.

**Local development builds numbered 1.1–1.3:** install 1.0a manually once, since the updater treats those development version numbers as newer. Keep your existing configuration and custom profiles. Published 0.x releases with the panel updater can update normally.

**Uninstalling:** close the game and remove FENB's `d3d9.dll`. Restore the original DLL if you backed one up. Your configuration and profiles can be kept for later.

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

Depth-based effects currently need a supported **NVIDIA driver depth-copy path**. Unsupported effects fall back or remain inactive. Screen-space reflections depend on visible pixels. The mirrored view can include off-screen parts of meshes the client still draws. See the [rendering notes](docs/RENDERING.md) for effect details, limitations and local build instructions.

Found a problem? [Open an issue](https://github.com/d3ede/fenb/issues) with your FENB version, client, GPU and steps to reproduce it.
