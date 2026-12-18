# Supplied Flyff Universe grass

These three assets were supplied by the project owner in
`flyff-grass-desktop.zip`. They are third-party game artwork, not the earlier
FENB-generated grass study. Their inclusion does not assign a new license to
the source artwork. Original licensing is unchanged.

- `env_grass.obj`: original Y-up mesh, 720 vertices, 720 triangles, 180 quads.
  Both triangle windings are present and retained. The renderer uses normal
  back-face culling to avoid drawing each side twice.
- `env_grass.png`: normal material, 256 by 128 RGBA.
- `env_grass-et01.png`: winter material, 256 by 128 RGBA.

## Import and rendering

`tools/import-grass-model.mjs` preserves every supplied position, normal, UV and
triangle index. It does not recenter the model, move its pivot or lift its
negative-Y bases. It adds a shared terrain-sampling anchor to each original
quad, derived from its two lowest vertices. The shader applies the existing
width/height controls around the original local origin and rotates instances
around that origin. Terrain heights are sampled at the quad anchors so a
four-metre patch can conform to a slope without independently stretching each
vertex to a different ground level. OBJ V is converted to the Direct3D texture
coordinate convention in the shader; atlas regions remain unchanged.

`tools/grass-artc.cpp` preserves the full 256 by 128 base RGBA image exactly.
There is no crop, UV repacking, rescaling, recoloring or lossy base compression.
It writes nine ARGB mip levels, with alpha-weighted color filtering and alpha
coverage preservation within the U=0..0.5 and U=0.5..0.75 atlas regions until
those islands become sub-texel. Both textures are embedded by
`tools/embed-grass.mjs`, uploaded lazily and recreated on device reset. The
runtime has no PNG-decoder dependency. Alpha cutout uses a 0.5 threshold and
retains depth writes; texture filtering and state are restored after the pass.

The existing Grass switch, Simple style selector, Snowy grass switch and shape,
density, distance, variation, wind and color controls remain connected. Winter
terrain selects the supplied winter atlas directly, without the old procedural
snow recoloring. Detailed grass uses its original mesh and shaders.

## Placement

The mesh represents a complete patch, not one blade. Its instance spacing is
3.5 world units at density 1 and width 0.03, adjusted by the existing density
and width controls and a bounded quality budget. All distance bands retain the
complete source topology and share the same world grid. Roots do not reseed
when the camera rotates. Terrain coverage, slope, roads, props, water and
winter recognition use the existing desktop vegetation/height replay.

The archive's three grassMap/heightMap samples remain under ignored import
artifacts. The source notes explicitly leave grid orientation, byte meanings,
height scale and spacing unverified. They are reference data, not a verified
placement map for the desktop world; no interpretation is silently assumed.

## Marsh grass

The project owner separately supplied `obj_macoprgr3-01.png` (512 × 512 RGBA)
as a Flyff Universe reference. The same third-party artwork notice applies.
Compile the supplied PNG with `tools/tree-texturec.cpp` in `alpha` mode to
`obj_macoprgr3-01.dds` (BC3, ten mip levels), then run `node tools/embed-marsh.mjs`.
The original desktop `Obj_MaCoPrGr3.o3d` mesh stays in the client. Each
connected tuft samples the terrain at its own base. Both grass styles use
this model on eligible banks and keep their usual geometry elsewhere.
World-space noise varies the probability of growth across each bank.
Each tuft varies independently in width and height around its own root.
Marsh leaves follow local ground brightness even with terrain tint off.

On supported maps, the local v3 landscape files provide the water height for each
32-unit patch before foliage can trigger an early grass draw. Roots below
the plane are excluded, including when WaterFX is off. On Madrigal, the
painted terrain layers determine the grass species independently of water
and plant placements. Tenetar uses layers 3, 57 and 59 in the 57/59 palette.
Darkon uses 84, 85 and 86 in palettes containing 86 or the 67/82/85 combination.
Signature layers need at least one full texel of accumulated paint. The
blend weights are sampled every four world units. Small gaps between
marsh textures retain the same species. On shared meadow layers, the
transition extends up to 64 units across landscape boundaries. The usual
grass coverage and slope checks still apply. Missing or
unsupported landscape files leave the normal draw-time water checks in
place. If the mesh cannot load, ordinary grass keeps the water exclusion.
