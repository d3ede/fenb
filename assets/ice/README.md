# Blue lake ice

`blue-lake-source.png` is the generated source artwork for FENB's frozen-water material. It was created with the built-in image generation tool from two user-supplied visual references for scratched blue ice and crystalline frost. The reference photographs are not included in this repository.

`blue-lake.dds` is the runtime BC1 texture, reduced to 512 × 512 with ten mip levels by the offline compiler. The game samples mirrored, differently oriented layers to soften repetition without exposing hard tile edges. Native lighting, fog and restrained sky reflections are applied by the ice shader.

Rebuild the DDS with the offline `tools/ice-texturec.cpp` utility, then run `node tools/embed-ice.mjs`. The compiler uses a locally installed D3DX authoring library; the shipped module has no D3DX runtime dependency.

Generation prompt:

> Create one square seamless tileable game albedo texture of blue frozen lake ice, seen straight down orthographically, filling the entire image. Use the two attached reference images as material references: jagged interlocking ice crystal plates, short white scratched fracture lines and frozen fern-like streaks clearly INSIDE translucent blue ice. This must unmistakably read as ICE, not snow, marble, water, stone, or a cloudy flat blue surface. A little more blue than the pale first frost reference; less neon and less photographic micro-noise than the strong blue crystalline second reference. Mix clear pale glacier-blue areas and deeper muted cyan-blue pockets, with bright white fractured crystalline edges under the surface. Medium-sized angular crystal structures readable at game distance. Scatter a few irregular soft white patches of settled powder snow covering only about 15 percent of the surface, letting most blue ice remain visible. Flyff-era fantasy MMORPG hand-painted material, restrained painterly simplification, medium detail, no modern PBR photographic overload. Broad even diffuse lighting, no spotlight, no cast shadows, no horizon, no object, no border, no labels, no text. Uniformly distribute variations so no center motif or obvious repetition. All four edges must tile seamlessly. Opaque square texture.
