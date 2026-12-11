# Experimental tree appearance

Reviewed replacement bark for the Flaris common-tree and Azria tree families,
plus repainted leaves and hanging vines in Flaris. These assets retain the
game's existing geometry and UV layout.
The artwork uses each original atlas's dimensions and retains source opacity
and snow coverage where applicable. The rounded, autumn and tall Flaris
tree families use the more defined painted bark. Other ordinary Flaris
trees use painted plates blended with the grain of their stock textures.

The 130 DDS inputs contain complete mip chains. Opaque bark uses DXT1 and the
cutout branch, leaf and vine atlases use DXT5. They total 9,560,688 bytes
including DDS headers. The thirteen ordinary bark atlases retain distinct
patterns and color grades. The new leaf artwork keeps the tree families'
green, olive, bronze and copper palettes. Leaf masks keep the denser inner
canopy and the gaps between outer sprays. Leaf and vine masks preserve
transparent margins at exposed mesh edges. The mip chain retains cutout
coverage through minification.
The catalog lists a second pattern
for four shared bark replacements and one shared leaf replacement. The object's world
position selects the pattern in those cases.
Flaris uses the refreshed style across 20 ordinary models and three seasonal
winter models. Alternate style selects the previous look. The set includes willow vines, exposed roots and deadwood. It keeps the native UV footprint and cutout margins. Each catalog style lists its draw ranges across
the model's LODs, so shared native atlases can select a model-specific
replacement. The two conifers with identical bark draws share their style
bark atlas and have separate needle palettes. Winter foliage takes priority.
The area check excludes trees elsewhere, including a dungeon copy.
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

Seasonal client aliases retain exact compressed and decoded upload identities.
Winter leaf atlases are authored from the refreshed summer sprays, with cool
white snow and shaded inner foliage. The ordinary broadleaf, lobed-leaf,
willow and long-leaf families use separate artwork and their native UV footprints.
