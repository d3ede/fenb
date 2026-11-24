# Experimental tree appearance

Reviewed replacement bark for the Flaris common-tree and Azria tree families,
plus repainted leaves and hanging vines in Flaris. These assets retain the
game's existing geometry and UV layout.
The artwork uses each original atlas's dimensions and retains source opacity
and snow coverage where applicable. The rounded, autumn and tall Flaris
tree families use the more defined painted bark. Other ordinary Flaris
trees use painted plates blended with the grain of their stock textures.

The 69 DDS inputs contain complete mip chains. Opaque bark uses DXT1 and the
cutout branch, leaf and vine atlases use DXT5. They total 5,166,016 bytes
including DDS headers. The thirteen ordinary bark atlases retain distinct
patterns and color grades. The new leaf artwork keeps the tree families'
green, olive, bronze and copper palettes. Leaf masks keep the denser inner
canopy and the gaps between outer sprays. Leaf and vine masks preserve
transparent margins at exposed mesh edges. The mip chain retains cutout
coverage through minification.
The catalog lists a second pattern
for four shared bark replacements and one shared leaf replacement. The object's world
position selects the pattern in those cases.
The optional Alternate style switch selects the two `flaris-01-style`
textures for MaCoPrTr01 in Flaris. The catalog matches the native material
identity and draw range, since MaCoPrTr02 shares the same original bark atlas.
The area check excludes a dungeon model with identical material draw ranges.
`tools/trees.json` maps exact original compressed and ARGB8 upload identities to
these assets. `node tools/embed-trees.mjs` regenerates the tracked embedded
data and identity catalog. Production has no D3DX, image decoder or external
texture-file dependency.

For authoring, compile `tools/tree-texturec.cpp` with the existing x86 toolchain
and `-municode -Isrc -ld3d9`, then use `tools/prepare-tree-assets.mjs` with the
reviewed artwork folder and an explicitly selected read-only client directory
when preparing an initial catalog. For an existing catalog, keep its source
identities and update its DDS paths and optional `alternateAsset` entries.
Set `kind` to `foliage` for a replacement governed by the Foliage switch.
The offline tools use system D3DX; it is not distributed with FENB.

Source tree art remains attributable to its original owners. These replacement
assets do not add a new license grant for underlying game artwork.
